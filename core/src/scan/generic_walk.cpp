// generic_walk.cpp — the portable std::filesystem scanner (TDD 00 §5.1; doc 04 "generic-walk").
// Works on every OS with no special privileges. Also the differential-test oracle (doc 16).
#include "wtng/scanner.hpp"
#include "wtng/file_store.hpp"
#include "wtng/fs_entry.hpp"
#include "scan/parallel_for.hpp"

#include <algorithm>
#include <filesystem>
#include <system_error>
#include <thread>
#include <unordered_set>
#include <vector>

namespace wtng {
namespace {

namespace fs = std::filesystem;

// A stable id for a path. The generic walker has no inode-equivalent across platforms, so it
// hashes the path. The root names itself (parent_id == id) so the freeze pass can find it.
FileKey path_key(const fs::path& p) {
    return static_cast<FileKey>(std::hash<std::string>{}(to_utf8(p)));
}

class GenericWalker final : public Scanner {
public:
    ScannerCaps capabilities() const noexcept override {
        return ScannerCaps{/*needs_elevation=*/false, /*whole_volume_only=*/false,
                           /*reports_allocated=*/false, /*reports_hardlinks=*/false};
    }
    std::string_view name() const noexcept override { return "generic-walk"; }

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
        for (const auto& root : target.roots) {
            std::error_code ec;
            const fs::path base = fs::weakly_canonical(root, ec);
            const fs::path& start = ec ? root : base;

            FsEntry top;
            if (!stat_entry(start, top) || !fs::is_directory(start, ec)) return ScanError::Io;

            // Emit the root itself (self-parent so the freeze pass identifies it as root).
            const FileKey key = path_key(start);
            FileEvent e;
            e.id = key;
            e.parent_id = key;
            e.flags = NodeFlags::Directory;
            e.mtime_unix = top.mtime_unix;
            e.added = top.added;
            e.created = top.created;
            e.number = top.created != 0 ? top.inode : 0;
            sink.emit(e, top.name.empty() ? to_utf8(start) : top.name);

            walk(sink, start, key, top.device, cancel);
            if (cancel.stop_requested()) return ScanError::Cancelled;
        }
        return ScanError::Ok;
    }

private:
    struct Dir {
        fs::path path;
        FileKey key;
    };
    struct Listed {
        std::vector<FsEntry> entries;
        std::vector<FileKey> keys;
        std::vector<char> descend;
        bool unreadable = false;
    };

    // Level by level: the directories of one level are read in parallel, then their entries
    // are handed to the sink from this thread in a fixed order. So the sink needs no locking,
    // the result does not depend on timing, and a directory reachable twice (bind mount) is
    // always counted under its shallowest path.
    static void walk(BatchSink& sink, const fs::path& start, FileKey root_key, std::uint64_t root_dev,
                     std::stop_token cancel) {
        constexpr std::size_t kBatch = 1024;   // bounds the listings held in memory
        const unsigned threads = std::min(16u, std::max(1u, std::thread::hardware_concurrency()));
        std::unordered_set<std::string> visited;   // "device:inode" of walked directories
        std::vector<Dir> level{{start, root_key}};
        std::vector<Listed> listed;
        while (!level.empty()) {
            std::vector<Dir> below;
            for (std::size_t first = 0; first < level.size(); first += kBatch) {
                if (cancel.stop_requested()) return;
                const std::size_t count = std::min(kBatch, level.size() - first);
                listed.assign(count, {});
                detail::parallel_for(count, threads, [&](std::size_t i) {
                    if (cancel.stop_requested()) return;
                    Listed& l = listed[i];
                    std::error_code ec;   // unreadable: keep what was listed
                    if (!list_dir(level[first + i].path, l.entries)) l.unreadable = fs::exists(level[first + i].path, ec);
                    for (const FsEntry& de : l.entries) {
                        l.keys.push_back(path_key(de.path));
                        l.descend.push_back(should_descend(de, root_dev) ? 1 : 0);
                    }
                });
                for (std::size_t i = 0; i < count; ++i) {
                    Listed& l = listed[i];
                    if (l.unreadable) sink.unreadable(level[first + i].key);
                    for (std::size_t k = 0; k < l.keys.size(); ++k) {
                        if (cancel.stop_requested()) return;
                        FsEntry& de = l.entries[k];
                        FileEvent ev;
                        ev.id = l.keys[k];
                        ev.parent_id = level[first + i].key;
                        ev.logical = de.logical;
                        ev.allocated = de.allocated;
                        ev.mtime_unix = de.mtime_unix;
                        ev.added = de.added;
                        if (de.created != 0 && de.device == root_dev) {
                            ev.created = de.created;
                            ev.number = de.inode;
                        }
                        ev.flags = de.flags;
                        ev.sharing = de.sharing;
                        sink.emit(ev, de.name);

                        if (!l.descend[k]) continue;
                        if (de.inode != 0 &&
                            !visited.insert(std::to_string(de.device) + ':' + std::to_string(de.inode)).second) {
                            continue;
                        }
                        below.push_back({std::move(de.path), ev.id});
                    }
                }
            }
            level = std::move(below);
        }
    }
};

} // namespace

std::unique_ptr<Scanner> make_generic_walker() {
    return std::make_unique<GenericWalker>();
}

} // namespace wtng
