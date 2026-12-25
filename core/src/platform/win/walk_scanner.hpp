// platform/win/walk_scanner.hpp — the Windows directory walker ("win-walk").
#pragma once

#include "wtng/scanner.hpp"

#include <memory>

namespace wtng {

std::unique_ptr<Scanner> make_win_walker();

} // namespace wtng
