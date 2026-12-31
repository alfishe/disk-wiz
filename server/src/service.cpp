// service.cpp — see service.hpp.
#include "service.hpp"

#include "wtng/about.hpp"
#include "wtng/history.hpp"
#include "origin.hpp"
#include "volumes.hpp"
#include "wtng/classify.hpp"
#include "wtng/coverage.hpp"
#include "wtng/disk_space.hpp"
#include "wtng/fs_entry.hpp"
#include "wtng/human_units.hpp"
#include "wtng/insights.hpp"
#include "wtng/period.hpp"
#include "wtng/recent.hpp"
#include "wtng/session.hpp"
#include "wtng/spent.hpp"
#include "wtng/viewmodel.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <ctime>
#include <limits>
#include <list>
#include <map>
#include <mutex>
#include <thread>

namespace wtng::server {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr std::size_t kMaxRunningJobs = 2;     // scans compete for the same disk
constexpr std::chrono::milliseconds kProgressInterval{500};
constexpr std::size_t kMaxFinishedJobs = 32;   // remembered, so that a late GET still answers

std::string human(std::uint64_t bytes) {
    char buf[64];
    util::format_bytes(buf, sizeof buf, bytes);
    return buf;
}

std::string iso_time(std::int64_t unix_seconds) {
    const std::time_t t = static_cast<std::time_t>(unix_seconds);
    std::tm tm{};
#if defined(_WIN32)
    if (::gmtime_s(&tm, &t) != 0) return "";
#else
    if (!::gmtime_r(&t, &tm)) return "";
#endif
    char buf[64];
    return std::string(buf, std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm));
}

// "2026-12-24" (midnight here), "2026-12-24T09:30" or with seconds (the time here), and the same with a Z at the
// end (UTC). Empty for anything else.
std::optional<std::int64_t> parse_time(std::string_view text) {
    const auto number = [&](std::size_t at, std::size_t digits, int& out) {
        if (text.size() < at + digits) return false;
        out = 0;
        for (std::size_t i = at; i < at + digits; ++i) {
            if (text[i] < '0' || text[i] > '9') return false;
            out = out * 10 + (text[i] - '0');
        }
        return true;
    };
    const auto is = [&](std::size_t at, char c) { return text.size() > at && text[at] == c; };
    std::tm tm{};
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    if (!number(0, 4, year) || !is(4, '-') || !number(5, 2, month) || !is(7, '-') || !number(8, 2, day)) return std::nullopt;
    std::size_t end = 10;
    if (is(10, 'T') || is(10, ' ')) {
        if (!number(11, 2, hour) || !is(13, ':') || !number(14, 2, minute)) return std::nullopt;
        end = 16;
        if (is(16, ':')) {
            if (!number(17, 2, second)) return std::nullopt;
            end = 19;
        }
    }
    const bool utc = is(end, 'Z');
    if (text.size() != end + (utc ? 1 : 0)) return std::nullopt;
    if (year < 1971 || year > 9999 || month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59 || second > 60) return std::nullopt;
    tm.tm_year = year - 1900;
    tm.tm_mon = month - 1;
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = minute;
    tm.tm_sec = second;
    tm.tm_isdst = -1;
#if defined(_WIN32)
    const std::time_t t = utc ? ::_mkgmtime(&tm) : std::mktime(&tm);
#else
    const std::time_t t = utc ? ::timegm(&tm) : std::mktime(&tm);
#endif
    if (t == static_cast<std::time_t>(-1)) return std::nullopt;
    return static_cast<std::int64_t>(t);
}

// ---- schemas of the answers ------------------------------------------------------------

json type(const char* name) { return {{"type", name}}; }
json nullable(json schema) { return {{"anyOf", json::array({std::move(schema), type("null")})}}; }
json list_of(json items) { return {{"type", "array"}, {"items", std::move(items)}}; }

// An object whose properties are all required, unless their name ends in '?'.
json object(std::initializer_list<std::pair<std::string, json>> properties) {
    json s = {{"type", "object"}, {"properties", json::object()}, {"required", json::array()}};
    for (auto [name, schema] : properties) {
        const bool optional = name.back() == '?';
        if (optional) name.pop_back();
        else s["required"].push_back(name);
        s["properties"][name] = std::move(schema);
    }
    return s;
}

json snapshot_schema() {
    return object({{"root", type("string")}, {"taken", type("string")}, {"age_seconds", type("integer")},
                   {"backend", type("string")}, {"entries", type("integer")}, {"unreadable_directories", type("integer")}});
}

json item_schema() {
    return object({{"path", type("string")}, {"kind", type("string")}, {"allocated", type("integer")},
                   {"logical", type("integer")}, {"size", type("string")}, {"files?", type("integer")},
                   {"directories?", type("integer")}, {"modified?", type("string")}, {"added?", type("string")}, {"downloaded_from?", type("string")},
                   {"counted_elsewhere?", type("integer")}, {"beyond_end?", type("integer")}});
}

json rest_schema() {
    return object({{"count", type("integer")}, {"allocated", type("integer")}, {"logical", type("integer")}});
}

json job_schema() {
    return object({{"id", type("string")}, {"kind", type("string")}, {"root", type("string")}, {"state", type("string")},
                   {"entries", type("integer")}, {"elapsed_ms", type("integer")}, {"changed_entries?", type("integer")},
                   {"error?", type("string")}, {"snapshot?", snapshot_schema()}});
}

json sum_json(const UsageSum& sum, json more = json::object()) {
    more["allocated"] = sum.allocated;
    more["logical"] = sum.logical;
    more["files"] = sum.files;
    more["size"] = human(sum.allocated);
    return more;
}

// The schema of sum_json().
json sum_schema(std::initializer_list<std::pair<std::string, json>> more) {
    json s = object({{"allocated", type("integer")}, {"logical", type("integer")}, {"files", type("integer")}, {"size", type("string")}});
    for (const auto& [name, schema] : more) {
        s["properties"][name] = schema;
        s["required"].push_back(name);
    }
    return s;
}

// ---- paths -----------------------------------------------------------------------------

// What an agent wrote -> the path as the disk has it. Must name an absolute path or ~.
fs::path absolute_path(const std::string& text) {
    fs::path p = utf8_path(text);
    if (text == "~" || text.starts_with("~/") || text.starts_with("~\\")) {
#if defined(_WIN32)
        const wchar_t* home = ::_wgetenv(L"USERPROFILE");
#else
        const char* home = std::getenv("HOME");
#endif
        if (home) p = text.size() > 2 ? fs::path(home) / utf8_path(text.substr(2)) : fs::path(home);
    }
#if defined(_WIN32)
    if (text.size() == 2 && text[1] == ':') p += L'\\';   // "C:" alone means the current directory there
#endif
    if (text.find('\0') != std::string::npos || !p.is_absolute()) {
        throw ApiError(400, "invalid_argument", "The path must be absolute: '" + text + "'.",
                       "GET /api/v1/volumes lists the disks.");
    }
    std::error_code ec;
    fs::path c = fs::weakly_canonical(p, ec);
    if (ec) c = p.lexically_normal();
    if (c.filename().empty() && c != c.root_path()) c = c.parent_path();   // trailing slash
    return c;
}

bool contains(const fs::path& root, const fs::path& path) {
    return std::mismatch(root.begin(), root.end(), path.begin(), path.end()).first == root.end();
}

// Whether a snapshot of `root` shows what is at `path`. Scanners stay on one disk, so where
// another one is mounted below the root the snapshot has an empty directory at most.
bool covers(const fs::path& root, const fs::path& path, const std::vector<fs::path>& mounts) {
    return contains(root, path) && std::none_of(mounts.begin(), mounts.end(), [&](const fs::path& m) {
        return m != root && contains(root, m) && contains(m, path);
    });
}

// ---- snapshots and jobs ----------------------------------------------------------------

// What is worked out of an epoch by the first question that needs it. The views of one epoch share it: a refresh
// that found nothing changed publishes a view of the epoch that was there, and nothing is worked out again.
struct Derived {
    std::once_flag labels_once, kinds_once, unreadable_once;
    LabelsPtr labels;
    std::vector<MainKind> kinds;
    std::vector<NodeId> unreadable;
    std::shared_ptr<std::atomic<std::size_t>> labelled;   // of the service: how often it said what every file is
};

// A published epoch with what is needed to describe it. Immutable but for the search state.
struct View {
    fs::path root;
    EpochPtr epoch;
    std::int64_t taken = 0;
    std::string backend;
    std::int64_t cost_ms = -1;            // how long the scan or refresh behind it took; not known if it was read from a file

    std::mutex search_mu;                 // ViewModel keeps the last search inside
    std::unique_ptr<ViewModel> model;     // made on the first search

    std::shared_ptr<Derived> derived = std::make_shared<Derived>();

    // Made on the first question that needs it, by the first who asks.
    const LabelsPtr& labels() const {
        std::call_once(derived->labels_once, [this] {
            derived->labels = std::make_shared<const Labels>(classify(*epoch));
            if (derived->labelled) ++*derived->labelled;
        });
        return derived->labels;
    }

    const std::vector<MainKind>& kinds() const {
        std::call_once(derived->kinds_once, [this] { derived->kinds = main_kinds(*epoch, *labels()); });
        return derived->kinds;
    }

    std::string path_of(NodeId node) const {
        std::vector<std::string_view> names;
        for (NodeId n = node; n != epoch->root(); n = epoch->parent(n)) names.push_back(epoch->name(n));
        constexpr char kSeparator = static_cast<char>(fs::path::preferred_separator);
        std::string path = to_utf8(root);
        for (auto it = names.rbegin(); it != names.rend(); ++it) {
            if (path.empty() || path.back() != kSeparator) path += kSeparator;
            path += *it;
        }
        return path;
    }

    NodeId find(const fs::path& path) const {
        std::string known(epoch->name(epoch->root()));
        auto part = path.begin();
        for (auto r = root.begin(); r != root.end(); ++r) ++part;
        for (; part != path.end(); ++part) {
            if (known.empty() || (known.back() != '/' && known.back() != '\\')) known += '/';
            known += to_utf8(*part);
        }
        return epoch->find_by_path(known);
    }

    // A file of a list, with the mark that it was downloaded. That is read from the disk now, not when
    // the snapshot was taken; not for files that are only in the cloud, which it might fetch.
    json marked_item(NodeId n) const {
        json j = item(n);
        if (epoch->is_dir(n) || has(epoch->flags(n), NodeFlags::Placeholder)) return j;
        if (const auto from = download_origin(utf8_path(j["path"].get<std::string>()))) j["downloaded_from"] = from->empty() ? "unknown" : *from;
        return j;
    }

    bool below(NodeId node, NodeId top) const {
        for (;; node = epoch->parent(node)) {
            if (node == top) return true;
            if (node == epoch->root()) return false;
        }
    }

    json describe() const {
        return {{"root", to_utf8(root)},
                {"taken", iso_time(taken)},
                {"age_seconds", std::max<std::int64_t>(0, std::time(nullptr) - taken)},
                {"backend", backend},
                {"entries", epoch->node_count()},
                {"unreadable_directories", unreadable_below(epoch->root()).size()}};
    }

    // Directories the scan could not list. There are few.
    std::vector<NodeId> unreadable_below(NodeId top) const {
        std::call_once(derived->unreadable_once, [&] {
            const auto& flags = epoch->columns().flags;
            for (std::uint32_t i = 0; i < flags.size(); ++i) {
                if (has(flags[i], NodeFlags::AccessDenied)) derived->unreadable.push_back(NodeId{i});
            }
        });
        std::vector<NodeId> out;
        for (NodeId n : derived->unreadable) {
            if (top == epoch->root() || below(n, top)) out.push_back(n);
        }
        return out;
    }

    // Why the system refuses to list a directory now; nothing if it does not.
    static std::error_code refusal(const std::string& path) {
        std::error_code ec;
        const fs::directory_iterator it(utf8_path(path), ec);
        return ec;
    }
    // Whether macOS guards the directory from this program: it says "not permitted" for a folder that no program
    // without Full Disk Access may list, and "permission denied" for one that belongs to somebody else.
    static bool guarded([[maybe_unused]] const std::string& path) {
#if defined(__APPLE__)
        return refusal(path) == std::errc::operation_not_permitted;
#else
        return false;
#endif
    }
    // What opens such a directory. In the note of every answer, so that nobody has to ask a second time.
    static std::string full_disk_access(bool one) {
        return std::string("macOS guards ") + (one ? "it" : "such folders") + ": give the program that started the server Full Disk Access "
               "(System Settings, Privacy & Security), start it again and scan again.";
    }

    void note_unreadable(NodeId top, json& notes) const {
        const auto closed = unreadable_below(top);
        if (closed.empty()) return;
        std::string text = std::to_string(closed.size()) + (closed.size() == 1 ? " directory" : " directories") +
                           " below this path could not be read, so what is in there is not counted: ";
        constexpr std::size_t kNamed = 3;
        bool by_macos = false;
        for (std::size_t i = 0; i < std::min(closed.size(), kNamed); ++i) {
            const std::string path = path_of(closed[i]);
            text += (i ? ", " : "") + path;
            by_macos = by_macos || guarded(path);
        }
        const bool one = closed.size() == 1;
        notes.push_back(text + (closed.size() > kNamed ? ", and " + std::to_string(closed.size() - kNamed) + " more that getUnreadable lists" : "") +
                        ". " + (by_macos ? full_disk_access(one) : std::string("A server with more rights can read ") + (one ? "it." : "them.")));
    }

