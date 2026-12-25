// disk_space.hpp — what the disk of a scanned folder holds besides the files of the snapshot:
// swap, and all that the scan did not see.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wtng {

// A file in which the system keeps memory: swap, or the contents of the memory during sleep.
struct SwapFile {
    std::string   path;
    std::uint64_t bytes = 0;     // on the disk
    bool          listed = false;   // below the root, so a scan has it among the files
};

struct DiskSpace {
    std::uint64_t total = 0, free = 0;
    bool          whole = false;    // the root is that of a file system, not a folder in one
    std::vector<SwapFile> swap;     // only what lies on the same disk

    std::uint64_t swap_bytes(bool listed) const {
        std::uint64_t sum = 0;
        for (const SwapFile& f : swap) sum += f.listed == listed ? f.bytes : 0;
        return sum;
    }
    // Taken by neither the files of the snapshot nor swap: other volumes of the same APFS container,
    // snapshots, folders that could not be read, the file system itself. 0 if only a folder was
    // scanned: then nobody knows.
    std::uint64_t unseen(std::uint64_t files) const {
        const std::uint64_t used = total > free ? total - free : 0, known = files + swap_bytes(false);
        return whole && used > known ? used - known : 0;
    }
};

// Of the disk that holds `root`, now. Empty if the system does not tell.
std::optional<DiskSpace> disk_space(const std::filesystem::path& root);

// How large a disk is and how much of it is free, for everybody (`free`) and for this user (`available`: less under a
// quota, or where a part is kept for root).
struct DiskSize {
    std::uint64_t total = 0, free = 0, available = 0;
    std::uint64_t used() const { return total - free; }
};
// Of the disk that holds `path`. Empty if the system does not tell, or tells of no size.
std::optional<DiskSize> disk_size(const std::filesystem::path& path);

// What Windows tells, as one answer. Under a quota the total it gives a user is the quota, not the disk, while the free
// space beside it is that of the disk: taken together, more can be free than there is. `actual_total` and
// `actual_free` are of the disk itself, where the system has the call that tells them (Windows 10 1809).
DiskSize size_under_quota(std::uint64_t caller_total, std::uint64_t caller_available, std::uint64_t disk_free,
                          std::optional<std::uint64_t> actual_total = {}, std::optional<std::uint64_t> actual_free = {});

// What takes space on a disk and is in no folder that a scan reads, as far as the system tells a plain user. It names
// parts of DiskSpace::unseen(); what it cannot name stays a number.
struct Hidden {
    enum class What {
        Volume,         // macOS: another volume of the same APFS container (Preboot, Recovery, Update); `name` is its mount
        Snapshots,      // macOS: local snapshots of Time Machine; `count` of them, `name` is the newest; no size without more rights
        Purgeable,      // macOS: what the system frees by itself when space is needed; partly files that the scan has
        Subvolume,      // Linux: the same file system mounted at `name` as well (a subvolume of btrfs); no size of its own
        OpenDeleted,    // Linux: `count` files that were deleted while a program of this user holds them open
        FileTable,      // Windows: the file table of NTFS, where the scan did not read it as a file
    };
    What          what = What::Volume;
    std::string   name;         // UTF-8
    std::uint64_t bytes = 0;    // 0: the system does not tell
    std::uint32_t count = 0;
    bool          among_files = false;      // counted by a scan too, at least in part: not to be added to the files
};
// For the disk that holds `root`, when `root` is that of a file system; else nothing. `table_read`: the scan read the
// file table of NTFS, so the table and the other system files are among its files.
std::vector<Hidden> hidden_on_disk(const std::filesystem::path& root, bool table_read = false);
// One line of words for it, with the size if there is one: "Other volume of the disk: /Volumes/Recovery, 1.20 GB".
std::string in_words(const Hidden&);
std::string_view id_of(Hidden::What);       // "volume", "snapshots", "purgeable", "subvolume", "open_deleted", "file_table"

// Parts of it, on their own for the tests.
// "/dev/disk3" of "/dev/disk3s1s1": macOS volumes with the same one share an APFS container. Empty for other names.
std::string_view container_of(std::string_view device);
// What the system would free by itself: what is free for something that matters, less what is free now.
std::uint64_t purgeable(std::int64_t for_important, std::uint64_t free);
void largest_first(std::vector<Hidden>&);       // and of the same size by name
// What a program prints; empty if it could not be started, did not end with 0 or printed more than a megabyte. `program` is a whole path. Not on Windows, which answers nothing.
std::string output_of(const char* program, const std::vector<std::string>& arguments);

// The dates of the local snapshots in what `tmutil listlocalsnapshots` prints, as "2026-12-24 12:00:00", ascending.
std::vector<std::string> parse_local_snapshots(std::string_view text);
// The lines of /proc/self/mountinfo: where, the type of the file system, what is mounted, and the name of the part of
// it (btrfs). Of several at one place the last, which hides the others.
struct MountPoint {
    std::string at, type, source, subvolume;
    std::string root;       // the folder of the file system that is mounted: "/" for all of it
};
std::vector<MountPoint> parse_mountinfo(std::string_view mountinfo);
// The other parts of the file system of the mount point `mount` that are mounted outside of it.
std::vector<std::string> same_file_system(std::string_view mountinfo, std::string_view mount);
// The mount points below `root` that hold another file system than `root` lies on (another disk, a network drive,
// /proc, the layers of a container), without those inside another of them. A scan of `root` leaves them out: their
// files take no space on this disk. `root` is a path without links.
std::vector<std::string> foreign_mounts(std::string_view mountinfo, std::string_view root);
// Every mount point where another file system begins than the one around it: where scans end. Not "/".
std::vector<MountPoint> scan_boundaries(std::string_view mountinfo);
// What the deleted files take that programs still hold open, by the links of a /proc: only those on `device`, each once.
struct OpenDeleted {
    std::uint64_t bytes = 0;
    std::uint32_t files = 0;
};
OpenDeleted open_deleted_files(const std::filesystem::path& proc, std::uint64_t device);

// The swap files, not partitions, in the text of /proc/swaps.
std::vector<std::string> parse_swaps(std::string_view table);
// Whether a path with '/' is inside a directory, by the text alone.
bool lies_below(std::string_view file, std::string_view root);

} // namespace wtng
