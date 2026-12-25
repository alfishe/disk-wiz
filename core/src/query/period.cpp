// period.cpp — see period.hpp.
#include "wtng/period.hpp"

#include <array>
#include <cmath>
#include <cstdlib>
#include <string>

namespace wtng {

std::optional<double> parse_period(std::string_view text) {
    constexpr std::string_view kBlank = " \t";
    const auto trimmed = [&](std::string_view s) {
        const auto first = s.find_first_not_of(kBlank);
        if (first == std::string_view::npos) return std::string_view{};
        return s.substr(first, s.find_last_not_of(kBlank) - first + 1);
    };
    text = trimmed(text);
    // Only what a person writes: strtod alone would take "0x10", "inf" and "nan" too.
    const std::size_t digits = text.find_first_not_of("0123456789.");
    const std::string number(text.substr(0, digits));
    if (number.empty()) return std::nullopt;
    char* end = nullptr;
    const double value = std::strtod(number.c_str(), &end);
    if (end != number.c_str() + number.size() || !std::isfinite(value)) return std::nullopt;

    std::string unit(trimmed(digits == std::string_view::npos ? std::string_view{} : text.substr(digits)));
    for (char& c : unit) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    struct Unit { std::string_view name; double seconds; };
    static constexpr std::array<Unit, 21> kUnits = {{
        {"", 86400},
        {"m", 60}, {"min", 60}, {"mins", 60}, {"minute", 60}, {"minutes", 60},
        {"h", 3600}, {"hr", 3600}, {"hour", 3600}, {"hours", 3600},
        {"d", 86400}, {"day", 86400}, {"days", 86400},
        {"w", 7 * 86400}, {"week", 7 * 86400}, {"weeks", 7 * 86400},
        {"mo", 30 * 86400}, {"month", 30 * 86400}, {"months", 30 * 86400},
        {"y", 365 * 86400}, {"year", 365 * 86400},
    }};
    if (unit == "years" || unit == "yr") unit = "y";
    for (const Unit& u : kUnits) {
        if (u.name == unit) return value * u.seconds;
    }
    return std::nullopt;
}

} // namespace wtng
