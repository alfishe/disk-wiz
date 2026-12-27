// platform/linux/extents.hpp — which files are copies that share their bytes (`cp --reflink`, which `cp` does by itself where
// it can). Neither stat nor a listing tells: it takes the map of the file, so the file has to be opened.
#pragma once

#include "platform/shared_map.hpp"

#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <linux/btrfs.h>
#include <linux/fiemap.h>
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <unistd.h>

namespace wtng::linux_fs {

// The file system that something is on, if files on it can share extents.
struct SharingVolume {
    bool shares = false;
    std::uint64_t id = 0;
};

inline SharingVolume sharing_volume(int fd, std::uint64_t device) {
    constexpr std::uint32_t kXfs = 0x58465342, kBtrfs = 0x9123683E;
    struct statfs s;
    if (::fstatfs(fd, &s) != 0) return {};
    if (static_cast<std::uint32_t>(s.f_type) == kXfs) return {true, device};
    if (static_cast<std::uint32_t>(s.f_type) != kBtrfs) return {};
    // Each subvolume has a device number of its own, and files share across them.
    btrfs_ioctl_fs_info_args info{};
    if (::ioctl(fd, BTRFS_IOC_FS_INFO, &info) != 0) return {true, device};
    std::uint64_t id = 0;
    std::memcpy(&id, info.fsid, sizeof id);
    return {true, id};
}

inline MapPiece piece_of(const fiemap_extent& e) {
    constexpr std::uint32_t kNotOnDisk = FIEMAP_EXTENT_UNKNOWN | FIEMAP_EXTENT_DELALLOC | FIEMAP_EXTENT_DATA_INLINE;
    MapPiece p{e.fe_logical, e.fe_physical, e.fe_length, MapPiece::Own};
    if (e.fe_flags & kNotOnDisk) return p;
    if (e.fe_flags & FIEMAP_EXTENT_SHARED) p.kind = MapPiece::Shared;
    else if (e.fe_flags & FIEMAP_EXTENT_UNWRITTEN) p.kind = MapPiece::Room;
    return p;
}

// `flags`: FIEMAP_FLAG_SYNC to have what was written to the file on the disk first.
inline Sharing sharing_of_extents(int fd, std::uint64_t volume, std::uint64_t size, std::uint32_t flags = 0) {
    constexpr unsigned kAtOnce = 32;
    alignas(fiemap) char buffer[sizeof(fiemap) + kAtOnce * sizeof(fiemap_extent)];
    SharedMap shared(size);
    for (bool more = size != 0; more;) {
        std::memset(buffer, 0, sizeof buffer);
        auto* map = reinterpret_cast<fiemap*>(buffer);
        map->fm_start = shared.next();
        map->fm_length = size - shared.next();
        map->fm_extent_count = kAtOnce;
        map->fm_flags = flags;
        if (::ioctl(fd, FS_IOC_FIEMAP, map) != 0) return {};
        const auto* extents = reinterpret_cast<const fiemap_extent*>(buffer + sizeof(fiemap));
        more = map->fm_mapped_extents != 0;
        for (unsigned i = 0; more && i < map->fm_mapped_extents; ++i) {
            more = shared.add(piece_of(extents[i])) && !(extents[i].fe_flags & FIEMAP_EXTENT_LAST);
        }
    }
    return shared.group(volume);
}

// Of a file below `dir`. `known`: the volume of the directory, if the caller knows it. Nothing if this user may not read it.
// `recent`: it was changed so lately that the change may not be on the disk. The map does not tell of such a change, so a file that
// seems to share is asked again, after its own changes were written out. That settles how much room it takes: `allocated` follows.
inline Sharing sharing_of(int dir, const char* name, std::uint64_t device, std::uint64_t size, std::uint64_t& allocated, bool recent,
                          const SharingVolume* known) {
    const int fd = ::openat(dir, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
    if (fd < 0) return {};
    const SharingVolume volume = known ? *known : sharing_volume(fd, device);
    Sharing sharing = volume.shares ? sharing_of_extents(fd, volume.id, size) : Sharing{};
    if (sharing.group != 0 && recent) {
        sharing = sharing_of_extents(fd, volume.id, size, FIEMAP_FLAG_SYNC);
        if (struct stat now; ::fstat(fd, &now) == 0) allocated = static_cast<std::uint64_t>(now.st_blocks) * 512u;
    }
    ::close(fd);
    return sharing;
}

} // namespace wtng::linux_fs
