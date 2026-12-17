#include "host/tray.h"

#include "common/log.h"
#include "host/engine.h"
#include "host/install.h"
#include "host/resource.h"
#include "host/settings.h"
#include "host/status.h"

#include <strsafe.h>
#include <windowsx.h>

#include <utility>

namespace cameratunnel {

namespace {

const wchar_t kWindowClass[] = L"CameraTunnelHostTray";
const wchar_t kPanelInstanceName[] = L"Local\\CameraTunnelPanel";  // the same in host/panel/Program.cs
const wchar_t kThemeKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";

constexpr UINT kTrayMessage = WM_APP + 1;  // what the taskbar sends about the icon
constexpr UINT kIconId = 1;
constexpr UINT_PTR kRefreshTimer = 1;
constexpr UINT kRefreshMs = 1000;

enum MenuCommand : UINT { kMenuOpen = 1, kMenuRuntimes, kMenuPause, kMenuLog, kMenuQuit };

// How long the answer of the runtime check is used before it is asked again,
// so that a click on the icon costs nothing.
constexpr ULONGLONG kPanelCheckMs = 5000;

// Whether Windows is set to light colours for the taskbar ("SystemUsesLightTheme")
// or for apps ("AppsUseLightTheme"). Light when the setting is missing.
bool ThemeIsLight(const wchar_t* valueName) {
    DWORD value = 1;
    DWORD size = sizeof value;
    RegGetValueW(HKEY_CURRENT_USER, kThemeKey, valueName, RRF_RT_REG_DWORD, nullptr, &value, &size);
    return value != 0;
}

std::wstring SizeAndRate(const StatusSnapshot& status) {
    std::wstring text = std::to_wstring(status.width) + L"x" + std::to_wstring(status.height);
    const uint32_t fps = (status.fpsTimes10 + 5) / 10;
    if (fps != 0) text += L" at " + std::to_wstring(fps) + L" fps";  // unknown in the first second
    return text;
}

// The wording signed off in docs/mockups/ui.html. Added since: the lines for
// a stream that has just ended (StatusSnapshot::recent) and for a pause that
// has not closed the camera yet.
std::wstring TipText(const StatusSnapshot& status) {
    switch (status.state) {
        case State::Live:
            if (status.recent) return L"Camera Tunnel: the VM used the camera a moment ago";
            if (status.paused) return L"Camera Tunnel: pausing, the camera has not closed yet";
            return L"Camera Tunnel: live, " + SizeAndRate(status);
        case State::Paused: return L"Camera Tunnel: paused";
        case State::CameraProblem: return L"Camera Tunnel: cannot open the camera";
        default: return L"Camera Tunnel: ready, waiting for the VM";
    }
}

std::wstring MenuStatusText(const StatusSnapshot& status) {
    switch (status.state) {
        case State::Live:
            if (status.recent) return L"The VM used the camera a moment ago";
            if (status.paused) return L"Pausing: the camera has not closed yet";
            return L"Live: " + SizeAndRate(status);
        case State::Paused: return L"Paused";
        case State::CameraProblem: return L"Cannot open the camera";
        default: return L"Ready, waiting for the VM";
    }
}

std::wstring PanelPath() {
    const std::wstring self = OwnExePath();
    const size_t slash = self.find_last_of(L'\\');
    if (slash == std::wstring::npos) return {};
    return self.substr(0, slash + 1) + kPanelFolder + L"\\" + kPanelExe;  // beside this program
}

bool FileExists(const std::wstring& path) {
    const DWORD attributes = path.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

}  // namespace

Tray::Tray(Engine& engine, HINSTANCE instance, std::wstring logPath, HANDLE quitEvent)
    : engine_(engine), instance_(instance), logPath_(std::move(logPath)), quitEvent_(quitEvent) {}

Tray::~Tray() {
    Remove();
    if (window_) DestroyWindow(window_);
    if (panelProcess_) CloseHandle(panelProcess_);
    if (icon_) DestroyIcon(icon_);
    if (balloonIcon_) DestroyIcon(balloonIcon_);
    UnregisterClassW(kWindowClass, instance_);
}

bool Tray::Create() {
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof windowClass;
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = instance_;
    windowClass.lpszClassName = kWindowClass;
    RegisterClassExW(&windowClass);

    // An ordinary top-level window that is never shown, not a message-only
    // one: only top-level windows are told when the taskbar is recreated.
    window_ = CreateWindowExW(0, kWindowClass, L"Camera Tunnel", WS_OVERLAPPED, 0, 0, 0, 0, nullptr,
                              nullptr, instance_, this);
    if (!window_) {
        Log("tray: cannot create the window (error %lu); running without an icon", GetLastError());
        return false;
    }
    taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
    SetTimer(window_, kRefreshTimer, kRefreshMs, nullptr);
    Refresh(true);
    return true;
}

void Tray::Run() {
    for (;;) {
        const DWORD wait = MsgWaitForMultipleObjects(1, &quitEvent_, FALSE, INFINITE, QS_ALLINPUT);
        if (wait != WAIT_OBJECT_0 + 1) return;  // the quit event, or the wait itself failed
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
}

LRESULT CALLBACK Tray::WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* tray = reinterpret_cast<Tray*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (tray && tray->window_ == window) return tray->Handle(message, wParam, lParam);
    return DefWindowProcW(window, message, wParam, lParam);
}

LRESULT Tray::Handle(UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == taskbarCreated_ && taskbarCreated_ != 0) {
        added_ = false;  // Explorer restarted and forgot the icon
        Refresh(true);
        return 0;
    }
    switch (message) {
        case WM_TIMER:
            if (wParam == kRefreshTimer) {
                // The menu runs its own message loop, so the quit event is
                // checked here too: a menu left open must not hold up a stop.
                if (WaitForSingleObject(quitEvent_, 0) == WAIT_OBJECT_0) EndMenu();
                Refresh(false);
            }
            return 0;

        case kTrayMessage: {
            const POINT at{GET_X_LPARAM(wParam), GET_Y_LPARAM(wParam)};
            switch (LOWORD(lParam)) {
                case NIN_KEYSELECT: {
                    // Enter on the icon arrives twice; the second one is dropped.
                    const ULONGLONG now = GetTickCount64();
                    const bool repeat = now - lastKeySelectMs_ < 500;
                    lastKeySelectMs_ = now;
                    if (repeat) break;
                    [[fallthrough]];
                }
                case NIN_SELECT:
                    OnIconClicked(at);
                    break;
                case WM_CONTEXTMENU:
                    ShowMenu(at);
                    break;
            }
            return 0;
        }

        case WM_SETTINGCHANGE:
            // Light or dark was switched: the outline has to change colour.
            if (lParam && wcscmp(reinterpret_cast<const wchar_t*>(lParam), L"ImmersiveColorSet") == 0) {
                Refresh(true);
            }
            return 0;

        case WM_DPICHANGED:
            Refresh(true);
            return 0;

        case WM_CLOSE:
            // Something asked the window to close (taskkill without /f, for
            // one). The program must not carry on with no icon, so that is a quit.
            Log("the tray window was asked to close; quitting");
            engine_.RequestQuit();
            return 0;

        case WM_DESTROY:
            // The same if the window goes away for any other reason.
            KillTimer(window_, kRefreshTimer);
            Remove();
            engine_.RequestQuit();
            return 0;

        case WM_NCDESTROY: {
            const HWND window = window_;
            window_ = nullptr;
            return DefWindowProcW(window, message, wParam, lParam);
        }
    }
    return DefWindowProcW(window_, message, wParam, lParam);
}

// A left click (or Enter) on the icon: opens the panel, or closes the open one.
void Tray::OnIconClicked(POINT at) {
    // The panel closes itself as soon as it loses the focus, and pressing the
    // mouse on this icon is what takes the focus away. So when the panel was
    // open, it is closing or has just closed by the time the click arrives
    // here, and starting it again would only make it pop back up. The second
    // click of a double-click finds it still starting and is dropped too.
    if (PanelOpenOrJustClosed()) return;
    if (!OpenPanel()) ShowMenu(at);  // no panel: the menu does everything
}

bool Tray::PanelOpenOrJustClosed() {
    if (!panelProcess_) {
        // No panel started from here, but one may be open all the same: opened
        // by hand, or before this program was restarted. Every panel holds this
        // name for as long as its process lives (host/panel/Program.cs). Such a
        // panel is closing because the click took its focus; starting another
        // would make it pop back up.
        const HANDLE other = OpenMutexW(SYNCHRONIZE, FALSE, kPanelInstanceName);
        if (!other) return false;
        CloseHandle(other);
        return true;
    }
    const auto ticks = [](const FILETIME& time) {
        return (static_cast<ULONGLONG>(time.dwHighDateTime) << 32) | time.dwLowDateTime;  // 100 ns units
    };
    FILETIME created{}, exited{}, kernel{}, user{}, now{};
    const bool haveTimes = GetProcessTimes(panelProcess_, &created, &exited, &kernel, &user) != 0;
    GetSystemTimeAsFileTime(&now);
    if (WaitForSingleObject(panelProcess_, 0) == WAIT_TIMEOUT) {
        // Still running. A panel that opened without getting the focus has no
        // focus to lose, so it would stay open and this click would seem to do
        // nothing: it is asked to close. One that is closing anyway is not
        // harmed by that. A panel under a second and a half old is left alone,
        // or the second click of a double-click would close what the first opened.
        if (haveTimes && ticks(now) >= ticks(created) && ticks(now) - ticks(created) > 15'000'000) {
            EnumWindows(
                [](HWND window, LPARAM panel) -> BOOL {
                    DWORD owner = 0;
                    GetWindowThreadProcessId(window, &owner);
                    if (owner == static_cast<DWORD>(panel) && IsWindowVisible(window) &&
                        GetWindow(window, GW_OWNER) == nullptr) {
                        PostMessageW(window, WM_CLOSE, 0, 0);
                    }
                    return TRUE;
                },
                static_cast<LPARAM>(GetProcessId(panelProcess_)));
        }
        return true;
    }
    const bool justClosed = haveTimes && ticks(now) >= ticks(exited) &&
                            ticks(now) - ticks(exited) < 5'000'000;  // half a second
    if (!justClosed) {
        CloseHandle(panelProcess_);
        panelProcess_ = nullptr;
    }
    return justClosed;
}

HICON Tray::LoadTrayIcon(int state, bool lightBackground, int size) const {
    const int id = IDI_TRAY_FIRST + state * 2 + (lightBackground ? 1 : 0);
    return static_cast<HICON>(
        LoadImageW(instance_, MAKEINTRESOURCEW(id), IMAGE_ICON, size, size, LR_DEFAULTCOLOR));
}

// Brings the icon and its tooltip in line with the status, adding the icon if
// it is not there yet, and shows any notification that has become due.
void Tray::Refresh(bool reloadIcon) {
    if (!window_) return;
    const StatusSnapshot status = engine_.Snapshot();
    const int state = static_cast<int>(status.state);
    const std::wstring tip = TipText(status);

    bool changed = !added_ || tip != shownTip_;
    if (reloadIcon || state != shownState_ || !icon_) {
        const int size = GetSystemMetricsForDpi(SM_CXSMICON, GetDpiForWindow(window_));
        if (const HICON fresh = LoadTrayIcon(state, ThemeIsLight(L"SystemUsesLightTheme"), size)) {
            if (icon_) DestroyIcon(icon_);
            icon_ = fresh;
            changed = true;
        }
    }
    if (changed) {
        NOTIFYICONDATAW data{};
        data.cbSize = sizeof data;
        data.hWnd = window_;
        data.uID = kIconId;
        data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
        data.uCallbackMessage = kTrayMessage;
        data.hIcon = icon_;
        StringCchCopyW(data.szTip, ARRAYSIZE(data.szTip), tip.c_str());
        if (added_) {
            Shell_NotifyIconW(NIM_MODIFY, &data);
        } else if (Shell_NotifyIconW(NIM_ADD, &data)) {
            added_ = true;
            data.uVersion = NOTIFYICON_VERSION_4;
            Shell_NotifyIconW(NIM_SETVERSION, &data);
            Log("tray: the icon is on the taskbar");
        } else {
            // Fails while the taskbar is not up yet (straight after sign-in);
            // the timer tries again every second. A busy taskbar can also
            // report a failure and add the icon all the same, and every later
            // try would then fail because the icon exists. Removing it first
            // makes the next try start from nothing.
            Shell_NotifyIconW(NIM_DELETE, &data);
        }
        if (added_) {
            shownState_ = state;
            shownTip_ = tip;
        }
    }

    // A notification needs the icon. Until the icon is there the events are
    // left where they are, so one that came up early is shown, not lost.
    if (!added_) return;
    const uint32_t events = engine_.TakeEvents();
    if (events != 0 && engine_.Notifications()) Notify(events, status);
}

void Tray::Remove() {
    if (!window_ || !added_) return;
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof data;
    data.hWnd = window_;
    data.uID = kIconId;
    Shell_NotifyIconW(NIM_DELETE, &data);
    added_ = false;
}

// One notification, the most important of the events that are due. The
// wording is the one signed off in docs/mockups/ui.html.
void Tray::Notify(uint32_t events, const StatusSnapshot& status) {
    const wchar_t* title = L"";
    std::wstring body;
    State picture = State::Idle;
    if (events & kEventCameraProblem) {
        title = L"The camera cannot be opened";
        body = L"The VM asked for the camera, but \u201C" + status.camera + L"\u201D could not be opened.";
        // The hint only fits the camera it is about.
        body += status.camera.find(L"NVIDIA Broadcast") != std::wstring::npos
                    ? L" Is NVIDIA Broadcast running?"
                    : L" Is it connected, and not in use by another app?";
        picture = State::CameraProblem;
    } else if (events & kEventAskedWhilePaused) {
        title = L"The camera is paused";
        body = L"The VM asked for the camera, but Camera Tunnel is paused. Apps in the VM see a "
               L"dark picture until you resume.";
        picture = State::Paused;
    } else if (events & kEventVmUsingCamera) {
        title = L"The VM is using the camera";
        body = L"An app in the VM turned the camera on. Sending \u201C" + status.camera + L"\u201D.";
        picture = State::Live;
    } else {
        return;
    }

    // The picture beside the text sits on the notification's background, which
    // follows the colours chosen for apps, not the taskbar's.
    const int size = GetSystemMetricsForDpi(SM_CXICON, GetDpiForWindow(window_));
    const HICON fresh = LoadTrayIcon(static_cast<int>(picture), ThemeIsLight(L"AppsUseLightTheme"), size);

    NOTIFYICONDATAW data{};
    data.cbSize = sizeof data;
    data.hWnd = window_;
    data.uID = kIconId;
    data.uFlags = NIF_INFO | NIF_SHOWTIP;  // SHOWTIP on every change, or the tooltip stops showing
    // Quiet time: no notification while Windows is set to "do not disturb".
    data.dwInfoFlags = NIIF_RESPECT_QUIET_TIME | (fresh ? NIIF_USER | NIIF_LARGE_ICON : NIIF_INFO);
    data.hBalloonIcon = fresh;
    StringCchCopyW(data.szInfoTitle, ARRAYSIZE(data.szInfoTitle), title);
    StringCchCopyW(data.szInfo, ARRAYSIZE(data.szInfo), body.c_str());  // cut short if too long
    Shell_NotifyIconW(NIM_MODIFY, &data);

    if (balloonIcon_) DestroyIcon(balloonIcon_);
    balloonIcon_ = fresh;  // kept until the next notification replaces it
}

void Tray::ShowMenu(POINT at) {
    const StatusSnapshot status = engine_.Snapshot();
    const HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, MenuStatusText(status).c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    const PanelCheck& check = Panel();
    const bool panel = engine_.PanelReachable() && check.Usable();
    AppendMenuW(menu, MF_STRING | (panel ? 0u : MF_GRAYED), kMenuOpen, L"Open Camera Tunnel");
    // The panel is there but cannot run: the dialog says which runtime it needs.
    if (check.RuntimesMissing()) AppendMenuW(menu, MF_STRING, kMenuRuntimes, L"Get the runtimes…");
    AppendMenuW(menu, MF_STRING, kMenuPause, status.paused ? L"Resume camera" : L"Pause camera");
    AppendMenuW(menu, MF_STRING, kMenuLog, L"Open log");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuQuit, L"Quit");
    SetMenuDefaultItem(menu, kMenuOpen, FALSE);

