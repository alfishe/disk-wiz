// scan_capability.hpp — decide whether a scan can use the fast (possibly privileged) engine,
// and whether elevating would help (doc 10, TDD 01 §2). The decision logic is a pure function
// so it is unit-tested; the per-OS probes that feed it are implemented per platform.
#pragma once

#include "wtng/types.hpp"

#include <filesystem>
#include <string>
#include <string_view>

namespace wtng {

enum class ScanTier { Fast, Fallback };

struct ScanAssessment {
    ScanTier    tier = ScanTier::Fallback;     // which engine would run right now
    bool        elevation_would_help = false;  // Fast is possible but needs rights we lack
    std::string reason;                        // short, user-facing explanation
};

// Pure decision logic (unit-tested):
//   fast_capable_fs — the target's filesystem has a fast raw path (e.g. NTFS on Windows)
//   can_open_raw    — we can open the raw device right now (have the rights / it's accessible)
//   elevated        — the current process is elevated/root
ScanAssessment assess_scan(bool fast_capable_fs, bool can_open_raw, bool elevated);

// ---- per-OS probes (implemented per platform) ----
bool platform_is_elevated();
struct FastScanStatus { bool fast_capable_fs = false; bool can_open_raw = false; };
FastScanStatus platform_fast_scan_status(const ScanTarget&);

// Convenience: assess the given target on this machine right now.
ScanAssessment assess_target(const ScanTarget&);

// ---- Full Disk Access (macOS) ----
// Without it macOS asks the user about every guarded folder that a scan comes to: Desktop, Documents, Downloads,
// photos, the data of other programs. So a program finds out before the scan and asks for all of it at once.

// Whether a scan of `root` comes to several such folders. By the text alone; '/' as separator.
bool meets_guarded_folders(std::string_view root, std::string_view home);
bool meets_guarded_folders(const std::filesystem::path& root);     // for the user of this process; false on other systems
// Whether this process has it, without a question to the user. True on other systems.
bool has_full_disk_access();

} // namespace wtng
