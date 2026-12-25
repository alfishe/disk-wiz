// open_files.hpp — files that a program holds open and has written to, as the system tells it.
#pragma once

#include <filesystem>
#include <stop_token>
#include <string>
#include <vector>

namespace wtng {

// Paths in UTF-8, all of the volume or the machine: some may lie outside `root`. Those of other users may be missing, so this
// adds to what the change history tells and replaces nothing. Always empty on Linux, where inotify tells of every write.
//   macOS: the open files of every process that this user may ask about.
//   Windows: the USN journal has their first write, but not their closing.
std::vector<std::string> files_being_written(const std::filesystem::path& root, std::stop_token cancel = {});

} // namespace wtng
