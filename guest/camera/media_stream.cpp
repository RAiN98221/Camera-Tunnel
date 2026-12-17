#include "guest/camera/media_stream.h"

#include "common/protocol.h"

#include <algorithm>
#include <cstring>

using Microsoft::WRL::ComPtr;

namespace cameratunnel {

namespace {

// The advertised formats are kVideoSizes (common/protocol.h), all NV12 at
// kVideoFps. The first is the default.
constexpr UINT32 kFps = kVideoFps;
constexpr LONGLONG kFrameDuration100ns = 10'000'000 / kFps;
constexpr auto kFrameInterval = std::chrono::nanoseconds(1'000'000'000 / kFps);
constexpr uint32_t kLiveWaitMs = 100;
constexpr DWORD kAllocatorSamples = 10;

// Dark grey, not black, so a waiting tunnel looks different from a dead camera.
constexpr uint8_t kPlaceholderLuma = 40;
constexpr uint8_t kNeutralChroma = 128;

HRESULT CreateType(const VideoSize& size, IMFMediaType** type) {
    ComPtr<IMFMediaType> t;
    CT_RETURN_IF_FAILED(MFCreateMediaType(&t));
    CT_RETURN_IF_FAILED(t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
    CT_RETURN_IF_FAILED(t->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12));
    CT_RETURN_IF_FAILED(t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive));
    CT_RETURN_IF_FAILED(t->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE));
    CT_RETURN_IF_FAILED(MFSetAttributeSize(t.Get(), MF_MT_FRAME_SIZE, size.width, size.height));
    CT_RETURN_IF_FAILED(t->SetUINT32(MF_MT_DEFAULT_STRIDE, size.width));
    CT_RETURN_IF_FAILED(MFSetAttributeRatio(t.Get(), MF_MT_FRAME_RATE, kFps, 1));
    CT_RETURN_IF_FAILED(MFSetAttributeRatio(t.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1));
    CT_RETURN_IF_FAILED(t->SetUINT32(MF_MT_AVG_BITRATE, size.width * size.height * 12 * kFps));
    // Must match the host's conversion (host/convert.cpp).
    CT_RETURN_IF_FAILED(t->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT601));
    CT_RETURN_IF_FAILED(t->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235));
    *type = t.Detach();
    return S_OK;
}

// What the camera service needs to know about the stream. Set on both the
// stream's attribute store and its descriptor.
HRESULT SetStreamAttributes(IMFAttributes* attributes) {
    CT_RETURN_IF_FAILED(attributes->SetGUID(MF_DEVICESTREAM_STREAM_CATEGORY, PINNAME_VIDEO_CAPTURE));
    CT_RETURN_IF_FAILED(attributes->SetUINT32(MF_DEVICESTREAM_STREAM_ID, 0));
    CT_RETURN_IF_FAILED(attributes->SetUINT32(MF_DEVICESTREAM_FRAMESERVER_SHARED, 1));
    CT_RETURN_IF_FAILED(attributes->SetUINT32(MF_DEVICESTREAM_ATTRIBUTE_FRAMESOURCE_TYPES,
                                              MFFrameSourceTypes_Color));
    return S_OK;
}

}  // namespace

MediaStream::~MediaStream() {
    if (paceTimer_) CloseHandle(paceTimer_);
}

HRESULT MediaStream::RuntimeClassInitialize(IMFMediaSource* source) {
    if (!source) return E_POINTER;
    source_ = source;
    // Ordinary waits are only accurate to about 16 ms, too coarse to pace 30 fps.
    paceTimer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                        TIMER_ALL_ACCESS);

    CT_RETURN_IF_FAILED(MFCreateAttributes(&attributes_, 4));
    CT_RETURN_IF_FAILED(SetStreamAttributes(attributes_.Get()));
    CT_RETURN_IF_FAILED(MFCreateEventQueue(&queue_));

    ComPtr<IMFMediaType> types[ARRAYSIZE(kVideoSizes)];
    IMFMediaType* rawTypes[ARRAYSIZE(kVideoSizes)] = {};
    for (size_t i = 0; i < ARRAYSIZE(kVideoSizes); ++i) {
        CT_RETURN_IF_FAILED(CreateType(kVideoSizes[i], &types[i]));
        rawTypes[i] = types[i].Get();
    }
    CT_RETURN_IF_FAILED(MFCreateStreamDescriptor(0, ARRAYSIZE(kVideoSizes), rawTypes, &descriptor_));
    CT_RETURN_IF_FAILED(SetStreamAttributes(descriptor_.Get()));

    ComPtr<IMFMediaTypeHandler> handler;
    CT_RETURN_IF_FAILED(descriptor_->GetMediaTypeHandler(&handler));
    CT_RETURN_IF_FAILED(handler->SetCurrentMediaType(rawTypes[0]));
    currentType_ = types[0];
    return S_OK;
}

