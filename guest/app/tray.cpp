#include "guest/app/tray.h"

#include "common/desktop_rights.h"
#include "guest/app/launch.h"
#include "guest/app/monitor.h"
#include "guest/app/resource.h"
#include "guest/app/state.h"
#include "guest/app/text.h"

#include <objbase.h>
#include <shellapi.h>
#include <strsafe.h>
#include <windowsx.h>

namespace cameratunnel {

namespace {

const wchar_t kTrayWindowClass[] = L"CameraTunnelGuestTray";
const wchar_t kThemeKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";

constexpr UINT kTrayMessage = WM_APP + 1;     // what the taskbar sends about the icon
constexpr UINT kMonitorMessage = WM_APP + 2;  // the monitor has looked again
constexpr UINT kIconId = 1;
constexpr UINT_PTR kRetryTimer = 1;
constexpr UINT kRetryMs = 1000;

enum MenuCommand : UINT { kMenuOpen = 1, kMenuCamera, kMenuExit };

bool TaskbarIsLight() {
    DWORD value = 1;
    DWORD size = sizeof value;
    RegGetValueW(HKEY_CURRENT_USER, kThemeKey, L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr,
                 &value, &size);
    return value != 0;
}

class GuestTray {
public:
    GuestTray(HINSTANCE instance, HANDLE quitEvent) : instance_(instance), quitEvent_(quitEvent) {}
    ~GuestTray() {
        monitor_.Stop();
        Remove();
        if (window_) DestroyWindow(window_);
        if (icon_) DestroyIcon(icon_);
        UnregisterClassW(kTrayWindowClass, instance_);
    }
    GuestTray(const GuestTray&) = delete;
    GuestTray& operator=(const GuestTray&) = delete;

    bool Create() {
        WNDCLASSEXW windowClass{};
        windowClass.cbSize = sizeof windowClass;
        windowClass.lpfnWndProc = WindowProc;
        windowClass.hInstance = instance_;
        windowClass.lpszClassName = kTrayWindowClass;
        RegisterClassExW(&windowClass);
        // An ordinary top-level window that is never shown, not a message-only
        // one: only top-level windows are told when the taskbar is recreated.
        window_ = CreateWindowExW(0, kTrayWindowClass, L"Camera Tunnel (VM)", WS_OVERLAPPED, 0, 0, 0,
                                  0, nullptr, nullptr, instance_, this);
        if (!window_) return false;
        taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
        SetTimer(window_, kRetryTimer, kRetryMs, nullptr);
        Refresh(true);
        monitor_.Start(window_, kMonitorMessage);
        return true;
    }

    void Run() {
        while (!exit_) {
            const DWORD wait =
                MsgWaitForMultipleObjects(1, &quitEvent_, FALSE, INFINITE, QS_ALLINPUT);
            if (wait != WAIT_OBJECT_0 + 1) return;  // asked to end, or the wait itself failed
            MSG message;
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
        }
    }

private:
    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(window, GWLP_USERDATA,
                              reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        auto* tray = reinterpret_cast<GuestTray*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (tray && tray->window_ == window) return tray->Handle(message, wParam, lParam);
        return DefWindowProcW(window, message, wParam, lParam);
    }

    LRESULT Handle(UINT message, WPARAM wParam, LPARAM lParam) {
        if (message == taskbarCreated_ && taskbarCreated_ != 0) {
            added_ = false;  // Explorer restarted and forgot the icon
            Refresh(true);
            return 0;
        }
        switch (message) {
            case kMonitorMessage: {
                // Camera Tunnel was removed while this icon was showing (from
                // an administrator prompt, or by another user of this VM):
                // with its own program file gone it has nothing left to open.
                const GuestSnapshot now = monitor_.Snapshot();
                if (now.checked && now.camera == CameraState::NotInstalled &&
                    !FileExists(OwnExePath())) {
                    exit_ = true;
                    return 0;
                }
                Refresh(false);
                return 0;
            }

            case WM_TIMER:
                if (wParam == kRetryTimer) {
                    // The menu runs its own message loop, so the request to
                    // end is looked at here too: a menu left open must not
                    // hold up an update.
                    if (WaitForSingleObject(quitEvent_, 0) == WAIT_OBJECT_0) EndMenu();
                    if (!added_) Refresh(false);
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
                        if (!OpenAppWindow()) ShowMenu(at);
                        break;
                    case WM_CONTEXTMENU:
                        ShowMenu(at);
                        break;
                }
                return 0;
            }

            case WM_SETTINGCHANGE:
                // Light or dark was switched: the outline has to change colour.
                if (lParam &&
                    wcscmp(reinterpret_cast<const wchar_t*>(lParam), L"ImmersiveColorSet") == 0) {
                    Refresh(true);
                }
                return 0;

            case WM_DPICHANGED:
                Refresh(true);
                return 0;

            case WM_CLOSE:
                exit_ = true;
                return 0;

            case WM_ENDSESSION:
                // Also sent, with FALSE, when a sign-out was cancelled: the
                // icon stays then.
                if (wParam) exit_ = true;
                return 0;

            case WM_NCDESTROY: {
                const HWND window = window_;
                window_ = nullptr;
                exit_ = true;
                return DefWindowProcW(window, message, wParam, lParam);
            }
        }
        return DefWindowProcW(window_, message, wParam, lParam);
    }

