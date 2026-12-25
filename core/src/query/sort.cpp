// sort.cpp — child sorting for the view-model (TDD 00 §6.1).
#include "wtng/classify.hpp"
#include "wtng/query.hpp"

#include <algorithm>
#include <string_view>
#include <utility>

namespace wtng {

std::vector<NodeId> sort_children(const FileStoreEpoch& ep, NodeId node, SortKey key, bool ascending) {
    const auto span = ep.children(node);
    std::vector<NodeId> v(span.begin(), span.end());
    if (v.size() < 2) return v;   // to classify costs a look at the siblings of `node`

    if (key == SortKey::Category || key == SortKey::App) {
        const Labels labels = classify_children(ep, node);
        std::vector<std::pair<std::string_view, NodeId>> named;
        named.reserve(v.size());
        for (std::size_t i = 0; i < v.size(); ++i) {
            named.emplace_back(key == SortKey::App ? app_text(labels[i]) : category_text(labels[i], ep.is_dir(v[i])), v[i]);
        }
        std::stable_sort(named.begin(), named.end(), [&](const auto& a, const auto& b) {
            return ascending ? a.first < b.first : b.first < a.first;
        });
        std::transform(named.begin(), named.end(), v.begin(), [](const auto& p) { return p.second; });
        return v;
    }

    // less(a, b) is the "a comes before b" predicate for ascending order; descending negates it.
    auto less = [&](NodeId a, NodeId b) -> bool {
        switch (key) {
            case SortKey::Name:      return ep.name(a) < ep.name(b);
            case SortKey::Logical:   return ep.subtree_logical(a) < ep.subtree_logical(b);
            case SortKey::Allocated: return ep.subtree_allocated(a) < ep.subtree_allocated(b);
            case SortKey::Files:     return ep.subtree_files(a) < ep.subtree_files(b);
            case SortKey::Folders:   return ep.subtree_dirs(a) < ep.subtree_dirs(b);
            case SortKey::Mtime:     return ep.mtime(a) < ep.mtime(b);
            case SortKey::Added:     return ep.added(a) < ep.added(b);
            case SortKey::Category:
            case SortKey::App:       break;   // above
        }
        return false;
    };
    std::stable_sort(v.begin(), v.end(), [&](NodeId a, NodeId b) {
        return ascending ? less(a, b) : less(b, a);
    });
    return v;
}

std::vector<NodeId> unreadable_folders(const FileStoreEpoch& ep) {
    std::vector<NodeId> out;
    for (std::uint32_t i = 0; i < ep.node_count(); ++i) {
        if (has(ep.flags(NodeId{i}), NodeFlags::AccessDenied)) out.push_back(NodeId{i});
    }
    return out;
}

} // namespace wtng
