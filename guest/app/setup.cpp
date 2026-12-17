#include "guest/app/setup.h"

#include "common/admin_folder.h"
#include "common/log.h"
#include "common/version.h"
#include "guest/app/state.h"
#include "guest/ids.h"

#include <aclapi.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfvirtualcamera.h>
#include <sddl.h>
#include <wrl/client.h>

#include <vector>

namespace cameratunnel {

namespace {

using Microsoft::WRL::ComPtr;

// The Windows camera services. Both load the camera DLL; the monitor depends
// on the other, so it is stopped first.
const wchar_t* const kCameraServices[] = {L"FrameServerMonitor", L"FrameServer"};

constexpr DWORD kServiceStopWaitMs = 15'000;
constexpr DWORD kDllFreeWaitMs = 6'000;  // a stopped service's process takes a moment to go
constexpr DWORD kExeFreeWaitMs = 1'500;

// System and administrators: everything. LOCAL SERVICE (the camera service's
// account): modify for the files in it, to write the camera's log and move it
// to .old; on the folder itself the same without the right to delete or
// rename it. Users: read. "P" stops the rights ProgramData hands down (any
// user may create files) from applying.
const wchar_t kDataFolderSecurity[] =
    L"O:BAG:BAD:PAI(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;;0x1201bf;;;LS)(A;OICIIO;0x1301bf;;;LS)"
    L"(A;OICI;0x1200a9;;;BU)";

// The files this program and the camera DLL keep in the log folder.
const wchar_t* const kDataFiles[] = {L"setup.log", L"setup.log.old", L"guest.log", L"guest.log.old"};

bool IsLink(DWORD attributes) {
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

bool IsFolder(DWORD attributes) {
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool Gone(DWORD error) {
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

// Removes the entry itself. For a link that is the link, never what it points at.
bool RemoveEntry(const std::wstring& path, DWORD attributes) {
    return IsFolder(attributes) ? RemoveDirectoryW(path.c_str()) != 0
                                : DeleteFileW(path.c_str()) != 0;
}

bool DeleteIfThere(const std::wstring& path) {
    return DeleteFileW(path.c_str()) != 0 || Gone(GetLastError());
}

std::wstring UniqueSuffix() {
    return std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(GetCurrentProcessId());
}

// ---- the log folder -----------------------------------------------------------

bool OwnerIsTrusted(const std::wstring& path, bool orLocalService = false) {
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &owner,
                              nullptr, nullptr, nullptr, &descriptor) != ERROR_SUCCESS) {
        return false;
    }
    // The administrators group or the system, which is what a folder made
    // with administrator rights gets. Not a single account, not even the one
    // this runs as: its owner could give the folder other rights again later,
    // from a program without administrator rights.
    const bool trusted = owner && (IsWellKnownSid(owner, WinBuiltinAdministratorsSid) ||
                                   IsWellKnownSid(owner, WinLocalSystemSid) ||
                                   (orLocalService && IsWellKnownSid(owner, WinLocalServiceSid)));
    LocalFree(descriptor);
    return trusted;
}

// A log file that is a link, or has a second name somewhere else, could make
// what is written to it land in another file. Such a file is removed.
void RemoveIfLinked(const std::wstring& path) {
    const HANDLE file =
        CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                    FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    BY_HANDLE_FILE_INFORMATION info{};
    const bool suspect = GetFileInformationByHandle(file, &info) &&
                         (IsLink(info.dwFileAttributes) || IsFolder(info.dwFileAttributes) ||
                          info.nNumberOfLinks > 1);
    CloseHandle(file);
    if (suspect) RemoveEntry(path, info.dwFileAttributes);
}

}  // namespace

bool PrepareDataFolder(const std::wstring& dir, bool system) {
    if (dir.empty()) return false;
    DWORD attributes = GetFileAttributesW(dir.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES) {
        if (IsLink(attributes) || !IsFolder(attributes)) {
            // A link, or a file where the folder should be: removed, not followed.
            if (!RemoveEntry(dir, attributes)) return false;
            attributes = INVALID_FILE_ATTRIBUTES;
        } else if (system && !IsAdministratorsFolder(dir)) {
            // Not a folder as this installer makes it: made by someone else,
            // or by version 1.0, whose folder kept the rights ProgramData
            // hands down, so any user could add to it and could have changed
            // it. It is not entered, not even to empty it, and not put right
            // where it is: it is moved out of the way and a new folder takes
            // its place.
            const std::wstring aside = dir + L".untrusted-" + UniqueSuffix();
            if (!MoveFileExW(dir.c_str(), aside.c_str(), 0)) return false;
            attributes = INVALID_FILE_ATTRIBUTES;
        }
    }

    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (system && !ConvertStringSecurityDescriptorToSecurityDescriptorW(
                      kDataFolderSecurity, SDDL_REVISION_1, &descriptor, nullptr)) {
        return false;
    }
    // A folder that is kept is one an earlier install made with exactly these
    // rights, so it is used as it is; rights are only ever set on a folder at
    // the moment it is made.
    bool ready = true;
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        SECURITY_ATTRIBUTES security{sizeof security, descriptor, FALSE};
        // Fails if something appeared there again in the meantime; that is
        // not trusted either.
        ready = CreateDirectoryW(dir.c_str(), system ? &security : nullptr) != 0;
    }
    if (descriptor) LocalFree(descriptor);
    if (!ready) return false;

