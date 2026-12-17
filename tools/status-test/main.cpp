// Test of the status channel, run inside the VM (the host cannot reach its
// own VMCI listener). Developer tool; the VM app does the same exchange.
//
//   status-test            ask the host program for its status and print it
//   status-test watch      the same once a second until Ctrl+C
//   status-test all        the question above, then three things a broken or
//                          hostile VM might do, to see the host cope:
//                            - connect and say nothing
//                            - send eight bytes that are not a question
//                            - ask with another version number
//   status-test stall [N]  plays a VM that asks for the video stream and then
//                          stops reading it for N seconds (15 if not given),
//                          to see the host end that connection by itself and
//                          close the camera. Turns the camera on for a moment.
//                          Close every app that uses the camera in the VM
//                          first: the camera's own connection would replace
//                          this one, and the test would show nothing
//   status-test hold N     on the host, before the host program starts: keeps
//                          the status port taken for N seconds, to see the host
//                          program take it once it is free
//   status-test selftest   no VM and no host program needed: runs both ends of
//                          the exchange over a pair of local sockets (the same
//                          socket calls, a different address family) and
//                          checks every case, good and bad; then checks what
//                          the host program reports as a stream comes and
//                          goes (takes about 15 seconds)
//
// Everything printed also goes to status-test.log in the current folder.
#include "common/log.h"
#include "common/protocol.h"
#include "common/status_query.h"
#include "common/vmci_socket.h"
#include "host/status.h"
#include "host/vmstatus.h"

#include <afunix.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <thread>

using namespace cameratunnel;

