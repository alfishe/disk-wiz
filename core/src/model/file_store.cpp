// file_store.cpp — NameArena, FileStoreEpoch, and the StoreBuilder freeze pass (TDD 00 §4-5).
#include "wtng/file_store.hpp"
#include "sharing.hpp"

#include <algorithm>
#include <cstring>
#include <ctime>
#include <unordered_map>

#if !defined(_WIN32)
#  include <sys/mman.h>
#endif

namespace wtng {

#if !defined(_WIN32)
void* detail::allocate_pages(std::size_t bytes) {
    void* const block = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (block == MAP_FAILED) throw std::bad_alloc();
    return block;
}
void detail::free_pages(void* block, std::size_t bytes) noexcept { ::munmap(block, bytes); }
#endif

namespace {

bool is_separator(char c) noexcept {
#if defined(_WIN32)
    return c == '/' || c == '\\';
#else
    return c == '/';   // a backslash is an ordinary filename character here
#endif
}

// Columns that grew one entry at a time have room for up to twice as many. A snapshot lives long and does
// not grow, so it gives that back.
template <typename T>
void trim(Column<T>& v) {
    if (v.capacity() - v.size() > v.size() / 16) v.shrink_to_fit();
}
void trim(NodeColumns& c, NameArena& names) {
    trim(c.parent);          trim(c.name);          trim(c.logical);       trim(c.allocated);
    trim(c.mtime);           trim(c.added);         trim(c.flags);         trim(c.ext);
    trim(c.subtree_logical); trim(c.subtree_alloc); trim(c.subtree_files); trim(c.subtree_dirs);
    trim(names.heap());
}

// Child index (counting sort by parent) plus bottom-up subtree totals. `cols.parent` must
// describe one tree rooted at `root`, whose parent is itself.
void rebuild_index_and_rollups(NodeColumns& cols, ChildIndex& idx, NodeId root) {
    const std::size_t n = cols.size();
    idx.first_child.assign(n, 0);
    idx.child_count.assign(n, 0);
    for (std::size_t i = 0; i < n; ++i) {
        const NodeId p = cols.parent[i];
        if (raw(p) != i) idx.child_count[raw(p)]++;   // skip the root's self-edge
    }
    std::uint32_t acc = 0;
    for (std::size_t i = 0; i < n; ++i) { idx.first_child[i] = acc; acc += idx.child_count[i]; }
    idx.order.assign(acc, NodeId{0});
    std::vector<std::uint32_t> cursor(idx.first_child.begin(), idx.first_child.end());
    for (std::size_t i = 0; i < n; ++i) {
        const NodeId p = cols.parent[i];
        if (raw(p) != i) idx.order[cursor[raw(p)]++] = NodeId{static_cast<std::uint32_t>(i)};
    }

    cols.subtree_logical.resize(n);
    cols.subtree_alloc.resize(n);
    cols.subtree_files.resize(n);
    cols.subtree_dirs.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        const bool dir = has(cols.flags[i], NodeFlags::Directory);
        cols.subtree_logical[i] = cols.logical[i];
        cols.subtree_alloc[i]   = cols.allocated[i];
        cols.subtree_files[i]   = dir ? 0u : 1u;
        cols.subtree_dirs[i]    = dir ? 1u : 0u;
    }
    if (n == 0) return;
    const auto add_to_parent = [&](std::size_t node) {
        const std::size_t p = raw(cols.parent[node]);
        cols.subtree_logical[p] += cols.subtree_logical[node];
        cols.subtree_alloc[p]   += cols.subtree_alloc[node];
        cols.subtree_files[p]   += cols.subtree_files[node];
        cols.subtree_dirs[p]    += cols.subtree_dirs[node];
    };
    // Scans and deltas append children after their parents; then one backward pass is enough.
    bool ordered = raw(root) == 0;
    for (std::size_t i = 1; ordered && i < n; ++i) ordered = raw(cols.parent[i]) < i;
    if (ordered) {
        for (std::size_t i = n - 1; i > 0; --i) add_to_parent(i);
        return;
    }
    std::vector<NodeId> order{root};          // BFS pre-order: parents before children
    order.reserve(n);
    for (std::size_t head = 0; head < order.size(); ++head) {
        const std::uint32_t cur = raw(order[head]);
        for (std::uint32_t k = 0; k < idx.child_count[cur]; ++k) {
            order.push_back(idx.order[idx.first_child[cur] + k]);
        }
    }
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
        if (*it != root) add_to_parent(raw(*it));
    }
}

} // namespace