    // Only the system, administrators and LOCAL SERVICE can add to the
    // folder. What they left there is checked all the same: links go.
    WIN32_FIND_DATAW found{};
    const HANDLE find = FindFirstFileW((dir + L"\\*").c_str(), &found);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(found.cFileName, L".") == 0 || wcscmp(found.cFileName, L"..") == 0) continue;
            if (IsLink(found.dwFileAttributes)) {
                RemoveEntry(dir + L"\\" + found.cFileName, found.dwFileAttributes);
            }
        } while (FindNextFileW(find, &found));
        FindClose(find);
    }
    for (const wchar_t* name : kDataFiles) {
        const std::wstring path = dir + L"\\" + name;
        RemoveIfLinked(path);
        // A log file with any other owner than the camera service (LOCAL
        // SERVICE) or us: its owner could go on rewriting it.
        if (system && FileExists(path) && !OwnerIsTrusted(path, true)) DeleteFileW(path.c_str());
    }
    return true;
}

namespace {

// PrepareDataFolder for the real folder, tried for a few seconds: for after
// the camera services have been stopped, whose processes take a moment to go
// and to let go of the log they hold open in the folder.
bool PrepareDataFolderSoon(const std::wstring& dir) {
    const ULONGLONG until = GetTickCount64() + kDllFreeWaitMs;
    for (;;) {
        if (PrepareDataFolder(dir, true)) return true;
        if (GetTickCount64() >= until) return false;
        Sleep(250);
    }
}

// ---- services -------------------------------------------------------------------

void StopService(SC_HANDLE manager, const wchar_t* name, int depth) {
    const SC_HANDLE service = OpenServiceW(
        manager, name, SERVICE_STOP | SERVICE_QUERY_STATUS | SERVICE_ENUMERATE_DEPENDENTS);
    if (!service) {
        if (GetLastError() != ERROR_SERVICE_DOES_NOT_EXIST) {
            Log("service %s: cannot be opened (error %lu)", Utf8(name).c_str(), GetLastError());
        }
        return;
    }
    // Whatever depends on it has to stop first.
    if (depth < 3) {
        DWORD bytes = 0, count = 0;
        EnumDependentServicesW(service, SERVICE_ACTIVE, nullptr, 0, &bytes, &count);
        if (GetLastError() == ERROR_MORE_DATA && bytes != 0 && bytes < 64 * 1024) {
            std::vector<BYTE> buffer(bytes);
            auto* dependents = reinterpret_cast<ENUM_SERVICE_STATUSW*>(buffer.data());
            if (EnumDependentServicesW(service, SERVICE_ACTIVE, dependents, bytes, &bytes, &count)) {
                for (DWORD i = 0; i < count; ++i) {
                    StopService(manager, dependents[i].lpServiceName, depth + 1);
                }
            }
        }
    }
    SERVICE_STATUS status{};
    if (!ControlService(service, SERVICE_CONTROL_STOP, &status)) {
        const DWORD error = GetLastError();
        if (error != ERROR_SERVICE_NOT_ACTIVE) {
            Log("service %s: stop refused (error %lu)", Utf8(name).c_str(), error);
        }
        CloseServiceHandle(service);
        return;
    }
    const ULONGLONG until = GetTickCount64() + kServiceStopWaitMs;
    while (status.dwCurrentState != SERVICE_STOPPED && GetTickCount64() < until) {
        Sleep(200);
        if (!QueryServiceStatus(service, &status)) break;
    }
    Log("service %s: %s", Utf8(name).c_str(),
        status.dwCurrentState == SERVICE_STOPPED ? "stopped" : "did NOT stop in time");
    CloseServiceHandle(service);
}

void StopCameraServices() {
    const SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager) {
        Log("the service manager cannot be opened (error %lu)", GetLastError());
        return;
    }
    for (const wchar_t* name : kCameraServices) StopService(manager, name, 0);
    CloseServiceHandle(manager);
}

