// platform/linux/inotify_watcher.hpp — one watched tree. Kept in a header so that the tests can
// drive it directly: feed it events, count its watches, and use it without its thread.
#pragma once

#include "scan/parallel_for.hpp"
#include "wtng/fs_entry.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace wtng::inotify_detail {

namespace fs = std::filesystem;

inline constexpr std::uint32_t kEvents = IN_CREATE | IN_DELETE | IN_MODIFY | IN_ATTRIB | IN_CLOSE_WRITE |
                                  IN_MOVED_FROM | IN_MOVED_TO | IN_DELETE_SELF | IN_MOVE_SELF;
// Beyond this many changed paths a rescan is cheaper than replaying. WTNG_MAX_CHANGED
// replaces it, for tests.
inline std::size_t max_changed() {
    if (const char* forced = std::getenv("WTNG_MAX_CHANGED")) return std::strtoull(forced, nullptr, 10);
    return 500'000;
}

// Watches are shared by all of the user's programs. Taking more than half would starve an
// editor or a file manager, so a tree bigger than that is left to rescans.
// WTNG_MAX_WATCHES replaces the system's limit, for tests.
inline std::size_t watch_budget() {
    if (const char* forced = std::getenv("WTNG_MAX_WATCHES")) return std::strtoull(forced, nullptr, 10);
    std::size_t limit = 8192;   // the oldest kernels' default
    if (std::FILE* f = std::fopen("/proc/sys/fs/inotify/max_user_watches", "r")) {
        unsigned long value = 0;
        if (std::fscanf(f, "%lu", &value) == 1 && value > 0) limit = value;
        std::fclose(f);
    }
    return limit / 2;
}

// Whether a directory that could not be opened or watched is gone, or closed to this user: then the
// scan cannot list it either. Any other failure (no descriptors, no memory) leaves a hole.
inline bool scan_cannot_list(int error) { return error == ENOENT || error == ENOTDIR || error == EACCES; }

struct Fd {
    int fd = -1;
    Fd() = default;
    explicit Fd(int f) : fd(f) {}
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    ~Fd() { if (fd >= 0) ::close(fd); }
};
struct DirCloser {
    void operator()(DIR* d) const { ::closedir(d); }
};

// One watched tree. A thread empties the kernel's queue so that it does not overflow while
// nobody asks; asking empties it too, so everything done before the question is in the answer.
class Watcher {
public:
    Watcher(const fs::path& root, std::uint64_t id) : root_(root), id_(id) {
        if (fd_ < 0 || stop_ < 0) return;
        FsEntry top;
        if (!stat_entry(root_, top)) return;
        // Only a real directory: a file or a link to a directory has nothing to watch here, and
        // saying "nothing changed" about it would be wrong.
        if (!has(top.flags, NodeFlags::Directory)) return;
        device_ = top.device;
        ok_ = watch_tree(root_);
        if (ok_) thread_ = std::thread([this] { run(); });
    }

    ~Watcher() {
        if (thread_.joinable()) {
            const std::uint64_t one = 1;
            [[maybe_unused]] const auto n = ::write(stop_, &one, sizeof one);
            thread_.join();
        }
    }

    Watcher(const Watcher&) = delete;
    Watcher& operator=(const Watcher&) = delete;

    std::uint64_t id() const { return id_; }
    // Why the watcher could not be set up: the tree did not fit the watch limit.
    bool over_budget() const { return full_; }
    std::size_t budget() const { return budget_; }

    bool ok() {
        std::lock_guard<std::mutex> lock(mu_);
        drain();
        return ok_;
    }

    std::string checkpoint() {
        std::lock_guard<std::mutex> lock(mu_);
        drain();
        if (!ok_) return {};
        return "inotify:" + std::to_string(::getpid()) + '.' + std::to_string(id_) + ':' +
               std::to_string(sequence_);
    }

    // Changes recorded after `checkpoint`. They stay recorded: a caller that failed to apply
    // them, or another one at an older checkpoint, asks again.
    bool changes(const std::string& checkpoint, std::vector<std::string>& out) {
        std::lock_guard<std::mutex> lock(mu_);
        drain();
        const std::string mine =
            "inotify:" + std::to_string(::getpid()) + '.' + std::to_string(id_) + ':';
        if (!ok_ || !checkpoint.starts_with(mine)) return false;
        std::uint64_t since = 0;
        const char* last = checkpoint.data() + checkpoint.size();
        const auto r = std::from_chars(checkpoint.data() + mine.size(), last, since);
        if (r.ec != std::errc{} || r.ptr != last || since > sequence_) return false;
        for (const auto& [path, at] : changed_) {
            if (at > since) out.push_back(path);
        }
        return true;
    }

protected:   // handle() is for the tests: the kernel cannot be made to lose events at will
    void run() {
        pollfd fds[2] = {{fd_, POLLIN, 0}, {stop_, POLLIN, 0}};
        for (;;) {
            if (::poll(fds, 2, -1) < 0) continue;   // interrupted
            if (fds[1].revents) return;
            std::lock_guard<std::mutex> lock(mu_);
            drain();
            if (!ok_) return;
        }
    }

