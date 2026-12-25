// volumes.cpp — see volumes.hpp.
#include "volumes.hpp"

#include "wtng/disk_space.hpp"

#include <set>

#if defined(__linux__)
#  include <fstream>
#  include <sstream>
#  include <sys/stat.h>
#endif

namespace wtng::server {

#if defined(_WIN32)

std::vector<std::string> mount_points() { return {}; }
std::vector<std::string> storage_mounts() { return {}; }

#elif defined(__APPLE__)

// What the system remembers of each drive: no drive is asked.
std::vector<std::string> storage_mounts() {
    std::vector<std::string> out;
    for (Volume& v : volumes()) out.push_back(std::move(v.path));
    return out;
}

std::vector<std::string> mount_points() { return storage_mounts(); }

#else

namespace {

std::string mount_table() {
    std::stringstream table;
    table << std::ifstream("/proc/self/mountinfo").rdbuf();
    return table.str();
}

// By the names in the table. A single file that is mounted (a container has its /etc/hosts so) is no drive; a network
// drive is not asked even that, since its server may be gone.
std::set<std::string> drives(const std::string& table) {
    std::set<std::string> all;
    for (Volume& v : detail::worth_naming(detail::linux_mounted(table))) {
        struct stat at;
        if (!v.network && (::stat(v.path.c_str(), &at) != 0 || !S_ISDIR(at.st_mode))) continue;
        all.insert(std::move(v.path));
    }
    return all;
}

} // namespace

std::vector<std::string> mount_points() {
    const std::string table = mount_table();
    std::set<std::string> all = drives(table);
    for (MountPoint& m : scan_boundaries(table)) all.insert(std::move(m.at));
    return {all.begin(), all.end()};
}

std::vector<std::string> storage_mounts() {
    const std::set<std::string> all = drives(mount_table());
    return {all.begin(), all.end()};
}

#endif

} // namespace wtng::server
