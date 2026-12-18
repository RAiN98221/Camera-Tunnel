#include "host/setup_window.h"

#include "common/files.h"
#include "common/log.h"
#include "common/protocol.h"
#include "common/version.h"
#include "common/window_kit.h"
#include "host/install.h"
#include "host/pipe_client.h"
#include "host/resource.h"
#include "host/runtime_setup.h"
#include "host/runtimes.h"
#include "host/settings.h"
#include "host/setup_text.h"

#include <objbase.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <mutex>
#include <thread>
#include <vector>

namespace cameratunnel {

namespace {

using kit::Palette;
using kit::Scale;

constexpr uint32_t kOwnVersion = VersionNumber(
    CAMERATUNNEL_VERSION_MAJOR, CAMERATUNNEL_VERSION_MINOR, CAMERATUNNEL_VERSION_PATCH);

constexpr DWORD kWindowStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
constexpr int kClientWidth = 430;  // sizes at 100% scaling, from the mockup
constexpr int kMarginX = 18;
constexpr int kMarginTop = 16;
constexpr int kMarginBottom = 18;
constexpr int kLabelLeft = 20;  // after the dot
constexpr int kLabelWidth = 128;
constexpr int kButtonHeight = 30;

constexpr UINT kLookedMessage = WM_APP + 2;  // the looker has looked again
constexpr UINT kDoneMessage = WM_APP + 3;    // wParam: Job, lParam: its result
constexpr UINT_PTR kNoticeTimer = 1;
constexpr UINT_PTR kLookTimer = 2;
constexpr UINT_PTR kProgressTimer = 3;
constexpr DWORD kProgressMs = 200;
constexpr DWORD kNoticeMs = 12'000;
constexpr DWORD kLookMs = 2'000;

const wchar_t* const kSetupClass = kSetupWindowClass;  // host/install.h
const wchar_t kSetupMutex[] = L"Local\\CameraTunnelHostSetup";
const wchar_t kSetupActivate[] = L"CameraTunnelHostSetupActivate";
const wchar_t* const kRuntimesClass = kRuntimesWindowClass;
const wchar_t kRuntimesMutex[] = L"Local\\CameraTunnelHostRuntimes";
const wchar_t kRuntimesActivate[] = L"CameraTunnelHostRuntimesActivate";

// The title bar icon for a tone: the tray icon of that state, or the plain outline.
int IconFor(Tone tone, bool dark) {
    int first = IDI_PLAIN_ON_DARK;
    switch (tone) {
        case Tone::Blue: first = IDI_READY_ON_DARK; break;
        case Tone::Green: first = IDI_LIVE_ON_DARK; break;
        case Tone::Amber: first = IDI_PAUSED_ON_DARK; break;
        case Tone::Red: first = IDI_PROBLEM_ON_DARK; break;
        case Tone::Grey: break;
    }
    return first + (dark ? 0 : 1);
}

std::vector<std::wstring> Words(const std::wstring& list) {
    std::vector<std::wstring> words;
    size_t start = 0;
    while (start <= list.size()) {
        const size_t comma = list.find(L',', start);
        const size_t end = comma == std::wstring::npos ? list.size() : comma;
        if (end > start) words.push_back(list.substr(start, end - start));
        if (comma == std::wstring::npos) break;
        start = comma + 1;
    }
    return words;
}

HANDLE TryMutex(const wchar_t* mutexName) {
    const HANDLE mutex = CreateMutexW(nullptr, FALSE, mutexName);
    if (mutex && GetLastError() != ERROR_ALREADY_EXISTS) return mutex;
    if (mutex) CloseHandle(mutex);
    return nullptr;
}

// Whether the process behind a window runs this program's own file.
bool SameProgramAs(HWND window) {
    DWORD processId = 0;
    GetWindowThreadProcessId(window, &processId);
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (!process) return true;  // cannot tell: treated as the same, so nothing is closed
    wchar_t path[MAX_PATH * 2];
    DWORD size = ARRAYSIZE(path);
    const bool same = !QueryFullProcessImageNameW(process, 0, path, &size) ||
                      SameFile(std::wstring(path, size), OwnExePath());
    CloseHandle(process);
    return same;
}

// One window of this kind per session. Null if one is open already; it has
// then been asked to come to the front. One opened by another program file
// (the installed copy's, while a new download is started) is asked to close
// instead, so that the file just started is the one that shows: its
// Install or Update is what the user is after.
HANDLE TakeInstance(const wchar_t* mutexName, const wchar_t* className, const wchar_t* activateName) {
    if (const HANDLE mutex = TryMutex(mutexName)) return mutex;
    HWND open = FindWindowW(className, L"Camera Tunnel");
    if (open && !SameProgramAs(open)) {
        PostMessageW(open, WM_CLOSE, 0, 0);
        for (int attempt = 0; attempt < 30; ++attempt) {  // up to 3 s
            Sleep(100);
            if (const HANDLE mutex = TryMutex(mutexName)) return mutex;
        }
        open = FindWindowW(className, L"Camera Tunnel");  // busy installing or removing: it stays
    }
    if (open) {
        DWORD processId = 0;
        GetWindowThreadProcessId(open, &processId);
        AllowSetForegroundWindow(processId);
        PostMessageW(open, RegisterWindowMessageW(activateName), 0, 0);
    }
    return nullptr;
}

// What goes into both windows: the frame, the theme and the DPI, the colours
// of the text controls and the drawing of the buttons.
class KitWindow {
public:
    KitWindow(HINSTANCE instance, const WindowOptions& options)
        : instance_(instance), options_(options), demo_(!options.demo.empty()) {}
    virtual ~KitWindow() {
        if (window_) {
            // The derived part is gone already: no message may reach it any more.
            SetWindowLongPtrW(window_, GWLP_USERDATA, 0);
            DestroyWindow(window_);
        }
        if (windowBrush_) DeleteObject(windowBrush_);
        for (HBRUSH brush : toneBrush_) {
            if (brush) DeleteObject(brush);
        }
        for (HICON icon : {smallIcon_, bigIcon_}) {
            if (icon) DestroyIcon(icon);
        }
    }
    KitWindow(const KitWindow&) = delete;
    KitWindow& operator=(const KitWindow&) = delete;