    // Watches `top` and everything a scan would walk into, the directories of a level in
    // parallel. False when the watch limit is reached or a directory cannot be read for want of
    // resources: a partly watched tree would silently miss changes.
    bool watch_tree(const fs::path& top) {
        const unsigned threads = std::min(8u, std::max(1u, std::thread::hardware_concurrency()));
        std::atomic<bool> failed{false};
        std::vector<std::string> level{top.string()};
        bool is_top = true;
        while (!level.empty()) {
            std::vector<std::vector<std::string>> below(level.size());
            detail::parallel_for(level.size(), threads, [&](std::size_t i) {
                if (!failed && !watch_one(level[i], is_top, below[i])) failed = true;
            });
            if (failed) return false;
            level.clear();
            for (auto& found : below) std::move(found.begin(), found.end(), std::back_inserter(level));
            is_top = false;
        }
        return true;
    }

    // Watches one directory and names its subdirectories. The watch comes first, so that what
    // appears after the listing is reported.
    bool watch_one(const std::string& dir, bool is_top, std::vector<std::string>& subdirs) {
        if (!is_top) {
            // As should_descend: procfs and sysfs are not scanned.
            struct statfs type;
            if (::statfs(dir.c_str(), &type) == 0 &&
                (type.f_type == 0x9fa0 /* proc */ || type.f_type == 0x62656572 /* sysfs */)) {
                return true;
            }
        }
        const int wd = ::inotify_add_watch(fd_, dir.c_str(), kEvents | IN_ONLYDIR | IN_DONT_FOLLOW);
        if (wd < 0) {
            const int error = errno;
            if (error == ENOSPC) full_ = true;
            return scan_cannot_list(error);
        }
        {
            std::lock_guard<std::mutex> lock(dirs_mu_);
            if (dirs_.size() >= budget_ && !dirs_.contains(wd)) {
                full_ = true;
                return false;
            }
            dirs_[wd] = dir;
        }
        // Names and types only: of the files nothing is read, which is most of a scan's cost.
        const std::unique_ptr<DIR, DirCloser> d{::opendir(dir.c_str())};
        if (!d) return scan_cannot_list(errno);
        while (const dirent* e = ::readdir(d.get())) {
            if (e->d_type != DT_DIR && e->d_type != DT_UNKNOWN) continue;
            if (std::strcmp(e->d_name, ".") == 0 || std::strcmp(e->d_name, "..") == 0) continue;
            if (e->d_type == DT_UNKNOWN) {
                struct stat st;
                if (::fstatat(::dirfd(d.get()), e->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISDIR(st.st_mode)) {
                    continue;
                }
            }
            subdirs.push_back(dir.back() == '/' ? dir + e->d_name : dir + '/' + e->d_name);
        }
        return true;
    }

    void note(const fs::path& path) {
        changed_[to_utf8(path)] = ++sequence_;
        if (changed_.size() > max_changed()) ok_ = false;
    }

    // Caller holds mu_.
    void drain() {
        alignas(inotify_event) char buffer[64 * 1024];
        while (ok_) {
            const ssize_t n = ::read(fd_, buffer, sizeof buffer);
            if (n <= 0) return;
            for (ssize_t at = 0; at < n && ok_;) {
                const auto* e = reinterpret_cast<const inotify_event*>(buffer + at);
                at += static_cast<ssize_t>(sizeof(inotify_event) + e->len);
                handle(*e);
            }
        }
    }

    void handle(const inotify_event& e) {
        if (e.mask & IN_Q_OVERFLOW) {
            ok_ = false;   // events were lost
            return;
        }
        const auto it = dirs_.find(e.wd);
        if (it == dirs_.end()) return;
        if (e.mask & IN_IGNORED) {
            dirs_.erase(it);
            return;
        }
        const fs::path dir = it->second;
        if (e.mask & (IN_DELETE_SELF | IN_MOVE_SELF)) {
            // The root itself went away: what is at that path now is not what is watched.
            if (dir == root_) ok_ = false;
            return;
        }
        const fs::path path = e.len ? dir / e.name : dir;
        note(path);
        // A new or moved-in directory needs watches; a moved one keeps its watches, which
        // adding it again points at the new path. What appeared in it before the watch is
        // found by comparing the whole directory, as its path is now noted.
        if ((e.mask & IN_ISDIR) && (e.mask & (IN_CREATE | IN_MOVED_TO))) {
            FsEntry child;
            if (stat_entry(path, child) && should_descend(child, device_) && !watch_tree(path)) ok_ = false;
        }
    }

    const fs::path root_;
    const std::uint64_t id_;
    std::uint64_t device_ = 0;
    const std::size_t budget_ = watch_budget();
    // Declared before the thread, so they outlive it: closed only after it is joined.
    const int fd_ = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    const int stop_ = ::eventfd(0, EFD_CLOEXEC);
    const Fd closes_fd_{fd_}, closes_stop_{stop_};
    std::mutex mu_;
    std::mutex dirs_mu_;                              // watch_tree fills dirs_ from several threads
    std::atomic<bool> full_{false};
    std::unordered_map<int, fs::path> dirs_;          // watch -> directory
    std::unordered_map<std::string, std::uint64_t> changed_;   // path -> latest sequence
    std::uint64_t sequence_ = 0;
    bool ok_ = false;
    std::thread thread_;
};

} // namespace wtng::inotify_detail
