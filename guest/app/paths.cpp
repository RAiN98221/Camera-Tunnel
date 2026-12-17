#include "guest/app/paths.h"

#include "guest/ids.h"

#include <knownfolders.h>
#include <shlobj.h>

namespace cameratunnel {

namespace {

std::wstring KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR raw = nullptr;
    std::wstring path;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &raw)) && raw) path = raw;
    CoTaskMemFree(raw);
    return path;
}

std::wstring Under(const std::wstring& folder, const wchar_t* name) {
    return folder.empty() ? folder : folder + L"\\" + name;
}

std::wstring FullPath(const std::wstring& path) {
    wchar_t full[MAX_PATH * 2];
    const DWORD length = GetFullPathNameW(path.c_str(), ARRAYSIZE(full), full, nullptr);
    return length == 0 || length >= ARRAYSIZE(full) ? path : std::wstring(full, length);
}

}  // namespace

std::wstring CameraClassKey() {
    return std::wstring(L"Software\\Classes\\CLSID\\") + kCameraClsidString;
}

std::wstring OwnExePath() {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length =
            GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (length == 0) return {};
        if (length < path.size()) {
            path.resize(length);
            return path;
        }
        if (path.size() >= 32768) return {};
        path.resize(path.size() * 2);
    }
}

std::wstring ProgramFilesDir() {
    return KnownFolder(FOLDERID_ProgramFiles);
}

std::wstring ProgramDataDir() {
    return KnownFolder(FOLDERID_ProgramData);
}

std::wstring InstallDir() {
    return Under(ProgramFilesDir(), kInstallFolderName);
}

std::wstring InstalledExePath() {
    return Under(InstallDir(), kAppExeName);
}

std::wstring InstalledDllPath() {
    return Under(InstallDir(), kCameraDllName);
}

std::wstring DataDir() {
    return Under(ProgramDataDir(), kDataFolderName);
}

std::wstring SetupLogPath() {
    return Under(DataDir(), kSetupLogName);
}

bool FileExists(const std::wstring& path) {
    const DWORD attributes =
        path.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool SamePath(const std::wstring& a, const std::wstring& b) {
    if (a.empty() || b.empty()) return false;
    const std::wstring fullA = FullPath(a);
    const std::wstring fullB = FullPath(b);
    return CompareStringOrdinal(fullA.c_str(), static_cast<int>(fullA.size()), fullB.c_str(),
                                static_cast<int>(fullB.size()), TRUE) == CSTR_EQUAL;
}

}  // namespace cameratunnel
