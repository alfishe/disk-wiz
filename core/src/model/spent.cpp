// spent.cpp — see spent.hpp.
#include "wtng/spent.hpp"

#include "../scan/parallel_for.hpp"

#include <algorithm>
#include <array>
#include <thread>

namespace wtng {
namespace {

struct Hit {
    NodeId file;
    bool added;
    bool compared;              // it changed and its earlier size is known
    std::uint64_t counted;      // bytes on disk: all of them, or what it grew by
};

std::uint64_t bytes(const SpentSum& s) { return s.added.allocated + s.modified.allocated; }

// What a file adds to a sum. Of one that grew both sizes are its growth on disk: the history has no other.
UsageSum size_of(const FileStoreEpoch& ep, const Hit& hit) {
    return {hit.counted, hit.compared ? hit.counted : ep.logical(hit.file), 1};
}

void add(SpentSum& sum, const FileStoreEpoch& ep, const Hit& hit) {
    (hit.added ? sum.added : sum.modified).add(size_of(ep, hit));
    if (hit.compared) sum.compared.add({1, ep.allocated(hit.file), hit.counted});
}

// Every file of the snapshot that appeared or changed in the period, in the order of nodes.
std::vector<Hit> find(const FileStoreEpoch& ep, std::int64_t since, const std::unordered_map<std::uint32_t, std::uint64_t>* before) {
    const std::size_t n = ep.node_count();
    const std::size_t slices = std::clamp<std::size_t>(n / (32 * 1024), 1, std::clamp(std::thread::hardware_concurrency(), 1u, 8u));
    std::vector<std::vector<Hit>> found(slices);
    detail::parallel_for(slices, static_cast<unsigned>(slices), [&](std::size_t s) {
        for (std::size_t i = n * s / slices; i < n * (s + 1) / slices; ++i) {
            const NodeId node{static_cast<std::uint32_t>(i)};
            const auto appeared = static_cast<std::int64_t>(ep.added(node));
            const bool added = appeared != 0 && appeared >= since;
            if ((!added && ep.mtime(node) < since) || ep.is_dir(node)) continue;
            const std::uint64_t now = ep.allocated(node);
            // A file that the history has at the start of the period was there before, also if a program has put a new
            // one in its place since (an update, a database that is written anew): it counts with what it grew by.
            if (before) {
                if (const auto was = before->find(raw(node)); was != before->end()) {
                    found[s].push_back({node, false, true, now > was->second ? now - was->second : 0});
                    continue;
                }
            }
            found[s].push_back({node, added, false, now});
        }
    }, 1);
    std::vector<Hit> out = std::move(found[0]);
    for (std::size_t s = 1; s < slices; ++s) out.insert(out.end(), found[s].begin(), found[s].end());
    return out;
}

// Which child of `top` a node is or is below of.
class Under {
public:
    Under(const FileStoreEpoch& ep, NodeId top) : ep_(ep), top_(top), known_(ep.node_count(), kUnknown) {}

    NodeId operator()(NodeId node) {        // kInvalidNode: not below `top`
        path_.clear();
        NodeId answer = kInvalidNode;
        for (NodeId at = node;;) {
            if (known_[raw(at)] != kUnknown) { answer = NodeId{known_[raw(at)]}; break; }
            path_.push_back(at);
            const NodeId up = ep_.parent(at);
            if (at == top_ || up == at || raw(up) >= known_.size()) break;
            if (up == top_) { answer = at; break; }
            at = up;
        }
        for (const NodeId at : path_) known_[raw(at)] = raw(answer);
        return answer;
    }

private:
    static constexpr std::uint32_t kUnknown = raw(kInvalidNode) - 1;
    const FileStoreEpoch& ep_;
    const NodeId top_;
    std::vector<std::uint32_t> known_;
    std::vector<NodeId> path_;
};

template <typename Entry>
void largest_first(std::vector<Entry>& list) {
    std::stable_sort(list.begin(), list.end(), [](const Entry& a, const Entry& b) { return bytes(a.sum) > bytes(b.sum); });
}

class Heaps {
public:
    Heaps(const FileStoreEpoch& ep, const Labels& labels, NodeId top)
        : ep_(ep), labels_(labels), top_(top), inside_rule_(labels[raw(top)].has(Label::kFromDirectory)), slot_(ep.node_count(), 0) {
        dirs_.push_back({top, 0, {}, {}, kNone});
        slot_[raw(top)] = 1;
    }