    bool Create(const wchar_t* className, const wchar_t* activateName) {
        const std::wstring name = std::wstring(className) + (demo_ ? L"Demo" : L"");
        bigIcon_ = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                                 GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON),
                                                 LR_DEFAULTCOLOR));
        WNDCLASSEXW windowClass{};
        windowClass.cbSize = sizeof windowClass;
        windowClass.lpfnWndProc = WindowProc;
        windowClass.hInstance = instance_;
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.hIcon = bigIcon_;
        windowClass.lpszClassName = name.c_str();
        RegisterClassExW(&windowClass);
        window_ = CreateWindowExW(0, name.c_str(), demo_ ? L"Camera Tunnel (demo)" : L"Camera Tunnel",
                                  kWindowStyle, CW_USEDEFAULT, CW_USEDEFAULT, 480, 320, nullptr, nullptr,
                                  instance_, this);
        if (!window_) return false;
        dpi_ = static_cast<int>(GetDpiForWindow(window_));
        activateMessage_ = RegisterWindowMessageW(activateName);
        MakeControls();
        ApplyTheme();
        fonts_.Make(dpi_);
        UseFonts();
        Refresh();
        kit::CenterOnScreen(window_);
        // A demo window is for looking at, so it does not take the keyboard.
        ShowWindow(window_, demo_ ? SW_SHOWNOACTIVATE : SW_SHOWNORMAL);
        if (!demo_) Started();
        return true;
    }

    int Run() {
        MSG message;
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            if (window_ && IsDialogMessageW(window_, &message)) continue;  // Tab, Enter, Esc
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        return 0;
    }

protected:
    int S(int px) const { return Scale(px, dpi_); }
    const Palette& Colors() const { return dark_ ? kit::kDark : kit::kLight; }

    HWND Button(const wchar_t* label, int id, DWORD style = BS_PUSHBUTTON) {
        const HWND button = kit::MakeButton(window_, instance_, label, id, style);
        buttons_.push_back(button);
        return button;
    }
    HWND Text(DWORD style = 0) { return kit::MakeText(window_, instance_, style); }

    void Place(HWND control, const RECT& at) {
        MoveWindow(control, at.left, at.top, at.right - at.left, at.bottom - at.top, TRUE);
    }

    // Sizes the window to a client area of the given height.
    void SizeTo(int clientHeight) {
        RECT wanted{0, 0, S(kClientWidth), clientHeight};
        AdjustWindowRectExForDpi(&wanted, kWindowStyle, FALSE, 0, static_cast<UINT>(dpi_));
        RECT now{};
        GetWindowRect(window_, &now);
        if (now.right - now.left != wanted.right - wanted.left ||
            now.bottom - now.top != wanted.bottom - wanted.top) {
            SetWindowPos(window_, nullptr, 0, 0, wanted.right - wanted.left, wanted.bottom - wanted.top,
                         SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }

    void SetTitleIcon(Tone tone) {
        const int icon = IconFor(tone, dark_);
        if (icon == iconShown_) return;
        const int size = GetSystemMetricsForDpi(SM_CXSMICON, static_cast<UINT>(dpi_));
        if (const HICON fresh = static_cast<HICON>(
                LoadImageW(instance_, MAKEINTRESOURCEW(icon), IMAGE_ICON, size, size, LR_DEFAULTCOLOR))) {
            SendMessageW(window_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(fresh));
            if (smallIcon_) DestroyIcon(smallIcon_);
            smallIcon_ = fresh;
            iconShown_ = icon;
        }
    }

    // A control that has the keyboard and is switched off would keep it, and
    // Tab and Enter would do nothing: the next one that is on gets it.
    void MoveFocusOffDisabled() {
        if (const HWND focus = GetFocus(); focus && IsChild(window_, focus) && !IsWindowEnabled(focus)) {
            const HWND next = GetNextDlgTabItem(window_, focus, FALSE);
            SetFocus(next && next != focus && IsWindowEnabled(next) ? next : window_);
        }
    }

    void Redraw() { RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN); }

    // What the derived window has.
    virtual void MakeControls() = 0;
    virtual void UseFonts() = 0;
    virtual void Refresh() = 0;  // texts, buttons, layout, size
    virtual void Started() {}    // once the window is on screen (not in a demo)
    virtual void DrawShapes(kit::Painter& painter) = 0;
    // A text control's colour, and the tone of the box it sits in (-1: none).
    virtual COLORREF TextColorOf(HWND control, int* boxTone) = 0;
    virtual kit::ControlLook LookOf(int id) = 0;
    virtual void OnCommand(int id) = 0;
    virtual bool OnOther(UINT /*message*/, WPARAM /*wParam*/, LPARAM /*lParam*/) { return false; }
    virtual bool CanClose() { return true; }

    HINSTANCE instance_;
    WindowOptions options_;
    bool demo_;
    HWND window_ = nullptr;
    int dpi_ = 96;
    bool dark_ = false;
    kit::Fonts fonts_;

private:
    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        auto* self = reinterpret_cast<KitWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (self && self->window_ == window) return self->Handle(message, wParam, lParam);
        return DefWindowProcW(window, message, wParam, lParam);
    }

    void ApplyTheme() {
        dark_ = options_.theme >= 0 ? options_.theme == 0 : !kit::AppsUseLightTheme();
        if (windowBrush_) DeleteObject(windowBrush_);
        windowBrush_ = CreateSolidBrush(Colors().window);
        for (int i = 0; i < kToneCount; ++i) {
            if (toneBrush_[i]) DeleteObject(toneBrush_[i]);
            toneBrush_[i] = CreateSolidBrush(Colors().toneBack[i]);
        }
        kit::SetDarkTitleBar(window_, dark_);
        iconShown_ = -1;  // the title bar icon has a light and a dark version
    }

    LRESULT Handle(UINT message, WPARAM wParam, LPARAM lParam) {
        if (message == activateMessage_ && activateMessage_ != 0) {
            // A second start: this window comes to the front instead.
            if (IsIconic(window_)) ShowWindow(window_, SW_RESTORE);
            SetForegroundWindow(window_);
            return 0;
        }
        if (OnOther(message, wParam, lParam)) return 0;
        switch (message) {
            case WM_COMMAND:
                if (HIWORD(wParam) == BN_CLICKED) {
                    if (LOWORD(wParam) == IDCANCEL) PostMessageW(window_, WM_CLOSE, 0, 0);  // Esc
                    else OnCommand(LOWORD(wParam));
                }
                return 0;

            case WM_NOTIFY: {
                const auto* header = reinterpret_cast<const NMHDR*>(lParam);
                if (header->code == NM_CUSTOMDRAW &&
                    std::find(buttons_.begin(), buttons_.end(), header->hwndFrom) != buttons_.end()) {
                    const auto* draw = reinterpret_cast<const NMCUSTOMDRAW*>(lParam);
                    if (draw->dwDrawStage == CDDS_PREPAINT) {
                        kit::PaintControl(*draw, Colors(), windowBrush_, fonts_.smallText, dpi_,
                                          LookOf(static_cast<int>(header->idFrom)));
                        return CDRF_SKIPDEFAULT;  // drawn here, in the window's own colours
                    }
                }
                return CDRF_DODEFAULT;
            }

            case WM_CTLCOLORBTN:
                SetBkColor(reinterpret_cast<HDC>(wParam), Colors().window);
                return reinterpret_cast<LRESULT>(windowBrush_);

            case WM_CTLCOLORSTATIC: {
                const HDC dc = reinterpret_cast<HDC>(wParam);
                int boxTone = -1;
                SetTextColor(dc, TextColorOf(reinterpret_cast<HWND>(lParam), &boxTone));
                if (boxTone >= 0 && boxTone < kToneCount) {
                    SetBkColor(dc, Colors().toneBack[boxTone]);
                    return reinterpret_cast<LRESULT>(toneBrush_[boxTone]);
                }
                SetBkColor(dc, Colors().window);
                return reinterpret_cast<LRESULT>(windowBrush_);
            }

            case WM_ERASEBKGND: {
                RECT client{};
                GetClientRect(window_, &client);
                FillRect(reinterpret_cast<HDC>(wParam), &client, windowBrush_);
                return 1;
            }

            case WM_PAINT:
                kit::PaintBuffered(window_, [this](HDC dc) { Draw(dc); });
                return 0;

            case WM_PRINTCLIENT:
                Draw(reinterpret_cast<HDC>(wParam));
                return 0;

            case WM_SETTINGCHANGE:
                if (lParam && wcscmp(reinterpret_cast<const wchar_t*>(lParam), L"ImmersiveColorSet") == 0) {
                    ApplyTheme();
                    Refresh();
                    RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
                }
                return 0;

            case WM_DPICHANGED: {
                dpi_ = HIWORD(wParam);
                const auto* suggested = reinterpret_cast<const RECT*>(lParam);
                SetWindowPos(window_, nullptr, suggested->left, suggested->top, 0, 0,
                             SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                fonts_.Make(dpi_);
                UseFonts();
                iconShown_ = -1;
                Refresh();
                return 0;
            }

            case WM_CLOSE:
                if (!CanClose()) {
                    MessageBeep(MB_ICONWARNING);
                    return 0;
                }
                DestroyWindow(window_);
                return 0;

            case WM_DESTROY:
                PostQuitMessage(0);
                return 0;

            case WM_NCDESTROY: {
                const HWND window = window_;
                window_ = nullptr;
                return DefWindowProcW(window, message, wParam, lParam);
            }
        }
        return DefWindowProcW(window_, message, wParam, lParam);
    }

    void Draw(HDC hdc) {
        RECT client{};
        GetClientRect(window_, &client);
        FillRect(hdc, &client, windowBrush_);
        // Only the shapes (with smooth edges); the words are text controls on top.
        kit::Painter painter(hdc, dpi_);
        DrawShapes(painter);
    }

    UINT activateMessage_ = 0;
    HBRUSH windowBrush_ = nullptr;
    HBRUSH toneBrush_[kToneCount] = {};
    HICON smallIcon_ = nullptr, bigIcon_ = nullptr;
    int iconShown_ = -1;
    std::vector<HWND> buttons_;
};

