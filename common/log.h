// Small file logger shared by the host program and the guest camera.
#pragma once

#include <atomic>
#include <string>

namespace cameratunnel {

// Appends to the file at path. Lines also go to stdout when it is redirected,
// or to a console when console is true. Until this is called, Log() does
// nothing.
//
// The file is moved to path.old once it is above 1 MB, so the two together
// stay near 2 MB however much is logged. If it cannot be moved (another
// program has it open in a way that forbids that) writing goes on up to 4 MB
// and then stops until the move works.
//
// The file is opened for each line and closed again: several processes can
// write to one log, and none of them holds it.
void LogOpen(const std::wstring& path, bool console);

void Log(const char* format, ...);

// Log() does nothing afterwards.
void LogClose();

// A name or a path as text for a "%s" in Log(). Never pass one to "%ls": that
// fails on a character outside the C locale, and the whole line is lost.
std::string Utf8(const std::wstring& text);

// For a line whose frequency someone else decides (the VM, above all): Allow()
// is true at most once per period, so such a line cannot crowd everything
// else out of the log. Thread-safe.
class LogLimiter {
public:
    explicit LogLimiter(unsigned long long everyMs = 60'000) : everyMs_(everyMs) {}
    bool Allow();

private:
    const unsigned long long everyMs_;
    std::atomic<unsigned long long> last_{0};  // 0: never
};

}  // namespace cameratunnel
