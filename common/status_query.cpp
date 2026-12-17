#include "common/status_query.h"

namespace cameratunnel {

namespace {

// A reply outside the limits in common/protocol.h did not come from a host
// program that works properly. The host caps what it sends at the same limits
// (MakeStatusReply in host/vmstatus.cpp).
bool InRange(const StatusReply& reply) {
    if (reply.state > static_cast<uint32_t>(HostState::CameraProblem)) return false;
    if (reply.width > kMaxStatusWidth || reply.height > kMaxStatusHeight ||
        reply.fpsTimes10 > kMaxStatusFpsTimes10) {
        return false;
    }
    const bool live = reply.state == static_cast<uint32_t>(HostState::Live);
    return live || (reply.width == 0 && reply.height == 0 && reply.fpsTimes10 == 0);
}

}  // namespace

StatusAnswer QueryHostStatus(StatusReply& reply, DWORD timeoutMs, const std::atomic<bool>* cancel) {
    reply = StatusReply{};
    const SOCKET s = VmciConnect(kVmciHostCid, kVmciStatusPort, 0);
    if (s == INVALID_SOCKET) return StatusAnswer::NotRunning;
    const StatusAnswer answer = AskStatus(s, reply, timeoutMs, cancel);
    closesocket(s);  // tells the host the reply has been read
    return answer;
}

StatusAnswer AskStatus(SOCKET s, StatusReply& reply, DWORD timeoutMs,
                       const std::atomic<bool>* cancel) {
    reply = StatusReply{};
    const StatusQuery query{kMagic, kStatusVersion};
    StatusReply got{};
    if (!SendAll(s, &query, sizeof query, cancel) ||
        !RecvAllWithin(s, &got, sizeof got, timeoutMs, cancel) || got.magic != kMagic) {
        return StatusAnswer::NoReply;
    }
    if (got.version != kStatusVersion) {
        reply.version = got.version;
        return StatusAnswer::DifferentVersion;
    }
    if (!InRange(got)) return StatusAnswer::NoReply;
    reply = got;
    return StatusAnswer::Ok;
}

StatusQuestion ReadStatusQuestion(SOCKET s, DWORD waitMs, const std::atomic<bool>* cancel) {
    StatusQuery query{};
    if (!RecvAllWithin(s, &query, sizeof query, waitMs, cancel)) return StatusQuestion::Nothing;
    // The version is not looked at: the reply states the host's own, and the
    // asker compares (see StatusReply in common/protocol.h).
    return query.magic == kMagic ? StatusQuestion::Asked : StatusQuestion::NotAQuestion;
}

bool SendStatusReply(SOCKET s, const StatusReply& reply, DWORD closeWaitMs,
                     const std::atomic<bool>* cancel) {
    if (!SendAll(s, &reply, sizeof reply, cancel)) return false;
    WaitForPeerClose(s, closeWaitMs, cancel);
    return true;
}

}  // namespace cameratunnel
