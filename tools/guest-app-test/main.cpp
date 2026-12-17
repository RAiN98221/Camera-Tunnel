// Developer test for the parts of the VM app that can be exercised without a
// VM and without administrator rights. It never touches the real install
// places: the install test runs against a scratch folder and a scratch
// registry key that it is given.
//
//   guest-app-test text                  every state's wording, against the mockup's
//   guest-app-test setup <folder>        install, update and remove in <folder>
//                                        (which must not exist yet) and in the
//                                        registry key HKCU\Software\CameraTunnelSetupTest
//   guest-app-test datafolder <folder>   prepare <folder> as a log folder
//   guest-app-test embedded <exe> <dll>  is <dll> what <exe> carries inside it?
//   guest-app-test state                 what this machine has installed (read only)
//   guest-app-test desktopstart <exe> [switches]   start <exe> the way the tray icon is
//                                        started from a copy with administrator rights
#include "common/admin_folder.h"
#include "common/desktop_rights.h"
#include "common/log.h"
#include "common/protocol.h"
#include "common/version.h"
#include "guest/app/launch.h"
#include "guest/app/monitor.h"
#include "guest/app/resource.h"
#include "guest/app/setup.h"
#include "guest/app/state.h"
#include "guest/app/text.h"

#include <mfapi.h>
#include <mfidl.h>
#include <objbase.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace cameratunnel;

namespace {

const wchar_t kTestKey[] = L"Software\\CameraTunnelSetupTest";
constexpr uint32_t kOwn = VersionNumber(1, 1, 0);

int g_failed = 0;

void Expect(const char* what, bool ok) {
    printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++g_failed;
}

void ExpectText(const char* what, const std::wstring& got, const wchar_t* wanted) {
    const bool ok = got == wanted;
    printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        printf("      got:    %s\n      wanted: %s\n", Utf8(got).c_str(), Utf8(wanted).c_str());
        ++g_failed;
    }
}

GuestSnapshot Snapshot(CameraState camera, StatusAnswer answer, HostState state = HostState::Ready,
                       uint32_t installedVersion = kOwn) {
    GuestSnapshot snapshot;
    snapshot.checked = true;
    snapshot.camera = camera;
    snapshot.installedVersion = camera == CameraState::Installed ? installedVersion : 0;
    snapshot.answer = answer;
    if (answer == StatusAnswer::Ok) {
        snapshot.host.state = static_cast<uint32_t>(state);
        if (state == HostState::Live) {
            snapshot.host.width = 1280;
            snapshot.host.height = 720;
            snapshot.host.fpsTimes10 = 291;
        }
    }
    return snapshot;
}