// ---- the setup window --------------------------------------------------------------------

// What the setup window looks at every two seconds, on a thread of its own
// (asking the running program can take a moment).
struct Looked {
    bool installed = false;
    uint32_t installedVersion = 0;
    HostReport host;
    PanelCheck panel;
    bool fileWithoutPanel = false;  // a panel is installed; this file has none to replace it with
    bool signIn = true;  // what the check box shows
};

Looked LookNow(bool ownCopy) {
    Looked looked;
    const std::wstring installed = InstalledExePath();
    const DWORD attributes = installed.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(installed.c_str());
    looked.installed = attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
    if (looked.installed) looked.installedVersion = FileVersionNumber(installed);
    looked.host = AskHost(1500);
    // The panel that counts: the installed one once there is one, else the one
    // that came with this file.
    looked.panel = CheckPanel(looked.installed || ownCopy ? installed : OwnExePath());
    if (looked.installed && !ownCopy && looked.panel.folder) {
        const std::wstring own = PanelPathBeside(OwnExePath());
        const DWORD ownPanel = own.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(own.c_str());
        looked.fileWithoutPanel = ownPanel == INVALID_FILE_ATTRIBUTES || (ownPanel & FILE_ATTRIBUTE_DIRECTORY) != 0;
    }
    looked.signIn = looked.installed ? AutostartEnabled() : AutostartWanted();
    return looked;
}

enum SetupId { kIdMain = 100, kIdRemove, kIdOpen, kIdRuntimes, kIdSignIn };
enum class Job : WPARAM { Install = 1, Remove, OpenPanel };

class SetupWindow : public KitWindow {
public:
    using KitWindow::KitWindow;
    ~SetupWindow() override { StopLooking(); }

private:
    void MakeControls() override {
        heading_ = Text(SS_CENTERIMAGE);
        kit::SetText(heading_, kSetupHeading);
        for (int i = 0; i < 4; ++i) {
            rowLabel_[i] = Text(SS_CENTERIMAGE);
            rowValue_[i] = Text(SS_CENTERIMAGE | SS_ENDELLIPSIS);
        }
        hint_ = Text();
        note_ = Text();
        main_ = Button(L"Install", kIdMain);
        remove_ = Button(L"Remove", kIdRemove);
        open_ = Button(L"Open Camera Tunnel", kIdOpen);
        runtimes_ = Button(kRuntimesButton, kIdRuntimes);
        signIn_ = Button(kSignInBox, kIdSignIn, BS_AUTOCHECKBOX);
        ownCopy_ = !demo_ && IsInstalledCopy();
        if (demo_) Demo();
        else looked_ = LookNow(ownCopy_);  // the first look before the window shows, so it opens right
    }

    void UseFonts() override {
        kit::UseFont(heading_, fonts_.heading);
        for (int i = 0; i < 4; ++i) {
            kit::UseFont(rowLabel_[i], fonts_.body);
            kit::UseFont(rowValue_[i], fonts_.bold);
        }
        for (HWND control : {hint_, note_, main_, remove_, open_, runtimes_, signIn_}) {
            kit::UseFont(control, fonts_.smallText);
        }
    }

    void Started() override {
        SetFocus(main_);
        StartLooking();
    }

