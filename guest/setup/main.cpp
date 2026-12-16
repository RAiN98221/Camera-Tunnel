// Camera Tunnel guest setup: adds or removes the virtual camera in Windows.
//
//   cameratunnel-guest-setup.exe install     run as administrator, after
//                                            regsvr32 cameratunnel-guest.dll
//   cameratunnel-guest-setup.exe uninstall
//
// The camera is created with system lifetime, so it survives reboots and
// nothing needs to run at logon in the VM.
#include <windows.h>

#include <mfapi.h>
#include <mfidl.h>
#include <mfvirtualcamera.h>
#include <wrl/client.h>

#include <cstdio>
#include <cwchar>

#include "guest/ids.h"

using Microsoft::WRL::ComPtr;
using namespace cameratunnel;

namespace {

int Fail(const wchar_t* what, HRESULT hr) {
    wprintf(L"FAILED: %ls (0x%08lX)\n", what, static_cast<unsigned long>(hr));
    if (hr == E_ACCESSDENIED) wprintf(L"Run this from an administrator Command Prompt.\n");
    return 1;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    const bool install = argc == 2 && wcscmp(argv[1], L"install") == 0;
    const bool uninstall = argc == 2 && wcscmp(argv[1], L"uninstall") == 0;
    if (!install && !uninstall) {
        wprintf(L"usage: cameratunnel-guest-setup install | uninstall\n");
        return 2;
    }

    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(hr)) return Fail(L"starting COM", hr);
    hr = MFStartup(MF_VERSION);
    if (FAILED(hr)) return Fail(L"starting Media Foundation", hr);

    int result = 0;
    {
        ComPtr<IMFVirtualCamera> camera;
        hr = MFCreateVirtualCamera(MFVirtualCameraType_SoftwareCameraSource,
                                   MFVirtualCameraLifetime_System, MFVirtualCameraAccess_AllUsers,
                                   kCameraName, kCameraClsidString, nullptr, 0, &camera);
        if (FAILED(hr)) {
            result = Fail(L"creating the virtual camera object", hr);
        } else if (install) {
            hr = camera->Start(nullptr);
            if (FAILED(hr)) {
                result = Fail(L"starting the virtual camera", hr);
            } else {
                wprintf(L"OK: camera \"%ls\" is installed.\n", kCameraName);
            }
        } else {
            hr = camera->Remove();
            if (FAILED(hr)) {
                result = Fail(L"removing the virtual camera", hr);
            } else {
                wprintf(L"OK: camera \"%ls\" is removed.\n", kCameraName);
            }
        }
    }
    MFShutdown();
    CoUninitialize();
    return result;
}