namespace {

const char* StateName(uint32_t state) {
    switch (static_cast<HostState>(state)) {
        case HostState::Ready: return "ready, waiting for the VM";
        case HostState::Live: return "live";
        case HostState::Paused: return "paused on the host";
        case HostState::CameraProblem: return "the host cannot open its camera";
    }
    return "?";
}

// True if the host answered properly.
bool Ask() {
    StatusReply reply{};
    const ULONGLONG start = GetTickCount64();
    const StatusAnswer answer = QueryHostStatus(reply);
    const int wsa = WSAGetLastError();
    const unsigned long long ms = GetTickCount64() - start;
    switch (answer) {
        case StatusAnswer::Ok:
            if (reply.state == static_cast<uint32_t>(HostState::Live)) {
                Log("host program %u.%u.%u: %s, %ux%u at %.1f fps (%llu ms)",
                    reply.hostVersion >> 16 & 0xFF, reply.hostVersion >> 8 & 0xFF,
                    reply.hostVersion & 0xFF, StateName(reply.state), reply.width, reply.height,
                    reply.fpsTimes10 / 10.0, ms);
            } else {
                Log("host program %u.%u.%u: %s (%llu ms)", reply.hostVersion >> 16 & 0xFF,
                    reply.hostVersion >> 8 & 0xFF, reply.hostVersion & 0xFF,
                    StateName(reply.state), ms);
            }
            return true;
        case StatusAnswer::NotRunning:
            Log("the host program is not running, or is older than 1.1 (connect failed, WSA "
                "error %d, VMCI family %d, %llu ms)",
                wsa, VmciFamily(), ms);
            return false;
        case StatusAnswer::NoReply:
            Log("connected, but no proper reply came (%llu ms)", ms);
            return false;
        case StatusAnswer::DifferentVersion:
            Log("the host program speaks version %u of the status exchange, this tool version %u "
                "(%llu ms)",
                reply.version, kStatusVersion, ms);
            return false;
    }
    return false;
}

// Connects, sends `size` bytes of `data` (none if size is 0), then reports how
// long the host took to close the connection and how many bytes it sent first.
void Misbehave(const char* what, const void* data, size_t size) {
    const SOCKET s = VmciConnect(kVmciHostCid, kVmciStatusPort, 0);
    if (s == INVALID_SOCKET) {
        Log("%s: connect failed (WSA error %d)", what, WSAGetLastError());
        return;
    }
    const ULONGLONG start = GetTickCount64();
    if (size != 0 && !SendAll(s, data, size)) {
        Log("%s: send failed (WSA error %d)", what, WSAGetLastError());
        closesocket(s);
        return;
    }
    size_t total = 0;
    bool closed = false;
    while (GetTickCount64() - start < 5000) {
        char byte;
        if (RecvAllWithin(s, &byte, 1, 200)) {
            ++total;
        } else if (WaitForPeerClose(s, 1)) {  // nothing yet, or closed? One more look tells
            closed = true;
            break;
        }
    }
    Log("%s: the host sent %zu bytes and %s after %llu ms", what, total,
        closed ? "closed the connection" : "had NOT closed the connection",
        static_cast<unsigned long long>(GetTickCount64() - start));
    closesocket(s);
}

// ---- selftest ------------------------------------------------------------------

int g_failed = 0;

void Expect(const char* what, bool ok, const std::string& detail = "") {
    Log("%s  %s%s%s", ok ? "PASS" : "FAIL", what, detail.empty() ? "" : "  ", detail.c_str());
    if (!ok) ++g_failed;
}

// A connected pair of local stream sockets (AF_UNIX). They take the same
// socket calls as VMCI ones, so the exchange can run without a VM.
bool LocalPair(SOCKET& vmEnd, SOCKET& hostEnd) {
    char folder[MAX_PATH];
    const DWORD length = GetTempPathA(sizeof folder, folder);
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    const std::string path = std::string(folder, length) + "cameratunnel-status-test-" +
                             std::to_string(GetCurrentProcessId()) + ".sock";
    if (length == 0 || path.size() >= sizeof address.sun_path) return false;
    memcpy(address.sun_path, path.c_str(), path.size() + 1);
    DeleteFileA(path.c_str());

    const SOCKET listener = socket(AF_UNIX, SOCK_STREAM, 0);
    vmEnd = socket(AF_UNIX, SOCK_STREAM, 0);
    hostEnd = INVALID_SOCKET;
    if (listener != INVALID_SOCKET && vmEnd != INVALID_SOCKET &&
        bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof address) == 0 &&
        listen(listener, 1) == 0 &&
        connect(vmEnd, reinterpret_cast<sockaddr*>(&address), sizeof address) == 0) {
        hostEnd = accept(listener, nullptr, nullptr);
    }
    if (listener != INVALID_SOCKET) closesocket(listener);
    DeleteFileA(path.c_str());
    if (hostEnd != INVALID_SOCKET) return true;
    if (vmEnd != INVALID_SOCKET) closesocket(vmEnd);
    return false;
}

std::string Ms(ULONGLONG ms) {
    return "(" + std::to_string(ms) + " ms)";
}

// Runs hostSide on a thread with the host's end and vmSide here with the VM's
// end; each closes its own end when it returns. False if no pair could be made.
bool Play(const std::function<void(SOCKET)>& hostSide, const std::function<void(SOCKET)>& vmSide) {
    SOCKET vmEnd, hostEnd;
    if (!LocalPair(vmEnd, hostEnd)) {
        Expect("a pair of local sockets", false, "WSA error " + std::to_string(WSAGetLastError()));
        return false;
    }
    std::thread host([&] {
        hostSide(hostEnd);
        closesocket(hostEnd);
    });
    vmSide(vmEnd);
    closesocket(vmEnd);
    host.join();
    return true;
}

StatusReply Reply(HostState state, uint32_t width = 0, uint32_t height = 0, uint32_t fps10 = 0) {
    return StatusReply{kMagic, kStatusVersion, static_cast<uint32_t>(state), width, height, fps10,
                       VersionNumber(1, 1, 0)};
}

