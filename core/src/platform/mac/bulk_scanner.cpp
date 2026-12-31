// platform/mac/bulk_scanner.cpp — macOS fast-path backend (compiled only on macOS).
#include "scan/unreadable.hpp"
#include "platform/mac/attributes.hpp"
#include "platform/mac/event_history.hpp"
#include "wtng/scanner.hpp"
#include "wtng/file_store.hpp"
#include <exception>
#include <fcntl.h>
#include <unistd.h>
#include <sys/attr.h>
#include <sys/vnode.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <fts.h>
#include <CoreServices/CoreServices.h>
#include <sys/sysctl.h>
#include <chrono>
#include <optional>
#include <string>
#include <cstring>
#include <vector>
#include <algorithm>
#include <cstdlib>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <queue>
#include <unordered_set>
#include <filesystem>
#include <system_error>

namespace wtng {
namespace {

// Threads for the parallel getattrlistbulk scan. Measured on a 20-core Mac over 1.6M entries
// of an APFS volume: 2 threads 20.5 s, 4 threads 10.3 s, 6 threads 8.0 s, 8 threads 6.7-7.9 s,
// 16 threads 11.4 s; past that the kernel's catalog locks cost more than the threads gain.
// Half the cores, between 4 and 8; WTNG_SCAN_THREADS overrides.
constexpr size_t kMinMacThreads = 4;
constexpr size_t kMaxMacThreads = 8;

size_t default_scan_threads() {
    const size_t half = std::thread::hardware_concurrency() / 2;
    return std::clamp(half, kMinMacThreads, kMaxMacThreads);
}

// Buffer size for getattrlistbulk (64KB, must be 4-byte aligned).
constexpr size_t kBulkBufferSize = 64 * 1024;

// The maximum queue size multiplier relative to thread count.
// Keeps worker threads saturated while avoiding excessive queue memory growth.
constexpr size_t kMaxQueueSizeMultiplier = 4;

struct ScanTask {
    std::string path;
    uint64_t parent_ino = 0;
    bool on_root_device = false;    // the listing of its parent said that nothing is mounted on it
};

struct WorkQueue {
    std::queue<ScanTask> q;
    std::mutex mtx;
    std::condition_variable cv;
    std::atomic<size_t> active_workers{0};
    std::atomic<size_t> q_size{0};
    bool done{false};
    // The first exception of any worker. It stops the others and is rethrown by the caller:
    // an exception leaving a thread would end the process.
    std::exception_ptr failure;

    void abort(std::exception_ptr why) {
        {
            std::lock_guard<std::mutex> lock(mtx);
            if (!failure) failure = std::move(why);
            done = true;
        }
        cv.notify_all();
    }

    // Prevent traversing the same directory multiple times (hardlinks/firmlinks)
    std::unordered_set<uint64_t> visited_dirs;
    std::mutex visited_mtx;

    bool mark_visited(uint64_t inode) {
        std::lock_guard<std::mutex> lock(visited_mtx);
        return visited_dirs.insert(inode).second;
    }

    void push(ScanTask task) {
        {
            std::lock_guard<std::mutex> lock(mtx);
            q.push(std::move(task));
            q_size.fetch_add(1, std::memory_order_release);
        }
        cv.notify_one();
    }

    void push_multiple(std::vector<ScanTask>& tasks) {
        if (tasks.empty()) return;
        {
            std::lock_guard<std::mutex> lock(mtx);
            for (auto& task : tasks) {
                q.push(std::move(task));
            }
            q_size.fetch_add(tasks.size(), std::memory_order_release);
        }
        if (tasks.size() == 1) {
            cv.notify_one();
        } else {
            cv.notify_all();
        }
    }

    bool pop(ScanTask& task, std::stop_token cancel) {
        std::unique_lock<std::mutex> lock(mtx);
        cv.wait(lock, [this, &cancel]() {
            return !q.empty() || done || (active_workers == 0) || cancel.stop_requested();
        });

        if (cancel.stop_requested() || failure || q.empty()) {
            done = true;
            cv.notify_all();
            return false;
        }

        task = std::move(q.front());
        q.pop();
        q_size.fetch_sub(1, std::memory_order_release);
        active_workers++;
        return true;
    }

    void worker_done() {
        {
            std::lock_guard<std::mutex> lock(mtx);
            active_workers--;
        }
        cv.notify_all();
    }

