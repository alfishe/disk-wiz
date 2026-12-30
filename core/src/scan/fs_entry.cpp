// fs_entry.cpp — POSIX lstat / Windows directory metadata (see fs_entry.hpp).
#include "wtng/fs_entry.hpp"
#if defined(_WIN32)
#  include "platform/win/directory.hpp"
#endif

#include <cerrno>
#include <chrono>
#include <memory>
#include <system_error>

#if !defined(_WIN32)
#  include <dirent.h>
#  include <sys/stat.h>
#endif
#if defined(__linux__)
#  include <sys/vfs.h>
#  include "platform/linux/stat.hpp"
#endif
#if defined(__APPLE__)
#  include "platform/mac/attributes.hpp"
#endif

namespace wtng {

namespace fs = std::filesystem;

fs::path utf8_path(std::string_view utf8) {
    return fs::path(std::u8string(utf8.begin(), utf8.end()));
}

std::string to_utf8(const fs::path& p) {
    const std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}

#if defined(_WIN32)
namespace {

bool fill_entry(FsEntry& out, const fs::path& p) {
    std::error_code ec;
    const fs::file_status st = fs::symlink_status(p, ec);
    if (ec || st.type() == fs::file_type::not_found) return false;
    if (st.type() == fs::file_type::directory) {
        out.flags = NodeFlags::Directory;
    } else if (st.type() == fs::file_type::regular) {
        const auto size = fs::file_size(p, ec);
        if (!ec) out.logical = out.allocated = size;
    } else {
        out.flags = NodeFlags::Symlink;   // symlinks, junctions and other reparse points
        return true;
    }
    const auto t = fs::last_write_time(p, ec);
    if (!ec) {
        const auto sys = std::chrono::clock_cast<std::chrono::system_clock>(t);
        out.mtime_unix = std::chrono::floor<std::chrono::seconds>(sys).time_since_epoch().count();
    }
    return true;
}

}  // namespace
#endif

bool stat_entry(const fs::path& p, FsEntry& out) {
    out = FsEntry{};
    out.path = p;
    out.name = to_utf8(p.filename());
#if defined(_WIN32)
    if (!fill_entry(out, p)) return false;
    if (!has(out.flags, NodeFlags::Directory) && !has(out.flags, NodeFlags::Symlink)) {
        const win::Handle file(win::extended(p), FILE_READ_ATTRIBUTES, FILE_FLAG_OPEN_REPARSE_POINT);
        FILE_STANDARD_INFO info{};
        if (file && ::GetFileInformationByHandleEx(file.get(), FileStandardInfo, &info, sizeof info)) {
            out.allocated = static_cast<std::uint64_t>(info.AllocationSize.QuadPart);
        }
    }
    if (!has(out.flags, NodeFlags::Symlink)) {
        WIN32_FILE_ATTRIBUTE_DATA times{};
        if (::GetFileAttributesExW(win::extended(p).c_str(), GetFileExInfoStandard, &times)) {
            LARGE_INTEGER created;
            created.LowPart = times.ftCreationTime.dwLowDateTime;
            created.HighPart = static_cast<LONG>(times.ftCreationTime.dwHighDateTime);
            out.added = added_seconds(win::unix_seconds(created));
        }
    }
    return true;
#elif defined(__linux__)
    linux_fs::Metadata m;
    if (!linux_fs::stat_at(AT_FDCWD, p.c_str(), m)) return false;
    out.device = m.device;
    out.inode = m.inode;
    out.mtime_unix = m.mtime;
    out.added = m.added;
    out.flags = m.flags;
    out.logical = m.logical;
    out.allocated = m.allocated;
    out.sharing = m.sharing;
    return true;
#else
    struct stat st;
    if (::lstat(p.c_str(), &st) != 0) return false;
    out.device = static_cast<std::uint64_t>(st.st_dev);
    out.inode = static_cast<std::uint64_t>(st.st_ino);
    out.mtime_unix = static_cast<std::int64_t>(st.st_mtime);
    if (S_ISDIR(st.st_mode)) {
        out.flags = NodeFlags::Directory;
    } else if (S_ISLNK(st.st_mode)) {
        out.flags = NodeFlags::Symlink;
    } else if (S_ISREG(st.st_mode)) {
        out.logical = static_cast<std::uint64_t>(st.st_size);
        out.allocated = static_cast<std::uint64_t>(st.st_blocks) * 512u;
    }
#  if defined(__APPLE__)
    const mac::More more = mac::more_of(p.c_str(), st);
    out.added = more.added;
    out.created = more.created;
    out.sharing = more.sharing;
    out.logical = more.logical;         // with every fork, as the scanners have it
    if (more.executable) out.flags |= NodeFlags::Executable;
    if (st.st_flags & SF_DATALESS) out.flags |= NodeFlags::Placeholder;
    if (st.st_flags & UF_COMPRESSED) out.flags |= NodeFlags::Compressed;
#  endif
    return true;
#endif
}

#if defined(_WIN32)
bool list_dir(const fs::path& dir, std::vector<FsEntry>& out) {
    out.clear();
    return win::for_each_entry(win::extended(dir), [&](const FILE_ID_BOTH_DIR_INFO& found, const win::Volume& volume, HANDLE at) {
        const win::Metadata m = win::metadata_of(found, volume, at);
        const std::size_t units = found.FileNameLength / sizeof(wchar_t);
        FsEntry e;
        e.path = dir / std::wstring_view(found.FileName, units);
        win::append_utf8(e.name, found.FileName, units);
        e.flags = m.flags;
        e.logical = m.logical;
        e.allocated = m.allocated;
        e.mtime_unix = m.mtime;
        e.added = m.added;
        e.sharing = m.sharing;
        out.push_back(std::move(e));
    });
}
#else
// Not std::filesystem::directory_iterator: in libstdc++ its constructor is noexcept, so
// running out of memory inside it ends the process.
bool list_dir(const fs::path& dir, std::vector<FsEntry>& out) {
    out.clear();
    struct Close {
        void operator()(DIR* d) const noexcept { ::closedir(d); }
    };
    const std::unique_ptr<DIR, Close> handle(::opendir(dir.c_str()));
    if (!handle) return false;
    for (;;) {
        errno = 0;
        const dirent* found = ::readdir(handle.get());
        if (!found) return errno == 0;
        const std::string_view name(found->d_name);
        if (name == "." || name == "..") continue;
        FsEntry e;
        if (stat_entry(dir / name, e)) out.push_back(std::move(e));
    }
}
#endif

bool should_descend(const FsEntry& dir, std::uint64_t root_device) {
    if (!has(dir.flags, NodeFlags::Directory)) return false;
#if defined(__APPLE__)
    // Other volumes, and the firmlink views that would count everything twice.
    if (dir.device != root_device) return false;
    const std::string p = dir.path.string();
    if (p == "/System/Volumes" || p == "/Volumes") return false;
#elif defined(__linux__)
    (void)root_device;
    // procfs and sysfs report sizes that occupy no disk space (/proc/kcore is terabytes).
    struct statfs s;
    if (::statfs(dir.path.c_str(), &s) == 0 &&
        (s.f_type == 0x9fa0 /* proc */ || s.f_type == 0x62656572 /* sysfs */)) {
        return false;
    }
#else
    (void)root_device;
#endif
    return true;
}

} // namespace wtng
