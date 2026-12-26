// insights.cpp — see insights.hpp. One pass over the files below a node.
#include "wtng/insights.hpp"

#include "scan/parallel_for.hpp"
#include "wtng/ascii.hpp"

#include <algorithm>
#include <array>
#include <string_view>
#include <thread>
#include <unordered_map>

namespace wtng {

namespace {
struct Kind { const char* label; std::string query; };     // the limits in the query are those of Tally::count() below

struct Sum {
    std::uint64_t bytes = 0, allocated = 0;
    std::uint32_t files = 0;
    void add(const Sum& s) { bytes += s.bytes; allocated += s.allocated; files += s.files; }
};

struct NoCase {
    std::size_t operator()(std::string_view s) const noexcept {
        std::size_t h = 14695981039346656037ull;                  // FNV-1a
        for (const char c : s) h = (h ^ static_cast<unsigned char>(ascii_lower(c))) * 1099511628211ull;
        return h;
    }
    bool operator()(std::string_view a, std::string_view b) const noexcept {
        return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) { return ascii_lower(x) == ascii_lower(y); });
    }
};

// The sums over some of the files.
struct Tally {
    std::array<Sum, kCategoryCount> types{};
    std::array<Sum, 5> ages{}, sizes{};
    std::unordered_map<std::string_view, Sum, NoCase, NoCase> extensions;   // views into the epoch, with the dot

    void count(const FileStoreEpoch& ep, const Labels& labels, NodeId id, std::int64_t now) {
        const Sum file{ep.logical(id), ep.allocated(id), 1};
        types[static_cast<std::size_t>(labels[raw(id)].category)].add(file);

        const double age = static_cast<double>(now) - static_cast<double>(ep.mtime(id));
        ages[age <= 86400 ? 0 : age <= 604800 ? 1 : age <= 2592000 ? 2 : age <= 31536000 ? 3 : 4].add(file);

        const auto name = ep.name(id);
        if (const auto dot = name.rfind('.'); dot != std::string_view::npos) extensions[name.substr(dot)].add(file);

        const std::uint64_t size = file.bytes;
        sizes[size >= 1073741824ULL ? 0 : size >= 104857600ULL ? 1 : size >= 10485760ULL ? 2 : size >= 1048576ULL ? 3 : 4].add(file);
    }

    void add(const Tally& other) {
        for (std::size_t i = 0; i < types.size(); ++i) types[i].add(other.types[i]);
        for (std::size_t i = 0; i < ages.size(); ++i) ages[i].add(other.ages[i]);
        for (std::size_t i = 0; i < sizes.size(); ++i) sizes[i].add(other.sizes[i]);
        for (const auto& [ext, sum] : other.extensions) extensions[ext].add(sum);
    }
};
}

