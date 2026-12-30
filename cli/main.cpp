// cli/main.cpp — command-line scanner. Links wtng_core directly (no C ABI needed in-process).
//
// On Windows, when scanning a volume root (e.g. C:\) without admin elevation, automatically
// re-launches itself via ShellExecuteEx("runas") to request UAC elevation. The elevated
// process then uses the fast NTFS MFT scanner instead of the slow generic walker.
#include "coverage_command.hpp"
#include "daily_command.hpp"
#include "report_command.hpp"
#include "wtng/human_units.hpp"
#include "wtng/volumes.hpp"
#include "wtng/human_units.hpp"
#include "wtng/session.hpp"
#ifdef WTNG_WITH_SERVER
#include "serve.hpp"
#endif

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

namespace {
std::string human(std::uint64_t b) {
    char buf[64]; wtng::util::format_bytes(buf, sizeof(buf), b); return buf;
}

#ifdef _WIN32
bool is_volume_root(const std::filesystem::path& p) {
    // A path like "C:\" or "C:" is a volume root.
    auto root = p.root_path();
    if (root.empty()) return false;
    // Check if the path IS the root (no deeper components).
    // weakly_canonical handles trailing slash variations.
    std::error_code ec;
    auto canonical = std::filesystem::weakly_canonical(p, ec);
    if (ec) canonical = p;
    auto canon_root = std::filesystem::weakly_canonical(root, ec);
    if (ec) canon_root = root;
    return canonical == canon_root;
}

bool process_is_elevated() {
    HANDLE tok = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &tok)) return false;
    TOKEN_ELEVATION el{}; DWORD got = 0;
    BOOL ok = ::GetTokenInformation(tok, TokenElevation, &el, sizeof(el), &got);
    ::CloseHandle(tok);
    return ok && el.TokenIsElevated != 0;
}

// Re-launch the current executable with the same arguments, requesting UAC elevation.
// Returns true if the elevated process was launched, false on failure.
bool relaunch_elevated(int argc, char** argv) {
    // Build the command line from argv (properly quoted).
    std::string params;
    for (int i = 1; i < argc; ++i) {
        if (i > 1) params += ' ';
        // Quote args that contain spaces.
        std::string arg = argv[i];
        if (arg.find(' ') != std::string::npos) {
            params += '"';
            params += arg;
            params += '"';
        } else {
            params += arg;
        }
    }

    // Get our own exe path.
    char exe_buf[MAX_PATH];
    GetModuleFileNameA(nullptr, exe_buf, MAX_PATH);

    SHELLEXECUTEINFOA sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = "runas";
    sei.lpFile = exe_buf;
    sei.lpParameters = params.c_str();
    sei.nShow = SW_SHOWNORMAL;

    if (!::ShellExecuteExA(&sei)) {
        return false;
    }

    // Wait for the elevated process to finish so the original console stays alive.
    if (sei.hProcess) {
        ::WaitForSingleObject(sei.hProcess, INFINITE);
        ::CloseHandle(sei.hProcess);
    }
    return true;
}
#endif
} // namespace

// The drives worth a scan: the list of wtng/volumes.hpp, which the windows and the server show too.
static int volumes_command() {
    const auto human = [](std::uint64_t bytes) {
        char text[32];
        wtng::util::format_bytes(text, sizeof text, bytes);
        return std::string(text);
    };
    for (const wtng::Volume& v : wtng::volumes()) {
        const std::string sizes = v.ready ? human(v.available) + " available of " + human(v.total) : "did not answer in time";
        std::printf("%-28s %-10s %s%s\n", v.path.c_str(), v.file_system.c_str(), sizes.c_str(), v.network ? ", network drive" : "");
    }
    return 0;
}

