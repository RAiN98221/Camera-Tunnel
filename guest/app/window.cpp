#include "guest/app/window.h"

#include "common/desktop_rights.h"
#include "common/protocol.h"
#include "common/version.h"
#include "common/window_kit.h"
#include "guest/app/launch.h"
#include "guest/app/monitor.h"
#include "guest/app/resource.h"
#include "guest/app/state.h"
#include "guest/app/text.h"
#include "guest/ids.h"

#include <commctrl.h>
#include <objbase.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <thread>

namespace cameratunnel {

namespace {

constexpr uint32_t kOwnVersion = VersionNumber(
    CAMERATUNNEL_VERSION_MAJOR, CAMERATUNNEL_VERSION_MINOR, CAMERATUNNEL_VERSION_PATCH);

// Shown once this copy's own file is gone: after Remove from the installed copy.
const wchar_t kOwnFileGoneWords[] =
    L"This copy of the program is no longer there. Start cameratunnel-guest.exe again from "
    L"where you saved it.";

constexpr UINT kMonitorMessage = WM_APP + 2;    // the monitor has looked again
constexpr UINT kSetupDoneMessage = WM_APP + 3;  // wParam: kSetup* flags, lParam: SetupResult
constexpr WPARAM kSetupWasInstall = 1;
constexpr WPARAM kSetupTrayWasRunning = 2;
constexpr UINT_PTR kNoticeTimer = 1;
constexpr DWORD kNoticeMs = 12'000;
constexpr DWORD kWindowStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;

// Above IDOK and IDCANCEL, which Enter and Esc send.
enum ControlId { kIdMain = 100, kIdRemove, kIdCamera, kIdSignIn };

// Sizes at 100% scaling, taken from the mockup.
constexpr int kClientWidth = 430;
constexpr int kMarginX = 18;
constexpr int kMarginTop = 16;
constexpr int kMarginBottom = 18;
constexpr int kLabelLeft = 20;    // after the dot
constexpr int kLabelWidth = 128;
constexpr int kButtonHeight = 30;

using kit::Palette;

// The tones' colours are in common/window_kit; their icons are here.
static_assert(kToneCount == 5 && IDI_TRAY_FIRST + 2 * static_cast<int>(Tone::Grey) == IDI_PLAIN_ON_DARK &&
              IDI_TRAY_FIRST + 2 * static_cast<int>(Tone::Green) == IDI_LIVE_ON_DARK &&
              IDI_TRAY_FIRST + 2 * static_cast<int>(Tone::Amber) == IDI_PAUSED_ON_DARK &&
              IDI_TRAY_FIRST + 2 * static_cast<int>(Tone::Red) == IDI_PROBLEM_ON_DARK &&
              IDI_TRAY_FIRST + 2 * static_cast<int>(Tone::Blue) == IDI_READY_ON_DARK);

// The made-up states of --demo.
bool DemoSnapshot(const std::wstring& name, GuestSnapshot& snapshot) {
    snapshot = GuestSnapshot{};
    snapshot.checked = true;
    snapshot.camera = CameraState::Installed;
    snapshot.installedVersion = kOwnVersion;
    snapshot.answer = StatusAnswer::Ok;
    snapshot.host.magic = kMagic;
    snapshot.host.version = kStatusVersion;
    snapshot.host.hostVersion = kOwnVersion;
    const auto state = [&snapshot](HostState value) { snapshot.host.state = static_cast<uint32_t>(value); };
    if (name == L"idle") {
        state(HostState::Ready);
    } else if (name == L"live") {
        state(HostState::Live);
        snapshot.host.width = 1280;
        snapshot.host.height = 720;
        snapshot.host.fpsTimes10 = 291;
    } else if (name == L"paused") {
        state(HostState::Paused);
    } else if (name == L"problem") {
        state(HostState::CameraProblem);
    } else if (name == L"hostoff") {
        snapshot.answer = StatusAnswer::NotRunning;
    } else if (name == L"noreply") {
        snapshot.answer = StatusAnswer::NoReply;
    } else if (name == L"version") {
        snapshot.answer = StatusAnswer::DifferentVersion;
    } else if (name == L"notinstalled") {
        snapshot.camera = CameraState::NotInstalled;
        snapshot.installedVersion = 0;
    } else if (name == L"incomplete") {
        snapshot.camera = CameraState::Incomplete;
    } else if (name == L"older") {
        snapshot.installedVersion = 0;
    } else if (name == L"checking") {
        snapshot.checked = false;
    } else {
        return false;
    }
    return true;
}

class GuestWindow {
public:
    GuestWindow(HINSTANCE instance, const WindowOptions& options)
        : instance_(instance), options_(options), demo_(!options.demo.empty()) {}
    ~GuestWindow() {
        monitor_.Stop();
        if (window_) DestroyWindow(window_);
        if (windowBrush_) DeleteObject(windowBrush_);
        if (hintBrush_) DeleteObject(hintBrush_);
        for (HICON icon : {shield_, smallIcon_, bigIcon_}) {
            if (icon) DestroyIcon(icon);
        }
    }
    GuestWindow(const GuestWindow&) = delete;
    GuestWindow& operator=(const GuestWindow&) = delete;