    // The made-up states of --demo, as words separated by commas: one of
    // notinstalled, installing, installed, justinstalled, older, removed;
    // own (the installed copy shows the window); other (the program that
    // runs is not the installed one); off, idle, live, paused or
    // problem for the program; ready, nopanel, missing, net or war for the
    // panel; fileonly (a panel is installed, this file has none); and a result: installfail, nostop, busy, panelopen, removefail,
    // removedmsg, startfail, savefail.
    void Demo() {
        demoFacts_.installation = SetupFacts::Installation::NotInstalled;
        demoFacts_.installedVersion = kOwnVersion;
        bool hostGiven = false;
        for (const std::wstring& word : Words(options_.demo)) {
            using I = SetupFacts::Installation;
            using H = SetupFacts::Host;
            using P = SetupFacts::Panel;
            using R = SetupFacts::Result;
            if (word == L"installing") demoFacts_.installation = I::Installing;
            else if (word == L"installed") demoFacts_.installation = I::Installed;
            else if (word == L"justinstalled") demoFacts_.installation = I::Installed, demoFacts_.justInstalled = true;
            else if (word == L"older") demoFacts_.installation = I::Older;
            else if (word == L"removed") demoFacts_.installation = I::Removed, demoFacts_.ownCopy = true;
            else if (word == L"own") demoFacts_.ownCopy = true;
            else if (word == L"other") demoFacts_.otherCopy = true;
            else if (word == L"off") demoFacts_.host = H::NotRunning, hostGiven = true;
            else if (word == L"idle") demoFacts_.host = H::Idle, hostGiven = true;
            else if (word == L"live") {
                demoFacts_.host = H::Live;
                demoFacts_.width = 1280;
                demoFacts_.height = 720;
                demoFacts_.fpsTimes10 = 291;
                hostGiven = true;
            } else if (word == L"paused") demoFacts_.host = H::Paused, hostGiven = true;
            else if (word == L"problem") demoFacts_.host = H::Problem, hostGiven = true;
            else if (word == L"nopanel") demoFacts_.panel = P::NoFolder;
            else if (word == L"missing") demoFacts_.panel = P::NeedsBoth;
            else if (word == L"net") demoFacts_.panel = P::NeedsDotNet;
            else if (word == L"war") demoFacts_.panel = P::NeedsAppRuntime;
            else if (word == L"fileonly") demoFacts_.fileWithoutPanel = true;
            else if (word == L"installfail") demoFacts_.result = R::InstallFailed;
            else if (word == L"nostop") demoFacts_.result = R::DidNotStop;
            else if (word == L"busy") demoFacts_.result = R::WindowBusy;
            else if (word == L"panelopen") demoFacts_.result = R::PanelOpen;
            else if (word == L"removefail") demoFacts_.result = R::RemoveFailed;
            else if (word == L"removedmsg") demoFacts_.result = R::Removed;
            else if (word == L"startfail") demoFacts_.result = R::StartFailed;
            else if (word == L"savefail") demoFacts_.result = R::SaveFailed;
        }
        if (!hostGiven) {
            const bool on = demoFacts_.installation == SetupFacts::Installation::Installed ||
                            demoFacts_.installation == SetupFacts::Installation::Older;
            demoFacts_.host = on ? SetupFacts::Host::Idle : SetupFacts::Host::NotRunning;
        }
    }

    SetupFacts Facts() const {
        if (demo_) return demoFacts_;
        SetupFacts facts;
        using I = SetupFacts::Installation;
        if (removed_) facts.installation = I::Removed;
        else if (busy_ == Job::Install) facts.installation = I::Installing;
        else if (!looked_.installed) facts.installation = I::NotInstalled;
        else if (looked_.installedVersion != 0 && looked_.installedVersion < kOwnVersion) facts.installation = I::Older;
        else facts.installation = I::Installed;
        facts.installedVersion = looked_.installedVersion;
        facts.ownCopy = ownCopy_;
        facts.justInstalled = justInstalled_;
        const HostReport& host = looked_.host;
        facts.otherCopy = host.answered && !host.installedCopy;
        if (!host.answered) facts.host = SetupFacts::Host::NotRunning;
        else if (host.paused || host.state == HostReport::State::Paused) facts.host = SetupFacts::Host::Paused;
        else if (host.state == HostReport::State::Problem) facts.host = SetupFacts::Host::Problem;
        // Just after a stream the state stays live for a few seconds with the
        // camera closed already; here that is idle.
        else if (host.state == HostReport::State::Live && !host.recent) facts.host = SetupFacts::Host::Live;
        else facts.host = SetupFacts::Host::Idle;
        facts.width = host.width;
        facts.height = host.height;
        facts.fpsTimes10 = host.fpsTimes10;
        const PanelCheck& panel = looked_.panel;
        if (!panel.folder) facts.panel = SetupFacts::Panel::NoFolder;
        else if (!panel.dotNet && !panel.appRuntime) facts.panel = SetupFacts::Panel::NeedsBoth;
        else if (!panel.dotNet) facts.panel = SetupFacts::Panel::NeedsDotNet;
        else if (!panel.appRuntime) facts.panel = SetupFacts::Panel::NeedsAppRuntime;
        facts.fileWithoutPanel = looked_.fileWithoutPanel;
        facts.result = noticeOn_ ? result_ : SetupFacts::Result::None;
        facts.removing = busy_ == Job::Remove || busy_ == Job::OpenPanel;
        return facts;
    }

    void Refresh() override {
        text_ = DescribeSetup(Facts());
        for (int i = 0; i < 4; ++i) {
            kit::SetText(rowLabel_[i], text_.rows[i].label);
            kit::SetText(rowValue_[i], text_.rows[i].value);
        }
        kit::SetText(hint_, text_.hint);
        kit::SetText(note_, text_.hasPanelNote ? text_.panelNote : L"");
        kit::SetText(main_, text_.mainButton);
        kit::SetText(open_, text_.openButton);
        EnableWindow(main_, text_.mainEnabled);
        EnableWindow(remove_, text_.removeEnabled);
        EnableWindow(open_, text_.openEnabled);
        EnableWindow(signIn_, text_.signInEnabled);
        ShowWindow(runtimes_, text_.runtimesButton ? SW_SHOWNA : SW_HIDE);
        ShowWindow(note_, text_.hasPanelNote ? SW_SHOWNA : SW_HIDE);
        const bool signIn = demo_ ? true : looked_.signIn;
        if ((Button_GetCheck(signIn_) == BST_CHECKED) != signIn) {
            Button_SetCheck(signIn_, signIn ? BST_CHECKED : BST_UNCHECKED);
        }
        MoveFocusOffDisabled();
        SetTitleIcon(text_.icon);
        Layout();
        Redraw();
    }

