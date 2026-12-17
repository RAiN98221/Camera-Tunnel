// Whether this process has rights that the user's desktop does not have.
#pragma once

namespace cameratunnel {

// True if this process runs with more rights than Explorer, the program
// behind the user's desktop and taskbar: it was started with "Run as
// administrator", from an administrator prompt, or after someone typed an
// administrator's password.
//
// Such a process must not start other programs itself (they would get its
// rights) and must not act on things any program in the session can set up
// for it: named events, files in the user's folders.
//
// Not the same as "has administrator rights". Where User Account Control is
// switched off, or the account is the built-in Administrator, everything in
// the session has them, the desktop included; nothing stands above anything
// then, and this is false.
//
// When in doubt (the account or the desktop cannot be read) the answer is
// true. Read once; the answer does not change while a process runs.
bool RunsAboveDesktop();

}  // namespace cameratunnel