// The wording in docs/mockups/ui.html, state by state.
int TestText() {
    Expect("camera name: as given, and as Windows lists it",
           IsCameraName(L"NVIDIA Broadcast (Host)") &&
               IsCameraName(L"NVIDIA Broadcast (Host) (Windows Virtual Camera)"));
    Expect("camera name: no other camera's",
           !IsCameraName(nullptr) && !IsCameraName(L"") && !IsCameraName(L"NVIDIA Broadcast") &&
               !IsCameraName(L"NVIDIA Broadcast (Host)2") &&
               !IsCameraName(L"NVIDIA Broadcast (Host) 2") &&
               !IsCameraName(L"NVIDIA Broadcast (Host) ") &&
               !IsCameraName(L"NVIDIA Broadcast (Host) (") &&
               !IsCameraName(L"NVIDIA Broadcast (Host) (other) camera") &&
               !IsCameraName(L"NVIDIA Broadcast (Host) () anything (y)") &&
               !IsCameraName(L"NVIDIA Broadcast (Host) (a)(b)") &&
               !IsCameraName(L"NVIDIA Broadcast (Host) ((a))") &&
               !IsCameraName(L"Camera (NVIDIA Broadcast)") &&
               !IsCameraName(L"My NVIDIA Broadcast (Host)") && !IsCameraName(L"HIK 2K Camera"));
    {
        const GuestSnapshot s = Snapshot(CameraState::Installed, StatusAnswer::Ok);
        const WindowText w = DescribeForWindow(s, kOwn);
        ExpectText("idle: camera", w.rows[0].value, L"Installed (version 1.1.0)");
        ExpectText("idle: host", w.rows[1].value, L"Running");
        ExpectText("idle: stream", w.rows[2].value, L"Idle");
        Expect("idle: tones green, green, grey; no advice; Reinstall; all buttons; blue icon",
               w.rows[0].tone == Tone::Green && w.rows[1].tone == Tone::Green &&
                   w.rows[2].tone == Tone::Grey && !w.hasHint &&
                   w.mainButton == MainButton::Reinstall && w.canRemove && w.canOpenCamera &&
                   w.icon == Tone::Blue);
        const TrayText t = DescribeForTray(s);
        ExpectText("idle: tooltip", t.tip, L"Camera Tunnel (VM): ready");
        ExpectText("idle: menu", t.menu, L"Ready");
    }
    {
        const GuestSnapshot s = Snapshot(CameraState::Installed, StatusAnswer::Ok, HostState::Live);
        const WindowText w = DescribeForWindow(s, kOwn);
        ExpectText("live: stream", w.rows[2].value, L"Live, 1280x720 at 29 fps");
        Expect("live: green, no advice", w.rows[2].tone == Tone::Green && !w.hasHint && w.icon == Tone::Green);
        const TrayText t = DescribeForTray(s);
        ExpectText("live: tooltip", t.tip, L"Camera Tunnel (VM): live, 1280x720 at 29 fps");
        ExpectText("live: menu", t.menu, L"Live: 1280x720 at 29 fps");
        GuestSnapshot first = s;
        first.host.fpsTimes10 = 0;
        ExpectText("live, rate not known yet", DescribeForTray(first).tip,
                   L"Camera Tunnel (VM): live, 1280x720");
    }
    {
        const GuestSnapshot s = Snapshot(CameraState::Installed, StatusAnswer::Ok, HostState::Paused);
        const WindowText w = DescribeForWindow(s, kOwn);
        ExpectText("paused: host", w.rows[1].value, L"Paused");
        ExpectText("paused: stream", w.rows[2].value, L"Paused on the host");
        ExpectText("paused: advice", w.hint,
                   L"The camera is paused on the host PC. Resume it there from the Camera Tunnel "
                   L"icon next to the clock.");
        Expect("paused: amber", w.rows[1].tone == Tone::Amber && w.rows[2].tone == Tone::Amber &&
                                    w.hasHint && w.hintTone == Tone::Amber && w.icon == Tone::Amber);
        ExpectText("paused: tooltip", DescribeForTray(s).tip, L"Camera Tunnel (VM): paused on the host");
        ExpectText("paused: menu", DescribeForTray(s).menu, L"Paused on the host");
    }
    {
        const GuestSnapshot s =
            Snapshot(CameraState::Installed, StatusAnswer::Ok, HostState::CameraProblem);
        const WindowText w = DescribeForWindow(s, kOwn);
        ExpectText("problem: host", w.rows[1].value, L"Cannot open its camera");
        ExpectText("problem: stream", w.rows[2].value, L"Waiting for the host camera");
        ExpectText("problem: advice", w.hint,
                   L"On the host PC, check that NVIDIA Broadcast is running. The picture returns "
                   L"by itself.");
        Expect("problem: red host, grey stream, red advice",
               w.rows[1].tone == Tone::Red && w.rows[2].tone == Tone::Grey && w.hintTone == Tone::Red &&
                   w.icon == Tone::Red);
        ExpectText("problem: tooltip", DescribeForTray(s).tip,
                   L"Camera Tunnel (VM): the host cannot open its camera");
    }
    {
        const GuestSnapshot s = Snapshot(CameraState::Installed, StatusAnswer::NotRunning);
        const WindowText w = DescribeForWindow(s, kOwn);
        ExpectText("host off: host", w.rows[1].value, L"Not running");
        ExpectText("host off: stream", w.rows[2].value, L"No connection to the host");
        ExpectText("host off: advice", w.hint,
                   L"Start Camera Tunnel on the host PC. It normally starts by itself when you sign "
                   L"in there.");
        Expect("host off: red", w.rows[1].tone == Tone::Red && w.hintTone == Tone::Red && w.icon == Tone::Red);
        ExpectText("host off: tooltip", DescribeForTray(s).tip,
                   L"Camera Tunnel (VM): the host program is not running");
        ExpectText("host off: menu", DescribeForTray(s).menu, L"The host program is not running");
    }
    {
        const GuestSnapshot s = Snapshot(CameraState::NotInstalled, StatusAnswer::Ok);
        const WindowText w = DescribeForWindow(s, kOwn);
        ExpectText("not installed: camera", w.rows[0].value, L"Not installed");
        ExpectText("not installed: host", w.rows[1].value, L"Running");
        ExpectText("not installed: stream", w.rows[2].value, L"Not available until installed");
        ExpectText("not installed: advice", w.hint,
                   L"Press Install to add the camera \u201CNVIDIA Broadcast (Host)\u201D to this VM. "
                   L"You only need to do this once.");
        Expect("not installed: Install only",
               w.rows[0].tone == Tone::Red && w.hintTone == Tone::Grey &&
                   w.mainButton == MainButton::Install && !w.canRemove && !w.canOpenCamera);
        ExpectText("not installed: tooltip", DescribeForTray(s).tip,
                   L"Camera Tunnel (VM): the camera is not installed");
    }
    {
        // Not in the mockup: worded to match.
        const WindowText partly =
            DescribeForWindow(Snapshot(CameraState::Incomplete, StatusAnswer::Ok), kOwn);
        ExpectText("incomplete: tooltip",
                   DescribeForTray(Snapshot(CameraState::Incomplete, StatusAnswer::Ok)).tip,
                   L"Camera Tunnel (VM): the camera is not completely installed");
        Expect("incomplete: red, Reinstall and Remove offered, no Camera app",
               partly.rows[0].tone == Tone::Red && partly.hintTone == Tone::Red &&
                   partly.mainButton == MainButton::Reinstall && partly.canRemove &&
                   !partly.canOpenCamera);
        const WindowText older =
            DescribeForWindow(Snapshot(CameraState::Installed, StatusAnswer::Ok, HostState::Ready, 0), kOwn);
        ExpectText("older camera installed", older.rows[0].value, L"Installed (an older version)");
        Expect("older camera installed: Update offered, with advice",
               older.mainButton == MainButton::Update && older.hasHint && older.hintTone == Tone::Amber);
        const WindowText olderPaused = DescribeForWindow(
            Snapshot(CameraState::Installed, StatusAnswer::Ok, HostState::Paused, 0), kOwn);
        Expect("older camera, host paused: the pause advice comes first",
               olderPaused.mainButton == MainButton::Update &&
                   olderPaused.hint.find(L"paused") != std::wstring::npos);
        const WindowText newer = DescribeForWindow(
            Snapshot(CameraState::Installed, StatusAnswer::Ok, HostState::Ready, VersionNumber(1, 2, 0)), kOwn);
        Expect("newer camera installed: Reinstall, no advice",
               newer.mainButton == MainButton::Reinstall && !newer.hasHint);
        const GuestSnapshot other = Snapshot(CameraState::Installed, StatusAnswer::DifferentVersion);
        Expect("host of another version: amber",
               DescribeForWindow(other, kOwn).rows[1].tone == Tone::Amber &&
                   DescribeForTray(other).icon == Tone::Amber);
        const GuestSnapshot silent = Snapshot(CameraState::Installed, StatusAnswer::NoReply);
        Expect("host connected but silent: red",
               DescribeForWindow(silent, kOwn).rows[1].tone == Tone::Red &&
                   DescribeForTray(silent).icon == Tone::Red);
        GuestSnapshot odd = Snapshot(CameraState::Installed, StatusAnswer::Ok);
        odd.host.state = 77;  // cannot come through AskStatus, but must not break anything
        ExpectText("unknown host state reads as ready", DescribeForWindow(odd, kOwn).rows[2].value, L"Idle");
        const GuestSnapshot start;
        Expect("before the first look: nothing claimed, Install not offered blind",
               DescribeForWindow(start, kOwn).rows[0].value == L"Checking\u2026" &&
                   !DescribeForWindow(start, kOwn).hasHint &&
                   DescribeForTray(start).tip == L"Camera Tunnel (VM): checking");
        Expect("before the first look: the plain icon, no dot",
               DescribeForTray(start).icon == Tone::Grey && DescribeForWindow(start, kOwn).icon == Tone::Grey);
        // The icon numbers in guest/app/resource.h count on this order.
        Expect("the tones keep their numbers",
               static_cast<int>(Tone::Grey) == 0 && static_cast<int>(Tone::Green) == 1 &&
                   static_cast<int>(Tone::Amber) == 2 && static_cast<int>(Tone::Red) == 3 &&
                   static_cast<int>(Tone::Blue) == 4);
    }
    ExpectText("version text", VersionText(VersionNumber(1, 12, 3)), L"1.12.3");
    Expect("a path on drive C is not a network path", !OnNetworkDrive(L"C:\\Users\\Public\\x.exe"));
    Expect("a share is a network path", OnNetworkDrive(L"\\\\vmware-host\\Shared Folders\\E\\x.exe"));
    Expect("a long-form share is a network path", OnNetworkDrive(L"\\\\?\\UNC\\server\\share\\x.exe"));
    Expect("a long-form local path is not", !OnNetworkDrive(L"\\\\?\\C:\\x.exe"));
    printf("%d check(s) failed\n", g_failed);
    return g_failed == 0 ? 0 : 1;
}

