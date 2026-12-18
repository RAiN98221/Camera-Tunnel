#include "common/window_kit.h"

#include <dwmapi.h>
#include <windowsx.h>

#include <algorithm>

// The GDI+ headers use min and max, which this project keeps Windows from defining.
namespace Gdiplus {
using std::max;
using std::min;
}  // namespace Gdiplus
#include <gdiplus.h>

namespace cameratunnel::kit {

namespace {

const wchar_t kThemeKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";

::Gdiplus::Color ToColor(COLORREF color, BYTE alpha = 255) {
    return ::Gdiplus::Color(alpha, GetRValue(color), GetGValue(color), GetBValue(color));
}

// `amount` of the colour over the background: how a 45% opaque control looks.
COLORREF Fade(COLORREF color, COLORREF background, double amount) {
    const auto mix = [amount](int a, int b) { return static_cast<int>(a * amount + b * (1 - amount) + 0.5); };
    return RGB(mix(GetRValue(color), GetRValue(background)), mix(GetGValue(color), GetGValue(background)),
               mix(GetBValue(color), GetBValue(background)));
}

void Rounded(::Gdiplus::GraphicsPath& path, float x, float y, float width, float height, float radius) {
    const float d = radius * 2;
    path.AddArc(x, y, d, d, 180, 90);
    path.AddArc(x + width - d, y, d, d, 270, 90);
    path.AddArc(x + width - d, y + height - d, d, d, 0, 90);
    path.AddArc(x, y + height - d, d, d, 90, 90);
    path.CloseFigure();
}

float ScaleF(double px, int dpi) { return static_cast<float>(px * dpi / 96.0); }

}  // namespace

// Colours from the mockup, indexed by Tone (grey, green, amber, red, blue).
const COLORREF kDot[kToneCount] = {RGB(138, 138, 138), RGB(45, 184, 77), RGB(245, 163, 0),
                                   RGB(229, 72, 77), RGB(43, 136, 240)};
// A tone added later must get its colours here and its icons in both programs.
static_assert(static_cast<int>(Tone::Blue) == 4 && kToneCount == 5);
const Palette kLight = {
    RGB(243, 243, 243), RGB(27, 27, 27), RGB(92, 92, 92),
    RGB(253, 253, 253), RGB(246, 246, 246), RGB(238, 238, 238), RGB(208, 208, 208),
    RGB(0, 95, 184), RGB(255, 255, 255), RGB(134, 134, 134),
    {RGB(92, 92, 92), RGB(15, 123, 15), RGB(138, 83, 0), RGB(196, 43, 28), RGB(0, 95, 184)},
    {RGB(226, 226, 226), RGB(223, 246, 221), RGB(255, 244, 206), RGB(253, 231, 233), RGB(220, 235, 251)}};
const Palette kDark = {
    RGB(32, 32, 32), RGB(255, 255, 255), RGB(206, 206, 206),
    RGB(51, 51, 51), RGB(60, 60, 60), RGB(44, 44, 44), RGB(74, 74, 74),
    RGB(96, 205, 255), RGB(0, 0, 0), RGB(166, 166, 166),
    {RGB(200, 200, 200), RGB(108, 203, 95), RGB(252, 225, 0), RGB(255, 153, 164), RGB(96, 205, 255)},
    {RGB(52, 52, 52), RGB(42, 59, 34), RGB(67, 53, 25), RGB(68, 39, 38), RGB(23, 50, 74)}};

bool AppsUseLightTheme() {
    DWORD value = 1;
    DWORD size = sizeof value;
    RegGetValueW(HKEY_CURRENT_USER, kThemeKey, L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr,
                 &value, &size);
    return value != 0;
}

void SetDarkTitleBar(HWND window, bool dark) {
    // DWMWA_USE_IMMERSIVE_DARK_MODE, Windows 11 and late Windows 10.
    const BOOL darkTitle = dark ? TRUE : FALSE;
    DwmSetWindowAttribute(window, 20, &darkTitle, sizeof darkTitle);
}

void Fonts::Make(int dpi) {
    const auto make = [dpi](int px, int weight) {
        return CreateFontW(-Scale(px, dpi), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    };
    Free();
    body = make(14, FW_NORMAL);
    bold = make(14, FW_SEMIBOLD);
    heading = make(15, FW_SEMIBOLD);
    smallText = make(13, FW_NORMAL);
}

void Fonts::Free() {
    for (HFONT* font : {&body, &bold, &heading, &smallText}) {
        if (*font) DeleteObject(*font);
        *font = nullptr;
    }
}

HWND MakeButton(HWND parent, HINSTANCE instance, const wchar_t* label, int id, DWORD style) {
    return CreateWindowExW(0, L"BUTTON", label, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style, 0, 0, 0, 0,
                           parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
}

HWND MakeText(HWND parent, HINSTANCE instance, DWORD style) {
    return CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX | style, 0, 0,
                           0, 0, parent, nullptr, instance, nullptr);
}

void UseFont(HWND control, HFONT font) {
    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
}

void SetText(HWND control, const std::wstring& text) {
    wchar_t shown[1024] = {};
    GetWindowTextW(control, shown, ARRAYSIZE(shown));
    if (text != shown) SetWindowTextW(control, text.c_str());
}

int TextWidth(HWND window, HFONT font, const std::wstring& text) {
    const HDC dc = GetDC(window);
    const HGDIOBJ old = SelectObject(dc, font);
    SIZE size{};
    GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &size);
    SelectObject(dc, old);
    ReleaseDC(window, dc);
    return size.cx;
}

int LineHeight(HDC dc, HFONT font) {
    const HGDIOBJ old = SelectObject(dc, font);
    TEXTMETRICW metrics{};
    GetTextMetricsW(dc, &metrics);
    SelectObject(dc, old);
    return static_cast<int>(metrics.tmHeight);
}

int ButtonWidth(HWND window, HWND button, HFONT font, int dpi, bool withIcon) {
    wchar_t label[64] = {};
    GetWindowTextW(button, label, ARRAYSIZE(label));
    return TextWidth(window, font, label) + Scale(28, dpi) + (withIcon ? Scale(16 + 7, dpi) : 0);
}

int HintBoxHeight(HDC dc, HFONT font, const std::wstring& words, int width, int dpi) {
    RECT text{0, 0, width - Scale(3 + 10 + 10, dpi), 0};
    const HGDIOBJ old = SelectObject(dc, font);
    DrawTextW(dc, words.c_str(), -1, &text, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, old);
    return text.bottom + Scale(16, dpi);
}

RECT HintTextRect(const RECT& box, int dpi) {
    return RECT{box.left + Scale(3 + 10, dpi), box.top + Scale(8, dpi), box.right - Scale(10, dpi),
                box.bottom - Scale(8, dpi)};
}

GdiplusSession::GdiplusSession() {
    ::Gdiplus::GdiplusStartupInput input;
    ::Gdiplus::GdiplusStartup(&token_, &input, nullptr);
}

GdiplusSession::~GdiplusSession() {
    if (token_) ::Gdiplus::GdiplusShutdown(token_);
}

struct Painter::Impl {
    explicit Impl(HDC dc) : graphics(dc) { graphics.SetSmoothingMode(::Gdiplus::SmoothingModeAntiAlias); }
    ::Gdiplus::Graphics graphics;
};

Painter::Painter(HDC dc, int dpi) : impl_(new Impl(dc)), dpi_(dpi) {}

Painter::~Painter() { delete impl_; }

void Painter::Dot(const RECT& row, Tone tone) {
    const float dot = ScaleF(9, dpi_);
    const ::Gdiplus::SolidBrush brush(ToColor(kDot[static_cast<int>(tone)]));
    const float middle = (row.top + row.bottom) / 2.0f;
    impl_->graphics.FillEllipse(&brush, static_cast<float>(row.left) + ScaleF(1, dpi_), middle - dot / 2,
                                dot, dot);
}

void Painter::HintBox(const RECT& box, Tone tone, const Palette& colors) {
    ::Gdiplus::Graphics& graphics = impl_->graphics;
    const int index = static_cast<int>(tone);
    ::Gdiplus::GraphicsPath shape;
    Rounded(shape, static_cast<float>(box.left), static_cast<float>(box.top),
            static_cast<float>(box.right - box.left), static_cast<float>(box.bottom - box.top),
            ScaleF(4, dpi_));
    const ::Gdiplus::SolidBrush back(ToColor(colors.toneBack[index]));
    graphics.FillPath(&back, &shape);
    graphics.SetClip(&shape);
    const ::Gdiplus::SolidBrush bar(ToColor(kDot[index]));
    graphics.FillRectangle(&bar, static_cast<float>(box.left), static_cast<float>(box.top), ScaleF(3, dpi_),
                           static_cast<float>(box.bottom - box.top));
    graphics.ResetClip();
}

void Painter::Bar(const RECT& bar, int thousandths, const Palette& colors) {
    const float left = static_cast<float>(bar.left), top = static_cast<float>(bar.top);
    const float width = static_cast<float>(bar.right - bar.left), height = static_cast<float>(bar.bottom - bar.top);
    ::Gdiplus::GraphicsPath shape;
    Rounded(shape, left, top, width, height, height / 2);
    const ::Gdiplus::SolidBrush back(ToColor(colors.buttonStroke));
    impl_->graphics.FillPath(&back, &shape);
    impl_->graphics.SetClip(&shape);
    const ::Gdiplus::SolidBrush fill(ToColor(colors.accent));
    const int part = thousandths < 0 ? 0 : thousandths > 1000 ? 1000 : thousandths;
    impl_->graphics.FillRectangle(&fill, left, top, width * static_cast<float>(part) / 1000.0f, height);
    impl_->graphics.ResetClip();
}

void PaintControl(const NMCUSTOMDRAW& draw, const Palette& colors, HBRUSH windowBrush, HFONT font,
                  int dpi, const ControlLook& look) {
    const auto S = [dpi](int px) { return Scale(px, dpi); };
    const auto Sf = [dpi](double px) { return ScaleF(px, dpi); };
    const HWND control = draw.hdr.hwndFrom;
    const HDC hdc = draw.hdc;
    RECT rect{};
    GetClientRect(control, &rect);
    FillRect(hdc, &rect, windowBrush);

    const bool enabled = IsWindowEnabled(control) != 0;
    const bool hot = (draw.uItemState & CDIS_HOT) != 0;
    const bool down = (draw.uItemState & CDIS_SELECTED) != 0;
    const bool focus = (draw.uItemState & CDIS_FOCUS) != 0 &&
                       (SendMessageW(control, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS) == 0;
    const auto dim = [&](COLORREF color) { return enabled ? color : Fade(color, colors.window, 0.45); };
    wchar_t label[64] = {};
    GetWindowTextW(control, label, ARRAYSIZE(label));
    const float width = static_cast<float>(rect.right);
    const float height = static_cast<float>(rect.bottom);
    const bool checkBox = look.checkBox;
    const bool shield = look.icon != nullptr;

    const HGDIOBJ oldFont = SelectObject(hdc, font);
    SIZE textSize{};
    GetTextExtentPoint32W(hdc, label, static_cast<int>(wcslen(label)), &textSize);
    const int iconSide = S(16);
    const int content = textSize.cx + (shield ? iconSide + S(7) : 0);
    const int contentLeft = checkBox ? S(14 + 8) : (rect.right - content) / 2;
    COLORREF fill = down ? colors.buttonDown : hot ? colors.buttonHot : colors.button;

    {
        ::Gdiplus::Graphics graphics(hdc);
        graphics.SetSmoothingMode(::Gdiplus::SmoothingModeAntiAlias);
        if (checkBox) {
            const bool checked = Button_GetCheck(control) == BST_CHECKED;
            const float side = Sf(14);
            const float top = (height - side) / 2;
            ::Gdiplus::GraphicsPath box;
            Rounded(box, 0.5f, top + 0.5f, side - 1, side - 1, Sf(3));
            const ::Gdiplus::SolidBrush back(ToColor(dim(checked ? colors.accent : fill)));
            const ::Gdiplus::Pen edge(ToColor(dim(checked ? colors.accent : colors.boxStroke)), 1.0f);
            graphics.FillPath(&back, &box);
            graphics.DrawPath(&edge, &box);
            if (checked) {
                ::Gdiplus::Pen tick(ToColor(dim(colors.onAccent)), Sf(1.6));
                tick.SetStartCap(::Gdiplus::LineCapRound);
                tick.SetEndCap(::Gdiplus::LineCapRound);
                tick.SetLineJoin(::Gdiplus::LineJoinRound);
                const ::Gdiplus::PointF points[3] = {{Sf(3.4), top + Sf(7.2)},
                                                     {Sf(5.9), top + Sf(9.7)},
                                                     {Sf(10.6), top + Sf(4.6)}};
                graphics.DrawLines(&tick, points, 3);
            }
            if (focus) {
                ::Gdiplus::Pen ring(ToColor(colors.text), 1.0f);
                ring.SetDashStyle(::Gdiplus::DashStyleDot);
                graphics.DrawRectangle(&ring, static_cast<float>(contentLeft) - Sf(3) + 0.5f, 0.5f,
                                       static_cast<float>(textSize.cx) + Sf(6) - 1, height - 1);
            }
        } else {
            const bool primary = look.primary;
            const float edgeWidth = primary ? Sf(2) : 1.0f;
            ::Gdiplus::GraphicsPath body;
            Rounded(body, edgeWidth / 2, edgeWidth / 2, width - edgeWidth, height - edgeWidth, Sf(4));
            fill = dim(fill);
            const ::Gdiplus::SolidBrush back(ToColor(fill));
            const ::Gdiplus::Pen edge(ToColor(dim(primary ? colors.accent : colors.buttonStroke)), edgeWidth);
            graphics.FillPath(&back, &body);
            graphics.DrawPath(&edge, &body);
            if (focus) {
                ::Gdiplus::GraphicsPath inner;
                Rounded(inner, Sf(3) + 0.5f, Sf(3) + 0.5f, width - Sf(6) - 1, height - Sf(6) - 1, Sf(2));
                ::Gdiplus::Pen ring(ToColor(colors.text), 1.0f);
                ring.SetDashStyle(::Gdiplus::DashStyleDot);
                graphics.DrawPath(&ring, &inner);
            }
        }
    }

    int textLeft = contentLeft;
    if (shield) {
        const int top = (rect.bottom - iconSide) / 2;
        DrawIconEx(hdc, contentLeft, top, look.icon, iconSide, iconSide, 0, nullptr, DI_NORMAL);
        if (!enabled) {  // faded like the rest of a disabled button
            ::Gdiplus::Graphics graphics(hdc);
            const ::Gdiplus::SolidBrush veil(ToColor(fill, 140));
            graphics.FillRectangle(&veil, contentLeft, top, iconSide, iconSide);
        }
        textLeft += iconSide + S(7);
    }
    RECT text{textLeft, 0, rect.right, rect.bottom};
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, dim(colors.text));
    DrawTextW(hdc, label, -1, &text, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    SelectObject(hdc, oldFont);
}

void CenterOnScreen(HWND window) {
    MONITORINFO monitor{};
    monitor.cbSize = sizeof monitor;
    RECT frame{};
    if (GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor) &&
        GetWindowRect(window, &frame)) {
        const RECT& area = monitor.rcWork;
        SetWindowPos(window, nullptr,
                     area.left + ((area.right - area.left) - (frame.right - frame.left)) / 2,
                     area.top + ((area.bottom - area.top) - (frame.bottom - frame.top)) / 2, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

}  // namespace cameratunnel::kit
