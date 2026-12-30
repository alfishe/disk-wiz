// file_store.hpp — the columnar in-memory model and its mutable epoch (TDD 00 §4).
#pragma once

#include "wtng/arrivals.hpp"
#include "wtng/column.hpp"
#include "wtng/types.hpp"
#include "wtng/delta_scanner.hpp"

#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <string>
#include <unordered_map>
#include <vector>

namespace wtng {

// Variable-length file names packed into one growable buffer; NameRef is an offset into it.
class NameArena {
public:
    NameRef intern(std::string_view name);
    std::string_view view(NameRef) const noexcept;
    std::size_t bytes() const noexcept { return heap_.size(); }
    const Column<char>& heap() const noexcept { return heap_; }
    Column<char>& heap() noexcept { return heap_; }
private:
    Column<char> heap_;
};

// Parallel columns, each indexed by NodeId (structure-of-arrays). See TDD 00 §4.1.
struct NodeColumns {
    Column<NodeId>        parent;
    Column<NameRef>       name;
    Column<std::uint64_t> logical;
    Column<std::uint64_t> allocated;
    Column<std::int64_t>  mtime;
    Column<std::uint32_t> added;    // see added_seconds()
    Column<NodeFlags>     flags;
    Column<ExtId>         ext;
    // Rollups (filled by the freeze pass): totals over each node's whole subtree.
    Column<std::uint64_t> subtree_logical;
    Column<std::uint64_t> subtree_alloc;
    Column<std::uint32_t> subtree_files;
    Column<std::uint32_t> subtree_dirs;

    std::size_t size() const noexcept { return parent.size(); }
};

// A file that shares bytes with others. Few do, so this is a list beside the columns.
struct SharedFile {
    std::uint32_t node = 0;
    std::uint32_t guessed = 0;      // as in Sharing; no padding, for it is saved as it is in memory
    std::uint64_t group = 0;
    std::uint64_t full = 0;         // what the file occupies, whoever counts it
};

// Children of each node laid out contiguously in one array (TDD 00 §4.7).
struct ChildIndex {
    Column<NodeId>        order;        // all children, grouped by parent
    Column<std::uint32_t> first_child;  // per node: offset into `order`
    Column<std::uint32_t> child_count;  // per node
};

// A queryable snapshot of the whole tree. Once published by a Session it is immutable, so
// any number of threads may read it. Changes are applied to a private copy.
class FileStoreEpoch {
public:
    FileStoreEpoch(NodeColumns cols, NameArena names, ChildIndex idx,
                   NodeId root, std::uint64_t generation, std::string checkpoint_id = "",
                   std::vector<SharedFile> shared = {});

    std::uint64_t generation() const noexcept { return generation_; }
    const std::string& checkpoint_id() const noexcept { return checkpoint_id_; }
    std::size_t   node_count() const noexcept { return cols_.size(); }
    NodeId        root() const noexcept { return root_; }

    NodeId           parent(NodeId) const noexcept;
    std::string_view name(NodeId) const noexcept;
    std::uint64_t    logical(NodeId) const noexcept;
    // Bytes on the disk. Those that several files share are counted at one of them only.
    std::uint64_t    allocated(NodeId) const noexcept;
    // What a file takes on disk beyond its length, where that is kBeyondEndLeast or more; else 0. A file system gives
    // a file that is appended to room ahead and takes back later what was not used (XFS more than the file is long,
    // APFS 16 MB at a time), and a program may reserve room for a file. It is on the disk, but nobody wrote it.
    // Less than kBeyondEndLeast is the last block or cluster of a file.
    std::uint64_t    beyond_end(NodeId) const noexcept;
    const SharedFile* shared(NodeId) const noexcept;    // null if it shares nothing
    std::uint64_t    full_allocated(NodeId n) const noexcept {   // with what is counted elsewhere
        const SharedFile* s = shared(n);
        return s ? s->full : allocated(n);
    }
    std::int64_t     mtime(NodeId) const noexcept;
    // When the file came to this disk, in Unix seconds; 0 if not known. Creation time on Windows and Linux; on macOS
    // the "added" time, taken back for a file that was only moved since (arrivals.hpp).
    std::uint32_t    added(NodeId) const noexcept;
    NodeFlags        flags(NodeId) const noexcept;
    bool             is_dir(NodeId) const noexcept;