    std::vector<SpentHeap> find(const std::vector<Hit>& hits, std::uint64_t all, std::size_t most) {
        if (most == 0 || hits.empty()) return {};
        std::vector<std::uint32_t> home;            // of each file
        home.reserve(hits.size());
        for (const Hit& hit : hits) {
            const std::uint32_t at = index(ep_.parent(hit.file));
            wtng::add(dirs_[at].sum, ep_, hit);
            dirs_[at].largest = merged(dirs_[at].largest, {hit.counted, 0, 0});
            home.push_back(at);
        }
        const std::uint64_t share = std::max<std::uint64_t>(1, all / (2 * most));
        for (std::size_t i = dirs_.size(); i-- > 1;) {      // a folder stands behind its parent
            Dir& d = dirs_[i];
            if (d.sum.added.files + d.sum.modified.files == 0) continue;
            if (bytes(d.sum) < share || !stands_alone(d.dir)) {
                Dir& up = dirs_[d.parent];
                up.sum.add(d.sum);
                up.largest = merged(up.largest, d.largest);
                d.sum = {};
            } else {
                d.place = static_cast<std::uint32_t>(places_.size());
                places_.push_back({{d.dir, d.sum}, d.largest, static_cast<std::uint32_t>(i), {}});
            }
        }
        // What is left at the top lies all over it. Only its own files could be a heap; they are what `home` says.
        for (std::size_t i = 1; i < dirs_.size(); ++i) if (dirs_[i].place == kNone) dirs_[i].place = dirs_[dirs_[i].parent].place;
        collect_top(hits, home, share);
        for (std::size_t h = 0; h < hits.size(); ++h) {
            const std::uint32_t place = home[h] == 0 ? top_place_ : dirs_[home[h]].place;
            if (place == kNone) continue;
            Place& p = places_[place];
            const NodeId file = hits[h].file;
            p.kinds[static_cast<std::size_t>(labels_[raw(file)].category)] += hits[h].counted;
            p.heap.last = std::max<std::int64_t>(p.heap.last, hits[h].added ? static_cast<std::int64_t>(ep_.added(file)) : last_change(ep_, file));
        }
        for (Place& p : places_) name_kind(p);
        join();
        std::vector<SpentHeap> out;
        for (const Place& p : places_) {
            const std::uint64_t large = p.largest[0] + p.largest[1] + p.largest[2], sum = bytes(p.heap.sum);
            const std::uint64_t files = p.heap.sum.added.files + p.heap.sum.modified.files;
            if (!p.gone && files >= kHeapFiles && sum > large && sum - large >= sum / 3) out.push_back(p.heap);
        }
        std::stable_sort(out.begin(), out.end(), [](const SpentHeap& a, const SpentHeap& b) {
            return bytes(a.sum) != bytes(b.sum) ? bytes(a.sum) > bytes(b.sum) : raw(a.dir) < raw(b.dir);
        });
        if (out.size() > most) out.resize(most);
        return out;
    }

private:
    static constexpr std::uint32_t kNone = UINT32_MAX;
    using Largest = std::array<std::uint64_t, 3>;       // the largest first
    struct Dir {
        NodeId dir;
        std::uint32_t parent;       // into dirs_
        SpentSum sum;
        Largest largest;
        std::uint32_t place;        // into places_: who claims its files
    };
    struct Place {
        SpentHeap heap;
        Largest largest;
        std::uint32_t at;           // into dirs_
        std::array<std::uint64_t, kCategoryCount> kinds{};
        bool gone = false;          // a part of another one
    };

