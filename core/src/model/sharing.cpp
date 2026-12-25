// sharing.cpp — see sharing.hpp.
#include "sharing.hpp"

#include <algorithm>

namespace wtng::detail {
namespace {

std::uint32_t depth_of(const NodeColumns& cols, std::uint32_t node) {
    std::uint32_t depth = 0;
    for (; raw(cols.parent[node]) != node; node = raw(cols.parent[node])) ++depth;
    return depth;
}

// By the names on the way from the root, without building the paths.
bool path_less(const NodeColumns& cols, const NameArena& names, std::uint32_t a, std::uint32_t b) {
    if (a == b) return false;
    std::uint32_t da = depth_of(cols, a), db = depth_of(cols, b);
    const std::uint32_t was_a = da, was_b = db;
    const std::uint32_t first_a = a, first_b = b;
    for (; da > db; --da) a = raw(cols.parent[a]);
    for (; db > da; --db) b = raw(cols.parent[b]);
    if (a == b) return was_a < was_b;           // one is above the other: only in a damaged tree
    while (cols.parent[a] != cols.parent[b]) {
        a = raw(cols.parent[a]);
        b = raw(cols.parent[b]);
    }
    const std::string_view na = names.view(cols.name[a]), nb = names.view(cols.name[b]);
    if (na != nb) return na < nb;
    return first_a < first_b;                   // the same name twice, also damage
}

} // namespace

void settle_sharing(NodeColumns& cols, const NameArena& names, std::vector<SharedFile>& shared) {
    if (shared.empty()) return;
    for (const SharedFile& f : shared) {
        cols.allocated[f.node] = f.full;
        cols.flags[f.node] = reported(cols.flags[f.node]);
    }
    std::sort(shared.begin(), shared.end(), [](const SharedFile& a, const SharedFile& b) {
        return a.group != b.group ? a.group < b.group : a.node < b.node;
    });
    const auto before = [&](const SharedFile& a, const SharedFile& b) {
        // On xfs one of them may have room of its own on top, which must not be lost.
        if (a.full != b.full) return a.full > b.full;
        // An unknown time, 0, comes last.
        const std::uint32_t ta = cols.added[a.node] - 1u, tb = cols.added[b.node] - 1u;
        return ta != tb ? ta < tb : path_less(cols, names, a.node, b.node);
    };
    std::size_t kept = 0;
    for (std::size_t first = 0, end = 0; first < shared.size(); first = end) {
        for (end = first; end < shared.size() && shared[end].group == shared[first].group; ++end) {}
        if (end - first == 1 && shared[first].guessed) continue;
        const auto counted = std::min_element(shared.begin() + static_cast<std::ptrdiff_t>(first),
                                              shared.begin() + static_cast<std::ptrdiff_t>(end), before)->node;
        for (std::size_t i = first; i < end; ++i) {
            const SharedFile f = shared[i];
            if (f.node != counted) {
                cols.allocated[f.node] = 0;
                cols.flags[f.node] |= NodeFlags::CountedElsewhere;
            }
            shared[kept++] = f;
        }
    }
    shared.resize(kept);
    std::sort(shared.begin(), shared.end(), [](const SharedFile& a, const SharedFile& b) { return a.node < b.node; });
}

} // namespace wtng::detail
