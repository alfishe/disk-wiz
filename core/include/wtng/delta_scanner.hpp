// delta_scanner.hpp — Types for Delta Scanning (TDD).
#pragma once

#include "wtng/types.hpp"
#include <string_view>

namespace wtng {

enum class DeltaAction {
    Added,
    Modified,
    Deleted,
    Renamed
};

struct DeltaEvent {
    DeltaAction action;
    std::string path;
    std::string old_path;    // Used only for Renamed        // Absolute path of the changed object

    std::uint64_t logical = 0;
    std::uint64_t allocated = 0;
    std::int64_t mtime_unix = 0;
    NodeFlags flags = NodeFlags::None;
    std::uint32_t added = 0;
    Sharing sharing{};
    std::uint64_t number = 0;   // of the file, where the epoch has Arrivals; else 0
};

class DeltaBatchSink {
public:
    virtual ~DeltaBatchSink() = default;
    virtual void emit_delta(const DeltaEvent& ev) = 0;
    // After the last event, if the history can say it: the checkpoint up to which everything was told. The system may know of
    // later changes that it did not hand out yet; the next catch-up has to begin here, or it never hears of them.
    virtual void reached(const std::string& checkpoint) { (void)checkpoint; }
};

// What a catch-up tells that it is doing.
inline constexpr const char* kReadingHistory = "Step 1 of 4: reading what changed";
inline constexpr const char* kCheckingOpenFiles = "Step 2 of 4: checking files in use";
inline constexpr const char* kComparingFolders = "Step 3 of 4: comparing changed folders";
inline constexpr const char* kSavingCatchUp = "Step 4 of 4: saving the result";
inline constexpr const char* kReadingAgain = "No complete history of changes: reading everything again";

struct DeltaEstimate {
    std::uint64_t events = 0;
    std::uint64_t estimated_bytes_changed = 0;
};

} // namespace wtng
