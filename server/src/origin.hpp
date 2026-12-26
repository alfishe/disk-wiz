// origin.hpp — where a file was downloaded from, as browsers and mail programs note it on the
// file. It is on the file, not in a snapshot: each file asked costs a call of the system.
#pragma once

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wtng::server {

// The address without user name, query and fragment, or "" if the file is marked as downloaded but
// the address is not known. Nothing if there is no mark.
std::optional<std::string> download_origin(const std::filesystem::path& file);

// Which of `count` files were downloaded from an address with `wanted` in it (any case; "*": from anywhere). Files are
// asked in their order, by several threads, until `limit` is over: `examined` says how many were. `path_of(i)` is called
// from these threads; an empty path is a file that must not be opened.
struct Downloaded {
    std::vector<std::size_t> files;   // ascending
    std::size_t examined = 0;
};
Downloaded find_downloaded(std::size_t count, const std::function<std::filesystem::path(std::size_t)>& path_of, std::string_view wanted,
                           std::chrono::milliseconds limit);
bool is_from(std::string_view address, std::string_view wanted);   // `address` as download_origin() tells it

// The parts of it that do not touch the disk.
std::string without_secrets(std::string_view url);
std::optional<std::string> origin_from_zone(std::string_view zone_identifier);   // text of the Windows mark

} // namespace wtng::server
