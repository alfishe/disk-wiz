// level_walk.hpp — the walk the per-OS walkers share; each supplies the listing of a directory.
//
// Level by level: the directories of one level are listed in parallel, then their entries are
// handed to the sink from this thread in a fixed order. So the sink needs no locking, the
// result does not depend on timing, and a directory reachable twice (bind mount) is always
// counted under its shallowest path. The portable walker uses the same order; it is the oracle.
#pragma once

#include "scan/parallel_for.hpp"
#include "wtng/fs_entry.hpp"
#include "wtng/scanner.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <future>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_set>
#include <vector>

namespace wtng::detail {

struct Item {
    std::uint32_t name_at;   // into Listing::names
    std::uint16_t name_len;
    NodeFlags flags;
    std::uint64_t logical, allocated;
    std::int64_t mtime;
    std::uint32_t added;
    std::uint64_t device, inode;   // both 0 where the system has no such identity
    Sharing sharing;
    // A directory that is on `device` for certain, whoever opens it: the system would have said if entering it mounted
    // something. Its own listing then need not ask which device it is on, a call for each directory of a scan.
    bool device_certain;
};

struct Listing {
    std::string names;   // UTF-8 (on Linux, the bytes of the name)
    std::vector<Item> items;
    bool unreadable = false;   // could not be opened or read to the end, and is not gone
    std::uint64_t device = 0;  // in: that of the directory to list, if the listing of its parent told it for certain
};

// The number of listing threads. WTNG_SCAN_THREADS (1..64) is a tuning knob and benchmark aid.
inline unsigned scan_threads() {
    if (const char* env = std::getenv("WTNG_SCAN_THREADS")) {
        const long n = std::strtol(env, nullptr, 10);
        if (n >= 1 && n <= 64) return static_cast<unsigned>(n);
    }
    return std::min(16u, std::max(1u, std::thread::hardware_concurrency()));
}

// Directories read at a time; bounds the listings held in memory, which are two of these. Each has to wait for its slowest thread:
// with 1024 reading 355 thousand directories on a busy machine took 5.8 s instead of 3.6.
inline constexpr std::size_t kBatch = 8192;

class LevelWalker : public Scanner {
public:
    ScannerCaps capabilities() const noexcept override {
        return ScannerCaps{/*needs_elevation=*/false, /*whole_volume_only=*/false,
                           /*reports_allocated=*/true, /*reports_hardlinks=*/false};
    }
    std::string get_current_checkpoint(const ScanTarget&) override { return ""; }
    ScanError estimate_delta(const ScanTarget&, const ScanOptions&, DeltaEstimate&) override {
        return ScanError::Unsupported;
    }
    ScanError scan_delta(const ScanTarget&, const ScanOptions&,
                         DeltaBatchSink&, std::stop_token) override {
        return ScanError::Unsupported;
    }

    ScanError scan(const ScanTarget& target, const ScanOptions&,
                   BatchSink& sink, std::stop_token cancel) override {
        namespace fs = std::filesystem;
        FileKey next_id = 1;   // dense, unlike a hash of the path, and cheap
        for (const auto& root : target.roots) {
            std::error_code ec;
            const fs::path base = fs::weakly_canonical(root, ec);
            const fs::path& start = ec ? root : base;

            FsEntry top;
            if (!stat_entry(start, top) || !fs::is_directory(start, ec)) return ScanError::Io;

            FileEvent e;
            e.id = e.parent_id = next_id++;   // the root names itself
            e.flags = NodeFlags::Directory;
            e.mtime_unix = top.mtime_unix;
            e.added = top.added;
            sink.emit(e, top.name.empty() ? to_utf8(start) : top.name);

            walk(sink, start_of(start), e.id, next_id, cancel);
            if (cancel.stop_requested()) return ScanError::Cancelled;
        }
        return ScanError::Ok;
    }

private:
    // Lists one directory. Called from several threads at once. An unreadable directory keeps
    // whatever was listed before the failure.
    virtual void list(const std::string& path, bool is_root, Listing& out) const = 0;
    // The root's path in the form list() takes; names are appended to it with separators.
    virtual std::string start_of(const std::filesystem::path& start) const = 0;

    struct Dir {
        std::string path;
        FileKey id;
        std::uint64_t device;   // 0 if not known
    };
    struct DirectoryId {
        std::uint64_t device, inode;
        bool operator==(const DirectoryId&) const = default;
    };
    struct DirectoryIdHash {
        std::size_t operator()(const DirectoryId& d) const noexcept {
            return static_cast<std::size_t>((d.inode * 0x9E3779B97F4A7C15ull) ^ d.device);
        }
    };

    void walk(BatchSink& sink, std::string start, FileKey root_id, FileKey& next_id,
              std::stop_token cancel) const {
        constexpr char kSeparator = static_cast<char>(std::filesystem::path::preferred_separator);
        const unsigned threads = scan_threads();
        std::unordered_set<DirectoryId, DirectoryIdHash> visited;
        std::vector<Dir> level{{std::move(start), root_id, 0}};
        std::vector<Listing> listed, ahead;
        bool is_root = true;
        while (!level.empty()) {
            std::vector<Dir> below;
            const auto read = [&, is_root](std::size_t first, std::vector<Listing>& out) {
                out.resize(first < level.size() ? std::min(kBatch, level.size() - first) : 0);
                parallel_for(out.size(), threads, [&](std::size_t i) {
                    out[i].names.clear();
                    out[i].items.clear();
                    out[i].unreadable = false;
                    out[i].device = level[first + i].device;
                    if (!cancel.stop_requested()) list(level[first + i].path, is_root, out[i]);
                });
            };
            read(0, listed);
            for (std::size_t first = 0; first < level.size(); first += kBatch) {
                if (cancel.stop_requested()) return;
                const std::size_t count = listed.size();
                // The next ones are read while these are handed on. Waits in its destructor if this is left early.
                std::future<void> reading;
                if (first + kBatch < level.size()) reading = std::async(std::launch::async, read, first + kBatch, std::ref(ahead));
                for (std::size_t i = 0; i < count; ++i) {
                    const Listing& l = listed[i];
                    const Dir& parent = level[first + i];
                    if (l.unreadable) sink.unreadable(parent.id);
                    for (const Item& item : l.items) {
                        if (cancel.stop_requested()) return;
                        const std::string_view name(l.names.data() + item.name_at, item.name_len);
                        FileEvent ev;
                        ev.id = next_id++;
                        ev.parent_id = parent.id;
                        ev.logical = item.logical;
                        ev.allocated = item.allocated;
                        ev.mtime_unix = item.mtime;
                        ev.added = item.added;
                        ev.flags = item.flags;
                        ev.sharing = item.sharing;
                        sink.emit(ev, name);

                        if (!has(item.flags, NodeFlags::Directory)) continue;
                        if (item.inode != 0 && !visited.insert({item.device, item.inode}).second) continue;
                        std::string path = parent.path;
                        if (path.back() != kSeparator) path += kSeparator;
                        path += name;
                        below.push_back({std::move(path), ev.id, item.device_certain ? item.device : 0});
                    }
                }
                if (reading.valid()) reading.get();     // rethrows
                std::swap(listed, ahead);
            }
            level = std::move(below);
            is_root = false;
        }
    }
};

} // namespace wtng::detail
