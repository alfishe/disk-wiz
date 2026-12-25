// about.hpp — what one file or folder is, where its bytes are and what changed in it in a period: the facts
// behind the words that a window or the server says about it.
#pragma once

#include "wtng/spent.hpp"

#include <optional>
#include <string_view>
#include <vector>

namespace wtng {

// For whoever does not know what a kind means; empty where the name says it.
std::string_view meaning(Category) noexcept;

struct About {
    bool is_dir = false;
    Label label;
    MainKind most;                      // what most of its bytes are
    bool unreadable = false;            // a folder that could not be listed: what is in it is not counted

    // A file:
    enum class Change { None, New, Written };      // in the period: nothing, it appeared, it was there and was written to
    Change change = Change::None;
    // What it grew by, if the history has what it took at the start of the period (SpentQuery::before). Such a file
    // was there before, also if a program has put a new one in its place since.
    std::optional<std::uint64_t> grew;
    std::uint64_t beyond_end = 0;       // what it holds beyond its end (FileStoreEpoch::beyond_end()), whatever the period

    // A folder:
    bool of_one_kind = false;           // a rule gives it to one kind as a whole (node_modules, a cache)
    SpentSum sum;                       // new and changed below it, after the filters of the query
    BeyondEnd beyond_end_inside;        // of those files, the ones that hold room beyond their end
    std::vector<SpentCategory> kinds;   // of that, the three largest kinds and
    std::vector<SpentApp> programs;     // known programs that are more than 1/50 of it,
    std::vector<SpentFolder> inside;    // and the three folders directly in it with more than 1/20
};

// `top`, `max_files` and `max_heaps` of the query are not used. `most` is main_kinds()[node].
About about(const FileStoreEpoch&, const Labels&, MainKind most, NodeId node, SpentQuery);

} // namespace wtng
