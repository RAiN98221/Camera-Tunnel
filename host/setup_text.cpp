#include "host/setup_text.h"

namespace cameratunnel {

namespace {

using Installation = SetupFacts::Installation;
using Host = SetupFacts::Host;
using Panel = SetupFacts::Panel;
using Result = SetupFacts::Result;

const wchar_t kLogWords[] = L"%LOCALAPPDATA%\\CameraTunnel\\host.log";
const wchar_t kIconWhere[] = L"its icon is next to the clock (it may be behind the ^ arrow there)";

std::wstring LiveWords(const SetupFacts& facts) {
    std::wstring words = L"Live, " + std::to_wstring(facts.width) + L"x" + std::to_wstring(facts.height);
    const uint32_t fps = (facts.fpsTimes10 + 5) / 10;
    if (fps != 0) words += L" at " + std::to_wstring(fps) + L" fps";  // not known in the first second
    return words;
}

bool ResultWords(Result result, Tone* tone, std::wstring* words) {
    switch (result) {
        case Result::InstallFailed:
            *tone = Tone::Red;
            *words = std::wstring(L"The install did not finish. Details are in the log: ") + kLogWords;
            return true;
        case Result::DidNotStop:
            *tone = Tone::Red;
            *words = L"The running Camera Tunnel did not stop, so nothing was changed. Quit it from its "
                     L"icon next to the clock, then try again.";
            return true;
        case Result::WindowBusy:
            *tone = Tone::Amber;
            *words = L"Another Camera Tunnel window is installing something right now, so nothing was changed. "
                     L"Wait until it has finished, then try again.";
            return true;
        case Result::PanelOpen:
            *tone = Tone::Amber;
            *words = L"Installed, but the open panel could not be replaced. Close the panel, then press "
                     L"Reinstall.";
            return true;
        case Result::RemoveFailed:
            *tone = Tone::Red;
            *words = std::wstring(L"Camera Tunnel could not be removed completely. Close its panel if it "
                                  L"is open, then press Remove again. Details are in the log: ") +
                     kLogWords;
            return true;
        case Result::Removed:
            *tone = Tone::Grey;
            *words = L"Camera Tunnel was removed from this PC. Its log folder was kept.";
            return true;
        case Result::StartFailed:
            *tone = Tone::Red;
            *words = L"Camera Tunnel could not be started.";
            return true;
        case Result::SaveFailed:
            *tone = Tone::Red;
            *words = L"The setting could not be saved.";
            return true;
        case Result::None:
            break;
    }
    return false;
}

}  // namespace

std::wstring VersionWords(uint32_t version) {
    return std::to_wstring((version >> 16) & 0xFF) + L"." + std::to_wstring((version >> 8) & 0xFF) + L"." +
           std::to_wstring(version & 0xFF);
}

SetupText DescribeSetup(const SetupFacts& facts) {
    SetupText text;
    const bool gone = facts.installation == Installation::Removed;
    const bool installing = facts.installation == Installation::Installing;
    const bool installed = facts.installation == Installation::Installed ||
                           facts.installation == Installation::Older;
    const bool older = facts.installation == Installation::Older;
    // The installed program runs; or, with otherCopy, another copy serves the VM.
    const bool running = installed && facts.host != Host::NotRunning && !facts.otherCopy;
    const bool other = facts.otherCopy && facts.host != Host::NotRunning && !gone && !installing;
    const bool serving = running || other;
    const bool noFolder = facts.panel == Panel::NoFolder;
    const bool lacking = facts.panel != Panel::Ready && !noFolder;

    // Installation
    SetupLine& first = text.rows[0];
    first.label = L"Installation";
    if (installed && !older) {
        first = {Tone::Green, first.label, L"Installed (version " + VersionWords(facts.installedVersion) + L")"};
    } else if (older) {
        first = {Tone::Amber, first.label, L"Installed (an older version)"};
    } else if (installing) {
        first = {Tone::Grey, first.label, L"Installing…"};
    } else {
        first = {Tone::Red, first.label, L"Not installed"};
    }

    // Host program
    SetupLine& second = text.rows[1];
    second.label = L"Host program";
    if (other) second = {Tone::Amber, second.label, L"Another copy is running"};
    else if (!installed) second = {Tone::Grey, second.label, L"Not running"};
    else if (!running) second = {Tone::Red, second.label, L"Not running"};
    else if (facts.host == Host::Paused) second = {Tone::Amber, second.label, L"Paused"};
    else if (facts.host == Host::Problem) second = {Tone::Red, second.label, L"Cannot open its camera"};
    else second = {Tone::Green, second.label, L"Running"};

    // Camera stream
    SetupLine& third = text.rows[2];
    third.label = L"Camera stream";
    if (!serving) {
        third = {Tone::Grey, third.label,
                 installed ? L"Not available until started" : L"Not available until installed"};
    } else if (facts.host == Host::Live) {
        third = {Tone::Green, third.label, LiveWords(facts)};
    } else if (facts.host == Host::Paused) {
        third = {Tone::Amber, third.label, L"Paused"};
    } else if (facts.host == Host::Problem) {
        third = {Tone::Grey, third.label, L"Waiting for the camera"};
    } else {
        third = {Tone::Grey, third.label, L"Idle"};
    }

    // Panel
    SetupLine& fourth = text.rows[3];
    fourth.label = L"Panel";
    if (gone) fourth = {Tone::Grey, fourth.label, L"Not installed"};
    else if (noFolder) fourth = {Tone::Amber, fourth.label, installed ? L"Not installed" : L"Not with this file"};
    else if (facts.panel == Panel::NeedsBoth) fourth = {Tone::Amber, fourth.label, L"Needs two Microsoft runtimes"};
    else if (facts.panel == Panel::NeedsDotNet) fourth = {Tone::Amber, fourth.label, L"Needs the .NET 11 runtime"};
    else if (facts.panel == Panel::NeedsAppRuntime) {
        fourth = {Tone::Amber, fourth.label, L"Needs the Windows App Runtime 2.7"};
    } else {
        fourth = {Tone::Green, fourth.label, L"Ready"};
    }

    // The advice line, in the mockup's order.
    if (gone) {
        text.hintTone = Tone::Amber;
        text.hint = L"Camera Tunnel was removed. Close this window. To install it again, start "
                    L"cameratunnel-host.exe from where you saved it.";
    } else if (installing) {
        text.hintTone = Tone::Grey;
        text.hint = L"Installing Camera Tunnel. This takes a few seconds.";
    } else if (ResultWords(facts.result, &text.hintTone, &text.hint)) {
        // the last button's result
    } else if (other && installed && !older) {
        text.hintTone = Tone::Amber;
        text.hint = L"Another copy of Camera Tunnel is running, not the installed one. Quit it from its icon "
                    L"next to the clock, then press Start Camera Tunnel.";
    } else if (facts.ownCopy && installed && running) {
        text.hintTone = Tone::Grey;
        text.hint = L"Camera Tunnel is installed and running. Its icon is next to the clock (it may be "
                    L"behind the ^ arrow there).";
    } else if (facts.justInstalled && running) {
        text.hintTone = Tone::Green;
        text.hint = std::wstring(L"Installed. Camera Tunnel is running: ") + kIconWhere +
                    L". This file is no longer needed.";
    } else if (!installed) {
        text.hintTone = Tone::Grey;
        text.hint = L"Press Install to put Camera Tunnel on this PC. It then starts by itself when you sign "
                    L"in and shows an icon next to the clock. You only need to do this once.";
    } else if (older) {
        text.hintTone = Tone::Amber;
        text.hint = L"This file is newer than the installed version. Press Update.";
    } else if (!running) {
        text.hintTone = Tone::Red;
        text.hint = L"Camera Tunnel is installed but not running. Press Start Camera Tunnel.";
    } else {
        text.hintTone = Tone::Grey;
        text.hint = L"Camera Tunnel runs from its installed copy. Open it from the Start menu or from its "
                    L"icon next to the clock; this file is no longer needed.";
    }

    // The line about the panel. Not after Remove: then nothing more is to be done here.
    // A warning that a button would remove the installed panel comes first.
    const bool fileWithoutPanel = facts.fileWithoutPanel && installed && !facts.ownCopy && !gone;
    if (fileWithoutPanel) {
        text.hasPanelNote = true;
        text.panelNote = std::wstring(L"This file came without its panel folder, so ") +
                         (older ? L"Update" : L"Reinstall") +
                         L" from it removes the installed panel. Everything else keeps working: the icon, its "
                         L"menu, pause and the camera in the VM. To keep the panel, start the file from its "
                         L"complete folder.";
    } else if (!gone && lacking) {
        const wchar_t* needs = facts.panel == Panel::NeedsDotNet       ? L"the .NET 11 runtime"
                               : facts.panel == Panel::NeedsAppRuntime ? L"the Windows App Runtime 2.7"
                                                                       : L"the .NET 11 runtime and the Windows App Runtime 2.7";
        text.hasPanelNote = true;
        text.panelNote = std::wstring(L"The panel needs ") + needs +
                         L" from Microsoft. Everything else works without: the icon, its menu, pause and "
                         L"the camera in the VM. " +
                         (installed ? L"Press Get the runtimes; the panel works as soon as they are "
                                      L"installed, with no reinstall."
                                    : L"You can install Camera Tunnel first and get them afterwards.");
    } else if (!gone && noFolder) {
        text.hasPanelNote = true;
        text.panelNote =
            installed ? L"Camera Tunnel is installed without its panel. Everything else works: the icon, "
                        L"its menu, pause and the camera in the VM. To add the panel, start "
                        L"cameratunnel-host.exe from its complete folder and press Reinstall."
                      : L"This file came without its panel folder, so Install puts Camera Tunnel on this PC "
                        L"without the panel. Everything else works: the icon, its menu, pause and the "
                        L"camera in the VM. For the panel, start the file from its complete folder.";
    }

    // Buttons. While Remove is under way none can be pressed (the mockup has
    // no state for that moment; the line above stays as it was).
    const bool idle = !facts.removing && !installing;
    if (installing) {
        text.mainButton = L"Installing…";
    } else if (!installed) {
        text.mainButton = L"Install";
        text.mainPrimary = !gone;
    } else if (older) {
        text.mainButton = L"Update";
        text.mainPrimary = true;
    } else {
        text.mainButton = L"Reinstall";
    }
    text.mainEnabled = idle && !gone;
    text.removeEnabled = idle && installed;
    text.openStarts = installed && !running;
    text.openButton = text.openStarts ? L"Start Camera Tunnel" : L"Open Camera Tunnel";
    // Not while another copy runs: the installed one would not start beside
    // it, and the installed panel talks to the installed program only.
    text.openEnabled = idle && installed && !other && (!running || facts.panel == Panel::Ready);
    text.runtimesButton = !gone && lacking;
    text.signInEnabled = idle && !gone;

    if (!installed || !running) text.icon = Tone::Grey;
    else if (facts.host == Host::Live) text.icon = Tone::Green;
    else if (facts.host == Host::Paused) text.icon = Tone::Amber;
    else if (facts.host == Host::Problem) text.icon = Tone::Red;
    else text.icon = Tone::Blue;
    return text;
}

RuntimesText DescribeRuntimes(bool dotNetMissing, bool appRuntimeMissing, const RuntimesProgress& progress) {
    using Step = RuntimesProgress::Step;
    using Outcome = RuntimesProgress::Result;
    constexpr int kAboutMb[2] = {32, 120};  // before the download has said
    constexpr uint64_t kMb = 1024 * 1024;
    const bool missing[2] = {dotNetMissing, appRuntimeMissing};
    const Step step = progress.step;
    const bool idle = step == Step::Idle;

    RuntimesText text;
    text.done = !dotNetMissing && !appRuntimeMissing;
    text.intro = L"The panel is the small window that opens from the Camera Tunnel icon. It needs two free "
                 L"runtimes from Microsoft.";
    if (!text.done) text.intro += L" Install gets what is missing from Microsoft and installs it.";
    text.rows[0].name = L".NET 11 Runtime";
    text.rows[0].how = L"On that page, under “.NET Runtime”, choose the x64 installer for Windows. Not the "
                       L"SDK, the Desktop Runtime or the ASP.NET Core Runtime.";
    text.rows[1].name = L"Windows App Runtime 2.7";
    text.rows[1].how = L"On that page, choose the x64 installer of the newest version 2.7.";

    // How the last try ended, as long as the runtime is still missing.
    Outcome result[2] = {};
    bool any[8] = {};  // by Outcome
    for (int i = 0; i < 2; ++i) {
        if (idle && missing[i]) result[i] = progress.result[i];
        any[static_cast<int>(result[i])] = true;
    }
    const auto has = [&any](Outcome outcome) { return any[static_cast<int>(outcome)]; };
    for (int i = 0; i < 2; ++i) {
        RuntimesText::Row& row = text.rows[i];
        row.missing = missing[i];
        if (!missing[i]) {
            row.state = L"Installed";
        } else if (step == Step::Downloading) {
            const uint64_t size = progress.size[i], got = progress.got[i];
            row.tone = Tone::Grey;
            row.bar = size == 0 ? 0 : static_cast<int>(got * 1000 / size);
            if (size != 0 && got >= size) {
                row.state = L"Downloaded";
            } else {
                const uint64_t of = size == 0 ? static_cast<uint64_t>(kAboutMb[i]) : (size + kMb / 2) / kMb;
                row.state = L"Downloading, " + std::to_wstring(got / kMb) + L" of " + std::to_wstring(of) + L" MB";
            }
        } else if (step == Step::Approval) {
            row.tone = Tone::Grey;
            row.state = L"Downloaded";
        } else if (step == Step::Installing) {
            row.tone = Tone::Grey;
            row.state = L"Installing…";
        } else {
            const bool failed = result[i] == Outcome::InstallerFailed;
            row.tone = failed ? Tone::Red : Tone::Amber;
            row.state = failed ? L"Failed" : L"Missing";
            row.page = result[i] != Outcome::None && result[i] != Outcome::Declined;
        }
    }

    const auto box = [&text](Tone tone, const std::wstring& words) {
        text.box = true;
        text.endTone = tone;
        text.end = words;
    };
    if (text.done) {
        box(Tone::Green, L"Both are installed. The panel is ready: left-click the Camera Tunnel icon next to "
                         L"the clock.");
    } else if (step == Step::Downloading) {
        text.end = L"Downloading from Microsoft. Nothing is installed until Microsoft’s signature on the files "
                   L"has been checked.";
    } else if (step == Step::Approval) {
        box(Tone::Blue, L"Windows is asking for your approval. Click Yes to install the .NET runtime.");
    } else if (step == Step::Installing) {
        box(Tone::Grey, L"Installing. This can take a minute or two.");
    } else if (has(Outcome::DownloadFailed)) {
        box(Tone::Red, L"The download did not work. Check the internet connection and press Install again, or "
                       L"use Microsoft’s pages.");
    } else if (has(Outcome::NotSaved)) {
        box(Tone::Red, std::wstring(L"The download could not be kept on this PC. The disk may be full, or an "
                                    L"antivirus program may have blocked the file. Press Install to try again, "
                                    L"or use Microsoft’s pages. Details are in the log: ") + kLogWords);
    } else if (has(Outcome::NotMicrosoft)) {
        box(Tone::Red, L"A downloaded file did not carry Microsoft’s signature. It was deleted and not started. "
                       L"Press Install to try again, or use Microsoft’s pages.");
    } else if (has(Outcome::Declined) || has(Outcome::InstallerFailed) || has(Outcome::Done)) {
        // One sentence for each runtime, then what to do about the worst.
        std::wstring words;
        for (int i = 0; i < 2; ++i) {
            const std::wstring name = i == 0 ? L".NET runtime" : L"Windows App Runtime";
            if (result[i] == Outcome::Declined) {
                words += L"The " + name + L" was not installed, because the Windows prompt was not approved. ";
            } else if (result[i] == Outcome::InstallerFailed) {
                wchar_t code[32];
                swprintf_s(code, progress.code[i] >= 0x80000000ul ? L"0x%08lX" : L"%lu", progress.code[i]);
                words += L"Microsoft’s installer for the " + name + L" reported a problem (code " + code + L"). ";
            } else if (result[i] == Outcome::Done) {
                words += L"The installer for the " + name + L" finished, but Windows does not list it for your "
                         L"account yet. ";
            }
        }
        if (has(Outcome::InstallerFailed)) {
            box(Tone::Red, words + L"Press Install to try again, or use Microsoft’s page. Details are in the log: " +
                           kLogWords);
        } else if (has(Outcome::Done)) {
            box(Tone::Amber, words + L"Sign out of Windows and in again. If it is still missing then, use "
                             L"Microsoft’s page.");
        } else {
            box(Tone::Amber, words + L"Press Install to be asked again.");
        }
    } else {
        const int size = (dotNetMissing ? kAboutMb[0] : 0) + (appRuntimeMissing ? kAboutMb[1] : 0);
        text.end = L"The download is about " + std::to_wstring(size) + L" MB. " +
                   (dotNetMissing ? L"Windows then asks once for your approval, for the .NET runtime: click Yes."
                                  : L"Windows should not ask for approval for this one.");
    }

    const bool busy = step == Step::Approval || step == Step::Installing;
    text.install = !text.done && step != Step::Downloading;
    text.installEnabled = text.install && idle;
    text.installButton = busy ? L"Installing…" : L"Install";
    text.closeButton = step == Step::Downloading ? L"Cancel" : L"Close";
    text.closeEnabled = !busy;
    return text;
}

}  // namespace cameratunnel
