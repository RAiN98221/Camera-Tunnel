#include "host/runtime_setup.h"

#include "common/log.h"
#include "host/runtimes.h"
#include "host/settings.h"

#include <windows.h>
#include <objbase.h>
#include <sddl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <softpub.h>
#include <wincrypt.h>
#include <winhttp.h>
#include <wintrust.h>

#include <functional>
#include <optional>
#include <vector>

namespace cameratunnel {

namespace {

using Step = RuntimesProgress::Step;
using Result = RuntimesProgress::Result;

struct Package {
    const char* name;  // for the log
    const wchar_t* address;
    const wchar_t* file;
    const wchar_t* switches;
};

// Indexed as the dialog's rows: .NET, Windows App Runtime.
constexpr Package kPackages[2] = {
    {".NET runtime", kDotNetDownload, L"dotnet-runtime-win-x64.exe", L"/install /quiet /norestart"},
    {"Windows App Runtime", kAppRuntimeDownload, L"WindowsAppRuntimeInstall-x64.exe", L"--quiet"},
};

constexpr uint64_t kMostBytes = 600ull * 1024 * 1024;  // far above either file
constexpr DWORD kAnswerMs = 120'000;  // WinHTTP's own limits, set below, come first

// An installer's exit code that means "installed".
bool IsSuccess(int which, DWORD code) {
    if (code == ERROR_SUCCESS) return true;
    return which == 0 && (code == ERROR_SUCCESS_REBOOT_REQUIRED || code == ERROR_SUCCESS_REBOOT_INITIATED ||
                          code == ERROR_PRODUCT_VERSION);  // a newer 11.0.x is there already
}

// Where the open file or folder really is, with no link anywhere in the path,
// or empty. Only for a local drive: elsewhere holding a file open means little.
std::wstring RealPath(HANDLE file) {
    wchar_t text[MAX_PATH * 2];
    const DWORD length = GetFinalPathNameByHandleW(file, text, ARRAYSIZE(text), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (length == 0 || length >= ARRAYSIZE(text)) return {};
    const std::wstring path(text, length);  // \\?\C:\...
    if (path.compare(0, 4, L"\\\\?\\") != 0 || path.size() < 8 || path[5] != L':') return {};
    return path.substr(4);
}

// The folder the installers are downloaded to: new for each try, for this user,
// administrators and Windows only, in Camera Tunnel's own data folder. Not among
// the temporary files: other accounts may have been given rights there.
//
// A program of this user can still turn the folder into a link while it is
// empty, and point that link elsewhere afterwards. So where the folder really
// is gets written down at the start, and a file counts only if it really is in
// there (InstallerPath). Once a file is held open in it, Windows neither
// renames the folder nor makes it a link.
class DownloadFolder {
public:
    DownloadFolder() {
        const std::wstring data = DataDir();
        const std::wstring sid = CurrentUserSid();
        if (data.size() < 3 || sid.empty()) return;  // DataDir: "." if it is not known
        path_ = data + L"\\runtimes";
        Remove();  // left behind if the PC went off during the last try
        const std::wstring access = L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;" + sid + L")";
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(access.c_str(), SDDL_REVISION_1, &descriptor,
                                                                  nullptr)) {
            return;
        }
        SECURITY_ATTRIBUTES attributes{sizeof attributes, descriptor, FALSE};
        made_ = CreateDirectoryW(path_.c_str(), &attributes) != 0;  // it must be a new one
        LocalFree(descriptor);
        if (!made_) return;
        handle_ = CreateFileW(path_.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        BY_HANDLE_FILE_INFORMATION info{};
        if (handle_ != INVALID_HANDLE_VALUE && GetFileInformationByHandle(handle_, &info) &&
            (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0) {
            real_ = RealPath(handle_);
        }
    }
    ~DownloadFolder() {
        if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
        if (made_ && !Remove()) {
            Log("runtimes: the download folder %s could not be removed (error %lu)", PathForLog(path_).c_str(),
                GetLastError());
        }
    }
    DownloadFolder(const DownloadFolder&) = delete;
    DownloadFolder& operator=(const DownloadFolder&) = delete;

    bool Good() const { return !real_.empty(); }
    std::wstring PathOf(int which) const { return path_ + L"\\" + kPackages[which].file; }
    // The path to check and start a held file by, or empty if the file is not
    // really in this folder.
    std::wstring InstallerPath(int which, HANDLE held) const {
        const std::wstring expected = real_ + L"\\" + kPackages[which].file;
        return _wcsicmp(RealPath(held).c_str(), expected.c_str()) == 0 ? expected : std::wstring();
    }

private:
    // The two files by name, then the folder if it is empty then. A link in its
    // place is removed, never followed.
    bool Remove() {
        const DWORD attributes = GetFileAttributesW(path_.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) return true;
        if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0) {
            for (int i = 0; i < 2; ++i) DeleteFileW(PathOf(i).c_str());
        }
        return RemoveDirectoryW(path_.c_str()) != 0;
    }

    std::wstring path_, real_;
    bool made_ = false;
    HANDLE handle_ = INVALID_HANDLE_VALUE;
};

// Starts an installer and waits for its end, without a limit: its file must not
// be let go, nor a second one started, while it runs. False with the error if it did not start.
bool RunInstaller(int which, const std::wstring& path, HWND owner, const std::function<void()>& started,
                  DWORD* code) {
    HANDLE process = nullptr;
    if (which == 0) {
        SHELLEXECUTEINFOW info{sizeof info};
        info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
        info.hwnd = owner;
        info.lpVerb = L"runas";  // the administrator prompt
        info.lpFile = path.c_str();
        info.lpParameters = kPackages[which].switches;
        info.nShow = SW_HIDE;
        if (!ShellExecuteExW(&info)) {
            *code = GetLastError();
            return false;
        }
        process = info.hProcess;
    } else {
        std::wstring command = L"\"" + path + L"\" " + kPackages[which].switches;
        STARTUPINFOW startup{};
        startup.cb = sizeof startup;
        PROCESS_INFORMATION info{};
        if (!CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                            nullptr, &startup, &info)) {
            *code = GetLastError();
            return false;
        }
        CloseHandle(info.hThread);
        process = info.hProcess;
    }
    started();
    *code = ERROR_PROCESS_ABORTED;
    if (process) {
        WaitForSingleObject(process, INFINITE);
        GetExitCodeProcess(process, code);
        CloseHandle(process);
    }
    return true;
}

// One HTTP request that answers through a callback, on a thread of WinHTTP's.
// That is what makes Cancel safe: a request that is waited for in the call
// itself must not be closed from another thread, and cannot be stopped
// otherwise. Here the worker thread alone uses the handles, and waits for
// either an answer or Cancel.
struct Answer {
    HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE closed = CreateEventW(nullptr, TRUE, FALSE, nullptr);  // nothing more will come
    DWORD error = 0;
    DWORD bytes = 0;
    ~Answer() {
        if (ready) CloseHandle(ready);
        if (closed) CloseHandle(closed);
    }
};

void CALLBACK OnAnswer(HINTERNET, DWORD_PTR context, DWORD status, void* info, DWORD length) {
    auto* answer = reinterpret_cast<Answer*>(context);  // set on the request only
    if (!answer) return;
    switch (status) {
        case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
        case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
        case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
            answer->bytes = length;
            answer->error = ERROR_SUCCESS;
            SetEvent(answer->ready);
            break;
        case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
            answer->error = static_cast<WINHTTP_ASYNC_RESULT*>(info)->dwError;
            SetEvent(answer->ready);
            break;
        case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING:
            SetEvent(answer->closed);
            break;
    }
}

// Waits for the answer to a call that was made (`made`: what it returned).
// False, with the last error set, if there is none or it is an error.
bool Answered(BOOL made, Answer& answer, HANDLE cancel) {
    if (!made) return false;
    const HANDLE either[] = {cancel, answer.ready};
    const DWORD got = WaitForMultipleObjects(2, either, FALSE, kAnswerMs);
    if (got != WAIT_OBJECT_0 + 1) SetLastError(got == WAIT_TIMEOUT ? ERROR_TIMEOUT : ERROR_CANCELLED);
    else SetLastError(answer.error);
    return got == WAIT_OBJECT_0 + 1 && answer.error == ERROR_SUCCESS;
}

}  // namespace

