// shared_io.hpp — files that one of our programs replaces while others read them: the window, the server and the CLI
// keep their scans, history and settings in one place. Windows refuses to replace a file that somebody has open unless
// both sides agree to it, which the streams of the standard library do not.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace wtng {

// Reads the file that was there when it was opened, whatever takes its place meanwhile.
class FileReader {
public:
    explicit FileReader(const std::filesystem::path&);
    ~FileReader();
    FileReader(const FileReader&) = delete;
    FileReader& operator=(const FileReader&) = delete;

    explicit operator bool() const { return open_; }      // false also for a directory
    std::uint64_t size() const { return size_; }          // of this very file, when it was opened
    bool read(void* to, std::uint64_t bytes);             // the next `bytes`; false if there are not as many

private:
    std::intptr_t file_ = -1;
    bool open_ = false;
    std::uint64_t size_ = 0;
};

// The whole of it. Empty if it cannot be read.
std::string read_file(const std::filesystem::path&);

// Gives `from` the name `to`, in place of what has that name. A reader finds the old file or the new one, never none.
bool replace_file(const std::filesystem::path& from, const std::filesystem::path& to);

} // namespace wtng
