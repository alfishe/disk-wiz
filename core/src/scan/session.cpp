// session.cpp — the engine session: run a scan, build + freeze the model, publish the epoch.
// The skeleton runs the scan inline. The production engine threads it (worker pool + a
// single-writer reducer publishing epochs), per TDD 00 §5.3-5.5; the public API is unchanged.
#include "wtng/session.hpp"
#include "wtng/scanner.hpp"
#include "wtng/delta_scanner.hpp"
#include "wtng/cache.hpp"
#include "wtng/fs_entry.hpp"
#include "wtng/reconcile.hpp"
#include "scan/open_files.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <stop_token>
#include <cstdlib>
#include <ctime>
#include <iomanip>
#include <iterator>
#include <sstream>

#if defined(_WIN32)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

namespace wtng {

namespace {
// Forwards scanner events into the builder while tallying stats for the caller.
class BuildingSink final : public BatchSink {
public:
    explicit BuildingSink(StoreBuilder& b, std::function<void(uint32_t, uint32_t, const char*)> cb, ScanProgress* progress)
        : builder_(b), progress_cb_(std::move(cb)), progress_(progress) {}
        
    void emit(const FileEvent& e, std::string_view name) override {
        std::lock_guard<std::mutex> lock(mu_);
        builder_.add(e, name);
        if (has(e.flags, NodeFlags::Directory)) stats.dirs++;
        else { stats.files++; stats.bytes_logical += e.logical; stats.bytes_allocated += e.allocated; }
        if (progress_) {
            progress_->files.store(stats.files, std::memory_order_relaxed);
            progress_->dirs.store(stats.dirs, std::memory_order_relaxed);
            progress_->bytes.store(stats.bytes_allocated, std::memory_order_relaxed);
        }
        
        if (progress_cb_ && ((stats.files + stats.dirs) % 1024 == 0)) {
            progress_cb_(static_cast<uint32_t>(stats.files + stats.dirs), 0, "Scanning files...");
        }
    }
    void unreadable(FileKey id) override {
        std::lock_guard<std::mutex> lock(mu_);
        builder_.mark_unreadable(id);
        ++stats.unreadable;
    }
    ScanStats stats;
private:
    StoreBuilder& builder_;
    std::function<void(uint32_t, uint32_t, const char*)> progress_cb_;
    ScanProgress* progress_;
    std::mutex    mu_;
};

#if defined(_WIN32)
// Read from the process environment, not through the CRT's getenv: a host that sets the
// variable after this DLL's CRT started (Rust, .NET, Python) is otherwise ignored.
std::filesystem::path env_dir(const wchar_t* name) {
    std::wstring value(32767, L'\0');
    const DWORD n = ::GetEnvironmentVariableW(name, value.data(), static_cast<DWORD>(value.size()));
    value.resize(n < value.size() ? n : 0);
    return std::filesystem::path(value);
}
#endif

std::filesystem::path get_cache_path(const std::filesystem::path& root) {
    std::filesystem::path cache_dir;
#if defined(_WIN32)
    if (const auto app_data = env_dir(L"LOCALAPPDATA"); !app_data.empty()) {
        cache_dir = app_data / "wtng_cache";
    } else if (const auto profile = env_dir(L"USERPROFILE"); !profile.empty()) {
        cache_dir = profile / ".wtng_cache";
    } else {
        cache_dir = std::filesystem::current_path() / ".wtng_cache";
    }
#else
    const char* home = std::getenv("HOME");
    if (home) {
        cache_dir = std::filesystem::path(home) / ".wtng_cache";
    } else {
        cache_dir = std::filesystem::current_path() / ".wtng_cache";
    }
#endif

    std::error_code ec;
    std::filesystem::create_directories(cache_dir, ec);

    std::filesystem::path abs_root = std::filesystem::absolute(root);
    std::string path_str = to_utf8(abs_root);
    std::size_t h = std::hash<std::string>{}(path_str);

    std::stringstream ss;
    ss << std::setfill('0') << std::setw(16) << std::hex << h << ".wtc";
    return cache_dir / ss.str();
}

class VectorDeltaSink : public DeltaBatchSink {
public:
    std::vector<std::string> paths;
    std::string checkpoint;
    void emit_delta(const DeltaEvent& ev) override { paths.push_back(ev.path); }
    void reached(const std::string& to) override { checkpoint = to; }
};

struct FullScan {
    ScanError error = ScanError::Ok;
    ScanStats stats;
    EpochPtr epoch;
};

FullScan full_scan(const ScanTarget& target, const ScanOptions& opts, std::uint64_t generation) {
    FullScan r;
    auto scanner = make_scanner(target, opts);
    std::fprintf(stderr, "[SESSION] Scanner selected: %.*s (prefer_raw=%d, override='%s')\n",
                 (int)scanner->name().size(), scanner->name().data(),
                 opts.prefer_raw, opts.scanner_override.c_str());

    StoreBuilder builder;
    if (opts.progress) opts.progress->restart();
    BuildingSink sink(builder, opts.progress_cb, opts.progress);

    // Taken before reading: changes made during the scan are replayed by the next catch-up.
    std::string checkpoint = scanner->get_current_checkpoint(target);

    const auto t0 = std::chrono::steady_clock::now();
    r.stats.taken_unix = std::time(nullptr);
    r.error = scanner->scan(target, opts, sink, opts.cancel);
    const auto t1 = std::chrono::steady_clock::now();

    if (opts.progress) opts.progress->read = true;
    sink.stats.taken_unix = r.stats.taken_unix;
    r.stats = sink.stats;
    r.stats.backend = std::string(scanner->name());
    r.stats.wall_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    if (r.error != ScanError::Ok) {
        r.stats.error = to_string(r.error);
        return r;
    }
    r.epoch = builder.freeze(generation, std::move(checkpoint));
    r.epoch->set_origin(r.stats.taken_unix, r.stats.backend);
#if defined(_WIN32)
    // The listing of a directory has the size that a file had when it was closed last, and so may the file table.
    if (!target.roots.empty() && r.epoch->node_count() > 0) {
        const auto& root = target.roots[0];
        const auto grown = changed_among(*r.epoch, root, files_being_written(root, opts.cancel), opts.cancel);
        if (!grown.empty()) r.epoch->apply_deltas(reconcile_paths(*r.epoch, root, grown, grown), generation, r.epoch->checkpoint_id());
    }
#endif
    // What was refused is asked for once more, and again as long as that opens anything: also what lies below it.
    bool more = false;
    for (int round = 0; round < 5 && !target.roots.empty() && r.epoch->node_count() > 0 && !opts.cancel.stop_requested(); ++round) {
        const auto opened = readable_again(*r.epoch, target.roots[0], opts.cancel);
        if (opened.empty()) break;
        r.epoch->apply_deltas(reconcile_paths(*r.epoch, target.roots[0], opened), generation, r.epoch->checkpoint_id());
        more = true;
    }
    if (more) {
        const NodeId top = r.epoch->root();
        const auto& flags = r.epoch->columns().flags;
        r.stats.files = r.epoch->subtree_files(top);
        r.stats.dirs = r.epoch->subtree_dirs(top);
        r.stats.bytes_logical = r.epoch->subtree_logical(top);
        r.stats.unreadable = static_cast<std::uint64_t>(std::count_if(flags.begin(), flags.end(), [](NodeFlags f) { return has(f, NodeFlags::AccessDenied); }));
    }
    if (r.epoch->node_count() > 0) r.stats.bytes_allocated = r.epoch->subtree_allocated(r.epoch->root());   // shared bytes once
    return r;
}

void save(const FileStoreEpoch& epoch, const std::filesystem::path& root) {
    const std::filesystem::path file = get_cache_path(root);
    serialize_epoch(epoch, file);
    remove_older_epochs(file.parent_path());
}

} // namespace

// Two locks: `writer` serializes everything that produces a new epoch (scan, catch-up,
// delta) and may be held for minutes; `mu` only guards the published pointer and root, so
// readers never wait for a writer. Published epochs are never modified.
struct Session::Impl {
    std::atomic<std::uint64_t> generation{0};
    std::mutex                 writer;
    mutable std::mutex         mu;
    EpochPtr                   current;       // guarded by mu
    bool                       kept = true;   // guarded by writer; ScanOptions::save_cache of the last scan
    std::filesystem::path      root;          // guarded by mu; canonical root of `current`