bool IsSignedByMicrosoft(void* file, const std::wstring& path, std::string* why) {
    WINTRUST_FILE_INFO fileInfo{sizeof fileInfo};
    fileInfo.pcwszFilePath = path.c_str();
    fileInfo.hFile = file;
    WINTRUST_DATA data{sizeof data};
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;  // a blocked revocation server must not look like a bad file
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &fileInfo;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const LONG trust = WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    bool good = false;
    char text[96];
    if (trust != ERROR_SUCCESS) {
        sprintf_s(text, "its signature is missing or not valid (0x%08lX)", static_cast<unsigned long>(trust));
        *why = text;
    } else {
        CRYPT_PROVIDER_DATA* provider = WTHelperProvDataFromStateData(data.hWVTStateData);
        CRYPT_PROVIDER_SGNR* signer = provider ? WTHelperGetProvSignerFromChain(provider, 0, FALSE, 0) : nullptr;
        if (!signer || !signer->pChainContext || signer->csCertChain == 0 || !signer->pasCertChain[0].pCert) {
            *why = "its signer could not be read";
        } else {
            CERT_CHAIN_POLICY_PARA policy{sizeof policy};
            policy.dwFlags = MICROSOFT_ROOT_CERT_CHAIN_POLICY_CHECK_APPLICATION_ROOT_FLAG;
            CERT_CHAIN_POLICY_STATUS status{sizeof status};
            const bool asked = CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_MICROSOFT_ROOT,
                                                                signer->pChainContext, &policy, &status) != FALSE;
            char organization[] = szOID_ORGANIZATION_NAME;
            wchar_t name[128] = {};
            CertGetNameStringW(signer->pasCertChain[0].pCert, CERT_NAME_ATTR_TYPE, 0, organization, name,
                               ARRAYSIZE(name));
            if (!asked || status.dwError != 0) {
                sprintf_s(text, "its certificate does not come from Microsoft's root (0x%08lX)", status.dwError);
                *why = text;
            } else if (wcscmp(name, L"Microsoft Corporation") != 0) {
                *why = "it is signed by \"" + Utf8(name) + "\", not by Microsoft Corporation";
            } else {
                good = true;
            }
        }
    }
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    return good;
}

