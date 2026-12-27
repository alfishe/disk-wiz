// platform/win/directory.hpp — reading a directory and the metadata that comes with it, shared by
// the walker and by fs_entry (which catch-up compares against), so that both report the same.
#pragma once

#include "platform/win/extents.hpp"
#include "wtng/types.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <system_error>

namespace wtng::win {

// Long paths, and names that end in a dot or a space, need the \\?\ form.
inline std::wstring extended(const std::filesystem::path& p) {
    std::error_code ec;
    std::filesystem::path full = std::filesystem::absolute(p, ec);
    if (ec) full = p;
    std::wstring w = full.lexically_normal().make_preferred().wstring();
    if (w.starts_with(L"\\\\?\\") || w.starts_with(L"\\\\.\\")) return w;
    if (w.starts_with(L"\\\\")) return L"\\\\?\\UNC\\" + w.substr(2);
    return L"\\\\?\\" + w;
}

// Appends the UTF-8 form of `name` and returns its length. An unpaired surrogate, which a
// Windows name may hold, becomes U+FFFD.
inline std::size_t append_utf8(std::string& out, const wchar_t* name, std::size_t units) {
    const std::size_t at = out.size();
    out.resize(at + units * 3);
    const int n = ::WideCharToMultiByte(CP_UTF8, 0, name, static_cast<int>(units), out.data() + at,
                                        static_cast<int>(units * 3), nullptr, nullptr);
    out.resize(at + static_cast<std::size_t>(n));
    return static_cast<std::size_t>(n);
}

class Handle {
public:
    Handle(const std::wstring& path, DWORD access, DWORD flags)
        : h_(::CreateFileW(path.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | flags, nullptr)) {}
    ~Handle() { if (*this) ::CloseHandle(h_); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    explicit operator bool() const { return h_ != INVALID_HANDLE_VALUE; }
    HANDLE get() const { return h_; }

private:
    const HANDLE h_;
};

struct Metadata {
    NodeFlags flags = NodeFlags::None;
    std::uint64_t logical = 0, allocated = 0;
    std::int64_t mtime = 0;
    std::uint32_t added = 0;
    Sharing sharing;
};

inline std::int64_t unix_seconds(const LARGE_INTEGER& filetime) {
    constexpr std::int64_t kTicksPerSecond = 10'000'000, kTo1970 = 11'644'473'600;
    const std::int64_t t = filetime.QuadPart;
    return t / kTicksPerSecond - (t % kTicksPerSecond < 0 ? 1 : 0) - kTo1970;   // rounds down
}

// The volume that a directory is on, as far as its files can have bytes in common.
struct Volume {
    std::uint64_t id = 0;           // by its serial number; 0 if files on it share nothing
    bool links = false;             // a file can have several names
    std::uint32_t cluster = 0;      // files can share clusters of this many bytes (ReFS); 0: they cannot