// IMFMediaEventGenerator

STDMETHODIMP MediaStream::BeginGetEvent(IMFAsyncCallback* callback, IUnknown* state) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!queue_) return MF_E_SHUTDOWN;
    return queue_->BeginGetEvent(callback, state);
}

STDMETHODIMP MediaStream::EndGetEvent(IMFAsyncResult* result, IMFMediaEvent** event) {
    if (!event) return E_POINTER;
    *event = nullptr;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!queue_) return MF_E_SHUTDOWN;
    return queue_->EndGetEvent(result, event);
}

STDMETHODIMP MediaStream::GetEvent(DWORD flags, IMFMediaEvent** event) {
    if (!event) return E_POINTER;
    *event = nullptr;
    // GetEvent can block, so the queue is called without the lock held.
    ComPtr<IMFMediaEventQueue> queue;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        queue = queue_;
    }
    if (!queue) return MF_E_SHUTDOWN;
    return queue->GetEvent(flags, event);
}

STDMETHODIMP MediaStream::QueueEvent(MediaEventType type, REFGUID extendedType, HRESULT status,
                                     const PROPVARIANT* eventValue) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!queue_) return MF_E_SHUTDOWN;
    return queue_->QueueEventParamVar(type, extendedType, status, eventValue);
}

// IMFMediaStream

STDMETHODIMP MediaStream::GetMediaSource(IMFMediaSource** source) {
    if (!source) return E_POINTER;
    *source = nullptr;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!source_) return MF_E_SHUTDOWN;
    return source_.CopyTo(source);
}

STDMETHODIMP MediaStream::GetStreamDescriptor(IMFStreamDescriptor** descriptor) {
    if (!descriptor) return E_POINTER;
    *descriptor = nullptr;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!descriptor_) return MF_E_SHUTDOWN;
    return descriptor_.CopyTo(descriptor);
}

STDMETHODIMP MediaStream::RequestSample(IUnknown* token) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!queue_) return MF_E_SHUTDOWN;
    if (state_ != MF_STREAM_STATE_RUNNING) return MF_E_MEDIA_SOURCE_WRONGSTATE;

    // While frames are flowing, wait for the next one, which paces delivery at
    // the host camera's rate. Otherwise deliver the placeholder at 30 fps.
    bool fresh;
    if (receiver_.Live()) {
        fresh = receiver_.TakeFrame(kLiveWaitMs, frame_);
        nextSlot_ = std::chrono::steady_clock::now() + kFrameInterval;
    } else {
        fresh = receiver_.TakeFrame(0, frame_);
        if (!fresh) {
            WaitForPlaceholderSlot();
            fresh = receiver_.TakeFrame(0, frame_);
        }
    }
    if (fresh) haveFrame_ = true;
    const bool placeholder = !(haveFrame_ && (fresh || receiver_.Live()));
    if (placeholder != showingPlaceholder_ || delivered_ == 0) {
        showingPlaceholder_ = placeholder;
        Log("stream: now delivering %s", placeholder ? "the placeholder (no frames from the host)"
                                                      : "live frames from the host");
    }

    ComPtr<IMFSample> sample;
    CT_RETURN_IF_FAILED(AllocateSample(&sample));
    CT_RETURN_IF_FAILED(FillSample(sample.Get(), placeholder ? placeholder_.data() : frame_.data()));
    CT_RETURN_IF_FAILED(sample->SetSampleTime(MFGetSystemTime()));
    CT_RETURN_IF_FAILED(sample->SetSampleDuration(kFrameDuration100ns));
    if (token) CT_RETURN_IF_FAILED(sample->SetUnknown(MFSampleExtension_Token, token));
    CT_RETURN_IF_FAILED(queue_->QueueEventParamUnk(MEMediaSample, GUID_NULL, S_OK, sample.Get()));

    ++delivered_;
    return S_OK;
}

// Sleeps until the next 30 fps slot, so placeholder frames are evenly spaced.
void MediaStream::WaitForPlaceholderSlot() {
    using namespace std::chrono;
    const auto now = steady_clock::now();
    if (nextSlot_ <= now) {
        nextSlot_ = now + kFrameInterval;  // first frame, or running late: no wait
        return;
    }
    LARGE_INTEGER due;
    due.QuadPart = -duration_cast<nanoseconds>(nextSlot_ - now).count() / 100;  // relative, 100 ns units
    if (paceTimer_ && SetWaitableTimer(paceTimer_, &due, 0, nullptr, nullptr, FALSE)) {
        WaitForSingleObject(paceTimer_, 100);
    } else {
        Sleep(static_cast<DWORD>(duration_cast<milliseconds>(nextSlot_ - now).count()));
    }
    nextSlot_ += kFrameInterval;
}

