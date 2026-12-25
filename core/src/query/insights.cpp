// insights.cpp — see insights.hpp. One pass over the files below a node.
#include "wtng/insights.hpp"

#include "wtng/ascii.hpp"

#include <algorithm>
#include <string_view>
#include <unordered_map>

namespace wtng {

namespace {
struct Kind { const char* label; std::string query; };     // the limits in the query are those of count() below
}

Insights insights(const FileStoreEpoch& ep, const Labels& labels, NodeId top, std::int64_t now, std::size_t max_extensions) {
    const std::uint64_t total = ep.is_dir(top) ? ep.subtree_logical(top) : ep.logical(top);

    // ---- By kind of data ----
    struct TypeAccum { std::uint64_t bytes = 0, allocated = 0; std::uint32_t files = 0; };
    std::vector<TypeAccum> type_acc(kCategoryCount);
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
    std::vector<TypeAccum> age_acc(ages.size());

    // ---- By extension (top N) ----
    struct ExtAccum { std::string ext; std::uint64_t bytes = 0, allocated = 0; std::uint32_t files = 0; };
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
    std::unordered_map<std::string_view, std::size_t, NoCase, NoCase> ext_map;   // views into the epoch
    std::vector<ExtAccum> ext_list;

    // ---- By size bucket ----
    const std::vector<Kind> buckets = {
        {"Huge \xc2\xb7 > 1 GB", ">=1gb"}, {"Large \xc2\xb7 100 MB - 1 GB", ">=100m <1gb"},
        {"Medium \xc2\xb7 10 MB - 100 MB", ">=10m <100m"}, {"Small \xc2\xb7 1 MB - 10 MB", ">=1m <10m"},
        {"Tiny \xc2\xb7 < 1 MB", "<1m"}
    };
    std::vector<TypeAccum> bucket_acc(buckets.size());

    const auto count = [&](NodeId id) {
        const auto name = ep.name(id);
        const auto sz   = ep.logical(id);
        const auto disk = ep.allocated(id);
        const auto mt   = ep.mtime(id);
        const auto dot  = name.rfind('.');

        auto& type = type_acc[static_cast<std::size_t>(labels[raw(id)].category)];
        type.bytes += sz;
        type.allocated += disk;
        type.files++;

        // Age
        const double age_s = static_cast<double>(now) - static_cast<double>(mt);
        std::size_t age_bucket;
        if      (age_s <= 86400)      age_bucket = 0;
        else if (age_s <= 604800)     age_bucket = 1;
        else if (age_s <= 2592000)    age_bucket = 2;
        else if (age_s <= 31536000)   age_bucket = 3;
        else                          age_bucket = 4;
        age_acc[age_bucket].bytes += sz;
        age_acc[age_bucket].allocated += disk;
        age_acc[age_bucket].files++;

        // Extension
        if (dot != std::string_view::npos) {
            const std::string_view dotted = name.substr(dot);
            auto it = ext_map.find(dotted);
            if (it == ext_map.end()) {
                ext_map.emplace(dotted, ext_list.size());
                std::string label(dotted);
                std::transform(label.begin(), label.end(), label.begin(), ascii_lower);
                ext_list.push_back(ExtAccum{std::move(label), sz, disk, 1});
            } else {
                ext_list[it->second].bytes += sz;
                ext_list[it->second].allocated += disk;
                ext_list[it->second].files++;
            }
        }

        // Size bucket
        std::size_t sb;
        if      (sz >= 1073741824ULL)  sb = 0;
        else if (sz >= 104857600ULL)   sb = 1;
        else if (sz >= 10485760ULL)    sb = 2;
        else if (sz >= 1048576ULL)     sb = 3;
        else                           sb = 4;
        bucket_acc[sb].bytes += sz;
        bucket_acc[sb].allocated += disk;
        bucket_acc[sb].files++;
    };
    if (!ep.is_dir(top)) {
        count(top);
    } else if (top == ep.root()) {
        const auto n = ep.node_count();
        for (std::size_t i = 0; i < n; ++i) {
            const NodeId id = static_cast<NodeId>(static_cast<std::uint32_t>(i));
            if (!ep.is_dir(id)) count(id);
        }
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
    const auto to_stats = [&share](const std::vector<Kind>& kinds, const std::vector<TypeAccum>& acc) {
        std::vector<CategoryStat> v;
        for (std::size_t i = 0; i < acc.size(); ++i) {
            if (acc[i].files) v.push_back(CategoryStat{kinds[i].label, acc[i].bytes, acc[i].files, share(acc[i].bytes), kinds[i].query, acc[i].allocated});
        }
        return v;
    };

    Insights out;
    out.kinds = to_stats(types, type_acc);
    std::stable_sort(out.kinds.begin(), out.kinds.end(), [](auto& a, auto& b) { return a.bytes > b.bytes; });
    out.ages = to_stats(ages, age_acc);
    out.sizes = to_stats(buckets, bucket_acc);

    // Extensions: the largest, and of the same size by name, so that the answer is the same every time.
    std::sort(ext_list.begin(), ext_list.end(), [](auto& a, auto& b) { return a.bytes != b.bytes ? a.bytes > b.bytes : a.ext < b.ext; });
    for (std::size_t i = 0; i < std::min(ext_list.size(), max_extensions); ++i) {
        // An extension can hold what ends a word of a query: any character stands for it.
        std::string query = "*" + ext_list[i].ext;
        std::replace_if(query.begin(), query.end(), [](char c) { return c == ' ' || c == '|' || (c >= '\t' && c <= '\r'); }, '?');
        out.extensions.push_back(CategoryStat{ext_list[i].ext, ext_list[i].bytes, ext_list[i].files, share(ext_list[i].bytes), std::move(query), ext_list[i].allocated});
    }
    return out;
}

} // namespace wtng