std::wstring ReadString(HKEY root, const std::wstring& key, const wchar_t* name) {
    wchar_t value[1024] = {};
    DWORD size = sizeof value;
    if (RegGetValueW(root, key.c_str(), name, RRF_RT_REG_SZ, nullptr, value, &size) != ERROR_SUCCESS) {
        return L"<missing>";
    }
    return value;
}

std::vector<BYTE> ReadWhole(const std::wstring& path) {
    std::vector<BYTE> bytes;
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return bytes;
    LARGE_INTEGER size{};
    if (GetFileSizeEx(file, &size) && size.QuadPart < 64 * 1024 * 1024) {
        bytes.resize(static_cast<size_t>(size.QuadPart));
        DWORD read = 0;
        if (!ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr) ||
            read != bytes.size()) {
            bytes.clear();
        }
    }
    CloseHandle(file);
    return bytes;
}

bool WriteWhole(const std::wstring& path, const std::string& text) {
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) != 0;
    CloseHandle(file);
    return ok;
}

int CountMatching(const std::wstring& pattern) {
    int count = 0;
    WIN32_FIND_DATAW found{};
    const HANDLE find = FindFirstFileW(pattern.c_str(), &found);
    if (find == INVALID_HANDLE_VALUE) return 0;
    do {
        ++count;
    } while (FindNextFileW(find, &found));
    FindClose(find);
    return count;
}