    bool Create();
    int Run();

private:
    enum class Busy { No, Installing, Removing };

    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT Handle(UINT message, WPARAM wParam, LPARAM lParam);

    int S(int px) const { return kit::Scale(px, dpi_); }
    const Palette& Colors() const { return dark_ ? kit::kDark : kit::kLight; }

    void ApplyTheme();
    void MakeFonts();
    HWND MakeButton(const wchar_t* label, int id, DWORD style) {
        return kit::MakeButton(window_, instance_, label, id, style);
    }
    HWND MakeText(DWORD style) { return kit::MakeText(window_, instance_, style); }
    static void SetText(HWND control, const std::wstring& text) { kit::SetText(control, text); }
    void Show(const GuestSnapshot& snapshot, bool force);
    bool CurrentHint(Tone& tone, std::wstring& words) const;
    int TextWidth(HFONT font, const std::wstring& text) const {
        return kit::TextWidth(window_, font, text);
    }
    int ButtonWidth(HWND button, bool shield) const {
        return kit::ButtonWidth(window_, button, fonts_.smallText, dpi_, shield);
    }
    void Layout();
    void Draw(HDC hdc);
    void PaintControl(const NMCUSTOMDRAW& draw);
    void Notice(Tone tone, std::wstring words);
    void StartSetup(bool install);
    void SetupDone(WPARAM flags, SetupResult result);
    void SignInClicked();

    HINSTANCE instance_;
    WindowOptions options_;
    bool demo_;
    HWND window_ = nullptr;
    // The words are ordinary text controls, so that screen readers find them;
    // the dots and the advice line's box are painted behind them.
    HWND headingText_ = nullptr, rowLabel_[3] = {}, rowValue_[3] = {}, hintText_ = nullptr;
    HWND mainButton_ = nullptr, removeButton_ = nullptr, cameraButton_ = nullptr, signInBox_ = nullptr;
    UINT activateMessage_ = 0;
    int dpi_ = 96;
    bool dark_ = false;
    kit::Fonts fonts_;
    HBRUSH windowBrush_ = nullptr;
    HBRUSH hintBrush_ = nullptr;
    HICON shield_ = nullptr, smallIcon_ = nullptr, bigIcon_ = nullptr;
    int iconShown_ = -1;

    Monitor monitor_;
    GuestSnapshot snapshot_;
    WindowText text_;
    Busy busy_ = Busy::No;
    bool ownFileGone_ = false;  // this copy was the installed one and has been removed
    bool noticeOn_ = false;
    Tone noticeTone_ = Tone::Grey;
    std::wstring notice_;

