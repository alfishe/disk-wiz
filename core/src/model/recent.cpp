// recent.cpp — see recent.hpp.
#include "wtng/recent.hpp"

#include "scan/parallel_for.hpp"

#include <algorithm>
#include <thread>
#include <utility>

namespace wtng {
namespace {

bool larger(const UsageSum& a, const UsageSum& b) {
    return a.allocated != b.allocated ? a.allocated > b.allocated : a.logical > b.logical;
}

struct Directory {
    NodeId node;
    std::size_t parent;   // into the same list, always before this one
    bool with_top;      // no directory rule between `top` and this one
    bool can_be_place;
};

class Group {
public:
    Group(std::size_t directories) : below_(directories), categories_(kCategoryCount), apps_(app_count()) {}

    void add(std::size_t directory, const Label& label, const UsageSum& file) {
        sum_.add(file);
        below_[directory].add(file);
        categories_[static_cast<std::size_t>(label.category)].add(file);
        apps_[static_cast<std::size_t>(label.app)].add(file);
    }

    RecentGroup finish(const std::vector<Directory>& directories, std::size_t max_places) {
        RecentGroup out;
        out.sum = sum_;
        const std::uint64_t share = std::max<std::uint64_t>(1, sum_.allocated / (2 * std::max<std::size_t>(1, max_places)));
        for (std::size_t i = directories.size(); i-- > 0;) {   // children before their parents
            const UsageSum& here = below_[i];
            if (here.files == 0) continue;
            if (i == 0 || (here.allocated >= share && directories[i].can_be_place)) {
                out.places.push_back({directories[i].node, here});
            } else {
                below_[directories[i].parent].add(here);
            }
        }
        out.place_count = out.places.size();
        std::sort(out.places.begin(), out.places.end(), [](const RecentPlace& a, const RecentPlace& b) {
            if (larger(a.sum, b.sum) || larger(b.sum, a.sum)) return larger(a.sum, b.sum);
            return raw(a.dir) < raw(b.dir);
        });
        if (out.places.size() > max_places) out.places.resize(max_places);

        for (std::size_t c = 0; c < categories_.size(); ++c) {
            if (categories_[c].files > 0) out.categories.push_back({static_cast<Category>(c), categories_[c]});
        }
        for (std::size_t a = 1; a < apps_.size(); ++a) {
            if (apps_[a].files > 0) out.apps.push_back({static_cast<AppId>(a), apps_[a]});
        }
        const auto by_size = [](const auto& a, const auto& b) { return larger(a.sum, b.sum); };
        std::stable_sort(out.categories.begin(), out.categories.end(), by_size);
        std::stable_sort(out.apps.begin(), out.apps.end(), by_size);
        return out;
    }

private:
    UsageSum sum_;
    std::vector<UsageSum> below_, categories_, apps_;
};

} // namespace

RecentUsage recent_usage(const FileStoreEpoch& ep, const Labels& labels, NodeId top, std::int64_t since, std::size_t max_places,
                         const std::unordered_map<std::uint32_t, std::uint64_t>* before) {
    std::vector<Directory> directories{{top, 0, true, true}};
    if (ep.is_dir(top)) {
        for (std::size_t i = 0; i < directories.size(); ++i) {
            const NodeId dir = directories[i].node;
            for (const NodeId kid : ep.children(dir)) {
                if (!ep.is_dir(kid)) continue;
                const Label& label = labels[raw(kid)];
                const bool with_top = directories[i].with_top && !label.has(Label::kPlace);
                directories.push_back({kid, i, with_top, with_top || label.has(Label::kPlace) || !label.has(Label::kFromDirectory)});
            }
        }
    }
    RecentUsage out;
    Group added(directories.size()), modified(directories.size());
    const auto is_new = [&](NodeId file) { return ep.added(file) != 0 && static_cast<std::int64_t>(ep.added(file)) >= since; };
    // A file of the period.
    const auto count = [&](std::size_t directory, NodeId file) {
        const UsageSum size{ep.allocated(file), ep.logical(file), 1};
        out.beyond_end.add(ep.beyond_end(file));
        // What the history has at the start of the period was there before, also if it was put anew in its place since.
        if (before) {
            if (const auto was = before->find(raw(file)); was != before->end()) {
                const std::uint64_t grew = size.allocated > was->second ? size.allocated - was->second : 0;
                out.compared.add({1, size.allocated, grew});
                modified.add(directory, labels[raw(file)], {grew, grew, 1});
                return;
            }
        }
        (is_new(file) ? added : modified).add(directory, labels[raw(file)], size);
    };
    // Few files are of the period and all have to be looked at, so that is done in parts, by several threads.
    struct Part {
        std::vector<std::pair<std::size_t, NodeId>> files;   // of the period, with their directory
        UsageSum undated;
        void look(const FileStoreEpoch& epoch, std::size_t directory, NodeId file, bool young, std::int64_t start) {
            if (epoch.added(file) == 0) undated.add({epoch.allocated(file), epoch.logical(file), 1});
            if (young || epoch.mtime(file) >= start) files.emplace_back(directory, file);
        }
    };
    constexpr std::size_t kSlice = 1u << 14;       // directories
    std::vector<Part> parts((directories.size() + kSlice - 1) / kSlice);
    if (!ep.is_dir(top)) {
        parts[0].look(ep, 0, top, is_new(top), since);
    } else {
        detail::parallel_for(parts.size(), std::clamp(std::thread::hardware_concurrency(), 1u, 8u), [&](std::size_t p) {
            Part part;
            for (std::size_t i = p * kSlice; i < std::min(directories.size(), (p + 1) * kSlice); ++i) {
                for (const NodeId kid : ep.children(directories[i].node)) {
                    if (!ep.is_dir(kid)) part.look(ep, i, kid, is_new(kid), since);
                }
            }
            parts[p] = std::move(part);
        }, 1);
    }
    for (const Part& part : parts) {
        out.undated.add(part.undated);
        for (const auto& [directory, file] : part.files) count(directory, file);
    }
    out.added = added.finish(directories, max_places);
    out.modified = modified.finish(directories, max_places);
    return out;
}

} // namespace wtng
