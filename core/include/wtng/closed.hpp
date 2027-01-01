// closed.hpp — the folders that a scan could not list, and why: what would open them.
#pragma once

#include "wtng/file_store.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace wtng {

enum class WhyClosed : std::uint8_t {
    Rights,     // of the system or of another user: an administrator may list it
    Guarded,    // macOS keeps it from programs without Full Disk Access
    Sealed,     // macOS lets no program in, also not one with Full Disk Access
    Failed,     // no question of rights: a fault of the disk, a network that is gone
    Passed,     // it opens now, or is gone: it was closed only while the disk was read
};
inline constexpr std::size_t kWhyClosedCount = 5;

std::string_view id_of(WhyClosed) noexcept;                         // "rights", for programs and files
std::optional<WhyClosed> why_closed_by_id(std::string_view) noexcept;
// What it means and what opens it. `window`: this program was started by the user, not by a terminal or an agent, so
// it is the one that is given the access.
std::string_view in_words(WhyClosed, bool window = false) noexcept;

struct ClosedFolder {
    std::string key;                // the path below the root as the history has it (history_key)
    WhyClosed why = WhyClosed::Failed;
    bool operator==(const ClosedFolder&) const = default;
};

// From what the system says when the folder is opened. `on_mac`: only there is "not permitted" another thing than
// "permission denied". `full_access`: this program has Full Disk Access (has_full_disk_access()).
WhyClosed why_closed(const std::error_code&, bool on_mac, bool full_access) noexcept;
// The same for this system and this program.
WhyClosed why_closed(const std::error_code&);

// Opens each of these folders of a snapshot once more, now and with the rights of this program: a snapshot knows that
// a folder was closed, not why. In the order given; none if nobody knows where the snapshot is.
std::vector<WhyClosed> reasons_now(const FileStoreEpoch&, const std::vector<NodeId>&);

// Those of a snapshot, by key, with reasons_now().
std::vector<ClosedFolder> closed_folders(const FileStoreEpoch&);

// Many of them lie together. If there are more than `max_places`: the folders that hold a tenth of all or more, the
// deepest such; the others by themselves.
// The largest number first; they add up to the number of keys.
struct ClosedPlace {
    std::string key;
    std::size_t count = 0;
    bool itself = false;            // one closed folder, not one that has closed folders in it
};
std::vector<ClosedPlace> places_of(const std::vector<std::string>& keys, std::size_t max_places);

} // namespace wtng
