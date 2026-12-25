// usn.hpp — reading the NTFS change journal. Records are parsed and paged here, through a
// read callback, so that every case can be tested on any OS.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <stop_token>
#include <string>
#include <vector>

namespace wtng::ntfs {

// A file reference number: 64 bits on NTFS, 128 on ReFS.
struct FileRef {
    std::uint64_t low = 0, high = 0;
    bool operator==(const FileRef&) const = default;
    auto operator<=>(const FileRef&) const = default;
};

struct UsnChange {
    FileRef parent;      // the directory the name is (or was) in
    std::string name;    // UTF-8
    FileRef file;
    std::uint32_t reason = 0;   // USN_REASON_*: all that happened since the file was opened
};

// One FSCTL_READ_USN_JOURNAL output buffer: the next USN to read from, then records of
// version 2 or 3. False if the buffer is not well formed.
bool parse_usn_buffer(std::span<const std::byte> buffer, std::uint64_t& next,
                      std::vector<UsnChange>& out);

struct UsnJournal {
    std::uint64_t id = 0;
    std::uint64_t lowest_valid = 0;   // records before this are gone
    std::uint64_t next = 0;           // where the next record will be written
};

std::string usn_checkpoint(const UsnJournal&);

// Fills `buffer` from `from` and returns the number of bytes, or 0 if the read failed.
using UsnRead = std::function<std::size_t(std::uint64_t from, std::span<std::byte> buffer)>;

enum class UsnResult { Ok, Gap, Cancelled };

// Every change between `checkpoint` and the journal's present end. Gap when the checkpoint
// is not from this journal, has been overwritten, a read fails, or there are more than
// `limit` changes (a rescan is cheaper then).
UsnResult read_usn_changes(const UsnJournal& journal, const std::string& checkpoint,
                           const UsnRead& read, std::vector<UsnChange>& out,
                           std::stop_token cancel, std::size_t limit = 2'000'000);

// Files that were written and not closed since, by the last `most` bytes of the journal: the name and the place each has now.
// NTFS records the first write to an open file and its closing, nothing of the writes between them. What cannot be read is
// left out: these are files to ask, not a history.
std::vector<UsnChange> files_still_written(const UsnJournal& journal, const UsnRead& read, std::stop_token cancel,
                                           std::uint64_t most = 64u << 20);

} // namespace wtng::ntfs
