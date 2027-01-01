// closed.cpp — see closed.hpp.
#include "wtng/closed.hpp"

#include "wtng/fs_entry.hpp"
#include "wtng/history.hpp"
#include "wtng/query.hpp"
#include "wtng/scan_capability.hpp"
#include "wtng/to_trash.hpp"

#include <algorithm>
#include <array>
#include <filesystem>
#include <map>

namespace wtng {
namespace {

struct Words { std::string_view id, text, window; };
constexpr std::array<Words, kWhyClosedCount> kWords{{
#if defined(_WIN32)
    {"rights", "of the system or of another user; started as administrator, this program can read them",
     "of the system or of another user; started as administrator, this program can read them"},
#else
    {"rights", "of the system or of another user; as root (sudo) this program can read them",
     "of the system or of another user; only an administrator can read them"},
#endif
    {"guarded", "guarded by macOS; the program that starts this one needs Full Disk Access (System Settings, Privacy & Security)",
     "guarded by macOS; this program needs Full Disk Access (System Settings, Privacy & Security)"},
    {"sealed", "closed by macOS to every program, also with Full Disk Access", "closed by macOS to every program, also with Full Disk Access"},
    {"failed", "another reason, such as a fault of the disk", "another reason, such as a fault of the disk"},
    {"passed", "closed only while the disk was read; the next scan can count them", "closed only while the disk was read; the next scan can count them"},
}};

#if defined(__APPLE__)
constexpr bool kOnMac = true;
#else
constexpr bool kOnMac = false;
#endif

} // namespace

std::string_view id_of(WhyClosed why) noexcept { return kWords[static_cast<std::size_t>(why)].id; }
std::string_view in_words(WhyClosed why, bool window) noexcept {
    const Words& w = kWords[static_cast<std::size_t>(why)];
    return window ? w.window : w.text;
}

std::optional<WhyClosed> why_closed_by_id(std::string_view id) noexcept {
    for (std::size_t i = 0; i < kWords.size(); ++i) {
        if (kWords[i].id == id) return static_cast<WhyClosed>(i);
    }
    return std::nullopt;
}

WhyClosed why_closed(const std::error_code& said, bool on_mac, bool full_access) noexcept {
    if (!said || said == std::errc::no_such_file_or_directory || said == std::errc::not_a_directory) return WhyClosed::Passed;
    if (said == std::errc::operation_not_permitted && on_mac) return full_access ? WhyClosed::Sealed : WhyClosed::Guarded;
    if (said == std::errc::permission_denied || said == std::errc::operation_not_permitted) return WhyClosed::Rights;
    return WhyClosed::Failed;
}

WhyClosed why_closed(const std::error_code& said) {
    return why_closed(said, kOnMac, kOnMac && said == std::errc::operation_not_permitted && has_full_disk_access());
}

std::vector<WhyClosed> reasons_now(const FileStoreEpoch& ep, const std::vector<NodeId>& folders) {
    std::vector<WhyClosed> out;
    if (ep.location().empty()) return out;
    out.reserve(folders.size());
    for (const NodeId node : folders) {
        std::error_code said;
        const std::filesystem::directory_iterator opened(place_on_disk(ep, node), said);
        out.push_back(why_closed(said));
    }
    return out;
}

std::vector<ClosedFolder> closed_folders(const FileStoreEpoch& ep) {
    std::vector<ClosedFolder> out;
    const std::vector<NodeId> closed = unreadable_folders(ep);
    const std::vector<WhyClosed> reasons = reasons_now(ep, closed);
    for (std::size_t i = 0; i < reasons.size(); ++i) out.push_back({history_key(ep, closed[i]), reasons[i]});
    std::sort(out.begin(), out.end(), [](const ClosedFolder& a, const ClosedFolder& b) { return a.key < b.key; });
    return out;
}

std::vector<ClosedPlace> places_of(const std::vector<std::string>& keys, std::size_t max_places) {
    // Calls each(folder) for the folders above `key`, the deepest first; the root is not a place. Ends when it says so.
    const auto above = [](const std::string& key, auto each) {
        for (auto cut = key.rfind('/'); cut != std::string::npos && cut != 0; cut = key.rfind('/', cut - 1)) {
            if (each(key.substr(0, cut))) return;
        }
    };
    std::map<std::string, std::size_t> below;
    for (const std::string& key : keys) above(key, [&](const std::string& folder) { ++below[folder]; return false; });
    const bool all_fit = keys.size() <= max_places;
    const std::size_t enough = std::max<std::size_t>(2, (keys.size() + 9) / 10);
    std::map<std::string, ClosedPlace> places;
    for (const std::string& key : keys) {
        ClosedPlace place{key, 0, true};
        if (!all_fit) above(key, [&](const std::string& folder) {
            if (below[folder] < enough) return false;
            place = {folder, 0, false};
            return true;
        });
        ClosedPlace& kept = places.try_emplace(place.key, place).first->second;
        kept.itself = kept.itself && place.itself;      // one that was read in part is both
        ++kept.count;
    }
    std::vector<ClosedPlace> out;
    for (auto& [key, place] : places) out.push_back(std::move(place));
    std::stable_sort(out.begin(), out.end(), [](const ClosedPlace& a, const ClosedPlace& b) { return a.count > b.count; });
    return out;
}

} // namespace wtng
