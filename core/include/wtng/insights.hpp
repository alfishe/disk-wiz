// insights.hpp — the files below a node by kind of data, age, extension and size, each group with the
// search that finds its files.
#pragma once

#include "wtng/classify.hpp"
#include "wtng/file_store.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace wtng {

struct CategoryStat {
    std::string label;
    std::uint64_t bytes;       // logical
    std::uint32_t files;
    float percent;             // bytes / the bytes of all files below the node
    std::string query;         // the search that finds these files
    std::uint64_t allocated = 0;
};

struct Insights {
    std::vector<CategoryStat> kinds;        // categories of classify.hpp, the largest first
    std::vector<CategoryStat> ages;         // by the last change: a day, a week, a month, a year, longer
    std::vector<CategoryStat> extensions;   // the largest, by total size
    std::vector<CategoryStat> sizes;        // huge to tiny
};

// A group without files is left out. `now` is what the ages are counted from.
Insights insights(const FileStoreEpoch&, const Labels&, NodeId top, std::int64_t now, std::size_t max_extensions = 20);

} // namespace wtng
