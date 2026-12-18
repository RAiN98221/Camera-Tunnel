// The look the VM app's window and the host program's setup windows share:
// colours (from docs/mockups/ui.html), fonts, the coloured dots, the advice
// boxes and the buttons and check box, which are ordinary Windows controls
// drawn in the window's own colours. Everything is measured at 100% scaling
// and scaled with the window's DPI.
//
// Needs GDI+ to be started (a GdiplusSession) and comctl32 version 6 (a manifest).
#pragma once

#include <winsock2.h>  // before windows.h, as everywhere that sockets are in reach
#include <windows.h>
#include <commctrl.h>

#include "common/tone.h"

#include <string>

namespace cameratunnel::kit {

struct Palette {
    COLORREF window, text, text2;
    COLORREF button, buttonHot, buttonDown, buttonStroke;
    COLORREF accent, onAccent, boxStroke;
    COLORREF tone[kToneCount];
    COLORREF toneBack[kToneCount];
};
extern const Palette kLight;
extern const Palette kDark;

// The dots, as on the icons (scripts/make-icons.ps1), indexed by Tone.
extern const COLORREF kDot[kToneCount];

// Whether Windows is set to light colours for apps. Light when the setting is missing.
bool AppsUseLightTheme();

// The title bar in dark or light (Windows 11 and late Windows 10).
void SetDarkTitleBar(HWND window, bool dark);

// px at 100% scaling, at this DPI.
inline int Scale(int px, int dpi) { return MulDiv(px, dpi, 96); }

// The window's four fonts (Segoe UI), made for a DPI.
struct Fonts {
    HFONT body = nullptr;     // 14 px
    HFONT bold = nullptr;     // 14 px, semibold
    HFONT heading = nullptr;  // 15 px, semibold
    HFONT smallText = nullptr;  // 13 px ("small" is a macro in the Windows headers)
    Fonts() = default;
    ~Fonts() { Free(); }
    Fonts(const Fonts&) = delete;
    Fonts& operator=(const Fonts&) = delete;
    void Make(int dpi);
    void Free();
};

// Controls with no text yet and no size; Layout code places them.
HWND MakeButton(HWND parent, HINSTANCE instance, const wchar_t* label, int id, DWORD style);
HWND MakeText(HWND parent, HINSTANCE instance, DWORD style);
void UseFont(HWND control, HFONT font);

// Sets a control's text only if it differs, so that nothing is redrawn for nothing.
void SetText(HWND control, const std::wstring& text);

int TextWidth(HWND window, HFONT font, const std::wstring& text);
int LineHeight(HDC dc, HFONT font);

// The width of a push button: its label in the small font, padding, and room
// for a 16-pixel icon before the label if `withIcon`.
int ButtonWidth(HWND window, HWND button, HFONT font, int dpi, bool withIcon);

// Height of an advice box holding `words` in `font`, wrapped to `width` (the box's width).
int HintBoxHeight(HDC dc, HFONT font, const std::wstring& words, int width, int dpi);
// Where the text control of an advice box goes inside the box.
RECT HintTextRect(const RECT& box, int dpi);

// GDI+ for the life of an object.
class GdiplusSession {
public:
    GdiplusSession();
    ~GdiplusSession();
    GdiplusSession(const GdiplusSession&) = delete;
    GdiplusSession& operator=(const GdiplusSession&) = delete;

private:
    ULONG_PTR token_ = 0;
};

// Shapes drawn behind the text controls, with smooth edges. One Painter per paint.
class Painter {
public:
    Painter(HDC dc, int dpi);
    ~Painter();
    Painter(const Painter&) = delete;
    Painter& operator=(const Painter&) = delete;

    // A status line's dot, at the left end of the row and in its middle.
    void Dot(const RECT& row, Tone tone);
    // An advice box: tinted, with rounded corners and a bar in the dot's colour on the left.
    void HintBox(const RECT& box, Tone tone, const Palette& colors);
    // A thin progress bar, filled to `thousandths`.
    void Bar(const RECT& bar, int thousandths, const Palette& colors);

private:
    struct Impl;
    Impl* impl_;
    int dpi_;
};

// Paints a whole client area off screen with `draw` and copies it in one go,
// so nothing flickers. For WM_PAINT.
template <typename Draw>
void PaintBuffered(HWND window, Draw draw) {
    PAINTSTRUCT paint{};
    const HDC screen = BeginPaint(window, &paint);
    RECT client{};
    GetClientRect(window, &client);
    const HDC memory = CreateCompatibleDC(screen);
    const HBITMAP bitmap = CreateCompatibleBitmap(screen, client.right, client.bottom);
    if (memory && bitmap) {
        const HGDIOBJ old = SelectObject(memory, bitmap);
        draw(memory);
        BitBlt(screen, 0, 0, client.right, client.bottom, memory, 0, 0, SRCCOPY);
        SelectObject(memory, old);
    }
    if (bitmap) DeleteObject(bitmap);
    if (memory) DeleteDC(memory);
    EndPaint(window, &paint);
}

// How one button or check box is drawn.
struct ControlLook {
    bool checkBox = false;
    bool primary = false;   // the button an install starts from: a thicker edge in the accent colour
    HICON icon = nullptr;   // drawn before the label (the administrator shield), or none
};

// Paints a button or check box from its NM_CUSTOMDRAW prepaint notification,
// in the window's colours; the caller then returns CDRF_SKIPDEFAULT.
void PaintControl(const NMCUSTOMDRAW& draw, const Palette& colors, HBRUSH windowBrush, HFONT font,
                  int dpi, const ControlLook& look);

// Centres a window on the screen it is on.
void CenterOnScreen(HWND window);

}  // namespace cameratunnel::kit
