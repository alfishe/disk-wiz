// launcher.cpp — see launcher.hpp.
#include "launcher.hpp"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <utility>

#if defined(_WIN32)
#  include <windows.h>
#else
#  include <fcntl.h>
#  include <signal.h>
#  include <spawn.h>
#  include <sys/wait.h>
#  include <unistd.h>
#  if defined(__APPLE__)
#    include <mach-o/dyld.h>
#  endif
extern char** environ;
#endif

namespace wtng::bridge {

namespace fs = std::filesystem;

namespace {

fs::path this_program() {
#if defined(_WIN32)
    std::wstring path(32767, L'\0');
    path.resize(::GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    return path;
#elif defined(__APPLE__)
    std::uint32_t size = 0;
    ::_NSGetExecutablePath(nullptr, &size);
    std::string path(size, '\0');
    if (::_NSGetExecutablePath(path.data(), &size) != 0) return {};
    std::error_code ec;
    return fs::canonical(path.c_str(), ec);
#else
    std::error_code ec;
    return fs::read_symlink("/proc/self/exe", ec);
#endif
}

} // namespace

fs::path find_server_program() {
#if defined(_WIN32)
    constexpr const char* kName = "wtng-cli.exe";
    const wchar_t* given = ::_wgetenv(L"WTNG_CLI");
#else
    constexpr const char* kName = "wtng-cli";
    const char* given = std::getenv("WTNG_CLI");
#endif
    if (given && *given) return given;
    const fs::path dir = this_program().parent_path();
    // Installed side by side; build/bridge and build/cli; with a configuration directory in between.
    for (const fs::path& p : {dir / kName, dir.parent_path() / "cli" / kName, dir.parent_path().parent_path() / "cli" / dir.filename() / kName}) {
        std::error_code ec;
        if (fs::is_regular_file(p, ec)) return p;
    }
    return {};
}

Launched::Launched(Launched&& other) noexcept : process_(std::exchange(other.process_, 0)) {}

#if defined(_WIN32)

std::optional<Launched> Launched::start(const fs::path& program, std::string& problem) {
    std::wstring line = L"\"" + program.wstring() + L"\" serve";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    const DWORD flags = CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP;
    // Out of the job object of the agent, if that is allowed, or the server dies with it.
    if (!::CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, flags | CREATE_BREAKAWAY_FROM_JOB, nullptr, nullptr, &si, &pi) &&
        !::CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, flags, nullptr, nullptr, &si, &pi)) {
        problem = "Windows error " + std::to_string(::GetLastError());
        return {};
    }
    ::CloseHandle(pi.hThread);
    return Launched(reinterpret_cast<std::intptr_t>(pi.hProcess));
}

std::optional<int> Launched::exit_code() {
    const HANDLE h = reinterpret_cast<HANDLE>(process_);
    DWORD code = 0;
    if (::WaitForSingleObject(h, 0) != WAIT_OBJECT_0 || !::GetExitCodeProcess(h, &code)) return {};
    return static_cast<int>(code);
}

Launched::~Launched() { if (process_) ::CloseHandle(reinterpret_cast<HANDLE>(process_)); }

#else

std::optional<Launched> Launched::start(const fs::path& program, std::string& problem) {
    posix_spawn_file_actions_t files;
    ::posix_spawn_file_actions_init(&files);
    // Above all not our stdout: the agent reads the protocol from it, and waits for its end.
    ::posix_spawn_file_actions_addopen(&files, 0, "/dev/null", O_RDONLY, 0);
    ::posix_spawn_file_actions_addopen(&files, 1, "/dev/null", O_WRONLY, 0);
    ::posix_spawn_file_actions_addopen(&files, 2, "/dev/null", O_WRONLY, 0);
    posix_spawnattr_t attributes;
    ::posix_spawnattr_init(&attributes);
    sigset_t none, defaults;
    sigemptyset(&none);
    sigemptyset(&defaults);
    sigaddset(&defaults, SIGPIPE);
    ::posix_spawnattr_setsigmask(&attributes, &none);
    ::posix_spawnattr_setsigdefault(&attributes, &defaults);
    int flags = POSIX_SPAWN_SETSID | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF;
#if defined(__APPLE__)
    flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
#endif
    ::posix_spawnattr_setflags(&attributes, static_cast<short>(flags));
    std::string name = program.string(), command = "serve";
    char* const argv[] = {name.data(), command.data(), nullptr};
    pid_t pid = 0;
    const int rc = ::posix_spawn(&pid, name.c_str(), &files, &attributes, argv, environ);
    ::posix_spawnattr_destroy(&attributes);
    ::posix_spawn_file_actions_destroy(&files);
    if (rc != 0) {
        problem = std::strerror(rc);
        return {};
    }
    return Launched(pid);
}

std::optional<int> Launched::exit_code() {
    int status = 0;
    if (::waitpid(static_cast<pid_t>(process_), &status, WNOHANG) != process_) return {};
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

Launched::~Launched() = default;

#endif

} // namespace wtng::bridge
