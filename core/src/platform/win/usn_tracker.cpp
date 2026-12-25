// usn_tracker.cpp — ChangeTracker over the USN journal of the volume holding the root.
// An elevated process reads the journal directly; any other opens the volume for traversal
// only and uses the unprivileged read, which gives the same records. A volume that keeps no
// journal, or one that is not NTFS or ReFS, leaves the session to rescan.
//
// NTFS writes a record when a kind of change first happens to an open file and another when
// it is closed, so a file that is still being written may be reported only once it is closed.
#include "ntfs/usn.hpp"
#include "platform/win/file_id.hpp"
#include "scan/open_files.hpp"
#include "wtng/change_tracker.hpp"
#include "wtng/fs_entry.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#  define NOMINMAX
#endif
#include <windows.h>
#include <winioctl.h>

#include <atomic>
#include <cstdlib>
#include <map>

namespace wtng {
namespace {

struct Handle {
    HANDLE h = INVALID_HANDLE_VALUE;
    explicit Handle(HANDLE handle) : h(handle) {}
    ~Handle() { if (h != INVALID_HANDLE_VALUE) ::CloseHandle(h); }
    Handle(Handle&& other) noexcept : h(other.h) { other.h = INVALID_HANDLE_VALUE; }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    explicit operator bool() const { return h != INVALID_HANDLE_VALUE; }
};

// "\\.\C:" for a path on a drive letter; empty for anything else (UNC, mount folders).
std::wstring volume_of(const std::filesystem::path& root) {
    const std::wstring name = root.root_name().wstring();
    if (name.size() != 2 || name[1] != L':') return {};
    return L"\\\\.\\" + name;
}

struct Volume {
    Handle handle;
    bool privileged;
};

std::atomic<int> g_last_read{0};   // 0 none yet, 1 privileged, 2 unprivileged: for the tests

Volume open_volume(const std::wstring& volume) {
    constexpr DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE;
    // WTNG_USN_UNPRIVILEGED=1 reads like a process without administrator rights, which is what
    // most users are; the tests run elevated and use it to cover that path.
    const char* forced = std::getenv("WTNG_USN_UNPRIVILEGED");
    if (!(forced && *forced == '1')) {
        Handle all{::CreateFileW(volume.c_str(), GENERIC_READ, share, nullptr, OPEN_EXISTING, 0, nullptr)};
        if (all) return {std::move(all), true};
    }
    return {Handle{::CreateFileW(volume.c_str(), FILE_TRAVERSE, share, nullptr, OPEN_EXISTING, 0, nullptr)}, false};
}

bool query(HANDLE volume, ntfs::UsnJournal& out) {
    USN_JOURNAL_DATA_V0 data{};
    DWORD got = 0;
    if (!::DeviceIoControl(volume, FSCTL_QUERY_USN_JOURNAL, nullptr, 0, &data, sizeof data, &got, nullptr)) {
        return false;
    }
    out.id = data.UsnJournalID;
    out.lowest_valid = static_cast<std::uint64_t>(data.FirstUsn);
    out.next = static_cast<std::uint64_t>(data.NextUsn);
    return true;
}

// The current full path of a directory, or empty if it no longer exists.
std::filesystem::path path_of(HANDLE volume, const ntfs::FileRef& ref) {
    FILE_ID_DESCRIPTOR id = win::file_id_of(ref);
    const Handle dir{::OpenFileById(volume, &id, FILE_READ_ATTRIBUTES,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                    FILE_FLAG_BACKUP_SEMANTICS)};
    if (!dir) return {};
    std::wstring buffer(32768, L'\0');
    const DWORD n = ::GetFinalPathNameByHandleW(dir.h, buffer.data(), static_cast<DWORD>(buffer.size()),
                                                FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (n == 0 || n >= buffer.size()) return {};
    buffer.resize(n);
    if (buffer.starts_with(L"\\\\?\\")) buffer.erase(0, 4);
    return buffer;
}

ntfs::UsnRead reader(const Volume& volume, const ntfs::UsnJournal& journal) {
    return [&volume, id = journal.id](std::uint64_t from, std::span<std::byte> buffer) -> std::size_t {
        READ_USN_JOURNAL_DATA_V1 request{};
        request.StartUsn = static_cast<USN>(from);
        request.ReasonMask = 0xFFFFFFFF;
        request.UsnJournalID = id;
        request.MinMajorVersion = 2;
        request.MaxMajorVersion = 3;
        DWORD got = 0;
        const DWORD code = volume.privileged ? FSCTL_READ_USN_JOURNAL : FSCTL_READ_UNPRIVILEGED_USN_JOURNAL;
        g_last_read = volume.privileged ? 1 : 2;
        if (!::DeviceIoControl(volume.handle.h, code, &request, sizeof request, buffer.data(), static_cast<DWORD>(buffer.size()), &got, nullptr)) {
            return 0;
        }
        return got;
    };
}

class UsnTracker final : public ChangeTracker {
public:
    std::string checkpoint(const std::filesystem::path& root) override {
        const std::wstring name = volume_of(root);
        if (name.empty()) return {};
        const Volume volume = open_volume(name);
        ntfs::UsnJournal journal;
        if (!volume.handle || !query(volume.handle.h, journal)) return {};
        return ntfs::usn_checkpoint(journal);
    }

    ScanError changes(const std::filesystem::path& root, const std::string& checkpoint,
                      DeltaBatchSink& sink, std::stop_token cancel) override {
        const std::wstring name = volume_of(root);
        if (name.empty()) return ScanError::NoCache;
        const Volume volume = open_volume(name);
        ntfs::UsnJournal journal;
        if (!volume.handle || !query(volume.handle.h, journal)) return ScanError::NoCache;

        std::vector<ntfs::UsnChange> records;
        switch (ntfs::read_usn_changes(journal, checkpoint, reader(volume, journal), records, cancel)) {
            case ntfs::UsnResult::Cancelled: return ScanError::Cancelled;
            case ntfs::UsnResult::Gap: return ScanError::NoCache;
            case ntfs::UsnResult::Ok: break;
        }

        std::map<ntfs::FileRef, std::filesystem::path> parents;
        for (const ntfs::UsnChange& r : records) {
            if (cancel.stop_requested()) return ScanError::Cancelled;
            auto [it, fresh] = parents.try_emplace(r.parent);
            if (fresh) it->second = path_of(volume.handle.h, r.parent);
            // A directory that is gone has its own removal recorded against its parent.
            if (it->second.empty()) continue;
            DeltaEvent ev;
            ev.action = DeltaAction::Modified;
            ev.path = to_utf8(it->second / utf8_path(r.name));
            sink.emit_delta(ev);
        }
        return ScanError::Ok;
    }
};

} // namespace

std::vector<std::string> files_being_written(const std::filesystem::path& root, std::stop_token cancel) {
    std::vector<std::string> out;
    const std::wstring name = volume_of(root);
    if (name.empty()) return out;
    const Volume volume = open_volume(name);
    ntfs::UsnJournal journal;
    if (!volume.handle || !query(volume.handle.h, journal)) return out;
    std::map<ntfs::FileRef, std::filesystem::path> parents;
    for (const ntfs::UsnChange& r : ntfs::files_still_written(journal, reader(volume, journal), cancel)) {
        auto [it, fresh] = parents.try_emplace(r.parent);
        if (fresh) it->second = path_of(volume.handle.h, r.parent);
        if (!it->second.empty()) out.push_back(to_utf8(it->second / utf8_path(r.name)));
    }
    return out;
}

int usn_last_read_kind() { return g_last_read; }

ChangeTracker* platform_change_tracker() {
    static UsnTracker tracker;
    return &tracker;
}

} // namespace wtng
