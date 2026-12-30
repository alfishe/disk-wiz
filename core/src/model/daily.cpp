// daily.cpp — see daily.hpp.
#include "wtng/daily.hpp"

#include "wtng/fs_entry.hpp"
#include "wtng/session.hpp"
#include "wtng/shared_io.hpp"
#include "wtng/state_dir.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <fstream>

#if defined(_WIN32)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#else
#  include <cerrno>
#  include <csignal>
#  include <fcntl.h>
#  include <spawn.h>
#  include <sys/wait.h>
#  include <unistd.h>
#  if defined(__APPLE__)
#    include <mach-o/dyld.h>
#  endif
extern char** environ;
#endif

namespace wtng {
namespace {

namespace fs = std::filesystem;
using json = nlohmann::ordered_json;

std::string xml(std::string_view text) {
    std::string out;
    for (const char c : text) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default: out += c;
        }
    }
    return out;
}

// One argument of ExecStart: quoted, with what systemd would replace taken literally.
std::string systemd_word(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '\\' || c == '"') out += '\\';
        if (c == '%' || c == '$') out += c;
        out += c;
    }
    return out + '"';
}

#if defined(_WIN32)
std::string utf16_file(const std::string& utf8) {
    const std::wstring wide = utf8_path(utf8).native();   // no path, but the one conversion there is
    std::string out = "\xFF\xFE";
    for (const wchar_t c : wide) { out += static_cast<char>(c & 0xFF); out += static_cast<char>(c >> 8); }
    return out;
}
// An option of conhost.exe since Windows 10 1809; without it a console window flashes up.
bool has_headless_console() {
    using Version = LONG(WINAPI*)(OSVERSIONINFOW*);
    const HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
    const auto version = ntdll ? reinterpret_cast<Version>(reinterpret_cast<void*>(::GetProcAddress(ntdll, "RtlGetVersion"))) : nullptr;
    OSVERSIONINFOW v{};
    v.dwOSVersionInfoSize = sizeof v;
    return version && version(&v) == 0 && v.dwBuildNumber >= 17763;
}
#endif

bool write_file(const fs::path& path, const std::string& bytes, std::string& problem) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    const fs::path part = path.parent_path() / (to_utf8(path.filename()) + ".part");
    {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        out << bytes;
        out.close();
        if (!out) ec = std::make_error_code(std::errc::io_error);
    }
    if (!ec && replace_file(part, path)) return true;
    problem = "cannot write " + to_utf8(path);
    std::error_code ignored;
    fs::remove(part, ignored);
    return false;
}

std::string shown(const std::vector<std::string>& command) {
    std::string out;
    for (const std::string& part : command) out += (out.empty() ? "" : " ") + part;
    return out;
}

} // namespace

// ---- the job ----

std::string launchd_plist(const std::string& program) {
    // At noon, or on waking up if the computer slept then.
    return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
           "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
           "<plist version=\"1.0\">\n<dict>\n"
           "    <key>Label</key><string>org.wtng.daily</string>\n"
           "    <key>ProgramArguments</key>\n    <array><string>" + xml(program) + "</string><string>daily</string><string>run</string></array>\n"
           "    <key>StartCalendarInterval</key><dict><key>Hour</key><integer>12</integer><key>Minute</key><integer>0</integer></dict>\n"
           "    <key>ProcessType</key><string>Background</string>\n"
           "    <key>LowPriorityIO</key><true/>\n"
           "    <key>Nice</key><integer>10</integer>\n"
           "</dict>\n</plist>\n";
}

std::string systemd_service(const std::string& program) {
    return "[Unit]\nDescription=Keep the sizes of folders for DiskWiz\n\n"
           "[Service]\nType=oneshot\nExecStart=" + systemd_word(program) + " daily run\nNice=10\nIOSchedulingClass=idle\n";
}

std::string systemd_timer() {
    return "[Unit]\nDescription=Keep the sizes of folders for DiskWiz once a day\n\n"
           "[Timer]\nOnCalendar=*-*-* 12:00:00\nPersistent=true\nRandomizedDelaySec=10min\n\n"
           "[Install]\nWantedBy=timers.target\n";
}