    void Layout() {
        const HDC dc = GetDC(window_);
        const int left = S(kMarginX);
        const int right = S(kClientWidth - kMarginX);
        int y = S(kMarginTop);

        headingRect_ = {left, y, right, y + kit::LineHeight(dc, fonts_.heading)};
        Place(heading_, headingRect_);
        y = headingRect_.bottom + S(12) - S(5);  // the rows bring 5 of padding themselves
        const int rowHeight = kit::LineHeight(dc, fonts_.body) + S(10);
        for (int i = 0; i < 4; ++i) {
            rowRect_[i] = {left, y, right, y + rowHeight};
            const RECT label{left + S(kLabelLeft), y, left + S(kLabelLeft + kLabelWidth), y + rowHeight};
            Place(rowLabel_[i], label);
            Place(rowValue_[i], RECT{label.right + S(6), y, right, y + rowHeight});
            y += rowHeight;
        }

        y += S(12);
        hintRect_ = {left, y, right, y + kit::HintBoxHeight(dc, fonts_.smallText, text_.hint, right - left, dpi_)};
        Place(hint_, kit::HintTextRect(hintRect_, dpi_));
        y = hintRect_.bottom;
        if (text_.hasPanelNote) {
            y += S(12);
            noteRect_ = {left, y, right,
                         y + kit::HintBoxHeight(dc, fonts_.smallText, text_.panelNote, right - left, dpi_)};
            Place(note_, kit::HintTextRect(noteRect_, dpi_));
            y = noteRect_.bottom;
        }
        const int boxHeight = std::max(S(20), kit::LineHeight(dc, fonts_.smallText) + S(4));
        ReleaseDC(window_, dc);

        y += S(14);
        const int height = S(kButtonHeight);
        const int mainWidth = kit::ButtonWidth(window_, main_, fonts_.smallText, dpi_, false);
        const int removeWidth = kit::ButtonWidth(window_, remove_, fonts_.smallText, dpi_, false);
        const int openWidth = kit::ButtonWidth(window_, open_, fonts_.smallText, dpi_, false);
        MoveWindow(main_, left, y, mainWidth, height, TRUE);
        MoveWindow(remove_, left + mainWidth + S(8), y, removeWidth, height, TRUE);
        MoveWindow(open_, right - openWidth, y, openWidth, height, TRUE);
        y += height;
        if (text_.runtimesButton) {
            y += S(14);
            MoveWindow(runtimes_, left, y,
                       kit::ButtonWidth(window_, runtimes_, fonts_.smallText, dpi_, false), height, TRUE);
            y += height;
        }

        y += S(14);
        MoveWindow(signIn_, left, y,
                   S(14 + 8) + kit::TextWidth(window_, fonts_.smallText, kSignInBox) + S(6), boxHeight, TRUE);
        y += boxHeight + S(kMarginBottom);
        SizeTo(y);
    }

    void DrawShapes(kit::Painter& painter) override {
        for (int i = 0; i < 4; ++i) painter.Dot(rowRect_[i], text_.rows[i].tone);
        painter.HintBox(hintRect_, text_.hintTone, Colors());
        if (text_.hasPanelNote) painter.HintBox(noteRect_, Tone::Amber, Colors());
    }

    COLORREF TextColorOf(HWND control, int* boxTone) override {
        const Palette& colors = Colors();
        for (int i = 0; i < 4; ++i) {
            if (control == rowLabel_[i]) return colors.text2;
            if (control == rowValue_[i]) return colors.tone[static_cast<int>(text_.rows[i].tone)];
        }
        if (control == hint_) *boxTone = static_cast<int>(text_.hintTone);
        if (control == note_) *boxTone = static_cast<int>(Tone::Amber);
        return colors.text;
    }

    kit::ControlLook LookOf(int id) override {
        kit::ControlLook look;
        look.checkBox = id == kIdSignIn;
        look.primary = id == kIdMain && text_.mainPrimary;
        return look;  // no shields: nothing here needs administrator rights
    }

    void OnCommand(int id) override {
        if (demo_) return;
        switch (id) {
            case kIdMain: Begin(Job::Install); break;
            case kIdRemove: Begin(Job::Remove); break;
            case kIdOpen:
                if (text_.openStarts) {
                    if (!StartHostProgram(InstalledExePath())) Notice(SetupFacts::Result::StartFailed);
                    LookAgain();
                } else {
                    Begin(Job::OpenPanel);
                }
                break;
            case kIdRuntimes: {
                std::wstring switches = L"--runtimes";
                if (!PretendedRuntimes().empty()) switches += L" --pretend-runtimes " + PretendedRuntimes();
                StartThisProgram(switches);
                break;
            }
            case kIdSignIn: SignInClicked(); break;
        }
    }

    // Install, Remove and opening the panel run on a thread of their own: each
    // waits for the running program to stop or answer, and the window must
    // stay alive meanwhile. The result comes back as kDoneMessage.
    void Begin(Job job) {
        if (busy_ != Job{}) return;
        busy_ = job;
        noticeOn_ = false;
        KillTimer(window_, kNoticeTimer);
        Refresh();
        const HWND window = window_;
        std::thread([window, job] {
            LPARAM result = 0;
            if (job == Job::Install) result = static_cast<LPARAM>(Install());
            else if (job == Job::Remove) result = static_cast<LPARAM>(Uninstall());
            else result = StartPanelBeside(InstalledExePath()) ? 1 : 0;
            PostMessageW(window, kDoneMessage, static_cast<WPARAM>(job), result);
        }).detach();
    }

    void Done(Job job, LPARAM result) {
        busy_ = Job{};
        using R = SetupFacts::Result;
        if (job == Job::Install) {
            switch (static_cast<InstallResult>(result)) {
                case InstallResult::Done: justInstalled_ = true; break;
                case InstallResult::PanelNotReplaced: justInstalled_ = true; Notice(R::PanelOpen); break;
                case InstallResult::DidNotStop: Notice(R::DidNotStop); break;
                case InstallResult::WindowBusy: Notice(R::WindowBusy); break;
                case InstallResult::NotStarted: justInstalled_ = true; Notice(R::StartFailed); break;
                case InstallResult::Failed: Notice(R::InstallFailed); break;
            }
        } else if (job == Job::Remove) {
            switch (static_cast<RemoveResult>(result)) {
                case RemoveResult::Done:
                    justInstalled_ = false;
                    if (ownCopy_) removed_ = true;  // this window's own file is gone
                    else Notice(R::Removed);
                    break;
                case RemoveResult::DidNotStop: Notice(R::DidNotStop); break;
                case RemoveResult::WindowBusy: Notice(R::WindowBusy); break;
                case RemoveResult::Incomplete: Notice(R::RemoveFailed); break;
            }
        } else if (result == 0) {
            Notice(R::StartFailed);
        }
        LookAgain();
        Refresh();
    }