    size_t size() const {
        return q_size.load(std::memory_order_relaxed);
    }
};

struct ClosingFd {
    int fd;
    ~ClosingFd() { ::close(fd); }
};

static void scan_dir_adaptive(const std::string& path, uint64_t parent_ino, bool on_root_device,
                               WorkQueue& wq, BatchSink& sink, size_t num_threads, dev_t root_dev, bool rights_kept, std::stop_token cancel) {
    if (cancel.stop_requested()) {
        return;
    }

    // Skip /System/Volumes and /Volumes to avoid double-counting and crossing mount points
    if (path == "/System/Volumes" || path == "/Volumes") {
        return;
    }

    int fd = ::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (fd < 0) {
        if (detail::means_unreadable(errno)) sink.unreadable(parent_ino);
        return;
    }
    const ClosingFd closing{fd};

    // Only what is on the file system of the start. The listing of the parent has said so of nearly every directory.
    if (!on_root_device) {
        struct stat st;
        if (::fstat(fd, &st) != 0) {
            return;
        }
        if (st.st_dev != root_dev) {
            return;
        }
    }

    struct attrlist attrList = mac::listing_attributes();

    // Use heap vector instead of stack array to prevent thread stack overflow
    std::vector<uint32_t> buf_vec(kBulkBufferSize / sizeof(uint32_t));
    char* buf = reinterpret_cast<char*>(buf_vec.data());
    std::vector<ScanTask> dirs_to_push;

    while (!cancel.stop_requested()) {
        int count = ::getattrlistbulk(fd, &attrList, buf, kBulkBufferSize, mac::kListingOptions);
        if (count < 0) {
            if (detail::means_unreadable(errno)) sink.unreadable(parent_ino);
            break;
        }
        if (count == 0) {
            break; // EOF
        }

        char* entry_ptr = buf;
        for (int i = 0; i < count; ++i) {
            if (cancel.stop_requested()) break;

            char* p = entry_ptr;
            uint32_t length;
            std::memcpy(&length, p, sizeof(uint32_t));
            if (length == 0) {
                break;
            }
            entry_ptr += length;

            FileEvent ev;
            const char* name = nullptr;
            mac::Mounted mounted = mac::Mounted::Unknown;
            if (!mac::unpack_entry(p, static_cast<uint64_t>(root_dev), ev, name, &mounted, rights_kept)) continue;
            ev.parent_id = parent_ino;
            sink.emit(ev, name);
            if (!has(ev.flags, NodeFlags::Directory)) continue;
            const bool same_device = mounted == mac::Mounted::No;

            std::string path_buf;
            path_buf.reserve(path.size() + 1 + std::strlen(name));
            path_buf.append(path);
            if (!path_buf.empty() && path_buf.back() != '/') path_buf.push_back('/');
            path_buf.append(name);

            if (wq.mark_visited(ev.id)) {
                // Adaptive queueing
                if (wq.size() < (size_t)num_threads * kMaxQueueSizeMultiplier ||
                    wq.active_workers.load(std::memory_order_relaxed) < num_threads) {
                    dirs_to_push.push_back({path_buf, ev.id, same_device});
                } else {
                    scan_dir_adaptive(path_buf, ev.id, same_device, wq, sink, num_threads, root_dev, rights_kept, cancel);
                }
            }
        }
    }

    if (!dirs_to_push.empty()) {
        wq.push_multiple(dirs_to_push);
    }
}

static ScanError run_parallel_scan(const std::string& start_path, uint64_t start_ino, dev_t root_dev,
                                   const ScanOptions& opts, BatchSink& sink, std::stop_token cancel) {
    WorkQueue wq;
    wq.mark_visited(start_ino);
    wq.push({start_path, start_ino, false});
    const bool rights_kept = mac::keeps_rights_at(start_path.c_str());

    size_t num_threads = default_scan_threads();
    if (const char* env = std::getenv("WTNG_SCAN_THREADS")) {   // a tuning knob and a benchmark aid
        const long n = std::strtol(env, nullptr, 10);
        if (n >= 1 && n <= 64) num_threads = static_cast<size_t>(n);
    }
    {
        std::vector<std::jthread> workers;
        try {
            workers.reserve(num_threads);
            for (size_t i = 0; i < num_threads; ++i) {
                workers.emplace_back([&wq, &sink, num_threads, root_dev, rights_kept, cancel]() {
                    try {
                        ScanTask task;
                        while (wq.pop(task, cancel)) {
                            scan_dir_adaptive(task.path, task.parent_ino, task.on_root_device, wq, sink, num_threads, root_dev, rights_kept, cancel);
                            wq.worker_done();
                        }
                    } catch (...) {
                        wq.abort(std::current_exception());
                    }
                });
            }
        } catch (...) {
            wq.abort(std::current_exception());
        }
    }   // joins
    if (wq.failure) std::rethrow_exception(wq.failure);

    if (cancel.stop_requested()) {
        return ScanError::Cancelled;
    }

    return ScanError::Ok;
}

// Event ids only mean something within one history. macOS starts a new one, with ids that count
// from the beginning, when the old one is lost; asked for events after an id that the new one
// has not reached, it answers "none". So a checkpoint names its history: "fsevents:<place>:<history>", see mac::HistoryPlace.
std::string history_id(const std::filesystem::path& root) {
    struct stat st;
    if (::stat(root.c_str(), &st) != 0) return {};
    if (CFUUIDRef uuid = ::FSEventsCopyUUIDForDevice(mac::volume_with_the_changes(root).value_or(st.st_dev))) {
        CFStringRef text = ::CFUUIDCreateString(kCFAllocatorDefault, uuid);
        char buf[64] = {};
        const bool ok = text && ::CFStringGetCString(text, buf, sizeof buf, kCFStringEncodingUTF8);
        if (text) ::CFRelease(text);
        ::CFRelease(uuid);
        if (ok) return buf;
    }
    // The volume keeps no history of its own (FAT, read-only): good until the next start.
    char boot[64] = {};
    std::size_t size = sizeof boot - 1;
    if (::sysctlbyname("kern.bootsessionuuid", boot, &size, nullptr, 0) != 0) return {};
    return std::string("boot-") + boot;
}

constexpr std::string_view kCheckpoint = "fsevents:";
constexpr auto kSettle = std::chrono::milliseconds(80);     // see scan_delta

// The place of a checkpoint, if it is one in the current history.
std::optional<mac::HistoryPlace> usable_checkpoint(const std::string& checkpoint, const std::filesystem::path& root) {
    std::string_view rest = checkpoint;
    if (!rest.starts_with(kCheckpoint)) return {};
    rest.remove_prefix(kCheckpoint.size());
    const std::size_t end = rest.find(':');
    if (end == std::string_view::npos) return {};
    const auto place = mac::HistoryPlace::parse(rest.substr(0, end));
    if (!place) return {};
    const std::string history = history_id(root);
    if (history.empty() || rest.substr(end + 1) != history) return {};
    if (std::max(place->from, place->told) > ::FSEventsGetCurrentEventId()) return {};
    return place;
}

// A stream of what changed below `root` after the event `since`, not started yet. What stands before a path that it tells
// goes to `before`. Null if the system has none.
FSEventStreamRef open_history(const std::filesystem::path& root, FSEventStreamCallback callback, void* info, FSEventStreamEventId since, std::string& before) {
    constexpr double kLatency = 0.1;
    constexpr FSEventStreamCreateFlags kFlags = kFSEventStreamCreateFlagFileEvents | kFSEventStreamCreateFlagNoDefer;
    FSEventStreamContext context{};
    context.info = info;
    const auto of = [&](const char* path, const auto& create) {
        CFStringRef text = ::CFStringCreateWithCString(kCFAllocatorDefault, path, kCFStringEncodingUTF8);
        if (!text) return FSEventStreamRef{};
        CFArrayRef paths = ::CFArrayCreate(kCFAllocatorDefault, reinterpret_cast<const void**>(&text), 1, &kCFTypeArrayCallBacks);
        const FSEventStreamRef stream = create(paths);
        ::CFRelease(paths);
        ::CFRelease(text);
        return stream;
    };
    before.clear();
    if (const auto volume = mac::volume_with_the_changes(root)) {
        const FSEventStreamRef stream = of("", [&](CFArrayRef paths) {
            return ::FSEventStreamCreateRelativeToDevice(kCFAllocatorDefault, callback, &context, *volume, paths, since, kLatency, kFlags);
        });
        if (stream) {
            before = "/";
            return stream;
        }
    }
    return of(root.c_str(), [&](CFArrayRef paths) {
        return ::FSEventStreamCreate(kCFAllocatorDefault, callback, &context, paths, since, kLatency, kFlags | kFSEventStreamCreateFlagWatchRoot);
    });
}

// Ends a stream and its queue; no callback runs afterwards, so what it writes to may go. On the queue itself, where the
// stream does its work: ended from another thread in the middle of that, FSEvents released a dispatch object that was
// suspended, and libdispatch ended the process (SIGTRAP, about one catch-up in 3000 under load).
void end_stream(FSEventStreamRef stream, dispatch_queue_t queue) {
    dispatch_sync(queue, ^{
        FSEventStreamStop(stream);
        FSEventStreamInvalidate(stream);
        FSEventStreamRelease(stream);
    });
    dispatch_sync(queue, ^{});      // what the end itself has put there
    dispatch_release(queue);
}

struct FSEventContextData {
    dispatch_semaphore_t sema;
    uint64_t changed_files;
    const ScanTarget* target;
    uint64_t told;      // these were told by the last read
    std::string before; // stands before every path
    uint64_t last = 0;  // the largest id that came
};

static void fsevents_callback(ConstFSEventStreamRef streamRef,
                              void *clientCallBackInfo,
                              size_t numEvents,
                              void *eventPaths,
                              const FSEventStreamEventFlags eventFlags[],
                              const FSEventStreamEventId eventIds[]) try {
    auto* ctx = static_cast<FSEventContextData*>(clientCallBackInfo);
    const char** paths = static_cast<const char**>(eventPaths);
    for (size_t i = 0; i < numEvents; ++i) {
        bool is_history_done = (eventFlags[i] & kFSEventStreamEventFlagHistoryDone);
        if (is_history_done && i == 0 && numEvents == 1) {
            dispatch_semaphore_signal(ctx->sema);
            return;
        }
        if (!is_history_done) ctx->last = std::max<uint64_t>(ctx->last, eventIds[i]);
        if (!is_history_done && eventIds[i] <= ctx->told) continue;
        if ((eventFlags[i] & kFSEventStreamEventFlagItemCreated) ||
            (eventFlags[i] & kFSEventStreamEventFlagItemRemoved) ||
            (eventFlags[i] & kFSEventStreamEventFlagItemModified) ||
            (eventFlags[i] & kFSEventStreamEventFlagItemRenamed)) {
            
            std::string path_str = ctx->before + paths[i];
            if (ctx->target && !ctx->target->roots.empty()) {
                const std::string& root_str = ctx->target->roots[0].string();
                if (path_str.starts_with("/Volumes/") && !root_str.starts_with("/Volumes/")) {
                    continue;
                }
                if (path_str.starts_with("/System/Volumes/") && !root_str.starts_with("/System/Volumes/")) {
                    continue;
                }
            }
            if (path_str == "/System/Volumes" || path_str == "/Volumes") continue;

            ctx->changed_files++;
        }
        if (is_history_done) {
            dispatch_semaphore_signal(ctx->sema);
            return;
        }
    }
} catch (...) {
    auto* failed = static_cast<FSEventContextData*>(clientCallBackInfo);
    dispatch_semaphore_signal(failed->sema);
}

class MacBulkScanner final : public Scanner {
public:
    ScannerCaps capabilities() const noexcept override {
        return ScannerCaps{/*needs_elevation=*/false, /*whole_volume_only=*/false,
                           /*reports_allocated=*/true, /*reports_hardlinks=*/false};
    }
    std::string_view name() const noexcept override { return "mac-walk"; }

