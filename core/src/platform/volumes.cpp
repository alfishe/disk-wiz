// platform/volumes.cpp — see volumes.hpp.
#include "wtng/volumes.hpp"

#include "wtng/disk_space.hpp"
#include "wtng/fs_entry.hpp"

#include <algorithm>
#include <array>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

#if defined(_WIN32)
#  include <windows.h>
#elif defined(__APPLE__)
#  include <sys/attr.h>
#  include <sys/mount.h>
#  include <sys/param.h>
#  include <unistd.h>
#else
#  include <fstream>
#  include <sstream>
#endif

namespace wtng {

namespace {

bool is_below(std::string_view path, std::initializer_list<std::string_view> folders) {
    return std::any_of(folders.begin(), folders.end(), [&](std::string_view f) {
        return path == f || (path.starts_with(f) && path.substr(f.size()).starts_with('/'));
    });
}

template <std::size_t N>
bool one_of(std::string_view word, const std::array<std::string_view, N>& words) {
    return std::find(words.begin(), words.end(), word) != words.end();
}

// By its name and its place alone: whether a file system may hold files that a scan of the root does not have.
// What says no here is never asked for its size, so that a place that mounts something when it is touched stays
// untouched.
bool may_hold_files(const Volume& v, VolumeSystem system) {
    if (system == VolumeSystem::Windows || v.path == "/") return true;   // the root counts even if it is in memory, or a container's
    if (v.hidden) return false;
    if (system == VolumeSystem::Mac) {
        constexpr std::array<std::string_view, 3> kNone{"devfs", "autofs", "devicefs"};
        return !one_of(v.file_system, kNone) && v.path.find("/Library/Developer/") == std::string::npos &&
               !is_below(v.path, {"/dev", "/System", "/private/var"}) && !v.path.starts_with("/Volumes/.");
    }
    constexpr std::array<std::string_view, 33> kNone{
        "tmpfs", "devtmpfs", "ramfs", "hugetlbfs", "efivarfs", "autofs", "overlay", "aufs", "squashfs", "erofs", "nsfs",
        "fuse.snapfuse", "fuse.squashfuse", "fuse.portal", "fuse.gvfsd-fuse", "fuse.lxcfs",
        // What the kernel shows of itself, wherever somebody mounted it.
        "proc", "sysfs", "cgroup", "cgroup2", "devpts", "mqueue", "debugfs", "tracefs", "securityfs", "pstore", "bpf", "configfs",
        "fusectl", "binfmt_misc", "rpc_pipefs", "nfsd", "selinuxfs"};
    if (one_of(v.file_system, kNone)) return false;
    return !is_below(v.path, {"/dev", "/proc", "/sys", "/run"}) || is_below(v.path, {"/run/media"});
}

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

// As a list of drives is read: capitals and small letters together, and one path before another by its bytes.
bool path_before(const std::string& a, const std::string& b) {
    const auto order = std::lexicographical_compare_three_way(a.begin(), a.end(), b.begin(), b.end(),
                                                              [](char x, char y) { return lower(x) <=> lower(y); });
    return order != 0 ? order < 0 : a < b;
}

void take(Volume& v, const detail::VolumeAnswer& answer) {
    v.ready = answer.ok;
    if (!answer.ok) return;
    v.total = answer.total;
    v.free = answer.free;
    v.available = answer.available;
    if (!answer.label.empty()) v.label = answer.label;
    if (!answer.file_system.empty()) v.file_system = answer.file_system;
}

#if !defined(__APPLE__)
detail::VolumeAnswer size_of(const std::filesystem::path& path) {
    detail::VolumeAnswer answer;
    if (const auto size = disk_size(path)) {
        answer.ok = true;
        answer.total = size->total;
        answer.free = size->free;
        answer.available = size->available;
    }
    return answer;
}

// One for the process, and never taken down: a thread that a dead server holds may end after everything else.
detail::PatientAsker& the_asker() {
    static detail::PatientAsker* const asker = new detail::PatientAsker;
    return *asker;
}
#endif

} // namespace

bool is_network_file_system(std::string_view type) {
    constexpr std::array<std::string_view, 16> kNetwork{"nfs", "nfs4", "cifs", "smb3", "smbfs", "9p", "ceph", "afs", "ncpfs", "lustre",
                                                        "glusterfs", "davfs", "fuse.sshfs", "fuse.rclone", "fuse.davfs2", "fuse.glusterfs"};
    return one_of(type, kNetwork);
}

std::vector<Volume> worth_scanning(std::vector<Volume> all, VolumeSystem system) {
    std::erase_if(all, [&](const Volume& v) {
        if (v.network && !v.ready) return false;        // it is there and does not answer
        return !v.ready || v.total == 0;                // a drive without a disk; what lives in memory has no size
    });
    return detail::worth_naming(std::move(all), system);
}

std::vector<Volume> detail::worth_naming(std::vector<Volume> all, VolumeSystem system) {
    std::erase_if(all, [&](const Volume& v) { return !may_hold_files(v, system); });
    // Where one thing is mounted twice, the shorter path stays.
    std::sort(all.begin(), all.end(), [](const Volume& a, const Volume& b) { return std::pair(a.path.size(), a.path) < std::pair(b.path.size(), b.path); });
    std::vector<Volume> out;
    for (const Volume& v : all) {
        const bool again = !v.device.empty() && std::any_of(all.begin(), all.end(), [&](const Volume& other) {
            if (&other == &v || other.device != v.device) return false;
            if (other.part == v.part) return &other < &v;
            return other.part.empty() && v.file_system != "btrfs";      // a folder of it; the subvolumes of btrfs are apart
        });
        if (!again) out.push_back(v);
    }
    std::sort(out.begin(), out.end(), [](const Volume& a, const Volume& b) { return path_before(a.path, b.path); });
    return out;
}

// ---- drives that may not answer ----

namespace detail {

struct PatientAsker::Pending {
    std::mutex mu;
    std::condition_variable told;
    bool done = false;
    VolumeAnswer answer;
};

struct PatientAsker::State {
    std::mutex mu;
    std::set<std::string> waiting;
};

PatientAsker::PatientAsker() : state_(std::make_shared<State>()) {}

std::size_t PatientAsker::waiting() const {
    std::lock_guard<std::mutex> lock(state_->mu);
    return state_->waiting.size();
}

std::shared_ptr<PatientAsker::Pending> PatientAsker::ask(const std::string& drive, Question question) {
    bool listed = false;
    try {
        {
            std::lock_guard<std::mutex> lock(state_->mu);
            if (!state_->waiting.insert(drive).second) return nullptr;
        }
        listed = true;
        const auto asked = std::make_shared<Pending>();
        std::thread([state = state_, asked, drive, question = std::move(question)] {
            VolumeAnswer answer;
            try { answer = question(); } catch (...) {}     // no answer is an answer that is not ok
            {
                std::lock_guard<std::mutex> lock(state->mu);
                state->waiting.erase(drive);
            }
            {
                std::lock_guard<std::mutex> lock(asked->mu);
                asked->answer = std::move(answer);
                asked->done = true;
            }
            asked->told.notify_all();
        }).detach();
        return asked;
    } catch (...) {
        // No memory or no thread: nothing was started, so the drive may be asked the next time.
        if (listed) {
            std::lock_guard<std::mutex> lock(state_->mu);
            state_->waiting.erase(drive);
        }
        return nullptr;
    }
}

VolumeAnswer PatientAsker::wait(const std::shared_ptr<Pending>& asked, std::chrono::steady_clock::time_point until) {
    if (!asked) return {};
    std::unique_lock<std::mutex> lock(asked->mu);
    asked->told.wait_until(lock, until, [&] { return asked->done; });
    return asked->done ? asked->answer : VolumeAnswer{};
}

std::vector<Volume> linux_mounted(std::string_view mountinfo) {
    std::vector<Volume> out;
    for (MountPoint& m : parse_mountinfo(mountinfo)) {
        Volume v;
        v.path = std::move(m.at);
        v.file_system = std::move(m.type);
        v.device = std::move(m.source);
        if (m.root != "/") v.part = std::move(m.root);
        const auto slash = v.path.rfind('/');
        v.label = slash == std::string::npos ? v.path : v.path.substr(slash + 1);
        v.network = is_network_file_system(v.file_system);
        out.push_back(std::move(v));
    }
    return out;
}

std::vector<Volume> linux_volumes(std::string_view mountinfo, const std::function<VolumeAnswer(const std::string& path)>& ask,
                                  PatientAsker& patient, std::chrono::milliseconds patience) {
    std::vector<Volume> out = linux_mounted(mountinfo);
    std::vector<std::pair<Volume*, std::shared_ptr<PatientAsker::Pending>>> asked;
    for (Volume& v : out) {
        if (!may_hold_files(v, VolumeSystem::Linux)) {
            v.ready = false;
        } else if (v.network) {
            asked.emplace_back(&v, patient.ask(v.path, [ask, path = v.path] { return ask(path); }));
        } else {
            take(v, ask(v.path));
        }
    }
    const auto until = std::chrono::steady_clock::now() + patience;
    for (const auto& [volume, pending] : asked) take(*volume, PatientAsker::wait(pending, until));
    return out;
}

} // namespace detail

// ---- what is mounted ----

#if defined(_WIN32)

std::vector<Volume> mounted_volumes(std::chrono::milliseconds patience) {
    const auto tell = [](std::wstring root) {
        // A drive without a disk answers with an error, not with a window that asks for one. Of this thread only.
        DWORD before = 0;
        const bool quiet = ::SetThreadErrorMode(SEM_FAILCRITICALERRORS, &before) != 0;
        detail::VolumeAnswer answer = size_of(std::filesystem::path(root));
        wchar_t label[MAX_PATH + 1] = {}, system[MAX_PATH + 1] = {};
        if (::GetVolumeInformationW(root.c_str(), label, MAX_PATH + 1, nullptr, nullptr, nullptr, system, MAX_PATH + 1)) {
            answer.label = to_utf8(std::filesystem::path(label));
            answer.file_system = to_utf8(std::filesystem::path(system));
        }
        if (quiet) ::SetThreadErrorMode(before, nullptr);
        return answer;
    };
    std::vector<Volume> out;
    std::vector<std::pair<std::size_t, std::shared_ptr<detail::PatientAsker::Pending>>> asked;
    const DWORD drives = ::GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if (!(drives & (1u << i))) continue;
        const std::wstring root{static_cast<wchar_t>(L'A' + i), L':', L'\\'};
        const UINT type = ::GetDriveTypeW(root.c_str());
        if (type == DRIVE_UNKNOWN || type == DRIVE_NO_ROOT_DIR) continue;
        Volume v;
        v.path = to_utf8(std::filesystem::path(root));
        v.network = type == DRIVE_REMOTE;
        wchar_t name[64] = {};      // \\?\Volume{...}\ : what tells one disk with two letters from two disks
        if (!v.network && ::GetVolumeNameForVolumeMountPointW(root.c_str(), name, 64)) v.device = to_utf8(std::filesystem::path(name));
        out.push_back(std::move(v));
        if (type == DRIVE_FIXED || type == DRIVE_RAMDISK) take(out.back(), tell(root));
        else asked.emplace_back(out.size() - 1, the_asker().ask(out.back().path, [tell, root] { return tell(root); }));
    }
    const auto until = std::chrono::steady_clock::now() + patience;
    for (const auto& [at, pending] : asked) take(out[at], detail::PatientAsker::wait(pending, until));
    return out;
}

