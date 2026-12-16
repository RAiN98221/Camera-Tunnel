// The camera's single video stream: advertises the formats and delivers
// one sample per request, filled with the newest frame from the host.
#pragma once

#include "guest/camera/mf.h"
#include "guest/camera/receiver.h"

#include <chrono>
#include <mutex>
#include <vector>

namespace cameratunnel {

class MediaStream
    : public Microsoft::WRL::RuntimeClass<
          Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
          Microsoft::WRL::ChainInterfaces<IMFMediaStream2, IMFMediaStream, IMFMediaEventGenerator>,
          IKsControl> {
public:
    ~MediaStream();
    HRESULT RuntimeClassInitialize(IMFMediaSource* source);

    // IMFMediaEventGenerator
    STDMETHODIMP BeginGetEvent(IMFAsyncCallback* callback, IUnknown* state) override;
    STDMETHODIMP EndGetEvent(IMFAsyncResult* result, IMFMediaEvent** event) override;
    STDMETHODIMP GetEvent(DWORD flags, IMFMediaEvent** event) override;
    STDMETHODIMP QueueEvent(MediaEventType type, REFGUID extendedType, HRESULT status,
                            const PROPVARIANT* eventValue) override;

    // IMFMediaStream
    STDMETHODIMP GetMediaSource(IMFMediaSource** source) override;
    STDMETHODIMP GetStreamDescriptor(IMFStreamDescriptor** descriptor) override;
    STDMETHODIMP RequestSample(IUnknown* token) override;

    // IMFMediaStream2
    STDMETHODIMP SetStreamState(MF_STREAM_STATE state) override;
    STDMETHODIMP GetStreamState(MF_STREAM_STATE* state) override;

    // IKsControl: no camera controls are exposed.
    STDMETHODIMP KsProperty(PKSPROPERTY property, ULONG propertyLength, LPVOID data,
                            ULONG dataLength, ULONG* bytesReturned) override;
    STDMETHODIMP KsMethod(PKSMETHOD method, ULONG methodLength, LPVOID data, ULONG dataLength,
                          ULONG* bytesReturned) override;
    STDMETHODIMP KsEvent(PKSEVENT event, ULONG eventLength, LPVOID data, ULONG dataLength,
                         ULONG* bytesReturned) override;

    // Called by MediaSource.
    HRESULT GetAttributes(IMFAttributes** attributes);
    HRESULT SetAllocator(IUnknown* allocator);
    HRESULT Start(IMFMediaType* type);  // null: keep the current type
    HRESULT Stop();
    void Shutdown();
    bool IsRunning();

private:
    HRESULT StartLocked(IMFMediaType* type);
    HRESULT StopLocked();
    HRESULT AllocateSample(IMFSample** sample);
    HRESULT FillSample(IMFSample* sample, const uint8_t* nv12);
    void WaitForPlaceholderSlot();

    std::mutex mutex_;
    MF_STREAM_STATE state_ = MF_STREAM_STATE_STOPPED;
    Microsoft::WRL::ComPtr<IMFMediaSource> source_;
    Microsoft::WRL::ComPtr<IMFAttributes> attributes_;
    Microsoft::WRL::ComPtr<IMFMediaEventQueue> queue_;
    Microsoft::WRL::ComPtr<IMFStreamDescriptor> descriptor_;
    Microsoft::WRL::ComPtr<IMFMediaType> currentType_;
    Microsoft::WRL::ComPtr<IMFVideoSampleAllocatorEx> allocator_;
    bool allocatorReady_ = false;

    FrameReceiver receiver_;
    UINT32 width_ = 0;
    UINT32 height_ = 0;
    std::vector<uint8_t> frame_;        // newest frame from the host
    std::vector<uint8_t> placeholder_;  // shown while the host is unreachable
    bool haveFrame_ = false;
    bool showingPlaceholder_ = false;
    HANDLE paceTimer_ = nullptr;
    std::chrono::steady_clock::time_point nextSlot_{};
    uint64_t delivered_ = 0;
};

}  // namespace cameratunnel
