#include "host/install.h"

#include "common/files.h"
#include "common/log.h"
#include "common/version.h"
#include "host/settings.h"

#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <vector>

namespace cameratunnel {

namespace {

const wchar_t kShortcutName[] = L"Camera Tunnel.lnk";
const wchar_t kPipeName[] = L"\\\\.\\pipe\\CameraTunnelHost";  // host/control.cpp

std::wstring FolderOf(const std::wstring& file) {
    const size_t slash = file.find_last_of(L'\\');
    return slash == std::wstring::npos ? std::wstring() : file.substr(0, slash);
}

bool Exists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

constexpr int kMaxTreeDepth = 8;  // the panel folder is flat; this only bounds the walk

// Deletes a folder and everything in it. A link to another folder is removed
// as a link; what it points to is never entered. True if nothing is left.
bool DeleteTree(const std::wstring& dir, int depth = 0) {
    const DWORD attributes = GetFileAttributesW(dir.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) return true;  // nothing there
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) return DeleteFileW(dir.c_str()) != 0;
    if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0 && depth < kMaxTreeDepth) {
        WIN32_FIND_DATAW found;
        const HANDLE find = FindFirstFileW((dir + L"\\*").c_str(), &found);
        if (find != INVALID_HANDLE_VALUE) {
            do {
                const std::wstring name = found.cFileName;
                if (name == L"." || name == L"..") continue;
                const std::wstring path = dir + L"\\" + name;
                if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                    DeleteTree(path, depth + 1);
                } else {
                    if (found.dwFileAttributes & FILE_ATTRIBUTE_READONLY) {
                        SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
                    }
                    DeleteFileW(path.c_str());
                }
            } while (FindNextFileW(find, &found));
            FindClose(find);
        }
    }
    return RemoveDirectoryW(dir.c_str()) != 0;  // fails if anything could not be deleted
}

