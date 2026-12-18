#include "host/settings.h"

#include "common/files.h"
#include "common/log.h"

#include <windows.h>
#include <sddl.h>
#include <shlobj.h>

namespace cameratunnel {

namespace {

const wchar_t kSettingsKey[] = L"Software\\CameraTunnel";
const wchar_t kCameraValue[] = L"Camera";
const wchar_t kPausedValue[] = L"Paused";
const wchar_t kNotificationsValue[] = L"Notifications";
// What the user last chose with the panel's "Start when I sign in" switch.
// The sign-in entry itself says the same while it is there; this is for
// --install, which has to know that a missing entry is missing on purpose.
const wchar_t kStartAtSignInValue[] = L"StartAtSignIn";

const wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
// Where Task Manager and Settings record that the user switched a startup
// entry off: a binary value with the entry's name whose first byte is odd.
const wchar_t kStartupApprovedKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";
const wchar_t kRunValue[] = L"Camera Tunnel Host";
const wchar_t kExeName[] = L"cameratunnel-host.exe";

constexpr size_t kMaxCameraNameChars = 128;

bool ReadFlag(const wchar_t* name, bool fallback) {
    DWORD value = 0;
    DWORD size = sizeof value;
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, name, RRF_RT_REG_DWORD, nullptr, &value,
                     &size) != ERROR_SUCCESS) {
        return fallback;
    }
    return value == 0 ? false : value == 1 ? true : fallback;
}

bool WriteFlag(HKEY key, const wchar_t* name, bool value) {
    const DWORD data = value ? 1 : 0;
    return RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&data),
                          sizeof data) == ERROR_SUCCESS;
}

bool WriteString(HKEY key, const wchar_t* name, const std::wstring& value) {
    return RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                          static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t))) ==
           ERROR_SUCCESS;
}

}  // namespace

bool IsValidCameraName(const std::wstring& name) {
    if (name.empty() || name.size() > kMaxCameraNameChars) return false;
    for (const wchar_t c : name) {
        if (c < 0x20 || c == 0x7F) return false;
    }
    return true;
}

Settings LoadSettings() {
    Settings settings;
    wchar_t camera[kMaxCameraNameChars + 1] = L"";
    DWORD size = sizeof camera;
    // RegGetValue always returns a terminated string; a longer one fails with
    // ERROR_MORE_DATA and the default stays.
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, kCameraValue, RRF_RT_REG_SZ, nullptr, camera,
                     &size) == ERROR_SUCCESS &&
        IsValidCameraName(camera)) {
        settings.camera = camera;
    }
    settings.paused = ReadFlag(kPausedValue, settings.paused);
    settings.notifications = ReadFlag(kNotificationsValue, settings.notifications);
    return settings;
}

bool SaveSettings(const Settings& settings) {
    if (!IsValidCameraName(settings.camera)) return false;
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr,
                        &key, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    const bool camera = WriteString(key, kCameraValue, settings.camera);
    const bool paused = WriteFlag(key, kPausedValue, settings.paused);
    const bool notifications = WriteFlag(key, kNotificationsValue, settings.notifications);
    RegCloseKey(key);
    return camera && paused && notifications;
}

void DeleteSettings() {
    RegDeleteKeyW(HKEY_CURRENT_USER, kSettingsKey);
}

std::wstring OwnExePath() {
    wchar_t path[MAX_PATH] = L"";
    const DWORD length = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    if (length == 0 || length >= ARRAYSIZE(path)) return {};  // failed or cut short
    return path;
}

std::wstring DataDir() {
    std::wstring dir = L".";
    PWSTR base = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &base))) {
        dir = std::wstring(base) + L"\\CameraTunnel";
        CreateDirectoryW(dir.c_str(), nullptr);
    }
    CoTaskMemFree(base);
    return dir;
}

std::wstring InstallDir() {
    std::wstring dir;
    PWSTR base = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_UserProgramFiles, KF_FLAG_CREATE, nullptr, &base))) {
        dir = std::wstring(base) + L"\\Camera Tunnel";
    }
    CoTaskMemFree(base);
    return dir;
}

