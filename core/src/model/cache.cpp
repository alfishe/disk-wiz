// cache.cpp — C++ epoch serialization / deserialization implementation.
#include "wtng/cache.hpp"
#include "wtng/fs_entry.hpp"
#include "wtng/shared_io.hpp"
#include <atomic>
#include <cstring>
#include <fstream>
#include <string>

#if defined(_WIN32)
#  include <process.h>
#else
#  include <unistd.h>
#endif

namespace wtng {

namespace {

constexpr std::uint32_t kVersion = 8;     // 8: a file that was only moved is not new (arrivals.hpp); 7: the files that may be run are marked; 6: what packed and sparse files take on NTFS

// Helper to write a vector's raw memory buffer
template <typename T, typename A>
bool write_vec(std::ostream& os, const std::vector<T, A>& vec) {
    std::uint64_t sz = vec.size();
    os.write(reinterpret_cast<const char*>(&sz), sizeof(sz));
    if (sz > 0) {
        os.write(reinterpret_cast<const char*>(vec.data()), static_cast<std::streamsize>(sz * sizeof(T)));
    }
    return os.good();
}

std::uint64_t current_process_id() {
#if defined(_WIN32)
    return static_cast<std::uint64_t>(_getpid());
#else
    return static_cast<std::uint64_t>(::getpid());
#endif
}

bool write_epoch(const FileStoreEpoch& epoch, const std::filesystem::path& out_path) {
    std::ofstream os(out_path, std::ios::binary);
    if (!os) return false;

    // Header
    const char magic[4] = {'W', 'T', 'N', 'C'};
    const std::uint32_t version = kVersion;
    const std::uint64_t node_count = epoch.node_count();
    const std::uint64_t name_heap_size = epoch.names().bytes();
    const std::uint64_t order_size = epoch.child_index().order.size();
    const std::uint32_t root_id = raw(epoch.root());
    const std::uint64_t gen = epoch.generation();

    os.write(magic, sizeof(magic));
    os.write(reinterpret_cast<const char*>(&version), sizeof(version));
    os.write(reinterpret_cast<const char*>(&node_count), sizeof(node_count));
    os.write(reinterpret_cast<const char*>(&name_heap_size), sizeof(name_heap_size));
    os.write(reinterpret_cast<const char*>(&order_size), sizeof(order_size));
    os.write(reinterpret_cast<const char*>(&root_id), sizeof(root_id));
    os.write(reinterpret_cast<const char*>(&gen), sizeof(gen));

    const std::string& chk = epoch.checkpoint_id();
    std::uint32_t chk_len = static_cast<std::uint32_t>(chk.size());
    os.write(reinterpret_cast<const char*>(&chk_len), sizeof(chk_len));
    if (chk_len > 0) {
        os.write(chk.data(), chk_len);
    }
    const std::int64_t taken = epoch.taken();
    const std::uint32_t backend_len = static_cast<std::uint32_t>(epoch.backend().size());
    os.write(reinterpret_cast<const char*>(&taken), sizeof(taken));
    os.write(reinterpret_cast<const char*>(&backend_len), sizeof(backend_len));
    os.write(epoch.backend().data(), backend_len);

    if (!os.good()) return false;

    const auto& cols = epoch.columns();

    // NodeColumns contiguous write
    if (!write_vec(os, cols.parent)) return false;
    if (!write_vec(os, cols.name)) return false;
    if (!write_vec(os, cols.logical)) return false;
    if (!write_vec(os, cols.allocated)) return false;
    if (!write_vec(os, cols.mtime)) return false;
    if (!write_vec(os, cols.added)) return false;
    if (!write_vec(os, cols.flags)) return false;
    if (!write_vec(os, cols.ext)) return false;
    if (!write_vec(os, cols.subtree_logical)) return false;
    if (!write_vec(os, cols.subtree_alloc)) return false;
    if (!write_vec(os, cols.subtree_files)) return false;
    if (!write_vec(os, cols.subtree_dirs)) return false;

    // ChildIndex contiguous write
    const auto& idx = epoch.child_index();
    if (!write_vec(os, idx.first_child)) return false;
    if (!write_vec(os, idx.child_count)) return false;
    if (!write_vec(os, idx.order)) return false;

    if (!write_vec(os, epoch.shared_files())) return false;
    if (!write_vec(os, epoch.arrivals().points())) return false;

    // NameArena write
    if (!write_vec(os, epoch.names().heap())) return false;

    os.close();
    return !os.fail();
}

// Reads are bounded by the bytes left in the file, so a corrupt count cannot force a huge
// allocation.
struct Reader {
    FileReader& file;
    std::uint64_t left;

