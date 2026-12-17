// The control pipe: how the panel (CameraTunnel.Panel.exe) reads the status
// and changes settings in the running host program.
//
// Named pipe \\.\pipe\CameraTunnelHost, open to the signed-in user only (and
// not to that user's low-integrity, sandboxed programs) and never to another
// machine. One exchange per connection, in UTF-8:
//
//   client -> host   one command line ending in "\n", at most 512 bytes
//   host -> client   "key=value\n" lines, then an empty line
//
// The client closes after reading the empty line. Commands:
//
//   get              the status and settings
//   cameras          the same, plus the cameras on this machine
//   pause 0|1        resume or pause
//   camera <name>    send that camera; the name must be one that "cameras" lists
//   notify 0|1       notifications off or on
//   autostart 0|1    start at sign-in off or on
//   quit             stop the host program
//
// Every reply starts with "ok=1" or "error=<reason>", followed by the status
// as it is after the command. In it, "recent=1" beside "state=live" means the
// stream has just ended: the camera is closed, and the state stays live for a
// few seconds more so that a short use of the camera cannot go unseen.
#pragma once

#include <winsock2.h>  // before windows.h, as everywhere that sockets are in reach
#include <windows.h>

#include <string>
#include <thread>

namespace cameratunnel {

class Engine;

class ControlPipe {
public:
    explicit ControlPipe(Engine& engine);
    ~ControlPipe();
    ControlPipe(const ControlPipe&) = delete;
    ControlPipe& operator=(const ControlPipe&) = delete;

    // Starts the pipe's thread. If the pipe cannot be created, for example
    // because another program already holds the name, the thread says so once
    // and tries again every few seconds. The host program works without the
    // pipe; only the panel does not. False if not even the thread could start.
    bool Start();
    void Stop();

private:
    void Run();
    bool Finish(OVERLAPPED& operation, DWORD timeoutMs, DWORD* bytes);
    bool ReadCommand(OVERLAPPED& operation, std::string* line);
    void WaitForClientToClose(OVERLAPPED& operation);
    std::string Handle(const std::string& line, bool* quit);
    std::string Reply(const char* error, bool withCameras);

    Engine& engine_;
    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    HANDLE stop_ = nullptr;     // manual-reset: set by Stop()
    HANDLE ioDone_ = nullptr;   // manual-reset: the pending pipe operation finished
    std::thread thread_;
};

}  // namespace cameratunnel
