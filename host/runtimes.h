// Whether the panel can run on this PC: its folder beside the host program,
// and the two runtimes from Microsoft it needs (it is a framework-dependent,
// unpackaged WinUI 3 app). The host program itself needs neither.
//
// The check only looks: environment variables, the registry, a folder listing
// and the list of installed packages. It loads and runs nothing. A wrong
// "missing" would lock the user out of the panel, so wherever something
// cannot be read the answer is "present"; Windows' own message when the panel
// starts is then what remains.
//
// The numbers below belong to the panel's project file and must move with it:
// kDotNetMajor with its TargetFramework (net11.0...), kAppRuntimeMinimum with
// the version of the two Windows App SDK packages it pins.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace cameratunnel {

inline constexpr int kDotNetMajor = 11;
// Version 2 of the Windows App Runtime is one package family for every 2.x
// (the family name carries the major version only), at version 2.7.2.0 for
// release 2.7.2; seen so on this PC. The panel is built against 2.7.2, and the
// Windows App SDK's start-up code asks for at least that.
inline constexpr wchar_t kAppRuntimeFamily[] = L"Microsoft.WindowsAppRuntime.2_8wekyb3d8bbwe";
inline constexpr uint64_t kAppRuntimeMinimum = (2ull << 48) | (7ull << 32) | (2ull << 16);

// The two pages "Open Microsoft's page" opens. Fixed: nothing read from
// anywhere is ever handed to the shell.
inline constexpr wchar_t kDotNetPage[] = L"https://dotnet.microsoft.com/download/dotnet/11.0";
inline constexpr wchar_t kAppRuntimePage[] =
    L"https://learn.microsoft.com/windows/apps/windows-app-sdk/downloads";

// What "Install" in the runtimes dialog downloads (host/runtime_setup.h).
// .NET: always the newest release of 11.0. The Windows App Runtime: exactly
// kAppRuntimeMinimum, so this address moves with it.
inline constexpr wchar_t kDotNetDownload[] = L"https://aka.ms/dotnet/11.0/dotnet-runtime-win-x64.exe";
inline constexpr wchar_t kAppRuntimeDownload[] =
    L"https://aka.ms/windowsappsdk/2.7/2.7.2/windowsappruntimeinstall-x64.exe";

struct PanelCheck {
    bool folder = true;      // panel\CameraTunnel.Panel.exe beside the host program
    bool dotNet = true;      // .NET 11 (Microsoft.NETCore.App, x64)
    bool appRuntime = true;  // Windows App Runtime 2.7.2 or a later 2.x, x64
    bool Usable() const { return folder && dotNet && appRuntime; }
    bool RuntimesMissing() const { return folder && !(dotNet && appRuntime); }
};

// Looks at this PC for the panel beside the given host program file.
PanelCheck CheckPanel(const std::wstring& hostExePath);

// For tests (--pretend-runtimes ok|missing|net|war): makes the runtimes look
// missing that the word names. It can only take something away: "ok" leaves
// the real answer. False for a word it does not know.
bool PretendRuntimes(const std::wstring& word);
// The word given, or empty; passed on to the copies this program starts.
const std::wstring& PretendedRuntimes();

// The parts of the check, for tools/host-test.

// The folders where .NET's launcher looks for .NET, in its order, as far as
// they are set: DOTNET_ROOT_X64, DOTNET_ROOT, the install location in the
// registry (32-bit view), %ProgramFiles%\dotnet.
std::vector<std::wstring> DotNetRoots();

// Whether one of these names of folders in shared\Microsoft.NETCore.App is a
// release (not a preview) of that major version: "11.0.1" yes, "11.0.0-rc.2",
// "10.0.5" and "12.0.0" no.
bool HasDotNetRelease(const std::vector<std::wstring>& versionFolders, int major);

// Whether one of these package full names
// ("Microsoft.WindowsAppRuntime.2_2.7.2.0_x64__8wekyb3d8bbwe") is an x64
// package at or above the version.
bool HasAppRuntime(const std::vector<std::wstring>& packageFullNames, uint64_t minimum);

// What is installed for the current user in a package family. `ok` is false
// if Windows could not be asked.
std::vector<std::wstring> PackagesOfFamily(const wchar_t* family, bool* ok);

// The version folders under <root>\shared\Microsoft.NETCore.App. `ok` is false
// if the folder is there but cannot be read.
std::vector<std::wstring> DotNetVersions(const std::wstring& root, bool* ok);

}  // namespace cameratunnel