    void SignInClicked() {
        const bool on = Button_GetCheck(signIn_) == BST_CHECKED;
        const bool saved = looked_.installed ? SetAutostart(on, InstalledExePath()) : SetAutostartWanted(on);
        if (!saved) Notice(SetupFacts::Result::SaveFailed);
        looked_.signIn = looked_.installed ? AutostartEnabled() : AutostartWanted();  // what is really set
        Refresh();
    }

    // A result in the advice line for a while.
    void Notice(SetupFacts::Result result) {
        result_ = result;
        noticeOn_ = true;
        SetTimer(window_, kNoticeTimer, kNoticeMs, nullptr);
        Refresh();
    }

    bool OnOther(UINT message, WPARAM wParam, LPARAM lParam) override {
        switch (message) {
            case kLookedMessage: {
                {
                    const std::lock_guard<std::mutex> lock(lookedMutex_);
                    looked_ = fresh_;
                }
                Refresh();
                return true;
            }
            case kDoneMessage:
                Done(static_cast<Job>(wParam), lParam);
                return true;
            case WM_TIMER:
                if (wParam == kNoticeTimer) {
                    KillTimer(window_, kNoticeTimer);
                    noticeOn_ = false;
                    Refresh();
                }
                return true;
            case WM_DESTROY:
                StopLooking();
                return false;  // the frame handles the rest
        }
        return false;
    }

    // Not in the middle of an install or a removal: its result is reported here.
    bool CanClose() override { return busy_ == Job{} || busy_ == Job::OpenPanel; }

    // The looker: a thread that looks every two seconds, and at once when asked.
    void StartLooking() {
        wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!wake_ || !stop_) return;
        const HWND window = window_;
        const bool ownCopy = ownCopy_;
        looker_ = std::thread([this, window, ownCopy] {
            const HANDLE events[2] = {stop_, wake_};
            while (WaitForMultipleObjects(2, events, FALSE, kLookMs) != WAIT_OBJECT_0) {
                const Looked looked = LookNow(ownCopy);
                {
                    const std::lock_guard<std::mutex> lock(lookedMutex_);
                    fresh_ = looked;
                }
                PostMessageW(window, kLookedMessage, 0, 0);
            }
        });
    }

    void LookAgain() {
        if (wake_) SetEvent(wake_);
    }

    void StopLooking() {
        if (stop_) SetEvent(stop_);
        if (looker_.joinable()) looker_.join();
        for (HANDLE* event : {&wake_, &stop_}) {
            if (*event) CloseHandle(*event);
            *event = nullptr;
        }
    }

    HWND heading_ = nullptr, rowLabel_[4] = {}, rowValue_[4] = {}, hint_ = nullptr, note_ = nullptr;
    HWND main_ = nullptr, remove_ = nullptr, open_ = nullptr, runtimes_ = nullptr, signIn_ = nullptr;
    RECT headingRect_{}, rowRect_[4]{}, hintRect_{}, noteRect_{};
    SetupText text_;
    SetupFacts demoFacts_;
    Looked looked_;
    bool ownCopy_ = false;
    bool justInstalled_ = false;
    bool removed_ = false;
    Job busy_{};
    bool noticeOn_ = false;
    SetupFacts::Result result_ = SetupFacts::Result::None;

    std::thread looker_;
    std::mutex lookedMutex_;
    Looked fresh_;
    HANDLE wake_ = nullptr, stop_ = nullptr;
};

// ---- the runtimes dialog -----------------------------------------------------------------

enum RuntimesId { kIdPageDotNet = 200, kIdPageAppRuntime, kIdClose, kIdInstall };

// The dialog's made-up states: what is missing, and optionally, after a comma,
// a step or a result of Install. False for words that are not one.
bool RuntimesDemo(const std::wstring& demo, bool (&missing)[2], RuntimesProgress* progress) {
    const std::vector<std::wstring> words = Words(demo);
    if (words.empty() || words.size() > 2) return false;
    if (words[0] != L"ok" && words[0] != L"missing" && words[0] != L"net" && words[0] != L"war") return false;
    missing[0] = words[0] == L"missing" || words[0] == L"net";
    missing[1] = words[0] == L"missing" || words[0] == L"war";
    if (words.size() == 1) return true;
    using S = RuntimesProgress::Step;
    using R = RuntimesProgress::Result;
    const std::wstring& word = words[1];
    const auto both = [&](R result) {
        for (int i = 0; i < 2; ++i) progress->result[i] = missing[i] ? result : R::Done;
    };
    progress->code[0] = 1603;
    progress->code[1] = 0x80073D02;
    if (word == L"download") {
        progress->step = S::Downloading;
        progress->size[0] = progress->got[0] = 33'000'000;
        progress->size[1] = 125'500'000;
        progress->got[1] = 57'000'000;
    } else if (word == L"prompt") progress->step = S::Approval;
    else if (word == L"installing") progress->step = S::Installing;
    else if (word == L"declined") {
        progress->result[0] = R::Declined;  // the other one goes through, or fails
        progress->result[1] = R::InstallerFailed;
    } else if (word == L"offline") both(R::DownloadFailed);
    else if (word == L"notsaved") both(R::NotSaved);
    else if (word == L"badfile") both(R::NotMicrosoft);
    else if (word == L"failed") both(R::InstallerFailed);
    else if (word == L"notlisted") both(R::Done);
    else return false;
    return true;
}

class RuntimesWindow : public KitWindow {
public:
    using KitWindow::KitWindow;

private:
    void MakeControls() override {
        heading_ = Text(SS_CENTERIMAGE);
        kit::SetText(heading_, kRuntimesHeading);
        intro_ = Text();
        for (int i = 0; i < 2; ++i) {
            name_[i] = Text(SS_CENTERIMAGE);
            state_[i] = Text(SS_CENTERIMAGE);
            how_[i] = Text();
            page_[i] = Button(kOpenPageButton, i == 0 ? kIdPageDotNet : kIdPageAppRuntime);
        }
        end_ = Text();
        install_ = Button(L"Install", kIdInstall);
        close_ = Button(L"Close", kIdClose);
        Look();
    }

