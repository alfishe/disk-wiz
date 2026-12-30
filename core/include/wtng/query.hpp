// query.hpp — read-only queries over an immutable epoch (TDD 00 §6.1). Lives in the core so
// every shell shares one implementation (ADR-2) and the logic is unit-testable without a UI.
#pragma once

#include "wtng/classify.hpp"
#include "wtng/file_store.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wtng {

// The column a view is sorted by. Percent sorts identically to Logical (it is a ratio of it).
// Added: when it came to this disk. Category and App: by the text shown for them.
enum class SortKey { Name, Logical, Allocated, Files, Mtime, Added, Category, App, Folders };

// Returns the children of `node`, sorted by `key`. Ascending or descending. The sort is
// stable, so ties keep their storage order (which is deterministic). Directories and files
// are intermixed and ranked purely by the key — matching how file managers sort a folder.
std::vector<NodeId> sort_children(const FileStoreEpoch&, NodeId node, SortKey key, bool ascending);

// The directories that the scan could not list, in the order of the scan. What is in them is counted nowhere.
std::vector<NodeId> unreadable_folders(const FileStoreEpoch&);

struct SearchResult {
    std::vector<NodeId> files;          // the first `max_results` in the order asked for
    std::uint32_t       matches = 0;    // all that matched,
    std::uint64_t       logical = 0;    // and their size
};

// The files that `query` names; its language is described in capi/include/wtng_capi.h. max_results 0: all. `labels` are
// those of the epoch. Without them (null) a query or an order that needs them finds nothing.
SearchResult search_files(const FileStoreEpoch&, const Labels* labels, std::string_view query, std::uint32_t max_results,
                          SortKey key = SortKey::Logical, bool ascending = false);
bool search_needs_labels(std::string_view query);
// The words of a query, as they stand in it. White space ends a word, but not inside the quotes of `in:"..."`.
std::vector<std::string_view> query_words(std::string_view query);
// The word that names all files below a folder of the snapshot, by its path_of(): in:"Data/My ""own"" folder".
std::string query_in_folder(std::string_view path);
// The shortest time, in seconds, that the query wants a file to be younger than ("added<6h", "age<=2"); none if no word
// of it asks that. A snapshot that is to answer such a query must not be old against that time.
std::optional<std::int64_t> search_period(std::string_view query);

} // namespace wtng
