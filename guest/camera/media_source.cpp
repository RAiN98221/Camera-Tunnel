#include "guest/camera/media_source.h"

#include <propvarutil.h>

using Microsoft::WRL::ComPtr;

namespace cameratunnel {

namespace {

constexpr DWORD kStreamId = 0;

HRESULT TimeNow(PROPVARIANT* time) {
    return InitPropVariantFromInt64(MFGetSystemTime(), time);
}

}  // namespace

HRESULT MediaSource::RuntimeClassInitialize(IMFAttributes* activatorAttributes) {
    CT_RETURN_IF_FAILED(MFCreateAttributes(&attributes_, 8));
    if (activatorAttributes) CT_RETURN_IF_FAILED(activatorAttributes->CopyAllItems(attributes_.Get()));

    // Camera profiles, as the camera service expects from a camera source.
    ComPtr<IMFSensorProfileCollection> profiles;
    ComPtr<IMFSensorProfile> profile;
    CT_RETURN_IF_FAILED(MFCreateSensorProfileCollection(&profiles));
    CT_RETURN_IF_FAILED(MFCreateSensorProfile(KSCAMERAPROFILE_Legacy, 0, nullptr, &profile));
    CT_RETURN_IF_FAILED(profile->AddProfileFilter(kStreamId, L"((RES==;FRT<=30,1;SUT==))"));
    CT_RETURN_IF_FAILED(profiles->AddProfile(profile.Get()));
    profile.Reset();
    CT_RETURN_IF_FAILED(MFCreateSensorProfile(KSCAMERAPROFILE_HighFrameRate, 0, nullptr, &profile));
    CT_RETURN_IF_FAILED(profile->AddProfileFilter(kStreamId, L"((RES==;FRT>=60,1;SUT==))"));
    CT_RETURN_IF_FAILED(profiles->AddProfile(profile.Get()));
    CT_RETURN_IF_FAILED(attributes_->SetUnknown(MF_DEVICEMFT_SENSORPROFILE_COLLECTION, profiles.Get()));

    CT_RETURN_IF_FAILED(Microsoft::WRL::MakeAndInitialize<MediaStream>(&stream_, this));
    ComPtr<IMFStreamDescriptor> streamDescriptor;
    CT_RETURN_IF_FAILED(stream_->GetStreamDescriptor(&streamDescriptor));
    IMFStreamDescriptor* descriptors[] = {streamDescriptor.Get()};
    CT_RETURN_IF_FAILED(MFCreatePresentationDescriptor(1, descriptors, &descriptor_));
    CT_RETURN_IF_FAILED(MFCreateEventQueue(&queue_));
    return S_OK;
}

// IMFMediaEventGenerator

STDMETHODIMP MediaSource::BeginGetEvent(IMFAsyncCallback* callback, IUnknown* state) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!queue_) return MF_E_SHUTDOWN;
    return queue_->BeginGetEvent(callback, state);
}

STDMETHODIMP MediaSource::EndGetEvent(IMFAsyncResult* result, IMFMediaEvent** event) {
    if (!event) return E_POINTER;
    *event = nullptr;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!queue_) return MF_E_SHUTDOWN;
    return queue_->EndGetEvent(result, event);
}

STDMETHODIMP MediaSource::GetEvent(DWORD flags, IMFMediaEvent** event) {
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

STDMETHODIMP MediaSource::QueueEvent(MediaEventType type, REFGUID extendedType, HRESULT status,
                                     const PROPVARIANT* eventValue) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!queue_) return MF_E_SHUTDOWN;
    return queue_->QueueEventParamVar(type, extendedType, status, eventValue);
}

// IMFMediaSource

STDMETHODIMP MediaSource::CreatePresentationDescriptor(IMFPresentationDescriptor** descriptor) {
    if (!descriptor) return E_POINTER;
    *descriptor = nullptr;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!descriptor_) return MF_E_SHUTDOWN;
    return descriptor_->Clone(descriptor);
}

STDMETHODIMP MediaSource::GetCharacteristics(DWORD* characteristics) {
    if (!characteristics) return E_POINTER;
    *characteristics = MFMEDIASOURCE_IS_LIVE;
    return S_OK;
}

STDMETHODIMP MediaSource::Pause() {
    return MF_E_INVALID_STATE_TRANSITION;
}

STDMETHODIMP MediaSource::Shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!queue_) return MF_E_SHUTDOWN;
    Log("source: shutdown");
    queue_->Shutdown();
    queue_.Reset();
    if (stream_) stream_->Shutdown();  // also releases the stream's reference to this source
    stream_.Reset();
    descriptor_.Reset();
    attributes_.Reset();
    return S_OK;
}