    ScanError scan(const ScanTarget& target, const ScanOptions& opts,
                   BatchSink& sink, std::stop_token cancel) override;

    std::string get_current_checkpoint(const ScanTarget& target) override {
        const std::string history = target.roots.empty() ? std::string() : history_id(target.roots[0]);
        if (history.empty()) return {};
        return std::string(kCheckpoint) + std::to_string(::FSEventsGetCurrentEventId()) + ":" + history;
    }
    ScanError estimate_delta(const ScanTarget& target, const ScanOptions& opts, DeltaEstimate& out_est) override {
        // Prevent iCloud files from auto-hydrating during the scan
        ::setiopolicy_np(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES,
                         IOPOL_SCOPE_PROCESS,
                         IOPOL_MATERIALIZE_DATALESS_FILES_OFF);

        if (target.roots.empty()) return ScanError::Unsupported;
        const auto since = usable_checkpoint(opts.checkpoint, target.roots[0]);
        if (!since) return ScanError::NoCache;

        FSEventContextData ctx_data{ dispatch_semaphore_create(0), 0, &target, since->told, {} };
        const FSEventStreamRef stream = open_history(target.roots[0], &fsevents_callback, &ctx_data, since->from, ctx_data.before);

        if (!stream) {
            dispatch_release(ctx_data.sema);
            return ScanError::NoCache;
        }

        dispatch_queue_t queue = dispatch_queue_create("wtng_fsevents", NULL);
        FSEventStreamSetDispatchQueue(stream, queue);
        FSEventStreamStart(stream);

        // Wait up to 2 seconds for FSEvents history dump
        dispatch_time_t timeout = dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC);
        long wait_res = dispatch_semaphore_wait(ctx_data.sema, timeout);