RuntimeSetup::RuntimeSetup() : cancel_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}

RuntimeSetup::~RuntimeSetup() {
    Cancel();
    if (thread_.joinable()) thread_.join();
    if (cancel_) CloseHandle(cancel_);
}

void RuntimeSetup::Start(bool dotNet, bool appRuntime, void* owner, bool checkOnly) {
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (!cancel_ || progress_.step != Step::Idle || (!dotNet && !appRuntime)) return;
        progress_ = {};
        progress_.step = Step::Downloading;
        cancelled_ = false;
        ResetEvent(cancel_);
    }
    if (thread_.joinable()) thread_.join();  // the last run, which has ended
    thread_ = std::thread([=, this] { Run(dotNet, appRuntime, owner, checkOnly); });
}

bool RuntimeSetup::Cancel() {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (progress_.step != Step::Downloading) return false;
    cancelled_ = true;
    SetEvent(cancel_);
    return true;
}

RuntimesProgress RuntimeSetup::Progress() {
    const std::lock_guard<std::mutex> lock(mutex_);
    return progress_;
}

void RuntimeSetup::SetStep(Step step) {
    const std::lock_guard<std::mutex> lock(mutex_);
    progress_.step = step;
}

Result RuntimeSetup::Download(int which, const std::wstring& path) {
    wchar_t host[128] = {}, object[256] = {};
    URL_COMPONENTS parts{sizeof parts};
    parts.lpszHostName = host;
    parts.dwHostNameLength = ARRAYSIZE(host);
    parts.lpszUrlPath = object;
    parts.dwUrlPathLength = ARRAYSIZE(object);
    if (!WinHttpCrackUrl(kPackages[which].address, 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS) {
        Log("runtimes: %s: the address is not an https one", kPackages[which].name);
        return Result::DownloadFailed;
    }
    Answer answer;  // these two outlive the request
    std::vector<BYTE> buffer(256 * 1024);
    HINTERNET session = nullptr, connection = nullptr, request = nullptr;
    HANDLE file = INVALID_HANDLE_VALUE;
    const char* at = "open a connection";
    DWORD status = 0;
    uint64_t size = 0, got = 0;
    Result result = Result::DownloadFailed;
    do {
        if (!answer.ready || !answer.closed) break;
        session = WinHttpOpen(L"CameraTunnel", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
        if (!session) break;
        WinHttpSetTimeouts(session, 15'000, 15'000, 30'000, 30'000);
        connection = WinHttpConnect(session, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
        if (!connection) break;
        const HINTERNET opened = WinHttpOpenRequest(connection, L"GET", object, nullptr, WINHTTP_NO_REFERER,
                                                    WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
        if (!opened) break;
        // `request` is set only once closing it will be answered.
        DWORD_PTR context = reinterpret_cast<DWORD_PTR>(&answer);
        if (WinHttpSetStatusCallback(opened, OnAnswer,
                                     WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES,
                                     0) == WINHTTP_INVALID_STATUS_CALLBACK ||
            !WinHttpSetOption(opened, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof context)) {
            WinHttpCloseHandle(opened);
            break;
        }
        request = opened;
        // Microsoft's short address leads on to the file; never to plain http.
        DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
        if (!WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &redirects, sizeof redirects)) break;
        at = "ask for the file";
        if (!Answered(WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0,
                                         context),
                      answer, cancel_) ||
            !Answered(WinHttpReceiveResponse(request, nullptr), answer, cancel_)) {
            break;
        }
        DWORD length = sizeof status;
        wchar_t number[32] = {};
        if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &status, &length, WINHTTP_NO_HEADER_INDEX) ||
            status != HTTP_STATUS_OK) {
            break;
        }
        at = "read the file's size";
        length = sizeof number;
        if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, number,
                                 &length, WINHTTP_NO_HEADER_INDEX)) {
            break;
        }
        size = _wcstoui64(number, nullptr, 10);
        if (size == 0 || size > kMostBytes) break;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            progress_.size[which] = size;
        }
        file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            at = "create the file";
            result = Result::NotSaved;
            break;
        }
        at = "download the file";
        while (got < size) {
            if (!Answered(WinHttpReadData(request, buffer.data(), static_cast<DWORD>(buffer.size()), nullptr),
                          answer, cancel_) ||
                answer.bytes == 0 || got + answer.bytes > size) {
                break;
            }
            DWORD written = 0;
            if (!WriteFile(file, buffer.data(), answer.bytes, &written, nullptr) || written != answer.bytes) {
                at = "write the file";
                result = Result::NotSaved;
                break;
            }
            got += written;
            const std::lock_guard<std::mutex> lock(mutex_);
            progress_.got[which] = got;
        }
        if (got == size) result = Result::None;
    } while (false);
    const DWORD error = GetLastError();
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    if (request) {
        WinHttpCloseHandle(request);
        WaitForSingleObject(answer.closed, INFINITE);  // until then WinHTTP may use the buffer and `answer`
    }
    if (connection) WinHttpCloseHandle(connection);
    if (session) WinHttpCloseHandle(session);
    if (result != Result::None && !cancelled_) {
        Log("runtimes: %s: could not %s (error %lu, HTTP status %lu, %llu of %llu bytes)", kPackages[which].name,
            at, error, status, static_cast<unsigned long long>(got), static_cast<unsigned long long>(size));
    }
    return cancelled_ ? Result::None : result;
}