    RECT headingRect_{}, rowRect_[3]{}, hintRect_{};
    bool hintShown_ = false;
    Tone hintTone_ = Tone::Grey;
    std::wstring hintWords_;
};

bool GuestWindow::Create() {
    const std::wstring className = std::wstring(kWindowClassName) + (demo_ ? L"Demo" : L"");
    bigIcon_ = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                             GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON),
                                             LR_DEFAULTCOLOR));
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof windowClass;
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = instance_;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hIcon = bigIcon_;
    windowClass.lpszClassName = className.c_str();
    RegisterClassExW(&windowClass);

    window_ = CreateWindowExW(0, className.c_str(), demo_ ? L"Camera Tunnel (demo)" : L"Camera Tunnel",
                              kWindowStyle, CW_USEDEFAULT, CW_USEDEFAULT, 480, 320, nullptr, nullptr,
                              instance_, this);
    if (!window_) return false;
    dpi_ = static_cast<int>(GetDpiForWindow(window_));
    activateMessage_ = RegisterWindowMessageW(kActivateMessageName);
    // Started with "Run as administrator", this window would not get that
    // message from a later, ordinary start. It only brings the window to the
    // front, so it is let through; nothing else is.
    if (activateMessage_ != 0 && RunsAboveDesktop()) {
        ChangeWindowMessageFilterEx(window_, activateMessage_, MSGFLT_ALLOW, nullptr);
    }

    headingText_ = MakeText(SS_CENTERIMAGE);
    SetText(headingText_, std::wstring(L"Camera “") + kCameraName + L"”");
    for (int i = 0; i < 3; ++i) {
        rowLabel_[i] = MakeText(SS_CENTERIMAGE);
        rowValue_[i] = MakeText(SS_CENTERIMAGE | SS_ENDELLIPSIS);
    }
    hintText_ = MakeText(0);
    mainButton_ = MakeButton(L"Install", kIdMain, BS_PUSHBUTTON);
    removeButton_ = MakeButton(L"Remove", kIdRemove, BS_PUSHBUTTON);
    cameraButton_ = MakeButton(L"Open the Camera app", kIdCamera, BS_PUSHBUTTON);
    signInBox_ = MakeButton(L"Show the tray icon when I sign in", kIdSignIn, BS_AUTOCHECKBOX);

    // The shield Windows puts on buttons that ask for administrator rights.
    SHSTOCKICONINFO stock{};
    stock.cbSize = sizeof stock;
    if (SUCCEEDED(SHGetStockIconInfo(SIID_SHIELD, SHGSI_ICON | SHGSI_SMALLICON, &stock))) {
        shield_ = stock.hIcon;
    }

    ApplyTheme();
    MakeFonts();
    GuestSnapshot first;
    if (demo_) DemoSnapshot(options_.demo, first);
    Show(first, true);

    kit::CenterOnScreen(window_);  // in the middle of the screen it opens on
    // A demo window is for looking at, so it does not take the keyboard.
    ShowWindow(window_, demo_ ? SW_SHOWNOACTIVATE : SW_SHOWNORMAL);
    if (!demo_) {
        SetFocus(mainButton_);
        monitor_.Start(window_, kMonitorMessage);
    }
    return true;
}

int GuestWindow::Run() {
    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (window_ && IsDialogMessageW(window_, &message)) continue;  // Tab, Enter, Esc
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return 0;
}

void GuestWindow::ApplyTheme() {
    dark_ = options_.theme >= 0 ? options_.theme == 0 : !kit::AppsUseLightTheme();
    if (windowBrush_) DeleteObject(windowBrush_);
    windowBrush_ = CreateSolidBrush(Colors().window);
    kit::SetDarkTitleBar(window_, dark_);  // the title bar follows
    iconShown_ = -1;  // the title bar icon has a light and a dark version
}

void GuestWindow::MakeFonts() {
    fonts_.Make(dpi_);
    kit::UseFont(headingText_, fonts_.heading);
    for (int i = 0; i < 3; ++i) {
        kit::UseFont(rowLabel_[i], fonts_.body);
        kit::UseFont(rowValue_[i], fonts_.bold);
    }
    for (HWND control : {hintText_, mainButton_, removeButton_, cameraButton_, signInBox_}) {
        kit::UseFont(control, fonts_.smallText);
    }
}