    static Largest merged(const Largest& a, const Largest& b) {
        Largest out{};
        for (std::size_t i = 0, x = 0, y = 0; i < out.size(); ++i) out[i] = a[x] >= b[y] ? a[x++] : b[y++];
        return out;
    }
    // What a directory rule claims stays together, unless the question is about the inside of it.
    bool stands_alone(NodeId dir) const {
        const Label& label = labels_[raw(dir)];
        return inside_rule_ || label.has(Label::kPlace) || !label.has(Label::kFromDirectory);
    }
    std::uint32_t index(NodeId dir) {
        way_.clear();
        while (slot_[raw(dir)] == 0) {
            way_.push_back(dir);
            dir = ep_.parent(dir);
        }
        std::uint32_t at = slot_[raw(dir)] - 1;
        for (auto it = way_.rbegin(); it != way_.rend(); ++it) {
            dirs_.push_back({*it, at, {}, {}, kNone});
            at = static_cast<std::uint32_t>(dirs_.size() - 1);
            slot_[raw(*it)] = at + 1;
        }
        return at;
    }
    void collect_top(const std::vector<Hit>& hits, const std::vector<std::uint32_t>& home, std::uint64_t share) {
        SpentSum sum;
        Largest largest{};
        for (std::size_t h = 0; h < hits.size(); ++h) {
            if (home[h] != 0) continue;
            wtng::add(sum, ep_, hits[h]);
            largest = merged(largest, {hits[h].counted, 0, 0});
        }
        if (bytes(sum) < share) return;
        top_place_ = static_cast<std::uint32_t>(places_.size());
        places_.push_back({{top_, sum}, largest, 0, {}});
    }
    static void name_kind(Place& p) {
        const auto most = std::max_element(p.kinds.begin(), p.kinds.end());
        p.heap.main_bytes = *most;
        p.heap.main = *most ? static_cast<Category>(most - p.kinds.begin()) : Category::Other;
    }
    // The days of one journey, each in a folder of its own, are one heap.
    void join() {
        std::vector<std::vector<std::uint32_t>> below(dirs_.size());        // places directly in a folder
        std::vector<std::uint32_t> own(dirs_.size(), kNone);
        for (std::uint32_t p = 0; p < places_.size(); ++p) {
            if (places_[p].at == 0) continue;
            own[places_[p].at] = p;
            below[dirs_[places_[p].at].parent].push_back(p);
        }
        for (std::uint32_t i = static_cast<std::uint32_t>(dirs_.size()); i-- > 1;) {
            const auto& parts = below[i];
            if (parts.size() < 3 || !stands_alone(dirs_[i].dir)) continue;
            std::uint64_t sum = 0, most = 0;
            bool one_kind = true;
            for (const std::uint32_t p : parts) {
                sum += bytes(places_[p].heap.sum);
                most = std::max(most, bytes(places_[p].heap.sum));
                one_kind = one_kind && places_[p].heap.main == places_[parts[0]].heap.main;
            }
            if (!one_kind || most > sum / 2) continue;
            if (own[i] == kNone) {
                own[i] = static_cast<std::uint32_t>(places_.size());
                places_.push_back({{dirs_[i].dir, {}}, {}, i, {}});
                below[dirs_[i].parent].push_back(own[i]);
            }
            Place& all = places_[own[i]];
            for (const std::uint32_t p : parts) {
                Place& part = places_[p];
                part.gone = true;
                all.heap.sum.add(part.heap.sum);
                all.heap.last = std::max(all.heap.last, part.heap.last);
                all.largest = merged(all.largest, part.largest);
                for (std::size_t k = 0; k < all.kinds.size(); ++k) all.kinds[k] += part.kinds[k];
            }
            name_kind(all);
        }
    }