int SelfTest() {
    // 1. The ordinary exchange, in each state.
    const StatusReply replies[] = {Reply(HostState::Ready), Reply(HostState::Live, 1280, 720, 291),
                                   Reply(HostState::Paused), Reply(HostState::CameraProblem)};
    for (const StatusReply& sent : replies) {
        StatusQuestion question{};
        bool replied = false;
        ULONGLONG hostMs = 0;
        StatusReply got{};
        StatusAnswer answer{};
        Play(
            [&](SOCKET s) {
                const ULONGLONG start = GetTickCount64();
                question = ReadStatusQuestion(s, 1000);
                replied = question == StatusQuestion::Asked && SendStatusReply(s, sent, 500);
                hostMs = GetTickCount64() - start;
            },
            [&](SOCKET s) { answer = AskStatus(s, got, 2000); });
        Expect(("ordinary exchange, state " + std::to_string(sent.state)).c_str(),
               question == StatusQuestion::Asked && replied && answer == StatusAnswer::Ok &&
                   memcmp(&got, &sent, sizeof got) == 0 && hostMs < 400,
               "host side " + Ms(hostMs));
    }

    // 2. What a broken or hostile VM might do; the host's end must cope and not wait long.
    const auto hostSees = [](const char* what, StatusQuestion expected, ULONGLONG minMs,
                             ULONGLONG maxMs, const std::function<void(SOCKET)>& vmSide) {
        StatusQuestion question{};
        ULONGLONG ms = 0;
        Play(
            [&](SOCKET s) {
                const ULONGLONG start = GetTickCount64();
                question = ReadStatusQuestion(s, 1000);
                ms = GetTickCount64() - start;
            },
            vmSide);
        Expect(what, question == expected && ms >= minMs && ms <= maxMs,
               "result " + std::to_string(static_cast<int>(question)) + " " + Ms(ms));
    };
    hostSees("VM connects and says nothing: given up after a second", StatusQuestion::Nothing, 900,
             1400, [](SOCKET) { Sleep(1600); });
    hostSees("VM sends half a question: given up after a second", StatusQuestion::Nothing, 900,
             1400, [](SOCKET s) {
                 const uint32_t half = kMagic;
                 SendAll(s, &half, sizeof half);
                 Sleep(1600);
             });
    hostSees("VM closes at once: noticed at once", StatusQuestion::Nothing, 0, 300, [](SOCKET) {});
    hostSees("VM sends eight wrong bytes: not a question", StatusQuestion::NotAQuestion, 0, 300,
             [](SOCKET s) {
                 const char wrong[8] = {'n', 'o', 't', ' ', 'i', 't', '!', '!'};
                 SendAll(s, wrong, sizeof wrong);
                 Sleep(100);
             });
    hostSees("VM asks with version 99: still a question", StatusQuestion::Asked, 0, 300,
             [](SOCKET s) {
                 const StatusQuery other{kMagic, 99};
                 SendAll(s, &other, sizeof other);
                 Sleep(100);
             });
    {
        // An asker that reads the reply but does not close: the host's end waits
        // the agreed time and no longer.
        ULONGLONG ms = 0;
        bool replied = false;
        Play(
            [&](SOCKET s) {
                ReadStatusQuestion(s, 1000);
                const ULONGLONG start = GetTickCount64();
                replied = SendStatusReply(s, Reply(HostState::Ready), 300);
                ms = GetTickCount64() - start;
            },
            [](SOCKET s) {
                StatusReply got{};
                AskStatus(s, got, 2000);
                Sleep(800);
            });
        Expect("asker does not close: the host's end stops waiting after 300 ms",
               replied && ms >= 250 && ms <= 600, Ms(ms));
    }
    {
        std::atomic<bool> cancel{false};
        StatusQuestion question{};
        ULONGLONG ms = 0;
        Play(
            [&](SOCKET s) {
                const ULONGLONG start = GetTickCount64();
                question = ReadStatusQuestion(s, 5000, &cancel);
                ms = GetTickCount64() - start;
            },
            [&](SOCKET) {
                Sleep(200);
                cancel = true;
                Sleep(400);
            });
        Expect("stopping the host program cuts a wait short", question == StatusQuestion::Nothing &&
                                                                  ms >= 150 && ms <= 450, Ms(ms));
    }

    // 3. What a broken host program might send; the VM's end must not believe it.
    const auto vmSees = [](const char* what, StatusAnswer expected, ULONGLONG minMs,
                           ULONGLONG maxMs, DWORD timeoutMs,
                           const std::function<void(SOCKET)>& hostSide, uint32_t version = 0) {
        StatusAnswer answer{};
        StatusReply got{};
        ULONGLONG ms = 0;
        Play(hostSide, [&](SOCKET s) {
            const ULONGLONG start = GetTickCount64();
            answer = AskStatus(s, got, timeoutMs);
            ms = GetTickCount64() - start;
        });
        Expect(what, answer == expected && ms >= minMs && ms <= maxMs && got.version == version &&
                         got.width == 0 && got.state == 0,
               "result " + std::to_string(static_cast<int>(answer)) + " " + Ms(ms));
    };
    const auto sends = [](StatusReply reply) {
        return [reply](SOCKET s) {
            ReadStatusQuestion(s, 1000);
            SendStatusReply(s, reply, 300);
        };
    };
    StatusReply bad = Reply(HostState::Ready);
    bad.version = 2;
    vmSees("host replies in version 2: reported as a different version",
           StatusAnswer::DifferentVersion, 0, 300, 2000, sends(bad), 2);
    bad = Reply(HostState::Live, 99999, 720, 291);
    vmSees("host reply with an impossible size: not believed", StatusAnswer::NoReply, 0, 300, 2000,
           sends(bad));
    StatusReply edge = Reply(HostState::Live, kMaxStatusWidth, kMaxStatusHeight,
                             kMaxStatusFpsTimes10);
    {
        StatusAnswer answer{};
        StatusReply got{};
        Play(sends(edge), [&](SOCKET s) { answer = AskStatus(s, got, 2000); });
        Expect("host reply at the largest size and rate: believed",
               answer == StatusAnswer::Ok && got.width == kMaxStatusWidth &&
                   got.height == kMaxStatusHeight && got.fpsTimes10 == kMaxStatusFpsTimes10,
               "result " + std::to_string(static_cast<int>(answer)));
    }
    bad = Reply(HostState::Live, 1280, 720, kMaxStatusFpsTimes10 + 1);
    vmSees("host reply with an impossible rate: not believed", StatusAnswer::NoReply, 0, 300, 2000,
           sends(bad));
    bad = Reply(HostState::Ready, 1280, 720, 0);
    vmSees("host reply with a size but not live: not believed", StatusAnswer::NoReply, 0, 300,
           2000, sends(bad));
    bad = Reply(HostState::Ready);
    bad.state = 7;
    vmSees("host reply with an unknown state: not believed", StatusAnswer::NoReply, 0, 300, 2000,
           sends(bad));
    bad = Reply(HostState::Ready);
    bad.magic = 0x12345678;
    vmSees("host reply that is not a reply: not believed", StatusAnswer::NoReply, 0, 300, 2000,
           sends(bad));
    vmSees("host sends ten bytes and closes: no reply", StatusAnswer::NoReply, 0, 300, 2000,
           [](SOCKET s) {
               ReadStatusQuestion(s, 1000);
               const StatusReply reply = Reply(HostState::Ready);
               SendAll(s, &reply, 10);
           });
    vmSees("host accepts and says nothing: given up after the time allowed",
           StatusAnswer::NoReply, 550, 900, 600, [](SOCKET) { Sleep(1100); });

    // A wait that cannot be made must fail, not turn into a wait without end.
    {
        const ULONGLONG start = GetTickCount64();
        char byte;
        const SocketWait wait = WaitReadable(INVALID_SOCKET, 5000);
        const bool read = RecvAllWithin(INVALID_SOCKET, &byte, 1, 5000);
        const bool closed = WaitForPeerClose(INVALID_SOCKET, 5000);
        const ULONGLONG ms = GetTickCount64() - start;
        Expect("a wait that cannot be made fails at once", wait == SocketWait::Failed && !read &&
                                                               !closed && ms < 500,
               Ms(ms));
    }

    // 5. What the host program reports as a stream comes and goes: the icon
    // and the panel read the snapshot, the VM gets the reply made from it.
    {
        const auto vmIsTold = [](const HostStatus& status) {
            return static_cast<HostState>(MakeStatusReply(status.Snapshot()).state);
        };
        HostStatus status;
        status.SetCamera(L"a camera");
        StatusSnapshot now = status.Snapshot();
        Expect("status: ready at first", now.state == State::Idle && !now.recent &&
                                             vmIsTold(status) == HostState::Ready);

        status.StreamStarted(1280, 720, 1920, 1080);
        status.StreamRate(291);
        now = status.Snapshot();
        Expect("status: live while a stream runs, with its figures",
               now.state == State::Live && !now.recent && now.width == 1280 && now.height == 720 &&
                   now.fpsTimes10 == 291 && vmIsTold(status) == HostState::Live);
        Expect("status: the stream starting is worth a notification",
               status.TakeEvents() == kEventVmUsingCamera);

        status.StreamEnded();
        now = status.Snapshot();
        Expect("status: still shown as live straight after the stream, marked as just ended",
               now.state == State::Live && now.recent && now.width == 0 && now.fpsTimes10 == 0);
        Expect("status: the VM is told the stream has ended", vmIsTold(status) == HostState::Ready);

        status.SetPaused(true);
        now = status.Snapshot();
        Expect("status: pausing shows paused at once", now.state == State::Paused && now.paused &&
                                                           !now.recent &&
                                                           vmIsTold(status) == HostState::Paused);
        status.SetPaused(false);
        Expect("status: resumed within the time: shown as just used again",
               status.Snapshot().state == State::Live && status.Snapshot().recent);

        status.StreamStarted(640, 360, 1920, 1080);
        Expect("status: a stream that follows closely is not worth a second notification",
               status.TakeEvents() == 0 && !status.Snapshot().recent);
        status.SetPaused(true);
        now = status.Snapshot();
        Expect("status: paused while the stream has not ended yet: live, because the camera is open",
               now.state == State::Live && now.paused && !now.recent);
        Expect("status: the VM is told paused meanwhile: nothing is sent to it",
               vmIsTold(status) == HostState::Paused);
        status.StreamEnded();
        Expect("status: paused once it has ended", status.Snapshot().state == State::Paused);

        status.CameraOpening();
        now = status.Snapshot();
        Expect("status: paused while the camera is being opened: live, because it may be open",
               now.state == State::Live && now.paused && !now.recent && now.width == 0 &&
                   vmIsTold(status) == HostState::Paused);
        status.StreamStarted(640, 360, 1920, 1080, true);
        Expect("status: the camera opening just after a pause shows as live",
               status.Snapshot().state == State::Live);
        {
            // On their own, with no earlier request that would make it "not
            // news" anyway.
            HostStatus pausedFirst;
            pausedFirst.SetPaused(true);
            pausedFirst.CameraOpening();
            pausedFirst.StreamStarted(640, 360, 1920, 1080, true);
            Expect("status: the camera opening just after a pause is not worth a notification",
                   pausedFirst.TakeEvents() == 0);
            HostStatus fresh;
            fresh.CameraOpening();
            fresh.StreamStarted(640, 360, 1920, 1080, false);
            Expect("status: the same without the pause is", fresh.TakeEvents() == kEventVmUsingCamera);
        }
        status.StreamEnded();
        Expect("status: paused again once the camera is closed",
               status.Snapshot().state == State::Paused);
        status.CameraOpening();
        status.CameraNotOpened();
        Expect("status: an opening given up while paused: paused, and no notification",
               status.Snapshot().state == State::Paused && status.TakeEvents() == 0);
        status.SetPaused(false);

        status.CameraProblem();
        now = status.Snapshot();
        Expect("status: a camera that cannot be opened shows as a problem, not as just used",
               now.state == State::CameraProblem && !now.recent &&
                   vmIsTold(status) == HostState::CameraProblem);

        status.StreamStarted(640, 360, 1920, 1080);
        status.StreamEnded();
        status.CameraOpening();
        status.CameraProblem();
        Expect("status: an attempt that fails straight after a stream shows as the problem",
               status.Snapshot().state == State::CameraProblem);
        status.TakeEvents();
        Log("      (waiting 9 seconds, then 2 more)");
        Sleep(9000);
        Expect("status: nine seconds after a stream: still shown as live, failed attempt or not",
               status.Snapshot().state == State::Live && status.Snapshot().recent);
        Sleep(2000);
        now = status.Snapshot();
        Expect("status: eleven seconds after it: ready", now.state == State::Idle && !now.recent);
        status.StreamStarted(640, 360, 1920, 1080);
        Expect("status: a stream after that pause is news again",
               status.TakeEvents() == kEventVmUsingCamera);
    }

    Log("%d check(s) failed", g_failed);
    return g_failed == 0 ? 0 : 1;
}

