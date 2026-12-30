// platform/mac/attributes.hpp — what stat does not tell about a file: when it appeared where it is,
// and with which files it shares its bytes. For the scanners and for fs_entry alike.
//
// The creation time does not tell the first: setting an old mtime, as unpacking an archive and `cp -p`
// do, moves it back too. The "added" time of the directory entry does, and nothing sets it back. A move to another
// folder sets it, so the creation time goes along for arrivals.hpp to tell the two apart.
#pragma once

#include "wtng/types.hpp"

#include <algorithm>
#include <cstring>
#include <fcntl.h>
#include <string_view>
#include <sys/attr.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/vnode.h>
#include <unistd.h>

namespace wtng::mac {

// The later of the two; a file system without the added time leaves the creation time.
inline std::uint32_t added_of(const struct timespec& created, const struct timespec& added) {
    return std::max(added_seconds(created.tv_sec), added_seconds(added.tv_sec));
}

// For arrivals.hpp, see FileEvent::created: 0 for a file with several names.
inline std::uint32_t created_of(std::uint32_t names, const struct timespec& created) { return names > 1 ? 0 : added_seconds(created.tv_sec); }

// Takes the attributes in the order in which the system packs them.
class Unpacker {
public:
    explicit Unpacker(const char* at) : at_(at) {}
    template <typename T>
    T take(bool there) {
        T value{};
        if (there) {
            std::memcpy(&value, at_, sizeof value);
            at_ += sizeof value;
        }
        return value;
    }
    const char* at() const { return at_; }

private:
    const char* at_;
};

inline Sharing sharing_of(std::uint64_t device, std::uint64_t inode, std::uint32_t links, std::uint64_t clone_id,
                          std::uint64_t ext_flags) {
    if (links > 1) return Sharing::hard_link(device, inode);
    if (clone_id == 0 || !(ext_flags & EF_MAY_SHARE_BLOCKS)) return {};
    return {Sharing::group_of(device, clone_id, 2), false};
}

// Whether a file system (as statfs names its kind) keeps the rights of a file. The others make them up: on a FAT or
// exFAT volume and on a share every file "may be run", so there the right to run a file says nothing.
inline bool keeps_rights(std::string_view kind) {
    for (const std::string_view made_up : {"msdos", "exfat", "ntfs", "smbfs", "afpfs", "webdav", "ftp", "cd9660", "udf"}) {
        if (kind == made_up) return false;
    }
    return true;
}
inline bool keeps_rights_at(const char* path) {
    struct statfs on;
    return ::statfs(path, &on) == 0 && keeps_rights(on.f_fstypename);
}
inline bool may_be_run(std::uint32_t mode) { return (mode & (S_IXUSR | S_IXGRP | S_IXOTH)) != 0; }

struct More {
    std::uint32_t added = 0;
    std::uint32_t created = 0;
    Sharing sharing;
    bool executable = false;    // a file that somebody may run, on a file system that keeps such rights
    // What a file is long with all its forks, as a listing of its folder has it: `st_size` is the data alone, and a
    // resource fork would read as room beyond the end of the file. `st_size` where the system does not say.
    std::uint64_t logical = 0;
};

// `rights_kept`: whether the file system keeps rights, if the caller knows; else each file that may be run is asked.
inline More more_of(const char* path, const struct stat& st, const bool* rights_kept = nullptr) {
    struct attrlist want{};
    want.bitmapcount = ATTR_BIT_MAP_COUNT;
    want.commonattr = ATTR_CMN_RETURNED_ATTRS | ATTR_CMN_ADDEDTIME;
    if (S_ISREG(st.st_mode)) want.fileattr = ATTR_FILE_TOTALSIZE;
    want.forkattr = ATTR_CMNEXT_CLONEID | ATTR_CMNEXT_EXT_FLAGS;
    alignas(8) char got[128] = {};
    More more;
    more.created = created_of(S_ISREG(st.st_mode) ? st.st_nlink : 1, st.st_birthtimespec);
    more.logical = S_ISREG(st.st_mode) && st.st_size > 0 ? static_cast<std::uint64_t>(st.st_size) : 0;
    more.executable = S_ISREG(st.st_mode) && may_be_run(st.st_mode) && (rights_kept ? *rights_kept : keeps_rights_at(path));
    if (::getattrlistat(AT_FDCWD, path, &want, got, sizeof got, FSOPT_NOFOLLOW | FSOPT_ATTR_CMN_EXTENDED) != 0) {
        more.added = added_of(st.st_birthtimespec, {});
        if (S_ISREG(st.st_mode) && st.st_nlink > 1) {
            more.sharing = Sharing::hard_link(static_cast<std::uint64_t>(st.st_dev), static_cast<std::uint64_t>(st.st_ino));
        }
        return more;
    }
    Unpacker in(got + sizeof(std::uint32_t));
    const auto returned = in.take<attribute_set_t>(true);
    more.added = added_of(st.st_birthtimespec, in.take<struct timespec>(returned.commonattr & ATTR_CMN_ADDEDTIME));
    const auto total = in.take<std::int64_t>(returned.fileattr & ATTR_FILE_TOTALSIZE);
    const auto clone_id = in.take<std::uint64_t>(returned.forkattr & ATTR_CMNEXT_CLONEID);
    const auto ext_flags = in.take<std::uint64_t>(returned.forkattr & ATTR_CMNEXT_EXT_FLAGS);
    if (S_ISREG(st.st_mode)) {
        if ((returned.fileattr & ATTR_FILE_TOTALSIZE) && total > 0) more.logical = static_cast<std::uint64_t>(total);
        more.sharing = sharing_of(static_cast<std::uint64_t>(st.st_dev), static_cast<std::uint64_t>(st.st_ino),
                                  st.st_nlink, clone_id, ext_flags);
    }
    return more;
}

// The attributes that a listing asks for, and one entry of its answer.
inline struct attrlist listing_attributes() {
    struct attrlist want{};
    want.bitmapcount = ATTR_BIT_MAP_COUNT;
    want.commonattr = ATTR_CMN_RETURNED_ATTRS | ATTR_CMN_NAME | ATTR_CMN_OBJTYPE | ATTR_CMN_FILEID | ATTR_CMN_CRTIME |
                      ATTR_CMN_MODTIME | ATTR_CMN_ADDEDTIME | ATTR_CMN_FLAGS | ATTR_CMN_ACCESSMASK;
    want.dirattr = ATTR_DIR_MOUNTSTATUS;
    want.fileattr = ATTR_FILE_LINKCOUNT | ATTR_FILE_TOTALSIZE | ATTR_FILE_ALLOCSIZE;
    want.forkattr = ATTR_CMNEXT_CLONEID | ATTR_CMNEXT_EXT_FLAGS;
    return want;
}
constexpr std::uint64_t kListingOptions = FSOPT_ATTR_CMN_EXTENDED;   // `forkattr` holds the extended attributes

// Whether another file system is mounted on a directory, as the listing of its parent tells it. A scan stays on the
// file system of its start; where the listing says that nothing is mounted, the directory is on the device of its
// parent and nobody has to open it and ask (a call for each directory of a scan). Told so on 977 688 directories of a
// system disk, the same as their devices say, but for /System/Volumes/Data: mounted, and of the device of /. HFS+
// tells it too. Where it is not told, or something is mounted, the directory is asked as before.
enum class Mounted { Unknown, No, Yes };

// False if the entry has no name or no identity. `rights_kept`: of the file system that is listed (keeps_rights).
inline bool unpack_entry(const char* entry, std::uint64_t device, FileEvent& ev, const char*& name, Mounted* mounted = nullptr,
                         bool rights_kept = true) {
    Unpacker in(entry + sizeof(std::uint32_t));
    const auto got = in.take<attribute_set_t>(true);
    const char* const name_at = in.at();
    const auto name_ref = in.take<attrreference_t>(got.commonattr & ATTR_CMN_NAME);
    const auto type = in.take<std::uint32_t>(got.commonattr & ATTR_CMN_OBJTYPE);
    const auto created = in.take<struct timespec>(got.commonattr & ATTR_CMN_CRTIME);
    const auto modified = in.take<struct timespec>(got.commonattr & ATTR_CMN_MODTIME);
    const auto mode = in.take<std::uint32_t>(got.commonattr & ATTR_CMN_ACCESSMASK);
    const auto flags = in.take<std::uint32_t>(got.commonattr & ATTR_CMN_FLAGS);
    const auto id = in.take<std::uint64_t>(got.commonattr & ATTR_CMN_FILEID);
    const auto added = in.take<struct timespec>(got.commonattr & ATTR_CMN_ADDEDTIME);
    const auto mount_status = in.take<std::uint32_t>(got.dirattr & ATTR_DIR_MOUNTSTATUS);
    const auto links = in.take<std::uint32_t>(got.fileattr & ATTR_FILE_LINKCOUNT);
    const auto logical = in.take<std::int64_t>(got.fileattr & ATTR_FILE_TOTALSIZE);
    const auto allocated = in.take<std::int64_t>(got.fileattr & ATTR_FILE_ALLOCSIZE);
    const auto clone_id = in.take<std::uint64_t>(got.forkattr & ATTR_CMNEXT_CLONEID);
    const auto ext_flags = in.take<std::uint64_t>(got.forkattr & ATTR_CMNEXT_EXT_FLAGS);
    if (!(got.commonattr & ATTR_CMN_FILEID) || name_ref.attr_length == 0) return false;
    name = name_at + name_ref.attr_dataoffset;
    if (std::string_view(name) == "." || std::string_view(name) == "..") return false;

    ev.id = id;
    ev.logical = logical > 0 ? static_cast<std::uint64_t>(logical) : 0;
    ev.allocated = allocated > 0 ? static_cast<std::uint64_t>(allocated) : 0;
    ev.mtime_unix = modified.tv_sec;
    ev.added = added_of(created, added);
    ev.created = created_of(type == VREG ? links : 1, created);
    if (flags & SF_DATALESS) ev.flags |= NodeFlags::Placeholder;
    if (flags & UF_COMPRESSED) ev.flags |= NodeFlags::Compressed;
    if (mounted) {
        *mounted = !(got.dirattr & ATTR_DIR_MOUNTSTATUS) ? Mounted::Unknown
                 : mount_status & (DIR_MNTSTATUS_MNTPOINT | DIR_MNTSTATUS_TRIGGER) ? Mounted::Yes : Mounted::No;
    }
    if (type == VDIR) {
        ev.flags |= NodeFlags::Directory;
    } else if (type == VLNK) {
        ev.flags |= NodeFlags::Symlink;
        ev.logical = ev.allocated = 0;
    } else if (type == VREG) {
        if (rights_kept && may_be_run(mode)) ev.flags |= NodeFlags::Executable;
        ev.sharing = sharing_of(device, id, links, clone_id, ext_flags);
    }
    return true;
}

} // namespace wtng::mac