// Copies the files and folders in `from` into `to`, except the top-level file
// named by `skip`. Links are not followed. False, with `failed` set to the
// path, at the first thing that cannot be copied.
bool CopyTree(const std::wstring& from, const std::wstring& to, const wchar_t* skip,
              std::wstring& failed, int depth = 0) {
    if (!CreateDirectoryW(to.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        failed = to;
        return false;
    }
    WIN32_FIND_DATAW found;
    const HANDLE find = FindFirstFileW((from + L"\\*").c_str(), &found);
    if (find == INVALID_HANDLE_VALUE) {
        failed = from;
        return false;
    }
    bool ok = true;
    do {
        const std::wstring name = found.cFileName;
        if (name == L"." || name == L"..") continue;
        if (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        if (skip && _wcsicmp(name.c_str(), skip) == 0) continue;
        const std::wstring source = from + L"\\" + name;
        const std::wstring target = to + L"\\" + name;
        if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            ok = depth < kMaxTreeDepth && CopyTree(source, target, nullptr, failed, depth + 1);
            if (!ok && failed.empty()) failed = source;
        } else if (!CopyFileW(source.c_str(), target.c_str(), FALSE)) {
            failed = target;
            ok = false;
        }
    } while (ok && FindNextFileW(find, &found));
    FindClose(find);
    return ok;
}

enum class PanelRemoval { Gone, InUse, Incomplete };

// Removes an installed panel folder. The panel's program file goes first: it
// cannot be deleted while a panel is open, and in that case nothing else is
// touched, so an open panel is never left with half its files. `error` is the
// Windows error when the program file is in use.
PanelRemoval RemovePanel(const std::wstring& panelDir, DWORD& error) {
    // If the folder is a link to somewhere else, only the link goes; nothing
    // is deleted through it.
    const DWORD attributes = GetFileAttributesW(panelDir.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        return DeleteTree(panelDir) ? PanelRemoval::Gone : PanelRemoval::Incomplete;
    }
    const std::wstring exe = panelDir + L"\\" + kPanelExe;
    bool exeGone = false;
    for (int attempt = 0; attempt < 30 && !exeGone; ++attempt) {  // an open panel closes by itself
        exeGone = DeleteFileW(exe.c_str()) != 0;
        if (exeGone) break;
        error = GetLastError();
        exeGone = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
        if (!exeGone) Sleep(100);
    }
    if (!exeGone) return PanelRemoval::InUse;
    return DeleteTree(panelDir) ? PanelRemoval::Gone : PanelRemoval::Incomplete;
}

// Makes the installed panel the same as the one beside this program: replaced
// if this build has one, removed if it has not, so the panel and the host
// program are always from the same build. The host program works without the
// panel (the icon's menu does everything), so a failure here is reported but
// does not stop the install.
bool InstallPanel(const std::wstring& fromDir, const std::wstring& toDir) {
    const std::wstring from = fromDir + L"\\" + kPanelFolder;
    const std::wstring to = toDir + L"\\" + kPanelFolder;
    const std::wstring toExe = to + L"\\" + kPanelExe;

    // The program file comes back last, so a half-copied folder never has a
    // program file in it to start.
    DWORD error = 0;
    switch (RemovePanel(to, error)) {
        case PanelRemoval::Gone:
            break;
        case PanelRemoval::InUse:
            Log("install: the panel was NOT replaced; its program file is in use (error %lu). "
                "Close the panel and run --install again",
                error);
            return false;
        case PanelRemoval::Incomplete:
            Log("install: the old panel could not be removed completely from %s",
                PathForLog(to).c_str());
            return false;
    }
    if (!Exists(from + L"\\" + kPanelExe)) {
        Log("install: this build has no panel (run scripts\\build-panel.cmd to build it); "
            "the icon's menu still does everything");
        return true;
    }
    std::wstring failed;
    if (!CopyTree(from, to, kPanelExe, failed) ||
        !CopyFileW((from + L"\\" + kPanelExe).c_str(), toExe.c_str(), FALSE)) {
        error = GetLastError();
        if (failed.empty()) failed = toExe;
        Log("install: the panel could not be copied (%s, error %lu)", PathForLog(failed).c_str(),
            error);
        DeleteFileW(toExe.c_str());
        return false;
    }
    return true;
}

ULONGLONG FileBytes(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info)) return 0;
    return (static_cast<ULONGLONG>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
}

// The size of everything in a folder. Links are not followed.
ULONGLONG TreeBytes(const std::wstring& dir, int depth = 0) {
    ULONGLONG total = 0;
    WIN32_FIND_DATAW found;
    const HANDLE find = FindFirstFileW((dir + L"\\*").c_str(), &found);
    if (find == INVALID_HANDLE_VALUE) return 0;
    do {
        const std::wstring name = found.cFileName;
        if (name == L"." || name == L"..") continue;
        if (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth < kMaxTreeDepth) total += TreeBytes(dir + L"\\" + name, depth + 1);
        } else {
            total += (static_cast<ULONGLONG>(found.nFileSizeHigh) << 32) | found.nFileSizeLow;
        }
    } while (FindNextFileW(find, &found));
    FindClose(find);
    return total;
}

