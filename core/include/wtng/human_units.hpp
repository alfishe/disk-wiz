// human_units.hpp — format byte counts as human-readable strings (e.g. "12.34 GB").
// Shared by the CLI and the Qt shell to avoid duplication.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace wtng::util {

inline void format_bytes(char* buf, std::size_t buf_size, std::uint64_t b) {
    const char* unit[] = {"B", "KB", "MB", "GB", "TB", "PB"};
    double v = static_cast<double>(b);
    int i = 0;
    while (v >= 1024.0 && i < 5) { v /= 1024.0; ++i; }
    std::snprintf(buf, buf_size, "%.2f %s", v, unit[i]);
}

inline std::size_t human_bytes(std::uint64_t b, char* buf, std::size_t buf_size) {
    format_bytes(buf, buf_size, b);
    return std::strlen(buf);
}

} // namespace wtng::util
