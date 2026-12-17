// Two questions about a file that both programs ask: is it the same file as
// another path, and which version does it state.
#pragma once

#include <cstdint>
#include <string>

namespace cameratunnel {

// Whether both paths lead to one and the same file, whatever their spelling.
// False if either cannot be opened.
bool SameFile(const std::wstring& a, const std::wstring& b);

// VersionNumber() (common/protocol.h) from a file's version information, or zero.
uint32_t FileVersionNumber(const std::wstring& path);

}  // namespace cameratunnel
