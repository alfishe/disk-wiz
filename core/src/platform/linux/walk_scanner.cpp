// platform/linux/walk_scanner.cpp — Linux fast-path backend (compiled only on Linux).
//
// Lists each directory with getdents64 and asks for its entries' metadata relative to the open
// descriptor, so the kernel resolves one path per directory instead of one per entry, and no
// std::filesystem path is built per entry. The order and grouping are level_walk.hpp's, and what
// is reported is what the portable walker reports (that one is the test oracle).
//
// Not yet here: the XFS bulkstat and btrfs tree-search accelerators (TDD 02).
#include "platform/linux/stat.hpp"
#include "scan/level_walk.hpp"
#include "scan/unreadable.hpp"
#include "wtng/disk_space.hpp"
#include "wtng/fs_entry.hpp"
#include "wtng/scanner.hpp"

#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <memory>
#include <shared_mutex>
#include <sstream>
#include <string>
#include <unordered_set>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/vfs.h>
#include <unistd.h>
#include <vector>

namespace wtng {
namespace {

using detail::Item;
using detail::Listing;

class Descriptor {
public:
    explicit Descriptor(int fd) : fd_(fd) {}
    ~Descriptor() { if (fd_ >= 0) ::close(fd_); }
    Descriptor(const Descriptor&) = delete;
    Descriptor& operator=(const Descriptor&) = delete;
    int get() const { return fd_; }
private:
    const int fd_;
};

// What directories are on, asked once for each file system. xfs adds up counters of all processors for every answer: with two
// questions for each directory that was a tenth of a scan. For one scan only, as numbers of devices are used again.
class FileSystems {
public:
    struct Known {
        std::uint64_t device;
        bool made_up;           // procfs and sysfs report sizes that occupy no disk space (/proc/kcore is terabytes)
        bool mounts_on_entry;   // autofs: a directory of it is one of another file system once it is opened
        bool keeps_rights;      // not FAT, NTFS or a share, where every file "may be run"
        linux_fs::SharingVolume sharing;
    };
    Known of(int dir, std::uint64_t device) {
        {
            std::shared_lock lock(mu_);
            for (const Known& k : known_) if (k.device == device) return k;
        }
        struct statfs s;
        if (::fstatfs(dir, &s) != 0) return {device, false, true, false, {}};
        const Known k{device, s.f_type == 0x9fa0 /* proc */ || s.f_type == 0x62656572 /* sysfs */,
                      linux_fs::mounts_on_entry(static_cast<std::uint64_t>(s.f_type)),
                      linux_fs::keeps_rights(static_cast<std::uint64_t>(s.f_type)), linux_fs::sharing_volume(dir, device)};
        std::unique_lock lock(mu_);
        known_.push_back(k);    // twice, if two threads came at once
        return k;
    }

    // A scan is of one file system, as on the other systems: what is mounted below the start from elsewhere (another
    // disk, a network drive, /proc, the layers of a container, the image of a snap) takes no space on this one, and
    // would be counted a second time or take hours to read. Those directories stay in the tree, empty.
    void begin(const std::string& start) {
        std::error_code ec;
        const std::filesystem::path real = std::filesystem::canonical(start, ec);
        if (ec) return;
        std::stringstream table;
        table << std::ifstream("/proc/self/mountinfo").rdbuf();
        const auto cut = [](std::string path) {
            while (!path.empty() && path.back() == '/') path.pop_back();
            return path;
        };
        const std::string from = cut(real.string()), to = cut(start);
        std::unique_lock lock(mu_);
        for (const std::string& mount : foreign_mounts(table.str(), real.string())) other_.insert(to + mount.substr(from.size()));
    }
    bool is_other(const std::string& path) {
        std::shared_lock lock(mu_);
        return !other_.empty() && other_.contains(path);
    }

private:
    std::shared_mutex mu_;
    std::vector<Known> known_;
    std::unordered_set<std::string> other_;     // as the walk names them
};

// An unreadable directory keeps whatever was listed before the failure.
void list_directory(const std::string& path, bool is_root, FileSystems& systems, Listing& out) {
    if (is_root) systems.begin(path);
    else if (systems.is_other(path)) return;
    const Descriptor dir(::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | (is_root ? 0 : O_NOFOLLOW)));
    if (dir.get() < 0) {
        out.unreadable = detail::means_unreadable(errno);
        return;
    }
    // Which file system this is: as the listing of the parent told it, else asked (the start, and what is not certain).
    std::uint64_t device = out.device;
    if (struct stat self; device == 0 && ::fstat(dir.get(), &self) == 0) device = static_cast<std::uint64_t>(self.st_dev);
    const FileSystems::Known on = device != 0 ? systems.of(dir.get(), device) : FileSystems::Known{0, false, true, false, {}};
    if (on.made_up && !is_root) return;
    const linux_fs::SharingVolume& volume = on.sharing;
    alignas(struct dirent64) char buffer[32 * 1024];
    for (;;) {
        const long got = ::syscall(SYS_getdents64, dir.get(), buffer, sizeof buffer);
        if (got < 0) out.unreadable = detail::means_unreadable(errno);
        if (got <= 0) return;
        for (long at = 0; at < got;) {
            const auto* entry = reinterpret_cast<const struct dirent64*>(buffer + at);
            at += entry->d_reclen;
            const char* name = entry->d_name;
            if (name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0'))) continue;
            linux_fs::Metadata m;
            if (!linux_fs::stat_at(dir.get(), name, m, &volume, &on.keeps_rights)) continue;   // gone meanwhile

            Item item{};
            item.name_at = static_cast<std::uint32_t>(out.names.size());
            item.name_len = static_cast<std::uint16_t>(std::strlen(name));
            item.device = m.device;
            item.device_certain = linux_fs::device_is_certain(m, device, on.mounts_on_entry);
            item.inode = m.inode;
            item.mtime = m.mtime;
            item.added = m.added;
            item.flags = m.flags;
            item.logical = m.logical;
            item.allocated = m.allocated;
            item.sharing = m.sharing;
            out.names.append(name, item.name_len);
            out.items.push_back(item);
        }
    }
}

class LinuxWalker final : public detail::LevelWalker {
public:
    std::string_view name() const noexcept override { return "linux-walk"; }

private:
    void list(const std::string& path, bool is_root, Listing& out) const override {
        list_directory(path, is_root, systems_, out);
    }
    std::string start_of(const std::filesystem::path& start) const override { return start.string(); }
    mutable FileSystems systems_;       // a scanner is made for each scan
};

} // namespace

std::unique_ptr<Scanner> make_platform_scanner(const ScanTarget& target, const ScanOptions& opts) {
    if (target.roots.empty()) return nullptr;
    if (!opts.scanner_override.empty() && opts.scanner_override != "linux-walk") return nullptr;
    return std::make_unique<LinuxWalker>();
}

} // namespace wtng