// ---- NameArena: each name stored as [u16 length][bytes]; NameRef is the length's offset ----

NameRef NameArena::intern(std::string_view name) {
    const auto off = static_cast<std::uint32_t>(heap_.size());
    const std::uint16_t len = static_cast<std::uint16_t>(
        std::min<std::size_t>(name.size(), 0xFFFF));
    const char* lp = reinterpret_cast<const char*>(&len);
    heap_.insert(heap_.end(), lp, lp + sizeof(len));
    heap_.insert(heap_.end(), name.begin(), name.begin() + len);
    heap_.push_back('\0'); // Ensure null-termination for FFI compatibility
    return NameRef{off};
}

// ---- FileStoreEpoch ----

FileStoreEpoch::FileStoreEpoch(NodeColumns cols, NameArena names, ChildIndex idx,
                               NodeId root, std::uint64_t generation, std::string checkpoint_id,
                               std::vector<SharedFile> shared)
    : cols_(std::move(cols)), names_(std::move(names)), idx_(std::move(idx)),
      root_(root), generation_(generation), checkpoint_id_(std::move(checkpoint_id)),
      shared_(std::move(shared)) {}

const SharedFile* FileStoreEpoch::shared(NodeId n) const noexcept {
    const auto it = std::lower_bound(shared_.begin(), shared_.end(), raw(n), [](const SharedFile& f, std::uint32_t node) { return f.node < node; });
    return it != shared_.end() && it->node == raw(n) ? &*it : nullptr;
}

std::span<const NodeId> FileStoreEpoch::children(NodeId n) const noexcept {
    const std::uint32_t i = raw(n);
    if (i >= idx_.first_child.size()) return {};
    return std::span<const NodeId>(idx_.order.data() + idx_.first_child[i], idx_.child_count[i]);
}

std::string FileStoreEpoch::path_of(NodeId n) const {
    std::vector<NodeId> chain;
    for (NodeId cur = n;;) {
        chain.push_back(cur);
        if (cur == root_) break;
        NodeId p = cols_.parent[raw(cur)];
        if (p == cur) break;
        cur = p;
    }
    std::string path;
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        if (!path.empty() && !is_separator(path.back())) path.push_back('/');
        path.append(name(*it));
    }
    return path;
}

// ---- find_by_path: strip the root's name, then walk one component at a time ----

std::optional<std::vector<std::string_view>> FileStoreEpoch::components(std::string_view path) const {
    if (node_count() == 0) return std::nullopt;
    // The root's name may itself contain separators ("/", "C:\\", a whole path).
    const std::string_view root_name = name(root_);
    if (root_name.empty() || !path.starts_with(root_name)) return std::nullopt;
    std::string_view rest = path.substr(root_name.size());
    if (!rest.empty() && !is_separator(rest.front()) && !is_separator(root_name.back())) {
        return std::nullopt;   // "rootfoo" is not under "root"
    }
    std::vector<std::string_view> parts;
    std::size_t pos = 0;
    while (pos < rest.size()) {
        std::size_t end = pos;
        while (end < rest.size() && !is_separator(rest[end])) ++end;
        if (end > pos) parts.push_back(rest.substr(pos, end - pos));
        pos = end + 1;
    }
    return parts;
}

NodeId FileStoreEpoch::find_by_path(std::string_view path) const {
    const auto parts = components(path);
    if (!parts) return kInvalidNode;
    NodeId cur = root_;
    for (std::string_view part : *parts) {
        NodeId next = kInvalidNode;
        for (NodeId kid : children(cur)) {
            if (name(kid) == part) { next = kid; break; }
        }
        if (next == kInvalidNode) return kInvalidNode;
        cur = next;
    }
    return cur;
}

// ---- apply_deltas: mutate an epoch that nobody else is reading ----

