// viewmodel.hpp — stateful view over an immutable epoch (doc 06 §1).
//
// Owns: expand/collapse set, sort order, zoom root, flattened visible-row list,
// search results, and analytics caches.  One ViewModel per window/view.
// Shells (Tauri, Qt, TUI) forward user actions here and read windowed results —
// no presentation logic lives outside the core.
#pragma once

#include "wtng/classify.hpp"
#include "wtng/file_store.hpp"
#include "wtng/insights.hpp"
#include "wtng/query.hpp"
#include "wtng/treemap.hpp"

#include <future>
#include <mutex>
#include <optional>
#include <thread>
#include <string>
#include <string_view>
#include <unordered_set>
#include <unordered_map>
#include <vector>

namespace wtng {

// One entry in the flattened visible-row list.
struct FlatRow {
    NodeId   node;
    NodeId   parent;
    uint16_t depth;        // indent level (0 = zoom root's children)
    bool     is_expanded;
};

enum class InsightType {
    FileType   = 0,   // Categories of classify.hpp
    Age        = 1,   // Mtime buckets: ≤1d, 1-7d, 7-30d, 30d-1y, >1y
    Extension  = 2,   // Top extensions by total size
    SizeBucket = 3,   // Huge/Large/Medium/Small/Tiny
};

class ViewModel {
public:
    // `labels` are those of the epoch if the caller has them already.
    explicit ViewModel(EpochPtr epoch, LabelsPtr labels = nullptr);

    // --- Tree actions ---
    void toggle_expand(NodeId);
    void expand(NodeId);
    void collapse(NodeId);
    void set_sort(SortKey key, bool ascending);
    void set_zoom(NodeId);

    // --- Tree queries ---
    // As classify(epoch, node), but it does the whole folder at once and keeps it: for rows and tiles. From any thread.
    const Label&       label(NodeId) const;
    const Labels&      labels() const;                // of every node; the first call may wait for them
    uint32_t           total_rows() const;
    std::optional<uint32_t> row_of(NodeId) const;     // nullopt while a folder above it is closed
    const FlatRow*     get_rows(uint32_t first, uint32_t count, uint32_t& out_count) const;
    std::string_view   row_name(uint32_t flat_index) const;
    float              row_percent_parent(uint32_t flat_index) const;

    NodeId             zoom_root() const noexcept { return zoom_root_; }
    std::vector<NodeId> breadcrumb() const;

    // --- Search (File View) ---
    uint32_t           search(std::string_view query, uint32_t max_results, SortKey key = SortKey::Logical, bool ascending = false);
    // The same in two steps: the first takes long, changes nothing and needs no lock on the view.
    SearchResult       find(std::string_view query, uint32_t max_results, SortKey key, bool ascending) const;
    void               show(SearchResult);
    void               search_clear();
    uint32_t           search_total() const noexcept;           // of the list, at most max_results
    uint32_t           search_matches() const noexcept { return search_matches_; }         // all of them
    uint64_t           search_matches_logical() const noexcept { return search_matches_logical_; }
    uint64_t           search_total_logical() const noexcept;
    const FlatRow*     search_get_rows(uint32_t first, uint32_t count, uint32_t& out_count) const;
    std::string_view   search_row_name(uint32_t index) const;
    std::string        search_row_path(uint32_t index) const;

    // --- Insights (analytics) ---
    uint32_t                         insight_count(InsightType) const;
    const std::vector<CategoryStat>& insight(InsightType) const;

    // --- Treemap ---
    std::vector<TreemapRect> treemap(NodeId root, float w, float h, int max_depth, float min_side, std::size_t max_rects = 20000) const;

    // --- Selection ---
    void   select(NodeId);
    NodeId selected() const noexcept { return selected_; }

    // --- Epoch access ---
    const FileStoreEpoch& epoch() const noexcept { return *epoch_; }
    bool valid(NodeId) const noexcept;

private:
    void rebuild_if_dirty() const;
    void build_insights() const;
    void wait_for_insights() const;

    EpochPtr epoch_;

    // Tree state
    std::unordered_set<uint32_t> expanded_;  // raw NodeId values
    SortKey  sort_key_  = SortKey::Logical;
    bool     ascending_ = false;
    NodeId   zoom_root_;
    NodeId   selected_  = kInvalidNode;

    // Cached flattened row list (lazily rebuilt)
    mutable std::vector<FlatRow> flat_rows_;
    mutable bool dirty_ = true;

    // Search results
    std::vector<NodeId> search_results_;
    uint32_t            search_matches_ = 0;
    uint64_t            search_matches_logical_ = 0;

    // Insights (lazily computed once per epoch)
    mutable LabelsPtr                 labels_;        // written by the thread behind insights_future_
    mutable std::mutex                shown_mutex_;
    mutable std::unordered_map<std::uint32_t, Label> shown_labels_;   // see label(); under shown_mutex_. Only grows
    mutable std::vector<CategoryStat> insight_file_type_;
    mutable std::vector<CategoryStat> insight_age_;
    mutable std::vector<CategoryStat> insight_extension_;
    mutable std::vector<CategoryStat> insight_size_bucket_;
    mutable std::future<void>         insights_future_;
    std::jthread                      insights_thread_;   // last: joins before the rest goes
};

// The largest of what a folder holds directly, the largest first and of the same size in the order of the snapshot:
// by the length of the files, or by what they take on the disk. A folder may hold a million: only `most` are sorted.
std::vector<NodeId> largest_children(const FileStoreEpoch&, NodeId dir, std::size_t most, bool on_disk = false);

} // namespace wtng
