// treemap.cpp — squarified treemap layout (TDD 13 §1).
#include "wtng/treemap.hpp"
#include "wtng/query.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace wtng {
namespace {

using RectF = PlainRect;

// Worst aspect ratio of a row of `sum` area whose items range [min,max], laid along `side`.
double worst_ratio(double sum, double mn, double mx, double side) {
    if (sum <= 0.0 || mn <= 0.0) return std::numeric_limits<double>::infinity();
    const double s2 = sum * sum;
    const double side2 = side * side;
    return std::max(side2 * mx / s2, s2 / (side2 * mn));
}

// Place `areas` (each already scaled so their total == rect.w*rect.h) into `rect` with the
// squarified algorithm. Writes one sub-rectangle per area into `out` (same order).
void squarify(const std::vector<double>& areas, RectF rect, std::vector<RectF>& out) {
    const std::size_t n = areas.size();
    double x = rect.x, y = rect.y, w = rect.w, h = rect.h;
    std::size_t i = 0;
    while (i < n) {
        const double side = std::min(w, h);
        std::size_t j = i;
        double sum = 0, mn = std::numeric_limits<double>::infinity(), mx = 0, prev = std::numeric_limits<double>::infinity();
        while (j < n) {
            const double a = areas[j];
            const double nMin = std::min(mn, a), nMax = std::max(mx, a), nSum = sum + a;
            const double nWorst = worst_ratio(nSum, nMin, nMax, side);
            if (j == i || nWorst <= prev) { sum = nSum; mn = nMin; mx = nMax; prev = nWorst; ++j; }
            else break;
        }
        const double thick = (side > 0.0) ? sum / side : 0.0;   // strip depth
        if (w >= h) {                       // lay the row as a column of width `thick` on the left
            double cy = y;
            for (std::size_t k = i; k < j; ++k) {
                const double ah = (thick > 0.0) ? areas[k] / thick : 0.0;
                out[k] = { x, cy, thick, ah };
                cy += ah;
            }
            x += thick; w -= thick;
        } else {                            // lay the row as a row of height `thick` on top
            double cx = x;
            for (std::size_t k = i; k < j; ++k) {
                const double aw = (thick > 0.0) ? areas[k] / thick : 0.0;
                out[k] = { cx, y, aw, thick };
                cx += aw;
            }
            y += thick; h -= thick;
        }
        i = j;
    }
}

std::size_t layout_children(const FileStoreEpoch& ep, NodeId node, RectF rect, std::uint16_t depth,
                            int max_depth, float min_side, std::size_t budget, std::vector<TreemapRect>& out) {
    if (budget == 0) return 0;
    if (rect.w < min_side || rect.h < min_side) return 0;

    // Children, largest first, weighted by subtree size. Drop zero-size children (no area).
    const auto kids = sort_children(ep, node, SortKey::Logical, /*ascending=*/false);
    std::vector<NodeId> used;
    std::vector<double> weights;
    used.reserve(kids.size());
    weights.reserve(kids.size());
    double total = 0;
    for (NodeId c : kids) {
        const double v = static_cast<double>(ep.subtree_logical(c));
        if (v <= 0) continue;
        used.push_back(c);
        weights.push_back(v);
        total += v;
    }
    if (used.empty() || total <= 0) return 0;

    std::size_t n = used.size();
    if (budget < n) {
        // Not every child can have a tile. A folder inside the picture then stays one tile; the
        // folder that the picture is of shows its largest, and one tile stands for all the others.
        if (depth > 1 || budget < 2) return 0;
        n = budget / 2 + 1;       // the other half is for what is in the folders among them
        double rest = 0;
        for (std::size_t k = n - 1; k < weights.size(); ++k) rest += weights[k];
        used.resize(n);
        weights.resize(n);
        used.back() = node;
        weights.back() = rest;
    }

    const double scale = rect.w * rect.h / total;
    for (double& wgt : weights) wgt *= scale;

    std::vector<RectF> sub(n);
    squarify(weights, rect, sub);

    std::size_t total_added = 0;
    std::size_t remaining_budget = budget;

    for (std::size_t k = 0; k < n; ++k) {
        const NodeId c = used[k];
        const RectF& r = sub[k];
        const bool dir = ep.is_dir(c);

        std::size_t rem = n - 1 - k;
        std::size_t child_budget = remaining_budget - rem;
        
        bool recurse = dir && c != node && depth < max_depth &&
                       r.w >= 2 * min_side && r.h >= 2 * min_side &&
                       !ep.children(c).empty() &&
                       child_budget >= 2;

        std::size_t added = 0;
        if (recurse) {
            added = layout_children(ep, c, r, static_cast<std::uint16_t>(depth + 1), max_depth, min_side, child_budget, out);
        }
        
        if (added == 0) {
            out.push_back(TreemapRect{
                static_cast<float>(r.x), static_cast<float>(r.y),
                static_cast<float>(r.w), static_cast<float>(r.h),
                c, depth, dir });
            added = 1;
        }
        
        total_added += added;
        remaining_budget -= added;
    }
    return total_added;
}

} // namespace