// Prefers the camera service's allocator; falls back to plain system-memory
// samples if there is none or its pool is exhausted, so delivery never stops.
HRESULT MediaStream::AllocateSample(IMFSample** sample) {
    if (allocator_ && allocatorReady_ && SUCCEEDED(allocator_->AllocateSample(sample))) return S_OK;

    ComPtr<IMFSample> created;
    ComPtr<IMFMediaBuffer> buffer;
    CT_RETURN_IF_FAILED(MFCreateSample(&created));
    CT_RETURN_IF_FAILED(MFCreate2DMediaBuffer(width_, height_, MFVideoFormat_NV12.Data1, FALSE, &buffer));
    CT_RETURN_IF_FAILED(created->AddBuffer(buffer.Get()));
    *sample = created.Detach();
    return S_OK;
}

HRESULT MediaStream::FillSample(IMFSample* sample, const uint8_t* nv12) {
    ComPtr<IMFMediaBuffer> buffer;
    ComPtr<IMF2DBuffer2> buffer2d;
    CT_RETURN_IF_FAILED(sample->GetBufferByIndex(0, &buffer));
    CT_RETURN_IF_FAILED(buffer.As(&buffer2d));

    BYTE* scanline = nullptr;
    LONG pitch = 0;
    BYTE* start = nullptr;
    DWORD length = 0;
    CT_RETURN_IF_FAILED(buffer2d->Lock2DSize(MF2DBuffer_LockFlags_Write, &scanline, &pitch, &start, &length));
    HRESULT hr = E_UNEXPECTED;
    const LONG width = static_cast<LONG>(width_);
    const LONG height = static_cast<LONG>(height_);
    if (pitch >= width && static_cast<uint64_t>(length) >= static_cast<uint64_t>(pitch) * height * 3 / 2) {
        // Y plane, then the interleaved UV plane directly below it.
        hr = MFCopyImage(scanline, pitch, nv12, width, width, height);
        if (SUCCEEDED(hr)) {
            hr = MFCopyImage(scanline + static_cast<size_t>(pitch) * height, pitch,
                             nv12 + static_cast<size_t>(width) * height, width, width, height / 2);
        }
    } else {
        Log("stream: unexpected sample buffer (pitch %ld, length %lu) for %ux%u", pitch, length,
            width_, height_);
    }
    buffer2d->Unlock2D();
    CT_RETURN_IF_FAILED(hr);

    DWORD contiguous = 0;
    if (SUCCEEDED(buffer2d->GetContiguousLength(&contiguous))) buffer->SetCurrentLength(contiguous);
    return S_OK;
}

// IMFMediaStream2

STDMETHODIMP MediaStream::SetStreamState(MF_STREAM_STATE state) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!queue_) return MF_E_SHUTDOWN;
    if (state == state_) return S_OK;
    switch (state) {
        case MF_STREAM_STATE_RUNNING:
            if (state_ == MF_STREAM_STATE_PAUSED) {
                state_ = MF_STREAM_STATE_RUNNING;
                return S_OK;
            }
            return StartLocked(nullptr);
        case MF_STREAM_STATE_STOPPED:
            return StopLocked();
        case MF_STREAM_STATE_PAUSED:
            if (state_ != MF_STREAM_STATE_RUNNING) return MF_E_INVALID_STATE_TRANSITION;
            state_ = MF_STREAM_STATE_PAUSED;
            return S_OK;
        default:
            return MF_E_INVALID_STATE_TRANSITION;
    }
}

STDMETHODIMP MediaStream::GetStreamState(MF_STREAM_STATE* state) {
    if (!state) return E_POINTER;
    std::lock_guard<std::mutex> lock(mutex_);
    *state = state_;
    return S_OK;
}

// IKsControl

STDMETHODIMP MediaStream::KsProperty(PKSPROPERTY, ULONG, LPVOID, ULONG, ULONG*) {
    return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
}

STDMETHODIMP MediaStream::KsMethod(PKSMETHOD, ULONG, LPVOID, ULONG, ULONG*) {
    return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
}

STDMETHODIMP MediaStream::KsEvent(PKSEVENT, ULONG, LPVOID, ULONG, ULONG*) {
    return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
}

