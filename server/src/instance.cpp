// instance.cpp — see instance.hpp.
#include "instance.hpp"
#include "wtng/shared_io.hpp"

#include <nlohmann/json.hpp>

#include <cstdlib>
#include <fstream>
#include <random>

#if defined(_WIN32)
#  include <windows.h>
#else
#  include <cerrno>
#  include <fcntl.h>
#  include <sys/file.h>
#  include <sys/stat.h>
#  include <unistd.h>
#endif

namespace wtng::server {

namespace fs = std::filesystem;
using json = nlohmann::ordered_json;

std::int64_t current_pid() {
#if defined(_WIN32)
    return static_cast<std::int64_t>(::GetCurrentProcessId());
#else
    return ::getpid();
#endif
}

std::string random_token() {
    std::random_device source;   // the system's generator on every platform we build for
    constexpr char kDigits[] = "0123456789abcdef";
    std::string token;
    for (int i = 0; i < 8; ++i) {
        std::uint32_t bits = source();
        for (int k = 0; k < 8; ++k, bits >>= 4) token += kDigits[bits & 15u];
    }
    return token;
}

std::optional<InstanceInfo> read_instance(const fs::path& dir) {
    const json j = json::parse(read_file(dir / "server.json"), nullptr, false);
    if (!j.is_object()) return {};
    try {
        // get() has no defined result for a number with a fraction or out of range.
        for (const char* name : {"port", "pid", "started"}) if (!j.at(name).is_number_integer()) return {};
        const auto port = j.at("port").get<std::int64_t>();
        if (port < 1 || port > 65535) return {};
        InstanceInfo info{static_cast<int>(port), j.at("pid").get<std::int64_t>(), j.at("token").get<std::string>(),
                          j.at("version").get<std::string>(), j.at("started").get<std::int64_t>()};
        if (info.token.empty()) return {};
        return info;
    } catch (const json::exception&) {
        return {};
    }
}

std::unique_ptr<Instance> Instance::acquire(const fs::path& dir) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (!fs::is_directory(dir, ec)) return nullptr;
    const fs::path lock_path = dir / "server.lock";
#if defined(_WIN32)
    // Nobody else may open it while we do: that is the lock.
    const HANDLE h = ::CreateFileW(lock_path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return nullptr;
    const auto lock = reinterpret_cast<std::intptr_t>(h);
#else
    ::chmod(dir.c_str(), 0700);
    const int fd = ::open(lock_path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) return nullptr;
    int rc;
    do rc = ::flock(fd, LOCK_EX | LOCK_NB); while (rc != 0 && errno == EINTR);
    if (rc != 0) {
        ::close(fd);
        return nullptr;
    }
    const std::intptr_t lock = fd;
#endif
    std::unique_ptr<Instance> instance(new Instance);
    instance->dir_ = dir;
    instance->lock_ = lock;
    fs::remove(dir / "server.json", ec);   // left by a server that was killed
    return instance;
}

Instance::~Instance() {
    std::error_code ec;
    fs::remove(dir_ / "server.json", ec);
    // The lock file stays: removing it would let two processes lock two different files.
#if defined(_WIN32)
    ::CloseHandle(reinterpret_cast<HANDLE>(lock_));
#else
    ::close(static_cast<int>(lock_));
#endif
}

bool Instance::publish(const InstanceInfo& info) {
    const std::string text = json{{"port", info.port}, {"pid", info.pid}, {"token", info.token},
                                      {"version", info.version}, {"started", info.started}}.dump() + "\n";
    const fs::path temporary = dir_ / "server.json.new", target = dir_ / "server.json";
#if defined(_WIN32)
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);   // %LOCALAPPDATA% is the user's own
        if (!(out << text) || !out.flush()) return false;
    }
#else
    std::error_code ec;
    fs::remove(temporary, ec);
    const int fd = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    const bool written = ::write(fd, text.data(), text.size()) == static_cast<ssize_t>(text.size());
    if (::close(fd) != 0 || !written) return false;
#endif
    return replace_file(temporary, target);
}

} // namespace wtng::server