bool Exists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

// A stand-in for the VM app's program file: this test program itself, with
// some bytes added so that two "versions" differ. It still runs.
bool MakeProgram(const std::wstring& path, const std::string& tail) {
    if (!CopyFileW(OwnExePath().c_str(), path.c_str(), FALSE)) return false;
    const HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = WriteFile(file, tail.data(), static_cast<DWORD>(tail.size()), &written, nullptr) != 0;
    CloseHandle(file);
    return ok;
}

// Runs the program at `path` for a while, so that its file is in use the way
// a running tray icon's is: it can be renamed, but not replaced or deleted.
HANDLE StartRunning(const std::wstring& path) {
    std::wstring commandLine = L"\"" + path + L"\" sleep 60000";
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(path.c_str(), commandLine.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                        nullptr, &startup, &process)) {
        return nullptr;
    }
    CloseHandle(process.hThread);
    Sleep(300);
    return process.hProcess;
}

void StopRunning(HANDLE process) {
    if (!process) return;
    TerminateProcess(process, 0);
    WaitForSingleObject(process, 5000);
    CloseHandle(process);
}

// Install, update and remove against scratch places. The parts that need
// administrator rights (services, the camera itself, folder owners) are left
// out by SetupTargets::system = false; they can only be tried in the VM.
int TestSetup(const std::wstring& scratch) {
    if (Exists(scratch)) {
        printf("the folder already exists; give one that does not\n");
        return 2;
    }
    CreateDirectoryW(scratch.c_str(), nullptr);
    RegDeleteTreeW(HKEY_CURRENT_USER, kTestKey);
    HKEY root = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kTestKey, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &root,
                        nullptr) != ERROR_SUCCESS) {
        printf("cannot create the scratch registry key\n");
        return 2;
    }
    const SetupTargets targets{scratch + L"\\Program Files\\Camera Tunnel", scratch + L"\\ProgramData\\CameraTunnel",
                               root, false};
    CreateDirectoryW((scratch + L"\\Program Files").c_str(), nullptr);
    CreateDirectoryW((scratch + L"\\ProgramData").c_str(), nullptr);
    const std::wstring source = scratch + L"\\download.exe";
    MakeProgram(source, "version one");
    const std::string dllOne = "the camera DLL, version one";
    const std::wstring exe = targets.installDir + L"\\" + kAppExeName;
    const std::wstring dll = targets.installDir + L"\\" + kCameraDllName;
    const std::wstring classKey = CameraClassKey();

    // ---- a first install ----
    Expect("install: reports success", Install(targets, source, dllOne.data(), dllOne.size()) == SetupResult::Ok);
    LogClose();
    Expect("install: the program is in place", ReadWhole(exe) == ReadWhole(source) && !ReadWhole(exe).empty());
    const std::vector<BYTE> dllBytes = ReadWhole(dll);
    Expect("install: the DLL is in place, byte for byte",
           dllBytes.size() == dllOne.size() && std::memcmp(dllBytes.data(), dllOne.data(), dllOne.size()) == 0);
    Expect("install: nothing half-copied is left", CountMatching(targets.installDir + L"\\*.new") == 0);
    ExpectText("install: class registered to the DLL", ReadString(root, classKey + L"\\InprocServer32", nullptr),
               dll.c_str());
    ExpectText("install: threading model", ReadString(root, classKey + L"\\InprocServer32", L"ThreadingModel"),
               L"Both");
    ExpectText("install: sign-in entry, quoted, with its switches", ReadString(root, kRunKey, kRunValue),
               (L"\"" + exe + L"\" --tray --signin").c_str());
    ExpectText("install: Installed apps name", ReadString(root, kUninstallKey, L"DisplayName"), L"Camera Tunnel");
    ExpectText("install: Installed apps version", ReadString(root, kUninstallKey, L"DisplayVersion"),
               L"" CAMERATUNNEL_VERSION_STRING);
    ExpectText("install: Installed apps removal command", ReadString(root, kUninstallKey, L"UninstallString"),
               (L"\"" + exe + L"\" --uninstall").c_str());
    Expect("install: log written", !ReadWhole(targets.dataDir + L"\\setup.log").empty());

    // ---- an update, with the old program file in use and an old setup tool there ----
    MakeProgram(source, "version two, longer");
    WriteWhole(targets.installDir + L"\\" + kOldSetupExeName, "old setup tool");
    const std::string dllTwo = "the camera DLL, version two";
    const HANDLE inUse = StartRunning(exe);  // as a tray icon of the old version
    Expect("update: the old program is running", inUse != nullptr);
    Expect("update: reports success", Install(targets, source, dllTwo.data(), dllTwo.size()) == SetupResult::Ok);
    LogClose();
    Expect("update: the new program is in place although the old one was in use",
           ReadWhole(exe) == ReadWhole(source));
    Expect("update: the old program was moved aside, not lost",
           CountMatching(targets.installDir + L"\\*.old-*") == 1);
    const std::vector<BYTE> dllNow = ReadWhole(dll);
    Expect("update: the new DLL is in place",
           dllNow.size() == dllTwo.size() && memcmp(dllNow.data(), dllTwo.data(), dllTwo.size()) == 0);
    Expect("update: the old setup tool is gone", !Exists(targets.installDir + L"\\" + kOldSetupExeName));
    StopRunning(inUse);
    Expect("reinstall from the installed copy: success, program left alone",
           Install(targets, exe, dllTwo.data(), dllTwo.size()) == SetupResult::Ok &&
               ReadWhole(exe) == ReadWhole(source));
    LogClose();
    Expect("reinstall: the moved-aside old program is cleaned up",
           CountMatching(targets.installDir + L"\\*.old-*") == 0);

    // ---- an install that cannot work ----
    Expect("install without a DLL inside: refused",
           Install(targets, source, nullptr, 0) == SetupResult::OwnFile);
    LogClose();
    Expect("install from a file that is not there: refused",
           Install(targets, scratch + L"\\nothing.exe", dllTwo.data(), dllTwo.size()) == SetupResult::OwnFile);
    LogClose();
    {
        // The DLL held open the way the camera service holds it: no delete, no replace.
        const HANDLE held = CreateFileW(dll.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        const ULONGLONG start = GetTickCount64();
        Expect("install with the DLL in use: fails, saying the files could not be put in place",
               Install(targets, source, dllOne.data(), dllOne.size()) == SetupResult::CopyFiles);
        LogClose();
        printf("      (waited %llu ms for the DLL)\n", GetTickCount64() - start);
        Expect("...and the DLL that is in use is untouched", ReadWhole(dll).size() == dllTwo.size());
        Expect("...and nothing half-copied is left", CountMatching(targets.installDir + L"\\*.new") == 0);
        CloseHandle(held);
    }

    // ---- removing ----
    WriteWhole(targets.dataDir + L"\\guest.log", "the camera's log");
    const HANDLE running = StartRunning(exe);
    Expect("remove: the program is running", running != nullptr);
    Expect("remove: reports success", Uninstall(targets) == SetupResult::Ok);
    Expect("remove: the class registration is gone", ReadString(root, classKey, nullptr) == L"<missing>");
    Expect("remove: the sign-in entry is gone", ReadString(root, kRunKey, kRunValue) == L"<missing>");
    Expect("remove: the Installed apps entry is gone", ReadString(root, kUninstallKey, L"DisplayName") == L"<missing>");
    Expect("remove: the DLL is gone", !Exists(dll));
    Expect("remove: the program no longer has its name (it was in use, so it was renamed)", !Exists(exe));
    Expect("remove: the logs and their folder are gone", !Exists(targets.dataDir));
    Expect("remove: the renamed program is all that is left in the folder",
           CountMatching(targets.installDir + L"\\*") == 3);  // ".", ".." and the renamed file
    StopRunning(running);
    Expect("remove again, with nothing there: still success", Uninstall(targets) == SetupResult::Ok);
    LogClose();
    Expect("install after a remove: works", Install(targets, source, dllOne.data(), dllOne.size()) == SetupResult::Ok);
    LogClose();
    Expect("...and a remove with nothing in use leaves no folder",
           Uninstall(targets) == SetupResult::Ok && !Exists(targets.installDir));

    RegCloseKey(root);
    RegDeleteTreeW(HKEY_CURRENT_USER, kTestKey);
    printf("%d check(s) failed\n", g_failed);
    return g_failed == 0 ? 0 : 1;
}

