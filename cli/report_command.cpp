#include "report_command.hpp"

#include "arguments.hpp"

#include "wtng/classify.hpp"
#include "wtng/cleanup.hpp"
#include "wtng/closed.hpp"
#include "wtng/daily.hpp"
#include "wtng/disk_space.hpp"
#include "wtng/fs_entry.hpp"
#include "wtng/history.hpp"
#include "wtng/human_units.hpp"
#include "wtng/period.hpp"
#include "wtng/query.hpp"
#include "wtng/session.hpp"
#include "wtng/spent.hpp"
#include "wtng/state_dir.hpp"
#include "wtng/to_trash.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#  include <io.h>
#else
#  include <unistd.h>
#endif

namespace {

using json = nlohmann::json;
using wtng::NodeId;

constexpr const char* kUsage =
    "usage: wtng-cli report [<path>] [--days N] [--top N] [--json]\n"
    "\n"
    "Where the space went and what could go, on one screen: how full the disk is, which folders grew, the\n"
    "largest new files, whose they are, what could be deleted and why, and what no scan sees. Without a path:\n"
    "the disk of the system. It deletes nothing.\n"
    "\n"
    "  --days N   the period: days (3), or with a unit as in 12h or 2w\n"
    "  --top N    the length of the lists (8)\n"
    "  --json     the same for programs; sizes in bytes on the disk\n"
    "\n"
    "The first run reads the whole disk. Later ones read what changed since, where the system has a history of\n"
    "changes (macOS, NTFS). Each run keeps the sizes of the folders, and the next ones compare with them.\n";

struct Asked {
    std::filesystem::path root;
    std::int64_t period = 3 * 86400;
    std::size_t top = 8;
    bool as_json = false;
};

std::filesystem::path system_disk() {
#if defined(_WIN32)
    const auto drive = wtng::env_path("SystemDrive");
    return drive.empty() ? std::filesystem::path(L"C:\\") : drive / L"\\";
#else
    return "/";
#endif
}

// Nothing: the arguments are wrong.
std::optional<Asked> understand(const std::vector<std::string>& args) {
    Asked out;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        const bool more = i + 1 < args.size();
        if (a == "--json") {
            out.as_json = true;
        } else if (a == "--days") {
            const auto seconds = more ? wtng::parse_period(args[++i]) : std::nullopt;
            if (!seconds || *seconds < 1 || *seconds > 100 * 365 * 86400.0) return std::nullopt;
            out.period = static_cast<std::int64_t>(*seconds);
        } else if (a == "--top") {
            char* end = nullptr;
            const long n = more ? std::strtol(args[++i].c_str(), &end, 10) : 0;
            if (n < 1 || n > 1000 || *end) return std::nullopt;
            out.top = static_cast<std::size_t>(n);
        } else if (a.starts_with("-") || !out.root.empty() || a.empty()) {
            return std::nullopt;
        } else {
            out.root = wtng::utf8_path(a);
        }
    }
    if (out.root.empty()) out.root = system_disk();
    return out;
}

std::string human(std::uint64_t bytes) {
    char text[32] = {};
    wtng::util::format_bytes(text, sizeof text, bytes);
    return text;
}
std::string change(std::int64_t bytes) { return (bytes < 0 ? "-" : "+") + human(bytes < 0 ? 0 - static_cast<std::uint64_t>(bytes) : static_cast<std::uint64_t>(bytes)); }

std::string date(std::int64_t unix_time) {
    const std::time_t t = static_cast<std::time_t>(unix_time);
    char text[32] = "";
    if (const std::tm* local = std::localtime(&t)) std::strftime(text, sizeof text, "%Y-%m-%d %H:%M", local);
    return text;
}
std::string length_of(std::int64_t seconds) {
    const bool days = seconds % 86400 == 0, hours = seconds % 3600 == 0;
    const std::int64_t n = days ? seconds / 86400 : hours ? seconds / 3600 : seconds / 60;
    return std::to_string(n) + (days ? " day" : hours ? " hour" : " minute") + (n == 1 ? "" : "s");
}
// A name may hold anything, also what moves the cursor of a terminal.
std::string printable(std::string text) {
    for (char& c : text) if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = '?';
    return text;
}

