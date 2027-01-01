// history.hpp — how large the directories were at earlier hours and days, to tell what grew (doc 18 §5.2).
//
// One small file per point: the totals, and every directory and file above a threshold. A comparison is
// always between such a point and a snapshot at hand.
#pragma once

#include "wtng/classify.hpp"
#include "wtng/closed.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace wtng {

struct HistoryPoint {
    std::string root;           // UTF-8
    std::int64_t taken = 0;     // Unix time of the snapshot
    std::string backend;
    std::optional<std::uint64_t> unreadable;    // directories that the scan could not list; not in older points
    // Those directories and why, by path. make_point() leaves it empty, as it reads no disk; not in points of before
    // 0.1.5. No more than kMaxClosed: `unreadable` is the number of all.
    std::vector<ClosedFolder> closed;
    std::uint64_t smallest = 0; // directories below this size are not in `directories`
    std::map<std::string, std::uint64_t> categories;    // id -> allocated bytes
    // Allocated bytes by the path below the root, components joined by '/'; the root is "". If a
    // directory is here, so are all above it.
    std::map<std::string, std::uint64_t> directories;
    // The same for single files of at least `smallest_file`, which is 0 if they were not kept.
    std::uint64_t smallest_file = 0;
    std::map<std::string, std::uint64_t> files;
};

// The version of the file of a state, which is in it and in the name of its folder. A file of another one is not read.
inline constexpr int kHistoryVersion = 2;
inline constexpr std::size_t kMaxClosed = 5000;

// The text of a file; nothing if it is damaged or of another version.
std::optional<HistoryPoint> parse_point(const std::string& text);
HistoryPoint make_point(const FileStoreEpoch&, const Labels&, std::string root, std::int64_t taken, std::string backend);

// The files. Thread-safe. What cannot be read counts as not there.
class History {
public:
    explicit History(std::filesystem::path dir) : dir_(std::move(dir)) {}

    std::vector<std::int64_t> times(const std::string& root) const;   // ascending
    // Whether a snapshot of this time would add something: none is stored within `apart` seconds of it. By the hour, so
    // that what was deleted or grew "in the last six hours" has an answer.
    static constexpr std::int64_t kHourApart = 50 * 60;
    bool wants(const std::string& root, std::int64_t taken, std::int64_t apart = kHourApart) const;
    // Also drops what is too dense: after 48 hours one point a day stays, after 35 days one a week, after 400 days one
    // in 30 days.
    // True if the point is there, also if another thread or program has just stored it. A point of a root and a time
    // is stored once: one that is there stays as it is, on every system.
    bool save(const HistoryPoint&) const;
    // The state closest to `wanted` and not after it, else the first one after it; always before `limit`.
    // Of `path` itself or of a directory above it for which `covers` holds, with that directory.
    std::optional<std::pair<HistoryPoint, std::filesystem::path>>
    nearest(const std::filesystem::path& path, std::int64_t wanted, std::int64_t limit,
            const std::function<bool(const std::filesystem::path& root)>& covers) const;
    std::optional<HistoryPoint> load(const std::string& root, std::int64_t taken) const;

private:
    std::filesystem::path place_of(const std::string& root) const;
    void remove_older_versions(const std::filesystem::path& place) const;
    const std::filesystem::path dir_;
    mutable std::mutex mu_;
};

// The points of `times` (ascending) that are to go, at the time `now`.
std::vector<std::int64_t> superseded(const std::vector<std::int64_t>& times, std::int64_t now);

struct SizeChange {
    std::string path;           // as in HistoryPoint, below the root of the snapshot
    std::int64_t change = 0;    // without what the other changes claim
    std::uint64_t before = 0, now = 0;   // of the whole directory
    bool exists = true;
};
struct Growth {
    std::uint64_t before = 0, now = 0;
    // The deepest directories that hold a fair share of all that moved, 1/(2 * max_places); the rest
    // goes to the directory asked about. They add up to now - before. By change, largest first.
    std::vector<SizeChange> places;
};
// `before_key` is the path of `top` below the root of the point.
Growth compare(const HistoryPoint& before, const std::string& before_key, const FileStoreEpoch&, const Labels&, NodeId top,
               std::size_t max_places);

// The large files below `top` that appeared, grew, shrank or went, by change, largest first. `before`
// is 0 for a file that the point does not have: it was new or smaller than `smallest_file`. A file
// that moved counts as gone and as new. Empty if the point has no files.
std::vector<SizeChange> compare_files(const HistoryPoint& before, const std::string& before_key, const FileStoreEpoch&, NodeId top);

// What the files below `top` took on disk in a point, by node: of those that the point has (they were at least
// `smallest_file` then) and that are still where they were. For SpentQuery::before: a file in it that changed
// counts with what it grew by. `before_key` as in compare().
std::unordered_map<std::uint32_t, std::uint64_t> sizes_before(const HistoryPoint& before, const std::string& before_key,
                                                             const FileStoreEpoch&, NodeId top);

// The same from the history of a snapshot: of the state that is nearest to `since` and not after it. Nothing if
// there is none, or none of its files is still there.
struct EarlierSizes {
    std::unordered_map<std::uint32_t, std::uint64_t> sizes;
    std::int64_t taken = 0;     // of that state
};
std::optional<EarlierSizes> sizes_at(const History&, const FileStoreEpoch&, std::int64_t since);

// Everything that a comparison of a snapshot with an earlier state of it says about one directory.
struct ChangesSince {
    std::int64_t from = 0, to = 0;      // Unix times of the two states
    bool late = false;                  // the history does not go back as far as asked
    // Read in another way: by another backend, or with other rights, as the numbers of unreadable directories
    // tell. The two may not see the same directories.
    bool other_backend = false;
    std::uint64_t smallest_file = 0;
    Growth growth;
    std::vector<SizeChange> grew, shrank;                    // files, the largest change first
    std::vector<std::pair<Category, std::int64_t>> categories;   // of the root only; without those that stayed
};
// Nothing if there is no earlier state. The snapshot has to know its location and time.
std::optional<ChangesSince> changes_since(const History&, const FileStoreEpoch&, const Labels&, NodeId top, std::int64_t since,
                                          std::size_t max_places);
// Keeps the sizes of a snapshot, if the history wants them.
enum class Kept { Failed, Known, Added };
Kept remember(const History&, const FileStoreEpoch&, const Labels&);
// Where a change is in the snapshot; kInvalidNode if it is gone, or if its name could not be kept as it is.
NodeId find_change(const FileStoreEpoch&, const SizeChange&);
// Its path below `top`, whose own changes have none.
std::string name_below(const FileStoreEpoch&, NodeId top, const SizeChange&);

// The path of a directory or file below the root, as the points have it.
std::string history_key(const FileStoreEpoch&, NodeId);
std::string history_key(const std::filesystem::path& relative);

} // namespace wtng
