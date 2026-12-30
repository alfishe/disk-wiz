// daily.hpp — keeping the sizes of chosen folders and drives once a day, so that the history of sizes has
// no gaps. Nothing runs unless somebody turned it on: the system's own scheduler then starts
// `<program> daily run`, which brings the saved scan up to date, adds a state to the history and ends.
#pragma once

#include "wtng/history.hpp"
#include "wtng/session.hpp"

#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace wtng {

// Where the job of the scheduler lives, what it says, and the commands that switch it on and off.
struct DailyJob {
    std::vector<std::pair<std::filesystem::path, std::string>> files;   // in the bytes that belong on the disk
    std::vector<std::vector<std::string>> on, off;                      // programs with their arguments, UTF-8
    bool keep_files = true;     // the scheduler reads them again; otherwise they are only for `on`
};
// Of this system. `home` is the user's; `program` answers to `daily run`: the CLI or one of the shells. `console`: it is
// a console program, whose window has to be hidden on Windows.
DailyJob daily_job(const std::filesystem::path& home, const std::filesystem::path& program, bool console = true);
// The folder that daily_job() wants as `home`.
std::filesystem::path daily_home();
// An AppImage is mounted at another place each time: the file of the image if `program` is in it. Other programs started
// from one get its variables too.
std::filesystem::path outside_of_image(const std::filesystem::path& program, const std::filesystem::path& mounted, const std::filesystem::path& image);
// Why the scheduler could not find this program again tomorrow; empty if it can.
std::string passing_place(const std::filesystem::path& program);

// The texts, on every system so that every system tests them.
std::string launchd_plist(const std::string& program);
std::string systemd_service(const std::string& program);
std::string systemd_timer();
std::string windows_task(const std::string& program, bool hide_console);   // UTF-8; the file is UTF-16

// The folders that are kept once a day, and the one job for all of them.
class Daily {
public:
    using Run = std::function<int(const std::vector<std::string>&)>;   // the exit code; not 0: failed
    Daily(std::filesystem::path state, DailyJob job, Run run) : list_(state / "daily.json"), job_(std::move(job)), run_(std::move(run)) {}

    std::vector<std::string> roots() const;          // UTF-8, absolute; what cannot be read counts as none
    bool add(const std::filesystem::path& root, std::string& problem);
    bool remove(const std::filesystem::path& root, std::string& problem);

private:
    bool write(const std::vector<std::string>& roots, std::string& problem) const;
    bool switch_on(std::string& problem) const;
    bool switch_off(std::string& problem) const;
    std::filesystem::path list_;
    DailyJob job_;
    Run run_;
};
// That of the user, with this program as the job.
Daily daily_of_the_user(bool console);
// For a shell: switches it for one folder. Why not, if it did not work, or empty.
std::string switch_daily(const std::filesystem::path& root, bool on);
// As the list and the history have it: canonical_root() in UTF-8.
std::string daily_root(const std::filesystem::path&);

// Runs a program without a window or output and waits for it. -1: it could not be started.
int run_quietly(const std::vector<std::string>& command);
std::filesystem::path this_program();      // for an AppImage: its file, not where it is mounted

// Gives the session the folder as it is now: the saved scan brought up to date, or else a new one, saved for the next time.
ScanError scan_up_to_date(Session&, const std::filesystem::path& root, ScanStats&, ScanProgress* = nullptr);

// Whether both times are on one day of the calendar of this computer.
bool same_day(std::int64_t a, std::int64_t b);

// What `daily run` does for one folder.
struct DailyResult {
    Kept kept = Kept::Failed;
    std::string problem;        // why it failed
};
// Known if a state of the same day is there, whoever has kept it. By the calendar and not by the hours between: a state
// of yesterday afternoon must not take the place of the one of today at noon.
DailyResult keep_today(const std::filesystem::path& root, const History&, std::int64_t now);
// All of `daily run` for a program without a console: every folder of the list. The exit code.
int run_daily() noexcept;

} // namespace wtng
