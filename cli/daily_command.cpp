#include "daily_command.hpp"

#include "wtng/daily.hpp"
#include "wtng/fs_entry.hpp"
#include "wtng/state_dir.hpp"

#include <cstdio>
#include <ctime>
#include <string>
#include <vector>

#if defined(_WIN32)
#  include <windows.h>
#  include <shellapi.h>
#endif

namespace {

constexpr const char* kUsage =
    "usage: wtng-cli daily on <path>     keep the sizes of this folder or drive every day\n"
    "       wtng-cli daily off <path>    stop that\n"
    "       wtng-cli daily status        what is kept, and since when\n"
    "       wtng-cli daily run [<path>]  do it now; this is what the scheduler of the system starts\n"
    "\n"
    "\"What took the space\" compares with these states, so without gaps it can tell what grew and\n"
    "what was deleted since any day. Nothing runs in between. After `on`, do not move this program.\n"
#if defined(__APPLE__)
    "\n"
    "macOS asks for access to some folders for every program by itself: give this program Full Disk\n"
    "Access in the System Settings, or those folders are missing from the daily sizes.\n"
#endif
    ;

// On Windows `argv` has lost what is not in the ANSI code page.
std::vector<std::string> arguments(int argc, char** argv) {
#if defined(_WIN32)
    (void)argc;
    (void)argv;
    std::vector<std::string> out;
    int n = 0;
    if (wchar_t** wide = ::CommandLineToArgvW(::GetCommandLineW(), &n)) {
        for (int i = 2; i < n; ++i) out.push_back(wtng::to_utf8(wide[i]));
        ::LocalFree(wide);
    }
    return out;
#else
    return {argv + 2, argv + argc};
#endif
}

std::string date(std::int64_t unix_time) {
    const std::time_t t = static_cast<std::time_t>(unix_time);
    char text[32] = "";
    if (const std::tm* local = std::localtime(&t)) std::strftime(text, sizeof text, "%Y-%m-%d %H:%M", local);
    return text;
}

} // namespace

int daily_command(int argc, char** argv) {
    const std::vector<std::string> args = arguments(argc, argv);
    const std::string what = args.empty() ? "--help" : args[0];
    const wtng::History history(wtng::history_dir());
    wtng::Daily daily = wtng::daily_of_the_user(/*console=*/true);
    std::string problem;

    if (what == "on" && args.size() == 2) {
        if (!daily.add(wtng::utf8_path(args[1]), problem)) {
            std::fprintf(stderr, "not switched on: %s\n", problem.c_str());
            return 1;
        }
        std::printf("The sizes of %s are kept every day at noon, or when the computer is next on.\n", wtng::daily_root(wtng::utf8_path(args[1])).c_str());
        return 0;
    }
    if (what == "off" && args.size() == 2) {
        if (!daily.remove(wtng::utf8_path(args[1]), problem)) {
            std::fprintf(stderr, "%s\n", problem.c_str());
            return 1;
        }
        std::printf("Switched off. The sizes of earlier days stay.\n");
        return 0;
    }
    if (what == "status" && args.size() == 1) {
        const auto roots = daily.roots();
        if (roots.empty()) std::printf("Nothing is kept every day.\n");
        for (const std::string& root : roots) {
            const auto times = history.times(root);
            if (times.empty()) std::printf("%s: no day yet\n", root.c_str());
            else std::printf("%s: %zu days from %s to %s\n", root.c_str(), times.size(), date(times.front()).c_str(), date(times.back()).c_str());
        }
        return 0;
    }
    if (what == "run" && args.size() <= 2) {
        int failed = 0;
        for (const std::string& root : args.size() == 2 ? std::vector<std::string>{wtng::daily_root(wtng::utf8_path(args[1]))} : daily.roots()) {
            const wtng::DailyResult r = wtng::keep_today(wtng::utf8_path(root), history, std::time(nullptr));
            const char* text = r.kept == wtng::Kept::Added ? "kept" : r.kept == wtng::Kept::Known ? "today's sizes are there already" : r.problem.c_str();
            std::fprintf(r.kept == wtng::Kept::Failed ? stderr : stdout, "%s: %s\n", root.c_str(), text);
            failed += r.kept == wtng::Kept::Failed;
        }
        return failed ? 1 : 0;
    }
    const bool asked = what == "--help" || what == "-h";
    std::fputs(kUsage, asked ? stdout : stderr);
    return asked ? 0 : 2;
}