std::string windows_task(const std::string& program, bool hide_console) {
    const std::string command = hide_console ? "conhost.exe" : program;
    const std::string arguments = hide_console ? "--headless \"" + program + "\" daily run" : "daily run";
    return "<?xml version=\"1.0\" encoding=\"UTF-16\"?>\n"
           "<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\n"
           "  <RegistrationInfo><Description>Keeps the sizes of folders for DiskWiz once a day</Description></RegistrationInfo>\n"
           "  <Triggers><CalendarTrigger><StartBoundary>2026-01-01T12:00:00</StartBoundary>"
           "<ScheduleByDay><DaysInterval>1</DaysInterval></ScheduleByDay></CalendarTrigger></Triggers>\n"
           "  <Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy><StartWhenAvailable>true</StartWhenAvailable>"
           "<ExecutionTimeLimit>PT4H</ExecutionTimeLimit><Priority>8</Priority></Settings>\n"
           "  <Actions><Exec><Command>" + xml(command) + "</Command><Arguments>" + xml(arguments) + "</Arguments></Exec></Actions>\n"
           "</Task>\n";
}

DailyJob daily_job(const fs::path& home, const fs::path& program, bool console) {
    (void)console;
    DailyJob job;
    const std::string exe = to_utf8(program);
#if defined(_WIN32)
    const fs::path file = home / "wtng-daily.xml";
    job.files = {{file, utf16_file(windows_task(exe, console && has_headless_console()))}};
    job.on = {{"schtasks.exe", "/Create", "/F", "/TN", "wtng-daily", "/XML", to_utf8(file)}};
    job.off = {{"schtasks.exe", "/Delete", "/F", "/TN", "wtng-daily"}};
    job.keep_files = false;
#elif defined(__APPLE__)
    const fs::path file = home / "Library" / "LaunchAgents" / "org.wtng.daily.plist";
    const std::string session = "gui/" + std::to_string(::getuid());
    job.files = {{file, launchd_plist(exe)}};
    job.on = {{"/bin/launchctl", "bootstrap", session, to_utf8(file)}};
    job.off = {{"/bin/launchctl", "bootout", session + "/org.wtng.daily"}};
#else
    const char* config = std::getenv("XDG_CONFIG_HOME");
    const fs::path units = (config && *config == '/' ? fs::path(config) : home / ".config") / "systemd" / "user";
    job.files = {{units / "wtng-daily.service", systemd_service(exe)}, {units / "wtng-daily.timer", systemd_timer()}};
    job.on = {{"systemctl", "--user", "daemon-reload"}, {"systemctl", "--user", "enable", "--now", "wtng-daily.timer"}};
    job.off = {{"systemctl", "--user", "disable", "--now", "wtng-daily.timer"}};
#endif
    return job;
}

fs::path daily_home() {
#if defined(_WIN32)
    return state_dir();
#else
    return env_path("HOME");
#endif
}

fs::path outside_of_image(const fs::path& program, const fs::path& mounted, const fs::path& image) {
    if (!mounted.is_absolute() || !image.is_absolute()) return program;
    const auto [end, _] = std::mismatch(mounted.begin(), mounted.end(), program.begin(), program.end());
    return end == mounted.end() ? image : program;
}

std::string passing_place(const fs::path& program) {
    const std::string at = to_utf8(program);
    if (at.empty()) return "it is not known where this program is";
    // macOS runs an application that was downloaded and never moved from a read-only copy with a random name.
    if (at.find("/AppTranslocation/") != std::string::npos) return "move the application to the Applications folder first, and start it from there";
    if (at.starts_with("/Volumes/") && at.find(".app/Contents/MacOS/") != std::string::npos) {
        std::error_code ec;
        const fs::space_info room = fs::space(program, ec);
        if (!ec && room.free == 0) return "copy the application from the disk image first, and start the copy";
    }
    return {};
}

// ---- the list ----

