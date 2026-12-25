#include "coverage_command.hpp"

#include "wtng/classify.hpp"
#include "wtng/coverage.hpp"
#include "wtng/fs_entry.hpp"
#include "wtng/human_units.hpp"
#include "wtng/session.hpp"

#include <cstdio>
#include <ctime>
#include <filesystem>
#include <string>
#include <vector>

namespace {

constexpr const char* kUsage =
    "usage: wtng-cli coverage <path> [--days N] [--top N]\n"
    "\n"
    "How much of a folder or disk the rules name: the share of bytes that no rule gives to a program,\n"
    "and of the kind \"Other\", of all files and of those changed in the last N days (30), and the\n"
    "places where most of them are (20). What is left should be the user's own files; a place of a\n"
    "program in the list is a rule that is missing.\n";

std::string human(std::uint64_t bytes) {
    char text[32] = {};
    wtng::util::format_bytes(text, sizeof text, bytes);
    return text;
}

double percent(std::uint64_t part, std::uint64_t whole) { return whole ? 100.0 * static_cast<double>(part) / static_cast<double>(whole) : 0.0; }

void print(const char* title, const wtng::CoverageSum& sum) {
    std::printf("%s: %s\n", title, human(sum.bytes).c_str());
    std::printf("  no program  %5.1f %%  %s\n", percent(sum.no_program, sum.bytes), human(sum.no_program).c_str());
    std::printf("  kind Other  %5.1f %%  %s\n", percent(sum.other, sum.bytes), human(sum.other).c_str());
    std::printf("  neither     %5.1f %%  %s\n", percent(sum.neither, sum.bytes), human(sum.neither).c_str());
}

void print(const char* title, const wtng::FileStoreEpoch& ep, const std::vector<wtng::CoveragePlace>& places, std::uint64_t whole) {
    std::printf("\n%s\n", title);
    for (const wtng::CoveragePlace& p : places) {
        // Paths of the store begin with the name of the root.
        const std::string path = wtng::to_utf8((wtng::utf8_path(ep.location()).parent_path() / wtng::utf8_path(ep.path_of(p.dir))).make_preferred());
        std::printf("  %10s  %5.1f %%  %s\n", human(p.bytes).c_str(), percent(p.bytes, whole), path.c_str());
    }
}

} // namespace

int coverage_command(int argc, char** argv) {
    std::vector<std::filesystem::path> roots;
    long days = 30, top = 20;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        const auto number = [&](long& into) {
            char* end = nullptr;
            const long n = i + 1 < argc ? std::strtol(argv[i + 1], &end, 10) : -1;
            if (n < 0 || !end || *end) return false;
            into = n;
            ++i;
            return true;
        };
        if (a == "--help" || a == "-h") {
            std::fputs(kUsage, stdout);
            return 0;
        }
        if (a == "--days" || a == "--top") {
            if (!number(a == "--days" ? days : top)) {
                std::fputs(kUsage, stderr);
                return 2;
            }
        } else {
            roots.push_back(wtng::utf8_path(a));
        }
    }
    if (roots.size() != 1) {
        std::fputs(kUsage, stderr);
        return 2;
    }
    wtng::Session session;
    wtng::ScanStats stats;
    wtng::ScanOptions options;
    options.track_changes = false;      // scans once and exits
    options.use_cache = false;          // the disk as it is,
    options.save_cache = false;         // and nothing is left behind
    if (session.scan(roots, options, stats) != wtng::ScanError::Ok) {
        std::fprintf(stderr, "scan failed: %s\n", stats.error.c_str());
        return 1;
    }
    const auto ep = session.epoch();
    const wtng::Labels labels = wtng::classify(*ep);
    const wtng::Coverage c = wtng::coverage(*ep, labels, static_cast<std::int64_t>(std::time(nullptr)) - days * 86400, static_cast<std::size_t>(top));
    std::printf("backend: %s\n", stats.backend.c_str());
    print("all files", c.all);
    print(("changed in the last " + std::to_string(days) + " days").c_str(), c.recent);
    print("largest places without a program (share of all bytes)", *ep, c.no_program, c.all.bytes);
    print("largest places of the kind Other (share of all bytes)", *ep, c.other, c.all.bytes);
    std::printf("\nendings of the names of the kind Other\n");
    for (const auto& [ending, bytes] : c.other_endings) {
        std::printf("  %10s  %5.1f %%  %s\n", human(bytes).c_str(), percent(bytes, c.all.bytes), ending.empty() ? "(none)" : ("." + ending).c_str());
    }
    return 0;
}