// ---- the camera in Windows --------------------------------------------------------

template <typename Work>
HRESULT WithMediaFoundation(Work work) {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(hr)) return hr;
    hr = MFStartup(MF_VERSION);
    if (SUCCEEDED(hr)) {
        hr = work();
        MFShutdown();
    }
    CoUninitialize();
    return hr;
}

HRESULT CreateCameraObject(ComPtr<IMFVirtualCamera>& camera) {
    // System lifetime: the camera stays until it is removed, across restarts,
    // with nothing of ours running. All users: every account in the VM sees it.
    return MFCreateVirtualCamera(MFVirtualCameraType_SoftwareCameraSource,
                                 MFVirtualCameraLifetime_System, MFVirtualCameraAccess_AllUsers,
                                 kCameraName, kCameraClsidString, nullptr, 0, &camera);
}

HRESULT AddCamera() {
    return WithMediaFoundation([] {
        ComPtr<IMFVirtualCamera> camera;
        HRESULT hr = CreateCameraObject(camera);
        if (SUCCEEDED(hr)) hr = camera->Start(nullptr);
        bool listed = false;
        if (SUCCEEDED(hr) && CameraListed(listed)) {
            Log("Windows %s the camera \"%s\"", listed ? "lists" : "does NOT list",
                Utf8(kCameraName).c_str());
        }
        return hr;
    });
}

// True if Windows reported the removal as done, or if it reported a failure
// and the camera is not in its list afterwards (what it answers when there
// was no camera is not documented). wasThere: whether it was in the list
// before.
bool RemoveCamera(bool* wasThere = nullptr) {
    bool removed = false;
    const HRESULT hr = WithMediaFoundation([&removed, wasThere] {
        if (wasThere) {
            bool before = false;
            *wasThere = CameraListed(before) && before;
        }
        ComPtr<IMFVirtualCamera> camera;
        HRESULT result = CreateCameraObject(camera);
        if (SUCCEEDED(result)) result = camera->Remove();
        Log("removing the camera from Windows: 0x%08lX", static_cast<unsigned long>(result));
        // What Windows answers when there was no camera is not documented, so
        // the list decides.
        // After a removal Windows reported as done, the list can take a few
        // seconds to follow; a camera Windows refused to remove stays listed
        // however long this waits.
        bool listed = false;
        bool known = false;
        const int looks = SUCCEEDED(result) ? 40 : 5;
        for (int i = 0; i < looks; ++i) {
            known = CameraListed(listed);
            if (!known || !listed) break;
            Sleep(200);
        }
        // When Windows says done, that decides: a list that follows late, or
        // another camera that carries the name, must not stop a removal.
        removed = SUCCEEDED(result) || (known && !listed);
        if (SUCCEEDED(result) && known && listed) {
            Log("Windows reported the camera removed, but its list still has a camera of this name");
        }
        return result;
    });
    if (!removed) Log("the camera is still there (0x%08lX)", static_cast<unsigned long>(hr));
    return removed;
}

// ---- files ------------------------------------------------------------------------