bool SetString(const wchar_t* key, const wchar_t* name, const std::wstring& value) {
    return RegSetKeyValueW(HKEY_CURRENT_USER, key, name, REG_SZ, value.c_str(),
                           static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

bool SetNumber(const wchar_t* key, const wchar_t* name, DWORD value) {
    return RegSetKeyValueW(HKEY_CURRENT_USER, key, name, REG_DWORD, &value, sizeof value) ==
           ERROR_SUCCESS;
}

// A path this program puts into a command line or a shortcut. It comes from
// Windows' own folder names, so a quotation mark in it would be a surprise;
// with one, quoting the path would no longer hold it together.
bool Quotable(const std::wstring& path) {
    return !path.empty() && path.find(L'"') == std::wstring::npos;
}

// The entry under Settings > Apps > Installed apps.
bool WriteInstalledAppsEntry(const std::wstring& exePath, const std::wstring& dir) {
    if (!Quotable(exePath)) return false;
    const ULONGLONG bytes = FileBytes(exePath) + TreeBytes(dir + L"\\" + kPanelFolder);
    const std::wstring uninstall =
        L"\"" + exePath + L"\" " + kUninstallSwitch + L" " + kFromAppsSwitch;
    return SetString(kUninstallKey, L"DisplayName", L"Camera Tunnel") &&
           SetString(kUninstallKey, L"DisplayVersion", L"" CAMERATUNNEL_VERSION_STRING) &&
           SetString(kUninstallKey, L"Publisher", L"Camera Tunnel") &&
           SetString(kUninstallKey, L"InstallLocation", dir) &&
           SetString(kUninstallKey, L"DisplayIcon", exePath + L",0") &&
           SetString(kUninstallKey, L"UninstallString", uninstall) &&
           SetNumber(kUninstallKey, L"EstimatedSize", static_cast<DWORD>(bytes / 1024)) &&
           SetNumber(kUninstallKey, L"NoModify", 1) && SetNumber(kUninstallKey, L"NoRepair", 1);
}

bool RemoveInstalledAppsEntry() {
    const LSTATUS status = RegDeleteKeyW(HKEY_CURRENT_USER, kUninstallKey);
    return status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND;
}

// COM for the calling thread while a shortcut is written. If the thread
// already uses COM in another mode, that mode does just as well.
class ComForShortcut {
public:
    ComForShortcut()
        : result_(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)) {}
    ~ComForShortcut() {
        if (SUCCEEDED(result_)) CoUninitialize();
    }
    ComForShortcut(const ComForShortcut&) = delete;
    ComForShortcut& operator=(const ComForShortcut&) = delete;
    bool ok() const { return SUCCEEDED(result_) || result_ == RPC_E_CHANGED_MODE; }

private:
    HRESULT result_;
};

// The Start menu shortcut: the installed program with no switch, which runs
// it if needed and opens the panel (main.cpp).
bool WriteShortcut(const std::wstring& exePath, const std::wstring& dir) {
    const std::wstring link = ShortcutPath();
    if (link.empty()) return false;
    const ComForShortcut com;
    if (!com.ok()) return false;
    Microsoft::WRL::ComPtr<IShellLinkW> shortcut;
    Microsoft::WRL::ComPtr<IPersistFile> file;
    return SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(&shortcut))) &&
           SUCCEEDED(shortcut->SetPath(exePath.c_str())) &&
           SUCCEEDED(shortcut->SetWorkingDirectory(dir.c_str())) &&
           SUCCEEDED(shortcut->SetIconLocation(exePath.c_str(), 0)) &&
           SUCCEEDED(shortcut->SetDescription(L"Camera Tunnel")) &&
           SUCCEEDED(shortcut.As(&file)) && SUCCEEDED(file->Save(link.c_str(), TRUE));
}

bool RemoveShortcut() {
    const std::wstring link = ShortcutPath();
    if (link.empty()) return true;  // no Start menu folder, so no shortcut either
    return DeleteFileW(link.c_str()) != 0 || GetLastError() == ERROR_FILE_NOT_FOUND ||
           GetLastError() == ERROR_PATH_NOT_FOUND;
}

// Starts a program by its full path, with the given switches (which are this
// program's own fixed words) and its own folder as the current one.
bool StartProgram(const std::wstring& exePath, const wchar_t* switches) {
    if (!Quotable(exePath)) return false;
    const std::wstring folder = FolderOf(exePath);
    std::wstring commandLine = L"\"" + exePath + L"\"";
    if (switches && *switches) commandLine += std::wstring(L" ") + switches;
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exePath.c_str(), commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        folder.empty() ? nullptr : folder.c_str(), &startup, &process)) {
        return false;
    }
    AllowSetForegroundWindow(process.dwProcessId);  // a window it opens may come to the front
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}