    void UseFonts() override {
        kit::UseFont(heading_, fonts_.heading);
        for (int i = 0; i < 2; ++i) {
            kit::UseFont(name_[i], fonts_.bold);
            kit::UseFont(state_[i], fonts_.bold);
            kit::UseFont(how_[i], fonts_.smallText);
            kit::UseFont(page_[i], fonts_.smallText);
        }
        for (HWND control : {intro_, end_, install_, close_}) kit::UseFont(control, fonts_.smallText);
    }

    void Started() override {
        SetFocus(text_.installEnabled ? install_ : close_);
        SetTimer(window_, kLookTimer, kLookMs, nullptr);  // looking is quick: no thread
    }

    // The dialog's state: from --demo, or from this PC and from Install.
    void Look() {
        if (demo_) {
            RuntimesDemo(options_.demo, missing_, &progress_);
        } else {
            const PanelCheck check = CheckPanel(OwnExePath());
            missing_[0] = !check.dotNet;
            missing_[1] = !check.appRuntime;
        }
        Show();
    }

    void Show() {
        const RuntimesText fresh = DescribeRuntimes(missing_[0], missing_[1], progress_);
        bool same = shown_ && fresh.end == text_.end && fresh.box == text_.box &&
                    fresh.installEnabled == text_.installEnabled && fresh.install == text_.install &&
                    fresh.closeButton == text_.closeButton;
        bool moved = false;  // only the download has moved on
        for (int i = 0; i < 2; ++i) {
            const RuntimesText::Row& a = fresh.rows[i];
            const RuntimesText::Row& b = text_.rows[i];
            same = same && a.missing == b.missing && a.tone == b.tone && a.page == b.page && (a.bar < 0) == (b.bar < 0);
            moved = moved || a.state != b.state || a.bar != b.bar;
        }
        text_ = fresh;
        shown_ = true;
        if (!window_ || !IsWindowVisible(window_)) return;  // Create does the first one
        if (!same) {
            Refresh();
        } else if (moved) {
            for (int i = 0; i < 2; ++i) {
                kit::SetText(state_[i], text_.rows[i].state);
                InvalidateRect(window_, &barRect_[i], FALSE);
            }
            Layout();
        }
    }

    void Refresh() override {
        kit::SetText(intro_, text_.intro);
        for (int i = 0; i < 2; ++i) {
            kit::SetText(name_[i], text_.rows[i].name);
            kit::SetText(state_[i], text_.rows[i].state);
            kit::SetText(how_[i], text_.rows[i].how);
            ShowWindow(how_[i], text_.rows[i].page ? SW_SHOWNA : SW_HIDE);
            ShowWindow(page_[i], text_.rows[i].page ? SW_SHOWNA : SW_HIDE);
            EnableWindow(page_[i], text_.rows[i].page);
        }
        kit::SetText(end_, text_.end);
        kit::SetText(install_, text_.installButton);
        ShowWindow(install_, text_.install ? SW_SHOWNA : SW_HIDE);
        EnableWindow(install_, text_.installEnabled);
        kit::SetText(close_, text_.closeButton);
        EnableWindow(close_, text_.closeEnabled);
        MoveFocusOffDisabled();
        if (GetForegroundWindow() == window_ &&
            (GetFocus() == nullptr || GetFocus() == window_ || !IsWindowVisible(GetFocus()))) {
            SetFocus(text_.installEnabled ? install_ : text_.closeEnabled ? close_ : window_);
        }
        SetTitleIcon(Tone::Grey);
        Layout();
        Redraw();
    }