bool WriteNewFile(const std::wstring& path, const void* data, size_t size) {
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const BYTE* p = static_cast<const BYTE*>(data);
    bool ok = true;
    while (ok && size > 0) {
        const DWORD chunk = static_cast<DWORD>(size < (1u << 20) ? size : (1u << 20));
        DWORD written = 0;
        ok = WriteFile(file, p, chunk, &written, nullptr) && written == chunk;
        p += chunk;
        size -= chunk;
    }
    ok = ok && FlushFileBuffers(file);
    CloseHandle(file);
    if (!ok) DeleteFileW(path.c_str());
    return ok;
}

// Writes what the open file holds to a new file at `path`. The bytes come
// from the handle and not from a name: a name can be made to lead elsewhere.
bool CopyFromHandle(HANDLE source, const std::wstring& path) {
    LARGE_INTEGER start{};
    if (!SetFilePointerEx(source, start, nullptr, FILE_BEGIN)) return false;
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    std::vector<BYTE> buffer(64 * 1024);
    DWORD error = ERROR_SUCCESS;
    for (;;) {
        DWORD read = 0;
        if (!ReadFile(source, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr)) {
            error = GetLastError();
            break;
        }
        if (read == 0) break;  // the end
        DWORD written = 0;
        if (!WriteFile(file, buffer.data(), read, &written, nullptr) || written != read) {
            error = GetLastError();
            if (error == ERROR_SUCCESS) error = ERROR_WRITE_FAULT;
            break;
        }
    }
    if (error == ERROR_SUCCESS && !FlushFileBuffers(file)) error = GetLastError();
    CloseHandle(file);
    if (error != ERROR_SUCCESS) {
        DeleteFileW(path.c_str());
        SetLastError(error);
        return false;
    }
    return true;
}