    // Brings the icon and its tooltip in line with what the monitor last saw,
    // adding the icon if it is not there yet.
    void Refresh(bool reloadIcon) {
        if (!window_) return;
        snapshot_ = monitor_.Snapshot();
        const TrayText text = DescribeForTray(snapshot_);
        const int tone = static_cast<int>(text.icon);

        bool changed = !added_ || text.tip != shownTip_;
        if (reloadIcon || tone != shownTone_ || !icon_) {
            const int size = GetSystemMetricsForDpi(SM_CXSMICON, GetDpiForWindow(window_));
            const int id = IDI_TRAY_FIRST + tone * 2 + (TaskbarIsLight() ? 1 : 0);
            if (const HICON fresh = static_cast<HICON>(LoadImageW(
                    instance_, MAKEINTRESOURCEW(id), IMAGE_ICON, size, size, LR_DEFAULTCOLOR))) {
                if (icon_) DestroyIcon(icon_);
                icon_ = fresh;
                changed = true;
            }
        }
        if (!changed) return;

        NOTIFYICONDATAW data{};
        data.cbSize = sizeof data;
        data.hWnd = window_;
        data.uID = kIconId;
        data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
        data.uCallbackMessage = kTrayMessage;
        data.hIcon = icon_;
        StringCchCopyW(data.szTip, ARRAYSIZE(data.szTip), text.tip.c_str());
        if (added_) {
            Shell_NotifyIconW(NIM_MODIFY, &data);
        } else if (Shell_NotifyIconW(NIM_ADD, &data)) {
            added_ = true;
            data.uVersion = NOTIFYICON_VERSION_4;
            Shell_NotifyIconW(NIM_SETVERSION, &data);
        } else {
            // Fails while the taskbar is not up yet (straight after sign-in);
            // the timer tries again every second. A busy taskbar can also
            // report a failure and add the icon all the same, so it is removed
            // to make the next try start from nothing.
            Shell_NotifyIconW(NIM_DELETE, &data);
        }
        if (added_) {
            shownTone_ = tone;
            shownTip_ = text.tip;
        }
    }

    void Remove() {
        if (!window_ || !added_) return;
        NOTIFYICONDATAW data{};
        data.cbSize = sizeof data;
        data.hWnd = window_;
        data.uID = kIconId;
        Shell_NotifyIconW(NIM_DELETE, &data);
        added_ = false;
    }

    void ShowMenu(POINT at) {
        const GuestSnapshot snapshot = monitor_.Snapshot();
        const HMENU menu = CreatePopupMenu();
        if (!menu) return;
        const bool cameraThere = snapshot.checked && snapshot.camera == CameraState::Installed;
        AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, DescribeForTray(snapshot).menu.c_str());
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kMenuOpen, L"Open Camera Tunnel");
        AppendMenuW(menu, MF_STRING | (cameraThere ? 0u : MF_GRAYED), kMenuCamera,
                    L"Open the Camera app");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kMenuExit, L"Exit");
        SetMenuDefaultItem(menu, kMenuOpen, FALSE);

        // Needed so that the menu closes when the user clicks somewhere else.
        SetForegroundWindow(window_);
        const UINT flags = TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN |
                           (GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : TPM_LEFTALIGN);
        const UINT command =
            static_cast<UINT>(TrackPopupMenuEx(menu, flags, at.x, at.y, window_, nullptr));
        DestroyMenu(menu);
        PostMessageW(window_, WM_NULL, 0, 0);

        switch (command) {
            case kMenuOpen:
                OpenAppWindow();
                break;
            case kMenuCamera:
                OpenCameraApp(window_);
                break;
            case kMenuExit:
                exit_ = true;
                break;
        }
    }

    HINSTANCE instance_;
    HANDLE quitEvent_;
    HWND window_ = nullptr;
    Monitor monitor_;
    GuestSnapshot snapshot_;
    UINT taskbarCreated_ = 0;  // the message Explorer sends when the taskbar (re)appears
    bool added_ = false;       // the icon is on the taskbar
    bool exit_ = false;
    HICON icon_ = nullptr;
    int shownTone_ = -1;
    std::wstring shownTip_;
    ULONGLONG lastKeySelectMs_ = 0;
};

}  // namespace

int RunTray(HINSTANCE instance, bool atSignIn) {
    if (atSignIn && TrayAtSignIn() == SignInSwitch::Off) return 0;

    // Never with rights above the desktop's ("Run as administrator"). The
    // icon would hand them to whatever is opened from it, the taskbar could
    // not tell it when it has been restarted, and the names used below can be
    // taken by any program in the session, so a copy with rights must not
    // signal them. The icon is only a display: started that way it does not
    // appear, and one that is running stays.
    if (RunsAboveDesktop()) return 0;

    const HANDLE mutex = CreateMutexW(nullptr, FALSE, kTrayMutexName);
    if (!mutex) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        // A tray icon is running in this session: it is asked to make way.
        const HANDLE running = OpenEventW(EVENT_MODIFY_STATE, FALSE, kTrayQuitEventName);
        if (running) {
            SetEvent(running);
            CloseHandle(running);
        }
    }
    const DWORD owned = WaitForSingleObject(mutex, 3000);
    if (owned != WAIT_OBJECT_0 && owned != WAIT_ABANDONED) {
        CloseHandle(mutex);  // it did not make way: it stays the one
        return 0;
    }
    const HANDLE quit = CreateEventW(nullptr, TRUE, FALSE, kTrayQuitEventName);
    const bool existed = quit && GetLastError() == ERROR_ALREADY_EXISTS;
    if (!quit) {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
        return 1;
    }
    if (existed) ResetEvent(quit);  // the one that made way had not closed it yet

    // For "Open the Camera app" and "Open Camera Tunnel" in the menu.
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    {
        GuestTray tray(instance, quit);
        tray.Create();  // without a window it just waits to be told to end
        tray.Run();
    }
    if (com) CoUninitialize();
    // The event before the mutex: whoever takes over must not find the old,
    // already-set event.
    CloseHandle(quit);
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    return 0;
}

}  // namespace cameratunnel