int TestEmbedded(const std::wstring& exe, const std::wstring& dll) {
    const HMODULE module =
        LoadLibraryExW(exe.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    const HRSRC found = module ? FindResourceW(module, MAKEINTRESOURCEW(IDR_CAMERA_DLL), RT_RCDATA) : nullptr;
    const HGLOBAL loaded = found ? LoadResource(module, found) : nullptr;
    const void* data = loaded ? LockResource(loaded) : nullptr;
    const DWORD size = found ? SizeofResource(module, found) : 0;
    const std::vector<BYTE> file = ReadWhole(dll);
    Expect("the program carries a DLL", data != nullptr && size != 0);
    Expect("it is the DLL that was built, byte for byte",
           data && !file.empty() && file.size() == size && std::memcmp(data, file.data(), size) == 0);
    printf("      embedded %lu bytes, file %zu bytes\n", size, file.size());
    Expect("the DLL states its version", FileVersionNumber(dll) == VersionNumber(CAMERATUNNEL_VERSION_MAJOR,
                                                                                 CAMERATUNNEL_VERSION_MINOR,
                                                                                 CAMERATUNNEL_VERSION_PATCH));
    Expect("the program states its version", FileVersionNumber(exe) == FileVersionNumber(dll));
    if (module) FreeLibrary(module);
    printf("%d check(s) failed\n", g_failed);
    return g_failed == 0 ? 0 : 1;
}

// What the VM app compares, written out: for the case where it says "Not
// complete" and the camera works.
void ShowStateDetails() {
    printf("  the DLL is expected at: %s\n", Utf8(InstalledDllPath()).c_str());
    wchar_t registered[MAX_PATH * 2] = {};
    DWORD size = sizeof registered;
    DWORD type = 0;
    const std::wstring key = CameraClassKey() + L"\\InprocServer32";
    const LSTATUS status = RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), nullptr,
                                        RRF_RT_ANY | RRF_NOEXPAND | RRF_SUBKEY_WOW6464KEY, &type,
                                        registered, &size);
    if (status == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ)) {
        registered[ARRAYSIZE(registered) - 1] = L'\0';
        printf("  the class is registered to: %s (registry type %lu)\n", Utf8(registered).c_str(), type);
    } else {
        printf("  the class's registration could not be read (error %ld, registry type %lu)\n", status, type);
    }
}

