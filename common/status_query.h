// The status exchange described in common/protocol.h, both ends: the VM asks
// the host program what it is doing, the host program answers.
#pragma once

#include "common/protocol.h"
#include "common/vmci_socket.h"

namespace cameratunnel {

// ---- the VM's end -------------------------------------------------------------

enum class StatusAnswer {
    Ok,                // the reply holds the host's status
    NotRunning,        // nothing is listening: the host program is not running, or it is
                       // a version from before the status exchange existed
    NoReply,           // something accepted the connection but did not answer properly
    DifferentVersion,  // the host program speaks another version of the exchange
};

// One exchange: connect, ask, read the reply, close. Blocks for as long as
// the connection attempt takes plus at most timeoutMs for the reply; cancel,
// if given, cuts the wait for the reply short. On Ok every field of reply has
// been checked to be in range. On DifferentVersion only reply.version is set.
// The process needs a WinsockSession.
StatusAnswer QueryHostStatus(StatusReply& reply, DWORD timeoutMs = 2000,
                             const std::atomic<bool>* cancel = nullptr);

// The asking itself, on a socket that is already connected. Never NotRunning.
// Does not close the socket.
StatusAnswer AskStatus(SOCKET s, StatusReply& reply, DWORD timeoutMs,
                       const std::atomic<bool>* cancel = nullptr);

// ---- the host's end -----------------------------------------------------------
// The VM is not trusted: a question is a fixed eight bytes that must arrive
// within waitMs, and nothing in it is used except to check that it is one.

enum class StatusQuestion {
    Asked,         // a question, of whatever version
    Nothing,       // no complete question arrived in time, or the connection ended
    NotAQuestion,  // eight bytes that are something else: do not reply
};

StatusQuestion ReadStatusQuestion(SOCKET s, DWORD waitMs,
                                  const std::atomic<bool>* cancel = nullptr);

// Sends the reply, then leaves it up to closeWaitMs for the asker to read it
// and close. False if it could not be sent. Does not close the socket.
bool SendStatusReply(SOCKET s, const StatusReply& reply, DWORD closeWaitMs,
                     const std::atomic<bool>* cancel = nullptr);

}  // namespace cameratunnel