// Moves `fresh` over `target`, waiting up to waitMs for a target that is in
// use. If it stays in use and moveOldAway is set, the old file is renamed out
// of the way instead (a running program can be renamed, not overwritten) and
// deleted at the next restart.
bool PutInPlace(const std::wstring& fresh, const std::wstring& target, DWORD waitMs,
                bool moveOldAway, bool system) {
    const ULONGLONG until = GetTickCount64() + waitMs;
    for (;;) {
        if (MoveFileExW(fresh.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
        const DWORD error = GetLastError();
        if ((error != ERROR_ACCESS_DENIED && error != ERROR_SHARING_VIOLATION) ||
            GetTickCount64() >= until) {
            break;
        }
        Sleep(250);
    }
    if (moveOldAway) {
        const std::wstring old = target + L".old-" + UniqueSuffix();
        if (MoveFileExW(target.c_str(), old.c_str(), 0)) {
            if (MoveFileExW(fresh.c_str(), target.c_str(), 0)) {
                if (system) MoveFileExW(old.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
                return true;
            }
            MoveFileExW(old.c_str(), target.c_str(), 0);  // put it back
        }
    }
    DeleteFileW(fresh.c_str());
    return false;
}

// What earlier installs left: old copies of the program that were in use when
// they were replaced, and files of a copy that did not finish.
void DeleteLeftovers(const std::wstring& dir) {
    for (const wchar_t* pattern : {L"\\*.old-*", L"\\*.new"}) {
        WIN32_FIND_DATAW found{};
        const HANDLE find = FindFirstFileW((dir + pattern).c_str(), &found);
        if (find == INVALID_HANDLE_VALUE) continue;
        do {
            if (!IsFolder(found.dwFileAttributes)) DeleteFileW((dir + L"\\" + found.cFileName).c_str());
        } while (FindNextFileW(find, &found));
        FindClose(find);
    }
}

// ---- registry ---------------------------------------------------------------------

bool SetValue(HKEY root, const std::wstring& key, const wchar_t* name, DWORD type, const void* data,
              DWORD bytes) {
    HKEY opened = nullptr;
    if (RegCreateKeyExW(root, key.c_str(), 0, nullptr, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr,
                        &opened, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    const bool ok = RegSetValueExW(opened, name, 0, type, static_cast<const BYTE*>(data), bytes) ==
                    ERROR_SUCCESS;
    RegCloseKey(opened);
    return ok;
}

bool SetString(HKEY root, const std::wstring& key, const wchar_t* name, const std::wstring& value) {
    return SetValue(root, key, name, REG_SZ, value.c_str(),
                    static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
}

bool SetNumber(HKEY root, const std::wstring& key, const wchar_t* name, DWORD value) {
    return SetValue(root, key, name, REG_DWORD, &value, sizeof value);
}

bool DeleteValue(HKEY root, const wchar_t* key, const wchar_t* name) {
    HKEY opened = nullptr;
    const LSTATUS status = RegOpenKeyExW(root, key, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, &opened);
    if (status != ERROR_SUCCESS) return Gone(static_cast<DWORD>(status));
    const LSTATUS deleted = RegDeleteValueW(opened, name);
    RegCloseKey(opened);
    return deleted == ERROR_SUCCESS || Gone(static_cast<DWORD>(deleted));
}

bool DeleteKeyTree(HKEY root, const std::wstring& key) {
    const LSTATUS status = RegDeleteTreeW(root, key.c_str());
    return status == ERROR_SUCCESS || Gone(static_cast<DWORD>(status));
}

std::wstring Quoted(const std::wstring& path) {
    return L"\"" + path + L"\"";
}

// What regsvr32 on the camera DLL would write. A virtual camera's class has
// to be registered for the whole machine: the camera service does not see a
// registration made for one user.
bool RegisterCamera(HKEY root, const std::wstring& dllPath) {
    const std::wstring key = CameraClassKey();
    const std::wstring server = key + L"\\InprocServer32";
    return SetString(root, key, nullptr, L"Camera Tunnel virtual camera") &&
           SetString(root, server, nullptr, dllPath) &&
           SetString(root, server, L"ThreadingModel", L"Both");
}

ULONGLONG FileBytes(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info)) return 0;
    return (static_cast<ULONGLONG>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
}

bool WriteEntries(HKEY root, const std::wstring& exePath, const std::wstring& installDir,
                  ULONGLONG installedBytes) {
    // The tray icon, at every user's sign-in. Each user can switch it off
    // (state.h); the camera does not depend on it.
    const std::wstring tray = Quoted(exePath) + L" " + kSwitchTray + L" " + kSwitchSignIn;
    if (!SetString(root, kRunKey, kRunValue, tray)) return false;

    // "Installed apps" in Settings.
    const std::wstring key = kUninstallKey;
    return SetString(root, key, L"DisplayName", L"Camera Tunnel") &&
           SetString(root, key, L"DisplayVersion", L"" CAMERATUNNEL_VERSION_STRING) &&
           SetString(root, key, L"Publisher", L"Camera Tunnel") &&
           SetString(root, key, L"InstallLocation", installDir) &&
           SetString(root, key, L"DisplayIcon", exePath + L",0") &&
           SetString(root, key, L"UninstallString", Quoted(exePath) + L" " + kSwitchUninstall) &&
           SetNumber(root, key, L"EstimatedSize", static_cast<DWORD>(installedBytes / 1024)) &&
           SetNumber(root, key, L"NoModify", 1) && SetNumber(root, key, L"NoRepair", 1);
}

bool UsablePath(const std::wstring& path) {
    return !path.empty() && path.find(L'"') == std::wstring::npos;
}

}  // namespace

SetupTargets RealTargets() {
    return SetupTargets{InstallDir(), DataDir(), HKEY_LOCAL_MACHINE, true};
}

const wchar_t* SetupResultText(SetupResult result) {
    switch (result) {
        case SetupResult::Ok: return L"";
        case SetupResult::DataFolder:
            return L"the log folder could not be prepared. Close any app that is using the "
                   L"camera and try again";
        case SetupResult::OwnFile:
            return L"this program's own file could not be read. Copy cameratunnel-guest.exe into "
                   L"this VM (to the Desktop, for example) and start it from there";
        case SetupResult::CopyFiles:
            return L"the files could not be put in place. Close any app that is using the camera "
                   L"and try again";
        case SetupResult::Register: return L"the camera could not be registered";
        case SetupResult::AddCamera: return L"Windows did not accept the camera";
        case SetupResult::Entries: return L"the sign-in and Installed apps entries could not be written";
        case SetupResult::RemoveCamera: return L"Windows did not remove the camera";
        case SetupResult::RemoveRegistry: return L"the registration could not be removed";
        case SetupResult::RemoveFiles: return L"some files could not be removed";
        case SetupResult::Declined: return L"the administrator prompt was not approved";
        case SetupResult::NotStarted: return L"the installer could not be started";
        case SetupResult::NotElevated: return L"administrator rights are needed";
    }
    return L"an unknown problem";
}

bool SetupResultHasLog(SetupResult result) {
    switch (result) {
        case SetupResult::DataFolder:   // the log lives in that folder
        case SetupResult::OwnFile:      // found out before the log is opened, mostly
        case SetupResult::Declined:
        case SetupResult::NotStarted:
        case SetupResult::NotElevated:
            return false;
        default:
            // Remove goes ahead without a log when the folder cannot be
            // trusted; the file a message points to must be one this
            // installer wrote.
            return IsAdministratorsFolder(DataDir()) && FileExists(SetupLogPath());
    }
}

bool IsElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    const bool elevated =
        GetTokenInformation(token, TokenElevation, &elevation, sizeof elevation, &size) &&
        elevation.TokenIsElevated != 0;
    CloseHandle(token);
    return elevated;
}

HANDLE HoldOwnProgramFile(const std::wstring& path) {
    // Shared for reading only: while this is open nobody can rename, delete
    // or write the file.
    // A file that was just downloaded may be open elsewhere for a moment (a
    // virus scanner, a sync program), so this waits a little for it.
    HANDLE held = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 20; ++attempt) {
        held = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
        if (held != INVALID_HANDLE_VALUE || GetLastError() != ERROR_SHARING_VIOLATION) break;
        Sleep(150);
    }
    if (held == INVALID_HANDLE_VALUE) return held;

    // Windows knows the running file's present name even after a rename. The
    // two are compared as files, not as spellings of a path.
    bool same = false;
    std::vector<wchar_t> running(32768);
    DWORD length = static_cast<DWORD>(running.size());
    if (QueryFullProcessImageNameW(GetCurrentProcess(), 0, running.data(), &length)) {
        const HANDLE image =
            CreateFileW(running.data(), FILE_READ_ATTRIBUTES,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                        FILE_ATTRIBUTE_NORMAL, nullptr);
        if (image != INVALID_HANDLE_VALUE) {
            BY_HANDLE_FILE_INFORMATION a{}, b{};
            same = GetFileInformationByHandle(held, &a) && GetFileInformationByHandle(image, &b) &&
                   a.dwVolumeSerialNumber == b.dwVolumeSerialNumber &&
                   a.nFileIndexHigh == b.nFileIndexHigh && a.nFileIndexLow == b.nFileIndexLow;
            CloseHandle(image);
        }
    }
    if (!same) {
        CloseHandle(held);
        return INVALID_HANDLE_VALUE;
    }
    return held;
}

SetupResult Install(const SetupTargets& targets, const std::wstring& sourceExe, const void* dll,
                    size_t dllSize, HANDLE heldSource) {
    if (!UsablePath(targets.installDir) || !UsablePath(targets.dataDir) || !targets.registryRoot) {
        return SetupResult::DataFolder;
    }
    bool folderReady = PrepareDataFolder(targets.dataDir, targets.system);
    if (!folderReady && targets.system) {
        // A folder that has to be moved aside (version 1.0's, at the first
        // update) cannot be while the camera service has its log open in it.
        StopCameraServices();
        folderReady = PrepareDataFolderSoon(targets.dataDir);
    }
    if (!folderReady) return SetupResult::DataFolder;
    LogOpen(targets.dataDir + L"\\" + kSetupLogName, false);
    Log("installing Camera Tunnel %s", CAMERATUNNEL_VERSION_STRING);
    if (!dll || dllSize == 0 || !FileExists(sourceExe)) {
        Log("FAILED: the program's own file or the camera DLL inside it is missing");
        return SetupResult::OwnFile;
    }

    const std::wstring exePath = targets.installDir + L"\\" + kAppExeName;
    const std::wstring dllPath = targets.installDir + L"\\" + kCameraDllName;

    bool hadCamera = false;
    if (targets.system) {
        // An earlier version's camera goes first, then the services that hold
        // its DLL. Neither failing is a reason to stop: if the DLL is still
        // held, putting the new one in place fails and says so.
        RemoveCamera(&hadCamera);
        StopCameraServices();
    }
    // An update that fails must not cost the user a camera that worked: while
    // a camera DLL and its registration are still there, the camera is added
    // to Windows again before giving up.
    const auto failed = [&targets, &hadCamera](SetupResult result) {
        if (targets.system && hadCamera) {
            const InstalledParts parts = ReadInstalledParts();
            if (parts.registered && parts.dllPresent) {
                const HRESULT hr = AddCamera();
                Log("the camera that was there before was %s (0x%08lX)",
                    SUCCEEDED(hr) ? "added again" : "NOT added again", static_cast<unsigned long>(hr));
            }
        }
        return result;
    };

    // Program Files lets only administrators create this folder, so one that
    // exists is ours; a link there would still not be followed.
    if (!CreateDirectoryW(targets.installDir.c_str(), nullptr) &&
        GetLastError() != ERROR_ALREADY_EXISTS) {
        Log("FAILED: cannot create the install folder (error %lu)", GetLastError());
        return failed(SetupResult::CopyFiles);
    }
    const DWORD folder = GetFileAttributesW(targets.installDir.c_str());
    if (!IsFolder(folder) || IsLink(folder)) {
        Log("FAILED: the install folder is not an ordinary folder");
        return failed(SetupResult::CopyFiles);
    }
    DeleteLeftovers(targets.installDir);

    if (!WriteNewFile(dllPath + L".new", dll, dllSize) ||
        !PutInPlace(dllPath + L".new", dllPath, kDllFreeWaitMs, false, targets.system)) {
        Log("FAILED: the camera DLL could not be put in place (error %lu)", GetLastError());
        return failed(SetupResult::CopyFiles);
    }
    // This program itself, unless it is the installed copy that is running.
    // Compared as files: the same file can be reached under more than one
    // spelling of its path, and copying a file onto itself fails.
    if (!SameFile(sourceExe, exePath)) {
        HANDLE opened = INVALID_HANDLE_VALUE;
        if (heldSource == INVALID_HANDLE_VALUE) {
            opened = CreateFileW(sourceExe.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                 nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            heldSource = opened;
        }
        const bool copied =
            heldSource != INVALID_HANDLE_VALUE && CopyFromHandle(heldSource, exePath + L".new");
        const DWORD copyError = GetLastError();
        if (opened != INVALID_HANDLE_VALUE) CloseHandle(opened);
        SetLastError(copyError);
        if (!copied ||
            !PutInPlace(exePath + L".new", exePath, kExeFreeWaitMs, true, targets.system)) {
            Log("FAILED: the program could not be put in place (error %lu)", GetLastError());
            return failed(SetupResult::CopyFiles);
        }
    }
    DeleteIfThere(targets.installDir + L"\\" + kOldSetupExeName);
    Log("files are in place");

    if (!RegisterCamera(targets.registryRoot, dllPath)) {
        Log("FAILED: registering the camera's class");
        return failed(SetupResult::Register);
    }
    if (targets.system) {
        const HRESULT hr = AddCamera();
        if (FAILED(hr)) {
            Log("FAILED: adding the camera to Windows (0x%08lX)", static_cast<unsigned long>(hr));
            return SetupResult::AddCamera;
        }
    }
    if (!WriteEntries(targets.registryRoot, exePath, targets.installDir,
                      FileBytes(exePath) + FileBytes(dllPath))) {
        Log("FAILED: writing the sign-in and Installed apps entries");
        return SetupResult::Entries;
    }
    Log("installed");
    return SetupResult::Ok;
}

SetupResult Uninstall(const SetupTargets& targets) {
    if (!UsablePath(targets.installDir) || !UsablePath(targets.dataDir) || !targets.registryRoot) {
        return SetupResult::DataFolder;
    }
    // A log only if the folder can be trusted; removing goes ahead either way.
    bool folderReady = PrepareDataFolder(targets.dataDir, targets.system);
    if (folderReady) LogOpen(targets.dataDir + L"\\" + kSetupLogName, false);
    Log("removing Camera Tunnel");

    if (targets.system) {
        // The camera first, and nothing else if Windows keeps it: with the
        // rest gone, a camera that is still listed could not be removed later.
        if (!RemoveCamera()) return SetupResult::RemoveCamera;
        StopCameraServices();
        if (!folderReady) {
            // The camera service had its log open in a folder that has to be
            // moved aside; now it has not.
            folderReady = PrepareDataFolderSoon(targets.dataDir);
            if (folderReady) {
                LogOpen(targets.dataDir + L"\\" + kSetupLogName, false);
                Log("removing Camera Tunnel: the camera is removed from Windows");
            }
        }
    }

    // Each of the four, whatever happens to the others: one that cannot be
    // deleted must not leave the sign-in entry of a program that is going.
    SetupResult result = SetupResult::Ok;
    const bool classGone = DeleteKeyTree(targets.registryRoot, CameraClassKey());
    const bool runGone = DeleteValue(targets.registryRoot, kRunKey, kRunValue);
    const bool approvedGone = DeleteValue(targets.registryRoot, kStartupApprovedKey, kRunValue);
    const bool listedGone = DeleteKeyTree(targets.registryRoot, kUninstallKey);
    if (!classGone || !runGone || !approvedGone || !listedGone) {
        Log("FAILED: removing the registry entries (camera class %s, sign-in entry %s, its "
            "switch %s, Installed apps entry %s)",
            classGone ? "gone" : "NOT removed", runGone ? "gone" : "NOT removed",
            approvedGone ? "gone" : "NOT removed", listedGone ? "gone" : "NOT removed");
        result = SetupResult::RemoveRegistry;
    }

    // Files by name: only what an install put there.
    const std::wstring exePath = targets.installDir + L"\\" + kAppExeName;
    const std::wstring dllPath = targets.installDir + L"\\" + kCameraDllName;
    bool filesGone = true;
    const ULONGLONG until = GetTickCount64() + kDllFreeWaitMs;
    while (!DeleteIfThere(dllPath)) {
        if (GetTickCount64() >= until) {
            Log("FAILED: the camera DLL is still in use (error %lu)", GetLastError());
            filesGone = false;
            break;
        }
        Sleep(250);
    }
    DeleteIfThere(targets.installDir + L"\\" + kOldSetupExeName);
    DeleteLeftovers(targets.installDir);
    if (!DeleteIfThere(exePath)) {
        // In use: it is this program, or a tray icon or window of another
        // user. A running program can be renamed, so it gets a name nothing
        // else uses and is deleted at the next restart. (Not left under its
        // own name: a delete at restart would then also hit a new install.)
        const std::wstring old = exePath + L".old-" + UniqueSuffix();
        if (MoveFileExW(exePath.c_str(), old.c_str(), 0)) {
            if (targets.system) MoveFileExW(old.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
            Log("the program is in use; it is deleted at the next restart");
        } else {
            Log("FAILED: the program could not be removed (error %lu)", GetLastError());
            filesGone = false;
        }
    }
    if (!RemoveDirectoryW(targets.installDir.c_str()) && !Gone(GetLastError()) && targets.system) {
        MoveFileExW(targets.installDir.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    }
    if (!filesGone && result == SetupResult::Ok) result = SetupResult::RemoveFiles;

    if (result == SetupResult::Ok && folderReady) {
        // The log folder last, and only when all went well: otherwise the log
        // is what says why not. Our own files by name; the folder goes if
        // nothing else is in it. A folder that could not be prepared is not
        // touched: it may be a link, or someone else's.
        Log("removed");
        LogClose();
        for (const wchar_t* name : kDataFiles) DeleteIfThere(targets.dataDir + L"\\" + name);
        RemoveDirectoryW(targets.dataDir.c_str());
    }
    return result;
}

}  // namespace cameratunnel
