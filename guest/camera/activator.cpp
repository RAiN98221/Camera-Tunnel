#include "guest/camera/activator.h"

#include "guest/ids.h"

namespace cameratunnel {

HRESULT Activator::RuntimeClassInitialize() {
    CT_RETURN_IF_FAILED(MFCreateAttributes(&attributes_, 4));
    CT_RETURN_IF_FAILED(attributes_->SetUINT32(MF_VIRTUALCAMERA_PROVIDE_ASSOCIATED_CAMERA_SOURCES, 1));
    CT_RETURN_IF_FAILED(attributes_->SetGUID(MFT_TRANSFORM_CLSID_Attribute, kCameraClsid));
    return S_OK;
}

STDMETHODIMP Activator::ActivateObject(REFIID iid, void** object) {
    if (!object) return E_POINTER;
    *object = nullptr;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!source_) {
        // The source is created here, after the camera service has added its
        // own attributes to this activator, so they are copied into the source.
        CT_RETURN_IF_FAILED(Microsoft::WRL::MakeAndInitialize<MediaSource>(&source_, attributes_.Get()));
        Log("activator: media source created");
    }
    return source_.CopyTo(iid, object);
}

STDMETHODIMP Activator::ShutdownObject() {
    return S_OK;
}

STDMETHODIMP Activator::DetachObject() {
    std::lock_guard<std::mutex> lock(mutex_);
    source_.Reset();
    return S_OK;
}

}  // namespace cameratunnel