    // Only then do the ids in a listing tell files apart: FAT makes them up.
    bool has_ids() const { return links || cluster != 0; }
};

inline Volume volume_of(HANDLE dir) {
    DWORD serial = 0, features = 0;
    if (!::GetVolumeInformationByHandleW(dir, nullptr, 0, &serial, nullptr, &features, nullptr, 0)) return {};
    Volume v;
    v.links = features & FILE_SUPPORTS_HARD_LINKS;
    if (features & FILE_SUPPORTS_BLOCK_REFCOUNTING) v.cluster = cluster_size(dir);
    if (v.has_ids()) v.id = std::uint64_t{serial} | std::uint64_t{1} << 32;
    return v;
}

// Whether the map of a file shows what was last written to it. It does once the system has written it to the disk, 3 s later when
// that was measured; until then a copy that was changed seems to share everything. To hurry the system one has to open the file to
// write, which can get in the way of the program that works on it. So such a file counts in full. A copy that the system makes has
// the time of the original.
inline bool map_is_settled(const LARGE_INTEGER& written) {
    constexpr std::int64_t kOnDiskAfter = 10 * 10'000'000;
    FILETIME now;
    ::GetSystemTimeAsFileTime(&now);
    return written.QuadPart + kOnDiskAfter <= (static_cast<std::int64_t>(now.dwHighDateTime) << 32 | now.dwLowDateTime);
}

// What a file says of itself, for those of which a listing may not know it:
// - Files packed by WOF (CompactOS, compact.exe /exe, the installer of Chrome) are a hole with their bytes in a hidden stream,
//   and take nothing by the listing.
// - Of a sparse file (disks of virtual machines) the listing knows what was so when the file was small.
// - Of a file that is open to write it knows the size and the time from before it was opened: a log or a disk of a virtual
//   machine that a program made and still holds is empty, however large it is.
// - No listing tells which bytes a file shares with its copies (`volume`, if copies can).
// False if it cannot be asked; `m` is as the listing has it then.
inline bool ask_file(HANDLE dir, LARGE_INTEGER id, Metadata& m, const Volume& volume = {}) {
    FILE_ID_DESCRIPTOR which{};
    which.dwSize = sizeof which;
    which.Type = FileIdType;
    which.FileId = id;
    const HANDLE file = ::OpenFileById(dir, &which, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                       FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_OPEN_NO_RECALL);
    if (file == INVALID_HANDLE_VALUE) return false;
    FILE_STANDARD_INFO sizes{};
    FILE_BASIC_INFO times{};
    const bool known = ::GetFileInformationByHandleEx(file, FileStandardInfo, &sizes, sizeof sizes) &&
                       ::GetFileInformationByHandleEx(file, FileBasicInfo, &times, sizeof times);
    const auto allocated = static_cast<std::uint64_t>(sizes.AllocationSize.QuadPart);
    // Of a file with several names those are told as the ones that share.
    if (known && volume.cluster != 0 && allocated >= kLeastToAskForSharing && sizes.NumberOfLinks < 2 && map_is_settled(times.LastWriteTime)) {
        m.sharing = sharing_of_extents(file, volume.id, volume.cluster, static_cast<std::uint64_t>(sizes.EndOfFile.QuadPart),
                                       times.FileAttributes & FILE_ATTRIBUTE_SPARSE_FILE);
    }
    ::CloseHandle(file);
    if (!known) return false;
    m.logical = static_cast<std::uint64_t>(sizes.EndOfFile.QuadPart);
    m.allocated = allocated;
    m.mtime = unix_seconds(times.LastWriteTime);
    return true;
}

// When the system started, as a FILETIME, a minute early. What is open now was not opened before.
inline std::int64_t system_start() {
    static const std::int64_t start = [] {
        FILETIME now;
        ::GetSystemTimeAsFileTime(&now);
        const std::int64_t t = static_cast<std::int64_t>(now.dwHighDateTime) << 32 | now.dwLowDateTime;
        return t - (static_cast<std::int64_t>(::GetTickCount64()) + 60'000) * 10'000;
    }();
    return start;
}

// Whether a program may hold the file and have written much more than the listing says. Asking costs 30 to 70 us: all of
// 2.2 million files took over a minute, these are 6 of 100 and make no difference that can be measured. Left out are small files
// that have a size, too many to ask for the few that a program holds.
inline bool may_be_growing(const FILE_ID_BOTH_DIR_INFO& e) {
    constexpr std::int64_t kSmall = 64 << 10, kLarge = 16 << 20;
    const std::int64_t size = e.EndOfFile.QuadPart;
    if (size >= kLarge) return true;
    if (size != 0 && size < kSmall) return false;
    return std::max({e.CreationTime.QuadPart, e.LastWriteTime.QuadPart, e.ChangeTime.QuadPart}) >= system_start();
}

inline Metadata metadata_of(const FILE_ID_BOTH_DIR_INFO& e, const Volume& volume, HANDLE dir) {
    Metadata m;
    // Symbolic links and junctions stand for another path. Other reparse points (cloud files,
    // deduplicated files) are what they look like. For a reparse point EaSize holds the tag.
    if ((e.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
        (e.EaSize == IO_REPARSE_TAG_SYMLINK || e.EaSize == IO_REPARSE_TAG_MOUNT_POINT)) {
        m.flags = NodeFlags::Symlink;
        return m;
    }
    m.mtime = unix_seconds(e.LastWriteTime);
    m.added = added_seconds(unix_seconds(e.CreationTime));
    if (e.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
        m.flags = NodeFlags::Directory;
    } else {
        m.logical = static_cast<std::uint64_t>(e.EndOfFile.QuadPart);
        m.allocated = static_cast<std::uint64_t>(e.AllocationSize.QuadPart);
        // Of a file in the cloud the listing is right: none of it is here.
        constexpr DWORD kElsewhere = FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
        const bool has_id = volume.has_ids() && e.FileId.QuadPart != 0 && e.FileId.QuadPart != -1;
        const bool unsure = (m.logical != 0 && m.allocated == 0) || (e.FileAttributes & FILE_ATTRIBUTE_SPARSE_FILE) || may_be_growing(e) ||
                            (volume.cluster != 0 && m.allocated >= kLeastToAskForSharing);
        if (has_id && unsure && !(e.FileAttributes & kElsewhere)) (void)ask_file(dir, e.FileId, m, volume);
        // A listing has the identity of a file, not the number of its names. -1: it needs more than
        // these 64 bits (ReFS).
        if (has_id && volume.links && m.allocated != 0 && m.sharing.group == 0) {
            m.sharing = Sharing::hard_link(volume.id, static_cast<std::uint64_t>(e.FileId.QuadPart));
            m.sharing.guessed = true;
        }
    }
    return m;
}

// The volume of a walk, asked at its start. On a local disk a walk cannot leave the volume of its start: what is mounted
// below is a reparse point, and those are not entered. Asking each folder was two of the six calls that a folder took
// (tools/scan_cost.py). A network name may lead to another server below (DFS), so there each folder is asked as before.
struct WalkVolume {
    std::atomic<bool> known{false};
    Volume volume;      // written before `known`
};

// Calls each(entry, volume, directory) for everything in the directory but "." and "..". False if it could not be
// opened or read to the end. `walk`: the volume of the walk that this directory belongs to; `start`: it is where
// that walk starts.
template <typename Each>
bool for_each_entry(const std::wstring& path, Each each, WalkVolume* walk = nullptr, bool start = false) {
    const Handle dir(path, FILE_LIST_DIRECTORY, 0);
    if (!dir) return false;
    Volume volume;
    if (walk && !start && walk->known.load(std::memory_order_acquire)) {
        volume = walk->volume;
    } else {
        volume = volume_of(dir.get());
        if (walk && start) {
            FILE_REMOTE_PROTOCOL_INFO remote{};     // only a file on a network has this
            const bool local = !::GetFileInformationByHandleEx(dir.get(), FileRemoteProtocolInfo, &remote, sizeof remote);
            walk->volume = volume;
            walk->known.store(local, std::memory_order_release);
        }
    }
    alignas(8) std::byte buffer[64 * 1024];
    while (::GetFileInformationByHandleEx(dir.get(), FileIdBothDirectoryInfo, buffer, sizeof buffer)) {
        const std::byte* at = buffer;
        for (;;) {
            const auto* e = reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(at);
            const std::size_t units = e->FileNameLength / sizeof(wchar_t);
            const bool dots = e->FileName[0] == L'.' && (units == 1 || (units == 2 && e->FileName[1] == L'.'));
            if (!dots) each(*e, volume, dir.get());
            if (e->NextEntryOffset == 0) break;
            at += e->NextEntryOffset;
        }
    }
    return ::GetLastError() == ERROR_NO_MORE_FILES;   // closing the handle leaves the error alone
}

} // namespace wtng::win
