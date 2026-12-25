// shared_io.cpp — see the header.
#include "wtng/shared_io.hpp"

#include <algorithm>
#include <system_error>

#if defined(_WIN32)
#  include "platform/win/directory.hpp"
#  include <cstring>
#  include <vector>
#else
#  include <cerrno>
#  include <fcntl.h>
#  include <sys/stat.h>
#  include <unistd.h>
#endif

namespace wtng {
namespace {
constexpr std::uint64_t kMost = 1 << 30;   // in one call: macOS takes no more than 2 GB, Windows 4
}

#if defined(_WIN32)

FileReader::FileReader(const std::filesystem::path& path) {
    const HANDLE h = ::CreateFileW(win::extended(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                   nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    file_ = reinterpret_cast<std::intptr_t>(h);
    LARGE_INTEGER size;
    open_ = ::GetFileSizeEx(h, &size) != 0;
    if (open_) size_ = static_cast<std::uint64_t>(size.QuadPart);
}

FileReader::~FileReader() {
    if (file_ != -1) ::CloseHandle(reinterpret_cast<HANDLE>(file_));
}

bool FileReader::read(void* to, std::uint64_t bytes) {
    for (char* at = static_cast<char*>(to); bytes > 0;) {
        DWORD got = 0;
        if (!open_ || !::ReadFile(reinterpret_cast<HANDLE>(file_), at, static_cast<DWORD>(std::min(bytes, kMost)), &got, nullptr) || got == 0) return false;
        at += got;
        bytes -= got;
    }
    return true;
}

namespace {
// The way of POSIX, since Windows 10 1607 on NTFS: the old file loses its name at once and lives on for its readers.
bool rename_over(const std::wstring& from, const std::wstring& to) {
    const win::Handle file(from, DELETE | SYNCHRONIZE, 0);
    if (!file) return false;
    const std::size_t bytes = to.size() * sizeof(wchar_t);
    std::vector<std::uint64_t> room((sizeof(FILE_RENAME_INFO) + bytes) / sizeof(std::uint64_t) + 1);
    auto* info = reinterpret_cast<FILE_RENAME_INFO*>(room.data());
    info->Flags = FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS;
    info->FileNameLength = static_cast<DWORD>(bytes);
    std::memcpy(info->FileName, to.data(), bytes);
    return ::SetFileInformationByHandle(file.get(), FileRenameInfoEx, info, static_cast<DWORD>(room.size() * sizeof(std::uint64_t))) != 0;
}
} // namespace

bool replace_file(const std::filesystem::path& from, const std::filesystem::path& to) {
    const std::wstring source = win::extended(from), target = win::extended(to);
    // An indexer or a virus scanner may hold either of them for a moment, and does not share as we do.
    for (int wait = 1;; wait *= 2) {
        if (rename_over(source, target) || ::MoveFileExW(source.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
        const DWORD why = ::GetLastError();
        if ((why != ERROR_ACCESS_DENIED && why != ERROR_SHARING_VIOLATION) || wait > 256) return false;
        ::Sleep(static_cast<DWORD>(wait));
    }
}

#else

FileReader::FileReader(const std::filesystem::path& path) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    file_ = fd;
    struct stat st;
    open_ = ::fstat(fd, &st) == 0 && !S_ISDIR(st.st_mode);
    if (open_) size_ = static_cast<std::uint64_t>(st.st_size);
}

FileReader::~FileReader() {
    if (file_ != -1) ::close(static_cast<int>(file_));
}

bool FileReader::read(void* to, std::uint64_t bytes) {
    for (char* at = static_cast<char*>(to); bytes > 0;) {
        const ssize_t got = open_ ? ::read(static_cast<int>(file_), at, static_cast<std::size_t>(std::min(bytes, kMost))) : 0;
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) return false;
        at += got;
        bytes -= static_cast<std::uint64_t>(got);
    }
    return true;
}

bool replace_file(const std::filesystem::path& from, const std::filesystem::path& to) {
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    return !ec;
}

#endif

std::string read_file(const std::filesystem::path& path) {
    FileReader file(path);
    std::string bytes(file ? static_cast<std::size_t>(file.size()) : 0, '\0');
    if (!file.read(bytes.data(), bytes.size())) bytes.clear();
    return bytes;
}

} // namespace wtng