        end_stream(stream, queue);
        dispatch_release(ctx_data.sema);

        // A timeout is not an error: from the part that was read follows about how many there are.
        out_est.events = mac::counted_or_estimated(wait_res == 0, ctx_data.changed_files, since->from, ctx_data.last, ::FSEventsGetCurrentEventId());
        out_est.estimated_bytes_changed = 0; // Requires stat to estimate correctly

        return ScanError::Ok;
    }
    struct FSEventScanContext {
        dispatch_semaphore_t sema;
        mac::HistoryRead read;
    };

    static void fsevents_scan_callback(ConstFSEventStreamRef, void* info, size_t count, void* paths,
                                       const FSEventStreamEventFlags flags[], const FSEventStreamEventId ids[]) {
        auto* ctx = static_cast<FSEventScanContext*>(info);
        bool done = true;
        try {
            done = ctx->read.take(count, static_cast<const char* const*>(paths), flags, ids);
        } catch (...) {
            ctx->read.error = ScanError::NoCache;   // the history is incomplete
        }
        if (done) dispatch_semaphore_signal(ctx->sema);
    }

    ScanError scan_delta(const ScanTarget& target, const ScanOptions& opts,
                         DeltaBatchSink& sink, std::stop_token cancel) override {
        // Prevent iCloud files from auto-hydrating during the scan
        ::setiopolicy_np(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES,
                         IOPOL_SCOPE_PROCESS,
                         IOPOL_MATERIALIZE_DATALESS_FILES_OFF);

        if (target.roots.empty()) return ScanError::Io;
        const auto since = usable_checkpoint(opts.checkpoint, target.roots[0]);
        if (!since) return ScanError::NoCache;

        FSEventScanContext ctx_data{dispatch_semaphore_create(0), {sink, opts, cancel}};
        ctx_data.read.from = since->from;
        ctx_data.read.upto = ::FSEventsGetCurrentEventId();
        const FSEventStreamRef stream = open_history(target.roots[0], &fsevents_scan_callback, &ctx_data, since->from, ctx_data.read.before);

        if (!stream) {
            dispatch_release(ctx_data.sema);
            return ScanError::Unsupported;
        }

        dispatch_queue_t queue = dispatch_queue_create("wtng_fsevents_scan", NULL);
        FSEventStreamSetDispatchQueue(stream, queue);
        FSEventStreamStart(stream);

        // A long history takes a while to replay. The callback sees a cancel only when events
        // come, so it is looked for here as well.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        long wait_res = 1;
        while (wait_res != 0 && !cancel.stop_requested() && std::chrono::steady_clock::now() < deadline) {
            wait_res = dispatch_semaphore_wait(ctx_data.sema, dispatch_time(DISPATCH_TIME_NOW, 100 * NSEC_PER_MSEC));
        }

        // Ids do not come in their order: of a file renamed just now, the old name came with a batch and the new one, with an id
        // smaller than others in that batch, was still on its way. Going on after the largest id, nobody would hear of it.
        // Not after a gap or a cancel: that would wait for the whole history, however long.
        __block bool whole = false;
        const mac::HistoryRead* read = &ctx_data.read;      // a block would copy it
        dispatch_sync(queue, ^{ whole = read->error == ScanError::Ok; });
        if (whole && wait_res == 0 && !cancel.stop_requested()) {
            FSEventStreamFlushSync(stream);
            // A change reaches the history some moments after it was made, and "history done" does not wait for it: of
            // files written just before the question, up to every second one was missed; with 60 ms more, none in a hundred
            // runs. A shorter latency of the stream helps less (16 of 60 missed with none, 3 of 60 with 10 ms).
            const auto until = std::chrono::steady_clock::now() + kSettle;
            while (!cancel.stop_requested() && std::chrono::steady_clock::now() < until) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                FSEventStreamFlushSync(stream);
            }
        }
        end_stream(stream, queue);
        dispatch_release(ctx_data.sema);

