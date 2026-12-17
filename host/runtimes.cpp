#include "host/runtimes.h"

#include <windows.h>
#include <appmodel.h>
#include <shlobj.h>

#include <cwctype>

namespace cameratunnel {

namespace {

const wchar_t kDotNetInstallKey[] = L"SOFTWARE\\dotnet\\Setup\\InstalledVersions\\x64";

bool pretendNoDotNet = false;
bool pretendNoAppRuntime = false;
std::wstring pretendWord;

bool IsFolder(const std::wstring& path) {
    const DWORD attributes = path.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool IsFile(const std::wstring& path) {
    const DWORD attributes = path.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::wstring Environment(const wchar_t* name) {
    wchar_t value[MAX_PATH] = {};
    const DWORD length = GetEnvironmentVariableW(name, value, ARRAYSIZE(value));
    return length > 0 && length < ARRAYSIZE(value) ? std::wstring(value, length) : std::wstring();
}

std::wstring WithoutTrailingSlash(std::wstring path) {
    while (path.size() > 3 && (path.back() == L'\\' || path.back() == L'/')) path.pop_back();
    return path;
}

// "11.0.1" -> 11, true. Anything with a letter or a dash in it (a preview)
// or without three numbers is not a release.
bool ReleaseMajor(const std::wstring& name, int* major) {
    int parts = 0;
    int first = 0;
    bool digits = false;
    for (const wchar_t c : name) {
        if (c >= L'0' && c <= L'9') {
            if (parts == 0) {
                first = first * 10 + (c - L'0');
                if (first > 1000) return false;
            }
            digits = true;
        } else if (c == L'.' && digits) {
            ++parts;
            digits = false;
        } else {
            return false;
        }
    }
    if (!digits || parts != 2) return false;
    *major = first;
    return true;
}

}  // namespace

std::vector<std::wstring> DotNetRoots() {
    std::vector<std::wstring> roots;
    // Each folder once (usually the registry names %ProgramFiles%\dotnet as well).
    const auto add = [&roots](const std::wstring& root) {
        for (const std::wstring& known : roots) {
            if (CompareStringOrdinal(known.c_str(), -1, root.c_str(), -1, TRUE) == CSTR_EQUAL) return;
        }
        roots.push_back(root);
    };
    for (const wchar_t* name : {L"DOTNET_ROOT_X64", L"DOTNET_ROOT"}) {
        const std::wstring value = Environment(name);
        if (!value.empty()) add(WithoutTrailingSlash(value));
    }
    wchar_t location[MAX_PATH] = {};
    DWORD size = sizeof location;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, kDotNetInstallKey, L"InstallLocation",
                     RRF_RT_REG_SZ | RRF_SUBKEY_WOW6432KEY, nullptr, location, &size) == ERROR_SUCCESS &&
        location[0] != L'\0') {
        add(WithoutTrailingSlash(location));
    }
    PWSTR programFiles = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFilesX64, 0, nullptr, &programFiles))) {
        add(std::wstring(programFiles) + L"\\dotnet");
    }
    CoTaskMemFree(programFiles);
    return roots;
}

std::vector<std::wstring> DotNetVersions(const std::wstring& root, bool* ok) {
    *ok = true;
    std::vector<std::wstring> versions;
    const std::wstring folder = root + L"\\shared\\Microsoft.NETCore.App";
    if (!IsFolder(folder)) return versions;
    WIN32_FIND_DATAW found;
    const HANDLE find = FindFirstFileW((folder + L"\\*").c_str(), &found);
    if (find == INVALID_HANDLE_VALUE) {
        *ok = false;  // there, but not readable
        return versions;
    }
    do {
        const std::wstring name = found.cFileName;
        if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && name != L"." && name != L"..") {
            versions.push_back(name);
        }
    } while (FindNextFileW(find, &found) && versions.size() < 1000);
    FindClose(find);
    return versions;
}

bool HasDotNetRelease(const std::vector<std::wstring>& versionFolders, int major) {
    for (const std::wstring& name : versionFolders) {
        int found = 0;
        if (ReleaseMajor(name, &found) && found == major) return true;
    }
    return false;
}

std::vector<std::wstring> PackagesOfFamily(const wchar_t* family, bool* ok) {
    *ok = false;
    std::vector<std::wstring> names;
    UINT32 count = 0;
    UINT32 length = 0;
    LONG result = GetPackagesByPackageFamily(family, &count, nullptr, &length, nullptr);
    if (result == ERROR_SUCCESS && count == 0) {
        *ok = true;  // asked, and there are none
        return names;
    }
    if (result != ERROR_INSUFFICIENT_BUFFER || count == 0 || count > 1000 || length == 0 ||
        length > 1000000) {
        return names;
    }
    std::vector<PWSTR> pointers(count);
    std::vector<wchar_t> buffer(length);
    result = GetPackagesByPackageFamily(family, &count, pointers.data(), &length, buffer.data());
    if (result != ERROR_SUCCESS || count > pointers.size()) return names;
    for (UINT32 i = 0; i < count; ++i) {
        if (pointers[i]) names.push_back(pointers[i]);
    }
    *ok = true;
    return names;
}

bool HasAppRuntime(const std::vector<std::wstring>& packageFullNames, uint64_t minimum) {
    for (const std::wstring& name : packageFullNames) {
        UINT32 length = 0;
        if (PackageIdFromFullName(name.c_str(), PACKAGE_INFORMATION_BASIC, &length, nullptr) !=
                ERROR_INSUFFICIENT_BUFFER ||
            length < sizeof(PACKAGE_ID) || length > 65536) {
            continue;
        }
        std::vector<BYTE> buffer(length);
        if (PackageIdFromFullName(name.c_str(), PACKAGE_INFORMATION_BASIC, &length, buffer.data()) !=
            ERROR_SUCCESS) {
            continue;
        }
        const auto* id = reinterpret_cast<const PACKAGE_ID*>(buffer.data());
        if (id->processorArchitecture == PROCESSOR_ARCHITECTURE_AMD64 && id->version.Version >= minimum) {
            return true;
        }
    }
    return false;
}

PanelCheck CheckPanel(const std::wstring& hostExePath) {
    PanelCheck check;
    const size_t slash = hostExePath.find_last_of(L'\\');
    check.folder = slash != std::wstring::npos &&
                   IsFile(hostExePath.substr(0, slash + 1) + L"panel\\CameraTunnel.Panel.exe");

    // .NET: present if any place .NET's launcher may look holds a release 11.
    // Not only the first: a wrong "missing" costs more than a wrong "present".
    check.dotNet = false;
    for (const std::wstring& root : DotNetRoots()) {
        bool readable = true;
        const std::vector<std::wstring> versions = DotNetVersions(root, &readable);
        if (!readable || HasDotNetRelease(versions, kDotNetMajor)) {
            check.dotNet = true;
            break;
        }
    }

    bool asked = false;
    const std::vector<std::wstring> packages = PackagesOfFamily(kAppRuntimeFamily, &asked);
    check.appRuntime = !asked || HasAppRuntime(packages, kAppRuntimeMinimum);

    if (pretendNoDotNet) check.dotNet = false;
    if (pretendNoAppRuntime) check.appRuntime = false;
    return check;
}

bool PretendRuntimes(const std::wstring& word) {
    if (word != L"ok" && word != L"missing" && word != L"net" && word != L"war") return false;
    pretendWord = word;
    pretendNoDotNet = word == L"missing" || word == L"net";
    pretendNoAppRuntime = word == L"missing" || word == L"war";
    return true;
}

const std::wstring& PretendedRuntimes() { return pretendWord; }

}  // namespace cameratunnel