int main(int argc, char** argv) {
#ifdef WTNG_WITH_SERVER
    if (argc > 1 && std::string(argv[1]) == "serve") return wtng::server::serve({argv + 2, argv + argc});
#endif
    if (argc > 1 && std::string(argv[1]) == "daily") return daily_command(argc, argv);
    if (argc > 1 && std::string(argv[1]) == "report") return report_command(argc, argv);
    if (argc > 1 && std::string(argv[1]) == "coverage") return coverage_command(argc, argv);
    if (argc > 1 && std::string(argv[1]) == "volumes") return volumes_command();
    std::vector<std::filesystem::path> roots;
    std::size_t top_n = 10;
#ifdef _WIN32
    bool no_elevate = false;
#endif
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--top" && i + 1 < argc) top_n = std::stoul(argv[++i]);
#ifdef _WIN32
        else if (a == "--no-elevate") no_elevate = true;
#endif
        else if (a == "-h" || a == "--help") {
#ifdef _WIN32
            std::printf("usage: wtng-cli <path> [<path>...] [--top N] [--no-elevate]\n"
                        "       wtng-cli report [--help]    what took the space lately and what could go, on one screen\n"
                        "       wtng-cli serve [--help]     answer questions over HTTP (for agents)\n"
                        "       wtng-cli daily [--help]     keep the sizes of a folder every day\n"
                        "       wtng-cli coverage <path>    how much of it the rules give to a program and a kind\n"
                        "       wtng-cli volumes            the drives worth a scan, as the windows and the server list them\n"
                        "\n"
                        "Options:\n"
                        "  --top N        show top N largest items (default 10)\n"
                        "  --no-elevate   skip auto-elevation, use generic walker\n"
                        "\n"
                        "When scanning a volume root (e.g. C:\\) without admin rights,\n"
                        "the tool automatically requests elevation via UAC to use the\n"
                        "fast NTFS MFT scanner. Use --no-elevate to prevent this.\n");
#else
            std::printf("usage: wtng-cli <path> [<path>...] [--top N]\n"
                        "       wtng-cli report [--help]    what took the space lately and what could go, on one screen\n"
                        "       wtng-cli serve [--help]     answer questions over HTTP (for agents)\n"
                        "       wtng-cli daily [--help]     keep the sizes of a folder every day\n"
                        "       wtng-cli coverage <path>    how much of it the rules give to a program and a kind\n"
                        "       wtng-cli volumes            the drives worth a scan, as the windows and the server list them\n"
                        "\n"
                        "Options:\n"
                        "  --top N        show top N largest items (default 10)\n");
#endif
            return 0;
        } else roots.emplace_back(a);
    }
    if (roots.empty()) roots.emplace_back(".");

#ifdef _WIN32
    // Auto-elevate if scanning a volume root and not already elevated.
    if (!no_elevate && !process_is_elevated()) {
        bool any_volume = false;
        for (const auto& r : roots) {
            if (is_volume_root(r)) { any_volume = true; break; }
        }
        if (any_volume) {
            std::printf("Volume root scan detected — requesting admin elevation...\n");
            if (relaunch_elevated(argc, argv)) {
                return 0;  // elevated child did the work
            }
            // UAC was declined or relaunch failed — fall through to generic walker.
            std::fprintf(stderr,
                "Elevation declined or failed. Falling back to a directory walk.\n"
                "Note: a directory walk skips directories it cannot read, so the total\n"
                "size will be lower than actual disk usage.\n\n");
        }
    }
#endif

    wtng::Session session;
    wtng::ScanStats st;
    wtng::ScanOptions opts;
    opts.track_changes = false;   // scans once and exits: no use for a change history
    opts.use_cache = false;       // so nothing would bring an old snapshot up to date: the disk as it is now,
    opts.save_cache = false;      // and the snapshot of the windows, which has its place in the history, stays
    wtng::ScanError err = session.scan(roots, opts, st);
    if (err != wtng::ScanError::Ok) {
        std::fprintf(stderr, "scan failed: %s\n", st.error.c_str());
        return 1;
    }

    std::printf("backend: %s\n", st.backend.c_str());
    std::printf("files:   %llu\n", (unsigned long long)st.files);
    std::printf("folders: %llu\n", (unsigned long long)st.dirs);
    std::printf("size:    %s\n", human(st.bytes_logical).c_str());
    std::printf("time:    %.1f ms\n", st.wall_ms);
    if (st.unreadable) std::printf("folders that could not be read: %llu (what is in them is not counted)\n", (unsigned long long)st.unreadable);

    // Show the largest immediate children of the root, by rolled-up size.
    if (auto ep = session.epoch()) {
        wtng::NodeId root = ep->root();
        std::vector<wtng::NodeId> kids(ep->children(root).begin(), ep->children(root).end());
        std::sort(kids.begin(), kids.end(), [&](auto a, auto b) {
            return ep->subtree_logical(a) > ep->subtree_logical(b);
        });
        std::printf("\ntop %zu under %s:\n", top_n, std::string(ep->name(root)).c_str());
        for (std::size_t i = 0; i < kids.size() && i < top_n; ++i) {
            wtng::NodeId k = kids[i];
            std::printf("  %-12s  %s%s\n", human(ep->subtree_logical(k)).c_str(),
                        std::string(ep->name(k)).c_str(), ep->is_dir(k) ? "/" : "");
        }
    }
    return st.files == 0 && st.dirs == 0 ? 1 : 0;
}