        if (ctx_data.read.error != ScanError::Ok) {
            return ctx_data.read.error;
        }

        if (cancel.stop_requested()) return ScanError::Cancelled;
        if (wait_res != 0) {
            // Timeout means history is too long or stream stalled. FSEvents might have dropped events.
            return ScanError::NoCache;
        }
        // Not the current id of the system: "history done" comes while changes with smaller ids still wait to be handed out.
        const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        sink.reached(std::string(kCheckpoint) + since->after(ctx_data.read.last, now).text() + opts.checkpoint.substr(opts.checkpoint.rfind(':')));
        return ScanError::Ok;
    }

    ScanError scan_impl(const ScanTarget& target, const ScanOptions& opts,
                        BatchSink& sink, std::stop_token cancel) {
        
        // Prevent iCloud files from auto-hydrating during the scan
        if (::setiopolicy_np(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES,
                             IOPOL_SCOPE_PROCESS,
                             IOPOL_MATERIALIZE_DATALESS_FILES_OFF) != 0) {
            // Log warning or handle gracefully (continue since it is not fatal)
        }

        for (const auto& root : target.roots) {
            std::error_code ec;
            std::filesystem::path base = std::filesystem::weakly_canonical(root, ec);
            const std::filesystem::path& start = ec ? root : base;

            struct stat st;
            if (::stat(start.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) {
                return ScanError::Io;
            }

            uint64_t root_ino = st.st_ino;
            std::string start_str = start.generic_string();

            // Emit the root itself (self-parented)
            FileEvent root_ev;
            root_ev.id = root_ino;
            root_ev.parent_id = root_ino;
            root_ev.flags = NodeFlags::Directory;
            root_ev.mtime_unix = st.st_mtime;
            const mac::More more = mac::more_of(start.c_str(), st);
            root_ev.added = more.added;
            root_ev.created = more.created;
            sink.emit(root_ev, start.filename().empty() ? start.string() : start.filename().string());

            ScanError err = run_parallel_scan(start_str, root_ino, st.st_dev, opts, sink, cancel);
            if (err != ScanError::Ok) {
                return err;
            }
        }
        return ScanError::Ok;
    }
};

ScanError MacBulkScanner::scan(const ScanTarget& target, const ScanOptions& opts,
                               BatchSink& sink, std::stop_token cancel) {
    return scan_impl(target, opts, sink, cancel);
}

static void scan_dir_single(const std::string& path_str, uint64_t parent_ino, bool on_root_device, dev_t root_dev, bool rights_kept,
                            BatchSink& sink, std::unordered_set<uint64_t>& visited_dirs, std::stop_token cancel) {
    if (cancel.stop_requested()) {
        return;
    }

    if (path_str == "/System/Volumes" || path_str == "/Volumes") {
        return;
    }

    int fd = ::open(path_str.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (fd < 0) {
        if (detail::means_unreadable(errno)) sink.unreadable(parent_ino);
        return;
    }

    if (!on_root_device) {      // as in scan_dir_adaptive
        struct stat st;
        if (::fstat(fd, &st) != 0 || st.st_dev != root_dev) {
            ::close(fd);
            return;
        }
    }

    struct attrlist attrList = mac::listing_attributes();

    std::vector<uint32_t> buf_vec(kBulkBufferSize / sizeof(uint32_t));
    char* buf = reinterpret_cast<char*>(buf_vec.data());

    while (!cancel.stop_requested()) {
        int count = ::getattrlistbulk(fd, &attrList, buf, kBulkBufferSize, mac::kListingOptions);
        if (count < 0 && detail::means_unreadable(errno)) sink.unreadable(parent_ino);
        if (count <= 0) {
            break;
        }

        char* entry_ptr = buf;
        for (int i = 0; i < count; ++i) {
            if (cancel.stop_requested()) break;

            char* p = entry_ptr;
            uint32_t length;
            std::memcpy(&length, p, sizeof(uint32_t));
            if (length == 0) {
                break;
            }
            entry_ptr += length;

            FileEvent ev;
            const char* name = nullptr;
            mac::Mounted mounted = mac::Mounted::Unknown;
            if (!mac::unpack_entry(p, static_cast<uint64_t>(root_dev), ev, name, &mounted, rights_kept)) continue;
            ev.parent_id = parent_ino;
            sink.emit(ev, name);
            if (!has(ev.flags, NodeFlags::Directory)) continue;

            std::string path_buf;
            path_buf.reserve(path_str.size() + 1 + std::strlen(name));
            path_buf.append(path_str);
            if (!path_buf.empty() && path_buf.back() != '/') path_buf.push_back('/');
            path_buf.append(name);
            if (visited_dirs.insert(ev.id).second) {
                scan_dir_single(path_buf, ev.id, mounted == mac::Mounted::No, root_dev, rights_kept, sink, visited_dirs, cancel);
            }
        }
    }

    ::close(fd);
}

// What the listing of a directory says of one entry in it. Of a directory that something is mounted on, that is the
// directory itself, of the file system of the scan; stat tells of the root of what is mounted there, and the number
// of that one is the number of another directory here (2 on APFS and HFS+, as that of the start of a volume).
static bool listed_entry(const std::string& directory, const char* wanted, dev_t device, FileEvent& out) {
    const int fd = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY);
    if (fd < 0) return false;
    const ClosingFd closing{fd};
    struct attrlist attrList = mac::listing_attributes();
    std::vector<uint32_t> buf_vec(kBulkBufferSize / sizeof(uint32_t));
    char* const buf = reinterpret_cast<char*>(buf_vec.data());
    for (;;) {
        const int count = ::getattrlistbulk(fd, &attrList, buf, kBulkBufferSize, mac::kListingOptions);
        if (count <= 0) return false;
        const char* entry = buf;
        for (int i = 0; i < count; ++i) {
            uint32_t length;
            std::memcpy(&length, entry, sizeof(uint32_t));
            if (length == 0) break;
            FileEvent ev;
            const char* name = nullptr;
            if (mac::unpack_entry(entry, static_cast<uint64_t>(device), ev, name) && std::strcmp(name, wanted) == 0) {
                out = ev;
                return true;
            }
            entry += length;
        }
    }
}

class MacSingleScanner final : public Scanner {
public:
    ScannerCaps capabilities() const noexcept override {
        return ScannerCaps{/*needs_elevation=*/false, /*whole_volume_only=*/false,
                           /*reports_allocated=*/true, /*reports_hardlinks=*/false};
    }
    std::string_view name() const noexcept override { return "mac-getattr"; }

