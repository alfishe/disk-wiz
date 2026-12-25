// unreadable.hpp — which failures to list a directory mean that something is missing from a scan.
#pragma once

#include <cerrno>

namespace wtng::detail {

#if !defined(_WIN32)
// Not one that was removed or replaced meanwhile, nor a cloud folder whose contents are not here.
inline bool means_unreadable(int error) {
    return error != ENOENT && error != ENOTDIR && error != ELOOP && error != EDEADLK;
}
#endif

} // namespace wtng::detail
