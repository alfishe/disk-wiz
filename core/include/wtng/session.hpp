// session.hpp — the public engine API a shell or the CLI uses (TDD 00 §2, ADR-2).
#pragma once

#include "wtng/file_store.hpp"
#include "wtng/delta_scanner.hpp"
#include "wtng/to_trash.hpp"
#include "wtng/types.hpp"

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace wtng {

// Owns the engine state and the current published epoch. Safe to call from several threads:
// scan, catch_up and apply_* run one at a time; epoch() and estimate_delta() never wait for
// them. A published epoch is never modified, so holders of an EpochPtr need no lock.
class Session {
public:
    Session();
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    // Synchronous scan (the skeleton runs it inline; the production engine threads it —
    // TDD 00 §5.3). Returns ScanError::Ok on success; the epoch is available via epoch().
    // On failure, the previous epoch is left in place and out.error is set.
    ScanError scan(const std::vector<std::filesystem::path>& roots,
                   const ScanOptions& opts, ScanStats& out);

    // Estimates the number of changes and bytes since the epoch's checkpoint.
    ScanError estimate_delta(const std::vector<std::filesystem::path>& roots,
                             const ScanOptions& opts, DeltaEstimate& out);

    // Brings the current epoch up to date: replays the OS change history where there is one,
    // otherwise rescans. `applied_events` is the number of nodes that changed. NoCache if
    // there is no epoch or `roots` is not what it was scanned from. `rescan` is filled in if it rescanned.
    ScanError catch_up(const std::vector<std::filesystem::path>& roots,
                       const ScanOptions& opts, uint32_t& applied_events, ScanStats* rescan = nullptr);

    // The step of catch_up after the OS reported `changed` (absolute paths): re-read those
    // places on disk and publish the patched epoch.
    ScanError apply_changed_paths(std::span<const std::string> changed,
                                  const std::string& new_checkpoint,
                                  std::uint32_t& applied_events);

    // Publish a copy of the current epoch with these deltas applied (paths start with the
    // root's name). Returns NoCache if there is no current epoch to patch.
    ScanError apply_delta(std::vector<DeltaEvent>& deltas,
                          const std::string& new_checkpoint);

    // Moves a node of `seen`, a snapshot of this session, to the trash (to_trash.hpp) and publishes a
    // snapshot without it.
    Trashed trash(const FileStoreEpoch& seen, NodeId);

    // The most recently published immutable snapshot, or nullptr before the first scan.
    EpochPtr epoch() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// The one name of a root, whatever links and dots lead to it: what epochs, saved scans and the history go by.
std::filesystem::path canonical_root(const std::filesystem::path&);

} // namespace wtng
