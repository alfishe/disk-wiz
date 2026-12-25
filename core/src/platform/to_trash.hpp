// platform/to_trash.hpp — the system's part of wtng/to_trash.hpp: `path` exists and may go.
#pragma once

#include "wtng/to_trash.hpp"

#if defined(_WIN32)
#  include "platform/win/directory.hpp"
#endif

namespace wtng::platform {
Trashed to_trash(const std::filesystem::path& path);
#if defined(_WIN32)
inline std::wstring win_extended(const std::filesystem::path& p) { return win::extended(p); }
#endif
}
