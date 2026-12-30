// arrivals.cpp — see arrivals.hpp.
#include "wtng/arrivals.hpp"

#include <algorithm>
#include <iterator>

namespace wtng {

std::uint32_t Arrivals::settle(std::uint64_t number, std::uint32_t created, std::uint32_t added) const noexcept {
    if (created == 0 || created >= added || number == 0 || number >= kNumbersEnd) return added;
    const auto at = std::lower_bound(points_.begin(), points_.end(), number, [](const Point& p, std::uint64_t n) { return p.number < n; });
    if (at == points_.end() || at->before >= added) return added;
    return std::max(created, static_cast<std::uint32_t>(at->before));
}

void Arrivals::note(std::uint64_t number, std::int64_t when) {
    constexpr std::uint64_t kApart = 3600;     // updates every few minutes shall not make a point each
    if (points_.empty() || when <= 0 || number >= kNumbersEnd || number <= points_.back().number) return;
    const Point p{number, std::max(points_.back().before, static_cast<std::uint64_t>(when))};
    if (points_.size() > 1 && p.before - points_[points_.size() - 2].before < kApart) points_.back() = p;
    else points_.push_back(p);
}

bool Arrivals::valid(std::span<const Point> points) noexcept {
    for (std::size_t i = 0; i < points.size(); ++i) {
        if (points[i].number == 0 || points[i].number >= kNumbersEnd || points[i].before == 0) return false;
        if (i > 0 && (points[i].number <= points[i - 1].number || points[i].before < points[i - 1].before)) return false;
    }
    return true;
}

void Arrivals::Builder::range(const Seen& f) noexcept {
    if (!usable(f)) return;
    lowest_ = std::min(lowest_, f.number);
    highest_ = std::max(highest_, f.number);
}

bool Arrivals::Builder::begin() {
    if (highest_ == 0) return false;
    width_ = (highest_ - lowest_) / kRanges + 1;
    ranges_.resize(static_cast<std::size_t>((highest_ - lowest_) / width_) + 1);
    return true;
}

void Arrivals::Builder::created(const Seen& f, std::int64_t now) noexcept {
    if (!usable(f) || static_cast<std::int64_t>(f.created) > now) return;
    auto& made = range_of(f.number).made;
    std::uint32_t& least = *std::min_element(std::begin(made), std::end(made));
    least = std::max(least, f.created);
}

void Arrivals::Builder::settle_created() noexcept {
    std::uint32_t top[kAgree] = {};
    for (Range& r : ranges_) {
        r.not_before = *std::min_element(std::begin(top), std::end(top));
        for (const std::uint32_t made : r.made) {
            std::uint32_t& least = *std::min_element(std::begin(top), std::end(top));
            least = std::max(least, made);
        }
    }
}

void Arrivals::Builder::keep_earliest(Point (&list)[kAgree], std::uint32_t& count, const Point& p) noexcept {
    if (count < kAgree) {
        list[count++] = p;
        return;
    }
    Point& latest = *std::max_element(std::begin(list), std::end(list), [](const Point& a, const Point& b) { return a.before < b.before; });
    if (p.before < latest.before) latest = p;
}

void Arrivals::Builder::witness(const Seen& f) noexcept {
    if (!usable(f) || !f.witness) return;
    Range& r = range_of(f.number);
    const std::uint32_t came = std::max(f.added, f.created);
    if (came >= r.not_before) keep_earliest(r.came, r.came_count, {f.number, came});
}

std::vector<Arrivals::Point> Arrivals::Builder::finish() const {
    std::vector<Point> out;                     // from the highest number down
    Point waiting[kAgree];                      // the earliest of all with these numbers and higher ones
    std::uint32_t count = 0;
    for (auto r = ranges_.rbegin(); r != ranges_.rend(); ++r) {
        for (std::uint32_t i = 0; i < r->came_count; ++i) keep_earliest(waiting, count, r->came[i]);
        if (count < kAgree) continue;
        Point p{waiting[0].number, 0};
        for (const Point& w : waiting) p = {std::min(p.number, w.number), std::max(p.before, w.before)};
        if (out.empty() || p.before < out.back().before) out.push_back(p);
    }
    std::reverse(out.begin(), out.end());
    return out;
}

} // namespace wtng
