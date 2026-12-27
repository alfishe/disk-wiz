// platform/win/walk_scanner.cpp — the Windows walker for what the $MFT reader cannot take: no
// administrator rights, a folder instead of a volume, a volume that is not NTFS.
//
// Each directory is opened once and read in 64 KB pieces (directory.hpp), which carries for
// every entry its size, the space allocated to it and its times. A file is opened only if the
// listing may be wrong about it (see ask_file), and no std::filesystem path is built per entry.
// The volume is asked once for a walk of a local disk, not for each folder (win::WalkVolume).
#include "platform/win/walk_scanner.hpp"
#include "platform/win/directory.hpp"
#include "scan/level_walk.hpp"

#include <filesystem>

namespace wtng {
namespace {

using detail::Item;
using detail::Listing;

class WinWalker final : public detail::LevelWalker {
public:
    std::string_view name() const noexcept override { return "win-walk"; }

private:
    std::string start_of(const std::filesystem::path& start) const override {
        const std::wstring w = win::extended(start);
        std::string out;
        win::append_utf8(out, w.data(), w.size());
        return out;
    }

    void list(const std::string& path, bool is_root, Listing& out) const override {
        // The start of a walk is listed alone, before anything below it.
        const bool complete = win::for_each_entry(utf8_path(path).wstring(), [&](const FILE_ID_BOTH_DIR_INFO& e, const win::Volume& volume, HANDLE dir) {
            const win::Metadata m = win::metadata_of(e, volume, dir);
            Item item{};
            item.name_at = static_cast<std::uint32_t>(out.names.size());
            item.name_len = static_cast<std::uint16_t>(
                win::append_utf8(out.names, e.FileName, e.FileNameLength / sizeof(wchar_t)));
            item.flags = m.flags;
            item.logical = m.logical;
            item.allocated = m.allocated;
            item.mtime = m.mtime;
            item.added = m.added;
            item.sharing = m.sharing;
            out.items.push_back(item);
        }, &volume_, is_root);
        if (!complete) {
            const DWORD error = ::GetLastError();
            out.unreadable = error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND;
        }
    }

    mutable win::WalkVolume volume_;
};

} // namespace

std::unique_ptr<Scanner> make_win_walker() {
    return std::make_unique<WinWalker>();
}

} // namespace wtng