BOOL CALLBACK CollectWindow(HWND window, LPARAM param) {
    wchar_t name[64];
    if (GetClassNameW(window, name, ARRAYSIZE(name)) > 0 &&
        (wcscmp(name, kSetupWindowClass) == 0 || wcscmp(name, kRuntimesWindowClass) == 0)) {
        reinterpret_cast<std::vector<HWND>*>(param)->push_back(window);
    }
    return TRUE;
}

std::wstring ImageOf(HANDLE process) {
    wchar_t path[MAX_PATH * 2];
    DWORD size = ARRAYSIZE(path);
    return QueryFullProcessImageNameW(process, 0, path, &size) ? std::wstring(path, size) : std::wstring();
}

}  // namespace

bool CloseWindowsOf(const std::wstring& exePath, unsigned long waitMs) {
    if (exePath.empty()) return true;
    std::vector<HWND> windows;
    EnumWindows(CollectWindow, reinterpret_cast<LPARAM>(&windows));
    const DWORD self = GetCurrentProcessId();
    std::vector<HANDLE> closing;
    for (const HWND window : windows) {
        DWORD id = 0;
        GetWindowThreadProcessId(window, &id);
        if (id == 0 || id == self) continue;
        const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, id);
        if (!process) continue;
        // Only the ones running from that file: another program's window of
        // the same name, or a copy elsewhere, is none of this.
        if (SameFile(ImageOf(process), exePath)) {
            PostMessageW(window, WM_CLOSE, 0, 0);
            closing.push_back(process);
        } else {
            CloseHandle(process);
        }
    }
    bool allGone = true;
    const ULONGLONG deadline = GetTickCount64() + waitMs;
    for (const HANDLE process : closing) {
        const ULONGLONG now = GetTickCount64();
        const DWORD left = now < deadline ? static_cast<DWORD>(deadline - now) : 0;
        if (WaitForSingleObject(process, left) != WAIT_OBJECT_0) allGone = false;
        CloseHandle(process);
    }
    if (!allGone) Log("a setup window of the installed copy did not close (it may be installing, removing, or getting the runtimes)");
    return allGone;
}

std::wstring ShortcutPath() {
    std::wstring path;
    PWSTR base = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Programs, 0, nullptr, &base))) {
        path = std::wstring(base) + L"\\" + kShortcutName;
    }
    CoTaskMemFree(base);
    return path;
}

std::wstring PanelPathBeside(const std::wstring& hostExePath) {
    const std::wstring folder = FolderOf(hostExePath);
    return folder.empty() ? folder : folder + L"\\" + kPanelFolder + L"\\" + kPanelExe;
}

bool HostRunning() {
    const HANDLE mutex = OpenMutexW(SYNCHRONIZE, FALSE, kInstanceMutex);
    if (!mutex) return false;
    CloseHandle(mutex);
    return true;
}

bool StopRunningInstance() {
    const HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, kStopEvent);
    if (event) {
        SetEvent(event);
        CloseHandle(event);
    }
    for (int i = 0; i < 100; ++i) {
        if (!HostRunning()) return true;
        Sleep(100);
    }
    return false;
}

bool StartHostProgram(const std::wstring& exePath) {
    return StartProgram(exePath, kRunSwitch);
}

bool StartThisProgram(const std::wstring& switches) {
    return StartProgram(OwnExePath(), switches.c_str());
}

bool StartPanelBeside(const std::wstring& hostExePath) {
    const std::wstring panel = PanelPathBeside(hostExePath);
    const DWORD attributes = panel.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(panel.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return false;
    }
    // The panel talks to the host program over its pipe and says "not
    // running" without it. A copy that has just been started needs a moment
    // to make the pipe, so that moment is waited out here. (WaitNamedPipe
    // fails at once while there is no pipe, and with a timeout while the one
    // there is busy, which is good enough.)
    for (int attempt = 0; attempt < 50; ++attempt) {
        if (WaitNamedPipeW(kPipeName, 100) || GetLastError() == ERROR_SEM_TIMEOUT) break;
        Sleep(100);
    }
    return StartProgram(panel, nullptr);
}

