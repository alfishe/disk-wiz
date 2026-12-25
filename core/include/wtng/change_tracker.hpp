// change_tracker.hpp — "what changed under this directory since then", for platforms whose
// scanners keep no history of their own: the NTFS USN journal and Linux inotify.
#pragma once

#include "wtng/delta_scanner.hpp"
#include "wtng/types.hpp"

#include <filesystem>
#include <stop_token>
#include <string>

namespace wtng {

class ChangeTracker {
public:
    virtual ~ChangeTracker() = default;

    // A token for "now"; taken before a scan so that changes made during it are replayed.
    // Empty when changes under `root` cannot be tracked.
    virtual std::string checkpoint(const std::filesystem::path& root) = 0;

    // Emits the absolute path of everything that may have changed since `checkpoint`. The
    // paths are hints: the caller reads the current state from disk. NoCache when the history
    // does not reach back that far or has gaps, so only a rescan is right.
    virtual ScanError changes(const std::filesystem::path& root, const std::string& checkpoint,
                              DeltaBatchSink& sink, std::stop_token cancel) = 0;
};

// The tracker of this platform, or null where the scanners keep their own history (macOS).
ChangeTracker* platform_change_tracker();

} // namespace wtng