    std::uint64_t subtree_allocated(NodeId) const noexcept;
    std::uint64_t subtree_logical(NodeId) const noexcept;
    std::uint32_t subtree_files(NodeId) const noexcept;
    std::uint32_t subtree_dirs(NodeId) const noexcept;

    std::span<const NodeId> children(NodeId) const noexcept;

    // Where the root is on the disk, in UTF-8; its name is only the last part of it. Set by
    // the Session before it publishes the epoch, empty for one made by hand.
    const std::string& location() const noexcept { return location_; }
    void set_location(std::string path) { location_ = std::move(path); }
    // When the disk was read, in Unix time, and by which scanner. Kept in the saved snapshot; 0 and
    // empty for an epoch made by hand.
    std::int64_t taken() const noexcept { return taken_; }
    const std::string& backend() const noexcept { return backend_; }
    void set_origin(std::int64_t taken, std::string backend) {
        taken_ = taken;
        backend_ = std::move(backend);
    }

    // Which numbers of files were given out until when; empty where that is not known.
    const Arrivals& arrivals() const noexcept { return arrivals_; }
    void set_arrivals(Arrivals a) { arrivals_ = std::move(a); }

    // Full path materialized on demand by walking parents to the root (TDD 00 §4.3).
    std::string path_of(NodeId) const;

    // Navigate the tree to find a node by its path components.
    // Returns kInvalidNode if not found.
    NodeId find_by_path(std::string_view path) const;

    // ---- Delta application ----
    // Mutates this epoch: call only on a copy that no other thread can see. Paths start with
    // the root's name. Added and Modified are both "insert or update"; a node whose parent
    // directory is unknown is skipped. Returns the number of nodes that changed.
    std::size_t apply_deltas(std::span<const DeltaEvent> deltas,
                             std::uint64_t new_generation,
                             std::string new_checkpoint_id);

    const NodeColumns& columns() const noexcept { return cols_; }
    const NameArena&  names() const noexcept { return names_; }
    const ChildIndex& child_index() const noexcept { return idx_; }
    const std::vector<SharedFile>& shared_files() const noexcept { return shared_; }   // by node

private:
    // Path components below the root; nothing if `path` is outside the tree.
    std::optional<std::vector<std::string_view>> components(std::string_view path) const;
    void compact();

    NodeColumns   cols_;
    NameArena     names_;
    ChildIndex    idx_;
    NodeId        root_;
    std::uint64_t generation_;
    std::string   checkpoint_id_;
    std::string   location_;
    std::int64_t  taken_ = 0;
    std::string   backend_;
    Arrivals      arrivals_;
    std::vector<SharedFile> shared_;
};

using EpochPtr = std::shared_ptr<FileStoreEpoch>;

// Nodes added, removed or modified between two snapshots of the same root.
std::size_t count_differences(const FileStoreEpoch& before, const FileStoreEpoch& after);

// Backend id -> node, for the builder: open addressing over node numbers, the ids themselves
// being the builder's own column. A std::unordered_map allocated a node per entry and cost
// about 400 ns each over a million-entry scan; this allocates twice in all, doubling.
class IdIndex {
public:
    static constexpr std::uint32_t kNone = 0xFFFFFFFFu;

    void reserve(std::size_t entries, const Column<FileKey>& ids) {
        std::size_t want = 16;
        while (want < entries * 2) want *= 2;
        if (want > slots_.size()) rehash(want, ids);
    }
    // The node with this id, or kNone. A later insert of the same id replaces the node.
    std::uint32_t find(FileKey id, const Column<FileKey>& ids) const noexcept {
        if (slots_.empty()) return kNone;
        const std::size_t mask = slots_.size() - 1;
        for (std::size_t i = hash(id) & mask;; i = (i + 1) & mask) {
            const std::uint32_t node = slots_[i];
            if (node == kNone || ids[node] == id) return node;
        }
    }
    // `ids[node]` must already hold `id`.
    void assign(FileKey id, std::uint32_t node, const Column<FileKey>& ids) {
        if ((used_ + 1) * 2 > slots_.size()) rehash(slots_.empty() ? 16 : slots_.size() * 2, ids);
        const std::size_t mask = slots_.size() - 1;
        for (std::size_t i = hash(id) & mask;; i = (i + 1) & mask) {
            const std::uint32_t at = slots_[i];
            if (at == kNone) { slots_[i] = node; ++used_; return; }
            if (at != node && ids[at] == id) { slots_[i] = node; return; }
        }
    }

private:
    static std::size_t hash(FileKey id) noexcept {
        return static_cast<std::size_t>((id * 0x9E3779B97F4A7C15ull) >> 29);
    }
    void rehash(std::size_t size, const Column<FileKey>& ids) {
        Column<std::uint32_t> old(size, kNone);
        old.swap(slots_);
        const std::size_t mask = size - 1;
        for (const std::uint32_t node : old) {
            if (node == kNone) continue;
            std::size_t i = hash(ids[node]) & mask;
            while (slots_[i] != kNone) i = (i + 1) & mask;
            slots_[i] = node;
        }
    }
    Column<std::uint32_t> slots_;
    std::size_t used_ = 0;
};

// Accumulates FileEvents during a scan, then freezes them into an epoch.
// The streaming phase just appends; freeze() resolves parents, groups children, and rolls
// up sizes (TDD 00 §5.4).
class StoreBuilder {
public:
    void reserve(std::size_t expected_nodes);
    void add(const FileEvent&, std::string_view name);
    void mark_unreadable(FileKey);   // of a directory added before
    std::size_t pending() const noexcept { return cols_.size(); }

