// Camera Tunnel host program.
//
//   cameratunnel-host.exe                 serve the camera to the VM, with an icon
//                                         next to the clock
//   cameratunnel-host.exe --console       same, with log output in a console
//   cameratunnel-host.exe --selftest      capture for 3 s, report, save one frame
//   cameratunnel-host.exe --selftest WxH  same, producing that size (default 1920x1080)
//   cameratunnel-host.exe --stop          ask the running instance to exit
//   cameratunnel-host.exe --install       copy to the user's Programs folder,
//                                         start at logon, and start now
//   cameratunnel-host.exe --uninstall     undo --install
//   --camera "name"                       use another DirectShow camera for this
//                                         run, instead of the one chosen in the panel
#include "common/desktop_rights.h"
#include "common/log.h"
#include "common/protocol.h"
#include "common/version.h"
#include "common/vmci_socket.h"
#include "host/capture.h"
#include "host/control.h"
#include "host/convert.h"
#include "host/engine.h"
#include "host/settings.h"
#include "host/tray.h"

#include <shlobj.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace cameratunnel;

namespace {

const wchar_t kInstanceMutex[] = L"Local\\CameraTunnelHost";
const wchar_t kStopEvent[] = L"Local\\CameraTunnelHostStop";

// %LOCALAPPDATA%\CameraTunnel, created if missing: the log and self-test image.
std::wstring DataDir() {
    std::wstring dir = L".";
    PWSTR base = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &base))) {
        dir = std::wstring(base) + L"\\CameraTunnel";
        CreateDirectoryW(dir.c_str(), nullptr);
    }
    CoTaskMemFree(base);
    return dir;
}

bool WriteBmp(const std::wstring& path, const std::vector<uint8_t>& pixels, int width,
              int height, bool bottomUp) {
    BITMAPFILEHEADER file{};
    BITMAPINFOHEADER info{};
    file.bfType = 0x4D42;  // "BM"
    file.bfOffBits = sizeof file + sizeof info;
    file.bfSize = file.bfOffBits + static_cast<DWORD>(pixels.size());
    info.biSize = sizeof info;
    info.biWidth = width;
    info.biHeight = bottomUp ? height : -height;
    info.biPlanes = 1;
    info.biBitCount = 32;
    info.biCompression = BI_RGB;

    FILE* out = nullptr;
    if (_wfopen_s(&out, path.c_str(), L"wb") != 0 || !out) return false;
    const bool ok = fwrite(&file, sizeof file, 1, out) == 1 &&
                    fwrite(&info, sizeof info, 1, out) == 1 &&
                    fwrite(pixels.data(), 1, pixels.size(), out) == pixels.size();
    fclose(out);
    return ok;
}

// NV12 back to top-down BGRX, so the self-test image shows exactly what the VM
// would receive, colour conversion included.
std::vector<uint8_t> Nv12ToBgrx(const std::vector<uint8_t>& nv12, int width, int height) {
    const auto clamp = [](int v) { return static_cast<uint8_t>(v < 0 ? 0 : v > 255 ? 255 : v); };
    std::vector<uint8_t> out(static_cast<size_t>(width) * height * 4);
    const uint8_t* uvPlane = nv12.data() + static_cast<size_t>(width) * height;
    for (int y = 0; y < height; ++y) {
        const uint8_t* lumaRow = nv12.data() + static_cast<size_t>(y) * width;
        const uint8_t* uvRow = uvPlane + static_cast<size_t>(y / 2) * width;
        uint8_t* p = out.data() + static_cast<size_t>(y) * width * 4;
        for (int x = 0; x < width; ++x) {
            const int c = 298 * (lumaRow[x] - 16);
            const int u = uvRow[x / 2 * 2] - 128;
            const int v = uvRow[x / 2 * 2 + 1] - 128;
            p[0] = clamp((c + 516 * u + 128) >> 8);
            p[1] = clamp((c - 100 * u - 208 * v + 128) >> 8);
            p[2] = clamp((c + 409 * v + 128) >> 8);
            p[3] = 255;
            p += 4;
        }
    }
    return out;
}