    json item(NodeId n) const {
        const bool dir = epoch->is_dir(n);
        const std::uint64_t allocated = dir ? epoch->subtree_allocated(n) : epoch->allocated(n);
        json j = {{"path", path_of(n)},
                  {"kind", dir ? "directory" : "file"},
                  {"allocated", allocated},
                  {"logical", dir ? epoch->subtree_logical(n) : epoch->logical(n)},
                  {"size", human(allocated)}};
        if (dir) {
            j["files"] = epoch->subtree_files(n);
            j["directories"] = epoch->subtree_dirs(n);
        } else {
            // A hard link or a clone: these bytes are in the sums once, at another file.
            if (has(epoch->flags(n), NodeFlags::CountedElsewhere)) j["counted_elsewhere"] = epoch->full_allocated(n);
            // Room beyond its end: in `allocated`, but nobody wrote it.
            if (const std::uint64_t beyond = epoch->beyond_end(n)) j["beyond_end"] = beyond;
            if (epoch->mtime(n) != 0) j["modified"] = iso_time(epoch->mtime(n));
            if (epoch->added(n) != 0) j["added"] = iso_time(epoch->added(n));
        }
        return j;
    }

};
using ViewPtr = std::shared_ptr<View>;

struct Entry {
    fs::path root;
    Session session;
    ViewPtr view;     // guarded by Impl::mu
};
using EntryPtr = std::shared_ptr<Entry>;

struct Job {
    std::string id;
    bool refresh = false;
    EntryPtr entry;
    std::stop_source stop;
    std::atomic<std::uint32_t> progress{0};
    Clock::time_point started = Clock::now();
    // Guarded by Impl::mu:
    std::string state = "running";        // running, done, failed, cancelled
    std::string error;
    std::uint32_t changed = 0;
    std::int64_t elapsed_ms = 0;
    ViewPtr result;
    std::jthread thread;                  // last: joins before the rest goes
};
using JobPtr = std::shared_ptr<Job>;

// A sum of the entries that a limited list leaves out.
struct Rest {
    std::uint64_t count = 0, allocated = 0, logical = 0;
    void add(std::uint64_t a, std::uint64_t l) { ++count; allocated += a; logical += l; }
    json to_json() const { return {{"count", count}, {"allocated", allocated}, {"logical", logical}}; }
};

} // namespace

std::int64_t fresh_enough(std::int64_t period, std::int64_t cost_ms) {
    const std::int64_t least = cost_ms < 0 ? 60 : std::clamp<std::int64_t>(cost_ms / 100, 5, 60);
    return std::clamp<std::int64_t>(period / 100, least, 3600);
}

struct Service::Impl {
    EventSink on_event;
    MountPoints mount_points;       // where scans end
    MountPoints storage_mounts;     // those of them that a note names: disks and network drives
    Drives drives;                  // what listVolumes tells
    std::optional<History> history;
    mutable std::mutex mu;
    std::condition_variable changed;               // a job ended, or the service shuts down
    std::map<fs::path, EntryPtr> entries;
    std::list<JobPtr> jobs;                        // oldest first
    std::uint64_t next_job = 1;
    bool closing = false;
    std::shared_ptr<std::atomic<std::size_t>> labelled = std::make_shared<std::atomic<std::size_t>>(0);
    std::mutex loading;                            // one cache file is read at a time

    // ---- finding the snapshot that covers a path ----

    std::vector<fs::path> mounts() const {
        std::vector<fs::path> out;
        for (const std::string& m : mount_points()) out.push_back(utf8_path(m));
        return out;
    }

    // A snapshot stays on one disk: what another disk mounted below the path holds is in no sum of the answer.
    void note_disks(const View& view, NodeId node, json& notes) const {
        if (!view.epoch->is_dir(node)) return;
        const fs::path path = utf8_path(view.path_of(node));
        std::vector<std::string> below;
        for (const std::string& mount : storage_mounts()) {      // the member: tests give their own
            const fs::path m = utf8_path(mount);
            if (m != path && m != view.root && contains(path, m)) below.push_back(mount);
        }
        if (below.empty()) return;
        std::sort(below.begin(), below.end());
        constexpr std::size_t kNamed = 5;
        std::string text = below.size() == 1 ? "Another disk is mounted below this path and is not counted here: "
                                             : std::to_string(below.size()) + " other disks are mounted below this path and are not counted here: ";
        for (std::size_t i = 0; i < std::min(below.size(), kNamed); ++i) text += (i ? ", " : "") + below[i];
        notes.push_back(text + (below.size() > kNamed ? ", ..." : "") + ". Ask about a disk by its own path; GET /api/v1/volumes lists them.");
    }

    // Caller holds mu. Of several (a disk and a directory on it), the one taken last.
    // Within one second that is the deeper one: publish() has dropped it if it came first.
    ViewPtr covering(const fs::path& path, const std::vector<fs::path>& disks) const {
        ViewPtr best;
        for (const auto& [root, entry] : entries) {
            if (entry->view && covers(root, path, disks) && (!best || entry->view->taken >= best->taken)) best = entry->view;
        }
        return best;
    }

    // Caller holds mu. Files a new view and drops snapshots of directories inside its root,
    // which it supersedes.
    ViewPtr publish(const EntryPtr& entry, std::int64_t taken, const std::string& backend, const std::vector<fs::path>& disks) {
        auto view = std::make_shared<View>();
        view->root = entry->root;
        view->epoch = entry->session.epoch();
        view->taken = taken;
        view->backend = backend;
        if (entry->view && entry->view->epoch == view->epoch) view->derived = entry->view->derived;
        else view->derived->labelled = labelled;
        entry->view = view;
        entries[entry->root] = entry;
        std::erase_if(entries, [&](const auto& e) {
            return e.second != entry && covers(entry->root, e.first, disks) && !running(e.second) &&
                   (!e.second->view || e.second->view->taken <= taken);
        });
        return view;
    }

    bool running(const EntryPtr& entry) const {   // caller holds mu
        return std::any_of(jobs.begin(), jobs.end(),
                           [&](const JobPtr& j) { return j->entry == entry && j->state == "running"; });
    }

    ViewPtr view_for(const fs::path& path) {
        const auto disks = mounts();
        const auto held = [&] {
            std::lock_guard<std::mutex> lock(mu);
            return covering(path, disks);
        };
        if (auto view = held()) return view;
        std::lock_guard<std::mutex> one(loading);
        if (auto view = held()) return view;       // loaded while we waited
        // A snapshot saved earlier, of the path itself or of a directory above it.
        for (fs::path root = path; covers(root, path, disks); root = root.parent_path()) {
            auto entry = std::make_shared<Entry>();
            entry->root = root;
            ScanOptions opts;
            opts.cache_only = true;
            ScanStats stats;
            if (entry->session.scan({root}, opts, stats) == ScanError::Ok) {
                std::lock_guard<std::mutex> lock(mu);
                if (auto view = covering(path, disks)) return view;   // a scan ended meanwhile: newer
                return publish(entry, stats.taken_unix, stats.backend, disks);
            }
            if (root == root.parent_path()) break;
        }
        std::lock_guard<std::mutex> lock(mu);
        for (const JobPtr& j : jobs) {
            if (j->state == "running" && covers(j->entry->root, path, disks)) {
                throw ApiError(409, "scanning", "'" + to_utf8(j->entry->root) + "' is being scanned for the first time (" +
                                                    std::to_string(j->progress.load()) + " entries so far).",
                               "GET /api/v1/scans/" + j->id + "?wait_ms=20000, then ask again.");
            }
        }
        throw ApiError(404, "not_scanned", "There is no snapshot that covers '" + to_utf8(path) + "'.",
                       "POST /api/v1/scans with this path, or with its disk to answer questions about all of it.");
    }

    std::pair<ViewPtr, NodeId> node_for(const json& args) {
        const fs::path path = absolute_path(args.at("path").get<std::string>());
        ViewPtr view = view_for(path);
        const NodeId node = view->find(path);
        if (node == kInvalidNode) {
            std::error_code ec;
            if (!fs::exists(fs::symlink_status(path, ec))) {
                throw ApiError(404, "no_such_path", "'" + to_utf8(path) + "' does not exist.", "Check the spelling, or ask for the directory above.");
            }
            throw ApiError(404, "not_in_snapshot", "'" + to_utf8(path) + "' exists but is not in the snapshot of '" + to_utf8(view->root) +
                               "', taken " + iso_time(view->taken) + ".",
                           "If it is new, POST /api/v1/refresh, or POST /api/v1/scans with this path. It may also be unreadable.");
        }
        return {std::move(view), node};
    }

    // ---- jobs ----

