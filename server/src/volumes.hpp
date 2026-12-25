// volumes.hpp — the drives worth offering, and where scans end. The list is that of the engine (wtng/volumes.hpp),
// the same that the windows show.
#pragma once

#include "wtng/volumes.hpp"

#include <string>
#include <vector>

namespace wtng::server {

// A network drive that does not answer in time is listed as not ready, so that listing never waits for a dead server.
inline std::vector<Volume> list_volumes() { return volumes(); }

// Where a scan ends inside a directory tree, because another file system begins there. Asks no drive anything, so
// it is cheap enough for every request. Always empty on Windows: every drive has a root of its own there. On Linux
// also /proc and the layers of containers; on macOS the drives.
std::vector<std::string> mount_points();
// Those of them that hold files of the user: the drives of the list above, by their names alone. What a note names.
std::vector<std::string> storage_mounts();

} // namespace wtng::server