// Captures for three seconds without the VM, producing the size a VM app
// would ask for: proves the camera opens, times the scaling and colour
// conversion, and saves the last frame as the VM would receive it.
int SelfTest(const std::wstring& camera, uint32_t width, uint32_t height) {
    using Clock = std::chrono::steady_clock;
    constexpr uint32_t kFps = 30;

    ComApartment com;
    std::mutex mutex;
    FrameScaler scaler;
    std::vector<uint8_t> nv12(Nv12Bytes(width, height));
    uint64_t frames = 0;
    double convertSeconds = 0;
    Clock::time_point first, last;
    std::vector<double> gapsMs;  // time from one frame to the next

    Log("selftest: opening \"%s\" for %ux%u at %u fps", Utf8(camera).c_str(), width, height, kFps);
    Capture capture;
    const Status status = capture.Start(camera, width, height, kFps, [&](const RawFrame& raw) {
        std::lock_guard<std::mutex> lock(mutex);
        const auto before = Clock::now();
        scaler.Convert(raw.data, raw.stride, raw.bottomUp, raw.width, raw.height,
                       static_cast<int>(width), static_cast<int>(height), nv12.data());
        const auto after = Clock::now();
        if (frames == 0) first = before;
        else gapsMs.push_back(std::chrono::duration<double, std::milli>(before - last).count());
        last = before;
        ++frames;
        convertSeconds += std::chrono::duration<double>(after - before).count();
    });
    if (status != Status::Ok) {
        Log("selftest: FAILED, the camera did not start (status %u)",
            static_cast<unsigned>(status));
        return 1;
    }
    const int cameraWidth = capture.width();
    const int cameraHeight = capture.height();
    Sleep(3000);
    capture.Stop();

    if (frames < 2) {
        Log("selftest: FAILED, the camera opened but delivered %llu frames in 3 s",
            static_cast<unsigned long long>(frames));
        return 1;
    }
    const double seconds = std::chrono::duration<double>(last - first).count();
    uint64_t lumaSum = 0;
    for (size_t i = 0; i < static_cast<size_t>(width) * height; ++i) lumaSum += nv12[i];
    std::sort(gapsMs.begin(), gapsMs.end());
    Log("selftest: camera delivers %dx%d, output %ux%u; %llu frames, %.1f fps "
        "(%.1f to %.1f ms between frames, median %.1f), "
        "%.2f ms per frame to scale and convert, average brightness %.0f "
        "(16 = black, 235 = white)",
        cameraWidth, cameraHeight, width, height, static_cast<unsigned long long>(frames),
        (frames - 1) / seconds, gapsMs.front(), gapsMs.back(), gapsMs[gapsMs.size() / 2],
        convertSeconds / frames * 1000.0,
        static_cast<double>(lumaSum) / (static_cast<double>(width) * height));

    const std::wstring path = DataDir() + L"\\selftest-" + std::to_wstring(width) + L"x" +
                              std::to_wstring(height) + L".bmp";
    if (WriteBmp(path, Nv12ToBgrx(nv12, static_cast<int>(width), static_cast<int>(height)),
                 static_cast<int>(width), static_cast<int>(height), false)) {
        Log("selftest: last frame saved to %s", PathForLog(path).c_str());
    } else {
        Log("selftest: could not write %s", PathForLog(path).c_str());
    }
    return 0;
}

// The event that --stop, --install and --uninstall set to end the running
// copy. A name in the session's namespace can be made first by any program of
// that session, which could then end this one whenever it liked, so an event
// that already exists is not used. (The copy that just stopped may still have
// it for a moment; hence the few tries.) Without the name this copy still
// runs, and ends from its menu; only --stop cannot reach it.
HANDLE CreateStopEvent() {
    for (int attempt = 0; attempt < 10; ++attempt) {
        const HANDLE event = CreateEventW(nullptr, TRUE, FALSE, kStopEvent);
        if (event && GetLastError() != ERROR_ALREADY_EXISTS) return event;
        if (event) CloseHandle(event);
        Sleep(100);
    }
    Log("another program holds the name of the stop event; this copy can be ended from its "
        "menu, but not with --stop, and --install cannot replace it while it runs");
    return CreateEventW(nullptr, TRUE, FALSE, nullptr);
}

// Asks a running copy to exit and waits for it. True if none is left running.
bool StopRunningInstance() {
    const HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, kStopEvent);
    if (event) {
        SetEvent(event);
        CloseHandle(event);
    }
    for (int i = 0; i < 100; ++i) {
        const HANDLE mutex = OpenMutexW(SYNCHRONIZE, FALSE, kInstanceMutex);
        if (!mutex) return true;
        CloseHandle(mutex);
        Sleep(100);
    }
    return false;
}

