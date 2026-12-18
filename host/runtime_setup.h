// "Install" in the "Runtimes for the panel" dialog: gets the panel's missing
// Microsoft runtimes from Microsoft and installs them.
//
// The only place in Camera Tunnel that uses the internet, and only when the
// user presses Install there (signed off on 2026-12-18). The camera picture has
// nothing to do with it. The rules:
//   - Two fixed https addresses (host/runtimes.h); nothing read from anywhere
//     becomes part of an address, a path or a command line.
//   - Both files are downloaded and checked before either is started. A file
//     is started only if Windows finds its signature good, the signature leads
//     to Microsoft's own root certificate and the signer is Microsoft
//     Corporation. (The root alone is not enough: Microsoft also runs a signing
//     service for other companies.)
//   - The .NET installer is started with administrator rights from a folder that
//     the user's other programs can write to (no other account can). So a file is opened so that
//     nobody can change, replace or delete it before it is checked, and stays
//     open until its installer has ended, however long that takes. It is
//     checked and started by where Windows says the open file really is, and
//     only if that is the folder made for it: the path it was saved under could
//     lead elsewhere a moment later.
//   - .NET needs the administrator prompt, which Windows shows. The Windows App
//     Runtime is started with the user's ordinary rights and then installs for
//     this account.
//   - The files are deleted afterwards, whatever happened.
#pragma once

#include "host/setup_text.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

namespace cameratunnel {

class RuntimeSetup {
public:
    RuntimeSetup();
    ~RuntimeSetup();  // cancels a download and waits for the thread
    RuntimeSetup(const RuntimeSetup&) = delete;
    RuntimeSetup& operator=(const RuntimeSetup&) = delete;

    // Starts getting what is missing, on a thread of its own. `owner` (a HWND)
    // is the window the administrator prompt belongs to. With `checkOnly` the
    // files are downloaded and checked but not started (tests, and whenever
    // --pretend-runtimes is on).
    void Start(bool dotNet, bool appRuntime, void* owner, bool checkOnly);
    // Stops a download: true if it did. False if none is under way, above all
    // once the administrator prompt is up or an installer runs.
    bool Cancel();
    RuntimesProgress Progress();

private:
    void Run(bool dotNet, bool appRuntime, void* owner, bool checkOnly);
    // None if the file is there, or if the user cancelled.
    RuntimesProgress::Result Download(int which, const std::wstring& path);
    void* Hold(int which, const std::wstring& path);
    void SetStep(RuntimesProgress::Step step);

    std::thread thread_;
    std::mutex mutex_;  // progress_
    RuntimesProgress progress_;
    void* cancel_ = nullptr;  // event: set while cancelled_, ends the thread's waits
    std::atomic<bool> cancelled_{false};
};

// Whether an open file is signed by Microsoft, as described above. `path` is
// the file's path (Windows wants it as well); `why` says what was wrong.
bool IsSignedByMicrosoft(void* file, const std::wstring& path, std::string* why);

}  // namespace cameratunnel
