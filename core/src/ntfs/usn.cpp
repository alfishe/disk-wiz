// usn.cpp — see usn.hpp.
#include "ntfs/usn.hpp"
#include "wtng/byte_cursor.hpp"

#include <algorithm>
#include <charconv>
#include <map>

namespace wtng::ntfs {
namespace {

// USN_RECORD_V2 / V3 field offsets.
struct Layout {
    std::size_t parent, reason, name_length, name_offset, header;
    int ref_bytes;
};
constexpr std::size_t kFile = 8;
constexpr Layout kV2{16, 40, 56, 58, 60, 8};
constexpr Layout kV3{24, 56, 72, 74, 76, 16};

constexpr std::uint32_t kWritten = 0x1 | 0x2 | 0x4;   // data overwritten, extended, truncated
constexpr std::uint32_t kClosed = 0x80000000;
constexpr std::uint64_t kPage = 4096;                 // no record crosses the end of one

void append_utf8(std::string& out, std::uint32_t c) {
    if (c < 0x80) {
        out.push_back(static_cast<char>(c));
    } else if (c < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (c >> 6)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else if (c < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (c >> 12)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (c >> 18)));
        out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    }
}

std::string utf16le_to_utf8(std::span<const std::byte> in) {
    std::string out;
    const auto unit = [&](std::size_t i) {
        return static_cast<std::uint32_t>(in[i]) | static_cast<std::uint32_t>(in[i + 1]) << 8;
    };
    for (std::size_t i = 0; i + 1 < in.size(); i += 2) {
        std::uint32_t c = unit(i);
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < in.size() && unit(i + 2) >= 0xDC00 &&
            unit(i + 2) < 0xE000) {
            c = 0x10000 + ((c - 0xD800) << 10) + (unit(i + 2) - 0xDC00);
            i += 2;
        } else if (c >= 0xD800 && c < 0xE000) {
            c = 0xFFFD;   // a lone surrogate, which NTFS allows in names
        }
        append_utf8(out, c);
    }
    return out;
}

bool parse_number(const std::string& s, std::size_t from, std::size_t to, std::uint64_t& out) {
    const char* first = s.data() + from;
    const char* last = s.data() + to;
    const auto r = std::from_chars(first, last, out);
    return r.ec == std::errc{} && r.ptr == last && first != last;
}

} // namespace

bool parse_usn_buffer(std::span<const std::byte> buffer, std::uint64_t& next,
                      std::vector<UsnChange>& out) {
    ByteCursor c(buffer);
    const auto first = c.peek_le_at<std::uint64_t>(0);
    if (!first) return false;
    next = *first;
    for (std::size_t at = 8; at < buffer.size();) {
        const auto length = c.peek_le_at<std::uint32_t>(at);
        const auto major = c.peek_le_at<std::uint16_t>(at + 4);
        if (!length || !major || *length < 8 || *length > buffer.size() - at) return false;
        if (*major == 2 || *major == 3) {
            const Layout& l = *major == 2 ? kV2 : kV3;
            if (*length < l.header) return false;
            const auto record = buffer.subspan(at, *length);
            ByteCursor r(record);
            const auto name_length = r.peek_le_at<std::uint16_t>(l.name_length);
            const auto name_offset = r.peek_le_at<std::uint16_t>(l.name_offset);
            if (!name_length || !name_offset || *name_offset < l.header || *name_offset > record.size() ||
                *name_length > record.size() - *name_offset) {
                return false;
            }
            UsnChange change;
            change.parent.low = r.peek_le_at<std::uint64_t>(l.parent).value_or(0);
            if (l.ref_bytes == 16) change.parent.high = r.peek_le_at<std::uint64_t>(l.parent + 8).value_or(0);
            change.file.low = r.peek_le_at<std::uint64_t>(kFile).value_or(0);
            if (l.ref_bytes == 16) change.file.high = r.peek_le_at<std::uint64_t>(kFile + 8).value_or(0);
            change.reason = r.peek_le_at<std::uint32_t>(l.reason).value_or(0);
            change.name = utf16le_to_utf8(record.subspan(*name_offset, *name_length));
            out.push_back(std::move(change));
        }
        // Version 4 records only list byte ranges; the version 2/3 record beside them names the file.
        at += *length;
    }
    return true;
}

std::string usn_checkpoint(const UsnJournal& j) {
    return "usn:" + std::to_string(j.id) + ':' + std::to_string(j.next);
}

UsnResult read_usn_changes(const UsnJournal& journal, const std::string& checkpoint,
                           const UsnRead& read, std::vector<UsnChange>& out,
                           std::stop_token cancel, std::size_t limit) {
    const std::size_t colon = checkpoint.rfind(':');
    std::uint64_t id = 0, from = 0;
    if (!checkpoint.starts_with("usn:") || colon <= 3 || !parse_number(checkpoint, 4, colon, id) ||
        !parse_number(checkpoint, colon + 1, checkpoint.size(), from)) {
        return UsnResult::Gap;
    }
    if (id != journal.id || from < journal.lowest_valid || from > journal.next) return UsnResult::Gap;

    std::vector<std::byte> buffer(64 * 1024);
    while (from < journal.next) {
        if (cancel.stop_requested()) return UsnResult::Cancelled;
        const std::size_t got = read(from, buffer);
        std::uint64_t next = 0;
        if (got > buffer.size() || !parse_usn_buffer(std::span(buffer).first(got), next, out)) {
            return UsnResult::Gap;
        }
        if (next <= from) return UsnResult::Gap;   // no progress: the end is out of reach
        from = next;
        if (out.size() > limit) return UsnResult::Gap;
    }
    return UsnResult::Ok;
}

std::vector<UsnChange> files_still_written(const UsnJournal& journal, const UsnRead& read, std::stop_token cancel, std::uint64_t most) {
    std::uint64_t from = journal.lowest_valid;
    if (journal.next > most) from = std::max(from, (journal.next - most) / kPage * kPage);
    std::map<FileRef, UsnChange> open;
    std::vector<std::byte> buffer(64 * 1024);
    std::vector<UsnChange> records;
    while (from < journal.next && !cancel.stop_requested()) {
        records.clear();
        const std::size_t got = read(from, buffer);
        std::uint64_t next = 0;
        if (got > buffer.size() || !parse_usn_buffer(std::span(buffer).first(got), next, records) || next <= from) break;
        from = next;
        for (UsnChange& r : records) {
            if (r.reason & kClosed) open.erase(r.file);
            else if ((r.reason & kWritten) || open.contains(r.file)) open.insert_or_assign(r.file, std::move(r));   // renamed, too
        }
    }
    std::vector<UsnChange> out;
    out.reserve(open.size());
    for (auto& [_, r] : open) out.push_back(std::move(r));
    return out;
}

} // namespace wtng::ntfs