// All that is told, once for both ways to print it. Sizes are bytes on the disk.
struct Report {
    struct Line { std::string path, owner; std::int64_t bytes = 0; bool is_new = false; };
    struct Place { std::string path; wtng::CleanupPlace place; };

    std::string root, backend;
    std::int64_t taken = 0, since = 0, compared_with = 0;     // the last: 0 if there are no earlier sizes
    bool late = false, other_backend = false, kept_daily = false;
    std::uint64_t files = 0, unreadable = 0;
    std::vector<wtng::ClosedFolder> closed;     // the unreadable ones and why
    std::optional<wtng::DiskSpace> space;
    std::vector<wtng::Hidden> hidden;
    std::int64_t grown = 0;                     // all of it, since `compared_with`
    std::vector<Line> folders, went, written;   // grew; shrank; new and grown files
    std::vector<Line> owners;                   // `owner` and `bytes` only
    std::uint64_t written_bytes = 0;            // in the period
    std::vector<Place> places;
    std::uint64_t safe_bytes = 0, look_bytes = 0;   // of all places, also those not listed

    std::uint64_t unseen() const { return space ? space->unseen(files) : 0; }
    std::uint64_t unnamed() const {
        std::uint64_t named = 0;
        for (const wtng::Hidden& h : hidden) if (!h.among_files) named += h.bytes;
        return unseen() - std::min(named, unseen());
    }
};

// Of a path below the root, as the history has it.
std::string on_disk(const std::string& root, const std::string& key) {
    return key.empty() ? root : wtng::to_utf8((wtng::utf8_path(root) / wtng::utf8_path(key)).make_preferred());
}

Report make_report(const Asked& asked, const wtng::FileStoreEpoch& ep, const wtng::ScanStats& stats) {
    const wtng::Labels labels = wtng::classify(ep);
    const std::int64_t now = std::time(nullptr);
    const wtng::History history(wtng::history_dir());
    const auto path_of = [&](NodeId n) { return wtng::to_utf8(wtng::place_on_disk(ep, n)); };
    const auto owner_of = [&](NodeId n) { return std::string(wtng::app_text(labels[wtng::raw(n)])); };

    Report r;
    r.root = path_of(ep.root());
    r.backend = ep.backend();
    r.taken = ep.taken();
    r.since = now - asked.period;
    r.files = ep.subtree_allocated(ep.root());
    r.unreadable = wtng::unreadable_folders(ep).size();
    r.closed = wtng::closed_folders(ep);
    r.space = wtng::disk_space(asked.root);
    if (r.space && r.space->whole) r.hidden = wtng::hidden_on_disk(asked.root, ep.backend().starts_with("ntfs-mft"));
    const auto daily = wtng::daily_of_the_user(true).roots();
    r.kept_daily = std::find(daily.begin(), daily.end(), wtng::daily_root(asked.root)) != daily.end();

    if (const auto changes = wtng::changes_since(history, ep, labels, ep.root(), r.since, 2 * asked.top)) {
        r.compared_with = changes->from;
        r.late = changes->late;
        r.other_backend = changes->other_backend;
        r.grown = static_cast<std::int64_t>(changes->growth.now) - static_cast<std::int64_t>(changes->growth.before);
        for (const wtng::SizeChange& c : changes->growth.places) {
            auto& list = c.change < 0 ? r.went : r.folders;
            const NodeId node = wtng::find_change(ep, c);
            const bool there = node != wtng::kInvalidNode;
            if (c.change == 0) continue;
            list.push_back({there ? path_of(node) : wtng::to_utf8(wtng::utf8_path(r.root) / wtng::utf8_path(c.path)), there ? owner_of(node) : "", c.change, false});
        }
        const auto larger = [](const Report::Line& a, const Report::Line& b) { return std::abs(a.bytes) > std::abs(b.bytes); };
        std::stable_sort(r.folders.begin(), r.folders.end(), larger);
        std::stable_sort(r.went.begin(), r.went.end(), larger);
        // Crumbs beside a change that is a hundred times as large tell nothing.
        const std::int64_t crumb = std::max(r.folders.empty() ? 0 : r.folders[0].bytes, r.went.empty() ? 0 : -r.went[0].bytes) / 100;
        for (auto* list : {&r.folders, &r.went}) std::erase_if(*list, [&](const Report::Line& l) { return std::abs(l.bytes) < crumb; });
        if (r.folders.size() > asked.top) r.folders.resize(asked.top);
        if (r.went.size() > 3) r.went.resize(3);
    }

    wtng::SpentQuery q;
    q.top = ep.root();
    q.since = r.since;
    q.until = now;
    q.max_files = asked.top;
    const auto earlier = wtng::sizes_at(history, ep, r.since);
    if (earlier) q.before = &earlier->sizes;
    const wtng::Spent spent = wtng::spent(ep, labels, q);
    r.written_bytes = spent.sum.added.allocated + spent.sum.modified.allocated;
    for (const wtng::SpentFile& f : spent.files) {
        if (f.counted > 0) r.written.push_back({path_of(f.file), owner_of(f.file), static_cast<std::int64_t>(f.counted), f.added});
    }
    for (const wtng::SpentApp& a : spent.apps) {
        const std::uint64_t bytes = a.sum.added.allocated + a.sum.modified.allocated;
        if (r.owners.size() < 5 && bytes > 0) r.owners.push_back({"", a.app == wtng::AppId::None ? "no known program" : wtng::info(a.app).label, static_cast<std::int64_t>(bytes), false});
    }

    for (const wtng::CleanupPlace& p : wtng::cleanup_places(ep, labels, now)) {
        (p.safe ? r.safe_bytes : r.look_bytes) += p.bytes;
        if (r.places.size() < 2 * asked.top) r.places.push_back({path_of(p.node), p});
    }

    // After the comparison, so that it is not with itself. A scan with other rights than the last is kept too, as the windows do.
    if (stats.error.empty()) (void)wtng::remember(history, ep, labels);
    return r;
}