std::wstring FolderOf(const std::wstring& file) {
    const size_t slash = file.find_last_of(L'\\');
    return slash == std::wstring::npos ? std::wstring() : file.substr(0, slash);
}

bool Exists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

constexpr int kMaxTreeDepth = 8;  // the panel folder is flat; this only bounds the walk

// Deletes a folder and everything in it. A link to another folder is removed
// as a link; what it points to is never entered. True if nothing is left.
bool DeleteTree(const std::wstring& dir, int depth = 0) {
    const DWORD attributes = GetFileAttributesW(dir.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) return true;  // nothing there
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) return DeleteFileW(dir.c_str()) != 0;
    if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0 && depth < kMaxTreeDepth) {
        WIN32_FIND_DATAW found;
        const HANDLE find = FindFirstFileW((dir + L"\\*").c_str(), &found);
        if (find != INVALID_HANDLE_VALUE) {
            do {
                const std::wstring name = found.cFileName;
                if (name == L"." || name == L"..") continue;
                const std::wstring path = dir + L"\\" + name;
                if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                    DeleteTree(path, depth + 1);
                } else {
                    if (found.dwFileAttributes & FILE_ATTRIBUTE_READONLY) {
                        SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
                    }
                    DeleteFileW(path.c_str());
                }
            } while (FindNextFileW(find, &found));
            FindClose(find);
        }
    }
    return RemoveDirectoryW(dir.c_str()) != 0;  // fails if anything could not be deleted
}