std::string daily_root(const fs::path& root) { return to_utf8(canonical_root(root)); }

std::vector<std::string> Daily::roots() const {
    const json list = json::parse(read_file(list_), nullptr, /*allow_exceptions=*/false);
    std::vector<std::string> out;
    if (!list.is_array()) return out;
    for (const json& root : list) if (root.is_string()) out.push_back(daily_root(utf8_path(root.get<std::string>())));
    return out;
}

bool Daily::write(const std::vector<std::string>& roots, std::string& problem) const {
    std::string text;
    try {
        text = json(roots).dump(1);
    } catch (const json::exception&) {
        problem = "the name of the folder is not UTF-8";
        return false;
    }
    return write_file(list_, text + '\n', problem);
}

bool Daily::switch_on(std::string& problem) const {
    for (const auto& [path, bytes] : job_.files) if (!write_file(path, bytes, problem)) return false;
    for (const auto& command : job_.off) (void)run_(command);   // the program may have moved since
    bool ok = true;
    for (const auto& command : job_.on) {
        if (run_(command) == 0) continue;
        problem = "the scheduler of the system refused: " + shown(command);
        ok = false;
        break;
    }
    if (!ok || !job_.keep_files) {
        std::error_code ec;
        for (const auto& [path, _] : job_.files) fs::remove(path, ec);
    }
    return ok;
}

bool Daily::switch_off(std::string& problem) const {
    bool ok = true;
    for (const auto& command : job_.off) {
        if (run_(command) == 0) continue;
        problem = "the scheduler of the system refused: " + shown(command);
        ok = false;
    }
    std::error_code ec;
    for (const auto& [path, _] : job_.files) fs::remove(path, ec);
    return ok;
}

bool Daily::add(const fs::path& root, std::string& problem) {
    std::error_code ec;
    if (!fs::is_directory(root, ec)) {
        problem = "there is no such folder: " + to_utf8(root);
        return false;
    }
    std::vector<std::string> list = roots();
    const std::vector<std::string> before = list;
    if (const std::string name = daily_root(root); std::find(list.begin(), list.end(), name) == list.end()) list.push_back(name);
    if (!write(list, problem)) return false;
    if (switch_on(problem)) return true;
    std::string ignored;
    if (before.empty()) fs::remove(list_, ec);
    else (void)write(before, ignored);
    return false;
}

bool Daily::remove(const fs::path& root, std::string& problem) {
    std::vector<std::string> list = roots();
    if (std::erase(list, daily_root(root)) == 0) {
        problem = "this folder is not on the list: " + daily_root(root);
        return false;
    }
    if (!list.empty()) return write(list, problem);
    std::error_code ec;
    fs::remove(list_, ec);      // first: a job that stays by mistake then has nothing to do
    return switch_off(problem);
}

Daily daily_of_the_user(bool console) { return {state_dir(), daily_job(daily_home(), this_program(), console), run_quietly}; }

std::string switch_daily(const fs::path& root, bool on) {
    std::string problem = on ? passing_place(this_program()) : std::string();
    if (!problem.empty()) return problem;
    Daily daily = daily_of_the_user(/*console=*/false);
    const bool ok = on ? daily.add(root, problem) : daily.remove(root, problem);
    return ok ? std::string() : problem.empty() ? "it did not work" : problem;
}

// ---- the run ----

ScanError scan_up_to_date(Session& session, const fs::path& root, ScanStats& stats, ScanProgress* progress) {
    ScanOptions options;
    options.track_changes = false;
    options.progress = progress;
    options.cache_only = true;
    if (session.scan({root}, options, stats) == ScanError::Ok) {
        options.cache_only = false;
        std::uint32_t applied = 0;
        return session.catch_up({root}, options, applied, &stats);
    }
    options.cache_only = false;
    options.use_cache = false;
    return session.scan({root}, options, stats);
}