// Every camera Windows lists, by the name apps see.
void ShowCameraNames() {
    using Microsoft::WRL::ComPtr;
    ComPtr<IMFAttributes> attributes;
    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    if (FAILED(MFCreateAttributes(&attributes, 1)) ||
        FAILED(attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                                   MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID)) ||
        FAILED(MFEnumDeviceSources(attributes.Get(), &devices, &count))) {
        return;
    }
    printf("  cameras in the list: %u\n", count);
    for (UINT32 i = 0; i < count; ++i) {
        wchar_t* name = nullptr;
        UINT32 length = 0;
        wchar_t* link = nullptr;
        // The device's own address, which Windows does not translate: printed
        // to see whether it could identify the camera better than the name.
        if (SUCCEEDED(devices[i]->GetAllocatedString(
                MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &link, &length)) && link) {
            printf("    at %s\n", Utf8(link).c_str());
        }
        CoTaskMemFree(link);
        if (SUCCEEDED(devices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &length)) && name) {
            printf("    \"%s\"%s\n", Utf8(name).c_str(), IsCameraName(name) ? "  <- ours" : "");
        } else {
            printf("    (a camera with no name)\n");
        }
        CoTaskMemFree(name);
        devices[i]->Release();
    }
    CoTaskMemFree(devices);
}

