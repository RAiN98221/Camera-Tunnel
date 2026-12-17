#include "guest/app/state.h"

#include "common/desktop_rights.h"
#include "common/protocol.h"
#include "guest/app/setup.h"
#include "guest/ids.h"

#include <mfapi.h>
#include <mfidl.h>
#include <wrl/client.h>

#include <vector>

namespace cameratunnel {

namespace {

// A startup entry that the user switched off under Startup apps has a binary
// value with its name here whose first byte is odd.
bool SwitchedOffInWindows(HKEY root) {
    BYTE approved[16] = {};
    DWORD size = sizeof approved;
    return RegGetValueW(root, kStartupApprovedKey, kRunValue, RRF_RT_REG_BINARY, nullptr, approved,
                        &size) == ERROR_SUCCESS &&
           size >= 1 && (approved[0] & 1) != 0;
}

}  // namespace

uint32_t FileVersionNumber(const std::wstring& path) {
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &ignored);
    if (size == 0 || size > 1024 * 1024) return 0;
    std::vector<BYTE> data(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) return 0;
    VS_FIXEDFILEINFO* info = nullptr;
    UINT length = 0;
    if (!VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &length) || !info ||
        length < sizeof *info) {
        return 0;
    }
    return VersionNumber(HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS),
                         HIWORD(info->dwFileVersionLS));
}

InstalledParts ReadInstalledParts() {
    InstalledParts parts;
    const std::wstring dll = InstalledDllPath();
    parts.dllPresent = FileExists(dll);
    if (parts.dllPresent) parts.version = FileVersionNumber(dll);

    wchar_t registeredPath[MAX_PATH * 2] = {};
    DWORD size = sizeof registeredPath;
    const std::wstring key = CameraClassKey() + L"\\InprocServer32";
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), nullptr, RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY,
                     nullptr, registeredPath, &size) == ERROR_SUCCESS) {
        parts.registered = SamePath(registeredPath, dll);
    }
    return parts;
}

bool IsCameraName(const wchar_t* name) {
    if (!name) return false;
    const size_t own = wcslen(kCameraName);
    if (wcsncmp(name, kCameraName, own) != 0) return false;
    if (name[own] == L'\0') return true;
    if (name[own] != L' ' || name[own + 1] != L'(') return false;
    // One note in brackets, up to the end.
    const wchar_t* close = wcspbrk(name + own + 2, L"()");
    return close && *close == L')' && close[1] == L'\0';
}

bool CameraListed(bool& listed) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IMFAttributes> attributes;
    if (FAILED(MFCreateAttributes(&attributes, 1)) ||
        FAILED(attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                                   MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID))) {
        return false;
    }
    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    if (FAILED(MFEnumDeviceSources(attributes.Get(), &devices, &count))) return false;
    bool found = false;
    for (UINT32 i = 0; i < count; ++i) {
        wchar_t* name = nullptr;
        UINT32 length = 0;
        if (SUCCEEDED(devices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name,
                                                     &length)) &&
            IsCameraName(name)) {
            found = true;
        }
        CoTaskMemFree(name);
        devices[i]->Release();
    }
    CoTaskMemFree(devices);
    listed = found;
    return true;
}

SignInSwitch TrayAtSignIn() {
    DWORD value = 1;
    DWORD size = sizeof value;
    RegGetValueW(HKEY_CURRENT_USER, kUserSettingsKey, kTrayAtSignInValue, RRF_RT_REG_DWORD, nullptr,
                 &value, &size);
    if (value == 0) return SignInSwitch::Off;
    if (SwitchedOffInWindows(HKEY_CURRENT_USER) || SwitchedOffInWindows(HKEY_LOCAL_MACHINE)) {
        return SignInSwitch::OffInWindows;
    }
    return SignInSwitch::On;
}

SignInChange SetTrayAtSignIn(bool on) {
    const DWORD value = on ? 1 : 0;
    if (RegSetKeyValueW(HKEY_CURRENT_USER, kUserSettingsKey, kTrayAtSignInValue, REG_DWORD, &value,
                        sizeof value) != ERROR_SUCCESS) {
        return SignInChange::Failed;
    }
    if (!on) return SignInChange::Done;
    // Switching it on here must really switch it on: the user's own switch-off
    // under Startup apps is cleared. The one for all users needs administrator
    // rights and is left for the user to change where they set it.
    RegDeleteKeyValueW(HKEY_CURRENT_USER, kStartupApprovedKey, kRunValue);
    if (SwitchedOffInWindows(HKEY_CURRENT_USER) || SwitchedOffInWindows(HKEY_LOCAL_MACHINE)) {
        return SignInChange::StillOffInWindows;
    }
    return SignInChange::Done;
}

void DeleteUserSettings() {
    RegDeleteKeyValueW(HKEY_CURRENT_USER, kUserSettingsKey, kTrayAtSignInValue);
    // The key itself only if nothing else is in it; RegDeleteKey leaves a key
    // that has subkeys, and one with other values is not ours alone.
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kUserSettingsKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return;
    }
    DWORD subkeys = 0, values = 0;
    const bool empty = RegQueryInfoKeyW(key, nullptr, nullptr, nullptr, &subkeys, nullptr, nullptr,
                                        &values, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS &&
                       subkeys == 0 && values == 0;
    RegCloseKey(key);
    if (empty) RegDeleteKeyW(HKEY_CURRENT_USER, kUserSettingsKey);
}

bool TrayIsRunning() {
    const HANDLE mutex = OpenMutexW(SYNCHRONIZE, FALSE, kTrayMutexName);
    if (!mutex) return false;
    CloseHandle(mutex);
    return true;
}

bool AskTrayToQuit(DWORD waitMs) {
    if (!TrayIsRunning()) return true;
    // Not from a copy with rights above the desktop's: the event's name can
    // be taken by any program in the session, and could be made to lead to an
    // event of something else. An install copes with a program file in use,
    // and the icon ends or is replaced by itself afterwards (tray.cpp).
    if (RunsAboveDesktop()) return false;
    const HANDLE quit = OpenEventW(EVENT_MODIFY_STATE, FALSE, kTrayQuitEventName);
    if (quit) {
        SetEvent(quit);
        CloseHandle(quit);
    }
    const ULONGLONG until = GetTickCount64() + waitMs;
    while (TrayIsRunning()) {
        if (GetTickCount64() >= until) return false;
        Sleep(50);
    }
    return true;
}

}  // namespace cameratunnel
