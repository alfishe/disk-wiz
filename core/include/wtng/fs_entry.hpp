// fs_entry.hpp — the one place that reads file metadata for the portable walker and for
// catch-up reconciliation, so both report identical sizes, times and flags on every OS.
#pragma once

#include "wtng/types.hpp"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace wtng {

// Engine strings are UTF-8 everywhere. std::filesystem::path(std::string) would use the ANSI
// code page on Windows, so every conversion goes through these two.
std::filesystem::path utf8_path(std::string_view utf8);
std::string to_utf8(const std::filesystem::path&);

struct FsEntry {
    std::string name;               // leaf name, UTF-8
    std::filesystem::path path;
    std::uint64_t logical = 0;      // 0 for directories and symlinks
    std::uint64_t allocated = 0;    // 0 for directories and symlinks
    std::int64_t mtime_unix = 0;
    NodeFlags flags = NodeFlags::None;
    std::uint32_t added = 0;        // when it came into this folder, 0 if not known; see arrivals.hpp
    std::uint32_t created = 0;      // on macOS, as FileEvent::created
    Sharing sharing{};              // with other files
    std::uint64_t device = 0;       // 0 on Windows
    std::uint64_t inode = 0;        // 0 on Windows
};

// Metadata of the object itself (symlinks and junctions are not followed).
bool stat_entry(const std::filesystem::path&, FsEntry& out);

// Immediate children. Returns false if the directory cannot be opened or read to the end.
bool list_dir(const std::filesystem::path&, std::vector<FsEntry>& out);

// Whether a scan rooted on `root_device` walks into this child directory.
bool should_descend(const FsEntry& dir, std::uint64_t root_device);

} // namespace wtng
