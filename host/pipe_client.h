// Asks a running host program for its state over the control pipe
// (host/control.h), as the panel does: for the setup window, the Start menu
// start and tools/host-test.
//
// The pipe's name can be taken by any program of the signed-in user, so the
// client checks before it sends anything that the pipe belongs to that user,
// opens it at impersonation level Identification (the other end learns who
// asks, and cannot act as them), bounds every wait and every read, and only
// shows what comes back: nothing in the answer is used as a path, a size of
// anything allocated, or a command. Whether the program at the other end is
// the installed one is decided from Windows (which process serves the pipe,
// and that process's file), never from the answer.
#pragma once

#include <cstdint>
#include <string>

namespace cameratunnel {

struct HostReport {
    bool answered = false;  // a program answered "get" in the pipe's format
    // The process serving the pipe runs the installed program file
    // (%LOCALAPPDATA%\Programs\Camera Tunnel\cameratunnel-host.exe).
    bool installedCopy = false;
    enum class State { Idle, Live, Paused, Problem } state = State::Idle;
    bool recent = false;  // live, but the stream has just ended and the camera is closed
    bool paused = false;
    uint32_t width = 0, height = 0;  // what the VM gets while live
    uint32_t fpsTimes10 = 0;
    bool autostart = false;
};

// Sends "get" and reads the answer. Gives up after about `timeoutMs`.
HostReport AskHost(unsigned long timeoutMs = 2000);

// The parsing alone, for tests: the reply text, up to the empty line.
bool ParseHostReply(const std::string& reply, HostReport* report);

}  // namespace cameratunnel
