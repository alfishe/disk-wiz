// scan_capability.cpp — the pure scan-tier decision, plus the non-Windows platform probes.
// (The Windows probes live in platform/win/win_capability.cpp.)
#include "wtng/scan_capability.hpp"

#include "wtng/disk_space.hpp"   // lies_below

#if !defined(_WIN32)
#  include <unistd.h>
#endif
#if defined(__APPLE__)
#  include <cerrno>
#  include <cstdlib>
#  include <fcntl.h>
#endif

namespace wtng {

ScanAssessment assess_scan(bool fast_capable_fs, bool can_open_raw, bool elevated) {
    ScanAssessment a;
    if (fast_capable_fs && can_open_raw) {
        a.tier = ScanTier::Fast;
        a.elevation_would_help = false;
        a.reason = "fast raw scan available";
    } else if (fast_capable_fs && !elevated) {
        a.tier = ScanTier::Fallback;
        a.elevation_would_help = true;
        a.reason = "the fast scan needs administrator rights";
    } else if (fast_capable_fs) {
        a.tier = ScanTier::Fallback;
        a.elevation_would_help = false;          // already elevated but still can't open raw
        a.reason = "fast scan unavailable; using the portable walker";
    } else {
        a.tier = ScanTier::Fallback;
        a.elevation_would_help = false;
        a.reason = "this filesystem has no raw fast path; using the portable walker";
    }
    return a;
}

ScanAssessment assess_target(const ScanTarget& target) {
    const FastScanStatus st = platform_fast_scan_status(target);
    return assess_scan(st.fast_capable_fs, st.can_open_raw, platform_is_elevated());
}

#if !defined(_WIN32)
// On Linux/macOS the portable walker is the primary path and needs no elevation prompt in the
// GUI; the privileged accelerators (bulkstat, tree-search) are opt-in and handled elsewhere.
bool platform_is_elevated() { return ::geteuid() == 0; }
FastScanStatus platform_fast_scan_status(const ScanTarget&) { return {}; }
#endif

bool meets_guarded_folders(std::string_view root, std::string_view home) {
    constexpr std::string_view kData = "/System/Volumes/Data";     // the same folders under their other name
    const auto plain = [&](std::string_view p) {
        if (p == kData || lies_below(p, kData)) p.remove_prefix(kData.size());
        while (p.ends_with('/')) p.remove_suffix(1);
        return p;                                                  // "" is the whole disk
    };
    root = plain(root);
    home = plain(home);
    if (root.empty() || lies_below(kData, root)) return true;
    if (home.empty()) return false;
    if (root == home || lies_below(home, root)) return true;
    const std::string library = std::string(home) + "/Library";
    return root == library || lies_below(root, library);
}

#if defined(__APPLE__)
bool meets_guarded_folders(const std::filesystem::path& root) {
    std::error_code ec;
    const std::filesystem::path real = std::filesystem::canonical(root, ec);     // "/Volumes/Macintosh HD" is a link to /
    const char* const home = std::getenv("HOME");
    return meets_guarded_folders(ec ? root.native() : real.native(), home ? home : "");
}
bool has_full_disk_access() {
    // Only Full Disk Access opens this file, and macOS refuses it without asking anybody. A file that is not there tells nothing.
    const int fd = ::open("/Library/Application Support/com.apple.TCC/TCC.db", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return errno != EPERM && errno != EACCES;
    ::close(fd);
    return true;
}
#else
bool meets_guarded_folders(const std::filesystem::path&) { return false; }
bool has_full_disk_access() { return true; }
#endif

} // namespace wtng
