// launcher.hpp — starts `wtng-cli serve` so that it outlives the bridge.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace wtng::bridge {

// The server program: WTNG_CLI, else wtng-cli next to this program or where the build puts it.
// Empty if there is none.
std::filesystem::path find_server_program();

class Launched {
public:
    // Detached: no terminal, no inherited files, not killed together with the bridge.
    static std::optional<Launched> start(const std::filesystem::path& program, std::string& problem);
    std::optional<int> exit_code();      // nothing while it runs

    Launched(Launched&&) noexcept;
    ~Launched();
    Launched& operator=(Launched&&) = delete;

private:
    explicit Launched(std::intptr_t process) : process_(process) {}
    std::intptr_t process_;
};

} // namespace wtng::bridge