#elif defined(__APPLE__)

std::vector<Volume> mounted_volumes(std::chrono::milliseconds) {
    // MNT_NOWAIT: what the system remembers of each. It touches no sleeping disk and waits for no server.
    const int n = ::getfsstat(nullptr, 0, MNT_NOWAIT);
    if (n <= 0) return {};
    std::vector<struct statfs> mounts(static_cast<std::size_t>(n) + 8);
    const int got = ::getfsstat(mounts.data(), static_cast<int>(mounts.size() * sizeof(struct statfs)), MNT_NOWAIT);
    mounts.resize(got > 0 ? static_cast<std::size_t>(got) : 0);
    std::vector<Volume> out;
    for (const struct statfs& m : mounts) {
        Volume v;
        v.path = m.f_mntonname;
        v.file_system = m.f_fstypename;
        v.device = m.f_mntfromname;
        v.network = !(m.f_flags & MNT_LOCAL);
        v.hidden = (m.f_flags & MNT_DONTBROWSE) != 0;
        const std::uint64_t unit = m.f_bsize, blocks = m.f_blocks, free = std::min<std::uint64_t>(m.f_bfree, blocks);
        v.total = blocks * unit;
        v.free = free * unit;
        v.available = std::min<std::uint64_t>(m.f_bavail, free) * unit;
        const auto slash = v.path.rfind('/');
        v.label = v.path.substr(slash == std::string::npos ? 0 : slash + 1);
        if (v.path == "/") {
            // The name that the Finder shows for the system disk.
            struct attrlist want{};
            want.bitmapcount = ATTR_BIT_MAP_COUNT;
            want.volattr = ATTR_VOL_INFO | ATTR_VOL_NAME;
            struct {
                std::uint32_t length;
                attrreference_t name;
                char text[NAME_MAX + 1];
            } __attribute__((aligned(4), packed)) told{};
            if (::getattrlist("/", &want, &told, sizeof told, 0) == 0 && told.name.attr_length > 1 &&
                told.name.attr_dataoffset > 0 && static_cast<std::size_t>(told.name.attr_dataoffset) + told.name.attr_length <= sizeof told - sizeof told.length) {
                v.label = reinterpret_cast<const char*>(&told.name) + told.name.attr_dataoffset;
            }
        }
        out.push_back(std::move(v));
    }
    return out;
}

#else

std::vector<Volume> mounted_volumes(std::chrono::milliseconds patience) {
    std::stringstream table;
    table << std::ifstream("/proc/self/mountinfo").rdbuf();
    const auto ask = [](const std::string& path) {
        // A single file that is mounted (a container has its /etc/hosts so) is no drive.
        std::error_code ec;
        return std::filesystem::is_directory(path, ec) ? size_of(std::filesystem::path(path)) : detail::VolumeAnswer{};
    };
    return detail::linux_volumes(table.str(), ask, the_asker(), patience);
}

#endif

} // namespace wtng
