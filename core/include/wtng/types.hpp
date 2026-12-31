// types.hpp — fundamental value types shared across the engine (see TDD 00 §4, Appendix A).
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>
#include <functional>
#include <stop_token>

namespace wtng {

// Strong typedefs: distinct types so the compiler rejects mixing them up. Zero runtime cost.
enum class NodeId  : std::uint32_t {};
enum class NameRef : std::uint32_t {};
enum class ExtId   : std::uint16_t {};

inline constexpr NodeId kInvalidNode{0xFFFFFFFFu};

constexpr std::uint32_t raw(NodeId  n) { return static_cast<std::uint32_t>(n); }
constexpr std::uint32_t raw(NameRef n) { return static_cast<std::uint32_t>(n); }
constexpr std::uint16_t raw(ExtId   n) { return static_cast<std::uint16_t>(n); }

// A backend's opaque identity for a file, used only as a join key while building the tree.
// May be an NTFS file-reference number, a packed (device, inode), or a path hash.
using FileKey = std::uint64_t;

enum class NodeFlags : std::uint16_t {
    None          = 0,
    Directory     = 1 << 0,
    Symlink       = 1 << 1,
    Sparse        = 1 << 2,
    Compressed    = 1 << 3,
    CountedElsewhere = 1 << 4,   // shares its bytes with another file, and they are counted there
    Placeholder   = 1 << 5,   // cloud-only (OneDrive/iCloud), occupies ~0 bytes locally
    AccessDenied  = 1 << 6,   // a directory that could not be read: what is in it is missing
    MountPoint    = 1 << 7,
    Tombstone     = 1 << 8,   // marked for deletion during delta apply; compacted afterwards
    Executable    = 1 << 9,   // a file that somebody may run, where the file system keeps such rights (not Windows)
};

constexpr NodeFlags operator|(NodeFlags a, NodeFlags b) {
    return static_cast<NodeFlags>(static_cast<std::uint16_t>(a) | static_cast<std::uint16_t>(b));
}
constexpr NodeFlags operator&(NodeFlags a, NodeFlags b) {
    return static_cast<NodeFlags>(static_cast<std::uint16_t>(a) & static_cast<std::uint16_t>(b));
}
constexpr NodeFlags& operator|=(NodeFlags& a, NodeFlags b) { a = a | b; return a; }
constexpr bool any(NodeFlags f) { return static_cast<std::uint16_t>(f) != 0; }
constexpr bool has(NodeFlags set, NodeFlags bit) { return any(set & bit); }

// A Unix time as the 32 bits the store keeps for "added": 0 is "not known", so is anything before
// 1970; good until 2106.
constexpr std::uint32_t added_seconds(std::int64_t unix_seconds) {
    if (unix_seconds <= 0) return 0;
    return unix_seconds < 0xFFFFFFFFll ? static_cast<std::uint32_t>(unix_seconds) : 0xFFFFFFFFu;
}
// Both known and not the same.
constexpr bool added_differs(std::uint32_t a, std::uint32_t b) { return a != 0 && b != 0 && a != b; }

// What a scanner may say about a file; CountedElsewhere is for the model to decide.
constexpr NodeFlags reported(NodeFlags f) { return static_cast<NodeFlags>(static_cast<std::uint16_t>(f) & ~static_cast<std::uint16_t>(NodeFlags::CountedElsewhere)); }

// Files that occupy the same bytes on the disk: the names of one hard-linked file, clones on APFS, btrfs, xfs and ReFS.
struct Sharing {
    std::uint64_t group = 0;    // the same for files that share; 0: shares nothing
    bool guessed = false;       // the system did not say that it shares, only a second of the group tells

