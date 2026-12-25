// to_trash.hpp — moving a file or folder to the trash of the user (doc 14 section 1). Never anything else:
// what the trash cannot take stays where it is, and nothing is ever deleted for good.
#pragma once

#include "wtng/file_store.hpp"

#include <filesystem>
#include <string>

namespace wtng {

struct Trashed {
    bool ok = false;
    std::string problem;                // why not, for the user
    std::filesystem::path now_at;       // where it is now, if the system tells
};

// Without a further question. Refuses the root of a file system, the user's home and what holds it.
Trashed move_to_trash(const std::filesystem::path&);

// The same for a node of a snapshot, if what is on the disk now is what the snapshot shows: another file
// may have its name since. Not for the root of the snapshot, and not for what is in a trash already.
Trashed move_to_trash(const FileStoreEpoch&, NodeId);

// Where a node is on the disk. The epoch has to know its location.
std::filesystem::path place_on_disk(const FileStoreEpoch&, NodeId);

} // namespace wtng