    json describe(const Job& j) const {   // caller holds mu
        const bool active = j.state == "running";
        json out = {{"id", j.id},
                    {"kind", j.refresh ? "refresh" : "scan"},
                    {"root", to_utf8(j.entry->root)},
                    {"state", j.state},
                    {"entries", j.result ? j.result->epoch->node_count() : j.progress.load()},
                    {"elapsed_ms", active ? std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - j.started).count()
                                          : j.elapsed_ms}};
        if (j.refresh && j.state == "done") out["changed_entries"] = j.changed;
        if (!j.error.empty()) out["error"] = j.error;
        if (j.result) out["snapshot"] = j.result->describe();
        return out;
    }

    // Caller holds mu, and destroys `forgotten` after releasing it: that joins their threads,
    // which may still be waiting for mu to report the end of the job.
    JobPtr start(const fs::path& root, EntryPtr entry, bool refresh, std::vector<JobPtr>& forgotten) {
        if (closing) throw ApiError(503, "shutting_down", "The server is shutting down.");
        for (const JobPtr& j : jobs) {
            if (j->state == "running" && j->entry->root == root) return j;
        }
        const auto active = std::count_if(jobs.begin(), jobs.end(), [](const JobPtr& j) { return j->state == "running"; });
        if (static_cast<std::size_t>(active) >= kMaxRunningJobs) {
            throw ApiError(429, "too_many_scans", "Two scans are running already.", "Wait for one: GET /api/v1/scans.");
        }
        std::size_t finished = jobs.size() - static_cast<std::size_t>(active);
        for (auto it = jobs.begin(); it != jobs.end() && finished >= kMaxFinishedJobs;) {
            if ((*it)->state != "running") { forgotten.push_back(*it); it = jobs.erase(it); --finished; }
            else ++it;
        }
        auto job = std::make_shared<Job>();
        job->id = std::to_string(next_job++);
        job->refresh = refresh;
        job->entry = std::move(entry);
        jobs.push_back(job);
        // The raw pointer is safe: the list keeps the job, and erasing it joins the thread.
        job->thread = std::jthread([this, j = job.get()] { run(*j); });
        return job;
    }

    // Keeps the sizes of this snapshot for later comparisons, if they are due.
    void remember(const ViewPtr& view) const {
        if (!history || !view) return;
        const std::string root = to_utf8(view->root);
        try {
            if (history->wants(root, view->taken)) history->save(make_point(*view->epoch, *view->labels(), root, view->taken, view->backend));
        } catch (const std::exception&) {
            // Out of memory, for example. The next scan tries again.
        }
    }

    // What the job is about to replace: the snapshot at hand, or one that an earlier run saved.
    void remember_previous(const Job& job) const {
        if (!history) return;
        ViewPtr view;
        {
            std::lock_guard<std::mutex> lock(mu);
            view = job.entry->view;
        }
        if (!view) {
            Session saved;
            ScanOptions opts;
            opts.cache_only = true;
            ScanStats stats;
            if (saved.scan({job.entry->root}, opts, stats) != ScanError::Ok) return;
            view = std::make_shared<View>();
            view->root = job.entry->root;
            view->epoch = saved.epoch();
            view->taken = stats.taken_unix;
            view->backend = stats.backend;
        }
        remember(view);
    }

    void run(Job& job) {
        ScanOptions opts;
        opts.use_cache = false;
        opts.cancel = job.stop.get_token();
        auto last_event = Clock::now();   // progress_cb is called under the builder's lock
        opts.progress_cb = [&](std::uint32_t current, std::uint32_t, const char*) {
            if (current > job.progress) job.progress = current;     // each step of a refresh counts from the beginning
            if (on_event && Clock::now() - last_event > std::chrono::milliseconds(250)) {
                last_event = Clock::now();
                notify("progress", job);
            }
        };
        ScanStats stats;
        std::uint32_t changes = 0;
        ScanError err = ScanError::Io;
        std::string problem;
        std::int64_t began = 0;
        try {
            remember_previous(job);
            began = std::time(nullptr);
            err = job.refresh ? job.entry->session.catch_up({job.entry->root}, opts, changes, &stats)
                              : job.entry->session.scan({job.entry->root}, opts, stats);
        } catch (const std::exception& e) {
            problem = e.what();
        }
        const auto disks = mounts();
        {
            std::lock_guard<std::mutex> lock(mu);
            job.elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - job.started).count();
            if (err == ScanError::Ok && problem.empty()) {
                // A refresh that replayed changes leaves it empty: the snapshot was read as before.
                const std::string backend = stats.backend.empty() ? job.entry->view->backend : stats.backend;
                job.result = publish(job.entry, began, backend, disks);
                job.result->cost_ms = job.elapsed_ms;
                job.changed = changes;
                job.state = "done";
            } else {
                job.state = err == ScanError::Cancelled ? "cancelled" : "failed";
                job.error = !problem.empty() ? problem : to_string(err);
            }
        }
        changed.notify_all();
        notify("finished", job);
        remember(job.result);   // set by this thread only
        // Most questions need to know what every file is: worked out now, so that the first one does not wait.
        if (job.result) {
            try {
                (void)job.result->labels();
            } catch (const std::exception&) {
                // Out of memory, for example: the question that needs it says so.
            }
        }
    }

    void notify(const char* event, const Job& job) const {
        if (!on_event) return;
        json message;
        {
            std::lock_guard<std::mutex> lock(mu);
            message = {{"event", event}, {"job", describe(job)}};
        }
        on_event(message);
    }

    json wait_for(const JobPtr& job, const json& args, const Progress& progress) {
        const auto until = Clock::now() + std::chrono::milliseconds(args.at("wait_ms").get<std::int64_t>());
        const auto over = [&] { return job->state != "running" || closing; };
        std::unique_lock<std::mutex> lock(mu);
        while (!changed.wait_until(lock, progress ? std::min(until, Clock::now() + kProgressInterval) : until, over) && Clock::now() < until) {
            lock.unlock();
            const std::uint32_t read = job->progress;
            progress(read, std::to_string(read) + " entries of " + to_utf8(job->entry->root) + " read");
            lock.lock();
        }
        return describe(*job);
    }

    JobPtr job_by_id(const json& args) const {
        std::lock_guard<std::mutex> lock(mu);
        for (const JobPtr& j : jobs) {
            if (j->id == args.at("id").get<std::string>()) return j;
        }
        throw ApiError(404, "unknown_scan", "There is no scan with this id.", "GET /api/v1/scans lists them.");
    }

    // ---- operations ----

    json volumes() {
        json out = json::array();
        for (const Volume& v : drives()) {
            json j = {{"path", v.path}, {"label", v.label}, {"file_system", v.file_system}, {"total", v.total},
                      {"used", v.total - v.free}, {"free", v.free}, {"available", v.available},
                      {"summary", human(v.total - v.free) + " used of " + human(v.total) + ", " + human(v.available) + " available"}};
            // Of another computer: said only of those, so that the answer about local disks stays as short as it was.
            if (v.network) {
                j["network"] = true;
                j["note"] = "A network drive: it has no history of changes, so every refresh reads all of it again.";
            }
            if (!v.ready) {
                j["ready"] = false;
                j["summary"] = "did not answer in time";
                j["note"] = "The server of this network drive did not answer in time. A scan of it may wait for long.";
                j["snapshot"] = nullptr;       // not looked for: that asks the drive
                out.push_back(std::move(j));
                continue;
            }
            ViewPtr view;
            try {
                view = view_for(absolute_path(v.path));
            } catch (const ApiError&) {
                // Not scanned yet: said by the null below.
            }
            j["snapshot"] = view ? view->describe() : json(nullptr);
            out.push_back(std::move(j));
        }
        return {{"volumes", std::move(out)}};
    }

    json scan(const json& args, const Progress& progress) {
        const fs::path root = absolute_path(args.at("path").get<std::string>());
        std::error_code ec;
        if (!fs::is_directory(root, ec)) {
            throw ApiError(404, "not_a_directory", "'" + to_utf8(root) + "' is not a directory that can be read.");
        }
        JobPtr job;
        std::vector<JobPtr> forgotten;
        {
            std::lock_guard<std::mutex> lock(mu);
            const auto it = entries.find(root);
            EntryPtr entry = it != entries.end() ? it->second : std::make_shared<Entry>();
            entry->root = root;
            job = start(root, std::move(entry), false, forgotten);
        }
        return wait_for(job, args, progress);
    }

    json refresh(const json& args, const Progress& progress) {
        const ViewPtr view = view_for(absolute_path(args.at("path").get<std::string>()));
        JobPtr job;
        std::vector<JobPtr> forgotten;
        {
            std::lock_guard<std::mutex> lock(mu);
            const auto it = entries.find(view->root);
            if (it == entries.end()) {
                throw ApiError(409, "superseded", "The snapshot was replaced meanwhile.", "Ask again.");
            }
            job = start(view->root, it->second, true, forgotten);
        }
        return wait_for(job, args, progress);
    }

    json summary(const json& args) {
        const auto [view, node] = node_for(args);
        const FileStoreEpoch& ep = *view->epoch;
        std::vector<NodeId> kids(ep.children(node).begin(), ep.children(node).end());
        const auto size = [&](NodeId n) { return ep.is_dir(n) ? ep.subtree_allocated(n) : ep.allocated(n); };
        std::stable_sort(kids.begin(), kids.end(), [&](NodeId a, NodeId b) { return size(a) > size(b); });
        const auto limit = args.at("limit").get<std::size_t>();
        json children = json::array();
        Rest rest;
        for (std::size_t i = 0; i < kids.size(); ++i) {
            if (i < limit) children.push_back(view->item(kids[i]));
            else rest.add(size(kids[i]), ep.is_dir(kids[i]) ? ep.subtree_logical(kids[i]) : ep.logical(kids[i]));
        }
        json out = view->item(node);
        out["children"] = std::move(children);
        out["other_children"] = rest.to_json();
        out["notes"] = json::array();
        view->note_unreadable(node, out["notes"]);
        note_disks(*view, node, out["notes"]);
        out["snapshot"] = view->describe();
        return out;
    }

    json top(const json& args) {
        const auto [view, node] = node_for(args);
        const FileStoreEpoch& ep = *view->epoch;
        const bool dirs = args.at("kind") == "directories";
        const auto limit = args.at("limit").get<std::size_t>();
        const auto size = [&](NodeId n) { return dirs ? ep.subtree_allocated(n) : ep.allocated(n); };
        const auto more = [&](NodeId a, NodeId b) { return size(a) != size(b) ? size(a) > size(b) : raw(a) < raw(b); };
        std::vector<NodeId> best;   // a heap with the smallest of the best at the front
        std::uint64_t considered = 0;
        std::vector<NodeId> stack{node};
        while (!stack.empty()) {
            const NodeId n = stack.back();
            stack.pop_back();
            const bool is_dir = ep.is_dir(n);
            bool counts = is_dir == dirs && n != node;
            for (NodeId kid : ep.children(n)) {
                if (ep.is_dir(kid)) {
                    stack.push_back(kid);
                    // Not the place itself but the way to it: nearly all is in one directory below.
                    if (ep.subtree_allocated(kid) / 10 >= ep.subtree_allocated(n) / 11) counts = false;
                } else if (!dirs) {
                    stack.push_back(kid);
                }
            }
            if (!counts) continue;
            ++considered;
            if (best.size() < limit) {
                best.push_back(n);
                std::push_heap(best.begin(), best.end(), more);
            } else if (more(n, best.front())) {
                std::pop_heap(best.begin(), best.end(), more);
                best.back() = n;
                std::push_heap(best.begin(), best.end(), more);
            }
        }
        std::sort(best.begin(), best.end(), more);
        json items = json::array();
        for (NodeId n : best) items.push_back(view->marked_item(n));
        return {{"path", view->path_of(node)}, {"items", std::move(items)}, {"considered", considered},
                {"total_allocated", ep.is_dir(node) ? ep.subtree_allocated(node) : ep.allocated(node)},
                {"snapshot", view->describe()}};
    }

    static void note_age(const View& view, json& notes) {
        if (std::time(nullptr) - view.taken > 3600) {
            notes.push_back("What was written after the snapshot was taken is missing. POST /api/v1/refresh brings it up to date.");
        }
    }

    // What the files below a folder (or beside a file) took at the start of a period: from the state of the history that
    // is nearest to it and not after it. A file in it that changed since, or was put anew in its place, counts with what
    // it grew by, not with its whole size.
    struct Earlier {
        std::unordered_map<std::uint32_t, std::uint64_t> sizes;
        std::int64_t taken = 0;
    };
    std::optional<Earlier> sizes_at(const View& view, NodeId node, std::int64_t since) {
        if (!history) return std::nullopt;
        const NodeId top = view.epoch->is_dir(node) ? node : view.epoch->parent(node);
        const fs::path path = utf8_path(view.path_of(top));
        const auto disks = mounts();
        const auto found = history->nearest(path, since, view.taken, [&](const fs::path& root) { return covers(root, path, disks); });
        if (!found || found->first.taken > since || found->first.files.empty()) return std::nullopt;
        const auto& [point, root] = *found;
        const std::string below = history_key(path.lexically_relative(root));
        Earlier out{sizes_before(point, below == "." ? "" : below, *view.epoch, top), point.taken};
        if (out.sizes.empty()) return std::nullopt;
        return out;
    }
    static json compared_json(const ComparedFiles& c) { return {{"files", c.files}, {"allocated", c.whole}, {"grew", c.grew}}; }
    // Into an answer whose `modified` has files that were compared.
    static void tell_compared(json& out, json& notes, const ComparedFiles& c, const std::optional<Earlier>& earlier) {
        if (c.files == 0 || !earlier) return;
        out["compared"] = compared_json(c);
        out["compared_with"] = iso_time(earlier->taken);
        notes.push_back(std::to_string(c.files) + (c.files == 1 ? " file that changed is" : " files that changed are") + " in the state of " +
                        iso_time(earlier->taken) + " of the history: `modified` has what " + (c.files == 1 ? "it" : "they") + " grew by since (" +
                        human(c.grew) + "), not the " + human(c.whole) + " that " + (c.files == 1 ? "it takes" : "they take") + ".");
    }

    // Into an answer about the files of a period, some of which take more on disk than they are long.
    static void tell_beyond_end(json& out, json& notes, const BeyondEnd& b) {
        if (b.files == 0) return;
        const bool one = b.files == 1;
        out["beyond_end"] = {{"files", b.files}, {"bytes", b.bytes}};
        notes.push_back(std::to_string(b.files) + (one ? " of these files takes " : " of these files take ") + human(b.bytes) + " more on disk than " +
                        (one ? "it is" : "they are") + " long: room that the file system holds ahead for a file that grows, or that a program "
                        "reserved. It is in the sizes and in what a file grew by; what is not used is given back later.");
    }

    json growth(const json& args, const Progress& progress) {
        const Span span = span_of(args);
        json notes = json::array();
        auto at = current_node_for(args, span.length(), progress, notes);
        const bool told = !notes.empty();      // that the snapshot is older than it should be
        const fs::path path = absolute_path(args.at("path").get<std::string>());
        const auto limit = args.at("limit").get<std::size_t>();
        const auto disks = mounts();
        const auto before = [&](std::int64_t moment) {
            return history ? history->nearest(path, span.since, moment, [&](const fs::path& root) { return covers(root, path, disks); }) : std::nullopt;
        };
        auto found = before(at.first->taken);
        if (!found && !told && args.at("refresh").get<bool>() && before(std::numeric_limits<std::int64_t>::max())) {
            // The only earlier state is that of this very snapshot, which is fresh enough for the period. What happened since
            // shows once it is brought up to date: an answer "nothing to compare with" would be true and of no use.
            try {
                const std::int64_t earlier = at.first->taken;
                const json job = refresh({{"path", to_utf8(at.first->root)}, {"wait_ms", args.at("wait_ms")}}, progress);
                if (job.at("state").get<std::string>() == "done") {
                    at = node_for(args);
                    // The state before the refresh, which the refresh has kept first. Snapshots are told apart by the
                    // second and the new one may be of the same second: asked for what is before it, nothing would be found.
                    found = before(earlier + 1);
                }
            } catch (const ApiError& e) {
                if (e.code == "no_such_path" || e.code == "not_in_snapshot") throw;
            }
        }
        const ViewPtr& view = at.first;
        const NodeId node = at.second;
        const FileStoreEpoch& ep = *view->epoch;
        if (!ep.is_dir(node)) {
            throw ApiError(400, "not_a_directory", "'" + to_utf8(path) + "' is a file; the history has directories only.", "Ask for the directory it is in.");
        }
        if (!found) {
            throw ApiError(404, "no_history", "There is no earlier state of '" + to_utf8(path) + "' to compare with.",
                           "The server keeps one an hour, starting with the first scan. GET /api/v1/usage/recent tells from the times of "
                           "the files what was written.");
        }
        const auto& [point, root] = *found;
        const std::string below = history_key(path.lexically_relative(root));
        const Growth g = compare(point, below == "." ? "" : below, ep, *view->labels(), node, limit);

        const auto signed_size = [](std::int64_t change) {
            const auto bytes = static_cast<std::uint64_t>(change);
            return change < 0 ? "-" + human(0 - bytes) : "+" + human(bytes);
        };
        // By change, largest first: {grew, other_grew, shrank, other_shrank}.
        const auto put = [&](json& out, const std::vector<SizeChange>& changes) {
            json lists[2] = {json::array(), json::array()};   // grew, shrank
            std::uint64_t count[2] = {0, 0};
            std::int64_t left_out[2] = {0, 0};
            const auto one = [&](const SizeChange& c) {
                const int list = c.change < 0;
                ++count[list];
                if (lists[list].size() >= limit) { left_out[list] += c.change; return; }
                std::string full = to_utf8(view->root);
                constexpr char kSeparator = static_cast<char>(fs::path::preferred_separator);
                if (!c.path.empty() && full.back() != kSeparator) full += kSeparator;
                for (const char ch : c.path) full += ch == '/' ? kSeparator : ch;
                lists[list].push_back({{"path", full}, {"change", c.change}, {"size", signed_size(c.change)}, {"before", c.before}, {"now", c.now}, {"exists", c.exists}});
            };
            for (auto it = changes.begin(); it != changes.end() && it->change >= 0; ++it) one(*it);
            for (auto it = changes.rbegin(); it != changes.rend() && it->change < 0; ++it) one(*it);
            const char* const names[2][2] = {{"grew", "other_grew"}, {"shrank", "other_shrank"}};
            for (const int list : {0, 1}) {
                out[names[list][1]] = {{"count", count[list] - lists[list].size()}, {"change", left_out[list]}};
                out[names[list][0]] = std::move(lists[list]);
            }
        };

        if (point.taken > span.since) {
            notes.push_back("The history of this path starts at " + iso_time(point.taken) + ", later than the period asked for.");
        }
        if (point.backend != view->backend && point.backend != "cache" && view->backend != "cache") {
            notes.push_back("The two states were read in different ways (" + point.backend + ", " + view->backend +
                            "), which may see different directories; part of the change can come from that.");
        }
        if (point.smallest_file == 0) notes.push_back("That state has no single files, so `files` is empty.");
        if (!told) note_age(*view, notes);
        view->note_unreadable(node, notes);
        const auto change = static_cast<std::int64_t>(g.now - g.before);
        json out = {{"path", view->path_of(node)}, {"from", iso_time(point.taken)}, {"to", iso_time(view->taken)},
                    {"before", g.before}, {"now", g.now}, {"change", change}, {"size", signed_size(change)}};
        if (path == root && path == view->root) {
            std::map<std::string, std::pair<std::uint64_t, std::uint64_t>> sizes;
            for (const auto& [id, size] : point.categories) sizes[id].first = size;
            for (const UsageCategory& c : usage_by_category(ep, *view->labels(), node, 0)) sizes[info(c.category).id].second = c.sum.allocated;
            json categories = json::array();
            for (const auto& [id, size] : sizes) {
                const auto by = static_cast<std::int64_t>(size.second - size.first);
                if (by != 0) categories.push_back({{"category", id}, {"change", by}, {"size", signed_size(by)}, {"before", size.first}, {"now", size.second}});
            }
            std::stable_sort(categories.begin(), categories.end(), [](const json& a, const json& b) {
                return a["change"].get<std::int64_t>() > b["change"].get<std::int64_t>();
            });
            out["categories"] = std::move(categories);
        }
        put(out, g.places);
        json files = {{"smallest", point.smallest_file}};
        put(files, compare_files(point, below == "." ? "" : below, ep, node));
        out["files"] = std::move(files);
        out["smallest"] = point.smallest;
        out["notes"] = std::move(notes);
        out["snapshot"] = view->describe();
        return out;
    }

    // The largest; a system has hundreds of small ones.
    static void put_applications(json& j, const std::vector<UsageApp>& apps) {
        constexpr std::size_t kMost = 20;
        j["applications"] = json::array();
        UsageSum rest;
        for (std::size_t i = 0; i < apps.size(); ++i) {
            const UsageApp& a = apps[i];
            if (i < kMost) j["applications"].push_back(sum_json(a.sum, {{"application", info(a.app).id}, {"label", info(a.app).label}}));
            else rest.add(a.sum);
        }
        j["other_applications"] = {{"count", apps.size() - std::min(apps.size(), kMost)}, {"allocated", rest.allocated}, {"logical", rest.logical}};
    }

    // ---- the period of a question ----

    // From `period`, `since` or `days`, of which one may be given; the last 7 days if none is.
    struct Span {
        std::int64_t since = 0, now = 0;
        std::int64_t length() const { return now - since; }
    };
    static Span span_of(const json& args) {
        const int given = int(args.contains("period")) + int(args.contains("since")) + int(args.contains("days"));
        if (given > 1) throw ApiError(400, "invalid_argument", "Give one of `period`, `since` and `days`, not several.");
        Span span;
        span.now = std::time(nullptr);
        span.since = span.now - 7 * 86400;
        if (args.contains("days")) {
            span.since = span.now - args.at("days").get<std::int64_t>() * 86400;
        } else if (args.contains("period")) {
            const auto text = args.at("period").get<std::string>();
            const auto seconds = parse_period(text);
            // A hundred years, as `days` allows; a second at least, or the period would be empty.
            if (!seconds || *seconds < 1 || *seconds > 36500.0 * 86400) {
                throw ApiError(400, "invalid_argument", "The period '" + text + "' is not understood.",
                               "A number and a unit: 90m, 6h, 3d, 2w, 6mo, 1y. A number alone is days.");
            }
            span.since = span.now - static_cast<std::int64_t>(*seconds);
        } else if (args.contains("since")) {
            const auto text = args.at("since").get<std::string>();
            const auto moment = parse_time(text);
            if (!moment) {
                throw ApiError(400, "invalid_argument", "The moment '" + text + "' is not understood.",
                               "Write 2026-12-24 (midnight here), 2026-12-24T09:30 (the time here) or 2026-12-24T09:30:00Z (UTC).");
            }
            if (*moment >= span.now) throw ApiError(400, "invalid_argument", "'" + text + "' is not in the past.", "It is " + iso_time(span.now) + " now.");
            span.since = *moment;
        }
        return span;
    }

    // The snapshot that answers a question about a period, brought up to date first if it is too old for it
    // (fresh_enough()). A note tells when that was not possible.
    std::pair<ViewPtr, NodeId> current_node_for(const json& args, std::int64_t period, const Progress& progress, json& notes) {
        auto found = node_for(args);
        const std::int64_t age = std::time(nullptr) - found.first->taken;
        if (!args.at("refresh").get<bool>() || age <= fresh_enough(period, found.first->cost_ms)) return found;
        std::string problem;
        try {
            const json job = refresh({{"path", to_utf8(found.first->root)}, {"wait_ms", args.at("wait_ms")}}, progress);
            const auto state = job.at("state").get<std::string>();
            if (state == "done") return node_for(args);
            problem = state == "running" ? "that takes longer than wait_ms; GET /api/v1/scans/" + job.at("id").get<std::string>() + "?wait_ms=20000, then ask again"
                                         : state + (job.contains("error") ? ": " + job.at("error").get<std::string>() : std::string());
        } catch (const ApiError& e) {
            if (e.code == "no_such_path" || e.code == "not_in_snapshot") throw;      // it went away meanwhile
            problem = e.what();
        }
        notes.push_back("The snapshot could not be brought up to date (" + problem + "), so what was written after " +
                        iso_time(found.first->taken) + " is missing.");
        return found;
    }

    static void note_old(const View& view, const Span& span, json& notes) {
        if (!notes.empty()) return;          // it says more already
        if (view.taken < span.since) notes.push_back("The snapshot is older than the period, so nothing in it can be recent. POST /api/v1/refresh first.");
        else note_age(view, notes);
    }

    json recent(const json& args, const Progress& progress) {
        const Span span = span_of(args);
        json notes = json::array();
        const auto [view, node] = current_node_for(args, span.length(), progress, notes);
        const FileStoreEpoch& ep = *view->epoch;
        const std::int64_t since = span.since;
        const auto earlier = sizes_at(*view, node, since);
        const RecentUsage usage = recent_usage(ep, *view->labels(), node, since, args.at("limit").get<std::size_t>(), earlier ? &earlier->sizes : nullptr);
        const auto group = [&](const RecentGroup& g) {
            json j = sum_json(g.sum);
            j["categories"] = json::array();
            for (const RecentCategory& c : g.categories) {
                j["categories"].push_back(sum_json(c.sum, {{"category", info(c.category).id}, {"label", info(c.category).label}}));
            }
            put_applications(j, g.apps);
            j["places"] = json::array();
            UsageSum listed;
            for (const RecentPlace& p : g.places) {
                j["places"].push_back(sum_json(p.sum, {{"path", view->path_of(p.dir)}}));
                listed.add(p.sum);
            }
            j["other_places"] = {{"count", g.place_count - g.places.size()}, {"allocated", g.sum.allocated - listed.allocated},
                                 {"logical", g.sum.logical - listed.logical}};
            return j;
        };
        note_old(*view, span, notes);
        view->note_unreadable(node, notes);
        note_disks(*view, node, notes);
        if (usage.undated.files > 0) {
            notes.push_back("For " + std::to_string(usage.undated.files) + " files (" + human(usage.undated.allocated) +
                            ") it is not known when they appeared; they count as modified if they changed in the period.");
        }
        json out = {{"path", view->path_of(node)}, {"since", iso_time(since)}, {"added", group(usage.added)}, {"modified", group(usage.modified)},
                    {"undated", sum_json(usage.undated)}};
        tell_compared(out, notes, usage.compared, earlier);
        tell_beyond_end(out, notes, usage.beyond_end);
        out["notes"] = std::move(notes);
        out["snapshot"] = view->describe();
        return out;
    }

    // The length of one entry of `intervals`: some dozens of them at most, whatever the period.
    static std::int64_t interval_of(std::int64_t period) {
        if (period <= 2 * 3600) return 300;
        if (period <= 12 * 3600) return 900;
        if (period <= 2 * 86400) return 3600;
        if (period <= 62 * 86400) return 86400;
        if (period <= 420 * 86400) return 7 * 86400;
        return 30 * 86400;
    }

    json spent(const json& args, const Progress& progress) {
        const Span span = span_of(args);
        SpentQuery q;
        q.since = span.since;
        q.until = span.now;
        q.day = interval_of(span.length());
        std::optional<std::int64_t> until;
        if (args.contains("until")) {
            const auto text = args.at("until").get<std::string>();
            until = parse_time(text);
            if (!until || !args.contains("since") || *until <= span.since) {
                throw ApiError(400, "invalid_argument", "`until` must be a moment after `since`, which has to be given with it.",
                               "For example since=2026-12-24T09:00 and until=2026-12-24T10:00.");
            }
            // One interval, the first: what appeared between the two moments.
            q.day = *until - span.since;
            q.only_day = 0;
        }
        const auto known = [](const char* what, std::string list) {
            return ApiError(400, "invalid_argument", std::string("Unknown ") + what + ".", "Known: " + list + ".");
        };
        if (args.contains("category")) {
            q.category = category_by_name(args.at("category").get<std::string>());
            if (!q.category) {
                std::string list;
                for (std::size_t i = 0; i < kCategoryCount; ++i) list += std::string(i ? ", " : "") + info(static_cast<Category>(i)).id;
                throw known("category", list);
            }
        }
        if (args.contains("application")) {
            const auto name = args.at("application").get<std::string>();
            q.app = name == "none" ? AppId::None : app_by_name(name);
            if (!q.app) throw known("application", "the `application` of an entry of `applications`, or none for files of no known program");
        }
        json notes = json::array();
        const auto [view, node] = current_node_for(args, span.length(), progress, notes);
        const FileStoreEpoch& ep = *view->epoch;
        if (!ep.is_dir(node)) {
            throw ApiError(400, "not_a_directory", "'" + view->path_of(node) + "' is a file.", "Ask for the directory it is in.");
        }
        const auto limit = args.at("limit").get<std::size_t>();
        q.top = node;
        q.max_files = limit;
        q.max_heaps = std::min(q.max_heaps, limit);
        const Labels& labels = *view->labels();
        const auto earlier = sizes_at(*view, node, span.since);
        if (earlier) q.before = &earlier->sizes;
        const Spent found = wtng::spent(ep, labels, q);

        const auto both = [](const SpentSum& sum, json more = json::object()) {
            more["added"] = sum_json(sum.added);
            more["modified"] = sum_json(sum.modified);
            return more;
        };
        // An entry of a list: a sum of no files is left out, as most entries have only one of the two.
        const auto part = [](const SpentSum& sum, json more = json::object()) {
            if (sum.added.files > 0) more["added"] = sum_json(sum.added);
            if (sum.modified.files > 0) more["modified"] = sum_json(sum.modified);
            return more;
        };
        const auto all_of = [](const SpentSum& sum) { return sum.added.allocated + sum.modified.allocated; };
        const auto add = [](SpentSum& to, const SpentSum& sum) { to.added.add(sum.added); to.modified.add(sum.modified); };
        json out = both(found.sum, {{"path", view->path_of(node)}, {"since", iso_time(span.since)}, {"until", iso_time(until.value_or(span.now))}});

        json intervals = json::array();
        if (!until) {
            for (std::size_t i = 0; i < found.days.size(); ++i) {
                if (found.days[i].files > 0) intervals.push_back(sum_json(found.days[i], {{"from", iso_time(span.since + static_cast<std::int64_t>(i) * q.day)}}));
            }
        }
        out["intervals"] = {{"seconds", until ? *until - span.since : q.day}, {"added", std::move(intervals)}};

        out["categories"] = json::array();
        for (const SpentCategory& c : found.categories) {
            out["categories"].push_back(part(c.sum, {{"category", info(c.category).id}, {"label", info(c.category).label}}));
        }
        out["applications"] = json::array();
        SpentSum small = found.small_apps_sum;
        std::size_t small_count = found.small_apps;
        for (const SpentApp& a : found.apps) {
            const bool nobody = a.app == AppId::None;
            // The files of no known program are always told, however many programs there are.
            if (out["applications"].size() < limit || nobody) {
                out["applications"].push_back(part(a.sum, {{"application", nobody ? "none" : info(a.app).id},
                                                           {"label", nobody ? "No known program" : info(a.app).label}}));
            } else {
                add(small, a.sum);
                ++small_count;
            }
        }
        out["other_applications"] = part(small, {{"count", small_count}});

        out["big_folders"] = json::array();
        for (const SpentHeap& h : found.heaps) {
            json j = part(h.sum, {{"path", view->path_of(h.dir)}, {"category", info(h.main).id},
                                  {"mixed", h.main_bytes < all_of(h.sum) - all_of(h.sum) / 20}});
            if (h.last > 0) j["last"] = iso_time(h.last);
            out["big_folders"].push_back(std::move(j));
        }
        out["folders"] = json::array();
        SpentSum other_folders;
        std::size_t other_folder_count = 0;
        for (const SpentFolder& f : found.folders) {
            if (out["folders"].size() < limit) {
                out["folders"].push_back(part(f.sum, {{"path", view->path_of(f.dir)}, {"category", info(f.main).id}}));
            } else {
                add(other_folders, f.sum);
                ++other_folder_count;
            }
        }
        out["other_folders"] = part(other_folders, {{"count", other_folder_count}});

        out["files"] = json::array();
        std::uint64_t listed = 0;
        for (const SpentFile& f : found.files) {
            json j = view->marked_item(f.file);
            const Label& label = labels[raw(f.file)];
            j["change"] = f.added ? "added" : "modified";
            if (f.compared) j["grew"] = f.counted;
            j["category"] = info(label.category).id;
            j["application"] = label.app == AppId::None ? "none" : info(label.app).id;
            listed += f.counted;
            out["files"].push_back(std::move(j));
        }
        const std::uint64_t all = all_of(found.sum);
        out["other_files"] = {{"count", found.file_count - found.files.size()}, {"allocated", all > listed ? all - listed : 0}};
        tell_compared(out, notes, found.sum.compared, earlier);
        tell_beyond_end(out, notes, found.beyond_end);

        note_old(*view, span, notes);
        view->note_unreadable(node, notes);
        note_disks(*view, node, notes);
        if (until) notes.push_back("With `until` only what appeared between the two moments is told: when a file that was there before changed is known only as its last change.");
        out["notes"] = std::move(notes);
        out["snapshot"] = view->describe();
        return out;
    }

    json categories(const json& args) {
        const auto [view, node] = node_for(args);
        const FileStoreEpoch& ep = *view->epoch;
        const auto total = ep.is_dir(node) ? ep.subtree_allocated(node) : ep.allocated(node);
        json out = json::array();
        for (const UsageCategory& c : usage_by_category(ep, *view->labels(), node, args.at("limit").get<std::size_t>())) {
            json j = sum_json(c.sum, {{"category", info(c.category).id}, {"label", info(c.category).label}});
            j["percent"] = total ? std::round(1000.0 * static_cast<double>(c.sum.allocated) / static_cast<double>(total)) / 10 : 0.0;
            put_applications(j, c.apps);
            j["places"] = json::array();
            UsageSum listed;
            for (const UsagePlace& p : c.places) {
                j["places"].push_back(sum_json(p.sum, {{"path", view->path_of(p.node)},
                              {"rule", p.by_rule ? reason(ep, ep.is_dir(p.node) ? p.node : ep.parent(p.node)) : c.category == Category::Other ? "none" : "file names"}}));
                listed.add(p.sum);
            }
            j["other_places"] = {{"count", c.place_count - c.places.size()}, {"allocated", c.sum.allocated - listed.allocated},
                                 {"logical", c.sum.logical - listed.logical}};
            out.push_back(std::move(j));
        }
        json notes = json::array();
        view->note_unreadable(node, notes);
        note_disks(*view, node, notes);
        return {{"path", view->path_of(node)}, {"allocated", total},
                {"logical", ep.is_dir(node) ? ep.subtree_logical(node) : ep.logical(node)}, {"size", human(total)},
                {"categories", std::move(out)}, {"notes", std::move(notes)}, {"snapshot", view->describe()}};
    }

    // The files below a path in groups, each with the query that lists its files.
    json insights_of(const json& args) {
        const auto [view, node] = node_for(args);
        const FileStoreEpoch& ep = *view->epoch;
        const Insights found = insights(ep, *view->labels(), node, std::time(nullptr), args.at("limit").get<std::size_t>());
        const auto rows = [](const std::vector<CategoryStat>& stats) {
            json out = json::array();
            for (const CategoryStat& c : stats) {
                out.push_back({{"label", c.label}, {"allocated", c.allocated}, {"logical", c.bytes}, {"files", c.files}, {"size", human(c.allocated)},
                               {"query", c.query}});
            }
            return out;
        };
        json notes = json::array();
        view->note_unreadable(node, notes);
        note_disks(*view, node, notes);
        note_age(*view, notes);
        const bool dir = ep.is_dir(node);
        return {{"path", view->path_of(node)}, {"allocated", dir ? ep.subtree_allocated(node) : ep.allocated(node)},
                {"logical", dir ? ep.subtree_logical(node) : ep.logical(node)}, {"files", dir ? ep.subtree_files(node) : 1},
                {"by_age", rows(found.ages)}, {"by_size", rows(found.sizes)}, {"by_category", rows(found.kinds)}, {"by_extension", rows(found.extensions)},
                {"notes", std::move(notes)}, {"snapshot", view->describe()}};
    }

    // The folders that the scan could not list, and why the system refuses them now.
    json unreadable(const json& args) {
        const auto [view, node] = node_for(args);
        const std::vector<NodeId> closed = view->unreadable_below(node);
        const auto limit = args.at("limit").get<std::size_t>();
        json list = json::array();
        bool guarded = false, open_now = false;
        for (std::size_t i = 0; i < std::min(closed.size(), limit); ++i) {
            const std::string path = view->path_of(closed[i]);
            json j = {{"path", path}};
            const std::error_code ec = View::refusal(path);
            if (!ec) {
                j["reason"] = "readable now";
                open_now = true;
            } else {
                j["reason"] = ec.message();
                guarded = guarded || ec == std::errc::operation_not_permitted;
            }
            list.push_back(std::move(j));
        }
        json notes = json::array();
        if (!closed.empty()) notes.push_back("What is in these directories is in no sum of any answer: the disk may hold more than the answers add up to.");
        if (open_now) notes.push_back("Some can be read now: POST /api/v1/scans with the path counts what is in them.");
#if defined(__APPLE__)
        if (guarded) {
            notes.push_back("macOS guards these folders: the server has the rights of the program that started it. Give that program Full Disk Access "
                            "(System Settings, Privacy & Security), start it again and scan again.");
        }
#else
        (void)guarded;
#endif
        return {{"path", view->path_of(node)}, {"count", closed.size()}, {"directories", std::move(list)},
                {"other", closed.size() - std::min(closed.size(), limit)}, {"notes", std::move(notes)}, {"snapshot", view->describe()}};
    }

    // What one file or folder is, whose it is and what changed in it.
    json about_of(const json& args, const Progress& progress) {
        const Span span = span_of(args);
        json notes = json::array();
        const auto [view, node] = current_node_for(args, span.length(), progress, notes);
        const FileStoreEpoch& ep = *view->epoch;
        const Labels& labels = *view->labels();
        SpentQuery q;
        q.since = span.since;
        q.until = span.now;
        q.day = std::max<std::int64_t>(1, span.length());
        const auto earlier = sizes_at(*view, node, span.since);
        if (earlier) q.before = &earlier->sizes;
        const About a = about(ep, labels, view->kinds()[raw(node)], node, q);

        // An entry of a list: a sum of no files is left out, as most entries have only one of the two.
        const auto part = [](const SpentSum& sum, json more = json::object()) {
            if (sum.added.files > 0) more["added"] = sum_json(sum.added);
            if (sum.modified.files > 0) more["modified"] = sum_json(sum.modified);
            return more;
        };
        json out = view->marked_item(node);
        const bool mixed = a.is_dir && !a.of_one_kind;
        // A folder that no rule claims holds a mix: it has no kind of its own, only what most of it is.
        const Category kind = mixed ? a.most.kind : a.label.category;
        out["category"] = info(kind).id;
        out["label"] = info(kind).label;
        out["percent"] = mixed ? a.most.percent : 100;
        out["meaning"] = std::string(meaning(kind));
        out["application"] = a.label.app == AppId::None ? "none" : info(a.label.app).id;
        if (a.label.app != AppId::None) out["application_label"] = info(a.label.app).label;
        if (a.is_dir) {
            if (const std::string why = reason(ep, node); !why.empty()) out["rule"] = why;
        }
        out["unreadable"] = a.unreadable;
        json in = {{"since", iso_time(span.since)}};
        if (!a.is_dir) {
            in["change"] = a.change == About::Change::New ? "added" : a.change == About::Change::Written ? "modified" : "none";
            if (a.grew && earlier) {
                in["grew"] = *a.grew;
                in["compared_with"] = iso_time(earlier->taken);
            }
        } else {
            in["change"] = a.sum.added.files + a.sum.modified.files > 0 ? "changed" : "none";
            in["added"] = sum_json(a.sum.added);
            in["modified"] = sum_json(a.sum.modified);
            if (a.sum.compared.files > 0 && earlier) {
                in["compared"] = compared_json(a.sum.compared);
                in["compared_with"] = iso_time(earlier->taken);
            }
            tell_beyond_end(in, notes, a.beyond_end_inside);
            in["categories"] = json::array();
            for (const SpentCategory& c : a.kinds) in["categories"].push_back(part(c.sum, {{"category", info(c.category).id}, {"label", info(c.category).label}}));
            in["applications"] = json::array();
            for (const SpentApp& p : a.programs) in["applications"].push_back(part(p.sum, {{"application", info(p.app).id}, {"label", info(p.app).label}}));
            in["where"] = json::array();
            for (const SpentFolder& f : a.inside) in["where"].push_back(part(f.sum, {{"path", view->path_of(f.dir)}, {"category", info(f.main).id}}));
        }
        out["period"] = std::move(in);
        note_old(*view, span, notes);
        if (a.beyond_end > 0) {
            notes.push_back("It takes " + human(a.beyond_end) + " more on disk than it is long: room that the file system holds ahead for a file "
                            "that grows, or that a program reserved. What is not used is given back later.");
        }
        if (a.unreadable) {
            notes.push_back(std::string("It could not be read: what is in it is not counted.") +
                            (View::guarded(view->path_of(node)) ? " " + View::full_disk_access(true) : ""));
        }
        else view->note_unreadable(node, notes);
        note_disks(*view, node, notes);
        out["notes"] = std::move(notes);
        out["snapshot"] = view->describe();
        return out;
    }

    json disk(const json& args) {
        const auto [view, node] = node_for(args);
        const FileStoreEpoch& ep = *view->epoch;
        const std::string root = view->path_of(ep.root());
        const auto space = disk_space(utf8_path(root));
        if (!space) throw ApiError(404, "no_such_disk", "The system does not tell about the disk of '" + root + "'. Is it still there?");
        const std::uint64_t files = ep.subtree_allocated(ep.root()), unseen = space->unseen(files);
        json swap = json::array(), notes = json::array();
        for (const SwapFile& f : space->swap) swap.push_back({{"path", f.path}, {"allocated", f.bytes}, {"among_files", f.listed}});
        const std::uint64_t outside = space->swap_bytes(false), memory = outside + space->swap_bytes(true);
        if (outside > 0) {
            notes.push_back(human(outside) + " of swap is on this disk but on no path that was scanned. It shrinks when programs that use much "
                            "memory end, at the latest after a restart.");
        }
        if (!space->whole) notes.push_back("Only a folder of this disk was scanned, so `unseen` is not known. Scan the whole disk for that.");
        // What the system names of it. The sizes it tells are taken from `unseen`; the rest stays a number.
        json hidden = json::array();
        std::uint64_t named = 0;
        if (space->whole) {
            for (const Hidden& h : hidden_on_disk(utf8_path(root), view->backend.starts_with("ntfs-mft"))) {
                json one = {{"what", id_of(h.what)}, {"allocated", h.bytes}, {"among_files", h.among_files}, {"text", in_words(h)}};
                if (!h.name.empty()) one["name"] = h.name;
                if (h.count) one["count"] = h.count;
                hidden.push_back(std::move(one));
                if (!h.among_files) named += h.bytes;
            }
        }
        named = std::min(named, unseen);
        if (unseen > space->total / 100) {
            notes.push_back(human(unseen) + " is used by nothing that was scanned" +
                            (named > 0 ? ": `hidden` names " + human(named) + " of it. The rest, " + human(unseen - named) + ", is" : ":") +
                            " directories that could not be read (getUnreadable), file system snapshots, or the file system itself.");
        }
        note_age(*view, notes);
        return {{"path", root}, {"total", space->total}, {"free", space->free}, {"files", files}, {"swap", memory}, {"unseen", unseen},
                {"unseen_named", named}, {"hidden", std::move(hidden)}, {"swap_files", std::move(swap)},
                {"summary", human(space->free) + " free of " + human(space->total) + ", files " + human(files) + ", swap " + human(memory) +
                            ", not seen " + (space->whole ? human(unseen) : std::string("unknown"))},
                {"notes", std::move(notes)}, {"snapshot", view->describe()}};
    }

    // What the rules of classify.hpp do not name: a measurement of them, and the places an agent may want to look at.
    json unnamed(const json& args) {
        const auto [view, node] = node_for(args);
        if (!view->epoch->is_dir(node)) throw ApiError(400, "not_a_directory", "'" + view->path_of(node) + "' is a file.", "Ask for the directory it is in.");
        const Span span = span_of(args);
        const Coverage c = coverage(*view->epoch, *view->labels(), span.since, args.at("limit").get<std::size_t>(), 100, node);
        const auto sum = [](const CoverageSum& s) {
            const auto percent = [&](std::uint64_t part) { return s.bytes ? std::round(1000.0 * static_cast<double>(part) / static_cast<double>(s.bytes)) / 10.0 : 0.0; };
            return json{{"allocated", s.bytes}, {"no_program", s.no_program}, {"no_program_percent", percent(s.no_program)},
                        {"other_kind", s.other}, {"other_kind_percent", percent(s.other)}, {"neither", s.neither}};
        };
        const auto places = [&](const std::vector<CoveragePlace>& list) {
            json out = json::array();
            for (const CoveragePlace& p : list) out.push_back({{"path", view->path_of(p.dir)}, {"allocated", p.bytes}, {"size", human(p.bytes)}});
            return out;
        };
        json notes = json::array(), endings = json::array();
        for (const auto& [ending, bytes] : c.other_endings) endings.push_back({{"ending", ending}, {"allocated", bytes}, {"size", human(bytes)}});
        note_age(*view, notes);
        return {{"path", view->path_of(node)}, {"from", iso_time(span.since)}, {"all", sum(c.all)}, {"changed", sum(c.recent)},
                {"no_program", places(c.no_program)}, {"other_kind", places(c.other)}, {"other_kind_endings", std::move(endings)},
                {"notes", std::move(notes)}, {"snapshot", view->describe()}};
    }

    json trash(const json& args) {
        const auto [view, node] = node_for(args);
        json bins = json::array(), notes = json::array();
        UsageSum total;
        bool complete = true;
        for (const TrashBin& b : trash_bins(*view->epoch, *view->labels())) {
            if (!view->below(b.dir, node)) continue;
            bins.push_back(sum_json(b.sum, {{"path", view->path_of(b.dir)}, {"complete", b.complete}}));
            total.add(b.sum);
            complete = complete && b.complete;
        }
        if (!complete) {
            notes.push_back("A part of the trash could not be read, so it may hold more. On macOS the program needs Full Disk Access; "
                            "the trash of other users needs more rights.");
        }
        note_age(*view, notes);
        return {{"path", view->path_of(node)}, {"total", sum_json(total)}, {"complete", complete}, {"bins", std::move(bins)},
                {"notes", std::move(notes)}, {"snapshot", view->describe()}};
    }

    // The search itself takes an unknown name for one that matches nothing. An agent would
    // believe that there is no such data.
    // Takes the terms `from:github.com` out of a query: they are about marks on the files, which no snapshot has.
    static std::vector<std::string> take_origins(std::string& query) {
        std::vector<std::string> wanted;
        std::string others;
        for (const std::string_view word : query_words(query)) {
            const std::string term(word);
            if (!term.starts_with("from:")) { others += (others.empty() ? "" : " ") + term; continue; }
            if (term.size() == 5) {
                throw ApiError(400, "invalid_argument", "`from:` needs a part of an address.", "from:github.com, or from:* for every downloaded file.");
            }
            wanted.push_back(term.substr(5));
        }
        if (!wanted.empty()) query = others.empty() ? "*" : others;
        return wanted;
    }

    static void check_labels(std::string_view query) {
        for (const std::string_view term : query_words(query)) {
            // The paths there are those of a snapshot, which an agent never sees: it would find nothing and believe that.
            if (term.starts_with("in:")) {
                throw ApiError(400, "invalid_argument", "`in:` is a word of the windows.", "Give the folder as `path`.");
            }
            const std::string_view name = term.substr(std::min<std::size_t>(term.size(), 4));
            // `added<6x` would be searched as a part of a name, and find nothing.
            for (const std::string_view word : {"added", "age"}) {
                if (!term.starts_with(word)) continue;
                std::string_view value = term.substr(word.size());
                if (value.empty() || std::string_view("<>=").find(value.front()) == std::string_view::npos) continue;
                value.remove_prefix(value.starts_with("<=") || value.starts_with(">=") ? 2 : 1);
                if (!parse_period(value)) {
                    throw ApiError(400, "invalid_argument", "The period in '" + std::string(term) + "' is not understood.",
                                   "A number and a unit: added<90m, age>6h, added<3d, age>2w, age>1y. A number alone is days.");
                }
            }
            std::string known;
            if (term.starts_with("cat:") && !category_by_name(name)) {
                for (std::size_t i = 0; i < kCategoryCount; ++i) known += std::string(i ? ", " : "") + info(static_cast<Category>(i)).id;
            } else if (term.starts_with("app:") && !app_by_name(name)) {
                for (std::size_t i = 1; i < apps().size(); ++i) known += std::string(i > 1 ? ", " : "") + apps()[i].id;
            }
            if (!known.empty()) throw ApiError(400, "invalid_argument", "Unknown name in '" + std::string(term) + "'.", "Known: " + known + ".");
        }
    }

    json files(const json& args, const Progress& progress) {
        const auto query = args.at("query").get<std::string>();
        if (query.find_first_not_of(" \t") == std::string::npos) {
            throw ApiError(400, "invalid_argument", "The query is empty.", "For the largest files use GET /api/v1/top.");
        }
        std::string terms = query;
        const auto origins = take_origins(terms);
        check_labels(terms);
        // A query about the last hours is a question about a period, like getRecent: a snapshot that is too old for it
        // is brought up to date first.
        json notes = json::array();
        const auto period = search_period(terms);
        const auto [view, node] = period ? current_node_for(args, *period, progress, notes) : node_for(args);
        if (period) {
            Span span;
            span.now = std::time(nullptr);
            span.since = span.now - *period;
            note_old(*view, span, notes);
        }
        const FileStoreEpoch& ep = *view->epoch;
        std::vector<NodeId> found;
        {
            std::lock_guard<std::mutex> lock(view->search_mu);
            if (!view->model) view->model = std::make_unique<ViewModel>(view->epoch, view->labels());
            std::uint32_t count = view->model->search(terms, 0);
            const FlatRow* rows = view->model->search_get_rows(0, count, count);
            for (std::uint32_t i = 0; i < count; ++i) {
                if (node == ep.root() || view->below(rows[i].node, node)) found.push_back(rows[i].node);
            }
            view->model->search_clear();
        }
        const auto larger = [&](NodeId a, NodeId b) {
            return ep.allocated(a) != ep.allocated(b) ? ep.allocated(a) > ep.allocated(b) : raw(a) < raw(b);
        };
        if (!origins.empty()) {
            // Largest first: if the time is over before all were asked, what is missing is small.
            std::sort(found.begin(), found.end(), larger);
            const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(args.at("wait_ms").get<std::int64_t>());
            for (const std::string& wanted : origins) {
                const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now());
                const Downloaded marked = find_downloaded(found.size(), [&](std::size_t i) {
                    // Not for files that are only in the cloud, which it might fetch.
                    return has(ep.flags(found[i]), NodeFlags::Placeholder) ? fs::path() : utf8_path(view->path_of(found[i]));
                }, wanted, left);
                if (marked.examined < found.size()) {
                    notes.push_back("Only " + std::to_string(marked.examined) + " of " + std::to_string(found.size()) + " files were asked where they came from, "
                                    "the largest first: the time was over. Add a term (>1m, *.zip, a folder in `path`) or a larger wait_ms.");
                }
                std::vector<NodeId> kept;
                for (const std::size_t i : marked.files) kept.push_back(found[i]);
                found = std::move(kept);
            }
        }
        const auto limit = std::min(found.size(), args.at("limit").get<std::size_t>());
        std::partial_sort(found.begin(), found.begin() + static_cast<std::ptrdiff_t>(limit), found.end(), larger);
        json items = json::array();
        Rest all, rest;
        for (std::size_t i = 0; i < found.size(); ++i) {
            const std::uint64_t a = ep.allocated(found[i]), l = ep.logical(found[i]);
            all.add(a, l);
            if (i < limit) items.push_back(view->marked_item(found[i]));
            else rest.add(a, l);
        }
        json out = {{"path", view->path_of(node)}, {"query", query}, {"matches", all.to_json()}, {"size", human(all.allocated)},
                    {"items", std::move(items)}, {"other_matches", rest.to_json()}, {"snapshot", view->describe()}};
        if (!notes.empty()) out["notes"] = std::move(notes);
        return out;
    }
};