    // Hard links by the identity of the file, clones by the id that the system gives them. Clones of
    // one id have all their bytes in common: the first write to one gives it another id.
    static constexpr std::uint64_t group_of(std::uint64_t device, std::uint64_t id, std::uint64_t kind) {
        std::uint64_t x = id * 0x9E3779B97F4A7C15ull + device * 0xC2B2AE3D27D4EB4Full + kind;
        x = (x ^ (x >> 31)) * 0xBF58476D1CE4E5B9ull;
        x ^= x >> 29;
        return x ? x : 1;
    }
    static constexpr Sharing hard_link(std::uint64_t device, std::uint64_t inode) { return {group_of(device, inode, 1), false}; }
    bool operator==(const Sharing&) const = default;
};

// One record per filesystem object, produced by a scanner backend (TDD 00 §5.2).
// Trivially copyable; names travel alongside in the batch, not inline.
struct FileEvent {
    FileKey       id = 0;          // backend-opaque identity (join key)
    FileKey       parent_id = 0;   // same identity space; the root names itself
    std::uint64_t logical = 0;     // logical size, bytes
    std::uint64_t allocated = 0;   // on-disk size, bytes
    std::int64_t  mtime_unix = 0;  // last-modified, seconds since the Unix epoch
    NodeFlags     flags = NodeFlags::None;
    std::uint16_t name_len = 0;    // bytes of name (in the batch's name blob)
    std::uint32_t added = 0;       // when it appeared here, see added_seconds()
    Sharing       sharing{};       // `allocated` is the whole size all the same
    // Only from a system where moving a file sets `added`: when the file says it was made, and its number, which rises
    // with each new file (0: `id` is that number). The builder then finds out which were only moved (arrivals.hpp).
    // Not of a file with several names: each of them came in its own time.
    std::uint32_t created = 0;
    std::uint64_t number = 0;
};

// ---- scan inputs / outputs ------------------------------------------------------------

struct ScanTarget {
    std::vector<std::filesystem::path> roots;   // directories or a volume root
    bool one_filesystem = false;                // do not cross mount points
};

// How far a scan is, for whoever shows it: written by the scan, read at any time from any thread.
struct ScanProgress {
    std::atomic<std::uint64_t> files{0}, dirs{0}, bytes{0};    // bytes on the disk; what is shared counts each time
    std::atomic<bool> read{false};                             // all is read; the snapshot is being put together

    void restart() { files = 0; dirs = 0; bytes = 0; read = false; }
};

struct ScanOptions {
    bool prefer_raw = true;        // use the fastest privileged backend if available
    bool follow_symlinks = false;
    bool dedup_hardlinks = true;
    std::string scanner_override = ""; // Override backend routing if non-empty (e.g. "mac-getattr")
    bool use_cache = true;         // begin with the result that was saved, if there is one
    bool cache_only = false;
    // Save the result, and what later brings it up to date, for the next run. Off in a program that only measures
    // or compares: it leaves nothing in the folder of the user.
    bool save_cache = true;
    // Keep a change history where the platform has none of its own (USN journal, inotify),
    // so that catch-up need not rescan. Pointless in a process that scans once and exits.
    bool track_changes = true;
    std::string checkpoint = "";       // Base checkpoint ID for delta scanning
    std::string previous_checkpoint = "";
    // `msg` names what is being done, `current` counts within it and begins anew with the next step. `total` is 0 where nobody
    // knows it, and may be an estimate that changes.
    std::function<void(uint32_t current, uint32_t total, const char* msg)> progress_cb = nullptr;
    ScanProgress* progress = nullptr;  // outlives the scan
    std::stop_token cancel;            // ends a scan or catch-up early with Cancelled
};

struct ScanStats {
    std::uint64_t files = 0;
    std::uint64_t dirs = 0;
    std::uint64_t bytes_logical = 0;
    std::uint64_t bytes_allocated = 0;
    std::uint64_t anomalies = 0;
    std::uint64_t unreadable = 0;   // directories
    double        wall_ms = 0.0;
    std::int64_t  taken_unix = 0;   // when the disk was read: for a cached snapshot, when it was saved
    std::string   backend;          // which Scanner ran, for diagnostics/UI
    std::string   error;            // non-empty when the scan did not complete successfully
};

// ---- errors (returned on the hot path, not thrown) ------------------------------------

enum class ScanError {
    Ok,
    AccessDenied,
    NotSupported,
    Cancelled,
    Io,
    TooManyAnomalies,
    NoCache,
    Unsupported,       // scanner does not support this operation (e.g. delta scan)
};

const char* to_string(ScanError);

} // namespace wtng
