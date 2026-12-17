// Developer checks of the host program's setup parts, on this PC, without
// installing or changing anything:
//
//   host-test text       the setup window's and the runtimes dialog's wording in every state
//   host-test runtimes   what the runtime check finds here, and its parsing against made-up input
//   host-test pipe       asks the running host program for its state, as the setup window does
//
// Exit code 0 when every check passed.
#include <winsock2.h>
#include <windows.h>

#include "common/log.h"
#include "host/pipe_client.h"
#include "host/runtimes.h"
#include "host/settings.h"
#include "host/setup_text.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace cameratunnel;

namespace {

int failures = 0;

void Check(bool ok, const char* what) {
    printf("  %s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++failures;
}

const char* ToneName(Tone tone) {
    switch (tone) {
        case Tone::Grey: return "grey";
        case Tone::Green: return "green";
        case Tone::Amber: return "amber";
        case Tone::Red: return "red";
        case Tone::Blue: return "blue";
    }
    return "?";
}

void PrintSetup(const char* name, const SetupFacts& facts) {
    const SetupText text = DescribeSetup(facts);
    printf("\n[%s]  title icon %s\n", name, ToneName(text.icon));
    for (const SetupLine& row : text.rows) {
        printf("  %-6s %-16s %s\n", ToneName(row.tone), Utf8(row.label).c_str(), Utf8(row.value).c_str());
    }
    printf("  advice (%s): %s\n", ToneName(text.hintTone), Utf8(text.hint).c_str());
    if (text.hasPanelNote) printf("  panel note: %s\n", Utf8(text.panelNote).c_str());
    printf("  buttons: [%s]%s%s [Remove]%s [%s]%s%s  runtimes button %s, check box %s\n",
           Utf8(text.mainButton).c_str(), text.mainEnabled ? "" : " off", text.mainPrimary ? " primary" : "",
           text.removeEnabled ? "" : " off", Utf8(text.openButton).c_str(), text.openEnabled ? "" : " off",
           text.openStarts ? " (starts the program)" : "", text.runtimesButton ? "shown" : "hidden",
           text.signInEnabled ? "on" : "off");

    // What holds in every state.
    Check(!text.hint.empty(), "there is advice");
    for (const SetupLine& row : text.rows) {
        if (row.label.empty() || row.value.empty()) {
            Check(false, "every line has a label and a value");
            break;
        }
    }
    if (facts.installation == SetupFacts::Installation::Installing || facts.removing) {
        Check(!text.mainEnabled && !text.removeEnabled && !text.openEnabled, "every button waits while busy");
    }
    if (facts.installation == SetupFacts::Installation::NotInstalled) {
        Check(!text.removeEnabled, "Remove is off with nothing installed");
    }
}

int Text() {
    using I = SetupFacts::Installation;
    using H = SetupFacts::Host;
    using P = SetupFacts::Panel;
    using R = SetupFacts::Result;
    const auto facts = [](I installation, H host, P panel = SetupFacts::Panel::Ready) {
        SetupFacts f;
        f.installation = installation;
        f.installedVersion = (1u << 16) | (2u << 8);
        f.host = host;
        f.panel = panel;
        if (host == H::Live) {
            f.width = 1280;
            f.height = 720;
            f.fpsTimes10 = 291;
        }
        return f;
    };

    PrintSetup("not installed", facts(I::NotInstalled, H::NotRunning));
    SetupFacts otherNot = facts(I::NotInstalled, H::Idle);
    otherNot.otherCopy = true;
    PrintSetup("not installed, another copy runs", otherNot);
    SetupFacts other = facts(I::Installed, H::Live);
    other.otherCopy = true;
    PrintSetup("installed, another copy runs", other);
    Check(!DescribeSetup(other).openEnabled, "Open and Start wait while another copy runs");
    Check(DescribeSetup(other).rows[1].value == L"Another copy is running", "the program line says so");
    PrintSetup("installing", facts(I::Installing, H::NotRunning));
    SetupFacts just = facts(I::Installed, H::Idle);
    just.justInstalled = true;
    PrintSetup("just installed", just);
    PrintSetup("installed, ready", facts(I::Installed, H::Idle));
    PrintSetup("installed, live", facts(I::Installed, H::Live));
    PrintSetup("installed, paused", facts(I::Installed, H::Paused));
    PrintSetup("installed, camera problem", facts(I::Installed, H::Problem));
    PrintSetup("installed, not running", facts(I::Installed, H::NotRunning));
    SetupFacts older = facts(I::Older, H::Idle);
    older.installedVersion = (1u << 16) | (1u << 8);
    PrintSetup("an older version", older);
    SetupFacts own = facts(I::Installed, H::Idle);
    own.ownCopy = true;
    PrintSetup("the installed copy itself", own);
    SetupFacts removed = facts(I::Removed, H::NotRunning);
    removed.ownCopy = true;
    PrintSetup("removed by the installed copy", removed);
    PrintSetup("no panel folder", facts(I::NotInstalled, H::NotRunning, P::NoFolder));
    SetupFacts fileOnly = facts(I::Older, H::Idle);
    fileOnly.fileWithoutPanel = true;
    PrintSetup("panel installed, not with this file (older)", fileOnly);
    Check(DescribeSetup(fileOnly).hasPanelNote &&
              DescribeSetup(fileOnly).panelNote.find(L"Update from it removes the installed panel") !=
                  std::wstring::npos,
          "Update warns that it removes the installed panel");
    Check(DescribeSetup(fileOnly).rows[3].value == L"Ready", "the Panel line stays the installed panel's");
    fileOnly.installation = I::Installed;
    Check(DescribeSetup(fileOnly).panelNote.find(L"Reinstall from it") != std::wstring::npos,
          "Reinstall warns the same way");
    fileOnly.ownCopy = true;
    Check(!DescribeSetup(fileOnly).hasPanelNote, "no warning in the installed copy's own window");
    fileOnly.ownCopy = false;
    fileOnly.installation = I::NotInstalled;
    Check(!DescribeSetup(fileOnly).hasPanelNote, "no warning with nothing installed");
    PrintSetup("needs .NET", facts(I::Installed, H::Idle, P::NeedsDotNet));
    PrintSetup("needs the Windows App Runtime", facts(I::Installed, H::Idle, P::NeedsAppRuntime));
    PrintSetup("needs both", facts(I::Installed, H::Idle, P::NeedsBoth));
    SetupFacts removing = facts(I::Installed, H::Idle);
    removing.removing = true;
    PrintSetup("removing", removing);

    const std::pair<const char*, R> results[] = {
        {"install failed", R::InstallFailed}, {"did not stop", R::DidNotStop},
        {"panel was open", R::PanelOpen},     {"remove failed", R::RemoveFailed},
        {"removed", R::Removed},              {"start failed", R::StartFailed},
        {"save failed", R::SaveFailed}};
    for (const auto& [name, result] : results) {
        SetupFacts f = facts(result == R::Removed ? I::NotInstalled : I::Installed, H::Idle);
        f.result = result;
        PrintSetup(name, f);
        Check(DescribeSetup(f).hint != DescribeSetup(facts(f.installation, H::Idle)).hint,
              "the result has its own advice");
    }

    printf("\n[runtimes dialog]\n");
    for (int i = 0; i < 4; ++i) {
        const bool net = (i & 1) != 0;
        const bool war = (i & 2) != 0;
        const RuntimesText text = DescribeRuntimes(net, war);
        printf("\n  .NET %s, Windows App Runtime %s\n", net ? "missing" : "there", war ? "missing" : "there");
        printf("  %s\n", Utf8(text.intro).c_str());
        for (const auto& row : text.rows) {
            printf("    %s: %s\n", Utf8(row.name).c_str(), Utf8(row.state).c_str());
            if (row.missing) printf("      %s\n", Utf8(row.how).c_str());
        }
        printf("  end (%s): %s\n", text.done ? "green" : "note", Utf8(text.end).c_str());
        Check(text.done == (!net && !war), "done only when both are there");
        Check(text.rows[0].missing == net && text.rows[1].missing == war, "each row says its own state");
    }
    return failures == 0 ? 0 : 1;
}

int Runtimes() {
    printf("This PC:\n");
    for (const std::wstring& root : DotNetRoots()) {
        bool ok = true;
        const std::vector<std::wstring> versions = DotNetVersions(root, &ok);
        printf("  .NET root %s%s:", PathForLog(root).c_str(), ok ? "" : " (cannot be read)");
        for (const std::wstring& version : versions) printf(" %s", Utf8(version).c_str());
        printf("%s\n", versions.empty() ? " (none)" : "");
    }
    bool asked = true;
    const std::vector<std::wstring> packages = PackagesOfFamily(kAppRuntimeFamily, &asked);
    printf("  Windows App Runtime packages%s:\n", asked ? "" : " (Windows could not be asked)");
    for (const std::wstring& package : packages) printf("    %s\n", Utf8(package).c_str());
    const PanelCheck check = CheckPanel(OwnExePath());
    printf("  panel folder beside this file: %s; .NET %d: %s; Windows App Runtime: %s\n",
           check.folder ? "yes" : "no", kDotNetMajor, check.dotNet ? "yes" : "missing",
           check.appRuntime ? "yes" : "missing");

    printf("\nParsing:\n");
    Check(HasDotNetRelease({L"11.0.1"}, 11), "11.0.1 is .NET 11");
    Check(HasDotNetRelease({L"8.0.11", L"11.2.0"}, 11), "11.2.0 among others is .NET 11");
    Check(!HasDotNetRelease({L"11.0.0-rc.2.25502.107"}, 11), "a preview does not count");
    Check(!HasDotNetRelease({L"10.0.5", L"12.0.0"}, 11), "10 and 12 are not 11");
    Check(!HasDotNetRelease({L"110.0.0", L"1.0.0"}, 11), "110 and 1 are not 11");
    Check(!HasDotNetRelease({L"11", L"11.", L"11.x.1", L""}, 11), "broken names are not .NET 11");
    Check(!HasDotNetRelease({}, 11), "nothing is not .NET 11");

    Check(HasAppRuntime({L"Microsoft.WindowsAppRuntime.2_2.7.2.0_x64__8wekyb3d8bbwe"}, kAppRuntimeMinimum),
          "2.7.2.0 x64 is enough");
    Check(HasAppRuntime({L"Microsoft.WindowsAppRuntime.2_2.8.0.0_x64__8wekyb3d8bbwe"}, kAppRuntimeMinimum),
          "2.8.0.0 x64 is enough");
    Check(!HasAppRuntime({L"Microsoft.WindowsAppRuntime.2_2.7.0.0_x64__8wekyb3d8bbwe"}, kAppRuntimeMinimum),
          "2.7.0.0 is too old");
    Check(!HasAppRuntime({L"Microsoft.WindowsAppRuntime.2_2.7.2.0_x86__8wekyb3d8bbwe"}, kAppRuntimeMinimum),
          "x86 alone is not enough");
    Check(!HasAppRuntime({L"Microsoft.WindowsAppRuntime.2_2.7.2.0_arm64__8wekyb3d8bbwe"}, kAppRuntimeMinimum),
          "arm64 is not x64");
    Check(!HasAppRuntime({L"not a package name"}, kAppRuntimeMinimum), "a broken name is not a runtime");
    Check(!HasAppRuntime({}, kAppRuntimeMinimum), "nothing is not a runtime");
    return failures == 0 ? 0 : 1;
}

int Pipe() {
    HostReport report;
    Check(ParseHostReply("ok=1\nstate=live\nrecent=0\npaused=0\nwidth=1280\nheight=720\nfps=29.1\n"
                         "autostart=1\n\n", &report) &&
              report.state == HostReport::State::Live && report.width == 1280 && report.fpsTimes10 == 291 &&
              report.autostart,
          "a full answer is read");
    report = {};
    Check(!ParseHostReply("ok=1\nstate=live\n", &report), "an answer without its empty line is refused");
    report = {};
    Check(!ParseHostReply("ok=0\n\n", &report), "an error is not an answer");
    report = {};
    Check(ParseHostReply("ok=1\nwidth=99999999999999999999\nfps=29.12\n\n", &report) && report.width == 0 &&
              report.fpsTimes10 == 0,
          "numbers out of range or form are not taken");

    printf("\nThe running program:\n");
    const HostReport host = AskHost();
    if (!host.answered) {
        printf("  no answer (not running, or the pipe is not this user's)\n");
    } else {
        static const char* const states[] = {"idle", "live", "paused", "problem"};
        printf("  answered; served by the installed copy: %s\n", host.installedCopy ? "yes" : "no");
        printf("  state %s%s%s, %ux%u, %u.%u fps, start at sign-in %s\n", states[static_cast<int>(host.state)],
               host.recent ? " (recent)" : "", host.paused ? ", paused" : "", host.width, host.height,
               host.fpsTimes10 / 10, host.fpsTimes10 % 10, host.autostart ? "on" : "off");
    }
    return failures == 0 ? 0 : 1;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    SetConsoleOutputCP(CP_UTF8);
    const std::wstring what = argc > 1 ? argv[1] : L"";
    if (what == L"text") return Text();
    if (what == L"runtimes") return Runtimes();
    if (what == L"pipe") return Pipe();
    printf("host-test text | runtimes | pipe\n");
    return 2;
}