// A VM that asks for the stream and then stops reading. The host must not go
// on holding the camera open for it: after about five seconds without room
// for another frame it ends the connection (SessionIo in host/server.h).
int Stall(int seconds) {
    const auto isLive = [](const StatusReply& reply) {
        return reply.state == static_cast<uint32_t>(HostState::Live);
    };
    // The host program is asked what it is doing before and all the way
    // through: that the connection ends says little by itself, because a
    // pause on the host or a second connection from this VM ends it too.
    StatusReply before{};
    if (QueryHostStatus(before, 1000) == StatusAnswer::Ok && isLive(before)) {
        Log("stall: the host program is sending to this VM already. Close every app that uses "
            "the camera in this VM and run this again");
        return 1;
    }
    const SOCKET s = VmciConnect(kVmciHostCid, kVmciPort, 0);
    if (s == INVALID_SOCKET) {
        Log("stall: connect to the video port failed (WSA error %d); is the host program running?",
            WSAGetLastError());
        return 1;
    }
    const Hello hello{kMagic, kProtocolVersion, 640, 360, kVideoFps};
    Format format{};
    if (!SendAll(s, &hello, sizeof hello) || !RecvAllWithin(s, &format, sizeof format, 5000) ||
        format.magic != kMagic) {
        Log("stall: the host did not answer the request");
        closesocket(s);
        return 1;
    }
    if (format.status != static_cast<uint32_t>(Status::Ok)) {
        Log("stall: the host refused the stream (status %u: 3 = it cannot open its camera, "
            "4 = paused). Resume or fix that and run this again",
            format.status);
        closesocket(s);
        return 1;
    }
    Log("stall: the host is sending %ux%u. Not reading for %d seconds; the host's icon is green now",
        format.width, format.height, seconds);
    const ULONGLONG stalledAt = GetTickCount64();
    bool sawLive = false;       // the host program said it was sending
    bool sawEnd = false;        // and then that it no longer was
    bool otherStream = false;   // it sent again afterwards, or another size: something else asked
    unsigned long long endedAfterMs = 0;
    while (GetTickCount64() - stalledAt < static_cast<ULONGLONG>(seconds) * 1000) {
        StatusReply now{};
        if (QueryHostStatus(now, 1000) == StatusAnswer::Ok) {
            if (isLive(now)) {
                if (sawEnd || now.width != format.width || now.height != format.height) {
                    otherStream = true;
                }
                sawLive = true;
            } else if (sawLive && !sawEnd) {
                sawEnd = true;
                endedAfterMs = GetTickCount64() - stalledAt;
                Log("stall: after %.1f s the host program says it is no longer sending",
                    endedAfterMs / 1000.0);
            }
        }
        Sleep(400);
    }

    // What was waiting is read now. If the host ended the connection, that is
    // little and then the connection is found closed; if it did not, frames
    // keep coming.
    const ULONGLONG start = GetTickCount64();
    unsigned long long total = 0;
    bool closed = false;
    static char buffer[256 * 1024];
    while (!closed && GetTickCount64() - start < 3000) {
        if (WaitReadable(s, 200) != SocketWait::Readable) continue;
        const int got = recv(s, buffer, sizeof buffer, 0);
        if (got <= 0) closed = true;
        else total += static_cast<unsigned long long>(got);
    }
    closesocket(s);
    if (!closed) {
        Log("stall: FAIL. The host was still sending after %d seconds (%llu bytes read in 3 s). "
            "Please send host.log",
            seconds, total);
        return 1;
    }
    // The host gives a send five seconds, looks twice a second, and then
    // allows half a second more: the end is due five to eight seconds in.
    if (!sawLive) {
        Log("stall: NOT SHOWN. The connection was ended (%llu bytes were still waiting), but "
            "the host program never said it was sending, so this cannot tell why. Is it the "
            "version with the status port? host.log says what it did",
            total);
        return 1;
    }
    if (otherStream) {
        Log("stall: NOT SHOWN. Something else in this VM asked for the camera meanwhile, which "
            "ends this connection too. Close every app that uses the camera in this VM and run "
            "this again");
        return 1;
    }
    if (!sawEnd) {
        // The case this test is for: the connection is gone, but the host
        // program has not got out of the send it was stuck in.
        Log("stall: FAIL. The connection was ended, but the host program went on saying it "
            "was sending for all %d seconds: it has not closed the camera. Quit the host "
            "program from its icon and please send host.log",
            seconds);
        return 1;
    }
    if (endedAfterMs < 3500) {
        Log("stall: NOT SHOWN. The stream ended after only %.1f s, before the time limit: it "
            "was paused on the host, or something else in this VM asked for the camera. Leave "
            "the host program alone, close every app that uses the camera and run this again",
            endedAfterMs / 1000.0);
        return 1;
    }
    if (endedAfterMs > 10'000) {
        Log("stall: FAIL. The host ended the connection only after %.1f s; it should within "
            "about eight. Please send host.log",
            endedAfterMs / 1000.0);
        return 1;
    }
    Log("stall: PASS. The host ended the connection after %.1f s without being read (%llu "
        "bytes were still waiting). host.log should say \"the VM has not taken what was sent "
        "to it\" and then \"stream ended; camera closed\"",
        endedAfterMs / 1000.0, total);
    return 0;
}