void print(const char* title, const std::vector<Report::Line>& lines, bool signs) {
    if (lines.empty()) return;
    std::printf("\n%s\n", title);
    for (const Report::Line& l : lines) {
        std::printf("  %11s  %s%s%s\n", (signs ? change(l.bytes) : human(static_cast<std::uint64_t>(l.bytes))).c_str(), printable(l.path).c_str(),
                    l.owner.empty() ? "" : "  - ", printable(l.owner).c_str());
    }
}

void print_closed(const Report& r, wtng::WhyClosed why, std::size_t top) {
    std::vector<std::string> keys;
    for (const wtng::ClosedFolder& c : r.closed) if (c.why == why) keys.push_back(c.key);
    if (keys.empty()) return;
    std::printf("  %zu: %s\n", keys.size(), std::string(wtng::in_words(why)).c_str());
    const std::vector<wtng::ClosedPlace> places = wtng::places_of(keys, top);
    std::size_t told = 0;
    for (std::size_t i = 0; i < std::min(places.size(), top); ++i) {
        const std::string path = printable(on_disk(r.root, places[i].key));
        if (places[i].itself) std::printf("    %s\n", path.c_str());
        else std::printf("    %zu in %s\n", places[i].count, path.c_str());
        told += places[i].count;
    }
    if (told < keys.size()) std::printf("    and %zu more, which --json lists\n", keys.size() - told);
}

