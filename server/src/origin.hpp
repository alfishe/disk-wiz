// origin.hpp — where a file was downloaded from, as browsers and mail programs note it on the
// file. Read for single files only: over a whole disk it would cost more than the scan.
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace wtng::server {

// The address without user name, query and fragment, or "" if the file is marked as downloaded but
// the address is not known. Nothing if there is no mark.
std::optional<std::string> download_origin(const std::filesystem::path& file);

// The parts of it that do not touch the disk.
std::string without_secrets(std::string_view url);
std::optional<std::string> origin_from_zone(std::string_view zone_identifier);   // text of the Windows mark

} // namespace wtng::server