Insights insights(const FileStoreEpoch& ep, const Labels& labels, NodeId top, std::int64_t now, std::size_t max_extensions) {
    const std::uint64_t total = ep.is_dir(top) ? ep.subtree_logical(top) : ep.logical(top);

    // ---- By kind of data ----
    std::vector<Kind> types;
    for (std::size_t c = 0; c < kCategoryCount; ++c) {
        const CategoryInfo& known = info(static_cast<Category>(c));
        types.push_back({known.label, std::string("cat:") + known.id});
    }

    // ---- By age (mtime buckets) ----
    const std::vector<Kind> ages = {
        {"\xe2\x89\xa4 1 day", "age<=1d"}, {"1-7 days", "age>1d age<=7d"}, {"7-30 days", "age>7d age<=30d"},
        {"30 days - 1 year", "age>30d age<=365d"}, {"> 1 year", "age>365d"}
    };

    // ---- By size bucket ----
    const std::vector<Kind> buckets = {
        {"Huge \xc2\xb7 > 1 GB", ">=1gb"}, {"Large \xc2\xb7 100 MB - 1 GB", ">=100m <1gb"},
        {"Medium \xc2\xb7 10 MB - 100 MB", ">=10m <100m"}, {"Small \xc2\xb7 1 MB - 10 MB", ">=1m <10m"},
        {"Tiny \xc2\xb7 < 1 MB", "<1m"}
    };

    Tally all;
    const auto count = [&](NodeId id) { all.count(ep, labels, id, now); };
    if (!ep.is_dir(top)) {
        count(top);
    } else if (top == ep.root()) {
        // The whole of a large disk is counted in parts, by several threads.
        constexpr std::size_t kSlice = 1u << 18;
        const std::size_t n = ep.node_count(), workers = std::clamp<std::size_t>(std::min<std::size_t>(n / kSlice, std::thread::hardware_concurrency()), 1, 8);
        std::vector<Tally> parts(workers);
        detail::parallel_for(workers, static_cast<unsigned>(workers), [&](std::size_t w) {
            Tally part;       // on the stack of its thread: neighbours in `parts` would share cache lines
            for (std::size_t i = n * w / workers; i < n * (w + 1) / workers; ++i) {
                const NodeId id = static_cast<NodeId>(static_cast<std::uint32_t>(i));
                if (!ep.is_dir(id)) part.count(ep, labels, id, now);
            }
            parts[w] = std::move(part);
        }, 1);
        for (const Tally& part : parts) all.add(part);
    } else {
        std::vector<NodeId> open{top};
        while (!open.empty()) {
            const NodeId dir = open.back();
            open.pop_back();
            for (const NodeId kid : ep.children(dir)) {
                if (ep.is_dir(kid)) open.push_back(kid);
                else count(kid);
            }
        }
    }

    // Build result vectors.
    const auto share = [total](std::uint64_t bytes) {
        return total > 0 ? static_cast<float>(static_cast<double>(bytes) / static_cast<double>(total)) : 0.0f;
    };
    const auto to_stats = [&share](const std::vector<Kind>& kinds, const auto& acc) {
        std::vector<CategoryStat> v;
        for (std::size_t i = 0; i < acc.size(); ++i) {
            if (acc[i].files) v.push_back(CategoryStat{kinds[i].label, acc[i].bytes, acc[i].files, share(acc[i].bytes), kinds[i].query, acc[i].allocated});
        }
        return v;
    };

    Insights out;
    out.kinds = to_stats(types, all.types);
    std::stable_sort(out.kinds.begin(), out.kinds.end(), [](auto& a, auto& b) { return a.bytes > b.bytes; });
    out.ages = to_stats(ages, all.ages);
    out.sizes = to_stats(buckets, all.sizes);

    // Extensions: the largest, and of the same size by name, so that the answer is the same every time.
    struct Extension { std::string ext; Sum sum; };
    std::vector<Extension> ext_list;
    ext_list.reserve(all.extensions.size());
    for (const auto& [ext, sum] : all.extensions) {
        std::string label(ext);
        std::transform(label.begin(), label.end(), label.begin(), ascii_lower);
        ext_list.push_back({std::move(label), sum});
    }
    std::sort(ext_list.begin(), ext_list.end(), [](auto& a, auto& b) { return a.sum.bytes != b.sum.bytes ? a.sum.bytes > b.sum.bytes : a.ext < b.ext; });
    for (std::size_t i = 0; i < std::min(ext_list.size(), max_extensions); ++i) {
        // An extension can hold what ends a word of a query: any character stands for it.
        std::string query = "*" + ext_list[i].ext;
        std::replace_if(query.begin(), query.end(), [](char c) { return c == ' ' || c == '|' || (c >= '\t' && c <= '\r'); }, '?');
        out.extensions.push_back(CategoryStat{ext_list[i].ext, ext_list[i].sum.bytes, ext_list[i].sum.files, share(ext_list[i].sum.bytes), std::move(query), ext_list[i].sum.allocated});
    }
    return out;
}

} // namespace wtng