    ScanError scan(const ScanTarget& target, const ScanOptions&,
                   BatchSink& sink, std::stop_token cancel) override {
        
        if (::setiopolicy_np(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES,
                             IOPOL_SCOPE_PROCESS,
                             IOPOL_MATERIALIZE_DATALESS_FILES_OFF) != 0) {
            // ignore
        }

        for (const auto& root : target.roots) {
            std::error_code ec;
            std::filesystem::path base = std::filesystem::weakly_canonical(root, ec);
            const std::filesystem::path& start = ec ? root : base;

            struct stat st;
            if (::stat(start.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) {
                return ScanError::Io;
            }

            std::string start_str = start.generic_string();
            uint64_t root_ino = st.st_ino;

            FileEvent root_ev;
            root_ev.id = root_ino;
            root_ev.parent_id = root_ino;
            root_ev.flags = NodeFlags::Directory;
            root_ev.mtime_unix = st.st_mtime;
            const mac::More more = mac::more_of(start.c_str(), st);
            root_ev.added = more.added;
            root_ev.created = more.created;
            sink.emit(root_ev, start.filename().empty() ? start.string() : start.filename().string());

            std::unordered_set<uint64_t> visited_dirs;
            visited_dirs.insert(root_ino);
            scan_dir_single(start_str, root_ino, false, st.st_dev, mac::keeps_rights_at(start_str.c_str()), sink, visited_dirs, cancel);
            if (cancel.stop_requested()) {
                return ScanError::Cancelled;
            }
        }
        return ScanError::Ok;
    }

    std::string get_current_checkpoint(const ScanTarget&) override { return ""; }
    ScanError estimate_delta(const ScanTarget&, const ScanOptions&, DeltaEstimate&) override {
        return ScanError::Unsupported;
    }
    ScanError scan_delta(const ScanTarget&, const ScanOptions&,
                         DeltaBatchSink&, std::stop_token) override {
        return ScanError::Unsupported;
    }
};

class MacFtsScanner final : public Scanner {
public:
    ScannerCaps capabilities() const noexcept override {
        return ScannerCaps{/*needs_elevation=*/false, /*whole_volume_only=*/false,
                           /*reports_allocated=*/true, /*reports_hardlinks=*/false};
    }
    std::string_view name() const noexcept override { return "mac-fts"; }

