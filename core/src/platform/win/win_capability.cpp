// platform/win/win_capability.cpp — Windows probes for the scan-tier decision (doc 10).
// Read-only: detects the filesystem (no privilege needed) and whether the raw volume can be
// opened right now (needs admin). Never writes anything.
#include "wtng/scan_capability.hpp"

#include <windows.h>
#include <winioctl.h>

#include <filesystem>
#include <string>

namespace wtng {

bool platform_is_elevated() {
    HANDLE token = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION el{}; DWORD got = 0;
    const bool ok = ::GetTokenInformation(token, TokenElevation, &el, sizeof(el), &got) != 0;
    ::CloseHandle(token);
    return ok && el.TokenIsElevated != 0;
}

FastScanStatus platform_fast_scan_status(const ScanTarget& target) {
    FastScanStatus st;
    if (target.roots.empty()) return st;

    const std::wstring root = target.roots.front().root_name().wstring();  // "C:"
    if (root.empty()) return st;

    // (1) Is it NTFS? GetVolumeInformation needs no privilege.
    std::wstring rootPath = root + L"\\";
    wchar_t fsName[MAX_PATH] = {};
    if (::GetVolumeInformationW(rootPath.c_str(), nullptr, 0, nullptr, nullptr, nullptr,
                                fsName, MAX_PATH)) {
        st.fast_capable_fs = (std::wstring(fsName) == L"NTFS");
    }

    // (2) Can we open the raw volume right now (requires admin / SeBackupPrivilege)?
    if (st.fast_capable_fs) {
        const std::wstring dev = L"\\\\.\\" + root;
        HANDLE h = ::CreateFileW(dev.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            NTFS_VOLUME_DATA_BUFFER vd{}; DWORD got = 0;
            st.can_open_raw = ::DeviceIoControl(h, FSCTL_GET_NTFS_VOLUME_DATA, nullptr, 0,
                                                &vd, sizeof vd, &got, nullptr) != 0;
            ::CloseHandle(h);
        }
    }
    return st;
}

} // namespace wtng