std::size_t FileStoreEpoch::apply_deltas(std::span<const DeltaEvent> deltas,
                                         std::uint64_t new_generation,
                                         std::string new_checkpoint_id) {
    generation_ = new_generation;
    checkpoint_id_ = std::move(new_checkpoint_id);

    // Children by name, built per directory on first use. It also covers nodes added by
    // this batch, which the ChildIndex does not know until it is rebuilt.
    using Children = std::unordered_map<std::string, std::uint32_t>;
    std::unordered_map<std::uint32_t, Children> dirs;
    // Removal walks every child, not just the named ones: corrupt input may repeat a name.
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> added;
    auto children_of = [&](std::uint32_t dir) -> Children& {
        auto [it, fresh] = dirs.try_emplace(dir);
        if (fresh && dir < idx_.first_child.size()) {
            for (NodeId kid : children(NodeId{dir})) {
                if (!has(cols_.flags[raw(kid)], NodeFlags::Tombstone)) {
                    it->second.emplace(std::string(name(kid)), raw(kid));
                }
            }
        }
        return it->second;
    };

    std::unordered_map<std::uint32_t, SharedFile> shared;
    for (const SharedFile& f : shared_) shared.emplace(f.node, f);
    const auto share = [&](std::uint32_t node, const DeltaEvent& d) {
        if (d.sharing.group != 0 && !has(d.flags, NodeFlags::Directory)) shared[node] = {node, d.sharing.guessed, d.sharing.group, d.allocated};
        else shared.erase(node);
    };

    std::size_t changes = 0;

    auto append = [&](std::uint32_t parent, std::string_view leaf, const DeltaEvent& d) {
        const auto id = static_cast<std::uint32_t>(cols_.size());
        Children& siblings = children_of(parent);
        siblings.emplace(std::string(leaf), id);
        added[parent].push_back(id);
        cols_.parent.push_back(NodeId{parent});
        cols_.name.push_back(names_.intern(leaf));
        cols_.logical.push_back(d.logical);
        cols_.allocated.push_back(d.allocated);
        cols_.mtime.push_back(d.mtime_unix);
        cols_.added.push_back(d.added);
        cols_.flags.push_back(reported(d.flags));
        cols_.ext.push_back(ExtId{0});
        share(id, d);
        ++changes;
    };

    auto tombstone = [&](std::uint32_t parent, std::uint32_t node) {
        children_of(parent).erase(std::string(name(NodeId{node})));
        std::vector<std::uint32_t> stack{node};
        while (!stack.empty()) {
            const std::uint32_t cur = stack.back();
            stack.pop_back();
            if (has(cols_.flags[cur], NodeFlags::Tombstone)) continue;
            cols_.flags[cur] |= NodeFlags::Tombstone;
            ++changes;
            if (cur < idx_.first_child.size()) {
                for (NodeId kid : children(NodeId{cur})) stack.push_back(raw(kid));
            }
            if (const auto it = added.find(cur); it != added.end()) {
                stack.insert(stack.end(), it->second.begin(), it->second.end());
            }
        }
    };

    struct Slot { std::uint32_t parent; std::string_view leaf; };
    // The directory holding `path` and its leaf name; nothing for the root or unknown parents.
    auto locate = [&](std::string_view path) -> std::optional<Slot> {
        const auto parts = components(path);
        if (!parts || parts->empty()) return std::nullopt;
        std::uint32_t dir = raw(root_);
        for (std::size_t i = 0; i + 1 < parts->size(); ++i) {
            const Children& kids = children_of(dir);
            const auto it = kids.find(std::string((*parts)[i]));
            if (it == kids.end()) return std::nullopt;
            dir = it->second;
        }
        return Slot{dir, parts->back()};
    };

    auto remove = [&](std::string_view path) {
        const auto slot = locate(path);
        if (!slot) return;
        const Children& kids = children_of(slot->parent);
        const auto it = kids.find(std::string(slot->leaf));
        if (it != kids.end()) tombstone(slot->parent, it->second);
    };

    auto upsert = [&](const DeltaEvent& d) {
        const auto slot = locate(d.path);
        if (!slot) return;
        if (!has(cols_.flags[slot->parent], NodeFlags::Directory)) return;
        const Children& kids = children_of(slot->parent);
        const auto it = kids.find(std::string(slot->leaf));
        if (it == kids.end()) {
            append(slot->parent, slot->leaf, d);
            return;
        }
        const std::uint32_t i = it->second;
        if (has(cols_.flags[i], NodeFlags::Directory) != has(d.flags, NodeFlags::Directory)) {
            tombstone(slot->parent, i);
            append(slot->parent, slot->leaf, d);
            return;
        }
        // A directory's mtime moves with its entries; on its own it is not a change. Nor is it
        // one that a time of appearance becomes known, after a cache that had none.
        const auto was = shared.find(i);
        const std::uint64_t allocated = was != shared.end() ? was->second.full : cols_.allocated[i];
        const bool differs = cols_.logical[i] != d.logical || allocated != d.allocated ||
                             reported(cols_.flags[i]) != reported(d.flags) ||
                             (!has(d.flags, NodeFlags::Directory) &&
                              (cols_.mtime[i] != d.mtime_unix || added_differs(cols_.added[i], d.added)));
        cols_.logical[i] = d.logical;
        cols_.allocated[i] = d.allocated;
        cols_.mtime[i] = d.mtime_unix;
        cols_.added[i] = d.added;
        cols_.flags[i] = reported(d.flags);
        share(i, d);
        if (differs) ++changes;
    };

    for (const auto& d : deltas) {
        switch (d.action) {
        case DeltaAction::Added:
        case DeltaAction::Modified:
            upsert(d);
            break;
        case DeltaAction::Deleted:
            remove(d.path);
            break;
        case DeltaAction::Renamed:
            remove(d.old_path);
            upsert(d);
            break;
        }
    }

    std::uint64_t newest = 0;
    for (const auto& d : deltas) {
        if (d.number < Arrivals::kNumbersEnd) newest = std::max(newest, d.number);
    }
    arrivals_.note(newest, taken_);

    shared_.clear();
    for (const auto& [node, f] : shared) shared_.push_back(f);
    compact();
    detail::settle_sharing(cols_, names_, shared_);
    rebuild_index_and_rollups(cols_, idx_, root_);
    trim(cols_, names_);
    return changes;
}