LRESULT CALLBACK GuestWindow::WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* self = reinterpret_cast<GuestWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (self && self->window_ == window) return self->Handle(message, wParam, lParam);
    return DefWindowProcW(window, message, wParam, lParam);
}

LRESULT GuestWindow::Handle(UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == activateMessage_ && activateMessage_ != 0) {
        // A second start of the program: this window comes to the front instead.
        if (IsIconic(window_)) ShowWindow(window_, SW_RESTORE);
        SetForegroundWindow(window_);
        return 0;
    }
    switch (message) {
        case kMonitorMessage:
            Show(monitor_.Snapshot(), false);
            return 0;

        case kSetupDoneMessage:
            SetupDone(wParam, static_cast<SetupResult>(lParam));
            return 0;

        case WM_TIMER:
            if (wParam == kNoticeTimer) {
                KillTimer(window_, kNoticeTimer);
                noticeOn_ = false;
                Show(snapshot_, true);
            }
            return 0;

        case WM_COMMAND:
            if (HIWORD(wParam) == BN_CLICKED) {
                switch (LOWORD(wParam)) {
                    case kIdMain: StartSetup(true); break;
                    case kIdRemove: StartSetup(false); break;
                    case kIdCamera:
                        if (!demo_ && !OpenCameraApp(window_)) {
                            Notice(Tone::Red, L"The Camera app could not be opened.");
                        }
                        break;
                    case kIdSignIn: SignInClicked(); break;
                    case IDCANCEL: PostMessageW(window_, WM_CLOSE, 0, 0); break;  // Esc
                }
            }
            return 0;

        case WM_NOTIFY: {
            const auto* header = reinterpret_cast<const NMHDR*>(lParam);
            if (header->code == NM_CUSTOMDRAW &&
                (header->hwndFrom == mainButton_ || header->hwndFrom == removeButton_ ||
                 header->hwndFrom == cameraButton_ || header->hwndFrom == signInBox_)) {
                const auto* draw = reinterpret_cast<const NMCUSTOMDRAW*>(lParam);
                if (draw->dwDrawStage == CDDS_PREPAINT) {
                    PaintControl(*draw);
                    return CDRF_SKIPDEFAULT;  // drawn here, in the window's own colours
                }
            }
            return CDRF_DODEFAULT;
        }

        case WM_CTLCOLORBTN:
            SetBkColor(reinterpret_cast<HDC>(wParam), Colors().window);
            return reinterpret_cast<LRESULT>(windowBrush_);

        case WM_CTLCOLORSTATIC: {
            const Palette& colors = Colors();
            const HDC dc = reinterpret_cast<HDC>(wParam);
            const HWND control = reinterpret_cast<HWND>(lParam);
            COLORREF color = colors.text;
            for (int i = 0; i < 3; ++i) {
                if (control == rowLabel_[i]) color = colors.text2;
                if (control == rowValue_[i]) color = colors.tone[static_cast<int>(text_.rows[i].tone)];
            }
            SetTextColor(dc, color);
            if (control == hintText_ && hintBrush_) {
                SetBkColor(dc, colors.toneBack[static_cast<int>(hintTone_)]);
                return reinterpret_cast<LRESULT>(hintBrush_);
            }
            SetBkColor(dc, colors.window);
            return reinterpret_cast<LRESULT>(windowBrush_);
        }

        case WM_ERASEBKGND: {
            RECT client{};
            GetClientRect(window_, &client);
            FillRect(reinterpret_cast<HDC>(wParam), &client, windowBrush_);
            return 1;
        }

        case WM_PAINT: {
            kit::PaintBuffered(window_, [this](HDC dc) { Draw(dc); });
            return 0;
        }

        case WM_PRINTCLIENT:
            Draw(reinterpret_cast<HDC>(wParam));
            return 0;

        case WM_SETTINGCHANGE:
            if (lParam && wcscmp(reinterpret_cast<const wchar_t*>(lParam), L"ImmersiveColorSet") == 0) {
                ApplyTheme();
                Show(snapshot_, true);
                RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
            }
            return 0;

        case WM_DPICHANGED: {
            dpi_ = HIWORD(wParam);
            const auto* suggested = reinterpret_cast<const RECT*>(lParam);
            SetWindowPos(window_, nullptr, suggested->left, suggested->top, 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            MakeFonts();
            iconShown_ = -1;
            Show(snapshot_, true);
            return 0;
        }

        case WM_CLOSE:
            // Not in the middle of an install: its result is reported here,
            // and the tray icon is started again from here.
            if (busy_ != Busy::No) {
                MessageBeep(MB_ICONWARNING);
                return 0;
            }
            DestroyWindow(window_);
            return 0;

        case WM_DESTROY:
            monitor_.Stop();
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

// Brings everything in the window in line with a snapshot. Does nothing if
// nothing changed, unless forced (a theme, size or notice change).
void GuestWindow::Show(const GuestSnapshot& snapshot, bool force) {
    const bool signIn = !demo_ && TrayAtSignIn() == SignInSwitch::On;
    const bool signInShown = Button_GetCheck(signInBox_) == BST_CHECKED;
    if (!force && snapshot == snapshot_ && (demo_ || signIn == signInShown)) return;
    snapshot_ = snapshot;
    text_ = DescribeForWindow(snapshot_, kOwnVersion);

    for (int i = 0; i < 3; ++i) {
        SetText(rowLabel_[i], text_.rows[i].label);
        SetText(rowValue_[i], text_.rows[i].value);
    }

    const wchar_t* mainLabel = text_.mainButton == MainButton::Install     ? L"Install"
                               : text_.mainButton == MainButton::Update ? L"Update"
                                                                        : L"Reinstall";
    wchar_t shown[32] = {};
    GetWindowTextW(mainButton_, shown, ARRAYSIZE(shown));
    if (wcscmp(shown, mainLabel) != 0) SetWindowTextW(mainButton_, mainLabel);

    const bool idle = busy_ == Busy::No;
    EnableWindow(mainButton_, idle && snapshot_.checked && !ownFileGone_);
    EnableWindow(removeButton_, idle && text_.canRemove);
    EnableWindow(cameraButton_, text_.canOpenCamera);
    // A button that is switched off while it has the keyboard would keep it,
    // and Tab and Enter would do nothing: the next one that is on gets it.
    if (const HWND focus = GetFocus(); focus && IsChild(window_, focus) && !IsWindowEnabled(focus)) {
        const HWND next = GetNextDlgTabItem(window_, focus, FALSE);
        SetFocus(next && next != focus && IsWindowEnabled(next) ? next : window_);
    }
    if (!demo_ && signIn != signInShown) Button_SetCheck(signInBox_, signIn ? BST_CHECKED : BST_UNCHECKED);
    if (demo_ && force) Button_SetCheck(signInBox_, BST_CHECKED);

    // The small icon in the title bar: the tray icon for this state.
    const int icon = static_cast<int>(text_.icon) * 2 + (dark_ ? 0 : 1);
    if (icon != iconShown_) {
        const int size = GetSystemMetricsForDpi(SM_CXSMICON, static_cast<UINT>(dpi_));
        if (const HICON fresh = static_cast<HICON>(LoadImageW(
                instance_, MAKEINTRESOURCEW(IDI_TRAY_FIRST + icon), IMAGE_ICON, size, size,
                LR_DEFAULTCOLOR))) {
            SendMessageW(window_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(fresh));
            if (smallIcon_) DestroyIcon(smallIcon_);
            smallIcon_ = fresh;
            iconShown_ = icon;
        }
    }

    Layout();
    RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

// The one advice line: what is going on right now, then the last result,
// then the standing advice for the state.
bool GuestWindow::CurrentHint(Tone& tone, std::wstring& words) const {
    if (busy_ != Busy::No) {
        tone = Tone::Grey;
        words = busy_ == Busy::Installing ? L"Installing… Approve the Windows prompt if it asks."
                                          : L"Removing… Approve the Windows prompt if it asks.";
        return true;
    }
    if (noticeOn_) {
        tone = noticeTone_;
        words = notice_;
        return true;
    }
    if (ownFileGone_) {
        // Instead of the state's advice, which would say "Press Install"
        // beside a button that is switched off.
        tone = Tone::Amber;
        words = kOwnFileGoneWords;
        return true;
    }
    if (text_.hasHint) {
        tone = text_.hintTone;
        words = text_.hint;
        return true;
    }
    return false;
}

// Places everything and sizes the window to what it holds (the advice line
// comes and goes, and wraps).
void GuestWindow::Layout() {
    const HDC dc = GetDC(window_);
    const auto lineHeight = [dc](HFONT font) { return kit::LineHeight(dc, font); };
    const int left = S(kMarginX);
    const int right = S(kClientWidth - kMarginX);
    int y = S(kMarginTop);

    const auto place = [](HWND control, const RECT& at) {
        MoveWindow(control, at.left, at.top, at.right - at.left, at.bottom - at.top, TRUE);
    };
    headingRect_ = {left, y, right, y + lineHeight(fonts_.heading)};
    place(headingText_, headingRect_);
    y = headingRect_.bottom + S(12) - S(5);  // the rows bring 5 of padding themselves
    const int rowHeight = lineHeight(fonts_.body) + S(10);
    for (int i = 0; i < 3; ++i) {
        rowRect_[i] = {left, y, right, y + rowHeight};
        const RECT label{left + S(kLabelLeft), y, left + S(kLabelLeft + kLabelWidth), y + rowHeight};
        place(rowLabel_[i], label);
        place(rowValue_[i], RECT{label.right + S(6), y, right, y + rowHeight});
        y += rowHeight;
    }

    hintShown_ = CurrentHint(hintTone_, hintWords_);
    if (hintShown_) {
        y += S(12);
        hintRect_ = {left, y, right, y + kit::HintBoxHeight(dc, fonts_.smallText, hintWords_, right - left, dpi_)};
        y = hintRect_.bottom;
        if (hintBrush_) DeleteObject(hintBrush_);
        hintBrush_ = CreateSolidBrush(Colors().toneBack[static_cast<int>(hintTone_)]);
        SetText(hintText_, hintWords_);
        place(hintText_, kit::HintTextRect(hintRect_, dpi_));
    } else {
        SetText(hintText_, L"");
    }
    ShowWindow(hintText_, hintShown_ ? SW_SHOWNA : SW_HIDE);

    y += S(14);
    const int height = S(kButtonHeight);
    const int mainWidth = ButtonWidth(mainButton_, true);
    const int removeWidth = ButtonWidth(removeButton_, true);
    const int cameraWidth = ButtonWidth(cameraButton_, false);
    MoveWindow(mainButton_, left, y, mainWidth, height, TRUE);
    MoveWindow(removeButton_, left + mainWidth + S(8), y, removeWidth, height, TRUE);
    MoveWindow(cameraButton_, right - cameraWidth, y, cameraWidth, height, TRUE);
    y += height + S(14);

    wchar_t label[64] = {};
    GetWindowTextW(signInBox_, label, ARRAYSIZE(label));
    const int boxHeight = std::max(S(20), lineHeight(fonts_.smallText) + S(4));
    ReleaseDC(window_, dc);  // only now: lineHeight measures with it
    MoveWindow(signInBox_, left, y, S(14 + 8) + TextWidth(fonts_.smallText, label) + S(6), boxHeight, TRUE);
    y += boxHeight + S(kMarginBottom);

    RECT wanted{0, 0, S(kClientWidth), y};
    AdjustWindowRectExForDpi(&wanted, kWindowStyle, FALSE, 0, static_cast<UINT>(dpi_));
    RECT now{};
    GetWindowRect(window_, &now);
    if (now.right - now.left != wanted.right - wanted.left ||
        now.bottom - now.top != wanted.bottom - wanted.top) {
        SetWindowPos(window_, nullptr, 0, 0, wanted.right - wanted.left, wanted.bottom - wanted.top,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

void GuestWindow::Draw(HDC hdc) {
    RECT client{};
    GetClientRect(window_, &client);
    FillRect(hdc, &client, windowBrush_);

    // Only the shapes (with smooth edges); the words are text controls on top.
    kit::Painter painter(hdc, dpi_);
    for (int i = 0; i < 3; ++i) painter.Dot(rowRect_[i], text_.rows[i].tone);
    if (hintShown_) painter.HintBox(hintRect_, hintTone_, Colors());
}

// The buttons and the check box are ordinary Windows controls (keyboard,
// screen readers), drawn here so that they match the window in light and dark.
void GuestWindow::PaintControl(const NMCUSTOMDRAW& draw) {
    const int id = static_cast<int>(draw.hdr.idFrom);
    kit::ControlLook look;
    look.checkBox = id == kIdSignIn;
    // The button an install starts from stands out.
    look.primary = id == kIdMain && text_.mainButton != MainButton::Reinstall;
    look.icon = id == kIdMain || id == kIdRemove ? shield_ : nullptr;
    kit::PaintControl(draw, Colors(), windowBrush_, fonts_.smallText, dpi_, look);
}

// A message in the advice line for a while: the result of what the user just did.
void GuestWindow::Notice(Tone tone, std::wstring words) {
    noticeOn_ = true;
    noticeTone_ = tone;
    notice_ = std::move(words);
    SetTimer(window_, kNoticeTimer, kNoticeMs, nullptr);
    Show(snapshot_, true);
}

void GuestWindow::StartSetup(bool install) {
    if (busy_ != Busy::No) return;
    if (demo_) {
        Notice(Tone::Grey, L"This is a demo: nothing is installed or removed.");
        return;
    }
    const std::wstring own = OwnExePath();
    if (install && !FileExists(own)) {
        ownFileGone_ = true;
        Notice(Tone::Red, kOwnFileGoneWords);
        return;
    }
    if (OnNetworkDrive(own)) {
        Notice(Tone::Red, L"Copy cameratunnel-guest.exe into this VM first (to the Desktop, for "
                          L"example) and start it from there. Windows cannot install it from a "
                          L"shared or network folder.");
        return;
    }
    busy_ = install ? Busy::Installing : Busy::Removing;
    noticeOn_ = false;
    KillTimer(window_, kNoticeTimer);
    Show(snapshot_, true);

    // On a thread of its own: it waits for the administrator prompt and the
    // install, and the window must stay alive meanwhile.
    const HWND window = window_;
    std::thread([window, install] {
        const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
        // The tray icon runs the installed program file, which is about to be
        // replaced or removed; it is started again afterwards.
        const bool trayWasRunning = TrayIsRunning();
        AskTrayToQuit(2000);
        const std::wstring switches =
            std::wstring(install ? kSwitchInstall : kSwitchUninstall) + L" " + kSwitchFromWindow;
        const SetupResult result = RunElevatedAndWait(window, switches.c_str());
        if (com) CoUninitialize();
        PostMessageW(window, kSetupDoneMessage,
                     (install ? kSetupWasInstall : 0) | (trayWasRunning ? kSetupTrayWasRunning : 0),
                     static_cast<LPARAM>(result));
    }).detach();
}

void GuestWindow::SetupDone(WPARAM flags, SetupResult result) {
    const bool install = (flags & kSetupWasInstall) != 0;
    const bool trayWasRunning = (flags & kSetupTrayWasRunning) != 0;
    busy_ = Busy::No;
    monitor_.LookNow();

    const bool ok = result == SetupResult::Ok;
    if (!install && ok) {
        DeleteUserSettings();
        // If this was the installed copy, its file is gone now.
        ownFileGone_ = !FileExists(OwnExePath());
    }
    // The tray icon again: after an install unless the user has switched it
    // off, and after anything that did not go through if it was there before.
    const bool wantTray = install && ok ? TrayAtSignIn() != SignInSwitch::Off : trayWasRunning;
    if (wantTray && !(ok && !install)) StartTray();

    if (ok) {
        Notice(install ? Tone::Green : Tone::Grey,
               install ? std::wstring(L"Installed. Choose “") + kCameraName +
                             L"” as the camera in your apps."
                       : std::wstring(L"Camera Tunnel was removed from this VM."));
    } else if (result == SetupResult::Declined) {
        Notice(Tone::Grey, L"Nothing was changed: the administrator prompt was not approved.");
    } else if (result == SetupResult::NotElevated) {
        Notice(Tone::Red, L"Nothing was changed: Windows did not give this program administrator "
                          L"rights. Sign in with an administrator account and try again.");
    } else {
        Notice(Tone::Red,
               std::wstring(install ? L"Installing" : L"Removing") + L" did not finish: " +
                   SetupResultText(result) + L"." +
                   (SetupResultHasLog(result) ? L" Details are in " + SetupLogPath() + L"." : L""));
    }
}

void GuestWindow::SignInClicked() {
    if (demo_) return;
    const bool on = Button_GetCheck(signInBox_) == BST_CHECKED;
    switch (SetTrayAtSignIn(on)) {
        case SignInChange::Done:
            break;
        case SignInChange::StillOffInWindows:
            Notice(Tone::Amber, L"The tray icon is switched off in Windows itself. Switch "
                                L"“Camera Tunnel” on under Settings > Apps > Startup.");
            break;
        case SignInChange::Failed:
            Notice(Tone::Red, L"The setting could not be saved.");
            break;
    }
    Show(snapshot_, true);  // the box shows what is really set
}

}  // namespace

int RunWindow(HINSTANCE instance, const WindowOptions& options) {
    const bool demo = !options.demo.empty();
    if (demo) {
        GuestSnapshot ignored;
        if (!DemoSnapshot(options.demo, ignored)) return 2;
    }

    // One window per session. A second start brings the open one to the
    // front. Only if the open one is an older version (still open while the
    // user starts the file of an update) is it asked to close, and this one
    // takes over: the other way round, starting the installed copy would
    // close the window of the update the user has just opened.
    HANDLE mutex = nullptr;
    if (!demo) {
        mutex = CreateMutexW(nullptr, FALSE, kWindowMutexName);
        if (!mutex) {
            // The open window was started with "Run as administrator" and
            // this one was not: it can be brought to the front, nothing more.
            if (GetLastError() != ERROR_ACCESS_DENIED) return 1;
            if (const HWND open = FindWindowW(kWindowClassName, nullptr)) {
                DWORD processId = 0;
                GetWindowThreadProcessId(open, &processId);
                AllowSetForegroundWindow(processId);
                PostMessageW(open, RegisterWindowMessageW(kActivateMessageName), 0, 0);
            }
            return 0;
        }
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            if (const HWND open = FindWindowW(kWindowClassName, nullptr)) {
                DWORD processId = 0;
                GetWindowThreadProcessId(open, &processId);
                // A copy with rights above the desktop's never asks another
                // window to close, and does not read the file of whatever
                // owns a window of this name.
                const uint32_t openVersion =
                    RunsAboveDesktop() ? 0 : FileVersionNumber(ProcessPath(processId));
                if (openVersion == 0 || openVersion >= kOwnVersion) {
                    AllowSetForegroundWindow(processId);
                    PostMessageW(open, RegisterWindowMessageW(kActivateMessageName), 0, 0);
                    CloseHandle(mutex);
                    return 0;
                }
                PostMessageW(open, WM_CLOSE, 0, 0);
            }
        }
        const DWORD owned = WaitForSingleObject(mutex, 3000);
        if (owned != WAIT_OBJECT_0 && owned != WAIT_ABANDONED) {
            CloseHandle(mutex);
            return 0;
        }
    }

    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    if (com) PrepareDesktopStarts();  // matters only when started with "Run as administrator"
    INITCOMMONCONTROLSEX controls{sizeof controls, ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    int code = 1;
    {
        const kit::GdiplusSession gdiplus;
        GuestWindow window(instance, options);
        if (window.Create()) code = window.Run();
    }

    if (com) CoUninitialize();
    if (mutex) {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
    }
    return code;
}

}  // namespace cameratunnel