InstallResult Install() {
    const std::wstring dir = InstallDir();
    if (dir.empty()) {
        Log("install: FAILED, cannot find the user's Programs folder");
        return InstallResult::Failed;
    }
    const std::wstring target = InstalledExePath();
    const std::wstring self = OwnExePath();
    if (self.empty()) {
        Log("install: FAILED, cannot find this program's own file");
        return InstallResult::Failed;
    }
    // The installed file is also held open by the installed copy's setup
    // window or runtimes dialog, if one is open (the Start menu and the tray
    // open them). They show nothing that will still be true afterwards. One
    // that is busy (installing, removing, or getting the runtimes) stays open,
    // so that is found out first, while the host program still runs.
    if (!SameFile(self, target) && !CloseWindowsOf(target, 5000)) {
        Log("install: FAILED, the window above is busy; nothing was changed");
        return InstallResult::WindowBusy;
    }
    if (!StopRunningInstance()) {
        Log("install: FAILED, the running copy did not stop; nothing was changed");
        return InstallResult::DidNotStop;
    }
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    bool panelOk = true;
    if (!SameFile(self, target)) {
        // The copy that just stopped keeps its file locked for a moment after
        // its mutex is gone, so a sharing violation is retried for a few seconds.
        bool copied = false;
        DWORD error = 0;
        for (int attempt = 0; attempt < 50 && !copied; ++attempt) {
            copied = CopyFileW(self.c_str(), target.c_str(), FALSE) != 0;
            if (copied) break;
            error = GetLastError();
            if (error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED) break;
            Sleep(100);
        }
        if (!copied) {
            Log("install: FAILED, cannot copy to %s (error %lu)", PathForLog(target).c_str(), error);
            return InstallResult::Failed;
        }
        panelOk = InstallPanel(FolderOf(self), dir);
    }

    // What an installed copy left behind when it removed itself (see
    // Uninstall). One that is still running stays until the next install.
    for (const wchar_t* name : kRemovedExeNames) {
        DeleteFileW((DataDir() + L"\\" + name).c_str());
    }

    // Only the entry: if the user switched it off under Startup apps, it stays
    // off. And no entry at all if they switched it off in the panel, which
    // removes it: an update must not switch it on again behind their back.
    // An entry of version 1.1, which had no switch, is replaced by this.
    bool entriesOk = true;
    const bool atSignIn = AutostartWanted();
    if (atSignIn && !WriteAutostartEntry(target)) {
        Log("install: cannot set the sign-in entry");
        entriesOk = false;
    }
    if (!WriteShortcut(target, dir)) {
        Log("install: cannot write the Start menu shortcut %s", PathForLog(ShortcutPath()).c_str());
        entriesOk = false;
    }
    if (!WriteInstalledAppsEntry(target, dir)) {
        Log("install: cannot write the entry for Installed apps");
        entriesOk = false;
    }

    if (!StartHostProgram(target)) {
        Log("install: copied, but starting it now FAILED (error %lu)", GetLastError());
        return InstallResult::NotStarted;
    }
    if (!entriesOk) {
        Log("install: FAILED in part. The host program is installed to %s and running, but not "
            "everything else is in place (see above)",
            PathForLog(target).c_str());
        return InstallResult::Failed;
    }
    if (!panelOk) {
        Log("install: the host program is installed to %s and running, but the panel is not "
            "(see above)",
            PathForLog(target).c_str());
        return InstallResult::PanelNotReplaced;
    }
    Log("install: OK. Installed to %s; it is running now and %s", PathForLog(target).c_str(),
        atSignIn ? "starts at sign-in"
                 : "does not start at sign-in (switched off in the panel; switch it on there)");
    return InstallResult::Done;
}

