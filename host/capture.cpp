#include "host/capture.h"

#include "common/log.h"

#include <windows.h>
#include <dshow.h>
#include <wrl/client.h>

#include <algorithm>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace cameratunnel {

namespace {

// The Sample Grabber filter still ships in Windows (qedit.dll) but its header,
// qedit.h, was removed from the Windows SDK, so the interfaces are declared here.
MIDL_INTERFACE("0579154A-2B53-4994-B0D0-E773148EFF85")
ISampleGrabberCB : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE SampleCB(double sampleTime, IMediaSample* sample) = 0;
    virtual HRESULT STDMETHODCALLTYPE BufferCB(double sampleTime, BYTE* buffer, long length) = 0;
};

MIDL_INTERFACE("6B652FFF-11FE-4FCE-92AD-0266B5D7C78F")
ISampleGrabber : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE SetOneShot(BOOL oneShot) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetMediaType(const AM_MEDIA_TYPE* type) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetConnectedMediaType(AM_MEDIA_TYPE* type) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetBufferSamples(BOOL bufferThem) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentBuffer(long* size, long* buffer) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentSample(IMediaSample** sample) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetCallback(ISampleGrabberCB* callback, long method) = 0;
};

const CLSID kClsidSampleGrabber =
    {0xC1F400A0, 0x3F08, 0x11D3, {0x9F, 0x0B, 0x00, 0x60, 0x08, 0x03, 0x9E, 0x37}};
const CLSID kClsidNullRenderer =
    {0xC1F400A4, 0x3F08, 0x11D3, {0x9F, 0x0B, 0x00, 0x60, 0x08, 0x03, 0x9E, 0x37}};

constexpr long kCallbackBuffer = 1;  // SetCallback: use BufferCB

void FreeMediaType(AM_MEDIA_TYPE& type) {
    if (type.cbFormat != 0) CoTaskMemFree(type.pbFormat);
    if (type.pUnk) type.pUnk->Release();
    type = {};
}

void DeleteMediaType(AM_MEDIA_TYPE* type) {
    if (!type) return;
    FreeMediaType(*type);
    CoTaskMemFree(type);
}

const VIDEOINFOHEADER* VideoInfo(const AM_MEDIA_TYPE& type) {
    if (type.formattype != FORMAT_VideoInfo || type.cbFormat < sizeof(VIDEOINFOHEADER) ||
        !type.pbFormat) {
        return nullptr;
    }
    return reinterpret_cast<const VIDEOINFOHEADER*>(type.pbFormat);
}

// Calls visit(name, moniker) for every camera until it returns true. S_OK if
// one did, ERROR_NOT_FOUND if none did, or the error that stopped the listing.
template <typename Visit>
HRESULT ForEachCamera(Visit visit) {
    ComPtr<ICreateDevEnum> devices;
    HRESULT hr = CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&devices));
    if (FAILED(hr)) return hr;
    ComPtr<IEnumMoniker> monikers;
    hr = devices->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &monikers, 0);
    if (hr != S_OK) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);  // S_FALSE: no cameras

    ComPtr<IMoniker> moniker;
    while (monikers->Next(1, &moniker, nullptr) == S_OK) {
        ComPtr<IPropertyBag> properties;
        if (SUCCEEDED(moniker->BindToStorage(nullptr, nullptr, IID_PPV_ARGS(&properties)))) {
            VARIANT value;
            VariantInit(&value);
            const bool named = SUCCEEDED(properties->Read(L"FriendlyName", &value, nullptr)) &&
                               value.vt == VT_BSTR && value.bstrVal;
            const bool stop = named && visit(std::wstring(value.bstrVal), moniker.Get());
            VariantClear(&value);
            if (stop) return S_OK;
        }
    }
    return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
}

HRESULT FindDevice(const std::wstring& name, IBaseFilter** filter) {
    HRESULT bound = E_FAIL;
    const HRESULT hr = ForEachCamera([&](const std::wstring& found, IMoniker* moniker) {
        if (found != name) return false;
        bound = moniker->BindToObject(nullptr, nullptr, IID_PPV_ARGS(filter));
        return true;
    });
    return hr == S_OK ? bound : hr;
}