    bool bytes(void* dst, std::uint64_t n) {
        if (n > left) return false;
        left -= n;
        return file.read(dst, n);
    }
    template <typename T> bool value(T& v) { return bytes(&v, sizeof(v)); }
    template <typename T, typename A> bool vec(std::vector<T, A>& v) {
        std::uint64_t sz = 0;
        if (!value(sz) || sz > left / sizeof(T)) return false;
        v.resize(static_cast<std::size_t>(sz));
        return bytes(v.data(), sz * sizeof(T));
    }
};

// Everything that later code indexes with without checking.
bool valid_tree(const NodeColumns& cols, const Column<char>& heap, std::uint32_t root) {
    const std::size_t n = cols.parent.size();
    if (n == 0 || n >= 0xFFFFFFFFu || root >= n || raw(cols.parent[root]) != root) return false;
    if (cols.name.size() != n || cols.logical.size() != n || cols.allocated.size() != n ||
        cols.mtime.size() != n || cols.added.size() != n || cols.flags.size() != n || cols.ext.size() != n) {
        return false;
    }
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t p = raw(cols.parent[i]);
        if (p >= n || (p == i && i != root)) return false;
        if (i != root && !has(cols.flags[p], NodeFlags::Directory)) return false;
        if (has(cols.flags[i], NodeFlags::Tombstone)) return false;
        const std::size_t off = raw(cols.name[i]);
        std::uint16_t len = 0;
        if (off + sizeof(len) > heap.size()) return false;
        std::memcpy(&len, heap.data() + off, sizeof(len));
        const std::size_t end = off + sizeof(len) + len;
        if (end >= heap.size() || heap[end] != '\0') return false;
    }
    // Every node must reach the root (no cycles).
    std::vector<std::uint8_t> state(n, 0);
    state[root] = 2;
    std::vector<std::size_t> chain;
    for (std::size_t i = 0; i < n; ++i) {
        chain.clear();
        std::size_t cur = i;
        while (state[cur] == 0) {
            state[cur] = 1;
            chain.push_back(cur);
            cur = raw(cols.parent[cur]);
        }
        if (state[cur] == 1) return false;
        for (std::size_t c : chain) state[c] = 2;
    }
    return true;
}

bool valid_sharing(const NodeColumns& cols, const std::vector<SharedFile>& shared) {
    for (std::size_t i = 0; i < shared.size(); ++i) {
        if (shared[i].node >= cols.size() || (i > 0 && shared[i].node <= shared[i - 1].node)) return false;
        if (shared[i].group == 0 || has(cols.flags[shared[i].node], NodeFlags::Directory)) return false;
    }
    // Every file that counts nothing is one of these.
    const auto elsewhere = [&](std::size_t node) { return has(cols.flags[node], NodeFlags::CountedElsewhere); };
    std::size_t marked = 0, listed = 0;
    for (std::size_t i = 0; i < cols.size(); ++i) marked += elsewhere(i);
    for (const SharedFile& f : shared) listed += elsewhere(f.node);
    return marked == listed;
}

} // namespace

bool serialize_epoch(const FileStoreEpoch& epoch, const std::filesystem::path& out_path) {
    // Write beside the target and rename: a reader never sees a half-written cache.
    std::filesystem::path tmp = out_path;
    static std::atomic<std::uint64_t> counter{0};
    tmp += ".tmp" + std::to_string(current_process_id()) + "-" + std::to_string(counter.fetch_add(1));
    std::error_code ec;
    if (write_epoch(epoch, tmp)) {
        if (replace_file(tmp, out_path)) return true;
    }
    std::filesystem::remove(tmp, ec);
    return false;
}

