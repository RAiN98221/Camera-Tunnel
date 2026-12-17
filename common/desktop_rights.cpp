#include "common/desktop_rights.h"

#include <windows.h>

#include <wtsapi32.h>

#include <string>

namespace cameratunnel {

namespace {

// The integrity level in a token (0x2000 medium, 0x3000 high, ...); zero if
// it cannot be read.
DWORD IntegrityLevel(HANDLE token) {
    alignas(TOKEN_MANDATORY_LABEL) BYTE buffer[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE];
    DWORD size = 0;
    if (!GetTokenInformation(token, TokenIntegrityLevel, buffer, sizeof buffer, &size)) return 0;
    const PSID level = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(buffer)->Label.Sid;
    if (!level || !IsValidSid(level)) return 0;
    const UCHAR parts = *GetSidSubAuthorityCount(level);
    return parts == 0 ? 0 : *GetSidSubAuthority(level, static_cast<DWORD>(parts - 1));
}

enum class Desktop { None, Unreadable, Read };

// The integrity level of the program behind the desktop. None: there is no
// desktop (yet). Unreadable: there is one, and this process may not look at
// its program, which then belongs to another account.
Desktop DesktopIntegrityLevel(DWORD& level) {
    level = 0;
    const HWND desktop = GetShellWindow();
    if (!desktop) return Desktop::None;
    DWORD processId = 0;
    if (!GetWindowThreadProcessId(desktop, &processId) || processId == 0) return Desktop::Unreadable;
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (!process) return Desktop::Unreadable;
    HANDLE token = nullptr;
    if (OpenProcessToken(process, TOKEN_QUERY, &token)) {
        level = IntegrityLevel(token);
        CloseHandle(token);
    }
    CloseHandle(process);
    return level == 0 ? Desktop::Unreadable : Desktop::Read;
}

// Domain and name, with a backslash between them, of the account that is
// signed in to this session: the one the desktop belongs to. Empty if nobody
// is, or if it cannot be read.
std::wstring SessionAccount() {
    const auto ask = [](WTS_INFO_CLASS what) {
        std::wstring text;
        LPWSTR buffer = nullptr;
        DWORD bytes = 0;
        if (WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION, what,
                                        &buffer, &bytes) &&
            buffer) {
            text = buffer;
        }
        if (buffer) WTSFreeMemory(buffer);
        return text;
    };
    const std::wstring name = ask(WTSUserName);
    if (name.empty()) return {};
    const std::wstring domain = ask(WTSDomainName);
    return domain.empty() ? name : domain + L'\\' + name;
}

// True if the token belongs to the account that is signed in to this session.
// False also when that cannot be found out.
bool IsSignedInAccount(HANDLE token) {
    const std::wstring signedIn = SessionAccount();
    if (signedIn.empty()) return false;
    alignas(TOKEN_USER) BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD size = 0;
    if (!GetTokenInformation(token, TokenUser, buffer, sizeof buffer, &size)) return false;
    const PSID own = reinterpret_cast<const TOKEN_USER*>(buffer)->User.Sid;

    // Compared as accounts, not as spellings of a name.
    alignas(SID) BYTE theirs[SECURITY_MAX_SID_SIZE];
    DWORD theirsSize = sizeof theirs;
    wchar_t domain[256];
    DWORD domainLength = ARRAYSIZE(domain);
    SID_NAME_USE use{};
    return LookupAccountNameW(nullptr, signedIn.c_str(), theirs, &theirsSize, domain, &domainLength,
                              &use) &&
           EqualSid(own, theirs);
}

bool Look() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION_TYPE type = TokenElevationTypeDefault;
    DWORD size = 0;
    if (!GetTokenInformation(token, TokenElevationType, &type, sizeof type, &size)) {
        type = TokenElevationTypeDefault;
    }
    const DWORD own = IntegrityLevel(token);
    const bool high = own >= SECURITY_MANDATORY_HIGH_RID;
    // Asked only where the answer matters: it takes a call to another service.
    const bool signedInAccount =
        type == TokenElevationTypeDefault && high && IsSignedInAccount(token);
    CloseHandle(token);

    // The full half of an account's two tokens: User Account Control gave
    // this process what the desktop, which runs with the other half, has not.
    if (type == TokenElevationTypeFull) return true;
    if (type == TokenElevationTypeLimited) return false;

    // An account with one token only: an ordinary user, or an administrator
    // where User Account Control is off. Below "high" it has no more than
    // any desktop has.
    if (!high) return false;

    // High, with one token. If this is the account that is signed in, the
    // desktop runs with the same token (User Account Control is off, or it is
    // the built-in Administrator): nothing stands below this process. If it
    // is another account (started with "run as", or an administrator's name
    // and password typed on a standard user's desktop), the desktop is that
    // user's and this process stands above it. The account is asked from
    // Windows and not read from Explorer: this process may not be allowed to
    // look at another account's Explorer, and the user's own programs decide
    // whether one is running at all.
    if (!signedInAccount) return true;

    // The same account. The levels are compared all the same where they can
    // be; a desktop that cannot be read is not this account's after all.
    DWORD desktop = 0;
    switch (DesktopIntegrityLevel(desktop)) {
        case Desktop::Read: return own > desktop;
        case Desktop::Unreadable: return true;
        case Desktop::None: return false;
    }
    return false;
}

}  // namespace

bool RunsAboveDesktop() {
    static const bool above = Look();
    return above;
}

}  // namespace cameratunnel