// Picks the camera's format of that size (RGB32 preferred) and applies it.
// False if it has none or refuses it; the camera then keeps its own choice.
bool SelectFormat(IAMStreamConfig* config, uint32_t width, uint32_t height, uint32_t fps) {
    int count = 0;
    int capsSize = 0;
    if (FAILED(config->GetNumberOfCapabilities(&count, &capsSize)) || capsSize <= 0) return false;
    std::vector<BYTE> caps(static_cast<size_t>(capsSize));

    AM_MEDIA_TYPE* best = nullptr;
    int bestRank = 0;
    for (int i = 0; i < count; ++i) {
        AM_MEDIA_TYPE* type = nullptr;
        if (config->GetStreamCaps(i, &type, caps.data()) != S_OK) continue;
        int rank = 0;
        const VIDEOINFOHEADER* info = VideoInfo(*type);
        if (info && info->bmiHeader.biWidth == static_cast<LONG>(width) &&
            std::abs(info->bmiHeader.biHeight) == static_cast<LONG>(height)) {
            rank = type->subtype == MEDIASUBTYPE_RGB32 ? 3
                 : type->subtype == MEDIASUBTYPE_RGB24 ? 2 : 1;
        }
        if (rank > bestRank) {
            DeleteMediaType(best);
            best = type;
            bestRank = rank;
        } else {
            DeleteMediaType(type);
        }
    }
    if (!best) return false;

    reinterpret_cast<VIDEOINFOHEADER*>(best->pbFormat)->AvgTimePerFrame = 10'000'000LL / fps;
    const HRESULT hr = config->SetFormat(best);
    DeleteMediaType(best);
    return SUCCEEDED(hr);
}

}  // namespace

std::vector<std::wstring> ListCameras() {
    std::vector<std::wstring> names;
    ForEachCamera([&](const std::wstring& name, IMoniker*) {
        if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
        return false;
    });
    return names;
}

ComApartment::ComApartment() {
    initialized_ = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
}

ComApartment::~ComApartment() {
    if (initialized_) CoUninitialize();
}

// Also the grabber's callback object. Its lifetime is owned by Capture, which
// detaches it from the grabber before destroying it, so it is not ref-counted.
//
// The camera's own thread must get its frame buffer back at once. NVIDIA
// Broadcast has a single buffer and waits a full frame period after getting it
// back, so every millisecond the buffer is kept lowers the frame rate:
// converting in the callback (4 to 7 ms) gave 25 to 27 fps instead of 30, and
// so did keeping a reference to the sample for another thread to convert.
// So BufferCB only copies the pixels (under 1 ms at 1080p) and returns, and a
// worker thread runs the frame callback on the copy.
//
// Three same-sized buffers rotate so nothing is allocated per frame: the
// camera thread copies into `incoming` and swaps it with `newest`; the worker
// swaps `newest` with `working` and hands that to the callback.
struct Capture::Impl : ISampleGrabberCB {
    FrameCallback callback;
    int width = 0;
    int height = 0;
    int stride = 0;
    bool bottomUp = false;
    ComPtr<IGraphBuilder> graph;
    ComPtr<IMediaControl> control;
    ComPtr<ISampleGrabber> grabber;

    std::vector<uint8_t> incoming;  // camera thread only
    std::vector<uint8_t> working;   // worker thread only
    std::mutex mutex;               // guards newest, fresh and quit
    std::condition_variable arrived;
    std::vector<uint8_t> newest;
    bool fresh = false;
    bool quit = false;
    std::thread worker;

    virtual ~Impl() { StopWorker(); }

