// platform/linux/stat.hpp — lstat with the creation time, shared by the walker and by fs_entry
// (which catch-up compares against), so that both report the same.
#pragma once

#include "platform/linux/extents.hpp"
#include "wtng/types.hpp"

#include <cstdint>
#include <ctime>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/vfs.h>

namespace wtng::linux_fs {

// Linux writes a change to the disk after half a minute, and a busy disk takes its time.
constexpr std::int64_t kOnDiskAfter = 120;

struct Metadata {
    NodeFlags flags = NodeFlags::None;
    std::uint64_t logical = 0, allocated = 0;
    std::int64_t mtime = 0;
    std::uint32_t added = 0;   // 0 where the file system does not record it
    std::uint64_t device = 0, inode = 0;
    Sharing sharing;           // hard links, and files that share all their extents (reflinks)
    // A directory of which the system says that entering it mounts nothing (a file system of a network marks where
    // another one of the server begins). It cannot say so of autofs, which the walker knows by the file system.
    bool mounts_nothing = false;
};

// What statx tells with its attributes, and with those that it is able to tell at all.
inline bool mounts_nothing(std::uint64_t attributes, std::uint64_t told) {
    return (told & STATX_ATTR_AUTOMOUNT) && !(attributes & STATX_ATTR_AUTOMOUNT);
}

// A file system (as statfs names its kind) of which a directory is one of another file system once it is opened:
// autofs mounts at the first step into one.
inline bool mounts_on_entry(std::uint64_t kind) { return kind == 0x0187; }

// Whether a directory, once it is opened, is on the device that was told of it in the listing of the one above, which
// is on `listed` (0: not known) of a file system that is `listed_mounts_on_entry`. Then its own listing need not ask.
// Where something is mounted the device is another one (also where autofs is, before it has mounted), and a
// subvolume of btrfs has its own: those are asked, as every directory was.
inline bool device_is_certain(const Metadata& dir, std::uint64_t listed, bool listed_mounts_on_entry) {
    return !listed_mounts_on_entry && dir.mounts_nothing && listed != 0 && dir.device == listed;
}

// Whether a file system (as statfs names its kind) keeps the rights of a file. The others make them up: on a FAT or
// NTFS volume and on a share every file "may be run", so there the right to run a file says nothing.
inline bool keeps_rights(std::uint64_t kind) {
    switch (kind) {
        case 0x4d44:        // vfat
        case 0x2011bab0:    // exfat
        case 0x5346544e:    // ntfs
        case 0x7366746e:    // ntfs3
        case 0x65735546:    // fuse: ntfs-3g and exfat-fuse more often than anything else
        case 0xff534d42:    // cifs
        case 0xfe534d42:    // smb2
        case 0x01021997:    // 9p
        case 0x786f4256:    // vboxsf
        case 0x9660:        // iso9660
        case 0x15013346:    // udf
            return false;
        default:
            return true;
    }
}

// `volume`: that of the directory if the caller knows it; else each large file is asked for its own.
// `rights_kept`: whether its file system keeps rights, if the caller knows; else each file that may be run is asked.
inline bool stat_at(int dir, const char* name, Metadata& m, const SharingVolume* volume = nullptr, const bool* rights_kept = nullptr) {
    struct statx st;
    if (::statx(dir, name, AT_SYMLINK_NOFOLLOW | AT_NO_AUTOMOUNT, STATX_BASIC_STATS | STATX_BTIME, &st) != 0) return false;
    m = {};
    m.device = static_cast<std::uint64_t>(makedev(st.stx_dev_major, st.stx_dev_minor));
    m.inode = st.stx_ino;
    m.mtime = st.stx_mtime.tv_sec;
    if (st.stx_mask & STATX_BTIME) m.added = added_seconds(st.stx_btime.tv_sec);
    if (S_ISDIR(st.stx_mode)) {
        m.flags = NodeFlags::Directory;
        m.mounts_nothing = mounts_nothing(st.stx_attributes, st.stx_attributes_mask);
    } else if (S_ISLNK(st.stx_mode)) {
        m.flags = NodeFlags::Symlink;
    } else if (S_ISREG(st.stx_mode)) {
        m.logical = st.stx_size;
        m.allocated = st.stx_blocks * 512u;
        if (st.stx_mode & (S_IXUSR | S_IXGRP | S_IXOTH)) {
            bool kept = rights_kept && *rights_kept;
            if (struct statfs on; !rights_kept && (dir == AT_FDCWD ? ::statfs(name, &on) : ::fstatfs(dir, &on)) == 0) {
                kept = keeps_rights(static_cast<std::uint64_t>(on.f_type));
            }
            if (kept) m.flags = NodeFlags::Executable;
        }
        if (st.stx_nlink > 1) {
            m.sharing = Sharing::hard_link(m.device, m.inode);
        } else if (m.allocated >= kLeastToAskForSharing && (!volume || volume->shares)) {
            const bool recent = st.stx_ctime.tv_sec + kOnDiskAfter > std::time(nullptr);
            m.sharing = sharing_of(dir, name, m.device, m.logical, m.allocated, recent, volume);
        }
    }
    return true;
}

} // namespace wtng::linux_fs
