// period.hpp — a length of time as people write it: "90m", "6h", "3d", "2w", "1y".
#pragma once

#include <optional>
#include <string_view>

namespace wtng {

// In seconds. A number alone is days, as the query language always took it. Units, in any case: m or min (minutes),
// h (hours), d (days), w (weeks), mo (30 days), y (365 days), and these words written out. Empty for anything
// else: another unit, no number, a negative one or one that is not finite. A unit taken for days by mistake would
// answer about the wrong period without a word.
std::optional<double> parse_period(std::string_view text);

} // namespace wtng