    ScanError scan(const ScanTarget& target, const ScanOptions&,
                   BatchSink& sink, std::stop_token cancel) override {
        
        if (::setiopolicy_np(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES,
                             IOPOL_SCOPE_PROCESS,
                             IOPOL_MATERIALIZE_DATALESS_FILES_OFF) != 0) {
            // ignore
        }

        std::unordered_set<uint64_t> visited_dirs;
        for (const auto& root : target.roots) {
            std::error_code ec;
            std::filesystem::path base = std::filesystem::weakly_canonical(root, ec);
            const std::filesystem::path& start = ec ? root : base;

            struct stat root_st;
            if (::stat(start.c_str(), &root_st) != 0 || !S_ISDIR(root_st.st_mode)) {
                return ScanError::Io;
            }

            const bool rights_kept = mac::keeps_rights_at(start.c_str());
            char* path_arr[2] = { const_cast<char*>(start.c_str()), nullptr };
            int flags = FTS_PHYSICAL | FTS_NOCHDIR | FTS_XDEV;
            FTS* fts = ::fts_open(path_arr, flags, nullptr);
            if (!fts) {
                return ScanError::Io;
            }

            while (FTSENT* node = ::fts_read(fts)) {
                if (cancel.stop_requested()) {
                    ::fts_close(fts);
                    return ScanError::Cancelled;
                }

                if (node->fts_info == FTS_DNR && node->fts_statp && detail::means_unreadable(node->fts_errno)) {
                    sink.unreadable(node->fts_statp->st_ino);
                }
                // FTS_DNR (unreadable) and FTS_ERR revisit a directory already reported as
                // FTS_D; emitting them again would turn it into a file.
                if (node->fts_info == FTS_DP || node->fts_info == FTS_DNR ||
                    node->fts_info == FTS_ERR) {
                    continue;
                }

                if (node->fts_path && (std::strcmp(node->fts_path, "/System/Volumes") == 0 || std::strcmp(node->fts_path, "/Volumes") == 0)) {
                    ::fts_set(fts, node, FTS_SKIP);
                    continue;
                }

                // A directory that something is mounted on: fts does not go into it (FTS_XDEV), and tells of it what
                // is mounted there. It stays in the tree as the listing of its parent has it, as with the other
                // scanners: two such directories were one to this scanner, and all of them the start of a volume.
                if (node->fts_info == FTS_D && node->fts_level != FTS_ROOTLEVEL && node->fts_statp &&
                    node->fts_statp->st_dev != root_st.st_dev) {
                    FileEvent covered;
                    const std::string above(node->fts_path, node->fts_pathlen - node->fts_namelen);
                    if (!listed_entry(above, node->fts_name, root_st.st_dev, covered)) continue;
                    if (!visited_dirs.insert(covered.id).second) continue;
                    covered.parent_id = node->fts_parent && node->fts_parent->fts_statp ? node->fts_parent->fts_statp->st_ino : covered.id;
                    sink.emit(covered, node->fts_name);
                    continue;
                }

                if (node->fts_info == FTS_D) {
                    if (node->fts_statp && !visited_dirs.insert(node->fts_statp->st_ino).second) {
                        ::fts_set(fts, node, FTS_SKIP);
                        continue;
                    }
                }

                FileEvent ev;
                ev.id = node->fts_statp ? node->fts_statp->st_ino : 0;
                
                if (node->fts_level == FTS_ROOTLEVEL) {
                    ev.parent_id = ev.id;
                } else if (node->fts_parent && node->fts_parent->fts_statp) {
                    ev.parent_id = node->fts_parent->fts_statp->st_ino;
                } else {
                    ev.parent_id = ev.id;
                }

                if (node->fts_statp) {
                    ev.logical = node->fts_statp->st_size >= 0 ? static_cast<uint64_t>(node->fts_statp->st_size) : 0ULL;
                    ev.allocated = static_cast<uint64_t>(node->fts_statp->st_blocks) * 512;
                    ev.mtime_unix = node->fts_statp->st_mtime;
                    const mac::More more = mac::more_of(node->fts_accpath, *node->fts_statp, &rights_kept);
                    if (more.executable) ev.flags |= NodeFlags::Executable;
                    ev.added = more.added;
                    ev.created = more.created;
                    ev.sharing = more.sharing;
                    if (S_ISREG(node->fts_statp->st_mode)) ev.logical = more.logical;    // with every fork
                    if (node->fts_statp->st_flags & SF_DATALESS) {
                        ev.flags |= NodeFlags::Placeholder;
                    }
                    if (node->fts_statp->st_flags & UF_COMPRESSED) {
                        ev.flags |= NodeFlags::Compressed;
                    }
                }

                if (node->fts_info == FTS_D) {
                    ev.flags |= NodeFlags::Directory;
                    ev.logical = ev.allocated = 0;   // like the other scanners: files have sizes
                } else if (node->fts_info == FTS_SL || node->fts_info == FTS_SLNONE) {
                    ev.flags |= NodeFlags::Symlink;
                    ev.logical = ev.allocated = 0;
                }

                std::string_view name = node->fts_name;
                if (node->fts_level == FTS_ROOTLEVEL) {
                    std::string root_name = start.filename().empty() ? start.string() : start.filename().string();
                    sink.emit(ev, root_name);
                } else {
                    sink.emit(ev, name);
                }
            }

            ::fts_close(fts);
            if (cancel.stop_requested()) {
                return ScanError::Cancelled;
            }
        }

        return ScanError::Ok;
    }

    std::string get_current_checkpoint(const ScanTarget&) override { return ""; }
    ScanError estimate_delta(const ScanTarget&, const ScanOptions&, DeltaEstimate&) override {
        return ScanError::Unsupported;
    }
    ScanError scan_delta(const ScanTarget&, const ScanOptions&,
                         DeltaBatchSink&, std::stop_token) override {
        return ScanError::Unsupported;
    }
};

} // namespace

std::unique_ptr<Scanner> make_platform_scanner(const ScanTarget&, const ScanOptions& opts) {
    if (opts.scanner_override == "mac-getattr" || opts.scanner_override == "mac-single") {
        return std::make_unique<MacSingleScanner>();
    }
    if (opts.scanner_override == "mac-fts") {
        return std::make_unique<MacFtsScanner>();
    }
    if (opts.scanner_override == "mac-walk" || opts.scanner_override == "mac-parallel" || opts.scanner_override.empty()) {
        return std::make_unique<MacBulkScanner>();
    }
    return nullptr;
}

} // namespace wtng