    const FileStoreEpoch& ep_;
    const Labels& labels_;
    const NodeId top_;
    const bool inside_rule_;
    std::vector<std::uint32_t> slot_;       // 1 + the place of a folder in dirs_
    std::vector<Dir> dirs_;
    std::vector<Place> places_;
    std::uint32_t top_place_ = kNone;
    std::vector<NodeId> way_;
};

} // namespace

Spent spent(const FileStoreEpoch& ep, const Labels& labels, const SpentQuery& query) {
    Spent out;
    SpentQuery q = query;
    constexpr std::int64_t kFar = std::int64_t{1} << 40;      // the differences below must not overflow
    q.since = std::clamp(q.since, -kFar, kFar);
    q.until = std::clamp(q.until, -kFar, kFar);
    if (raw(q.top) >= ep.node_count() || !ep.is_dir(q.top)) return out;
    constexpr std::int64_t kMostDays = 4096;
    const std::int64_t day = std::clamp<std::int64_t>(q.day, 1, kFar);
    const std::int64_t days = q.until > q.since ? std::min(kMostDays, (q.until - q.since - 1) / day + 1) : 1;
    out.days.resize(static_cast<std::size_t>(days));

    std::vector<SpentSum> categories(kCategoryCount), apps_of(app_count());
    std::vector<Hit> chosen;
    Under under(ep, q.top);
    struct Child {
        NodeId dir;
        SpentSum sum;
        std::array<std::uint64_t, kCategoryCount> kinds{};
    };
    std::vector<Child> by_child;                                    // directly in `top`
    std::vector<std::uint32_t> slot(ep.node_count(), 0);            // 1 + its place in by_child

    for (const Hit& hit : find(ep, q.since, q.before)) {
        const NodeId child = under(hit.file);
        if (child == kInvalidNode) continue;
        const Label& label = labels[raw(hit.file)];
        const UsageSum size = size_of(ep, hit);
        // A clock that is ahead must not lose a file: it counts for the last day.
        const auto on = static_cast<std::uint32_t>(
            hit.added ? std::min(days - 1, (static_cast<std::int64_t>(ep.added(hit.file)) - q.since) / day) : 0);
        const bool category = !q.category || *q.category == label.category;
        const bool app = !q.app || *q.app == label.app;
        const bool when = !q.only_day || (hit.added && *q.only_day == on);
        if (app && when) add(categories[static_cast<std::size_t>(label.category)], ep, hit);
        if (category && when) add(apps_of[static_cast<std::size_t>(label.app)], ep, hit);
        if (category && app && hit.added) out.days[on].add(size);
        if (!category || !app || !when) continue;
        add(out.sum, ep, hit);
        out.beyond_end.add(ep.beyond_end(hit.file));
        chosen.push_back(hit);
        if (child == hit.file) continue;     // a file directly in `top` belongs to no folder
        std::uint32_t& at = slot[raw(child)];
        if (at == 0) {
            by_child.push_back({child, {}, {}});
            at = static_cast<std::uint32_t>(by_child.size());
        }
        add(by_child[at - 1].sum, ep, hit);
        by_child[at - 1].kinds[static_cast<std::size_t>(label.category)] += size.allocated;
    }

    const auto any = [](const SpentSum& s) { return s.added.files + s.modified.files > 0; };
    for (std::size_t c = 0; c < categories.size(); ++c) if (any(categories[c])) out.categories.push_back({static_cast<Category>(c), categories[c]});
    for (std::size_t a = 0; a < apps_of.size(); ++a) if (any(apps_of[a])) out.apps.push_back({static_cast<AppId>(a), apps_of[a]});
    for (const Child& c : by_child) {
        const auto most = std::max_element(c.kinds.begin(), c.kinds.end());
        const auto main = *most ? static_cast<Category>(most - c.kinds.begin()) : Category::Other;
        out.folders.push_back({c.dir, c.sum, main, *most});
    }
    largest_first(out.categories);
    largest_first(out.apps);
    largest_first(out.folders);
    if (out.apps.size() > q.max_apps) {
        std::vector<SpentApp> kept;
        for (std::size_t i = 0; i < out.apps.size(); ++i) {
            const SpentApp& a = out.apps[i];
            if (i < q.max_apps || a.app == AppId::None || (q.app && a.app == *q.app)) {
                kept.push_back(a);
                continue;
            }
            ++out.small_apps;
            out.small_apps_sum.add(a.sum);
        }
        out.apps = std::move(kept);
    }

    out.heaps = Heaps(ep, labels, q.top).find(chosen, bytes(out.sum), q.max_heaps);

    out.file_count = chosen.size();
    const auto larger = [&](const Hit& a, const Hit& b) {
        return a.counted != b.counted ? a.counted > b.counted : raw(a.file) < raw(b.file);
    };
    const std::size_t shown = std::min(q.max_files, chosen.size());
    std::partial_sort(chosen.begin(), chosen.begin() + static_cast<std::ptrdiff_t>(shown), chosen.end(), larger);
    for (std::size_t i = 0; i < shown; ++i) out.files.push_back({chosen[i].file, chosen[i].added, chosen[i].counted, chosen[i].compared});
    return out;
}

} // namespace wtng
