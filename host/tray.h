// The icon next to the clock: shows the state, opens the panel on a left
// click, offers a short menu on a right click and shows the notifications.
// Everything here runs on the thread that calls Create and Run.
#pragma once

#include <winsock2.h>  // before windows.h, as everywhere that sockets are in reach
#include <windows.h>
#include <shellapi.h>

#include "host/runtimes.h"

#include <string>

namespace cameratunnel {

class Engine;
struct StatusSnapshot;

class Tray {
public:
    // logPath is the file that "Open log" opens. quitEvent is the event that
    // ends the program; Run returns when it is set.
    Tray(Engine& engine, HINSTANCE instance, std::wstring logPath, HANDLE quitEvent);
    ~Tray();
    Tray(const Tray&) = delete;
    Tray& operator=(const Tray&) = delete;

    // Creates the hidden window that owns the icon, and shows the icon. False
    // if the window cannot be created; the program then runs without an icon.
    bool Create();

    // Handles messages until the quit event is set. Call it even when Create
    // failed: it then just waits for the event.
    void Run();

private:
    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT Handle(UINT message, WPARAM wParam, LPARAM lParam);

    void Refresh(bool reloadIcon);
    void Remove();
    void Notify(uint32_t events, const StatusSnapshot& status);
    void ShowMenu(POINT at);
    void OnIconClicked(POINT at);
    bool PanelOpenOrJustClosed();
    bool OpenPanel();
    const PanelCheck& Panel();
    void OpenLog();
    HICON LoadTrayIcon(int state, bool lightBackground, int size) const;

    Engine& engine_;
    HINSTANCE instance_;
    std::wstring logPath_;
    HANDLE quitEvent_;
    HWND window_ = nullptr;
    UINT taskbarCreated_ = 0;  // the message Explorer sends when the taskbar (re)appears
    bool added_ = false;       // the icon is on the taskbar
    HICON icon_ = nullptr;
    HICON balloonIcon_ = nullptr;
    int shownState_ = -1;
    std::wstring shownTip_;
    ULONGLONG lastKeySelectMs_ = 0;
    HANDLE panelProcess_ = nullptr;  // the panel this program last started, if any
    PanelCheck panelCheck_;          // whether the panel can run here, looked at
    ULONGLONG panelCheckedMs_ = 0;   // at this time (GetTickCount64), 0: never
};

}  // namespace cameratunnel