    std::pair<EpochPtr, std::filesystem::path> snapshot() const {
        std::lock_guard<std::mutex> lk(mu);
        return {current, root};
    }

    void publish(EpochPtr epoch, const std::filesystem::path& new_root) {
        // An epoch that is published again has it already and may be in use.
        if (std::string where = to_utf8(new_root); epoch->location() != where) epoch->set_location(std::move(where));
        std::lock_guard<std::mutex> lk(mu);
        current = std::move(epoch);
        root = new_root;
    }

    std::uint64_t next_generation() { return generation.fetch_add(1) + 1; }

    // Caller holds `writer`. Publishes a patched copy of `base` and persists it.
    std::size_t patch(const EpochPtr& base, const std::filesystem::path& base_root,
                      std::span<const DeltaEvent> deltas, const std::string& checkpoint) {
        auto copy = std::make_shared<FileStoreEpoch>(*base);
        copy->set_origin(std::time(nullptr), base->backend());
        const std::size_t changes = copy->apply_deltas(deltas, next_generation(), checkpoint);
        if (!base_root.empty() && kept) serialize_epoch(*copy, get_cache_path(base_root));
        publish(std::move(copy), base_root);
        return changes;
    }
};

Session::Session() : impl_(std::make_unique<Impl>()) {}
Session::~Session() = default;

ScanError Session::scan(const std::vector<std::filesystem::path>& roots,
                         const ScanOptions& opts, ScanStats& out) {
    std::lock_guard<std::mutex> writer(impl_->writer);
    if (roots.empty() || roots[0].empty()) return ScanError::Io;   // "" is not "here"
    impl_->kept = opts.save_cache;

    const std::filesystem::path root = canonical_root(roots[0]);
    ScanTarget target;
    target.roots = roots;
    target.roots[0] = root;

    if (opts.use_cache) {
        const auto t0 = std::chrono::steady_clock::now();
        EpochPtr epoch = deserialize_epoch(get_cache_path(root), impl_->next_generation());
        const auto t1 = std::chrono::steady_clock::now();

        if (epoch) {
            out.files = epoch->subtree_files(epoch->root());
            out.dirs = epoch->subtree_dirs(epoch->root());
            out.bytes_logical = epoch->subtree_logical(epoch->root());
            out.bytes_allocated = epoch->subtree_allocated(epoch->root());
            out.backend = "cache";
            const auto& flags = epoch->columns().flags;
            out.unreadable = static_cast<std::uint64_t>(std::count_if(flags.begin(), flags.end(),
                                                        [](NodeFlags f) { return has(f, NodeFlags::AccessDenied); }));
            out.taken_unix = epoch->taken();
            out.wall_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
            impl_->publish(std::move(epoch), root);
            return ScanError::Ok;
        }
    }

    if (opts.cache_only) {
        return ScanError::NoCache;
    }

    FullScan r = full_scan(target, opts, impl_->next_generation());
    out = r.stats;
    if (r.error != ScanError::Ok) return r.error;

    if (impl_->kept) save(*r.epoch, root);
    impl_->publish(std::move(r.epoch), root);
    return ScanError::Ok;
}

EpochPtr Session::epoch() const {
    return impl_->snapshot().first;
}

ScanError Session::estimate_delta(const std::vector<std::filesystem::path>& roots,
                                  const ScanOptions& opts, DeltaEstimate& out) {
    const auto [current, root] = impl_->snapshot();
    if (!current || roots.empty() || canonical_root(roots[0]) != root) {
        return ScanError::NoCache;
    }

    ScanTarget target;
    target.roots = {root};
    auto scanner = make_scanner(target, opts);
    if (!scanner) return ScanError::Unsupported;

    // Use the checkpoint from the current epoch
    ScanOptions delta_opts = opts;
    delta_opts.checkpoint = current->checkpoint_id();
    return scanner->estimate_delta(target, delta_opts, out);
}

ScanError Session::catch_up(const std::vector<std::filesystem::path>& roots,
                            const ScanOptions& opts, uint32_t& applied_events, ScanStats* rescan) {
    applied_events = 0;
    std::lock_guard<std::mutex> writer(impl_->writer);
    const auto [base, root] = impl_->snapshot();
    if (!base || roots.empty() || canonical_root(roots[0]) != root) {
        return ScanError::NoCache;
    }

    ScanTarget target;
    target.roots = {root};
    auto scanner = make_scanner(target, opts);
    if (!scanner) return ScanError::Unsupported;

    ScanOptions delta_opts = opts;
    delta_opts.checkpoint = base->checkpoint_id();
    VectorDeltaSink sink;
    sink.checkpoint = scanner->get_current_checkpoint(target);
    const auto step = [&](std::size_t done, std::size_t total, const char* what) {
        if (opts.progress_cb) opts.progress_cb(static_cast<std::uint32_t>(done), static_cast<std::uint32_t>(total), what);
    };
    step(0, 0, kReadingHistory);
    const ScanError err = scanner->scan_delta(target, delta_opts, sink, opts.cancel);

    if (err == ScanError::Ok) {
        step(0, 0, kCheckingOpenFiles);
        const auto grown = grown_files(*base, root, files_being_written(root, opts.cancel), opts.cancel);
        if (opts.cancel.stop_requested()) return ScanError::Cancelled;
        sink.paths.insert(sink.paths.end(), grown.begin(), grown.end());
        const auto opened = readable_again(*base, root, opts.cancel);
        if (opts.cancel.stop_requested()) return ScanError::Cancelled;
        sink.paths.insert(sink.paths.end(), opened.begin(), opened.end());
        if (!sink.paths.empty()) {
            step(0, 0, kComparingFolders);
            const auto deltas = reconcile_paths(*base, root, sink.paths, grown,
                                                [&](std::size_t done, std::size_t total) { step(done, total, kComparingFolders); });
            step(0, 0, kSavingCatchUp);
            applied_events = static_cast<uint32_t>(impl_->patch(base, root, deltas, sink.checkpoint));
        }
        return ScanError::Ok;
    }
    if (err != ScanError::NoCache && err != ScanError::Unsupported) return err;

    // No usable change history on this platform or volume: rescan and report the difference.
    // About as much as there was before.
    ScanOptions again = opts;
    if (opts.progress_cb) {
        again.progress_cb = [&step, before = base->node_count()](std::uint32_t done, std::uint32_t, const char*) {
            step(done, std::max<std::size_t>(done, before), kReadingAgain);
        };
    }
    FullScan r = full_scan(target, again, impl_->next_generation());
    if (r.error != ScanError::Ok) return r.error;
    if (rescan) *rescan = r.stats;
    applied_events = static_cast<uint32_t>(count_differences(*base, *r.epoch));
    if (impl_->kept) save(*r.epoch, root);
    impl_->publish(std::move(r.epoch), root);
    return ScanError::Ok;
}

ScanError Session::apply_changed_paths(std::span<const std::string> changed,
                                       const std::string& new_checkpoint,
                                       std::uint32_t& applied_events) {
    applied_events = 0;
    std::lock_guard<std::mutex> writer(impl_->writer);
    const auto [base, root] = impl_->snapshot();
    if (!base) return ScanError::NoCache;
    const auto deltas = reconcile_paths(*base, root, changed);
    applied_events = static_cast<std::uint32_t>(impl_->patch(base, root, deltas, new_checkpoint));
    return ScanError::Ok;
}

ScanError Session::apply_delta(std::vector<DeltaEvent>& deltas,
                               const std::string& new_checkpoint) {
    std::lock_guard<std::mutex> writer(impl_->writer);
    const auto [base, root] = impl_->snapshot();
    if (!base) {
        return ScanError::NoCache;  // nothing to patch
    }
    impl_->patch(base, root, deltas, new_checkpoint);
    return ScanError::Ok;
}

Trashed Session::trash(const FileStoreEpoch& seen, NodeId node) {
    Trashed out = move_to_trash(seen, node);
    if (!out.ok) return out;
    try {
        std::vector<std::string> changed{to_utf8(place_on_disk(seen, node))};
        if (!out.now_at.empty()) changed.push_back(to_utf8(out.now_at));
        std::uint32_t applied = 0;
        // With the checkpoint of before: the system tells of this again at the next catch-up, which is harmless.
        if (const EpochPtr now = epoch()) (void)apply_changed_paths(changed, now->checkpoint_id(), applied);
    } catch (...) {}    // it is in the trash all the same; the next catch-up will see it
    return out;
}

std::filesystem::path canonical_root(const std::filesystem::path& p) {
    std::error_code ec;
    std::filesystem::path full = std::filesystem::absolute(p, ec);   // else a relative one that is not there stays relative
    if (ec) full = p;
    std::filesystem::path c = std::filesystem::weakly_canonical(full, ec);
    if (ec) c = std::move(full);
    if (c.filename().empty() && c != c.root_path()) c = c.parent_path();   // trailing slash
    return c;
}

} // namespace wtng
