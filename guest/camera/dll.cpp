// DLL entry points for cameratunnel-guest.dll: COM class factory and
// registration. The DLL is loaded by the Windows camera service.
#include "guest/camera/activator.h"
#include "guest/camera/mf.h"
#include "guest/ids.h"

#include <mutex>
#include <string>

using namespace cameratunnel;

namespace {

HMODULE g_module = nullptr;

const wchar_t kClsidKey[] = L"Software\\Classes\\CLSID\\{81B6B2C1-1DFC-4739-B30E-BFE030910C63}";

// The log lives in %ProgramData%\CameraTunnel, which install-guest.cmd makes
// writable for LOCAL SERVICE. If it cannot be opened, logging is a no-op.
void EnsureLog() {
    static std::once_flag once;
    std::call_once(once, [] {
        wchar_t base[MAX_PATH] = L"C:\\ProgramData";
        GetEnvironmentVariableW(L"ProgramData", base, ARRAYSIZE(base));
        LogOpen(std::wstring(base) + L"\\CameraTunnel\\guest.log", false);
        wchar_t process[MAX_PATH] = L"?";
        GetModuleFileNameW(nullptr, process, ARRAYSIZE(process));
        Log("camera DLL loaded into %ls", process);
    });
}

// A single static factory; it is never destroyed, so it is not ref-counted.
class ClassFactory final : public IClassFactory {
public:
    STDMETHODIMP QueryInterface(REFIID iid, void** object) override {
        if (!object) return E_POINTER;
        if (iid == IID_IUnknown || iid == IID_IClassFactory) {
            *object = static_cast<IClassFactory*>(this);
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }

    STDMETHODIMP CreateInstance(IUnknown* outer, REFIID iid, void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        Microsoft::WRL::ComPtr<Activator> activator;
        CT_RETURN_IF_FAILED(Microsoft::WRL::MakeAndInitialize<Activator>(&activator));
        return activator.CopyTo(iid, object);
    }
    STDMETHODIMP LockServer(BOOL) override { return S_OK; }
};

ClassFactory g_factory;

LSTATUS SetString(HKEY key, const wchar_t* name, const std::wstring& value) {
    return RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                          static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) g_module = module;
    return TRUE;
}

// The DLL owns a receiver thread while streaming and is never worth
// unloading from the camera service, so it always stays loaded.
STDAPI DllCanUnloadNow() {
    return S_FALSE;
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID iid, LPVOID* object) {
    if (!object) return E_POINTER;
    *object = nullptr;
    if (clsid != kCameraClsid) return CLASS_E_CLASSNOTAVAILABLE;
    EnsureLog();
    return g_factory.QueryInterface(iid, object);
}

// A virtual camera's class must be registered machine-wide (HKLM): the
// camera service does not see per-user (HKCU) registrations.
STDAPI DllRegisterServer() {
    wchar_t path[MAX_PATH];
    const DWORD length = GetModuleFileNameW(g_module, path, ARRAYSIZE(path));
    if (length == 0 || length >= ARRAYSIZE(path)) return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);

    HKEY classKey = nullptr;
    LSTATUS status = RegCreateKeyExW(HKEY_LOCAL_MACHINE, kClsidKey, 0, nullptr, 0, KEY_WRITE,
                                     nullptr, &classKey, nullptr);
    if (status != ERROR_SUCCESS) return HRESULT_FROM_WIN32(status);
    status = SetString(classKey, nullptr, L"Camera Tunnel virtual camera");
    HKEY serverKey = nullptr;
    if (status == ERROR_SUCCESS) {
        status = RegCreateKeyExW(classKey, L"InprocServer32", 0, nullptr, 0, KEY_WRITE, nullptr,
                                 &serverKey, nullptr);
    }
    if (status == ERROR_SUCCESS) status = SetString(serverKey, nullptr, path);
    if (status == ERROR_SUCCESS) status = SetString(serverKey, L"ThreadingModel", L"Both");
    if (serverKey) RegCloseKey(serverKey);
    RegCloseKey(classKey);
    return HRESULT_FROM_WIN32(status);
}

STDAPI DllUnregisterServer() {
    const LSTATUS status = RegDeleteTreeW(HKEY_LOCAL_MACHINE, kClsidKey);
    return status == ERROR_FILE_NOT_FOUND ? S_OK : HRESULT_FROM_WIN32(status);
}
