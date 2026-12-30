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

struct DeltaEstimate {
    std::uint64_t events = 0;
    std::uint64_t estimated_bytes_changed = 0;
};

} // namespace wtng
