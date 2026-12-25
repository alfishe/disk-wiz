// instance.hpp — one server per user, and how others find it (doc 18 §2.1).
#pragma once

#include "wtng/state_dir.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

namespace wtng::server {

using wtng::state_dir;

struct InstanceInfo {
    int port = 0;
    std::int64_t pid = 0;
    std::string token;
    std::string version;
    std::int64_t started = 0;   // Unix time
};

// What <dir>/server.json says; nothing if it is missing or damaged. The server it describes
// may have died: only /health tells.
std::optional<InstanceInfo> read_instance(const std::filesystem::path& dir);

// The right to be the server of `dir`. Held through an OS file lock, so it ends with the process.
class Instance {
public:
    static std::unique_ptr<Instance> acquire(const std::filesystem::path& dir);   // null: taken, or not writable
    ~Instance();                                       // removes server.json, releases the lock
    Instance(const Instance&) = delete;
    Instance& operator=(const Instance&) = delete;

    bool publish(const InstanceInfo& info);            // written whole or not at all, for this user only

private:
    Instance() = default;
    std::filesystem::path dir_;
    std::intptr_t lock_ = -1;
};

std::string random_token();       // 256 bits, hexadecimal
std::int64_t current_pid();

} // namespace wtng::server