void print(const Report& r, const Asked& asked) {
    std::printf("%s", printable(r.root).c_str());
    if (r.space) {
        const std::uint64_t used = r.space->total - std::min(r.space->free, r.space->total);
        std::printf(": %s free of %s, %.0f %% used", human(r.space->free).c_str(), human(r.space->total).c_str(),
                    r.space->total ? 100.0 * static_cast<double>(used) / static_cast<double>(r.space->total) : 0.0);
    }
    std::printf("\n");

    const std::string period = length_of(asked.period);
    if (r.compared_with) {
        std::printf("Since %s the files %s by %s.%s\n", date(r.compared_with).c_str(), r.grown < 0 ? "shrank" : "grew",
                    human(static_cast<std::uint64_t>(std::abs(r.grown))).c_str(), r.late ? " There are no older sizes to compare with." : "");
        if (r.other_backend) std::printf("That scan read the disk in another way or with other rights, so a part of it may be no change at all.\n");
        print("Folders that grew", r.folders, true);
        print("Folders that shrank", r.went, true);
    } else {
        std::printf("There are no earlier sizes to compare with; those of now are kept for the next time.\n");
    }

    std::printf("\nWritten in the last %s: %s", period.c_str(), human(r.written_bytes).c_str());
    for (std::size_t i = 0; i < r.owners.size(); ++i) {
        std::printf("%s%s %s", i ? ", " : " - ", printable(r.owners[i].owner).c_str(), human(static_cast<std::uint64_t>(r.owners[i].bytes)).c_str());
    }
    std::printf("\n");
    print("Largest new files, and what others grew by", r.written, false);

    if (!r.places.empty()) {
        std::printf("\nCould be deleted: %s is made anew when it is needed or in the trash; %s has to be looked at first\n", human(r.safe_bytes).c_str(), human(r.look_bytes).c_str());
        for (const Report::Place& p : r.places) {
            std::printf("  %11s  %s  %s\n                     %s%s\n", human(p.place.bytes).c_str(), p.place.safe ? "safe" : "look", printable(p.path).c_str(),
                        std::string(wtng::reason_of(p.place)).c_str(), p.place.whole ? "" : "; only the old files in it");
        }
    }

    if (r.space && r.space->whole && r.unseen() > 0) {
        std::printf("\nNot among the files: %s\n", human(r.unseen()).c_str());
        for (const wtng::Hidden& h : r.hidden) std::printf("  %s\n", printable(wtng::in_words(h)).c_str());
        if (r.unnamed() > r.space->total / 100) std::printf("  %s that nobody names: folders that could not be read, snapshots, the file system itself\n", human(r.unnamed()).c_str());
    }
    if (r.unreadable) {
        std::printf("\n%llu folder%s could not be read, and what is in %s is not counted.\n", static_cast<unsigned long long>(r.unreadable),
                    r.unreadable == 1 ? "" : "s", r.unreadable == 1 ? "it" : "them");
        for (std::size_t why = 0; why < wtng::kWhyClosedCount; ++why) print_closed(r, static_cast<wtng::WhyClosed>(why), asked.top);
    }
    if (!r.kept_daily) std::printf("\nTo have sizes of every day to compare with: wtng-cli daily on \"%s\"\n", printable(r.root).c_str());
}

std::string to_json(const Report& r, const Asked& asked) {
    const auto lines = [](const std::vector<Report::Line>& list, const char* what) {
        json out = json::array();
        for (const Report::Line& l : list) out.push_back({{"path", l.path}, {"application", l.owner}, {what, l.bytes}});
        return out;
    };
    json out = {{"path", r.root}, {"backend", r.backend}, {"taken", r.taken}, {"since", r.since}, {"period", asked.period}, {"files", r.files},
                {"unreadable_directories", r.unreadable}, {"kept_daily", r.kept_daily}, {"disk", nullptr}, {"compared", nullptr}};
    if (r.space) {
        json hidden = json::array();
        for (const wtng::Hidden& h : r.hidden) hidden.push_back({{"what", wtng::id_of(h.what)}, {"name", h.name}, {"allocated", h.bytes}, {"among_files", h.among_files}, {"text", wtng::in_words(h)}});
        out["disk"] = {{"total", r.space->total}, {"free", r.space->free}, {"whole", r.space->whole}, {"swap", r.space->swap_bytes(false)},
                       {"unseen", r.unseen()}, {"unnamed", r.unnamed()}, {"hidden", std::move(hidden)}};
    }
    if (r.compared_with) {
        out["compared"] = {{"with", r.compared_with}, {"late", r.late}, {"other_backend", r.other_backend}, {"change", r.grown},
                           {"grew", lines(r.folders, "change")}, {"shrank", lines(r.went, "change")}};
    }
    json applications = json::array(), files = json::array(), places = json::array();
    for (const Report::Line& l : r.owners) applications.push_back({{"application", l.owner}, {"allocated", l.bytes}});
    for (const Report::Line& l : r.written) files.push_back({{"path", l.path}, {"application", l.owner}, {"allocated", l.bytes}, {"new", l.is_new}});
    for (const Report::Place& p : r.places) {
        places.push_back({{"path", p.path}, {"what", wtng::id_of(p.place.what)}, {"allocated", p.place.bytes}, {"files", p.place.files}, {"whole", p.place.whole},
                          {"safe", p.place.safe}, {"has_data", p.place.has_data}, {"reason", wtng::reason_of(p.place)}});
    }
    json closed = json::array();
    for (const wtng::ClosedFolder& c : r.closed) closed.push_back({{"path", on_disk(r.root, c.key)}, {"reason", wtng::id_of(c.why)}});
    out["closed"] = std::move(closed);
    out["written"] = {{"allocated", r.written_bytes}, {"applications", std::move(applications)}, {"files", std::move(files)}};
    out["cleanup"] = {{"safe", r.safe_bytes}, {"look", r.look_bytes}, {"places", std::move(places)}};
    return out.dump(1, ' ', false, json::error_handler_t::replace);     // a name need not be UTF-8
}

