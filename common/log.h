// Small file logger shared by the host program and the guest camera.
#pragma once

#include <string>

namespace cameratunnel {

// Appends to the file at path (rotated to path.old above 1 MB). Lines also go
// to stdout when it is redirected, or to a console when console is true.
// Until this is called, Log() does nothing.
void LogOpen(const std::wstring& path, bool console);

void Log(const char* format, ...);

}  // namespace cameratunnel
