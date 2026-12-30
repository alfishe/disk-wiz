// cleanup.hpp — what on a disk could go, and why: old temporary files, caches, logs, conversations of agents, piles of
// copies, the trash. It only names them. A place counts as safe to delete only if a program is known to make it anew;
// that a folder is called "cache" says little: some programs keep the user's conversations in one.
#pragma once

#include "wtng/classify.hpp"
#include "wtng/file_store.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace wtng {

enum class Cleanup : std::uint8_t {
    Trash,          // deleted already
    Remade,         // downloaded or built again when it is needed: packages, compiler caches
    Cache,          // a cache: a rule of classify.hpp knows the place
    CalledCache,    // only its name says so
    Temporary,      // in a folder for temporary files, unchanged for a day
    Logs,
    Conversations,  // of agents, unchanged for 30 days
    Copies,         // many files of one kind in a folder of backups
};
std::string_view id_of(Cleanup);        // "trash", "remade", "cache", "called_cache", "temporary", "logs", "conversations", "copies"

struct CleanupPlace {
    Cleanup       what = Cleanup::Cache;
    NodeId        node = kInvalidNode;  // a folder or a file
    std::uint64_t bytes = 0;            // on the disk: of the files below it that are meant, which may not be all
    std::uint64_t files = 0;
    bool          whole = true;         // all that is in the folder is meant
    bool          safe = false;         // nothing is lost; else somebody has to look first
    bool          has_data = false;     // databases or conversations are in it
};

// Those of at least `least` bytes, the largest first. None is inside another, so their sum counts nothing twice.
std::vector<CleanupPlace> cleanup_places(const FileStoreEpoch&, const Labels&, std::int64_t now, std::uint64_t least = 100ull << 20);
// Why it is on the list and what deleting it means, as a line of English.
std::string_view reason_of(const CleanupPlace&);

} // namespace wtng
