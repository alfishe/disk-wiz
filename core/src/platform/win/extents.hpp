// platform/win/extents.hpp — which files on ReFS (also a Dev Drive) are copies that share their bytes: Windows 11 copies there
// that way by itself. No listing tells: it takes the map of the file, so the file has to be opened, but not to be read.
#pragma once

#include "platform/shared_map.hpp"

#include <windows.h>
#include <winioctl.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace wtng::win {

// Of the volume that something open is on; 0 if it is not known.
inline std::uint32_t cluster_size(HANDLE on) {
    // \\?\Volume{guid}\path, wherever the volume is mounted. No path is longer.
    std::wstring path(32'768, L'\0');
    const DWORD n = ::GetFinalPathNameByHandleW(on, path.data(), static_cast<DWORD>(path.size()), VOLUME_NAME_GUID);
    if (n == 0 || n >= path.size()) return 0;
    path.resize(n);
    const std::size_t end = path.find(L"}\\");
    if (end == std::wstring::npos) return 0;
    path.resize(end + 2);
    DWORD sectors = 0, bytes = 0, free = 0, all = 0;
    return ::GetDiskFreeSpaceW(path.c_str(), &sectors, &bytes, &free, &all) ? sectors * bytes : 0;
}

// `from`, `to`, `at`: clusters. `owners`: how many times the disk has that place in use.
inline MapPiece piece_of(std::int64_t from, std::int64_t to, std::int64_t at, std::uint32_t owners, std::uint32_t cluster) {
    return {static_cast<std::uint64_t>(from) * cluster, static_cast<std::uint64_t>(at) * cluster,
            static_cast<std::uint64_t>(to - from) * cluster, owners > 1 ? MapPiece::Shared : MapPiece::Own};
}

// Only whole clusters are compared: Windows shares those of a copy and writes the rest of the last one again. So what a copy has
// of its own is less than one cluster, and that is not counted.
// `sparse`: the file may have holes. In another one a hole is what was written and is not on the disk yet.
inline Sharing sharing_of_extents(HANDLE file, std::uint64_t volume, std::uint32_t cluster, std::uint64_t size, bool sparse) {
    size -= size % cluster;
    constexpr std::size_t kAtOnce = 32;
    using Map = RETRIEVAL_POINTERS_AND_REFCOUNT_BUFFER;
    alignas(Map) std::byte buffer[sizeof(Map) + (kAtOnce - 1) * sizeof(Map::Extents[0])];
    SharedMap shared(size);
    STARTING_VCN_INPUT_BUFFER start{};
    for (bool more = size != 0; more;) {
        DWORD bytes = 0;
        const bool last = ::DeviceIoControl(file, FSCTL_GET_RETRIEVAL_POINTERS_AND_REFCOUNT, &start, sizeof start, buffer, sizeof buffer, &bytes, nullptr);
        if (!last && ::GetLastError() != ERROR_MORE_DATA) return {};
        const auto& map = *reinterpret_cast<const Map*>(buffer);
        std::int64_t from = map.StartingVcn.QuadPart;
        if (bytes < offsetof(Map, Extents) || map.ExtentCount == 0) break;
        for (DWORD i = 0; more && i < map.ExtentCount; ++i) {
            const auto& e = map.Extents[i];
            if (e.NextVcn.QuadPart <= from) return {};      // broken: it does not go on
            if (e.Lcn.QuadPart >= 0) more = shared.add(piece_of(from, e.NextVcn.QuadPart, e.Lcn.QuadPart, e.ReferenceCount, cluster));
            else if (!sparse) return {};
            from = e.NextVcn.QuadPart;
        }
        start.StartingVcn.QuadPart = from;
        more = more && !last;
    }
    return shared.group(volume);
}

} // namespace wtng::win
