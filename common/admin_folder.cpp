#include "common/admin_folder.h"

#include <windows.h>

#include <aclapi.h>

namespace cameratunnel {

namespace {

// Everything that changes a folder or what is in it.
constexpr DWORD kChangeRights = FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY | FILE_WRITE_EA |
                                FILE_DELETE_CHILD | FILE_WRITE_ATTRIBUTES | DELETE | WRITE_DAC |
                                WRITE_OWNER | GENERIC_WRITE | GENERIC_ALL;

bool MayChange(PSID who) {
    return IsWellKnownSid(who, WinLocalSystemSid) ||
           IsWellKnownSid(who, WinBuiltinAdministratorsSid) ||
           IsWellKnownSid(who, WinLocalServiceSid);
}

// True if the access list lets nobody but the system, administrators and
// LOCAL SERVICE change the folder, now or in what is made in it later.
bool OnlyTrustedMayChange(PACL list) {
    if (!list) return false;  // no list at all: everybody may do everything
    ACL_SIZE_INFORMATION size{};
    if (!GetAclInformation(list, &size, sizeof size, AclSizeInformation)) return false;
    for (DWORD i = 0; i < size.AceCount; ++i) {
        void* entry = nullptr;
        if (!GetAce(list, i, &entry)) return false;
        const BYTE type = static_cast<const ACE_HEADER*>(entry)->AceType;
        if (type == ACCESS_DENIED_ACE_TYPE) continue;
        // The installer writes plain "allow" entries only; any other kind is
        // not read here and so not trusted.
        if (type != ACCESS_ALLOWED_ACE_TYPE) return false;
        auto* allowed = static_cast<ACCESS_ALLOWED_ACE*>(entry);
        if ((allowed->Mask & kChangeRights) == 0) continue;
        const PSID who = &allowed->SidStart;
        if (!IsValidSid(who) || !MayChange(who)) return false;
    }
    return true;
}

}  // namespace

bool IsAdministratorsFolder(const std::wstring& path, HANDLE* keep) {
    if (keep) *keep = INVALID_HANDLE_VALUE;
    if (path.empty()) return false;
    // To keep it: opened for listing and without sharing it for deletion,
    // which is what stops anyone renaming or deleting the folder. (An open
    // that asks only to read the attributes and the access list takes no part
    // in sharing at all.)
    const HANDLE folder =
        CreateFileW(path.c_str(),
                    READ_CONTROL | FILE_READ_ATTRIBUTES | (keep ? FILE_LIST_DIRECTORY : 0u),
                    FILE_SHARE_READ | FILE_SHARE_WRITE | (keep ? 0u : FILE_SHARE_DELETE), nullptr,
                    OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS,
                    nullptr);
    if (folder == INVALID_HANDLE_VALUE) return false;

    BY_HANDLE_FILE_INFORMATION info{};
    bool ok = GetFileInformationByHandle(folder, &info) &&
              (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
              (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0;

    PSID owner = nullptr;
    PACL list = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    ok = ok && GetSecurityInfo(folder, SE_FILE_OBJECT,
                               OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner,
                               nullptr, &list, nullptr, &descriptor) == ERROR_SUCCESS;
    if (ok) {
        SECURITY_DESCRIPTOR_CONTROL control = 0;
        DWORD revision = 0;
        // The group or the system, not a single account, not even an
        // administrator's: its owner could change the folder's rights again
        // later from a program without administrator rights.
        ok = owner &&
             (IsWellKnownSid(owner, WinBuiltinAdministratorsSid) ||
              IsWellKnownSid(owner, WinLocalSystemSid)) &&
             GetSecurityDescriptorControl(descriptor, &control, &revision) &&
             (control & SE_DACL_PROTECTED) != 0 &&
             // The owner and the flag alone do not say who may write there: a
             // folder an administrator made by hand can have both and still
             // let every user in.
             OnlyTrustedMayChange(list);
    }
    if (descriptor) LocalFree(descriptor);
    if (ok && keep) {
        *keep = folder;
    } else {
        CloseHandle(folder);
    }
    return ok;
}

}  // namespace cameratunnel
