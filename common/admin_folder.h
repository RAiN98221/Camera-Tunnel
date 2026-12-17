// A check on the log folder in the VM, shared by the installer that makes the
// folder and the camera DLL that writes into it.
#pragma once

#include <string>

namespace cameratunnel {

// True if path is a folder that only an administrator can have made the way
// it is: a real folder (not a link), owned by the administrators group or the
// system, with an access list of its own instead of the one its parent hands
// down, and that list lets nobody but the system, administrators and LOCAL
// SERVICE (the camera service's account) change anything. ProgramData lets
// any user create a folder, and what it hands down lets users add files to a
// folder an administrator made carelessly; neither kind passes.
//
// The folder is opened once, without following a link, and everything is read
// from that open folder.
//
// keep: if given and the answer is true, the open folder is handed over
// instead of closed. For as long as the caller holds it nobody can rename or
// delete the folder, so the path goes on leading to the folder that was
// checked. It is a HANDLE (written void* here so that this header does not
// decide the order of <winsock2.h> and <windows.h> for its users); close it
// with CloseHandle.
bool IsAdministratorsFolder(const std::wstring& path, void** keep = nullptr);

}  // namespace cameratunnel