std::size_t remove_older_epochs(const std::filesystem::path& dir) {
    std::vector<FsEntry> files;
    list_dir(dir, files);
    std::size_t removed = 0;
    for (const FsEntry& e : files) {
        if (e.flags != NodeFlags::None || !std::string_view(e.name).ends_with(".wtc")) continue;
        char magic[4];
        std::uint32_t version = 0;
        {
            FileReader file(e.path);      // closed again before it is removed
            if (!file.read(magic, sizeof magic) || !file.read(&version, sizeof version)) continue;
        }
        std::error_code ec;
        if (std::memcmp(magic, "WTNC", 4) == 0 && version < kVersion && std::filesystem::remove(e.path, ec)) ++removed;
    }
    return removed;
}

EpochPtr deserialize_epoch(const std::filesystem::path& in_path, std::uint64_t generation) {
    FileReader file(in_path);
    if (!file) return nullptr;
    Reader in{file, file.size()};

    char magic[4];
    std::uint32_t version = 0;
    if (!in.bytes(magic, sizeof(magic)) || std::memcmp(magic, "WTNC", 4) != 0) return nullptr;
    if (!in.value(version)) return nullptr;
    if (version < kVersion) {
        // Saved by an older program: it lacks what this one shows. As if it had never been there.
        std::error_code ec;
        std::filesystem::remove(in_path, ec);
        return nullptr;
    }
    if (version > kVersion) return nullptr;

    std::uint64_t node_count = 0, name_heap_size = 0, order_size = 0, gen = 0;
    std::uint32_t root_id = 0;
    if (!in.value(node_count) || !in.value(name_heap_size) || !in.value(order_size) ||
        !in.value(root_id) || !in.value(gen)) {
        return nullptr;
    }

    std::string checkpoint_id;
    std::uint32_t chk_len = 0;
    if (!in.value(chk_len) || chk_len > in.left) return nullptr;
    checkpoint_id.resize(chk_len);
    if (!in.bytes(checkpoint_id.data(), chk_len)) return nullptr;
    std::int64_t taken = 0;
    std::uint32_t backend_len = 0;
    if (!in.value(taken) || !in.value(backend_len) || backend_len > in.left) return nullptr;
    std::string backend(backend_len, '\0');
    if (!in.bytes(backend.data(), backend_len)) return nullptr;

    NodeColumns cols;
    ChildIndex idx;
    NameArena names;
    std::vector<SharedFile> shared;
    std::vector<Arrivals::Point> arrivals;
    if (!in.vec(cols.parent) || !in.vec(cols.name) || !in.vec(cols.logical) ||
        !in.vec(cols.allocated) || !in.vec(cols.mtime) ||
        !in.vec(cols.added) || !in.vec(cols.flags) ||
        !in.vec(cols.ext) || !in.vec(cols.subtree_logical) || !in.vec(cols.subtree_alloc) ||
        !in.vec(cols.subtree_files) || !in.vec(cols.subtree_dirs) || !in.vec(idx.first_child) ||
        !in.vec(idx.child_count) || !in.vec(idx.order) || !in.vec(shared) || !in.vec(arrivals) || !in.vec(names.heap())) {
        return nullptr;
    }
    if (cols.parent.size() != node_count || names.heap().size() != name_heap_size ||
        !valid_tree(cols, names.heap(), root_id) || !valid_sharing(cols, shared) || !Arrivals::valid(arrivals)) {
        return nullptr;
    }

    // The stored child index and rollups are derived data: rebuild them instead of trusting them.
    auto epoch = std::make_shared<FileStoreEpoch>(
        std::move(cols), std::move(names), std::move(idx),
        NodeId{root_id}, generation, std::move(checkpoint_id), std::move(shared));
    epoch->set_origin(taken, std::move(backend));
    epoch->set_arrivals(Arrivals(std::move(arrivals)));
    epoch->apply_deltas({}, generation, epoch->checkpoint_id());
    return epoch;
}

} // namespace wtng
