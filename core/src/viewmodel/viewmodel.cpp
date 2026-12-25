// viewmodel.cpp — ViewModel implementation (doc 06 §1–§3).
//
// Key algorithms:
//   - Flatten: DFS from zoom_root visiting only expanded dirs, sorting children
//     via sort_children(). O(visible_rows), not O(total_nodes).
//   - Search: search_files() of query.hpp; the last result is kept here.
//   - Insights: single-pass column scans, cached per epoch.
#include "wtng/ascii.hpp"
#include "wtng/viewmodel.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <optional>
#include <thread>

namespace wtng {

// ---- Construction ----

ViewModel::ViewModel(EpochPtr epoch, LabelsPtr labels)
    : epoch_(std::move(epoch))
    , zoom_root_(epoch_->root())
    , labels_(std::move(labels))
{
    // Start with the root expanded.
    expanded_.insert(raw(zoom_root_));

    // Precalculate insights asynchronously in the background.
    // Not std::async: in libc++, when it cannot start the thread for lack of memory, its own
    // clean-up waits forever for the result.
    std::packaged_task<void()> task([this] { build_insights(); });
    insights_future_ = task.get_future();
    insights_thread_ = std::jthread(std::move(task));
}

// ---- Tree actions ----

void ViewModel::toggle_expand(NodeId node) {
    if (!valid(node) || !epoch_->is_dir(node)) return;
    auto it = expanded_.find(raw(node));
    if (it != expanded_.end())
        expanded_.erase(it);
    else
        expanded_.insert(raw(node));
    dirty_ = true;
}

void ViewModel::expand(NodeId node) {
    if (!valid(node) || !epoch_->is_dir(node)) return;
    if (expanded_.insert(raw(node)).second)
        dirty_ = true;
}

void ViewModel::collapse(NodeId node) {
    if (expanded_.erase(raw(node)))
        dirty_ = true;
}

void ViewModel::set_sort(SortKey key, bool ascending) {
    if (sort_key_ == key && ascending_ == ascending) return;
    sort_key_ = key;
    ascending_ = ascending;
    dirty_ = true;
}

void ViewModel::set_zoom(NodeId node) {
    if (!valid(node) || !epoch_->is_dir(node)) return;
    zoom_root_ = node;
    expanded_.clear();
    expanded_.insert(raw(node));
    dirty_ = true;
}

// ---- Flatten (lazy rebuild) ----

void ViewModel::rebuild_if_dirty() const {
    if (!dirty_) return;
    dirty_ = false;
    flat_rows_.clear();

    // DFS from zoom_root, visiting only expanded directories.
    struct StackEntry { NodeId node; uint16_t depth; };
    std::vector<StackEntry> stack;

    // Push zoom root's children in reverse sorted order so they pop in order.
    auto root_children = sort_children(*epoch_, zoom_root_, sort_key_, ascending_);
    for (auto it = root_children.rbegin(); it != root_children.rend(); ++it)
        stack.push_back({*it, 0});

    while (!stack.empty()) {
        auto [node, depth] = stack.back();
        stack.pop_back();

        bool is_dir = epoch_->is_dir(node);
        bool is_exp = is_dir && expanded_.count(raw(node)) > 0;

        flat_rows_.push_back(FlatRow{node, epoch_->parent(node), depth, is_exp});

        if (is_exp) {
            auto children = sort_children(*epoch_, node, sort_key_, ascending_);
            for (auto it = children.rbegin(); it != children.rend(); ++it)
                stack.push_back({*it, static_cast<uint16_t>(depth + 1)});
        }
    }
}

// ---- Tree queries ----

uint32_t ViewModel::total_rows() const {
    rebuild_if_dirty();
    return static_cast<uint32_t>(flat_rows_.size());
}

std::optional<uint32_t> ViewModel::row_of(NodeId node) const {
    rebuild_if_dirty();
    const auto it = std::find_if(flat_rows_.begin(), flat_rows_.end(), [&](const FlatRow& r) { return r.node == node; });
    if (it == flat_rows_.end()) return std::nullopt;
    return static_cast<uint32_t>(it - flat_rows_.begin());
}

const FlatRow* ViewModel::get_rows(uint32_t first, uint32_t count, uint32_t& out_count) const {
    rebuild_if_dirty();
    if (first >= flat_rows_.size()) {
        out_count = 0;
        return nullptr;
    }
    out_count = std::min(count, static_cast<uint32_t>(flat_rows_.size() - first));
    return flat_rows_.data() + first;
}

std::string_view ViewModel::row_name(uint32_t flat_index) const {
    rebuild_if_dirty();
    if (flat_index >= flat_rows_.size()) return {};
    return epoch_->name(flat_rows_[flat_index].node);
}

float ViewModel::row_percent_parent(uint32_t flat_index) const {
    rebuild_if_dirty();
    if (flat_index >= flat_rows_.size()) return 0.0f;
    const auto& row = flat_rows_[flat_index];
    uint64_t parent_size = epoch_->subtree_logical(row.parent);
    if (parent_size == 0) return 0.0f;
    return static_cast<float>(
        static_cast<double>(epoch_->subtree_logical(row.node)) /
        static_cast<double>(parent_size));
}

std::vector<NodeId> ViewModel::breadcrumb() const {
    std::vector<NodeId> path;
    NodeId cur = zoom_root_;
    NodeId root = epoch_->root();
    while (cur != root) {
        path.push_back(cur);
        cur = epoch_->parent(cur);
    }
    path.push_back(root);
    std::reverse(path.begin(), path.end());
    return path;
}

bool ViewModel::valid(NodeId id) const noexcept {
    return raw(id) < epoch_->node_count();
}

// Insights are built by the thread started in the constructor; everything that reads them
// (categories included) waits for it first.
void ViewModel::wait_for_insights() const {
    if (insights_future_.valid()) insights_future_.wait();
}

const Labels& ViewModel::labels() const {
    wait_for_insights();
    return *labels_;
}

SearchResult ViewModel::find(std::string_view query, uint32_t max_results, SortKey key, bool ascending) const {
    // Another thread may still be at the labels: only a search that needs them waits, and no other looks.
    const bool by_label = search_needs_labels(query) || key == SortKey::Category || key == SortKey::App;
    return search_files(*epoch_, by_label ? &labels() : nullptr, query, max_results, key, ascending);
}

void ViewModel::show(SearchResult r) {
    search_results_ = std::move(r.files);
    search_matches_ = r.matches;
    search_matches_logical_ = r.logical;
}

uint32_t ViewModel::search(std::string_view query, uint32_t max_results, SortKey key, bool ascending) {
    show(find(query, max_results, key, ascending));
    return search_total();
}

void ViewModel::search_clear() {
    search_results_.clear();
    search_matches_ = 0;
    search_matches_logical_ = 0;
}

uint32_t ViewModel::search_total() const noexcept {
    return static_cast<uint32_t>(search_results_.size());
}

uint64_t ViewModel::search_total_logical() const noexcept {
    uint64_t total = 0;
    for (NodeId id : search_results_) {
        total += epoch_->logical(id);
    }
    return total;
}

const FlatRow* ViewModel::search_get_rows(uint32_t first, uint32_t count, uint32_t& out_count) const {
    // Build temporary FlatRow list from search_results_ slice.
    // We use a thread-local buffer since FlatRow is small.
    static thread_local std::vector<FlatRow> buf;
    buf.clear();

    if (first >= search_results_.size()) {
        out_count = 0;
        return nullptr;
    }
    uint32_t actual = std::min(count, static_cast<uint32_t>(search_results_.size() - first));
    buf.reserve(actual);
    for (uint32_t i = 0; i < actual; ++i) {
        NodeId id = search_results_[first + i];
        buf.push_back(FlatRow{id, epoch_->parent(id), 0, false});
    }
    out_count = actual;
    return buf.data();
}

std::string_view ViewModel::search_row_name(uint32_t index) const {
    if (index >= search_results_.size()) return {};
    return epoch_->name(search_results_[index]);
}

std::string ViewModel::search_row_path(uint32_t index) const {
    if (index >= search_results_.size()) return {};
    return epoch_->path_of(search_results_[index]);
}

const Label& ViewModel::label(NodeId node) const {
    std::lock_guard<std::mutex> lock(shown_mutex_);
    if (const auto it = shown_labels_.find(raw(node)); it != shown_labels_.end()) return it->second;
    const NodeId dir = epoch_->parent(node);
    if (dir == node || dir == kInvalidNode) return shown_labels_[raw(node)] = classify(*epoch_, node);
    const Labels labels = classify_children(*epoch_, dir);
    std::size_t i = 0;
    for (const NodeId kid : epoch_->children(dir)) shown_labels_[raw(kid)] = labels[i++];
    return shown_labels_[raw(node)];
}

// ---- Insights (analytics) ----

void ViewModel::build_insights() const {
    if (!labels_) labels_ = std::make_shared<const Labels>(classify(*epoch_));
    Insights all = insights(*epoch_, *labels_, epoch_->root(), std::time(nullptr));
    insight_file_type_ = std::move(all.kinds);
    insight_age_ = std::move(all.ages);
    insight_extension_ = std::move(all.extensions);
    insight_size_bucket_ = std::move(all.sizes);
}

uint32_t ViewModel::insight_count(InsightType type) const {
    return static_cast<uint32_t>(insight(type).size());
}

const std::vector<CategoryStat>& ViewModel::insight(InsightType type) const {
    wait_for_insights();
    switch (type) {
        case InsightType::FileType:   return insight_file_type_;
        case InsightType::Age:        return insight_age_;
        case InsightType::Extension:  return insight_extension_;
        case InsightType::SizeBucket: return insight_size_bucket_;
    }
    return insight_file_type_;  // unreachable
}

// ---- Treemap ----

std::vector<TreemapRect> ViewModel::treemap(NodeId root, float w, float h, int max_depth, float min_side, std::size_t max_rects) const {
    return build_treemap(*epoch_, root, w, h, max_depth, min_side, max_rects);
}

// ---- Selection ----

void ViewModel::select(NodeId node) {
    selected_ = valid(node) ? node : kInvalidNode;
}

std::vector<NodeId> largest_children(const FileStoreEpoch& ep, NodeId dir, std::size_t most, bool on_disk) {
    const auto kids = ep.children(dir);
    std::vector<NodeId> first(std::min<std::size_t>(kids.size(), most));
    const auto size = [&](NodeId n) { return on_disk ? ep.subtree_allocated(n) : ep.subtree_logical(n); };
    std::partial_sort_copy(kids.begin(), kids.end(), first.begin(), first.end(), [&](NodeId a, NodeId b) {
        const auto of_a = size(a), of_b = size(b);
        return of_a != of_b ? of_a > of_b : raw(a) < raw(b);
    });
    return first;
}

} // namespace wtng