Service::Service(EventSink on_event, MountPoints mounts, const fs::path& history, Drives drives) : impl_(std::make_unique<Impl>()) {
    impl_->drives = drives ? std::move(drives) : Drives(list_volumes);
    if (!history.empty()) impl_->history.emplace(history);
    impl_->on_event = std::move(on_event);
    impl_->storage_mounts = mounts ? mounts : MountPoints(server::storage_mounts);
    impl_->mount_points = mounts ? std::move(mounts) : server::mount_points;
}

Service::~Service() {
    shut_down();
    std::list<JobPtr> jobs;
    {
        std::lock_guard<std::mutex> lock(impl_->mu);
        jobs.swap(impl_->jobs);
    }
    jobs.clear();   // joins, without the lock the threads still need
}

std::size_t Service::labelled() const { return impl_->labelled->load(); }

bool Service::busy() const {
    std::lock_guard<std::mutex> lock(impl_->mu);
    return std::any_of(impl_->jobs.begin(), impl_->jobs.end(), [](const JobPtr& j) { return j->state == "running"; });
}

void Service::shut_down() {
    std::lock_guard<std::mutex> lock(impl_->mu);
    impl_->closing = true;
    for (const JobPtr& j : impl_->jobs) j->stop.request_stop();
    impl_->changed.notify_all();
}