// Opens the downloaded file so that others may read it, as starting it does,
// but not write, replace or delete it. An antivirus program may have it open
// for a moment just after it was written.
void* RuntimeSetup::Hold(int which, const std::wstring& path) {
    for (int attempt = 0;; ++attempt) {
        const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                        FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) return file;
        const DWORD error = GetLastError();
        if ((error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED) || attempt == 100) {
            Log("runtimes: %s: the downloaded file cannot be opened (error %lu)", kPackages[which].name, error);
            return file;
        }
        if (WaitForSingleObject(cancel_, 100) == WAIT_OBJECT_0) return file;
    }
}

void RuntimeSetup::Run(bool dotNet, bool appRuntime, void* owner, bool checkOnly) {
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));
    const bool wanted[2] = {dotNet, appRuntime};
    std::wstring paths[2];
    HANDLE held[2] = {INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE};
    Result results[2] = {};
    DWORD codes[2] = {};

    // Everything is downloaded and checked before anything is started, so a
    // failure here concerns every runtime asked for.
    std::optional<DownloadFolder> folder(std::in_place);
    Result failed = Result::None;
    if (!folder->Good()) {
        Log("runtimes: no folder for the download could be made");
        failed = Result::NotSaved;
    }
    for (int i = 0; i < 2 && failed == Result::None && !cancelled_; ++i) {
        if (!wanted[i]) continue;
        failed = Download(i, folder->PathOf(i));
        if (failed != Result::None || cancelled_) break;
        held[i] = Hold(i, folder->PathOf(i));
        std::string why;
        if (held[i] == INVALID_HANDLE_VALUE) {
            failed = Result::NotSaved;
            continue;
        }
        paths[i] = folder->InstallerPath(i, held[i]);
        if (paths[i].empty()) {
            Log("runtimes: %s: not started, because the download folder leads somewhere else now",
                kPackages[i].name);
            failed = Result::NotSaved;
            continue;
        }
        if (!IsSignedByMicrosoft(held[i], paths[i], &why)) {
            Log("runtimes: %s: the downloaded file was deleted and not started: %s", kPackages[i].name, why.c_str());
            failed = Result::NotMicrosoft;
        } else {
            Log("runtimes: %s: downloaded, signed by Microsoft", kPackages[i].name);
        }
    }
    bool go = false;
    {
        // From here Cancel has no effect.
        const std::lock_guard<std::mutex> lock(mutex_);
        go = failed == Result::None && !cancelled_;
        if (go) progress_.step = dotNet && !checkOnly ? Step::Approval : Step::Installing;
    }

    for (int i = 0; i < 2; ++i) {
        if (!wanted[i]) continue;
        if (!go) {
            results[i] = cancelled_ ? Result::None : failed;
            continue;
        }
        results[i] = Result::Done;
        if (checkOnly) continue;
        // One that fails does not keep the other from being installed.
        const bool ran = RunInstaller(i, paths[i], static_cast<HWND>(owner), [this] { SetStep(Step::Installing); },
                                      &codes[i]);
        SetStep(Step::Installing);
        if (!ran && codes[i] == ERROR_CANCELLED) {
            results[i] = Result::Declined;
            Log("runtimes: %s: the administrator prompt was not approved", kPackages[i].name);
        } else if (!ran || !IsSuccess(i, codes[i])) {
            results[i] = Result::InstallerFailed;
            Log("runtimes: %s: the installer %s (0x%08lX)", kPackages[i].name, ran ? "failed" : "did not start",
                codes[i]);
        } else {
            Log("runtimes: %s: the installer finished (%lu)", kPackages[i].name, codes[i]);
        }
    }

    for (const HANDLE file : held) {
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    }
    folder.reset();  // deletes the downloads
    if (com) CoUninitialize();

    const std::lock_guard<std::mutex> lock(mutex_);
    progress_.step = Step::Idle;
    for (int i = 0; i < 2; ++i) {
        progress_.result[i] = results[i];
        progress_.code[i] = codes[i];
    }
}

}  // namespace cameratunnel
