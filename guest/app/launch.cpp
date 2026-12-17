#include "guest/app/launch.h"

#include "common/desktop_rights.h"

#include <exdisp.h>
#include <objbase.h>
#include <shellapi.h>
#include <shldisp.h>
#include <shlguid.h>
#include <shlobj.h>
#include <wrl/client.h>

#include <atomic>

using Microsoft::WRL::ComPtr;

namespace cameratunnel {

namespace {

// Set by UseStrictUnmarshalling. A process with rights above the desktop's
// asks the desktop for nothing until it is.
std::atomic<bool> g_strictUnmarshalling{false};

// Starts a program by its full path with the given switches, from its own folder.
bool Start(const std::wstring& path, const wchar_t* switches, DWORD* processId) {
    if (!FileExists(path) || path.find(L'"') != std::wstring::npos) return false;
    const size_t slash = path.find_last_of(L'\\');
    if (slash == std::wstring::npos) return false;
    const std::wstring folder = path.substr(0, slash);
    std::wstring commandLine = L"\"" + path + L"\"";
    if (switches && *switches) commandLine += std::wstring(L" ") + switches;
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(path.c_str(), commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        folder.c_str(), &startup, &process)) {
        return false;
    }
    if (processId) *processId = process.dwProcessId;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}

// A text for a COM call; freed with the object.
struct Text {
    explicit Text(const std::wstring& words) { value.vt = VT_BSTR, value.bstrVal = SysAllocString(words.c_str()); }
    ~Text() { VariantClear(&value); }
    Text(const Text&) = delete;
    Text& operator=(const Text&) = delete;
    bool ok() const { return value.bstrVal != nullptr; }
    VARIANT value{};
};

// Has Explorer, which runs with the user's ordinary rights, open something:
// a program by full path, or a fixed address such as the Camera app's.
bool AskDesktopToOpen(const std::wstring& what, const wchar_t* switches, const std::wstring& inFolder) {
    if (RunsAboveDesktop() && !g_strictUnmarshalling) return false;  // see PrepareDesktopStarts
    ComPtr<IShellWindows> windows;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER,
                                IID_PPV_ARGS(&windows)))) {
        return false;
    }
    VARIANT desktop{};
    desktop.vt = VT_I4;
    desktop.lVal = CSIDL_DESKTOP;
    VARIANT none{};
    long window = 0;
    ComPtr<IDispatch> found;
    if (windows->FindWindowSW(&desktop, &none, SWC_DESKTOP, &window, SWFO_NEEDDISPATCH, &found) != S_OK ||
        !found) {
        return false;  // no desktop: Explorer is not running
    }
    ComPtr<IServiceProvider> provider;
    ComPtr<IShellBrowser> browser;
    ComPtr<IShellView> view;
    ComPtr<IDispatch> background;
    ComPtr<IShellFolderViewDual> folderView;
    ComPtr<IDispatch> application;
    ComPtr<IShellDispatch2> shell;
    if (FAILED(found.As(&provider)) ||
        FAILED(provider->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser))) ||
        FAILED(browser->QueryActiveShellView(&view)) ||
        FAILED(view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&background))) ||
        FAILED(background.As(&folderView)) || FAILED(folderView->get_Application(&application)) ||
        FAILED(application.As(&shell))) {
        return false;
    }
    const Text file(what), arguments(switches ? switches : L""), folder(inFolder);
    if (!file.ok() || !arguments.ok() || !folder.ok()) return false;
    VARIANT unset{};  // the default: "open", and no folder of its own
    VARIANT show{};
    show.vt = VT_I4;
    show.lVal = SW_SHOWNORMAL;
    return SUCCEEDED(shell->ShellExecute(file.value.bstrVal, arguments.value,
                                         inFolder.empty() ? unset : folder.value, unset, show));
}

}  // namespace

bool UseStrictUnmarshalling() {
    ComPtr<IGlobalOptions> options;
    HRESULT hr = CoCreateInstance(CLSID_GlobalOptions, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&options));
    if (SUCCEEDED(hr)) {
        hr = options->Set(COMGLB_UNMARSHALING_POLICY, COMGLB_UNMARSHALING_POLICY_STRONG);
    }
    if (SUCCEEDED(hr)) g_strictUnmarshalling = true;
    return SUCCEEDED(hr);
}

bool PrepareDesktopStarts() {
    return !RunsAboveDesktop() || UseStrictUnmarshalling();
}

