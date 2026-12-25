// ascii.hpp — ASCII-only case folding for names (no locale, no allocation).
#pragma once

#include <cstddef>
#include <string_view>

namespace wtng {

constexpr char ascii_lower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c | 0x20) : c;
}

inline bool contains_nocase(std::string_view hay, std::string_view needle) noexcept {
    if (needle.empty()) return true;
    if (hay.size() < needle.size()) return false;
    const char first = ascii_lower(needle[0]);
    const std::size_t last = hay.size() - needle.size();
    for (std::size_t i = 0; i <= last; ++i) {
        if (ascii_lower(hay[i]) != first) continue;
        std::size_t k = 1;
        while (k < needle.size() && ascii_lower(hay[i + k]) == ascii_lower(needle[k])) ++k;
        if (k == needle.size()) return true;
    }
    return false;
}

}  // namespace wtng