// Tells a person who waits how far the scan is; nothing if the errors go to a file.
class Progress {
public:
    Progress() {
#if defined(_WIN32)
        const bool person = ::_isatty(::_fileno(stderr)) != 0;
#else
        const bool person = ::isatty(::fileno(stderr)) != 0;
#endif
        if (person) teller_ = std::thread([this] { tell(); });
    }
    ~Progress() {
        {
            std::lock_guard<std::mutex> lock(mu_);
            done_ = true;
        }
        wake_.notify_one();
        if (!teller_.joinable()) return;
        teller_.join();
        std::fprintf(stderr, "\r%60s\r", "");
    }
    wtng::ScanProgress scan;

private:
    void tell() {
        std::unique_lock<std::mutex> lock(mu_);
        while (!wake_.wait_for(lock, std::chrono::milliseconds(500), [this] { return done_; })) {
            std::fprintf(stderr, "\rReading: %llu files, %s   ", static_cast<unsigned long long>(scan.files.load()), human(scan.bytes.load()).c_str());
        }
    }
    std::mutex mu_;
    std::condition_variable wake_;
    bool done_ = false;
    std::thread teller_;
};

} // namespace

int report_command(int argc, char** argv) {
    const std::vector<std::string> args = arguments(argc, argv);
    if (std::any_of(args.begin(), args.end(), [](const std::string& a) { return a == "--help" || a == "-h"; })) {
        std::fputs(kUsage, stdout);
        return 0;
    }
    auto asked = understand(args);
    if (!asked) {
        std::fputs(kUsage, stderr);
        return 2;
    }
    asked->root = wtng::canonical_root(asked->root);
    wtng::Session session;
    wtng::ScanStats stats;
    wtng::ScanError error;
    {
        Progress progress;
        error = wtng::scan_up_to_date(session, asked->root, stats, &progress.scan);
    }
    const wtng::EpochPtr ep = session.epoch();
    if (error != wtng::ScanError::Ok || !ep || !ep->is_dir(ep->root())) {
        std::fprintf(stderr, "%s could not be read: %s\n", wtng::to_utf8(asked->root).c_str(),
                     !stats.error.empty() ? stats.error.c_str() : error != wtng::ScanError::Ok ? std::string(wtng::to_string(error)).c_str() : "it is not a folder");
        return 1;
    }
    const Report report = make_report(*asked, *ep, stats);
#if defined(_WIN32)
    const UINT before = ::GetConsoleOutputCP();
    ::SetConsoleOutputCP(CP_UTF8);
#endif
    if (asked->as_json) std::printf("%s\n", to_json(report, *asked).c_str());
    else print(report, *asked);
    std::fflush(stdout);
#if defined(_WIN32)
    ::SetConsoleOutputCP(before);
#endif
    return 0;
}