std::vector<PlainRect> lay_out(const std::vector<double>& values, double width, double height) {
    std::vector<PlainRect> out(values.size());
    std::vector<std::size_t> used;
    std::vector<double> areas;
    double total = 0;
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (!(values[i] > 0)) continue;
        used.push_back(i);
        areas.push_back(values[i]);
        total += values[i];
    }
    if (used.empty() || !(width > 0) || !(height > 0)) return out;
    for (double& a : areas) a *= width * height / total;
    std::vector<PlainRect> placed(used.size());
    squarify(areas, {0, 0, width, height}, placed);
    for (std::size_t i = 0; i < used.size(); ++i) out[used[i]] = placed[i];
    return out;
}

std::vector<TreemapRect> build_treemap(const FileStoreEpoch& ep, NodeId root,
                                       float width, float height, int max_depth, float min_side,
                                       std::size_t max_rects) {
    std::vector<TreemapRect> out;
    if (!(width > 0) || !(height > 0) || max_rects == 0) return out;
    if (raw(root) >= ep.node_count() || !ep.is_dir(root)) return out;
    out.reserve(std::min(max_rects, ep.node_count()));
    std::size_t added = layout_children(ep, root, RectF{0, 0, width, height}, 1, max_depth, min_side, max_rects, out);
    if (added == 0) {
        out.push_back(TreemapRect{ 0.0f, 0.0f, width, height, root, 1, true });
    }
    return out;
}

std::size_t next_tile(const std::vector<TreemapRect>& tiles, std::size_t from, Side side) {
    if (from >= tiles.size()) return from;
    const bool across = side == Side::Left || side == Side::Right, onward = side == Side::Right || side == Side::Down;
    // Along the way that is gone, and to the side of it.
    struct Span { float from, to; };
    const auto along = [&](const TreemapRect& t) { return across ? Span{t.x, t.x + t.w} : Span{t.y, t.y + t.h}; };
    const auto beside = [&](const TreemapRect& t) { return across ? Span{t.y, t.y + t.h} : Span{t.x, t.x + t.w}; };
    const Span here = along(tiles[from]), wide = beside(tiles[from]);
    const float middle = (wide.from + wide.to) / 2;
    std::size_t best = from;
    float least = 0;
    for (std::size_t i = 0; i < tiles.size(); ++i) {
        const Span there = along(tiles[i]), s = beside(tiles[i]);
        const float gap = onward ? there.from - here.to : here.from - there.to;
        if (i == from || gap < -0.5f) continue;     // rounding; no tile is that small
        const float far = std::max(gap, 0.0f) + 2 * std::max({s.from - middle, middle - s.to, 0.0f});
        if (best == from || far < least) { best = i; least = far; }
    }
    return best;
}

} // namespace wtng
