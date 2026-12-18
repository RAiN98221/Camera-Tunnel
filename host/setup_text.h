// Every word the host program's setup window and its "Runtimes for the panel"
// dialog show, in one place, as guest/app/text.cpp does for the VM app. The
// wording is the one signed off in docs/mockups/ui.html (hostSetupWindow and
// runtimesDialog there); the comments say where it goes further.
#pragma once

#include "common/tone.h"

#include <cstdint>
#include <string>

namespace cameratunnel {

// What the setup window knows when it words itself.
struct SetupFacts {
    enum class Installation { NotInstalled, Installing, Installed, Older, Removed };
    Installation installation = Installation::NotInstalled;
    uint32_t installedVersion = 0;  // of the installed program file, for "Installed (version x)"

    bool ownCopy = false;        // this window is the installed program itself
    bool justInstalled = false;  // Install was pressed in this window and went through

    enum class Host { NotRunning, Idle, Live, Paused, Problem };
    Host host = Host::NotRunning;
    // The program that answers is not the installed one (a copy run from a
    // download or build folder); `host` is that copy's state. Added after the
    // mockup's sign-off: its wording is in the mockup since 2026-12-17.
    bool otherCopy = false;
    uint32_t width = 0, height = 0, fpsTimes10 = 0;  // while live

    enum class Panel { Ready, NoFolder, NeedsDotNet, NeedsAppRuntime, NeedsBoth };
    Panel panel = Panel::Ready;
    // A panel is installed, but this file came without one, so Update or
    // Reinstall from it would remove the installed panel. `panel` is still the
    // installed one's. Found in the round's code review; in the mockup since
    // 2026-12-17.
    bool fileWithoutPanel = false;

    // The result of the last button, shown in the advice line for a while.
    enum class Result { None, InstallFailed, DidNotStop, WindowBusy, PanelOpen, RemoveFailed, Removed, StartFailed,
                        SaveFailed };
    Result result = Result::None;

    bool removing = false;  // Remove is under way: every button waits
};

struct SetupLine {
    Tone tone = Tone::Grey;
    std::wstring label;
    std::wstring value;
};

struct SetupText {
    SetupLine rows[4];  // Installation, Host program, Camera stream, Panel
    Tone hintTone = Tone::Grey;
    std::wstring hint;  // always there
    bool hasPanelNote = false;  // a second, amber line about the panel
    std::wstring panelNote;

    std::wstring mainButton;  // Install, Update, Reinstall or Installing…
    bool mainEnabled = false;
    bool mainPrimary = false;  // drawn to stand out
    bool removeEnabled = false;
    std::wstring openButton;  // Open Camera Tunnel or Start Camera Tunnel
    bool openStarts = false;  // the button starts the program instead of opening the panel
    bool openEnabled = false;
    bool runtimesButton = false;  // "Get the runtimes…" is shown
    bool signInEnabled = false;
    Tone icon = Tone::Grey;  // the title bar icon: the tray icon for the state, or the plain one
};

SetupText DescribeSetup(const SetupFacts& facts);

// Getting the panel's runtimes (host/runtime_setup.h): what is under way, and
// how the last try ended.
struct RuntimesProgress {
    enum class Step { Idle, Downloading, Approval, Installing };
    Step step = Step::Idle;
    // Per runtime: one can fail and the other go through, or both fail in
    // their own ways. A download that fails concerns every runtime asked for.
    enum class Result { None, Done, Declined, DownloadFailed, NotSaved, NotMicrosoft, InstallerFailed };
    Result result[2] = {};       // .NET, Windows App Runtime
    unsigned long code[2] = {};  // InstallerFailed: the installer's exit code
    uint64_t got[2] = {}, size[2] = {};  // bytes downloaded, and to download (0: not known yet)
};

// The dialog behind "Get the runtimes…".
struct RuntimesText {
    struct Row {
        bool missing = false;
        Tone tone = Tone::Green;
        std::wstring name;   // ".NET 11 Runtime"
        std::wstring state;  // "Missing", "Downloading, 54 of 120 MB", "Installed"
        int bar = -1;        // the download's progress in thousandths; -1: no bar
        bool page = false;   // "Open Microsoft's page" and `how` are shown
        std::wstring how;    // which download to pick there
    } rows[2];               // .NET, Windows App Runtime
    bool done = false;       // both there
    std::wstring intro;
    bool box = false;        // `end` is an advice box in `endTone`; else a plain line
    Tone endTone = Tone::Grey;
    std::wstring end;
    bool install = false;    // the Install button is shown
    bool installEnabled = false;
    std::wstring installButton;  // Install or Installing…
    std::wstring closeButton;    // Close or Cancel
    bool closeEnabled = true;
};

RuntimesText DescribeRuntimes(bool dotNetMissing, bool appRuntimeMissing, const RuntimesProgress& progress = {});

inline constexpr wchar_t kSetupHeading[] = L"Camera Tunnel host program";
inline constexpr wchar_t kRuntimesHeading[] = L"Runtimes for the panel";
inline constexpr wchar_t kRuntimesButton[] = L"Get the runtimes…";
inline constexpr wchar_t kOpenPageButton[] = L"Open Microsoft’s page";
inline constexpr wchar_t kSignInBox[] = L"Start when I sign in";

std::wstring VersionWords(uint32_t version);  // "1.2.0"

}  // namespace cameratunnel