void Service::register_operations(Registry& r) {
    Impl* s = impl_.get();
    const Param path{.name = "path", .description = "An absolute path on this machine; ~ is the home directory.", .required = true, .example = "~"};
    const auto limit = [](std::int64_t fallback) {
        return Param{.name = "limit", .type = ParamType::Integer, .description = "How many entries to list.",
                     .fallback = fallback, .min = 1, .max = 500};
    };
    const auto wait = [](std::int64_t fallback) {
        return Param{.name = "wait_ms", .type = ParamType::Integer,
                     .description = "Answer when the work is done, or after this many milliseconds with state=running.",
                     .fallback = fallback, .min = 0, .max = 60000};
    };
    // The period of a question, and a snapshot that is fresh enough for it.
    const auto days = [](std::int64_t least) {
        return Param{.name = "days", .type = ParamType::Integer, .description = "The length of the period in days, up to now: 1 is the last 24 hours. "
                     "7 if neither this nor `period` nor `since` is given.", .min = least, .max = 36500, .example = 7};
    };
    const Param period{.name = "period", .description = "The length of the period up to now, in any unit: 90m, 6h, 3d, 2w, 6mo, 1y. Instead of `days`.",
                       .example = "6h"};
    const Param since{.name = "since", .description = "The moment the period begins, instead of its length: 2026-12-24 (midnight here), "
                      "2026-12-24T09:30 (the time here) or 2026-12-24T09:30:00Z (UTC)."};
    const Param fresh{.name = "refresh", .type = ParamType::Boolean, .description = "Bring the snapshot up to date first if it is too old for the "
                      "period: older than a hundredth of it, some seconds at least and an hour at most. false answers from the snapshot as it is.", .fallback = true};
    const Param id{.name = "id", .description = "The id a scan or refresh answered with.", .required = true, .example = "1"};

    r.add({.id = "listVolumes", .method = "GET", .path = "/api/v1/volumes",
           .summary = "Local disks and network drives with total, used and free space",
           .description = "The disks of this machine and the network drives mounted on it: the same list that the windows "
                          "offer. `snapshot` is null for a disk that was never scanned; the other questions need a snapshot. "
                          "`free` counts all unused space, `available` what this user may write. A network drive has "
                          "`network`: true and a `note`: it has no history of changes, so every refresh reads all of it. One "
                          "whose server did not answer in time has `ready`: false and no sizes.",
           .keywords = {"disk", "drive", "partition", "capacity", "full", "network", "share", "nas"},
           .result = object({{"volumes", list_of(object({{"path", type("string")}, {"label", type("string")},
               {"file_system", type("string")}, {"total", type("integer")}, {"used", type("integer")}, {"free", type("integer")},
               {"available", type("integer")}, {"summary", type("string")}, {"snapshot", nullable(snapshot_schema())},
               {"network?", type("boolean")}, {"ready?", type("boolean")}, {"note?", type("string")}}))}}),
           .run = [s](const json&, const Progress&) { return s->volumes(); }});

    r.add({.id = "startScan", .method = "POST", .path = "/api/v1/scans",
           .summary = "Read a disk or directory and keep a snapshot of it",
           .description = "Scans the path anew and replaces its snapshot. Scanning a whole disk lets every question about it be "
                          "answered. Asking again while the same path is being scanned joins that scan.",
           .keywords = {"index", "analyze", "rescan"}, .params = {path, wait(20000)}, .result = job_schema(),
           .run = [s](const json& a, const Progress& p) { return s->scan(a, p); }});

    r.add({.id = "listScans", .method = "GET", .path = "/api/v1/scans", .summary = "Running and recent scans",
           .description = "All scans and refreshes that are running, and the last ones that ended, oldest first.",
           .keywords = {"jobs", "progress"}, .result = object({{"scans", list_of(job_schema())}}),
           .run = [s](const json&, const Progress&) {
               json out = json::array();
               std::lock_guard<std::mutex> lock(s->mu);
               for (const JobPtr& j : s->jobs) out.push_back(s->describe(*j));
               return json{{"scans", std::move(out)}};
           }});

    r.add({.id = "getScan", .method = "GET", .path = "/api/v1/scans/{id}", .summary = "State and progress of a scan",
           .description = "`state` is running, done, failed or cancelled. With wait_ms the answer comes when the scan ends.",
           .keywords = {"job", "status", "progress", "wait"}, .params = {id, wait(0)}, .result = job_schema(),
           .run = [s](const json& a, const Progress& p) { return s->wait_for(s->job_by_id(a), a, p); }});

    r.add({.id = "cancelScan", .method = "DELETE", .path = "/api/v1/scans/{id}", .summary = "Stop a running scan",
           .description = "The previous snapshot of the path, if there is one, stays. A scan that has ended is not changed.",
           .keywords = {"abort"}, .params = {id, wait(5000)}, .result = job_schema(),
           .run = [s](const json& a, const Progress& p) {
               const JobPtr job = s->job_by_id(a);
               job->stop.request_stop();
               return s->wait_for(job, a, p);
           }});

    r.add({.id = "refresh", .method = "POST", .path = "/api/v1/refresh", .summary = "Bring a snapshot up to date",
           .description = "Applies what changed since the snapshot was taken, from the change history of the operating system. "
                          "Where there is none, this scans again. Use it when `age_seconds` is too large for the question.",
           .keywords = {"update", "stale", "changes"}, .params = {path, wait(20000)}, .result = job_schema(),
           .run = [s](const json& a, const Progress& p) { return s->refresh(a, p); }});

    json summary = item_schema();
    summary["properties"]["children"] = list_of(item_schema());
    summary["properties"]["other_children"] = rest_schema();
    summary["properties"]["notes"] = list_of(type("string"));
    summary["properties"]["snapshot"] = snapshot_schema();
    for (const char* name : {"children", "other_children", "notes", "snapshot"}) summary["required"].push_back(name);
    r.add({.id = "getSummary", .method = "GET", .path = "/api/v1/summary", .summary = "How big a directory is and what is in it",
           .description = "Size and counts of a path, and its largest direct children. `other_children` sums up those not listed.",
           .keywords = {"usage", "space", "folder", "du", "tree", "breakdown"}, .params = {path, limit(20)}, .result = summary,
           .run = [s](const json& a, const Progress&) { return s->summary(a); }});

    r.add({.id = "getTop", .method = "GET", .path = "/api/v1/top", .summary = "The largest files or directories below a path",
           .description = "At any depth. A directory is left out if one directory inside it holds nearly all of its size, as that "
                          "one is listed. Listed directories can still contain each other, so do not add them up.",
           .keywords = {"biggest", "big", "huge", "hogs"},
           .params = {path, {.name = "kind", .description = "What to list.", .fallback = "files", .choices = {"files", "directories"}, .example = "directories"}, limit(20)},
           .result = object({{"path", type("string")}, {"items", list_of(item_schema())}, {"considered", type("integer")},
                             {"total_allocated", type("integer")}, {"snapshot", snapshot_schema()}}),
           .run = [s](const json& a, const Progress&) { return s->top(a); }});

    r.add({.id = "getCategories", .method = "GET", .path = "/api/v1/usage/categories",
           .summary = "What kind of data fills a path: AI, builds, games, downloads, caches, media, system",
           .description = "Every file has exactly one category, so the categories add up to the path. Each lists the "
                          "applications (Ollama, Docker, Steam, ...; one that is not known is called as its folder) and the largest places, with the `rule` that decided. File "
                          "systems do not record who wrote a file: this is judged by its place and name. `internet` is downloads, "
                          "browsers, messengers and mail; `builds` includes package stores; `apps` is programs and their data. "
                          "To list files of one category use findFiles with cat:<category> or app:<application>.",
           .keywords = {"kind", "type", "usage", "space", "llm", "models", "agents", "docker", "containers", "vm", "build", "node_modules",
                        "cache", "internet", "browser", "game", "steam", "application", "program", "photos", "video", "trash", "who", "breakdown", "junk", "clean"},
           .params = {path, limit(5)},
           .result = object({{"path", type("string")}, {"allocated", type("integer")}, {"logical", type("integer")}, {"size", type("string")},
               {"categories", list_of(sum_schema({{"category", type("string")}, {"label", type("string")}, {"percent", type("number")},
                   {"applications", list_of(sum_schema({{"application", type("string")}, {"label", type("string")}}))}, {"other_applications", rest_schema()},
                   {"places", list_of(sum_schema({{"path", type("string")}, {"rule", type("string")}}))},
                   {"other_places", rest_schema()}}))},
               {"notes", list_of(type("string"))}, {"snapshot", snapshot_schema()}}),
           .run = [s](const json& a, const Progress&) { return s->categories(a); }});

    const json unnamed_sum = object({{"allocated", type("integer")}, {"no_program", type("integer")}, {"no_program_percent", type("number")},
                                     {"other_kind", type("integer")}, {"other_kind_percent", type("number")}, {"neither", type("integer")}});
    const json unnamed_places = list_of(object({{"path", type("string")}, {"allocated", type("integer")}, {"size", type("string")}}));
    r.add({.id = "getUnnamed", .method = "GET", .path = "/api/v1/usage/unnamed",
           .summary = "How much data no known program claims and has no known kind, and where it lies",
           .description = "The bytes below the path that no rule gives to an application (`no_program`) and that are of the kind \"other\" "
                          "(`other_kind`): of all files (`all`) and of those changed in the period (`changed`), with the places where most "
                          "of them lie, each without the larger places below it. Mostly the user's own files: downloads, documents, "
                          "projects. `other_kind_endings`: the endings of the names of the kind \"other\" that take most; an empty one is "
                          "for names without an ending. Ask getAbout for one of the places to see what it holds.",
           .keywords = {"unknown", "unattributed", "unclassified", "other", "coverage", "application", "kind", "whose", "nobody"},
           .params = {path, period, since, days(1), limit(20)},
           .result = object({{"path", type("string")}, {"from", type("string")}, {"all", unnamed_sum}, {"changed", unnamed_sum},
                             {"no_program", unnamed_places}, {"other_kind", unnamed_places},
                             {"other_kind_endings", list_of(object({{"ending", type("string")}, {"allocated", type("integer")}, {"size", type("string")}}))},
                             {"notes", list_of(type("string"))}, {"snapshot", snapshot_schema()}}),
           .run = [s](const json& a, const Progress&) { return s->unnamed(a); }});

    r.add({.id = "getTrash", .method = "GET", .path = "/api/v1/usage/trash",
           .summary = "How much space deleted files still take in the trash or recycle bin",
           .description = "Every trash directory below the path, on any system: those of all users and, for a whole disk, that disk's own. "
                          "The space is free only after the trash is emptied. `complete` is false where a part could not be read. "
                          "Each disk has a trash of its own, so ask for each.",
           .keywords = {"recycle", "bin", "deleted", "empty", "reclaim", "free"},
           .params = {path},
           .result = object({{"path", type("string")}, {"total", sum_schema({})}, {"complete", type("boolean")},
                             {"bins", list_of(sum_schema({{"path", type("string")}, {"complete", type("boolean")}}))},
                             {"notes", list_of(type("string"))}, {"snapshot", snapshot_schema()}}),
           .run = [s](const json& a, const Progress&) { return s->trash(a); }});

    r.add({.id = "getDisk", .method = "GET", .path = "/api/v1/usage/disk",
           .summary = "Why the files do not add up to the used space: swap, and what no scan sees",
           .description = "The disk that holds the snapshot, as it is now: its size, what is free, what the files of the snapshot take, the "
                          "files in which the system keeps memory (swap, hibernation), and `unseen`, which is the rest. `hidden` names what "
                          "the system tells of that rest: the other volumes of the same disk (macOS), local snapshots and purgeable space "
                          "(macOS), other subvolumes and deleted files that programs hold open (Linux), the file table of NTFS (Windows). "
                          "A part with `among_files` is counted by the scan too; `unseen_named` is the sum of the others.",
           .keywords = {"swap", "pagefile", "hibernation", "memory", "missing", "unaccounted", "hidden", "difference", "snapshots", "purgeable",
                        "volumes", "subvolume", "deleted", "open", "container"},
           .params = {path},
           .result = object({{"path", type("string")}, {"total", type("integer")}, {"free", type("integer")}, {"files", type("integer")},
                             {"swap", type("integer")}, {"unseen", type("integer")}, {"unseen_named", type("integer")}, {"summary", type("string")},
                             {"hidden", list_of(object({{"what", type("string")}, {"name?", type("string")}, {"allocated", type("integer")},
                                                        {"count?", type("integer")}, {"among_files", type("boolean")}, {"text", type("string")}}))},
                             {"swap_files", list_of(object({{"path", type("string")}, {"allocated", type("integer")}, {"among_files", type("boolean")}}))},
                             {"notes", list_of(type("string"))}, {"snapshot", snapshot_schema()}}),
           .run = [s](const json& a, const Progress&) { return s->disk(a); }});

    const json group = sum_schema({
        {"categories", list_of(sum_schema({{"category", type("string")}, {"label", type("string")}}))},
        {"applications", list_of(sum_schema({{"application", type("string")}, {"label", type("string")}}))}, {"other_applications", rest_schema()},
        {"places", list_of(sum_schema({{"path", type("string")}}))}, {"other_places", rest_schema()}});
    // The files of `modified` that the history has at the start of the period.
    const json compared_schema = object({{"files", type("integer")}, {"allocated", type("integer")}, {"grew", type("integer")}});
    const json beyond_schema = object({{"files", type("integer")}, {"bytes", type("integer")}});
    const std::string beyond_text =
        " `beyond_end`: what files take on disk beyond their length, room that the file system holds ahead for a file that grows or "
        "that a program reserved. It is in `allocated` and in `grew`, but it was not written.";
    const std::string compared_text =
        " A file that the history has at the start of the period (single files from 10 MB) was there before, also if a program has "
        "put a new one in its place since (an update, a database written anew): it counts in `modified` with what it grew by, not "
        "with its whole size. `compared` tells how many those are, what they take (`allocated`) and what they grew by since "
        "`compared_with` (`grew`).";
    r.add({.id = "getRecent", .method = "GET", .path = "/api/v1/usage/recent",
           .summary = "What was written during the last day, week or year, and where",
           .description = "`added` are files that appeared in the period, whatever date they carry (unpacked and copied files keep an old "
                          "one); a program that saves by replacing its file also adds one. `modified` are files that were there before and "
                          "changed: their whole size, where it is not known how much of it is new. Both by category, by application and by "
                          "place; the places do not overlap and add up. Deleted files are not seen. getSpent tells more about the same period: "
                          "by time, big folders and single files. To list files use findFiles with added<6h or age<7d." + compared_text + beyond_text,
           .keywords = {"new", "added", "written", "created", "changed", "modified", "today", "yesterday", "day", "week", "month", "year", "last",
                        "grew", "growth", "free", "space", "since"},
           .params = {path, days(1), period, since, limit(20), fresh, wait(20000)},
           .result = object({{"path", type("string")}, {"since", type("string")}, {"added", group}, {"modified", group},
                             {"undated", sum_schema({})}, {"compared?", compared_schema}, {"compared_with?", type("string")},
                             {"beyond_end?", beyond_schema},
                             {"notes", list_of(type("string"))}, {"snapshot", snapshot_schema()}}),
           .run = [s](const json& a, const Progress& p) { return s->recent(a, p); }});

    const auto both = [](std::initializer_list<std::pair<std::string, json>> more) {
        json schema = object({{"added", sum_schema({})}, {"modified", sum_schema({})}});
        for (const auto& [name, property] : more) {
            const bool optional = name.back() == '?';
            const std::string plain = optional ? name.substr(0, name.size() - 1) : name;
            schema["properties"][plain] = property;
            if (!optional) schema["required"].push_back(plain);
        }
        return schema;
    };
    const auto part = [](std::initializer_list<std::pair<std::string, json>> more) {     // of a list: a sum of nothing is left out
        json schema = object({{"added?", sum_schema({})}, {"modified?", sum_schema({})}});
        for (const auto& [name, property] : more) {
            const bool optional = name.back() == '?';
            const std::string plain = optional ? name.substr(0, name.size() - 1) : name;
            schema["properties"][plain] = property;
            if (!optional) schema["required"].push_back(plain);
        }
        return schema;
    };
    json spent_file = item_schema();
    for (const char* name : {"change", "category", "application"}) {
        spent_file["properties"][name] = type("string");
        spent_file["required"].push_back(name);
    }
    spent_file["properties"]["grew"] = type("integer");     // of a file that was compared
    r.add({.id = "getSpent", .method = "GET", .path = "/api/v1/usage/spent",
           .summary = "What took the space in the last minutes, hours or days: by program, category, time, folder and file",
           .description = "The whole report about a period in one answer. `added` are files that appeared in it, whatever date they carry; "
                          "`modified` are files that were there before and changed: their whole size, where their growth is not known. `applications` is which "
                          "program the data belongs to (`none`: no known one), `categories` what it is (as in getCategories); both are judged by place "
                          "and name, as no system records who wrote a file. `intervals.added` tells when it appeared: every entry is `intervals.seconds` long, "
                          "those without files are left out. `big_folders` are folders at any depth that are large because of many files, which no list of large "
                          "files shows; they do not overlap. `folders` are those directly in the path, `files` the largest single ones. "
                          "Narrow the answer with `category`, `application`, or `since` and `until` for one interval; `categories` and "
                          "`applications` then still list the other choices. In a list a sum of no files is left out. Deleted data and growth: getGrowth." + compared_text + beyond_text +
                          " Such a file of `files` has `grew`.",
           .keywords = {"minute", "minutes", "hour", "hours", "yesterday", "morning", "night", "program", "application", "took", "taken", "when", "timeline",
                        "report", "between"},
           .params = {path, period, since, days(1),
                      {.name = "until", .description = "The end of the period, with `since`: only what appeared between the two moments."},
                      {.name = "category", .description = "Only this category, as `categories` names it.", .example = "builds"},
                      {.name = "application", .description = "Only this program, as `applications` names it; none for files of no known program."},
                      limit(10), fresh, wait(20000)},
           .result = both({{"path", type("string")}, {"since", type("string")}, {"until", type("string")},
               {"intervals", object({{"seconds", type("integer")}, {"added", list_of(sum_schema({{"from", type("string")}}))}})},
               {"categories", list_of(part({{"category", type("string")}, {"label", type("string")}}))},
               {"applications", list_of(part({{"application", type("string")}, {"label", type("string")}}))},
               {"other_applications", part({{"count", type("integer")}})},
               {"big_folders", list_of(part({{"path", type("string")}, {"category", type("string")}, {"mixed", type("boolean")}, {"last?", type("string")}}))},
               {"folders", list_of(part({{"path", type("string")}, {"category", type("string")}}))},
               {"other_folders", part({{"count", type("integer")}})},
               {"files", list_of(spent_file)}, {"other_files", object({{"count", type("integer")}, {"allocated", type("integer")}})},
               {"compared?", compared_schema}, {"compared_with?", type("string")}, {"beyond_end?", beyond_schema},
               {"notes", list_of(type("string"))}, {"snapshot", snapshot_schema()}}),
           .run = [s](const json& a, const Progress& p) { return s->spent(a, p); }});

    const json insight_rows = list_of(object({{"label", type("string")}, {"allocated", type("integer")}, {"logical", type("integer")}, {"files", type("integer")},
                                       {"size", type("string")}, {"query", type("string")}}));
    r.add({.id = "getInsights", .method = "GET", .path = "/api/v1/usage/insights",
           .summary = "The files below a path by age, size, kind and extension, with the query that lists each group",
           .description = "Four ways to split the same files, each adding up to the path: `by_age` by the last change (a day, a week, a month, a year, "
                          "longer), `by_size` from huge (over 1 GB) to tiny, `by_category` by kind of data, `by_extension` the largest extensions (`limit` of them). "
                          "Give the `query` of a row to findFiles with the same path to list its files. Good for: how much is old, is the space in a "
                          "few huge files or in many small ones, which file type takes the most.",
           .keywords = {"old", "stale", "unused", "age", "extension", "type", "types", "format", "small", "distribution", "histogram", "statistics", "split"},
           .params = {path, limit(20)},
           .result = object({{"path", type("string")}, {"allocated", type("integer")}, {"logical", type("integer")}, {"files", type("integer")},
                             {"by_age", insight_rows}, {"by_size", insight_rows}, {"by_category", insight_rows}, {"by_extension", insight_rows},
                             {"notes", list_of(type("string"))}, {"snapshot", snapshot_schema()}}),
           .run = [s](const json& a, const Progress&) { return s->insights_of(a); }});

    r.add({.id = "getUnreadable", .method = "GET", .path = "/api/v1/unreadable",
           .summary = "The directories below a path that could not be read, and why",
           .description = "What is in them is in no sum, so the answers can add up to less than the disk holds. `reason` is what the system says "
                          "when the directory is opened now; `readable now` means a new scan will count it. Every snapshot tells their number as "
                          "`unreadable_directories`.",
           .keywords = {"denied", "permission", "permissions", "access", "forbidden", "protected", "missing", "skipped", "rights", "closed", "incomplete"},
           .params = {path, limit(50)},
           .result = object({{"path", type("string")}, {"count", type("integer")},
                             {"directories", list_of(object({{"path", type("string")}, {"reason", type("string")}}))}, {"other", type("integer")},
                             {"notes", list_of(type("string"))}, {"snapshot", snapshot_schema()}}),
           .run = [s](const json& a, const Progress&) { return s->unreadable(a); }});

    json about_schema = item_schema();
    const auto more_about = [&](std::initializer_list<std::pair<std::string, json>> more) {
        for (auto [name, schema] : more) {
            const bool optional = name.back() == '?';
            if (optional) name.pop_back();
            else about_schema["required"].push_back(name);
            about_schema["properties"][name] = std::move(schema);
        }
    };
    more_about({{"category", type("string")}, {"label", type("string")}, {"percent", type("integer")}, {"meaning", type("string")},
                {"application", type("string")}, {"application_label?", type("string")}, {"rule?", type("string")}, {"unreadable", type("boolean")},
                {"period", object({{"since", type("string")}, {"change", type("string")}, {"added?", sum_schema({})}, {"modified?", sum_schema({})},
                    {"compared?", compared_schema}, {"compared_with?", type("string")}, {"grew?", type("integer")},
                    {"beyond_end?", beyond_schema},
                    {"categories?", list_of(part({{"category", type("string")}, {"label", type("string")}}))},
                    {"applications?", list_of(part({{"application", type("string")}, {"label", type("string")}}))},
                    {"where?", list_of(part({{"path", type("string")}, {"category", type("string")}}))}})},
                {"notes", list_of(type("string"))}, {"snapshot", snapshot_schema()}});
    r.add({.id = "getAbout", .method = "GET", .path = "/api/v1/about",
           .summary = "One path explained: the category and the program a file or folder belongs to, and its changes in a period",
           .description = "For one path. `category` is the kind of data and `meaning` says it in words; of a folder with a mix it is what most of its "
                          "bytes are, with `percent`. `application` is the program it belongs to (`none`: no known one), `rule` why a folder has its "
                          "category. `period.change`: of a file `added` (it appeared), `modified` (it was there and was written to) or `none`; "
                          "of a folder `changed` or `none`, with the sums `added` and `modified`, the largest `categories` and `applications` of that, "
                          "and `where`: the folders directly in it that hold most of it. More about the same: getSummary (children), getSpent "
                          "(the whole report), getGrowth (what was deleted)." + compared_text + " Of such a file `period.grew` is what it grew by." + beyond_text,
           .keywords = {"explain", "describe", "identify", "belongs", "owner", "whose", "purpose", "info", "details", "this"},
           .params = {path, period, since, days(1), fresh, wait(20000)}, .result = about_schema,
           .run = [s](const json& a, const Progress& p) { return s->about_of(a, p); }});

    const auto change = [](std::initializer_list<std::pair<std::string, json>> more) {
        json s = object({{"change", type("integer")}, {"size", type("string")}, {"before", type("integer")}, {"now", type("integer")}});
        for (const auto& [name, schema] : more) {
            s["properties"][name] = schema;
            s["required"].push_back(name);
        }
        return s;
    };
    const json others = object({{"count", type("integer")}, {"change", type("integer")}});
    const json changes = list_of(change({{"path", type("string")}, {"exists", type("boolean")}}));
    json growth = change({{"path", type("string")}, {"from", type("string")}, {"to", type("string")},
                          {"grew", changes}, {"other_grew", others}, {"shrank", changes}, {"other_shrank", others},
                          {"files", object({{"smallest", type("integer")}, {"grew", changes}, {"other_grew", others}, {"shrank", changes}, {"other_shrank", others}})},
                          {"smallest", type("integer")}, {"notes", list_of(type("string"))}, {"snapshot", snapshot_schema()}});
    growth["properties"]["categories"] = list_of(change({{"category", type("string")}}));
    r.add({.id = "getGrowth", .method = "GET", .path = "/api/v1/usage/growth",
           .summary = "What ate or freed the space: how the size of directories differs from an earlier day",
           .description = "Compares the snapshot with the state the server kept that long ago, or the closest one it has: see `from`. Unlike "
                          "getRecent this sees deleted data and files that grew. `change` of a place leaves out what the other places "
                          "claim, so they add up; `before` and `now` are the whole directory. A directory that was smaller than "
                          "`smallest` then counts as new. `files` are single files of at least `files.smallest`; one that moved is both gone and new. `categories` only for a whole snapshot. The history starts with the first scan "
                          "by the server; without any the error is no_history.",
           .keywords = {"grew", "growth", "ate", "eaten", "difference", "compare", "history", "trend", "deleted", "freed", "shrank", "lost", "less"},
           .params = {path, days(0), period, since, limit(20), fresh, wait(20000)},
           .result = growth,
           .run = [s](const json& a, const Progress& p) { return s->growth(a, p); }});

    r.add({.id = "findFiles", .method = "GET", .path = "/api/v1/files", .summary = "Find files by name, size, age or category",
           .description = "All terms of the query must match: `*.gguf` or `*.png|*.jpg` a name, `>1g` `<10k` a size, `age<7d` "
                          "modified less than 7 days ago, `added<6h` appeared here less than 6 hours ago (units m, h, d, w, mo, y; a number alone is days), `cat:builds` a category, `app:steam` an application (both as getCategories names them), `!cache` not containing, any other word "
                          "a part of the path. Lists the largest; `matches` counts and sums up all of them. `downloaded_from` is there if the "
                          "browser marked the file, and `from:github.com` finds the files with that in the address (`from:*` all that are marked): "
                          "the marks are read from the disk for the files that the other terms leave, for `wait_ms` at most. A query with `added<` or `age<` is about a period: the snapshot is brought up to date "
                          "first if it is too old for it, as for getRecent.",
           .keywords = {"search", "locate", "extension", "recent", "old", "downloaded", "origin", "site"},
           .params = {path, {.name = "query", .description = "For example: *.iso >1g age>365", .required = true, .example = "*.iso >1g"}, limit(20), fresh,
                      wait(20000)},
           .result = object({{"path", type("string")}, {"query", type("string")}, {"matches", rest_schema()}, {"size", type("string")},
                             {"items", list_of(item_schema())}, {"other_matches", rest_schema()}, {"notes?", list_of(type("string"))},
                             {"snapshot", snapshot_schema()}}),
           .run = [s](const json& a, const Progress& p) { return s->files(a, p); }});
}

} // namespace wtng::server