    // Text wrapped to a width: its height.
    int Wrapped(HDC dc, HFONT font, const std::wstring& words, int width) {
        RECT text{0, 0, width, 0};
        const HGDIOBJ old = SelectObject(dc, font);
        DrawTextW(dc, words.c_str(), -1, &text, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(dc, old);
        return text.bottom;
    }

    void Layout() {
        const HDC dc = GetDC(window_);
        const int left = S(kMarginX);
        const int right = S(kClientWidth - kMarginX);
        int y = S(kMarginTop);

        const RECT heading{left, y, right, y + kit::LineHeight(dc, fonts_.heading)};
        Place(heading_, heading);
        y = heading.bottom + S(12);
        const int introHeight = Wrapped(dc, fonts_.smallText, text_.intro, right - left);
        Place(intro_, RECT{left, y, right, y + introHeight});
        y += introHeight + S(4);

        const int textLeft = left + S(14 + 8);  // after the dot's column
        const int rowHeight = S(kButtonHeight);
        for (int i = 0; i < 2; ++i) {
            y += S(10);
            rowRect_[i] = {left, y, right, y + rowHeight};
            const int nameWidth = kit::TextWidth(window_, fonts_.bold, text_.rows[i].name);
            const int stateWidth = kit::TextWidth(window_, fonts_.bold, text_.rows[i].state);
            const int pageWidth = kit::ButtonWidth(window_, page_[i], fonts_.smallText, dpi_, false);
            MoveWindow(page_[i], right - pageWidth, y, pageWidth, rowHeight, TRUE);
            const int roomRight = text_.rows[i].page ? right - pageWidth - S(8) : right;
            Place(name_[i], RECT{textLeft, y, std::min(textLeft + nameWidth, roomRight), y + rowHeight});
            const int stateLeft = textLeft + nameWidth + S(8);
            if (stateLeft + stateWidth <= roomRight) {
                Place(state_[i], RECT{stateLeft, y, stateLeft + stateWidth, y + rowHeight});
                y += rowHeight;
            } else {
                // No room beside the name: under it, as the mockup's text wraps.
                y += rowHeight;
                const int lineHeight = kit::LineHeight(dc, fonts_.bold);
                Place(state_[i], RECT{textLeft, y, textLeft + stateWidth, y + lineHeight});
                y += lineHeight;
            }
            barRect_[i] = {};
            if (text_.rows[i].bar >= 0) {
                barRect_[i] = {textLeft, y, right, y + S(4)};
                y += S(4);
            }
            if (text_.rows[i].page) {
                y += S(6);
                const int howHeight = Wrapped(dc, fonts_.smallText, text_.rows[i].how, right - textLeft);
                Place(how_[i], RECT{textLeft, y, right, y + howHeight});
                y += howHeight;
            }
        }

        y += S(12);
        if (text_.box) {
            endRect_ = {left, y, right, y + kit::HintBoxHeight(dc, fonts_.smallText, text_.end, right - left, dpi_)};
            Place(end_, kit::HintTextRect(endRect_, dpi_));
        } else {
            endRect_ = {left, y, right, y + Wrapped(dc, fonts_.smallText, text_.end, right - left)};
            Place(end_, endRect_);
        }
        y = endRect_.bottom;
        ReleaseDC(window_, dc);

        y += S(14);
        MoveWindow(install_, left, y, kit::ButtonWidth(window_, install_, fonts_.smallText, dpi_, false),
                   S(kButtonHeight), TRUE);
        const int closeWidth = kit::ButtonWidth(window_, close_, fonts_.smallText, dpi_, false);
        MoveWindow(close_, right - closeWidth, y, closeWidth, S(kButtonHeight), TRUE);
        y += S(kButtonHeight) + S(kMarginBottom);
        SizeTo(y);
    }

    void DrawShapes(kit::Painter& painter) override {
        for (int i = 0; i < 2; ++i) {
            painter.Dot(rowRect_[i], text_.rows[i].tone);
            if (text_.rows[i].bar >= 0) painter.Bar(barRect_[i], text_.rows[i].bar, Colors());
        }
        if (text_.box) painter.HintBox(endRect_, text_.endTone, Colors());
    }

    COLORREF TextColorOf(HWND control, int* boxTone) override {
        const Palette& colors = Colors();
        for (int i = 0; i < 2; ++i) {
            if (control == state_[i]) {
                return colors.tone[static_cast<int>(text_.rows[i].tone)];
            }
            if (control == how_[i]) return colors.text2;
        }
        if (control == end_) {
            if (text_.box) *boxTone = static_cast<int>(text_.endTone);
            else return colors.text2;
        }
        return colors.text;
    }

    kit::ControlLook LookOf(int id) override {
        kit::ControlLook look;
        look.primary = id == kIdInstall;
        return look;
    }

    void OnCommand(int id) override {
        if (id == kIdClose) {
            if (progress_.step == RuntimesProgress::Step::Downloading) setup_.Cancel();
            else PostMessageW(window_, WM_CLOSE, 0, 0);
            return;
        }
        if (demo_) return;
        if (id == kIdInstall && text_.installEnabled) {
            // A runtime that only looks missing (--pretend-runtimes) is never installed.
            setup_.Start(missing_[0], missing_[1], window_, !PretendedRuntimes().empty());
            SetTimer(window_, kProgressTimer, kProgressMs, nullptr);
            Follow();
        }
        // One of two fixed addresses, and nothing else, goes to the shell.
        if (id == kIdPageDotNet) ShellExecuteW(window_, L"open", kDotNetPage, nullptr, nullptr, SW_SHOWNORMAL);
        if (id == kIdPageAppRuntime) {
            ShellExecuteW(window_, L"open", kAppRuntimePage, nullptr, nullptr, SW_SHOWNORMAL);
        }
    }

    // Where Install has got to. At its end the PC is looked at before the
    // result is shown, so that an installed runtime is never called missing.
    void Follow() {
        progress_ = setup_.Progress();
        if (progress_.step == RuntimesProgress::Step::Idle) {
            KillTimer(window_, kProgressTimer);
            Look();
        } else {
            Show();
        }
    }

    // Not while an installer runs: its result is reported here. Closing during
    // a download cancels it.
    // Asked of the work itself: what is on screen can be a moment old.
    bool CanClose() override {
        return demo_ || setup_.Cancel() || setup_.Progress().step == RuntimesProgress::Step::Idle;
    }

    bool OnOther(UINT message, WPARAM wParam, LPARAM) override {
        if (message == WM_TIMER && wParam == kLookTimer) {
            Look();
            return true;
        }
        if (message == WM_TIMER && wParam == kProgressTimer) {
            Follow();
            return true;
        }
        return false;
    }

    HWND heading_ = nullptr, intro_ = nullptr, name_[2] = {}, state_[2] = {}, how_[2] = {}, page_[2] = {};
    HWND end_ = nullptr, install_ = nullptr, close_ = nullptr;
    RECT rowRect_[2]{}, barRect_[2]{}, endRect_{};
    RuntimesText text_;
    bool missing_[2] = {};
    RuntimesProgress progress_;
    RuntimeSetup setup_;
    bool shown_ = false;
};

template <typename Window>
int RunOne(HINSTANCE instance, const WindowOptions& options, const wchar_t* mutexName, const wchar_t* className,
           const wchar_t* activateName) {
    HANDLE mutex = nullptr;
    if (options.demo.empty()) {
        mutex = TakeInstance(mutexName, className, activateName);
        if (!mutex) return 0;  // the open one came to the front
    }
    // COM for the shell: opening Microsoft's pages, and the Start menu shortcut Install writes.
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));
    INITCOMMONCONTROLSEX controls{sizeof controls, ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    int code = 1;
    {
        const kit::GdiplusSession gdiplus;
        Window window(instance, options);
        if (window.Create(className, activateName)) code = window.Run();
    }
    if (com) CoUninitialize();
    if (mutex) CloseHandle(mutex);
    return code;
}

}  // namespace

bool SetupDemoKnown(const std::wstring& demo) {
    static const wchar_t* const known[] = {
        L"notinstalled", L"installing", L"installed", L"justinstalled", L"older", L"removed", L"own", L"other",
        L"off", L"idle", L"live", L"paused", L"problem", L"ready", L"nopanel", L"missing", L"net",
        L"war", L"fileonly", L"installfail", L"nostop", L"busy", L"panelopen", L"removefail", L"removedmsg", L"startfail",
        L"savefail"};
    const std::vector<std::wstring> words = Words(demo);
    if (words.empty()) return false;
    for (const std::wstring& word : words) {
        if (std::none_of(std::begin(known), std::end(known), [&](const wchar_t* k) { return word == k; })) {
            return false;
        }
    }
    return true;
}

bool RuntimesDemoKnown(const std::wstring& demo) {
    bool missing[2];
    RuntimesProgress progress;
    return RuntimesDemo(demo, missing, &progress);
}

int RunSetupWindow(HINSTANCE instance, const WindowOptions& options) {
    if (!options.demo.empty() && !SetupDemoKnown(options.demo)) return 2;
    return RunOne<SetupWindow>(instance, options, kSetupMutex, kSetupClass, kSetupActivate);
}

int RunRuntimesWindow(HINSTANCE instance, const WindowOptions& options) {
    if (!options.demo.empty() && !RuntimesDemoKnown(options.demo)) return 2;
    return RunOne<RuntimesWindow>(instance, options, kRuntimesMutex, kRuntimesClass, kRuntimesActivate);
}

}  // namespace cameratunnel
