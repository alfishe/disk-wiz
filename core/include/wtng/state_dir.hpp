// state_dir.hpp — where the programs of this project keep what lasts longer than a run: the address of
// the server, the history of sizes. Header only: the MCP bridge needs it and does not link the engine.
#pragma once

#include <cstdlib>
#include <filesystem>
#include <string>

#if defined(_WIN32)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

namespace wtng {

inline std::filesystem::path env_path(const char* name) {
#if defined(_WIN32)
    const std::filesystem::path wide(name);
    std::wstring value(32767, L'\0');
    const DWORD n = ::GetEnvironmentVariableW(wide.c_str(), value.data(), static_cast<DWORD>(value.size()));
    value.resize(n < value.size() ? n : 0);
    return value;
#else
    const char* value = std::getenv(name);
    return value ? value : "";
#endif
}

inline std::filesystem::path state_dir() {
    if (auto p = env_path("WTNG_STATE_DIR"); !p.empty()) return p;
#if defined(_WIN32)
    if (auto p = env_path("LOCALAPPDATA"); !p.empty()) return p / "wtng";
    return env_path("USERPROFILE") / ".wtng";
#elif defined(__APPLE__)
    return env_path("HOME") / "Library" / "Application Support" / "wtng";
#else
    if (auto p = env_path("XDG_STATE_HOME"); p.is_absolute()) return p / "wtng";
    return env_path("HOME") / ".local" / "state" / "wtng";
#endif
}

// The sizes of earlier days, shared by the server and the graphical shells.
inline std::filesystem::path history_dir() { return state_dir() / "history"; }

} // namespace wtng