// Drop tombstoned nodes. A tombstoned directory's whole subtree is tombstoned with it, so
// every surviving node's parent survives too.
void FileStoreEpoch::compact() {
    const std::size_t n = cols_.size();
    std::vector<std::uint32_t> remap(n, 0);
    std::erase_if(shared_, [&](const SharedFile& f) { return has(cols_.flags[f.node], NodeFlags::Tombstone); });
    std::uint32_t write = 0;
    for (std::uint32_t read = 0; read < n; ++read) {
        if (has(cols_.flags[read], NodeFlags::Tombstone)) continue;
        remap[read] = write;
        cols_.parent[write]    = cols_.parent[read];
        cols_.name[write]      = cols_.name[read];
        cols_.logical[write]   = cols_.logical[read];
        cols_.allocated[write] = cols_.allocated[read];
        cols_.mtime[write]     = cols_.mtime[read];
        cols_.added[write]     = cols_.added[read];
        cols_.flags[write]     = cols_.flags[read];
        cols_.ext[write]       = cols_.ext[read];
        ++write;
    }
    cols_.parent.resize(write);
    cols_.name.resize(write);
    cols_.logical.resize(write);
    cols_.allocated.resize(write);
    cols_.mtime.resize(write);
    cols_.added.resize(write);
    cols_.flags.resize(write);
    cols_.ext.resize(write);
    for (std::uint32_t i = 0; i < write; ++i) cols_.parent[i] = NodeId{remap[raw(cols_.parent[i])]};
    root_ = NodeId{remap[raw(root_)]};
    for (SharedFile& f : shared_) f.node = remap[f.node];

    // Names of nodes that are gone stay in the arena until they are a quarter of it.
    std::size_t used = 0;
    for (const NameRef ref : cols_.name) used += names_.view(ref).size() + sizeof(std::uint16_t) + 1;     // as intern() lays them out
    if (names_.bytes() - std::min(names_.bytes(), used) > names_.bytes() / 4) {
        NameArena kept;
        kept.heap().reserve(used);
        for (NameRef& ref : cols_.name) ref = kept.intern(names_.view(ref));
        names_ = std::move(kept);
    }
}

