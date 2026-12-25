// scanner.hpp — the Scanner interface every platform backend implements (TDD 00 §5.1).
#pragma once

#include "wtng/types.hpp"
#include "wtng/delta_scanner.hpp"

#include <functional>
#include <memory>
#include <stop_token>
#include <string_view>

namespace wtng {

struct ScannerCaps {
    bool needs_elevation = false;
    bool whole_volume_only = false;
    bool reports_allocated = true;
    bool reports_hardlinks = false;
};

// Where a backend sends discovered files. The session implementation forwards these into a
// StoreBuilder. Backends call emit() once per filesystem object.
class BatchSink {
public:
    virtual ~BatchSink() = default;
    virtual void emit(const FileEvent&, std::string_view name) = 0;
    // A directory emitted before could not be listed, or not to the end. Not for one that is gone.
    virtual void unreadable(FileKey) {}
};

class Scanner {
public:
    virtual ~Scanner() = default;
    virtual ScannerCaps capabilities() const noexcept = 0;
    virtual std::string_view name() const noexcept = 0;

    // Runs a full scan to completion or cancellation, emitting events through `sink`.
    virtual ScanError scan(const ScanTarget&, const ScanOptions&,
                           BatchSink& sink, std::stop_token cancel) = 0;

    // Returns the current OS checkpoint ID for the target.
    virtual std::string get_current_checkpoint(const ScanTarget&) = 0;

    // Estimates the number of changes and bytes since the given checkpoint.
    virtual ScanError estimate_delta(const ScanTarget&, const ScanOptions&, DeltaEstimate&) = 0;

    // Emits one DeltaEvent per changed path since the given checkpoint. Only `path` (absolute)
    // is meaningful: the session reads the current state from disk itself. NoCache or
    // Unsupported make the session fall back to a full rescan.
    virtual ScanError scan_delta(const ScanTarget&, const ScanOptions&,
                                 DeltaBatchSink& sink, std::stop_token cancel) = 0;
};

// Picks the best available backend for a target. On each platform it prefers the fast,
// possibly-privileged engine and falls back to the portable walker (TDD 00 §5.1, doc 04).
std::unique_ptr<Scanner> make_scanner(const ScanTarget&, const ScanOptions&);

// The always-available portable walker (std::filesystem). Also the differential-test oracle.
std::unique_ptr<Scanner> make_generic_walker();

} // namespace wtng