    STDMETHODIMP QueryInterface(REFIID iid, void** object) override {
        if (!object) return E_POINTER;
        if (iid == IID_IUnknown || iid == __uuidof(ISampleGrabberCB)) {
            *object = static_cast<ISampleGrabberCB*>(this);
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }

    STDMETHODIMP SampleCB(double, IMediaSample*) override { return S_OK; }

    // On the camera's thread. A frame the worker has not started on yet is
    // overwritten: only the newest one matters.
    STDMETHODIMP BufferCB(double, BYTE* buffer, long length) override {
        if (!buffer || length < 0 || static_cast<size_t>(length) < incoming.size()) return S_OK;
        memcpy(incoming.data(), buffer, incoming.size());
        {
            std::lock_guard<std::mutex> lock(mutex);
            incoming.swap(newest);
            fresh = true;
        }
        arrived.notify_one();
        return S_OK;
    }

    void StartWorker() {
        const size_t bytes = static_cast<size_t>(stride) * height;
        incoming.resize(bytes);
        newest.resize(bytes);
        working.resize(bytes);
        fresh = false;
        quit = false;
        worker = std::thread([this] { Work(); });
    }

    void Work() {
        for (;;) {
            {
                std::unique_lock<std::mutex> lock(mutex);
                arrived.wait(lock, [this] { return quit || fresh; });
                if (quit) return;
                newest.swap(working);
                fresh = false;
            }
            callback(RawFrame{working.data(), width, height, stride, bottomUp});
        }
    }

    // Returns once no callback is running and none will run.
    void StopWorker() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            quit = true;
        }
        arrived.notify_one();
        if (worker.joinable()) worker.join();
    }
};

Capture::Capture() = default;

Capture::~Capture() {
    Stop();
}