std::size_t count_differences(const FileStoreEpoch& before, const FileStoreEpoch& after) {
    auto subtree_size = [](const FileStoreEpoch& ep, NodeId top) {
        std::size_t count = 0;
        std::vector<NodeId> stack{top};
        while (!stack.empty()) {
            const NodeId cur = stack.back();
            stack.pop_back();
            ++count;
            for (NodeId kid : ep.children(cur)) stack.push_back(kid);
        }
        return count;
    };
    if (before.node_count() == 0) return after.node_count();
    if (after.node_count() == 0) return before.node_count();

    std::size_t changes = 0;
    std::vector<std::pair<NodeId, NodeId>> stack{{before.root(), after.root()}};
    // Two entries with the same name in the same directory.
    const auto compare = [&](NodeId old, NodeId kid) {
        if (before.is_dir(old) != after.is_dir(kid)) {
            changes += subtree_size(before, old) + subtree_size(after, kid);
        } else if (after.is_dir(kid)) {
            if (before.flags(old) != after.flags(kid)) ++changes;
            stack.emplace_back(old, kid);
        } else if (before.logical(old) != after.logical(kid) ||
                   before.allocated(old) != after.allocated(kid) ||
                   before.mtime(old) != after.mtime(kid) ||
                   added_differs(before.added(old), after.added(kid)) ||
                   before.flags(old) != after.flags(kid)) {
            ++changes;
        }
    };
    while (!stack.empty()) {
        const auto [a, b] = stack.back();
        stack.pop_back();
        const auto was = before.children(a);
        const auto now = after.children(b);
        // Two scans of an unchanged directory list it in the same order: pair those up
        // directly, and build a lookup table only for what is left.
        std::size_t same = 0;
        while (same < was.size() && same < now.size() && before.name(was[same]) == after.name(now[same])) {
            compare(was[same], now[same]);
            ++same;
        }
        if (same == was.size() && same == now.size()) continue;
        std::unordered_map<std::string_view, NodeId> old_kids;
        for (std::size_t i = same; i < was.size(); ++i) old_kids.emplace(before.name(was[i]), was[i]);
        for (std::size_t i = same; i < now.size(); ++i) {
            const auto it = old_kids.find(after.name(now[i]));
            if (it == old_kids.end()) {
                changes += subtree_size(after, now[i]);
                continue;
            }
            compare(it->second, now[i]);
            old_kids.erase(it);
        }
        for (const auto& [_, old] : old_kids) changes += subtree_size(before, old);
    }
    return changes;
}

// ---- StoreBuilder ----

void StoreBuilder::reserve(std::size_t n) {
    cols_.parent.reserve(n);   cols_.name.reserve(n);
    cols_.logical.reserve(n);  cols_.allocated.reserve(n);
    cols_.mtime.reserve(n);    cols_.added.reserve(n);
    cols_.flags.reserve(n);   cols_.ext.reserve(n);
    cols_.subtree_dirs.reserve(n);
    ids_.reserve(n);           parent_ids_.reserve(n);
    by_id_.reserve(n, ids_);
}

void StoreBuilder::add(const FileEvent& e, std::string_view name) {
    const auto id = static_cast<std::uint32_t>(cols_.size());
    cols_.parent.push_back(NodeId{id});            // placeholder; resolved in freeze
    cols_.name.push_back(names_.intern(name));
    cols_.logical.push_back(e.logical);
    cols_.allocated.push_back(e.allocated);
    cols_.mtime.push_back(e.mtime_unix);
    cols_.added.push_back(e.added);
    cols_.flags.push_back(reported(e.flags));
    cols_.ext.push_back(ExtId{0});
    ids_.push_back(e.id);
    parent_ids_.push_back(e.parent_id);
    if (e.created != 0 || !created_.empty()) {
        created_.resize(id);        // zeros for those before the first that says it
        created_.push_back(e.created);
    }
    if (e.number != 0 || !numbers_.empty()) {
        numbers_.resize(id);
        numbers_.push_back(e.number);
    }
    if (e.sharing.group != 0 && !has(e.flags, NodeFlags::Directory)) shared_.push_back({id, e.sharing.guessed, e.sharing.group, e.allocated});
    // If a duplicate FileKey is inserted, the freeze pass will only resolve the latest
    // one (the index overwrites). Earlier nodes with the same key become orphans. Backends
    // should ensure unique keys.
    by_id_.assign(e.id, id, ids_);
}