std::wstring InstalledExePath() {
    const std::wstring dir = InstallDir();
    return dir.empty() ? dir : dir + L"\\" + kExeName;
}

bool IsInstalledCopy() {
    return SameFile(OwnExePath(), InstalledExePath());
}

std::wstring CurrentUserSid() {
    std::wstring sid;
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return sid;
    alignas(TOKEN_USER) BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD size = 0;
    if (GetTokenInformation(token, TokenUser, buffer, sizeof buffer, &size)) {
        LPWSTR text = nullptr;
        if (ConvertSidToStringSidW(reinterpret_cast<const TOKEN_USER*>(buffer)->User.Sid, &text)) {
            sid = text;
            LocalFree(text);
        }
    }
    CloseHandle(token);
    return sid;
}

std::string PathForLog(const std::wstring& path) {
    // The longer one first: it lies inside the other.
    const struct {
        const KNOWNFOLDERID& id;
        const wchar_t* name;
    } folders[] = {{FOLDERID_LocalAppData, L"%LOCALAPPDATA%"}, {FOLDERID_Profile, L"%USERPROFILE%"}};
    for (const auto& folder : folders) {
        PWSTR base = nullptr;
        std::wstring prefix;
        if (SUCCEEDED(SHGetKnownFolderPath(folder.id, 0, nullptr, &base))) prefix = base;
        CoTaskMemFree(base);
        if (!prefix.empty() && path.size() > prefix.size() && path[prefix.size()] == L'\\' &&
            _wcsnicmp(path.c_str(), prefix.c_str(), prefix.size()) == 0) {
            return Utf8(folder.name + path.substr(prefix.size()));
        }
    }
    return Utf8(path);
}

bool AutostartEnabled() {
    if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ, nullptr, nullptr,
                     nullptr) != ERROR_SUCCESS) {
        return false;
    }
    BYTE approved[16] = {};
    DWORD size = sizeof approved;
    if (RegGetValueW(HKEY_CURRENT_USER, kStartupApprovedKey, kRunValue, RRF_RT_REG_BINARY, nullptr,
                     approved, &size) == ERROR_SUCCESS &&
        size >= 1 && (approved[0] & 1) != 0) {
        return false;  // switched off under Startup apps
    }
    return true;
}

bool SetAutostart(bool on, const std::wstring& exePath) {
    if (on) {
        if (!WriteAutostartEntry(exePath)) return false;
    } else {
        const LSTATUS status = RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue);
        if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND) return false;
    }
    // Only now, with the entry as asked, is the switch-off made under Startup
    // apps cleared: on must really be on, and a removed entry needs no flag.
    RegDeleteKeyValueW(HKEY_CURRENT_USER, kStartupApprovedKey, kRunValue);
    // Remembered for the next --install. If it cannot be written the entry
    // still is as asked; an install would then put it back, as it always did.
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr,
                        &key, nullptr) == ERROR_SUCCESS) {
        WriteFlag(key, kStartAtSignInValue, on);
        RegCloseKey(key);
    }
    return true;
}

bool AutostartWanted() {
    return ReadFlag(kStartAtSignInValue, true);
}

bool SetAutostartWanted(bool on) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key,
                        nullptr) != ERROR_SUCCESS) {
        return false;
    }
    const bool written = WriteFlag(key, kStartAtSignInValue, on);
    RegCloseKey(key);
    return written;
}

bool WriteAutostartEntry(const std::wstring& exePath) {
    if (exePath.empty() || exePath.find(L'"') != std::wstring::npos) return false;
    // Quoted: the path has spaces. With the switch: started without one, the
    // installed copy would open the panel at every sign-in.
    const std::wstring command = L"\"" + exePath + L"\" " + kRunSwitch;
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key,
                        nullptr) != ERROR_SUCCESS) {
        return false;
    }
    const bool written = WriteString(key, kRunValue, command);
    RegCloseKey(key);
    return written;
}

}  // namespace cameratunnel