    // Resolve parents, build the child index, compute rollups, and seal an epoch.
    EpochPtr freeze(std::uint64_t generation, std::string checkpoint_id = "");

private:
    NodeColumns cols_;
    NameArena   names_;
    Column<FileKey> ids_;          // backend id per node (parallel to columns)
    Column<FileKey> parent_ids_;   // backend parent id per node
    IdIndex by_id_;
    Column<std::uint32_t> created_;    // per node, only if a file says it (FileEvent::created)
    Column<std::uint64_t> numbers_;    // the same of FileEvent::number
    std::vector<SharedFile> shared_;
};

// Accessors are inline: search, insights and layout call them once or more per node.
inline std::string_view NameArena::view(NameRef ref) const noexcept {
    const std::uint32_t off = raw(ref);
    if (off + sizeof(std::uint16_t) > heap_.size()) return {};
    std::uint16_t len;
    std::memcpy(&len, heap_.data() + off, sizeof(len));
    const std::size_t start = off + sizeof(len);
    if (start + len > heap_.size()) return {};
    return std::string_view(heap_.data() + start, len);
}

inline NodeId FileStoreEpoch::parent(NodeId n) const noexcept { return cols_.parent[raw(n)]; }
inline std::string_view FileStoreEpoch::name(NodeId n) const noexcept { return names_.view(cols_.name[raw(n)]); }
inline std::uint64_t FileStoreEpoch::logical(NodeId n) const noexcept { return cols_.logical[raw(n)]; }
inline std::uint64_t FileStoreEpoch::allocated(NodeId n) const noexcept { return cols_.allocated[raw(n)]; }
inline constexpr std::uint64_t kBeyondEndLeast = std::uint64_t{1} << 20;
inline std::uint64_t FileStoreEpoch::beyond_end(NodeId n) const noexcept {
    const std::uint64_t allocated = cols_.allocated[raw(n)], logical = cols_.logical[raw(n)];
    return !is_dir(n) && allocated > logical && allocated - logical >= kBeyondEndLeast ? allocated - logical : 0;
}
inline std::int64_t FileStoreEpoch::mtime(NodeId n) const noexcept { return cols_.mtime[raw(n)]; }
inline std::uint32_t FileStoreEpoch::added(NodeId n) const noexcept { return cols_.added[raw(n)]; }
inline NodeFlags FileStoreEpoch::flags(NodeId n) const noexcept { return cols_.flags[raw(n)]; }
inline bool FileStoreEpoch::is_dir(NodeId n) const noexcept { return has(cols_.flags[raw(n)], NodeFlags::Directory); }

inline std::uint64_t FileStoreEpoch::subtree_allocated(NodeId n) const noexcept { return cols_.subtree_alloc[raw(n)]; }
inline std::uint64_t FileStoreEpoch::subtree_logical(NodeId n) const noexcept { return cols_.subtree_logical[raw(n)]; }
inline std::uint32_t FileStoreEpoch::subtree_files(NodeId n) const noexcept { return cols_.subtree_files[raw(n)]; }
inline std::uint32_t FileStoreEpoch::subtree_dirs(NodeId n) const noexcept { return cols_.subtree_dirs[raw(n)]; }

} // namespace wtng
