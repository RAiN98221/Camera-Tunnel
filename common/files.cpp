#include "common/files.h"

#include "common/protocol.h"

#include <windows.h>

#include <vector>

namespace cameratunnel {

bool SameFile(const std::wstring& a, const std::wstring& b) {
    if (a.empty() || b.empty()) return false;
    const auto open = [](const std::wstring& path) {
        return CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    };
    const HANDLE first = open(a);
    const HANDLE second = first == INVALID_HANDLE_VALUE ? INVALID_HANDLE_VALUE : open(b);
    BY_HANDLE_FILE_INFORMATION one{}, two{};
    const bool same = second != INVALID_HANDLE_VALUE && GetFileInformationByHandle(first, &one) &&
                      GetFileInformationByHandle(second, &two) &&
                      one.dwVolumeSerialNumber == two.dwVolumeSerialNumber &&
                      one.nFileIndexHigh == two.nFileIndexHigh &&
                      one.nFileIndexLow == two.nFileIndexLow;
    if (second != INVALID_HANDLE_VALUE) CloseHandle(second);
    if (first != INVALID_HANDLE_VALUE) CloseHandle(first);
    return same;
}

uint32_t FileVersionNumber(const std::wstring& path) {
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &ignored);
    if (size == 0 || size > 1024 * 1024) return 0;
    std::vector<BYTE> data(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) return 0;
    VS_FIXEDFILEINFO* info = nullptr;
    UINT length = 0;
    if (!VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &length) || !info ||
        length < sizeof *info) {
        return 0;
    }
    return VersionNumber(HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS),
                         HIWORD(info->dwFileVersionLS));
}

}  // namespace cameratunnel