// Keeps the status port taken, as some other program might.
int Hold(int seconds) {
    const SOCKET listener = VmciListen(kVmciStatusPort, 0);
    if (listener == INVALID_SOCKET) {
        Log("cannot take VMCI port %u (WSA error %d)", kVmciStatusPort, WSAGetLastError());
        return 1;
    }
    Log("holding VMCI port %u for %d s", kVmciStatusPort, seconds);
    Sleep(static_cast<DWORD>(seconds) * 1000);
    closesocket(listener);
    Log("released VMCI port %u", kVmciStatusPort);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "";
    LogOpen(L"status-test.log", true);
    WinsockSession winsock;
    if (!winsock.ok()) {
        Log("WSAStartup failed");
        return 1;
    }
    if (mode == "selftest") return SelfTest();
    if (mode == "hold") {
        const int seconds = argc > 2 ? atoi(argv[2]) : 0;
        if (seconds < 1 || seconds > 600) {
            Log("usage: status-test hold N, with N from 1 to 600 seconds");
            return 1;
        }
        return Hold(seconds);
    }
    if (mode == "stall") {
        const int seconds = argc > 2 ? atoi(argv[2]) : 15;
        if (seconds < 12 || seconds > 600) {
            Log("usage: status-test stall [N], with N from 12 to 600 seconds");
            return 1;
        }
        return Stall(seconds);
    }
    Log("status-test, local CID %u, asking CID %u port %u", VmciLocalCid(), kVmciHostCid,
        kVmciStatusPort);

    if (mode == "watch") {
        for (;;) {
            Ask();
            Sleep(1000);
        }
    }
    const bool ok = Ask();
    if (mode == "all") {
        Misbehave("saying nothing (expect: 0 bytes, closed after about 300 ms)", nullptr, 0);
        const char garbage[8] = {'n', 'o', 't', ' ', 'i', 't', '!', '!'};
        Misbehave("eight wrong bytes (expect: 0 bytes, closed at once)", garbage, sizeof garbage);
        const StatusQuery other{kMagic, 99};
        Misbehave("version 99 (expect: 28 bytes, closed within 300 ms)", &other, sizeof other);
        Ask();  // the host must still answer afterwards
    }
    return ok ? 0 : 1;
}
