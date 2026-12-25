// spent.hpp — "where did the space of the last days go": what appeared or changed since a moment, by
// application, category, day, folder and file, with one filter over all of them (doc 19 §2).
#pragma once

#include "wtng/classify.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

namespace wtng {

struct SpentQuery {
    NodeId top = kInvalidNode;              // a directory
    std::int64_t since = 0;                 // Unix time; days are counted from here
    std::int64_t until = 0;                 // the end of the last day
    std::int64_t day = 86400;               // length of one entry of Spent::days, in seconds
    std::optional<Category> category;
    std::optional<AppId> app;
    std::optional<std::uint32_t> only_day;  // index into Spent::days: only what appeared then
    std::size_t max_files = 100;
    std::size_t max_heaps = 40;
    std::size_t max_apps = 60;              // a system has hundreds of small ones
    // What files took on disk at the start of the period, by node, where that is known (sizes_before() of
    // history.hpp). A file in it that changed counts with what it grew by, not with its whole size: a disk of a
    // virtual machine that is written to every day and stays as large would be the largest entry of every day.
    const std::unordered_map<std::uint32_t, std::uint64_t>* before = nullptr;
};

using SpentCompared = ComparedFiles;     // the files of `modified` whose size at the start of the period is known
struct SpentSum {
    UsageSum added;      // appeared at `since` or later
    // Was there before, or that is not known, and changed since. Whole sizes, but for the files of `compared`:
    // those count with their growth, in both numbers of the sum.
    UsageSum modified;
    SpentCompared compared;
    void add(const SpentSum& o) noexcept { added.add(o.added); modified.add(o.modified); compared.add(o.compared); }
    // What the changed files take in all: `modified` with the whole sizes of those that were compared.
    std::uint64_t modified_whole() const noexcept { return modified.allocated - compared.grew + compared.whole; }
};
struct SpentCategory { Category category; SpentSum sum; };
struct SpentApp { AppId app; SpentSum sum; };        // AppId::None: no known application
struct SpentFolder {
    NodeId dir;
    SpentSum sum;                            // everything below it
    Category main = Category::Other;         // the kind with the most bytes of `sum`
    std::uint64_t main_bytes = 0;            // its bytes
};
// A folder that is large because of many files, however deep it lies: photos copied into one place. No list of
// large files shows it, as each of them is small.
inline constexpr std::uint64_t kHeapFiles = 10;
struct SpentHeap {
    NodeId dir;
    SpentSum sum;                            // below it, without what other heaps claim
    Category main = Category::Other;
    std::uint64_t main_bytes = 0;
    std::int64_t last = 0;                   // when the last of its files appeared or changed
};
// When a file that was there before was last written to or put anew in its place.
inline std::int64_t last_change(const FileStoreEpoch& ep, NodeId file) noexcept {
    return std::max<std::int64_t>(ep.mtime(file), static_cast<std::int64_t>(ep.added(file)));
}

struct SpentFile {
    NodeId file;
    bool added;
    std::uint64_t counted = 0;  // its bytes on disk in the sums: all of them, or what it grew by
    bool compared = false;      // its earlier size is known, so `counted` is its growth
};

// A list leaves out its own filter, so that the other choices stay visible: `categories` obeys the
// application and the day, `days` the category and the application. Everything else obeys all.
// Lists are ordered by the bytes on disk that count, the largest first.
struct Spent {
    SpentSum sum;
    // Of the files of `sum`, those that hold room beyond their end. It is in their sizes and in what they grew by:
    // the disk has it less, but it was not written.
    BeyondEnd beyond_end;
    std::vector<SpentCategory> categories;
    std::vector<SpentApp> apps;          // the largest max_apps, and always the chosen one and AppId::None
    std::size_t small_apps = 0;          // how many are not in it
    SpentSum small_apps_sum;
    std::vector<UsageSum> days;          // added only: it is not known on which days a file grew
    std::vector<SpentFolder> folders;    // directly in `top`, those with something below them
    std::vector<SpentFile> files;        // the largest anywhere below `top`, at most max_files
    std::uint64_t file_count = 0;        // of all
    // The deepest folders that hold a fair share, 1/(2 * max_heaps), of the sum. Not those where the three largest
    // files are more than two thirds of it, or with fewer than kHeapFiles files: the list of files tells it better. What a directory rule claims (node_modules)
    // is not taken apart. Three or more heaps side by side of one kind, none more than half of them, are one: the folder above.
    std::vector<SpentHeap> heaps;
};
Spent spent(const FileStoreEpoch&, const Labels&, const SpentQuery&);

} // namespace wtng
