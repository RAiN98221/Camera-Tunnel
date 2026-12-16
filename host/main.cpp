// Camera Tunnel host program.
//
//   cameratunnel-host.exe                 run hidden, serve the camera to the VM
//   cameratunnel-host.exe --console       same, with log output in a console
//   cameratunnel-host.exe --selftest      capture for 3 s, report, save one frame
//   cameratunnel-host.exe --selftest WxH  same, producing that size (default 1920x1080)
//   cameratunnel-host.exe --stop          ask the running instance to exit
//   cameratunnel-host.exe --install       copy to the user's Programs folder,
//                                         start at logon, and start now
//   cameratunnel-host.exe --uninstall     undo --install
//   --camera "name"                       use another DirectShow camera
#include "common/log.h"
#include "common/protocol.h"
#include "common/vmci_socket.h"
#include "host/capture.h"
#include "host/convert.h"
#include "host/server.h"

#include <shlobj.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

using namespace cameratunnel;

namespace {

const wchar_t kDefaultCamera[] = L"Camera (NVIDIA Broadcast)";
const wchar_t kInstanceMutex[] = L"Local\\CameraTunnelHost";
const wchar_t kStopEvent[] = L"Local\\CameraTunnelHostStop";
const wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t kRunValue[] = L"Camera Tunnel Host";
const wchar_t kExeName[] = L"cameratunnel-host.exe";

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

    Log("selftest: opening \"%ls\" for %ux%u at %u fps", camera.c_str(), width, height, kFps);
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
        Log("selftest: last frame saved to %ls", path.c_str());
    } else {
        Log("selftest: could not write %ls", path.c_str());
    }
    return 0;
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

// %LOCALAPPDATA%\Programs\Camera Tunnel: per-user, so no administrator rights.
std::wstring InstallDir() {
    std::wstring dir;
    PWSTR base = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_UserProgramFiles, KF_FLAG_CREATE, nullptr, &base))) {
        dir = std::wstring(base) + L"\\Camera Tunnel";
    }
    CoTaskMemFree(base);
    return dir;
}

std::wstring OwnPath() {
    wchar_t path[MAX_PATH] = L"";
    GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    return path;
}

// Autostart uses the per-user Run key: it needs no administrator rights and
// shows up under Startup apps in Task Manager, where it can be switched off.
int Install() {
    const std::wstring dir = InstallDir();
    if (dir.empty()) {
        Log("install: FAILED, cannot find the user's Programs folder");
        return 1;
    }
    const std::wstring target = dir + L"\\" + kExeName;
    const std::wstring self = OwnPath();
    if (!StopRunningInstance()) {
        Log("install: FAILED, the running copy did not stop");
        return 1;
    }
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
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
            Log("install: FAILED, cannot copy to %ls (error %lu)", target.c_str(), error);
            return 1;
        }
    }

    const std::wstring command = L"\"" + target + L"\"";
    HKEY key = nullptr;
    LSTATUS status = RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE,
                                     nullptr, &key, nullptr);
    if (status == ERROR_SUCCESS) {
        status = RegSetValueExW(key, kRunValue, 0, REG_SZ,
                                reinterpret_cast<const BYTE*>(command.c_str()),
                                static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(key);
    }
    if (status != ERROR_SUCCESS) {
        Log("install: FAILED, cannot set the logon entry (error %ld)", status);
        return 1;
    }

    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION process{};
    std::wstring commandLine = command;
    if (!CreateProcessW(target.c_str(), commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        dir.c_str(), &startup, &process)) {
        Log("install: copied and set to start at logon, but starting it now FAILED (error %lu)",
            GetLastError());
        return 1;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    Log("install: OK. Installed to %ls; it starts at logon and is running now", target.c_str());
    return 0;
}

int Uninstall() {
    const std::wstring dir = InstallDir();
    const std::wstring target = dir + L"\\" + kExeName;
    const bool stopped = StopRunningInstance();
    const LSTATUS status = RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue);
    const bool entryGone = status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND;
    bool fileGone = true;
    if (_wcsicmp(OwnPath().c_str(), target.c_str()) == 0) {
        fileGone = false;  // a program cannot delete its own file while running
    } else if (!DeleteFileW(target.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND) {
        fileGone = false;
    } else {
        RemoveDirectoryW(dir.c_str());
    }
    Log("uninstall: running copy %s; logon entry %s; installed file %s",
        stopped ? "stopped" : "DID NOT STOP", entryGone ? "removed" : "NOT removed",
        fileGone ? "removed" : "left in place (delete it by hand)");
    return stopped && entryGone ? 0 : 1;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    bool console = false;
    bool selfTest = false;
    bool stop = false;
    bool install = false;
    bool uninstall = false;
    std::wstring camera = kDefaultCamera;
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
                if (w < 2 || h < 2 || w % 2 != 0 || h % 2 != 0 || w > 3840 || h > 2160) {
                    return 2;  // same limits as a request from the VM
                }
                testWidth = w;
                testHeight = h;
            }
        }
        else if (arg == L"--stop") stop = true;
        else if (arg == L"--install") install = true;
        else if (arg == L"--uninstall") uninstall = true;
        else if (arg == L"--camera" && i + 1 < __argc) camera = __wargv[++i];
    }

    if (stop) {
        const HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, kStopEvent);
        if (!event) return 1;  // not running
        SetEvent(event);
        CloseHandle(event);
        return 0;
    }

    LogOpen(DataDir() + L"\\host.log", console || selfTest || install || uninstall);
    if (selfTest) return SelfTest(camera, testWidth, testHeight);
    if (install) return Install();
    if (uninstall) return Uninstall();

    const HANDLE instance = CreateMutexW(nullptr, TRUE, kInstanceMutex);
    if (!instance || GetLastError() == ERROR_ALREADY_EXISTS) {
        Log("already running; this copy exits");
        return 0;
    }
    const HANDLE stopEvent = CreateEventW(nullptr, TRUE, FALSE, kStopEvent);

    WinsockSession winsock;
    if (!winsock.ok()) {
        Log("WSAStartup failed");
        return 1;
    }
    Log("Camera Tunnel host started (protocol %u)", kProtocolVersion);
    Server server(camera);
    if (!server.Start()) return 1;

    WaitForSingleObject(stopEvent, INFINITE);
    server.Stop();
    Log("Camera Tunnel host stopped");
    return 0;
}