Status Capture::Start(const std::wstring& deviceName, uint32_t width, uint32_t height,
                      uint32_t fps, FrameCallback callback) {
    Stop();
    if (!callback || fps == 0) return Status::UnsupportedFormat;

    // While the camera cannot be opened and an app in the VM wants it, this is
    // called every second; the reason is logged once in a while, not each time.
    static LogLimiter failureLog(10'000);
    const auto fail = [this](Status status, const char* step, HRESULT hr) {
        if (failureLog.Allow()) {
            Log("capture: %s failed (0x%08lX)", step, static_cast<unsigned long>(hr));
        }
        Stop();
        return status;
    };

    ComPtr<IBaseFilter> source;
    HRESULT hr = FindDevice(deviceName, &source);
    if (FAILED(hr)) {
        if (failureLog.Allow()) {
            Log("capture: camera \"%s\" not found or could not be opened (0x%08lX)",
                Utf8(deviceName).c_str(), static_cast<unsigned long>(hr));
        }
        return Status::CameraUnavailable;
    }

    impl_ = std::make_unique<Impl>();
    impl_->callback = std::move(callback);

    ComPtr<ICaptureGraphBuilder2> builder;
    hr = CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER,
                          IID_PPV_ARGS(&impl_->graph));
    if (FAILED(hr)) return fail(Status::CameraUnavailable, "creating the filter graph", hr);
    hr = CoCreateInstance(CLSID_CaptureGraphBuilder2, nullptr, CLSCTX_INPROC_SERVER,
                          IID_PPV_ARGS(&builder));
    if (FAILED(hr)) return fail(Status::CameraUnavailable, "creating the graph builder", hr);
    builder->SetFiltergraph(impl_->graph.Get());
    hr = impl_->graph->AddFilter(source.Get(), L"Camera");
    if (FAILED(hr)) return fail(Status::CameraUnavailable, "adding the camera", hr);

    ComPtr<IAMStreamConfig> config;
    hr = builder->FindInterface(&PIN_CATEGORY_CAPTURE, &MEDIATYPE_Video, source.Get(),
                                IID_PPV_ARGS(&config));
    if (FAILED(hr)) return fail(Status::CameraUnavailable, "getting the camera's format list", hr);
    // Only a preference. NVIDIA Broadcast lists every size but delivers the
    // one set in its own app whatever is selected here, so the size that
    // actually connects is read back below and the caller scales from it.
    const bool selected = SelectFormat(config.Get(), width, height, fps);

    ComPtr<IBaseFilter> grabberFilter;
    hr = CoCreateInstance(kClsidSampleGrabber, nullptr, CLSCTX_INPROC_SERVER,
                          IID_PPV_ARGS(&grabberFilter));
    if (SUCCEEDED(hr)) hr = grabberFilter.As(&impl_->grabber);
    if (FAILED(hr)) return fail(Status::CameraUnavailable, "creating the sample grabber", hr);
    ComPtr<IBaseFilter> renderer;
    hr = CoCreateInstance(kClsidNullRenderer, nullptr, CLSCTX_INPROC_SERVER,
                          IID_PPV_ARGS(&renderer));
    if (FAILED(hr)) return fail(Status::CameraUnavailable, "creating the null renderer", hr);

    // Asking the grabber for RGB32 makes DirectShow insert a converter if the
    // camera delivers RGB24 at this size.
    AM_MEDIA_TYPE wanted{};
    wanted.majortype = MEDIATYPE_Video;
    wanted.subtype = MEDIASUBTYPE_RGB32;
    impl_->grabber->SetMediaType(&wanted);
    impl_->grabber->SetBufferSamples(FALSE);
    impl_->grabber->SetOneShot(FALSE);

    impl_->graph->AddFilter(grabberFilter.Get(), L"Grabber");
    impl_->graph->AddFilter(renderer.Get(), L"Null");
    hr = builder->RenderStream(&PIN_CATEGORY_CAPTURE, &MEDIATYPE_Video, source.Get(),
                               grabberFilter.Get(), renderer.Get());
    if (FAILED(hr)) return fail(Status::CameraUnavailable, "connecting the camera", hr);

    AM_MEDIA_TYPE connected{};
    hr = impl_->grabber->GetConnectedMediaType(&connected);
    if (FAILED(hr)) return fail(Status::CameraUnavailable, "reading the connected format", hr);
    const VIDEOINFOHEADER* info = VideoInfo(connected);
    const LONG gotWidth = info ? info->bmiHeader.biWidth : 0;
    const LONG gotHeight = info ? std::abs(info->bmiHeader.biHeight) : 0;
    const bool usable = connected.subtype == MEDIASUBTYPE_RGB32 && gotWidth >= 2 &&
                        gotHeight >= 2 && gotWidth <= 8192 && gotHeight <= 8192;
    if (usable) {
        impl_->width = static_cast<int>(gotWidth);
        impl_->height = static_cast<int>(gotHeight);
        impl_->stride = static_cast<int>(gotWidth) * 4;
        impl_->bottomUp = info->bmiHeader.biHeight > 0;
    }
    const unsigned long subtype = connected.subtype.Data1;  // a FOURCC, or a GUID's start
    FreeMediaType(connected);
    if (!usable) {
        Log("capture: the camera connected with a format that cannot be used "
            "(%ldx%ld, subtype %08lX); 32-bit RGB is needed",
            gotWidth, gotHeight, subtype);
        Stop();
        return Status::UnsupportedFormat;
    }
    if (gotWidth != static_cast<LONG>(width) || gotHeight != static_cast<LONG>(height)) {
        Log("capture: asked the camera for %ux%u (%s); it delivers %ldx%ld", width, height,
            selected ? "accepted" : "not offered", gotWidth, gotHeight);
    }

    // No reference clock: frames are passed on as they arrive, never held back.
    ComPtr<IMediaFilter> mediaFilter;
    if (SUCCEEDED(impl_->graph.As(&mediaFilter))) mediaFilter->SetSyncSource(nullptr);

    impl_->grabber->SetCallback(impl_.get(), kCallbackBuffer);
    impl_->StartWorker();
    hr = impl_->graph.As(&impl_->control);
    if (SUCCEEDED(hr)) hr = impl_->control->Run();
    if (FAILED(hr)) return fail(Status::CameraUnavailable, "starting the camera", hr);
    return Status::Ok;
}

int Capture::width() const {
    return impl_ ? impl_->width : 0;
}

int Capture::height() const {
    return impl_ ? impl_->height : 0;
}

void Capture::Stop() {
    if (!impl_) return;
    if (impl_->control) impl_->control->Stop();
    if (impl_->grabber) impl_->grabber->SetCallback(nullptr, 0);
    impl_->StopWorker();
    impl_.reset();
}

}  // namespace cameratunnel