STDMETHODIMP MediaSource::Start(IMFPresentationDescriptor* descriptor, const GUID* timeFormat,
                                const PROPVARIANT* startPosition) {
    if (!descriptor || !startPosition) return E_POINTER;
    if (timeFormat && *timeFormat != GUID_NULL) return MF_E_UNSUPPORTED_TIME_FORMAT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!queue_ || !descriptor_ || !stream_) return MF_E_SHUTDOWN;

    DWORD count = 0;
    CT_RETURN_IF_FAILED(descriptor->GetStreamDescriptorCount(&count));
    if (count != 1) return E_INVALIDARG;
    BOOL selected = FALSE;
    ComPtr<IMFStreamDescriptor> streamDescriptor;
    CT_RETURN_IF_FAILED(descriptor->GetStreamDescriptorByIndex(0, &selected, &streamDescriptor));

    const bool running = stream_->IsRunning();
    Log("source: start (stream %s, currently %s)", selected ? "selected" : "not selected",
        running ? "running" : "stopped");
    if (selected && !running) {
        CT_RETURN_IF_FAILED(descriptor_->SelectStream(0));
        ComPtr<IUnknown> streamUnknown;
        CT_RETURN_IF_FAILED(stream_.As(&streamUnknown));
        CT_RETURN_IF_FAILED(queue_->QueueEventParamUnk(MENewStream, GUID_NULL, S_OK, streamUnknown.Get()));

        // The format the app chose is the current type of the descriptor it passed.
        ComPtr<IMFMediaTypeHandler> handler;
        ComPtr<IMFMediaType> type;
        CT_RETURN_IF_FAILED(streamDescriptor->GetMediaTypeHandler(&handler));
        CT_RETURN_IF_FAILED(handler->GetCurrentMediaType(&type));
        CT_RETURN_IF_FAILED(stream_->Start(type.Get()));
    } else if (!selected && running) {
        CT_RETURN_IF_FAILED(descriptor_->DeselectStream(0));
        CT_RETURN_IF_FAILED(stream_->Stop());
    }

    PROPVARIANT time;
    CT_RETURN_IF_FAILED(TimeNow(&time));
    CT_RETURN_IF_FAILED(queue_->QueueEventParamVar(MESourceStarted, GUID_NULL, S_OK, &time));
    return S_OK;
}

STDMETHODIMP MediaSource::Stop() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!queue_ || !descriptor_ || !stream_) return MF_E_SHUTDOWN;
    Log("source: stop");
    CT_RETURN_IF_FAILED(stream_->Stop());
    CT_RETURN_IF_FAILED(descriptor_->DeselectStream(0));

    PROPVARIANT time;
    CT_RETURN_IF_FAILED(TimeNow(&time));
    CT_RETURN_IF_FAILED(queue_->QueueEventParamVar(MESourceStopped, GUID_NULL, S_OK, &time));
    return S_OK;
}

// IMFMediaSourceEx

STDMETHODIMP MediaSource::GetSourceAttributes(IMFAttributes** attributes) {
    if (!attributes) return E_POINTER;
    *attributes = nullptr;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!attributes_) return MF_E_SHUTDOWN;
    return attributes_.CopyTo(attributes);
}

STDMETHODIMP MediaSource::GetStreamAttributes(DWORD streamId, IMFAttributes** attributes) {
    if (!attributes) return E_POINTER;
    *attributes = nullptr;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!stream_) return MF_E_SHUTDOWN;
    if (streamId != kStreamId) return MF_E_INVALIDSTREAMNUMBER;
    return stream_->GetAttributes(attributes);
}

// Frames arrive in system memory from the host, so samples stay in system
// memory too; the offered Direct3D manager is deliberately not used.
STDMETHODIMP MediaSource::SetD3DManager(IUnknown*) {
    return S_OK;
}

// IMFGetService

STDMETHODIMP MediaSource::GetService(REFGUID, REFIID, LPVOID* object) {
    if (object) *object = nullptr;
    return MF_E_UNSUPPORTED_SERVICE;
}

// IMFSampleAllocatorControl

STDMETHODIMP MediaSource::SetDefaultAllocator(DWORD outputStreamId, IUnknown* allocator) {
    if (!allocator) return E_POINTER;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!stream_) return MF_E_SHUTDOWN;
    if (outputStreamId != kStreamId) return MF_E_INVALIDSTREAMNUMBER;
    return stream_->SetAllocator(allocator);
}

STDMETHODIMP MediaSource::GetAllocatorUsage(DWORD outputStreamId, DWORD* inputStreamId,
                                            MFSampleAllocatorUsage* usage) {
    if (!inputStreamId || !usage) return E_POINTER;
    if (outputStreamId != kStreamId) return MF_E_INVALIDSTREAMNUMBER;
    *inputStreamId = outputStreamId;
    *usage = MFSampleAllocatorUsage_UsesProvidedAllocator;
    return S_OK;
}

// IKsControl

STDMETHODIMP MediaSource::KsProperty(PKSPROPERTY, ULONG, LPVOID, ULONG, ULONG*) {
    return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
}

STDMETHODIMP MediaSource::KsMethod(PKSMETHOD, ULONG, LPVOID, ULONG, ULONG*) {
    return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
}

STDMETHODIMP MediaSource::KsEvent(PKSEVENT, ULONG, LPVOID, ULONG, ULONG*) {
    return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
}

}  // namespace cameratunnel