// Copies the files and folders in `from` into `to`, except the top-level file
// named by `skip`. Links are not followed. False, with `failed` set to the
// path, at the first thing that cannot be copied.
bool CopyTree(const std::wstring& from, const std::wstring& to, const wchar_t* skip,
              std::wstring& failed, int depth = 0) {
    if (!CreateDirectoryW(to.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        failed = to;
        return false;
    }
    WIN32_FIND_DATAW found;
    const HANDLE find = FindFirstFileW((from + L"\\*").c_str(), &found);
    if (find == INVALID_HANDLE_VALUE) {
        failed = from;
        return false;
    }
    bool ok = true;
    do {
        const std::wstring name = found.cFileName;
        if (name == L"." || name == L"..") continue;
        if (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        if (skip && _wcsicmp(name.c_str(), skip) == 0) continue;
        const std::wstring source = from + L"\\" + name;
        const std::wstring target = to + L"\\" + name;
        if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            ok = depth < kMaxTreeDepth && CopyTree(source, target, nullptr, failed, depth + 1);
            if (!ok && failed.empty()) failed = source;
        } else if (!CopyFileW(source.c_str(), target.c_str(), FALSE)) {
            failed = target;
            ok = false;
        }
    } while (ok && FindNextFileW(find, &found));
    FindClose(find);
    return ok;
}

enum class PanelRemoval { Gone, InUse, Incomplete };

// Removes an installed panel folder. The panel's program file goes first: it
// cannot be deleted while a panel is open, and in that case nothing else is
// touched, so an open panel is never left with half its files. `error` is the
// Windows error when the program file is in use.
PanelRemoval RemovePanel(const std::wstring& panelDir, DWORD& error) {
    // If the folder is a link to somewhere else, only the link goes; nothing
    // is deleted through it.
    const DWORD attributes = GetFileAttributesW(panelDir.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        return DeleteTree(panelDir) ? PanelRemoval::Gone : PanelRemoval::Incomplete;
    }
    const std::wstring exe = panelDir + L"\\" + kPanelExe;
    bool exeGone = false;
    for (int attempt = 0; attempt < 30 && !exeGone; ++attempt) {  // an open panel closes by itself
        exeGone = DeleteFileW(exe.c_str()) != 0;
        if (exeGone) break;
        error = GetLastError();
        exeGone = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
        if (!exeGone) Sleep(100);
    }
    if (!exeGone) return PanelRemoval::InUse;
    return DeleteTree(panelDir) ? PanelRemoval::Gone : PanelRemoval::Incomplete;
}

// Makes the installed panel the same as the one beside this program: replaced
// if this build has one, removed if it has not, so the panel and the host
// program are always from the same build. The host program works without the
// panel (the icon's menu does everything), so a failure here is reported but
// does not stop the install.
bool InstallPanel(const std::wstring& fromDir, const std::wstring& toDir) {
    const std::wstring from = fromDir + L"\\" + kPanelFolder;
    const std::wstring to = toDir + L"\\" + kPanelFolder;
    const std::wstring toExe = to + L"\\" + kPanelExe;

    // The program file comes back last, so a half-copied folder never has a
    // program file in it to start.
    DWORD error = 0;
    switch (RemovePanel(to, error)) {
        case PanelRemoval::Gone:
            break;
        case PanelRemoval::InUse:
            Log("install: the panel was NOT replaced; its program file is in use (error %lu). "
                "Close the panel and run --install again",
                error);
            return false;
        case PanelRemoval::Incomplete:
            Log("install: the old panel could not be removed completely from %s",
                PathForLog(to).c_str());
            return false;
    }
    if (!Exists(from + L"\\" + kPanelExe)) {
        Log("install: this build has no panel (run scripts\\build-panel.cmd to build it); "
            "the icon's menu still does everything");
        return true;
    }
    std::wstring failed;
    if (!CopyTree(from, to, kPanelExe, failed) ||
        !CopyFileW((from + L"\\" + kPanelExe).c_str(), toExe.c_str(), FALSE)) {
        error = GetLastError();
        if (failed.empty()) failed = toExe;
        Log("install: the panel could not be copied (%s, error %lu)", PathForLog(failed).c_str(),
            error);
        DeleteFileW(toExe.c_str());
        return false;
    }
    return true;
}

int Install() {
    const std::wstring dir = InstallDir();
    if (dir.empty()) {
        Log("install: FAILED, cannot find the user's Programs folder");
        return 1;
    }
    const std::wstring target = InstalledExePath();
    const std::wstring self = OwnExePath();
    if (self.empty()) {
        Log("install: FAILED, cannot find this program's own file");
        return 1;
    }
    if (!StopRunningInstance()) {
        Log("install: FAILED, the running copy did not stop");
        return 1;
    }
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    bool panelOk = true;
    if (_wcsicmp(self.c_str(), target.c_str()) != 0) {
        // The copy that just stopped keeps its file locked for a moment after
        // its mutex is gone, so a sharing violation is retried for a few seconds.
        bool copied = false;
        DWORD error = 0;
        for (int attempt = 0; attempt < 50 && !copied; ++attempt) {
            copied = CopyFileW(self.c_str(), target.c_str(), FALSE) != 0;
            if (copied) break;
            error = GetLastError();
            if (error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED) break;
            Sleep(100);
        }
        if (!copied) {
            Log("install: FAILED, cannot copy to %s (error %lu)", PathForLog(target).c_str(), error);
            return 1;
        }
        panelOk = InstallPanel(FolderOf(self), dir);
    }

    // Only the entry: if the user switched it off under Startup apps, it stays
    // off. And no entry at all if they switched it off in the panel, which
    // removes it: an update must not switch it on again behind their back.
    const bool atSignIn = AutostartWanted();
    if (atSignIn && !WriteAutostartEntry(target)) {
        Log("install: FAILED, cannot set the logon entry");
        return 1;
    }

    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION process{};
    std::wstring commandLine = L"\"" + target + L"\"";
    if (!CreateProcessW(target.c_str(), commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        dir.c_str(), &startup, &process)) {
        Log("install: copied, but starting it now FAILED (error %lu)", GetLastError());
        return 1;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    if (!panelOk) {
        Log("install: the host program is installed to %s and running, but the panel is not "
            "(see above)",
            PathForLog(target).c_str());
        return 1;
    }
    Log("install: OK. Installed to %s; it is running now and %s", PathForLog(target).c_str(),
        atSignIn ? "starts at logon"
                 : "does not start at logon (switched off in the panel; switch it on there)");
    return 0;
}

int Uninstall() {
    const std::wstring dir = InstallDir();
    const std::wstring target = InstalledExePath();
    const bool stopped = StopRunningInstance();
    const bool entryGone = SetAutostart(false, L"");
    DeleteSettings();
    DWORD panelError = 0;
    const bool panelGone =
        dir.empty() || RemovePanel(dir + L"\\" + kPanelFolder, panelError) == PanelRemoval::Gone;
    bool fileGone = true;
    if (_wcsicmp(OwnExePath().c_str(), target.c_str()) == 0) {
        fileGone = false;  // a program cannot delete its own file while running
    } else if (!DeleteFileW(target.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND &&
               GetLastError() != ERROR_PATH_NOT_FOUND) {
        fileGone = false;
    } else {
        RemoveDirectoryW(dir.c_str());
    }
    Log("uninstall: running copy %s; logon entry %s; installed file %s; panel %s",
        stopped ? "stopped" : "DID NOT STOP", entryGone ? "removed" : "NOT removed",
        fileGone ? "removed" : "left in place (delete it by hand)",
        panelGone ? "removed" : "left in place (close it, then delete its folder by hand)");
    return stopped && entryGone ? 0 : 1;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE module, HINSTANCE, PWSTR, int) {
    bool console = false;
    bool selfTest = false;
    bool stop = false;
    bool install = false;
    bool uninstall = false;
    std::wstring camera;  // empty: the camera chosen in the panel
    uint32_t testWidth = 1920;
    uint32_t testHeight = 1080;
    for (int i = 1; i < __argc; ++i) {
        const std::wstring arg = __wargv[i];
        if (arg == L"--console") console = true;
        else if (arg == L"--selftest") {
            selfTest = true;
            unsigned w = 0, h = 0;
            if (i + 1 < __argc && swscanf_s(__wargv[i + 1], L"%ux%u", &w, &h) == 2) {
                ++i;
                if (!IsVideoSize(w, h)) return 2;  // the sizes a request from the VM can have
                testWidth = w;
                testHeight = h;
            }
        }
        else if (arg == L"--stop") stop = true;
        else if (arg == L"--install") install = true;
        else if (arg == L"--uninstall") uninstall = true;
        else if (arg == L"--camera" && i + 1 < __argc) camera = __wargv[++i];
    }

    // Before anything is opened, written or signalled. This program belongs to
    // one account and needs no more than that account's ordinary rights. With
    // more ("Run as administrator", an administrator prompt) it would write
    // its log and settings to places the user's other programs control, the
    // panel and the log viewer it starts would get those rights too, and the
    // taskbar could not talk to its icon. So it does not run that way at all.
    if (RunsAboveDesktop()) {
        MessageBoxW(nullptr,
                    L"Camera Tunnel was started with administrator rights (“Run as "
                    L"administrator”, or from an administrator prompt).\n\n"
                    L"It does not need them and does not run with them. Start it again the "
                    L"ordinary way; that goes for --install and --uninstall too.",
                    L"Camera Tunnel", MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
        return 5;
    }

    if (stop) {
        const HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, kStopEvent);
        if (!event) return 1;  // not running
        SetEvent(event);
        CloseHandle(event);
        return 0;
    }

    const std::wstring logPath = DataDir() + L"\\host.log";
    LogOpen(logPath, console || selfTest || install || uninstall);
    if (selfTest) {
        return SelfTest(IsValidCameraName(camera) ? camera : LoadSettings().camera, testWidth,
                        testHeight);
    }
    if (install) return Install();
    if (uninstall) return Uninstall();

    const HANDLE instance = CreateMutexW(nullptr, TRUE, kInstanceMutex);
    if (!instance || GetLastError() == ERROR_ALREADY_EXISTS) {
        Log("already running; this copy exits");
        return 0;
    }
    const HANDLE stopEvent = CreateStopEvent();
    if (!stopEvent) {
        Log("cannot create the stop event (error %lu)", GetLastError());
        return 1;
    }

    WinsockSession winsock;
    if (!winsock.ok()) {
        Log("WSAStartup failed");
        return 1;
    }
    Log("Camera Tunnel host %s started (protocol %u)", CAMERATUNNEL_VERSION_STRING,
        kProtocolVersion);
    Engine engine(stopEvent);
    if (!engine.Start(camera)) return 1;
    ControlPipe control(engine);
    control.Start();  // never fatal: without the pipe only the panel does not work

    {
        Tray tray(engine, module, logPath, stopEvent);
        tray.Create();  // not fatal: without it the program still serves the VM
        tray.Run();     // until Quit, --stop or the panel's quit command
    }

    // Stopping waits for the camera to close. A camera driver that has stopped
    // answering must not leave a program behind that has no icon and cannot be
    // stopped, so after a few seconds the process ends regardless; Windows then
    // releases the camera.
    std::thread([] {
        Sleep(5000);
        Log("the camera did not close in time; ending the program anyway");
        TerminateProcess(GetCurrentProcess(), 1);
    }).detach();
    control.Stop();
    engine.Stop();
    Log("Camera Tunnel host stopped");
    return 0;
}
