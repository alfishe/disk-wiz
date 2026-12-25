// cache.hpp — C++ epoch serialization / deserialization interface.
#pragma once

#include "wtng/file_store.hpp"
#include <filesystem>

namespace wtng {

// Serializes a frozen epoch to a binary file.
// Returns true on success, false on failure.
bool serialize_epoch(const FileStoreEpoch& epoch, const std::filesystem::path& out_path);

// Deserializes a frozen epoch from a binary file.
// Returns a valid EpochPtr on success, nullptr on failure. A file of an older format is removed.
EpochPtr deserialize_epoch(const std::filesystem::path& in_path, std::uint64_t generation);

// Removes every saved epoch of an older format in `dir`: nobody can read it any more, and one of a folder that is not
// opened again would stay for ever. Returns how many.
std::size_t remove_older_epochs(const std::filesystem::path& dir);

} // namespace wtng