    // Needed so that the menu closes when the user clicks somewhere else.
    SetForegroundWindow(window_);
    const UINT flags = TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN |
                       (GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : TPM_LEFTALIGN);
    const UINT command = static_cast<UINT>(TrackPopupMenuEx(menu, flags, at.x, at.y, window_, nullptr));
    DestroyMenu(menu);
    PostMessageW(window_, WM_NULL, 0, 0);

    switch (command) {
        case kMenuOpen:
            OpenPanel();
            break;
        case kMenuRuntimes: {
            // This program's own file, with its own fixed switches.
            std::wstring switches = L"--runtimes";
            if (!PretendedRuntimes().empty()) switches += L" --pretend-runtimes " + PretendedRuntimes();
            if (!StartThisProgram(switches)) Log("tray: the runtimes dialog did not start");
            panelCheckedMs_ = 0;  // look again next time: the user is about to install something
            break;
        }
        case kMenuPause:
            // Decided from the state the menu showed, so the item does what it said.
            engine_.SetPaused(!status.paused);
            Refresh(false);
            break;
        case kMenuLog:
            OpenLog();
            break;
        case kMenuQuit:
            Log("quit chosen from the tray menu");
            engine_.RequestQuit();
            break;
    }
}

// Starts the panel. If one is already open it comes to the front instead (the
// panel sees to that itself). False if the panel is not installed or does not start.
bool Tray::OpenPanel() {
    // Not while the control pipe is missing: the panel could only say "not
    // running", or talk to whatever program holds the pipe's name instead.
    // (What is started here gets this program's rights. They are never more
    // than the desktop's: main.cpp does not run otherwise.)
    if (!engine_.PanelReachable()) return false;
    // A panel whose runtime is missing would only show Windows' message about
    // it; the menu offers the runtimes dialog instead.
    if (!Panel().Usable()) return false;
    // By full path, from the folder this program is in: never through the
    // search path, the current folder or a shell command line.
    const std::wstring path = PanelPath();
    if (!FileExists(path)) return false;
    const std::wstring folder = path.substr(0, path.find_last_of(L'\\'));
    std::wstring commandLine = L"\"" + path + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(path.c_str(), commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        folder.c_str(), &startup, &process)) {
        Log("tray: the panel did not start (error %lu)", GetLastError());
        return false;
    }
    AllowSetForegroundWindow(process.dwProcessId);  // so its window can come to the front
    CloseHandle(process.hThread);
    if (panelProcess_ && WaitForSingleObject(panelProcess_, 0) == WAIT_TIMEOUT) {
        // A panel is open already (this came from the menu). The program just
        // started only tells that one to come to the front and ends, so the
        // open one stays the one that is watched.
        CloseHandle(process.hProcess);
    } else {
        if (panelProcess_) CloseHandle(panelProcess_);
        panelProcess_ = process.hProcess;  // kept to tell whether the panel is open
    }
    return true;
}

const PanelCheck& Tray::Panel() {
    const ULONGLONG now = GetTickCount64();
    if (panelCheckedMs_ == 0 || now - panelCheckedMs_ >= kPanelCheckMs) {
        panelCheck_ = CheckPanel(OwnExePath());
        panelCheckedMs_ = now;
    }
    return panelCheck_;
}

void Tray::OpenLog() {
    // The log is this program's own file at a path it worked out itself;
    // it opens in whatever the user has set for .log files (Notepad by default).
    ShellExecuteW(window_, L"open", logPath_.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

}  // namespace cameratunnel