RemoveResult Uninstall() {
    const std::wstring dir = InstallDir();
    const std::wstring target = InstalledExePath();
    if (!CloseWindowsOf(target, 5000)) {  // as in Install; never this process's own window
        Log("uninstall: FAILED, the window above is busy; nothing was changed");
        return RemoveResult::WindowBusy;
    }
    if (!StopRunningInstance()) {
        Log("uninstall: FAILED, the running copy did not stop; nothing was changed");
        return RemoveResult::DidNotStop;
    }

    // The panel first: it is the one thing that can be in use. If it is,
    // everything else stays as it is, the entry under Installed apps included,
    // so that Remove can simply be used again.
    DWORD panelError = 0;
    if (!dir.empty()) {
        const PanelRemoval panel = RemovePanel(dir + L"\\" + kPanelFolder, panelError);
        if (panel != PanelRemoval::Gone) {
            Log("uninstall: FAILED, the panel %s; the rest was left in place. The host program "
                "is stopped. Close the panel and remove again",
                panel == PanelRemoval::InUse ? "is in use" : "could not be removed completely");
            return RemoveResult::Incomplete;
        }
    }

    // Then the program file, before any entry or setting: if it cannot go, the
    // rest stays as it is, the user's settings included, and Remove can be
    // used again.
    bool fileGone = true;
    bool movedAside = false;
    if (SameFile(OwnExePath(), target)) {
        // This is the installed copy removing itself. Its file can be moved
        // while it runs, but not deleted.
        const std::wstring data = DataDir();
        for (const wchar_t* name : kRemovedExeNames) {
            if (movedAside || data == L".") break;
            movedAside = MoveFileExW(target.c_str(), (data + L"\\" + name).c_str(),
                                     MOVEFILE_REPLACE_EXISTING) != 0;
        }
        fileGone = movedAside;
    } else {
        // The copy that just stopped keeps its file locked for a moment after
        // its mutex is gone, as in Install.
        fileGone = false;
        for (int attempt = 0; attempt < 50 && !fileGone; ++attempt) {
            if (DeleteFileW(target.c_str())) {
                fileGone = true;
                break;
            }
            const DWORD error = GetLastError();
            fileGone = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
            if (fileGone || (error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED)) break;
            Sleep(100);
        }
    }
    if (!fileGone) {
        Log("uninstall: FAILED, the program file %s could not be removed (it is in use); the panel is "
            "removed, the rest was left in place. Remove again once it is closed",
            PathForLog(target).c_str());
        return RemoveResult::Incomplete;
    }

    const bool entryGone = SetAutostart(false, L"");
    DeleteSettings();  // after SetAutostart, which records the choice there
    const bool shortcutGone = RemoveShortcut();
    // Only if it is empty: anything else in it is not this program's. A folder
    // that is some process's current one cannot be removed, and it is this
    // process's when the Start menu shortcut started it, so that is changed first.
    if (!dir.empty()) {
        wchar_t system[MAX_PATH];
        const UINT length = GetSystemDirectoryW(system, ARRAYSIZE(system));
        if (length > 0 && length < ARRAYSIZE(system)) SetCurrentDirectoryW(system);
        RemoveDirectoryW(dir.c_str());
    }

    // Last. The program file is gone, so the entry's uninstall command could
    // no longer run anything: it goes even if something above was left.
    const bool rest = entryGone && shortcutGone;
    const bool listingGone = RemoveInstalledAppsEntry();
    Log("uninstall: sign-in entry %s; Start menu shortcut %s; program file %s; panel removed; "
        "entry under Installed apps %s",
        entryGone ? "removed" : "NOT removed", shortcutGone ? "removed" : "NOT removed",
        movedAside ? "moved to the log folder (it was running; the next install deletes it)" : "removed",
        listingGone ? "removed" : "left in place");
    return rest && listingGone ? RemoveResult::Done : RemoveResult::Incomplete;
}

}  // namespace cameratunnel
