// The object the camera service creates from the registered class ID. It
// carries attributes and hands out the media source.
#pragma once

#include "guest/camera/media_source.h"
#include "guest/camera/mf.h"

#include <mutex>

namespace cameratunnel {

class Activator
    : public Microsoft::WRL::RuntimeClass<
          Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
          Microsoft::WRL::ChainInterfaces<IMFActivate, IMFAttributes>> {
public:
    HRESULT RuntimeClassInitialize();

    // IMFActivate
    STDMETHODIMP ActivateObject(REFIID iid, void** object) override;
    STDMETHODIMP ShutdownObject() override;
    STDMETHODIMP DetachObject() override;

    // IMFAttributes: all forwarded to attributes_.
    STDMETHODIMP GetItem(REFGUID key, PROPVARIANT* item) override { return attributes_->GetItem(key, item); }
    STDMETHODIMP GetItemType(REFGUID key, MF_ATTRIBUTE_TYPE* type) override { return attributes_->GetItemType(key, type); }
    STDMETHODIMP CompareItem(REFGUID key, REFPROPVARIANT item, BOOL* result) override { return attributes_->CompareItem(key, item, result); }
    STDMETHODIMP Compare(IMFAttributes* theirs, MF_ATTRIBUTES_MATCH_TYPE matchType, BOOL* result) override { return attributes_->Compare(theirs, matchType, result); }
    STDMETHODIMP GetUINT32(REFGUID key, UINT32* item) override { return attributes_->GetUINT32(key, item); }
    STDMETHODIMP GetUINT64(REFGUID key, UINT64* item) override { return attributes_->GetUINT64(key, item); }
    STDMETHODIMP GetDouble(REFGUID key, double* item) override { return attributes_->GetDouble(key, item); }
    STDMETHODIMP GetGUID(REFGUID key, GUID* item) override { return attributes_->GetGUID(key, item); }
    STDMETHODIMP GetStringLength(REFGUID key, UINT32* length) override { return attributes_->GetStringLength(key, length); }
    STDMETHODIMP GetString(REFGUID key, LPWSTR item, UINT32 bufferSize, UINT32* length) override { return attributes_->GetString(key, item, bufferSize, length); }
    STDMETHODIMP GetAllocatedString(REFGUID key, LPWSTR* item, UINT32* length) override { return attributes_->GetAllocatedString(key, item, length); }
    STDMETHODIMP GetBlobSize(REFGUID key, UINT32* size) override { return attributes_->GetBlobSize(key, size); }
    STDMETHODIMP GetBlob(REFGUID key, UINT8* buffer, UINT32 bufferSize, UINT32* size) override { return attributes_->GetBlob(key, buffer, bufferSize, size); }
    STDMETHODIMP GetAllocatedBlob(REFGUID key, UINT8** buffer, UINT32* size) override { return attributes_->GetAllocatedBlob(key, buffer, size); }
    STDMETHODIMP GetUnknown(REFGUID key, REFIID iid, LPVOID* object) override { return attributes_->GetUnknown(key, iid, object); }
    STDMETHODIMP SetItem(REFGUID key, REFPROPVARIANT item) override { return attributes_->SetItem(key, item); }
    STDMETHODIMP DeleteItem(REFGUID key) override { return attributes_->DeleteItem(key); }
    STDMETHODIMP DeleteAllItems() override { return attributes_->DeleteAllItems(); }
    STDMETHODIMP SetUINT32(REFGUID key, UINT32 item) override { return attributes_->SetUINT32(key, item); }
    STDMETHODIMP SetUINT64(REFGUID key, UINT64 item) override { return attributes_->SetUINT64(key, item); }
    STDMETHODIMP SetDouble(REFGUID key, double item) override { return attributes_->SetDouble(key, item); }
    STDMETHODIMP SetGUID(REFGUID key, REFGUID item) override { return attributes_->SetGUID(key, item); }
    STDMETHODIMP SetString(REFGUID key, LPCWSTR item) override { return attributes_->SetString(key, item); }
    STDMETHODIMP SetBlob(REFGUID key, const UINT8* buffer, UINT32 size) override { return attributes_->SetBlob(key, buffer, size); }
    STDMETHODIMP SetUnknown(REFGUID key, IUnknown* object) override { return attributes_->SetUnknown(key, object); }
    STDMETHODIMP LockStore() override { return attributes_->LockStore(); }
    STDMETHODIMP UnlockStore() override { return attributes_->UnlockStore(); }
    STDMETHODIMP GetCount(UINT32* count) override { return attributes_->GetCount(count); }
    STDMETHODIMP GetItemByIndex(UINT32 index, GUID* key, PROPVARIANT* item) override { return attributes_->GetItemByIndex(index, key, item); }
    STDMETHODIMP CopyAllItems(IMFAttributes* destination) override { return attributes_->CopyAllItems(destination); }

private:
    std::mutex mutex_;
    Microsoft::WRL::ComPtr<IMFAttributes> attributes_;
    Microsoft::WRL::ComPtr<MediaSource> source_;
};

}  // namespace cameratunnel