// Called by MediaSource

HRESULT MediaStream::GetAttributes(IMFAttributes** attributes) {
    if (!attributes) return E_POINTER;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!attributes_) return MF_E_SHUTDOWN;
    return attributes_.CopyTo(attributes);
}

HRESULT MediaStream::SetAllocator(IUnknown* allocator) {
    if (!allocator) return E_POINTER;
    std::lock_guard<std::mutex> lock(mutex_);
    allocator_.Reset();
    allocatorReady_ = false;
    return allocator->QueryInterface(IID_PPV_ARGS(&allocator_));
}

HRESULT MediaStream::Start(IMFMediaType* type) {
    std::lock_guard<std::mutex> lock(mutex_);
    return StartLocked(type);
}

HRESULT MediaStream::Stop() {
    std::lock_guard<std::mutex> lock(mutex_);
    return StopLocked();
}

bool MediaStream::IsRunning() {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_ != MF_STREAM_STATE_STOPPED;
}

HRESULT MediaStream::StartLocked(IMFMediaType* type) {
    if (!queue_) return MF_E_SHUTDOWN;
    if (type) {
        // Only a size this camera offers. Every buffer below is made for the
        // size in the type, and the host is asked for it, so a type from
        // outside the list is refused before anything is changed or stored.
        UINT32 width = 0, height = 0;
        if (FAILED(MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &width, &height)) ||
            !IsVideoSize(width, height)) {
            return MF_E_INVALIDMEDIATYPE;
        }
    }
    if (state_ != MF_STREAM_STATE_STOPPED) {
        // Restart, possibly with another format.
        receiver_.Stop();
        if (allocator_ && allocatorReady_) allocator_->UninitializeSampleAllocator();
        allocatorReady_ = false;
        state_ = MF_STREAM_STATE_STOPPED;
    }
    if (type) currentType_ = type;
    if (!currentType_) return MF_E_NOT_INITIALIZED;

    CT_RETURN_IF_FAILED(MFGetAttributeSize(currentType_.Get(), MF_MT_FRAME_SIZE, &width_, &height_));
    if (!IsVideoSize(width_, height_)) return MF_E_INVALIDMEDIATYPE;

    if (allocator_) {
        const HRESULT hr = allocator_->InitializeSampleAllocator(kAllocatorSamples, currentType_.Get());
        allocatorReady_ = SUCCEEDED(hr);
        if (FAILED(hr)) {
            Log("stream: the provided allocator failed to initialize (0x%08lX); using own samples",
                static_cast<unsigned long>(hr));
        }
    }

    const size_t lumaBytes = static_cast<size_t>(width_) * height_;
    frame_.assign(Nv12Bytes(width_, height_), 0);
    placeholder_.assign(Nv12Bytes(width_, height_), kNeutralChroma);
    std::fill_n(placeholder_.begin(), lumaBytes, kPlaceholderLuma);
    haveFrame_ = false;
    showingPlaceholder_ = false;
    delivered_ = 0;
    nextSlot_ = {};

    Log("stream: started at %ux%u, %s samples", width_, height_,
        allocatorReady_ ? "camera-service" : "own");
    receiver_.Start(width_, height_, kFps);
    CT_RETURN_IF_FAILED(queue_->QueueEventParamVar(MEStreamStarted, GUID_NULL, S_OK, nullptr));
    state_ = MF_STREAM_STATE_RUNNING;
    return S_OK;
}

HRESULT MediaStream::StopLocked() {
    if (!queue_) return MF_E_SHUTDOWN;
    const bool wasRunning = state_ != MF_STREAM_STATE_STOPPED;
    receiver_.Stop();
    if (allocator_ && allocatorReady_) allocator_->UninitializeSampleAllocator();
    allocatorReady_ = false;
    state_ = MF_STREAM_STATE_STOPPED;
    if (wasRunning) {
        Log("stream: stopped after %llu samples", static_cast<unsigned long long>(delivered_));
    }
    CT_RETURN_IF_FAILED(queue_->QueueEventParamVar(MEStreamStopped, GUID_NULL, S_OK, nullptr));
    return S_OK;
}

void MediaStream::Shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    receiver_.Stop();
    if (allocator_ && allocatorReady_) allocator_->UninitializeSampleAllocator();
    allocatorReady_ = false;
    state_ = MF_STREAM_STATE_STOPPED;
    if (queue_) {
        queue_->Shutdown();
        queue_.Reset();
    }
    descriptor_.Reset();
    currentType_.Reset();
    attributes_.Reset();
    allocator_.Reset();
    source_.Reset();
}

}  // namespace cameratunnel