bool same_day(std::int64_t a, std::int64_t b) {
    const auto local = [](std::int64_t unix_time, std::tm& out) {
        const std::time_t t = static_cast<std::time_t>(unix_time);
#if defined(_WIN32)
        return ::localtime_s(&out, &t) == 0;
#else
        return ::localtime_r(&t, &out) != nullptr;
#endif
    };
    std::tm x{}, y{};
    return local(a, x) && local(b, y) && x.tm_year == y.tm_year && x.tm_yday == y.tm_yday;
}

DailyResult keep_today(const fs::path& root, const History& history, std::int64_t now) {
    const auto times = history.times(daily_root(root));
    if (std::any_of(times.begin(), times.end(), [&](std::int64_t t) { return same_day(t, now); })) return {Kept::Known, {}};
    Session session;
    ScanStats stats;
    const ScanError error = scan_up_to_date(session, root, stats);
    const EpochPtr epoch = session.epoch();
    if (error != ScanError::Ok || !epoch) return {Kept::Failed, stats.error.empty() ? std::string(to_string(error)) : stats.error};
    const Kept kept = remember(history, *epoch, classify(*epoch));
    return {kept, kept == Kept::Failed ? "the history could not be written" : ""};
}

int run_daily() noexcept {
    try {
        const History history(history_dir());
        int failed = 0;
        for (const std::string& root : Daily(state_dir(), {}, {}).roots()) {
            failed += keep_today(utf8_path(root), history, std::time(nullptr)).kept == Kept::Failed;
        }
        return failed ? 1 : 0;
    } catch (...) {
        return 1;
    }
}

// ---- programs ----

#if defined(_WIN32)

fs::path this_program() {
    std::wstring name(32768, L'\0');
    name.resize(::GetModuleFileNameW(nullptr, name.data(), static_cast<DWORD>(name.size())));
    return name;
}

int run_quietly(const std::vector<std::string>& command) {
    std::wstring line;
    for (const std::string& part : command) {   // no argument here has a quote or ends with a backslash
        if (!line.empty()) line += L' ';
        const std::wstring wide = utf8_path(part).native();
        const bool quotes = wide.empty() || wide.find_first_of(L" \t") != std::wstring::npos;   // cmd.exe takes no more than it needs
        line += quotes ? L'"' + wide + L'"' : wide;
    }
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!::CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return -1;
    ::CloseHandle(pi.hThread);
    DWORD code = 1;
    ::WaitForSingleObject(pi.hProcess, INFINITE);
    ::GetExitCodeProcess(pi.hProcess, &code);
    ::CloseHandle(pi.hProcess);
    return static_cast<int>(code);
}

#else

fs::path this_program() {
#  if defined(__APPLE__)
    std::uint32_t size = 0;
    (void)::_NSGetExecutablePath(nullptr, &size);
    std::string name(size, '\0');
    if (::_NSGetExecutablePath(name.data(), &size) != 0) return {};
    name.resize(name.find('\0'));
    std::error_code ec;
    const fs::path real = fs::canonical(name, ec);
    return ec ? fs::path(name) : real;
#  else
    std::error_code ec;
    return outside_of_image(fs::read_symlink("/proc/self/exe", ec), env_path("APPDIR"), env_path("APPIMAGE"));
#  endif
}

int run_quietly(const std::vector<std::string>& command) {
    std::vector<std::string> parts = command;
    std::vector<char*> argv;
    for (std::string& part : parts) argv.push_back(part.data());
    argv.push_back(nullptr);
    posix_spawn_file_actions_t files;
    ::posix_spawn_file_actions_init(&files);
    ::posix_spawn_file_actions_addopen(&files, 0, "/dev/null", O_RDONLY, 0);
    ::posix_spawn_file_actions_addopen(&files, 1, "/dev/null", O_WRONLY, 0);
    ::posix_spawn_file_actions_addopen(&files, 2, "/dev/null", O_WRONLY, 0);
    pid_t pid = 0;
    const int rc = ::posix_spawnp(&pid, argv[0], &files, nullptr, argv.data(), environ);
    ::posix_spawn_file_actions_destroy(&files);
    if (rc != 0) return -1;
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0) if (errno != EINTR) return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

#endif

} // namespace wtng
