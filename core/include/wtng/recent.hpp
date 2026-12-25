// recent.hpp — what appeared or changed below a directory since a given moment.
#pragma once

#include "wtng/classify.hpp"

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace wtng {

struct RecentCategory {
    Category category;
    UsageSum sum;
};
// The bytes below `dir` that no other listed place claims.
struct RecentPlace {
    NodeId dir;
    UsageSum sum;
};
struct RecentGroup {
    UsageSum sum;
    std::vector<RecentCategory> categories;   // largest first; they add up to `sum`
    std::vector<UsageApp> apps;               // largest first, without AppId::None
    std::vector<RecentPlace> places;          // the largest, at most `max_places`
    std::uint64_t place_count = 0;            // of all; those add up to `sum`
};
struct RecentUsage {
    RecentGroup added;      // appeared at `since` or later
    // Were there before, or it is not known, and changed since. Whole sizes, but for the files of `compared`: those
    // count with their growth, in both numbers of a sum.
    RecentGroup modified;
    ComparedFiles compared;
    BeyondEnd beyond_end;   // of the files of `added` and `modified`, those that hold room beyond their end
    UsageSum undated;       // files of which it is not known when they appeared, with their whole sizes
};

// A place is the deepest directory that holds a fair share of the group, 1/(2 * max_places), after
// what the places below it claim; the rest goes to `top`. What a directory rule claims (node_modules)
// is not taken apart, unless the question is about the inside of it.
// `before`: what files took on disk at the start of the period, by node, where that is known.
RecentUsage recent_usage(const FileStoreEpoch&, const Labels&, NodeId top, std::int64_t since, std::size_t max_places,
                         const std::unordered_map<std::uint32_t, std::uint64_t>* before = nullptr);

} // namespace wtng