void StoreBuilder::mark_unreadable(FileKey id) {
    const std::uint32_t node = by_id_.find(id, ids_);
    if (node != IdIndex::kNone && has(cols_.flags[node], NodeFlags::Directory)) cols_.flags[node] |= NodeFlags::AccessDenied;
}

EpochPtr StoreBuilder::freeze(std::uint64_t generation, std::string checkpoint_id) {
    const std::size_t n = cols_.size();

    // 1) Resolve parents. The root is the first node that names itself; failing that, the
    //    first whose parent is unknown.
    std::size_t root_index = n;
    for (std::size_t i = 0; i < n && root_index == n; ++i) {
        if (parent_ids_[i] == ids_[i]) root_index = i;
    }
    for (std::size_t i = 0; i < n && root_index == n; ++i) {
        if (by_id_.find(parent_ids_[i], ids_) == IdIndex::kNone) root_index = i;
    }
    if (root_index == n) root_index = 0;
    const NodeId root = n > 0 ? NodeId{static_cast<std::uint32_t>(root_index)} : kInvalidNode;

    for (std::size_t i = 0; i < n; ++i) {
        const std::uint32_t parent_node = by_id_.find(parent_ids_[i], ids_);
        // Orphans (unreadable or missing parent, or a "parent" that is a file, as in the NTFS
        // records reserved for metadata) hang off the root so they stay counted.
        const bool usable = parent_node != IdIndex::kNone && parent_ids_[i] != ids_[i] &&
                            has(cols_.flags[parent_node], NodeFlags::Directory);
        cols_.parent[i] = (i == root_index || !usable) ? root : NodeId{parent_node};
    }

    // 2) Parent cycles (corrupt filesystem metadata) are cut by moving one member to the root.
    std::vector<std::uint8_t> state(n, 0);   // 0 unseen, 1 on the current chain, 2 reaches root
    if (n > 0) state[root_index] = 2;
    std::vector<std::size_t> chain;
    for (std::size_t i = 0; i < n; ++i) {
        chain.clear();
        std::size_t cur = i;
        while (state[cur] == 0) {
            state[cur] = 1;
            chain.push_back(cur);
            cur = raw(cols_.parent[cur]);
        }
        if (state[cur] == 1) cols_.parent[cur] = root;
        for (std::size_t c : chain) state[c] = 2;
    }

    // 3) Files that were only moved did not come when they were put into their folder.
    Arrivals arrivals;
    if (!created_.empty()) {
        std::vector<bool> shares(n);
        for (const SharedFile& f : shared_) shares[f.node] = true;
        const auto number = [&](std::size_t i) { return !numbers_.empty() && numbers_[i] != 0 ? numbers_[i] : ids_[i]; };
        arrivals = Arrivals::of(n, [&](std::size_t i) {
            const bool witness = cols_.allocated[i] > 0 && !has(cols_.flags[i], NodeFlags::Directory) && !shares[i];
            return Arrivals::Seen{number(i), created_[i], cols_.added[i], witness};
        }, std::time(nullptr));
        for (std::size_t i = 0; i < n; ++i) cols_.added[i] = arrivals.settle(number(i), created_[i], cols_.added[i]);
    }

    // What only the scan needed goes first, so that both are never there at once.
    by_id_ = {};
    ids_ = {};
    parent_ids_ = {};
    created_ = {};
    numbers_ = {};
    state = {};
    trim(cols_, names_);
    detail::settle_sharing(cols_, names_, shared_);
    ChildIndex idx;
    rebuild_index_and_rollups(cols_, idx, root);

    auto epoch = std::make_shared<FileStoreEpoch>(
        std::move(cols_), std::move(names_), std::move(idx), root, generation, std::move(checkpoint_id),
        std::move(shared_));
    epoch->set_arrivals(std::move(arrivals));
    // builder is single-use; leave members moved-from
    return epoch;
}

} // namespace wtng