// strict: with COM's strong unmarshalling policy on, as in a copy of the VM
// app that has administrator rights (PrepareDesktopStarts in launch.h), to
// see that reading the camera list still works under it.
int ShowState(bool strict) {
    if (strict) {
        const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
        const bool set = com && UseStrictUnmarshalling();
        printf("strict unmarshalling: %s\n", set ? "on" : "COULD NOT BE SET");
        if (com) CoUninitialize();
        if (!set) return 1;
    }
    const InstalledParts parts = ReadInstalledParts();
    printf("class registered to the installed DLL: %s\n", parts.registered ? "yes" : "no");
    printf("DLL in the install folder: %s (version %s)\n", parts.dllPresent ? "yes" : "no",
           Utf8(VersionText(parts.version)).c_str());
    ShowStateDetails();
    bool listed = false;
    bool known = false;
    if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
        if (SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
            known = CameraListed(listed);
            printf("Windows' camera list: %s\n", !known ? "could not be read" : listed ? "has the camera" : "read; the camera is not in it");
            ShowCameraNames();
            MFShutdown();
        }
        CoUninitialize();
    }
    if (!known) printf("Windows' camera list: could not be read\n");
    const SignInSwitch signIn = TrayAtSignIn();
    printf("tray icon at sign-in: %s\n", signIn == SignInSwitch::On ? "on" : signIn == SignInSwitch::Off ? "off" : "off in Windows");
    printf("a tray icon is running in this session: %s\n", TrayIsRunning() ? "yes" : "no");
    printf("administrator rights: %s\n", IsElevated() ? "yes" : "no");
    printf("more rights than the desktop: %s\n", RunsAboveDesktop() ? "yes" : "no");
    return known ? 0 : 1;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    const std::wstring mode = argc > 1 ? argv[1] : L"";
    if (mode == L"text") return TestText();
    if (mode == L"setup" && argc == 3) return TestSetup(argv[2]);
    if (mode == L"datafolder" && argc == 3) {
        const bool ok = PrepareDataFolder(argv[2], false);
        printf("%s\n", ok ? "prepared" : "FAILED");
        return ok ? 0 : 1;
    }
    if (mode == L"embedded" && argc == 4) return TestEmbedded(argv[2], argv[3]);
    if (mode == L"state") return ShowState(argc == 3 && std::wstring(argv[2]) == L"--strict");
    if (mode == L"adminfolder" && argc == 3) {
        const bool ok = IsAdministratorsFolder(argv[2]);
        printf("%s\n", ok ? "an administrators' folder" : "not an administrators' folder");
        return ok ? 0 : 1;
    }
    if (mode == L"samefile" && argc == 4) {
        const bool same = SameFile(argv[2], argv[3]);
        printf("%s\n", same ? "the same file" : "not the same file");
        return same ? 0 : 1;
    }
    if (mode == L"ownfile" && argc == 4) {  // <another program file> <scratch file>
        const std::wstring own = OwnExePath();
        const std::wstring aside = own + L".aside";
        int failures = 0;
        const auto check = [&failures](const char* what, bool ok) {
            printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
            if (!ok) ++failures;
        };
        const HANDLE held = HoldOwnProgramFile(own);
        check("the running program's file can be held", held != INVALID_HANDLE_VALUE);
        const bool movedWhileHeld = MoveFileExW(own.c_str(), aside.c_str(), 0) != 0;
        check("while held it cannot be renamed", !movedWhileHeld);
        if (movedWhileHeld) MoveFileExW(aside.c_str(), own.c_str(), 0);  // so the rest still means something
        const HANDLE written = CreateFileW(own.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                           nullptr, OPEN_EXISTING, 0, nullptr);
        check("...nor opened for writing", written == INVALID_HANDLE_VALUE);
        if (written != INVALID_HANDLE_VALUE) CloseHandle(written);
        check("...but it can be copied", CopyFileW(own.c_str(), argv[3], FALSE) != 0);
        DeleteFileW(argv[3]);
        const HANDLE other = HoldOwnProgramFile(argv[2]);
        check("another program's file is refused", other == INVALID_HANDLE_VALUE);
        if (other != INVALID_HANDLE_VALUE) CloseHandle(other);
        if (held != INVALID_HANDLE_VALUE) CloseHandle(held);
        // Renamed away, with another file under its name: what the check is for.
        const bool renamed = MoveFileExW(own.c_str(), aside.c_str(), 0) != 0;
        check("once let go it can be renamed", renamed);
        if (renamed) {
            const bool planted = CopyFileW(argv[2], own.c_str(), TRUE) != 0;
            const HANDLE wrong = HoldOwnProgramFile(own);
            check("a file put under the running program's name is refused",
                  planted && wrong == INVALID_HANDLE_VALUE);
            if (wrong != INVALID_HANDLE_VALUE) CloseHandle(wrong);
            if (planted) DeleteFileW(own.c_str());
            check("(the program's file is put back)", MoveFileExW(aside.c_str(), own.c_str(), 0) != 0);
        }
        printf("%d check(s) failed\n", failures);
        return failures == 0 ? 0 : 1;
    }
    if (mode == L"desktopstart" && (argc == 3 || argc == 4)) {
        const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
        const bool ok = StartFromDesktop(argv[2], argc == 4 ? argv[3] : nullptr);
        if (com) CoUninitialize();
        printf("%s\n", ok ? "asked the desktop to start it" : "FAILED");
        return ok ? 0 : 1;
    }
    if (mode == L"strictstart" && (argc == 3 || argc == 4)) {
        // What a copy of the VM app with administrator rights does after an
        // install: the camera work in a COM apartment of its own kind first,
        // then a new apartment, the strong unmarshalling policy, and only
        // then the desktop is asked to start something.
        bool listed = false;
        if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
            if (SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
                CameraListed(listed);
                MFShutdown();
            }
            CoUninitialize();
        }
        const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
        const bool strict = com && UseStrictUnmarshalling();
        printf("strict unmarshalling: %s\n", strict ? "on" : "COULD NOT BE SET");
        const bool ok = strict && StartFromDesktop(argv[2], argc == 4 ? argv[3] : nullptr);
        if (com) CoUninitialize();
        printf("%s\n", ok ? "asked the desktop to start it" : "FAILED");
        return ok ? 0 : 1;
    }
    if (mode == L"sleep" && argc == 3) {  // used by the setup test: a program that is running
        Sleep(static_cast<DWORD>(_wtoi(argv[2])));
        return 0;
    }
    printf("usage: guest-app-test text | setup <folder> | datafolder <folder> | embedded <exe> <dll> |\n"
           "       state [--strict] | ownfile <another program file> <scratch file> |\n"
           "       desktopstart <exe> [switches] | strictstart <exe> [switches] |\n"
           "       adminfolder <folder> | samefile <path> <path>\n");
    return 2;
}
