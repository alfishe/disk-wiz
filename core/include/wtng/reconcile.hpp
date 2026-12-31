// reconcile.hpp — turn "these paths changed" into the delta that makes an epoch match disk.
#pragma once

#include "wtng/file_store.hpp"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <span>
#include <stop_token>
#include <string>
#include <vector>

namespace wtng {

// How far something is: so many of so many are done.
using Told = std::function<void(std::size_t done, std::size_t total)>;

// `root` is the canonical directory the epoch was scanned from. Every changed path is only a
// hint: the parent directory of each is listed again and compared with the epoch, so
// renames, case-only renames, type changes and coalesced events need no special handling.
// Paths outside `root` are ignored. Events are ordered parents first.
// `open`: files that a program holds open. Each is asked for its size, as the listing of a directory on Windows has the one
// from when the file was closed last. `told` hears of the folders compared, about 200 times.
std::vector<DeltaEvent> reconcile_paths(const FileStoreEpoch& epoch,
                                        const std::filesystem::path& root,
                                        std::span<const std::string> changed,
                                        std::span<const std::string> open = {},
                                        const Told& told = {});

// Files that a program holds open and goes on writing: a log, a download, the disk of a virtual machine. FSEvents and the USN
// journal tell of them when they are closed, which may be never. Asks each file of the epoch that may be one of these (written
// in the hour before the epoch was taken, or large) and all of `known_open`, which are paths on the disk, and returns those with
// another size or time than the epoch has.
std::vector<std::string> grown_files(const FileStoreEpoch& epoch, const std::filesystem::path& root,
                                     std::span<const std::string> known_open = {}, std::stop_token cancel = {});
// The same for `known_open` alone.
std::vector<std::string> changed_among(const FileStoreEpoch& epoch, const std::filesystem::path& root,
                                       std::span<const std::string> known_open, std::stop_token cancel = {});

// Directories that could not be read when the epoch was made and can be now, as paths on the disk for reconcile_paths().
// No history tells of them: nothing in them changed. A Mac under load refuses folders to a program that has every
// right to them; so a folder of 73 GB was once saved as empty. Asks each, for three seconds at most, and begins
// elsewhere for each epoch, so that all get their turn.
std::vector<std::string> readable_again(const FileStoreEpoch& epoch, const std::filesystem::path& root, std::stop_token cancel = {});

} // namespace wtng
