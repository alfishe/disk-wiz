// platform/disk_space.cpp — see disk_space.hpp.
#include "wtng/disk_space.hpp"
#include "wtng/fs_entry.hpp"
#include "wtng/human_units.hpp"

#include <algorithm>
#include <charconv>
#include <set>

#if defined(_WIN32)
#  include "platform/win/directory.hpp"
#else
#  include <cerrno>
#  include <fcntl.h>
#  include <spawn.h>
#  include <sys/stat.h>
#  include <sys/wait.h>
#  include <unistd.h>
extern char** environ;
#endif
#if defined(__APPLE__)
#  include <CoreFoundation/CoreFoundation.h>
#  include <sys/attr.h>
#  include <sys/mount.h>
#elif defined(__linux__)
#  include <fstream>
#  include <sstream>
#  include <sys/statvfs.h>
#endif
#if defined(_WIN32)
#  include <winioctl.h>
#endif

namespace wtng {

namespace fs = std::filesystem;

std::vector<std::string> parse_swaps(std::string_view table) {
    constexpr std::string_view kBlank = " \t";
    std::vector<std::string> files;
    for (bool heading = true; !table.empty(); heading = false) {
        std::string_view line = table.substr(0, table.find('\n'));
        table.remove_prefix(std::min(table.size(), line.size() + 1));
        const std::string_view name = line.substr(0, line.find_first_of(kBlank));
        line.remove_prefix(name.size());
        line.remove_prefix(std::min(line.size(), line.find_first_not_of(kBlank)));
        if (heading || name.empty() || line.substr(0, line.find_first_of(kBlank)) != "file") continue;
        // The kernel writes space, tab, newline and backslash as \ooo.
        std::string path;
        for (std::size_t i = 0; i < name.size(); ++i) {
            const auto octal = [&](std::size_t at) { return at < name.size() && name[at] >= '0' && name[at] <= '7'; };
            if (name[i] == '\\' && octal(i + 1) && octal(i + 2) && octal(i + 3)) {
                path += static_cast<char>((name[i + 1] - '0') * 64 + (name[i + 2] - '0') * 8 + (name[i + 3] - '0'));
                i += 3;
            } else {
                path += name[i];
            }
        }
        files.push_back(std::move(path));
    }
    return files;
}

// As text: the iterators of std::filesystem::path end the process when memory runs out.
bool lies_below(std::string_view file, std::string_view root) {
    while (root.ends_with('/')) root.remove_suffix(1);
    return file.starts_with(root) && file.size() > root.size() && file[root.size()] == '/';
}

namespace {

#if !defined(_WIN32)
void add_swap(DiskSpace& space, const fs::path& file, bool listed) {
    struct stat st;
    if (::lstat(file.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_blocks <= 0) return;
    space.swap.push_back({to_utf8(file), static_cast<std::uint64_t>(st.st_blocks) * 512u, listed});
}
#endif

} // namespace

DiskSize size_under_quota(std::uint64_t caller_total, std::uint64_t caller_available, std::uint64_t disk_free,
                          std::optional<std::uint64_t> actual_total, std::optional<std::uint64_t> actual_free) {
    DiskSize size;
    // value_or, not a look into the optional after a test: optimised, that reads the empty one first, and valgrind says so.
    const std::uint64_t real = actual_total.value_or(0);
    // Without the real size: the disk is at least as large as what is free on it.
    size.total = real > 0 ? real : std::max(caller_total, disk_free);
    size.free = std::min(real > 0 ? actual_free.value_or(disk_free) : disk_free, size.total);
    size.available = std::min(caller_available, size.free);
    return size;
}

std::string_view id_of(Hidden::What what) {
    switch (what) {
        case Hidden::What::Volume: return "volume";
        case Hidden::What::Snapshots: return "snapshots";
        case Hidden::What::Purgeable: return "purgeable";
        case Hidden::What::Subvolume: return "subvolume";
        case Hidden::What::OpenDeleted: return "open_deleted";
        case Hidden::What::FileTable: return "file_table";
    }
    return "";
}

std::string in_words(const Hidden& h) {
    char text[32] = {};
    util::format_bytes(text, sizeof text, h.bytes);
    const std::string size = h.bytes ? std::string(", ") + text : std::string();
    const std::string many = std::to_string(h.count);
    switch (h.what) {
        case Hidden::What::Volume: return "Another volume of the same disk: " + h.name + size;
        case Hidden::What::Snapshots:
            return many + (h.count == 1 ? " local snapshot" : " local snapshots") + " of Time Machine, the newest of " + h.name +
                   "; the system does not tell what they take";
        case Hidden::What::Purgeable: return std::string(text) + " that the system frees by itself when space is needed (purgeable)";
        case Hidden::What::Subvolume: return "The same file system is mounted at " + h.name + " too: what is there takes space here";
        case Hidden::What::OpenDeleted:
            return many + (h.count == 1 ? " deleted file that a program still holds" : " deleted files that programs still hold") + " open" + size;
        case Hidden::What::FileTable: return "The file table of NTFS" + size;
    }
    return {};
}

std::vector<std::string> parse_local_snapshots(std::string_view text) {
    constexpr std::string_view kBefore = "com.apple.TimeMachine.", kAfter = ".local";
    std::vector<std::string> dates;
    while (!text.empty()) {
        std::string_view line = text.substr(0, text.find('\n'));
        text.remove_prefix(std::min(text.size(), line.size() + 1));
        const auto at = line.find(kBefore);
        if (at == std::string_view::npos) continue;
        line.remove_prefix(at + kBefore.size());
        // 2026-12-24-120000
        const auto digits = [&](std::size_t from, std::size_t n) {
            return line.size() >= from + n && std::all_of(line.begin() + from, line.begin() + from + n, [](char c) { return c >= '0' && c <= '9'; });
        };
        if (!digits(0, 4) || !digits(5, 2) || !digits(8, 2) || !digits(11, 6) || line[4] != '-' || line[7] != '-' || line[10] != '-' ||
            line.substr(17, kAfter.size()) != kAfter) {
            continue;
        }
        dates.push_back(std::string(line.substr(0, 10)) + " " + std::string(line.substr(11, 2)) + ":" + std::string(line.substr(13, 2)) + ":" +
                        std::string(line.substr(15, 2)));
    }
    std::sort(dates.begin(), dates.end());
    dates.erase(std::unique(dates.begin(), dates.end()), dates.end());
    return dates;
}

std::vector<MountPoint> parse_mountinfo(std::string_view mountinfo) {
    std::vector<MountPoint> all;
    while (!mountinfo.empty()) {
        std::string_view line = mountinfo.substr(0, mountinfo.find('\n'));
        mountinfo.remove_prefix(std::min(mountinfo.size(), line.size() + 1));
        // 36 35 0:30 /@home /home rw,relatime shared:1 - btrfs /dev/sda2 rw,subvol=/@home
        const auto dash = line.find(" - ");
        if (dash == std::string_view::npos) continue;
        std::vector<std::string_view> before, after;
        const auto split = [](std::string_view part, std::vector<std::string_view>& out) {
            while (!part.empty()) {
                const std::string_view word = part.substr(0, part.find(' '));
                part.remove_prefix(std::min(part.size(), word.size() + 1));
                if (!word.empty()) out.push_back(word);
            }
        };
        split(line.substr(0, dash), before);
        split(line.substr(dash + 3), after);
        if (before.size() < 5 || after.size() < 3) continue;
        MountPoint m;
        // The kernel writes space, tab, newline and backslash as \ooo.
        const auto as_it_is = [](std::string_view name) {
            std::string out;
            for (std::size_t i = 0; i < name.size(); ++i) {
                const auto octal = [&](std::size_t at) { return at < name.size() && name[at] >= '0' && name[at] <= '7'; };
                if (name[i] == '\\' && octal(i + 1) && octal(i + 2) && octal(i + 3)) {
                    out += static_cast<char>((name[i + 1] - '0') * 64 + (name[i + 2] - '0') * 8 + (name[i + 3] - '0'));
                    i += 3;
                } else {
                    out += name[i];
                }
            }
            return out;
        };
        m.at = as_it_is(before[4]);
        m.root = as_it_is(before[3]);
        m.type = after[0];
        m.source = after[1];
        std::string_view options = after[2];
        while (!options.empty()) {
            const std::string_view one = options.substr(0, options.find(','));
            options.remove_prefix(std::min(options.size(), one.size() + 1));
            if (one.starts_with("subvol=")) m.subvolume = one.substr(7);
        }
        // A later line hides an earlier one at the same place.
        std::erase_if(all, [&](const MountPoint& earlier) { return earlier.at == m.at; });
        all.push_back(std::move(m));
    }
    return all;
}

namespace {

// The mount that holds `path`: the longest that is the path or above it.
const MountPoint* mount_of(const std::vector<MountPoint>& all, std::string_view path) {
    const MountPoint* best = nullptr;
    for (const MountPoint& m : all) {
        if ((m.at == path || lies_below(path, m.at)) && (!best || m.at.size() >= best->at.size())) best = &m;
    }
    return best;
}

std::string_view without_slash(std::string_view path) {
    while (path.size() > 1 && path.ends_with('/')) path.remove_suffix(1);
    return path;
}

} // namespace

std::vector<std::string> same_file_system(std::string_view mountinfo, std::string_view mount) {
    mount = without_slash(mount);
    const std::vector<MountPoint> all = parse_mountinfo(mountinfo);
    const auto mine = std::find_if(all.begin(), all.end(), [&](const MountPoint& m) { return m.at == mount; });
    // Only where a part has a name of its own: a folder mounted a second time is the same files, which the scan has.
    if (mine == all.end() || mine->subvolume.empty()) return {};
    std::set<std::string> parts{mine->subvolume};
    std::vector<std::string> out;
    for (const MountPoint& m : all) {
        if (lies_below(m.at, mount)) continue;      // a scan of this one goes in there
        if (m.type == mine->type && m.source == mine->source && !m.subvolume.empty() && parts.insert(m.subvolume).second) out.push_back(m.at);
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<std::string> foreign_mounts(std::string_view mountinfo, std::string_view root) {
    root = without_slash(root);
    const std::vector<MountPoint> all = parse_mountinfo(mountinfo);
    std::vector<std::string> out;
    const MountPoint* home = mount_of(all, root);
    if (!home) return out;
    for (const MountPoint& m : all) {
        if (lies_below(m.at, root) && (m.type != home->type || m.source != home->source)) out.push_back(m.at);
    }
    std::sort(out.begin(), out.end());
    // What lies inside another of them is never reached.
    std::vector<std::string> outer;
    for (const std::string& at : out) {
        if (std::none_of(outer.begin(), outer.end(), [&](const std::string& above) { return lies_below(at, above); })) outer.push_back(at);
    }
    return outer;
}

std::vector<MountPoint> scan_boundaries(std::string_view mountinfo) {
    const std::vector<MountPoint> all = parse_mountinfo(mountinfo);
    std::vector<MountPoint> out;
    for (const MountPoint& m : all) {
        const auto cut = m.at.rfind('/');
        if (m.at.size() < 2 || cut == std::string::npos) continue;
        const MountPoint* around = mount_of(all, cut == 0 ? std::string_view("/") : std::string_view(m.at).substr(0, cut));
        if (!around || around->type != m.type || around->source != m.source) out.push_back(m);
    }
    std::sort(out.begin(), out.end(), [](const MountPoint& a, const MountPoint& b) { return a.at < b.at; });
    return out;
}

std::string_view container_of(std::string_view device) {
    constexpr std::string_view kPrefix = "/dev/disk";
    if (!device.starts_with(kPrefix)) return {};
    const auto end = std::min(device.find_first_not_of("0123456789", kPrefix.size()), device.size());
    if (end == kPrefix.size()) return {};       // no number
    return device.substr(0, end);
}

std::uint64_t purgeable(std::int64_t for_important, std::uint64_t free) {
    return for_important > 0 && static_cast<std::uint64_t>(for_important) > free ? static_cast<std::uint64_t>(for_important) - free : 0;
}

void largest_first(std::vector<Hidden>& all) {
    std::sort(all.begin(), all.end(), [](const Hidden& a, const Hidden& b) { return a.bytes != b.bytes ? a.bytes > b.bytes : a.name < b.name; });
}

#if defined(_WIN32)

std::string output_of(const char*, const std::vector<std::string>&) { return {}; }
OpenDeleted open_deleted_files(const fs::path&, std::uint64_t) { return {}; }

#else

std::string output_of(const char* program, const std::vector<std::string>& arguments) {
    int pipe_ends[2];
    if (::pipe(pipe_ends) != 0) return {};
    posix_spawn_file_actions_t actions;
    ::posix_spawn_file_actions_init(&actions);
    ::posix_spawn_file_actions_adddup2(&actions, pipe_ends[1], 1);
    ::posix_spawn_file_actions_addclose(&actions, pipe_ends[0]);
    ::posix_spawn_file_actions_addclose(&actions, pipe_ends[1]);
    ::posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
    std::vector<char*> argv{const_cast<char*>(program)};
    for (const std::string& a : arguments) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    pid_t pid = 0;
    const int failed = ::posix_spawn(&pid, program, &actions, nullptr, argv.data(), environ);
    ::posix_spawn_file_actions_destroy(&actions);
    ::close(pipe_ends[1]);
    std::string out;
    if (failed == 0) {
        char buf[4096];
        for (ssize_t n; (n = ::read(pipe_ends[0], buf, sizeof buf)) > 0 && out.size() < (1u << 20);) out.append(buf, static_cast<std::size_t>(n));
    }
    ::close(pipe_ends[0]);
    if (failed != 0) return {};
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? out : std::string();
}

OpenDeleted open_deleted_files(const fs::path& proc, std::uint64_t device) {
    OpenDeleted sum;
    std::set<std::uint64_t> seen;
    std::error_code ec;
    for (fs::directory_iterator pid(proc, fs::directory_options::skip_permission_denied, ec), end; !ec && pid != end; pid.increment(ec)) {
        const std::string name = pid->path().filename().native();
        if (name.empty() || !std::all_of(name.begin(), name.end(), [](char c) { return c >= '0' && c <= '9'; })) continue;
        std::error_code closed;     // of another user, or the program has ended
        for (fs::directory_iterator fd(pid->path() / "fd", fs::directory_options::skip_permission_denied, closed); !closed && fd != end; fd.increment(closed)) {
            struct stat st;     // of the open file, not of the link
            if (::stat(fd->path().c_str(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_nlink != 0) continue;
            if (static_cast<std::uint64_t>(st.st_dev) != device || st.st_blocks <= 0) continue;
            if (!seen.insert(static_cast<std::uint64_t>(st.st_ino)).second) continue;
            sum.bytes += static_cast<std::uint64_t>(st.st_blocks) * 512u;
            ++sum.files;
        }
    }
    return sum;
}

#endif

#if defined(_WIN32)

namespace {

// DISK_SPACE_INFORMATION of fileapi.h, which older SDKs lack. Only the beginning is read.
struct SpaceInformation {
    ULONGLONG actual_total, actual_available, actual_pool_unavailable;
    ULONGLONG caller_total, caller_available, caller_pool_unavailable;
    ULONGLONG used, reserved, storage_reserve, available_committed, pool_available;
    DWORD sectors_per_unit, bytes_per_sector;
    ULONGLONG room[8];      // a later system may write more
};

} // namespace

std::optional<DiskSize> disk_size(const fs::path& path) {
    const std::wstring wide = win::extended(path);
    ULARGE_INTEGER available{}, total{}, free{};
    if (!::GetDiskFreeSpaceExW(wide.c_str(), &available, &total, &free) || total.QuadPart == 0) return std::nullopt;
    std::optional<std::uint64_t> actual_total, actual_free;
    // Not in Windows before 10 1809, so looked up when asked.
    using Call = HRESULT(WINAPI*)(const wchar_t*, SpaceInformation*);
    static const Call call = [] {
        const HMODULE kernel = ::GetModuleHandleW(L"kernel32.dll");
        return kernel ? reinterpret_cast<Call>(reinterpret_cast<void*>(::GetProcAddress(kernel, "GetDiskSpaceInformationW"))) : nullptr;
    }();
    SpaceInformation info{};
    if (call && SUCCEEDED(call(wide.c_str(), &info))) {
        const std::uint64_t unit = static_cast<std::uint64_t>(info.sectors_per_unit) * info.bytes_per_sector;
        if (unit > 0 && info.actual_total > 0 && info.actual_available <= info.actual_total) {
            actual_total = info.actual_total * unit;
            actual_free = info.actual_available * unit;
        }
    }
    return size_under_quota(total.QuadPart, available.QuadPart, free.QuadPart, actual_total, actual_free);
}

std::optional<DiskSpace> disk_space(const fs::path& root) {
    const std::wstring path = win::extended(root);
    const auto size = disk_size(root);
    if (!size) return std::nullopt;
    DiskSpace space;
    space.total = size->total;
    space.free = size->free;
    std::wstring volume(32768, L'\0');
    if (!::GetVolumePathNameW(path.c_str(), volume.data(), static_cast<DWORD>(volume.size()))) return space;
    volume.resize(volume.find(L'\0'));
    const auto bare = [](std::wstring p) {
        while (!p.empty() && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
        return p;
    };
    const std::wstring a = bare(volume), b = bare(path);
    space.whole = ::CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
    // Nobody may open these files, but the directory tells their size.
    (void)win::for_each_entry(volume, [&](const FILE_ID_BOTH_DIR_INFO& e, const win::Volume&, HANDLE) {
        const std::wstring name(e.FileName, e.FileNameLength / sizeof(wchar_t));
        for (const wchar_t* known : {L"pagefile.sys", L"swapfile.sys", L"hiberfil.sys"}) {
            if (::CompareStringOrdinal(name.c_str(), -1, known, -1, TRUE) != CSTR_EQUAL || e.AllocationSize.QuadPart <= 0) continue;
            fs::path shown = root.root_path() / name;
            space.swap.push_back({to_utf8(shown), static_cast<std::uint64_t>(e.AllocationSize.QuadPart), space.whole});
        }
    });
    return space;
}

std::vector<Hidden> hidden_on_disk(const fs::path& root, bool table_read) {
    std::vector<Hidden> out;
    const auto space = disk_space(root);
    if (!space || !space->whole || table_read) return out;
    // A walk of the folders does not list the system files of NTFS. The table of all files is the largest of them, and
    // the volume tells its length to whoever asks, without the right to read it.
    std::wstring volume = fs::absolute(root).root_name().wstring();
    if (volume.size() != 2 || volume[1] != L':') return out;
    const HANDLE h = ::CreateFileW((L"\\\\.\\" + volume).c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return out;
    NTFS_VOLUME_DATA_BUFFER data{};
    DWORD got = 0;
    if (::DeviceIoControl(h, FSCTL_GET_NTFS_VOLUME_DATA, nullptr, 0, &data, sizeof data, &got, nullptr) && data.MftValidDataLength.QuadPart > 0) {
        out.push_back({Hidden::What::FileTable, {}, static_cast<std::uint64_t>(data.MftValidDataLength.QuadPart), 0, false});
    }
    ::CloseHandle(h);
    return out;
}

#elif defined(__APPLE__)

std::vector<Hidden> hidden_on_disk(const fs::path& root, bool) {
    std::vector<Hidden> out;
    struct statfs at;
    struct stat here, top;
    if (::statfs(root.c_str(), &at) != 0 || ::stat(root.c_str(), &here) != 0 || ::stat(at.f_mntonname, &top) != 0 || here.st_dev != top.st_dev ||
        here.st_ino != top.st_ino) {
        return out;
    }
    const std::string_view mine = at.f_mntonname;
    // The other volumes of the container take from the same space. Swap is told apart, and a scan of "/" goes into
    // the volume of the data, which the system shows as folders of "/".
    if (const std::string_view container = container_of(at.f_mntfromname); !container.empty()) {
        const int n = ::getfsstat(nullptr, 0, MNT_NOWAIT);
        std::vector<struct statfs> mounts(static_cast<std::size_t>(std::max(n, 0)) + 8);
        const int got = ::getfsstat(mounts.data(), static_cast<int>(mounts.size() * sizeof(struct statfs)), MNT_NOWAIT);
        mounts.resize(got > 0 ? static_cast<std::size_t>(got) : 0);
        for (const struct statfs& m : mounts) {
            const std::string_view where = m.f_mntonname;
            if (container_of(m.f_mntfromname) != container || where == mine || where == "/System/Volumes/VM") continue;
            if ((mine == "/" && where == "/System/Volumes/Data") || (mine == "/System/Volumes/Data" && where == "/")) continue;
            struct {
                std::uint32_t length;
                off_t used;
            } __attribute__((aligned(4), packed)) answer{};
            struct attrlist ask{};
            ask.bitmapcount = ATTR_BIT_MAP_COUNT;
            ask.volattr = ATTR_VOL_INFO | ATTR_VOL_SPACEUSED;
            const bool told = ::getattrlist(m.f_mntonname, &ask, &answer, sizeof answer, 0) == 0 && answer.used > 0;
            out.push_back({Hidden::What::Volume, std::string(where), told ? static_cast<std::uint64_t>(answer.used) : 0, 0, false});
        }
        largest_first(out);
    }
    // Their names tell when they were made; what they hold is told only to a program with more rights.
    if (const auto dates = parse_local_snapshots(output_of("/usr/bin/tmutil", {"listlocalsnapshots", std::string(mine)})); !dates.empty()) {
        out.push_back({Hidden::What::Snapshots, dates.back(), 0, static_cast<std::uint32_t>(dates.size()), false});
    }
    // What is free for something that matters, less what is free: the system gives that up when it is asked for space.
    if (const CFURLRef url = ::CFURLCreateFromFileSystemRepresentation(kCFAllocatorDefault, reinterpret_cast<const UInt8*>(at.f_mntonname),
                                                                    static_cast<CFIndex>(mine.size()), true)) {
        CFNumberRef number = nullptr;
        std::int64_t important = 0;
        if (::CFURLCopyResourcePropertyForKey(url, kCFURLVolumeAvailableCapacityForImportantUsageKey, &number, nullptr) && number) {
            ::CFNumberGetValue(number, kCFNumberSInt64Type, &important);
            ::CFRelease(number);
        }
        ::CFRelease(url);
        if (const std::uint64_t bytes = purgeable(important, static_cast<std::uint64_t>(at.f_bavail) * at.f_bsize)) {
            out.push_back({Hidden::What::Purgeable, {}, bytes, 0, true});
        }
    }
    return out;
}

std::optional<DiskSize> disk_size(const fs::path& path) {
    struct statfs at;
    if (::statfs(path.c_str(), &at) != 0 || at.f_blocks == 0) return std::nullopt;
    const std::uint64_t unit = at.f_bsize, blocks = at.f_blocks, free = std::min<std::uint64_t>(at.f_bfree, blocks);
    return DiskSize{blocks * unit, free * unit, std::min<std::uint64_t>(at.f_bavail, free) * unit};
}

std::optional<DiskSpace> disk_space(const fs::path& root) {
    struct statfs at;
    if (::statfs(root.c_str(), &at) != 0 || at.f_blocks == 0) return std::nullopt;
    DiskSpace space;
    // On APFS both numbers are those of the container, which its volumes share.
    space.total = static_cast<std::uint64_t>(at.f_blocks) * at.f_bsize;
    space.free = static_cast<std::uint64_t>(std::min<std::uint64_t>(at.f_bfree, at.f_blocks)) * at.f_bsize;
    struct stat here, top;   // std::filesystem::equivalent ends the process when memory runs out
    space.whole = ::stat(root.c_str(), &here) == 0 && ::stat(at.f_mntonname, &top) == 0 && here.st_dev == top.st_dev &&
                  here.st_ino == top.st_ino;

    // Swap is on a volume of its own, which no scan of the system disk enters. "disk3s1s1" and
    // "disk3s6" are in one container.
    const auto container = [](std::string_view device) { return container_of(device); };
    const fs::path vm = "/System/Volumes/VM";
    struct statfs swap;
    if (::statfs(vm.c_str(), &swap) != 0 || container(swap.f_mntfromname).empty() ||
        container(swap.f_mntfromname) != container(at.f_mntfromname)) {
        return space;
    }
    std::vector<FsEntry> entries;
    (void)list_dir(vm, entries);
    for (const FsEntry& e : entries) {
        if (e.name.starts_with("swapfile") || e.name == "sleepimage") add_swap(space, e.path, lies_below(e.path.native(), root.native()) && root != "/");
    }
    return space;
}

#else

std::optional<DiskSize> disk_size(const fs::path& path) {
    struct statvfs at;
    if (::statvfs(path.c_str(), &at) != 0 || at.f_blocks == 0) return std::nullopt;
    const std::uint64_t unit = at.f_frsize, blocks = at.f_blocks, free = std::min<std::uint64_t>(at.f_bfree, blocks);
    return DiskSize{blocks * unit, free * unit, std::min<std::uint64_t>(at.f_bavail, free) * unit};
}

std::optional<DiskSpace> disk_space(const fs::path& root) {
    struct statvfs at;
    struct stat here, above;
    if (::statvfs(root.c_str(), &at) != 0 || at.f_blocks == 0 || ::stat(root.c_str(), &here) != 0) return std::nullopt;
    DiskSpace space;
    space.total = static_cast<std::uint64_t>(at.f_blocks) * at.f_frsize;
    space.free = static_cast<std::uint64_t>(std::min(at.f_bfree, at.f_blocks)) * at.f_frsize;
    space.whole = ::stat((root / "..").c_str(), &above) == 0 && (above.st_dev != here.st_dev || above.st_ino == here.st_ino);
    std::stringstream table;
    table << std::ifstream("/proc/swaps").rdbuf();
    for (const std::string& file : parse_swaps(table.str())) {
        struct stat st;
        if (::lstat(file.c_str(), &st) == 0 && st.st_dev == here.st_dev) add_swap(space, file, lies_below(file, root.native()));
    }
    return space;
}

std::vector<Hidden> hidden_on_disk(const fs::path& root, bool) {
    std::vector<Hidden> out;
    struct stat here, above;
    if (::stat(root.c_str(), &here) != 0 || ::stat((root / "..").c_str(), &above) != 0 ||
        (above.st_dev == here.st_dev && above.st_ino != here.st_ino)) {
        return out;
    }
#if defined(__linux__)
    std::stringstream table;
    table << std::ifstream("/proc/self/mountinfo").rdbuf();
    for (std::string& at : same_file_system(table.str(), root.native())) out.push_back({Hidden::What::Subvolume, std::move(at), 0, 0, false});
    if (const OpenDeleted gone = open_deleted_files("/proc", static_cast<std::uint64_t>(here.st_dev)); gone.files > 0) {
        out.push_back({Hidden::What::OpenDeleted, {}, gone.bytes, gone.files, false});
    }
#endif
    return out;
}

#endif

} // namespace wtng