bool StartFromDesktop(const std::wstring& path, const wchar_t* switches) {
    if (!FileExists(path) || path.find(L'"') != std::wstring::npos) return false;
    const size_t slash = path.find_last_of(L'\\');
    if (slash == std::wstring::npos) return false;
    return AskDesktopToOpen(path, switches, path.substr(0, slash));
}

SetupResult RunElevatedAndWait(HWND owner, const wchar_t* switches) {
    const std::wstring exe = OwnExePath();
    if (exe.empty()) return SetupResult::NotStarted;
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof info;
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    info.hwnd = owner;
    info.lpVerb = L"runas";  // Windows asks for administrator rights
    info.lpFile = exe.c_str();
    info.lpParameters = switches;
    info.nShow = SW_SHOWNORMAL;

    // A window started with "Run as administrator" gets no prompt here:
    // Windows starts whatever file is at this path, with those rights, at
    // once. The path is usually in a download folder, where the user's other
    // programs can rename a running program's file and put another in its
    // place. So the file is held open, which stops that, and checked to be
    // the one that is running, until the new process exists. (Not for longer:
    // Remove, run from the installed copy, renames this very file.)
    // Whenever this copy has administrator rights, also where it does not
    // count as above the desktop: holding the file costs nothing.
    HANDLE held = INVALID_HANDLE_VALUE;
    if (IsElevated() || RunsAboveDesktop()) {
        held = HoldOwnProgramFile(exe);
        if (held == INVALID_HANDLE_VALUE) return SetupResult::NotStarted;
    }
    const bool started = ShellExecuteExW(&info) && info.hProcess;
    const DWORD error = GetLastError();
    if (held != INVALID_HANDLE_VALUE) CloseHandle(held);
    if (!started) {
        return error == ERROR_CANCELLED ? SetupResult::Declined : SetupResult::NotStarted;
    }
    WaitForSingleObject(info.hProcess, INFINITE);
    DWORD code = static_cast<DWORD>(SetupResult::NotStarted);
    GetExitCodeProcess(info.hProcess, &code);
    CloseHandle(info.hProcess);
    return static_cast<SetupResult>(code);
}

bool StartTray() {
    // With rights above the desktop's here (the user chose "Run as
    // administrator", or removes the program from an administrator prompt),
    // an icon started directly would have them too, and so would every window
    // opened from it.
    if (RunsAboveDesktop()) return StartFromDesktop(InstalledExePath(), kSwitchTray);
    return Start(InstalledExePath(), kSwitchTray, nullptr);
}

bool OpenAppWindow() {
    if (RunsAboveDesktop()) return StartFromDesktop(OwnExePath(), nullptr);
    DWORD processId = 0;
    if (!Start(OwnExePath(), nullptr, &processId)) return false;
    AllowSetForegroundWindow(processId);  // so its window can come to the front
    return true;
}

bool OpenCameraApp(HWND owner) {
    // The Camera app's own address; Windows starts whatever is registered for
    // it. With rights above the desktop's here, that must not be this
    // process's doing: what is registered could then run with those rights.
    if (RunsAboveDesktop()) return AskDesktopToOpen(L"microsoft.windows.camera:", nullptr, L"");
    return reinterpret_cast<INT_PTR>(ShellExecuteW(owner, L"open", L"microsoft.windows.camera:",
                                                   nullptr, nullptr, SW_SHOWNORMAL)) > 32;
}

bool OnNetworkDrive(const std::wstring& path) {
    if (path.size() < 3) return false;
    if (path.compare(0, 2, L"\\\\") == 0) {
        if (path.compare(0, 8, L"\\\\?\\UNC\\") == 0) return true;
        if (path.compare(0, 4, L"\\\\?\\") != 0) return true;  // \\server\share
        return path.size() >= 7 && GetDriveTypeW(path.substr(4, 3).c_str()) == DRIVE_REMOTE;
    }
    return path[1] == L':' && GetDriveTypeW(path.substr(0, 3).c_str()) == DRIVE_REMOTE;
}

std::wstring ProcessPath(DWORD processId) {
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (!process) return {};
    wchar_t path[MAX_PATH * 2];
    DWORD length = ARRAYSIZE(path);
    const bool ok = QueryFullProcessImageNameW(process, 0, path, &length) != 0;
    CloseHandle(process);
    return ok ? std::wstring(path, length) : std::wstring();
}

}  // namespace cameratunnel
