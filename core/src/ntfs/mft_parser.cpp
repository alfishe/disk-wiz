// mft_parser.cpp — pure NTFS MFT parsing. All reads go through ByteCursor; malformed input
// yields a status, never undefined behavior (TDD 01 §3.5-3.7, §8.2).
#include "ntfs/mft_parser.hpp"
#include "ntfs/ntfs_layout.hpp"

#include <cstring>
#include <iterator>
#include <algorithm>

namespace wtng::ntfs {
namespace {

// Append one Unicode code point to a UTF-8 string.
void append_utf8(std::string& out, std::uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

// Convert `count` UTF-16LE code units starting at `off` in `rec` to UTF-8. Bounds-checked.
std::string utf16le_to_utf8(const ByteCursor& rec, std::size_t off, std::size_t count) {
    std::string out;
    out.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        auto u = rec.peek_le_at<std::uint16_t>(off + 2 * i);
        if (!u) break;
        std::uint32_t cp = *u;
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < count) {     // high surrogate
            auto lo = rec.peek_le_at<std::uint16_t>(off + 2 * (i + 1));
            if (lo && *lo >= 0xDC00 && *lo <= 0xDFFF) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (*lo - 0xDC00);
                ++i;
            }
        }
        append_utf8(out, cp);
    }
    return out;
}

constexpr int kDosOnly = 1;

int namespace_priority(std::uint8_t ns) {
    if (ns == kNamespaceWin32 || ns == kNamespaceWin32Dos) return 3;
    if (ns == kNamespacePosix) return 2;
    return kDosOnly;   // 8.3 — lowest, dropped if anything better exists
}

// Takes the name of the $FILE_NAME attribute at `off` if its name space beats the one held. Every name that is not DOS-only is a
// hard link of its own: the one that is not held goes to more_names.
template <typename Record>
void read_file_name(const ByteCursor& c, std::size_t off, Record& out) {
    auto voff = c.peek_le_at<std::uint16_t>(off + attr::kValueOffset);
    if (!voff) return;
    const std::size_t v = off + *voff;
    auto pref = c.peek_le_at<std::uint64_t>(v + fname::kParentRef);
    auto nlen = c.peek_le_at<std::uint8_t>(v + fname::kNameLength);
    auto ns   = c.peek_le_at<std::uint8_t>(v + fname::kNamespace);
    if (!pref || !nlen || !ns) return;
    const int priority = namespace_priority(*ns);
    if (priority <= out.name_priority) {
        if (priority > kDosOnly && *nlen > 0) out.more_names.push_back({*pref & kRecordNumberMask, utf16le_to_utf8(c, v + fname::kName, *nlen)});
        return;
    }
    if (out.name_priority > kDosOnly && !out.name.empty()) out.more_names.push_back({out.parent, std::move(out.name)});
    out.name_priority = priority;
    out.parent = *pref & kRecordNumberMask;
    if constexpr (requires { out.parent_seq; }) out.parent_seq = static_cast<std::uint16_t>(*pref >> 48);
    out.name = utf16le_to_utf8(c, v + fname::kName, *nlen);
}

// Whether the (resident) $REPARSE_POINT at `off` makes the file stand for another path.
bool is_link(const ByteCursor& c, std::size_t off) {
    auto non_res = c.peek_le_at<std::uint8_t>(off + attr::kNonResident);
    auto voff = c.peek_le_at<std::uint16_t>(off + attr::kValueOffset);
    if (!non_res || *non_res != 0 || !voff) return false;
    auto tag = c.peek_le_at<std::uint32_t>(off + *voff);
    return tag && (*tag == kReparseTagMountPoint || *tag == kReparseTagSymlink);
}

} // namespace

std::int64_t filetime_to_unix(std::uint64_t ft) noexcept {
    if (ft == 0) return 0;
    constexpr std::uint64_t kTicksPerSecond = 10'000'000ull;
    constexpr std::int64_t  kEpochDiffSeconds = 11644473600ll;   // 1601-01-01 .. 1970-01-01
    return static_cast<std::int64_t>(ft / kTicksPerSecond) - kEpochDiffSeconds;
}

namespace {

bool is_wof_stream(const ByteCursor& c, std::size_t off, std::uint8_t length) {
    constexpr std::size_t kUnits = std::size(kWofStream) - 1;
    if (length != kUnits) return false;
    const auto at = c.peek_le_at<std::uint16_t>(off + attr::kNameOffset);
    if (!at) return false;
    for (std::size_t i = 0; i < kUnits; ++i) {
        if (c.peek_le_at<std::uint16_t>(off + *at + 2 * i) != static_cast<std::uint16_t>(kWofStream[i])) return false;
    }
    return true;
}

// Adds what one $DATA attribute says of its file: the main stream has the size, and it and the stream of WOF take room.
// Other alternate streams are left out, as the system does. A stream may be in several pieces, in this or in extension
// records; only the first (LowestVcn == 0) has the sizes (TDD 01 section 3.7).
void add_data(const ByteCursor& c, std::size_t off, std::uint32_t length, std::uint64_t& logical, std::uint64_t& allocated) {
    const auto non_resident = c.peek_le_at<std::uint8_t>(off + attr::kNonResident);
    const auto name_length = c.peek_le_at<std::uint8_t>(off + attr::kNameLength);
    if (!non_resident || !name_length) return;
    const bool main = *name_length == 0;
    if (!main && !is_wof_stream(c, off, *name_length)) return;
    if (*non_resident == 0) {
        if (const auto size = c.peek_le_at<std::uint32_t>(off + attr::kValueLength)) {
            if (main) logical += *size;
            allocated += (std::uint64_t{*size} + 7) & ~std::uint64_t{7};   // in the record, in steps of 8 as the system says
        }
        return;
    }
    if (c.peek_le_at<std::uint64_t>(off + attr::kStartingVcn) != 0u) return;
    if (main) logical += c.peek_le_at<std::uint64_t>(off + attr::kRealSize).value_or(0);
    const std::uint16_t flags = c.peek_le_at<std::uint16_t>(off + attr::kFlags).value_or(0);
    const bool holes = (flags & (kAttrCompressedMask | kAttrSparse)) != 0 && length >= attr::kTotalAllocated + 8;
    allocated += c.peek_le_at<std::uint64_t>(off + (holes ? attr::kTotalAllocated : attr::kAllocatedSize)).value_or(0);
}

} // namespace

bool apply_fixups(std::span<std::byte> record, std::uint32_t sector_size) noexcept {
    ByteCursor c(record);
    auto usa_off = c.peek_le_at<std::uint16_t>(rec::kUsaOffset);
    auto usa_cnt = c.peek_le_at<std::uint16_t>(rec::kUsaCount);
    if (!usa_off || !usa_cnt || *usa_cnt == 0 || sector_size < 2) return false;
    const std::size_t sectors = static_cast<std::size_t>(*usa_cnt) - 1;
    if (sectors * sector_size > record.size()) return false;
    if (static_cast<std::size_t>(*usa_off) + static_cast<std::size_t>(*usa_cnt) * 2 > record.size())
        return false;

    std::uint16_t usn;
    std::memcpy(&usn, record.data() + *usa_off, 2);
    for (std::size_t i = 0; i < sectors; ++i) {
        std::byte* tail = record.data() + (i + 1) * sector_size - 2;
        std::uint16_t cur;
        std::memcpy(&cur, tail, 2);
        if (cur != usn) return false;                                     // torn record
        std::memmove(tail, record.data() + *usa_off + 2 * (i + 1), 2);    // restore real bytes (a corrupt USA may overlap)
    }
    return true;
}

ParseStatus parse_file_record(std::span<const std::byte> record, ParsedRecord& out) {
    ByteCursor c(record);

    auto sig = c.peek_le_at<std::uint32_t>(rec::kSignature);
    if (!sig || *sig != kFileSignature) return ParseStatus::NotFileRecord;

    auto flags = c.peek_le_at<std::uint16_t>(rec::kFlags);
    auto base  = c.peek_le_at<std::uint64_t>(rec::kBaseRecordRef);
    auto first = c.peek_le_at<std::uint16_t>(rec::kFirstAttrOffset);
    if (!flags || !base || !first) return ParseStatus::Malformed;
    if (!(*flags & kFlagInUse)) return ParseStatus::NotInUse;
    if (*base != 0) return ParseStatus::Extension;
    if (*first >= record.size()) return ParseStatus::Malformed;

    out = ParsedRecord{};
    out.sequence = c.peek_le_at<std::uint16_t>(rec::kSequenceNumber).value_or(0);
    out.is_dir = (*flags & kFlagDirectory) != 0;
    if (out.is_dir) out.flags |= NodeFlags::Directory;

    std::size_t off = *first;
    for (int guard = 0; guard < 65536; ++guard) {        // guard against a malformed loop
        auto type = c.peek_le_at<std::uint32_t>(off + attr::kType);
        if (!type || *type == kAttrEnd) break;
        auto len = c.peek_le_at<std::uint32_t>(off + attr::kLength);
        if (!len || *len < 16) break;                    // implausible attribute → stop
        auto end = checked_add(off, *len);
        if (!end || *end > record.size()) break;         // attribute runs off the record

        if (*type == kAttrStandardInformation) {
            auto voff = c.peek_le_at<std::uint16_t>(off + attr::kValueOffset);
            if (voff) {
                if (auto ft = c.peek_le_at<std::uint64_t>(off + *voff + stdinfo::kModifiedTime))
                    out.mtime_unix = filetime_to_unix(*ft);
                if (auto ft = c.peek_le_at<std::uint64_t>(off + *voff + stdinfo::kCreationTime))
                    out.added = added_seconds(filetime_to_unix(*ft));
            }
        } else if (*type == kAttrFileName) {
            read_file_name(c, off, out);
        } else if (*type == kAttrReparsePoint) {
            out.is_link = out.is_link || is_link(c, off);
        } else if (*type == kAttrData) {
            add_data(c, off, *len, out.logical, out.allocated);
        }
        off = *end;
    }

    return ParseStatus::Ok;
}

std::optional<ExtensionData> parse_extension_data(std::span<const std::byte> record) {
    ByteCursor c(record);
    auto sig = c.peek_le_at<std::uint32_t>(rec::kSignature);
    if (!sig || *sig != kFileSignature) return std::nullopt;
    auto flags = c.peek_le_at<std::uint16_t>(rec::kFlags);
    auto base  = c.peek_le_at<std::uint64_t>(rec::kBaseRecordRef);
    auto first = c.peek_le_at<std::uint16_t>(rec::kFirstAttrOffset);
    if (!flags || !base || !first) return std::nullopt;
    if (!(*flags & kFlagInUse)) return std::nullopt;
    if (*base == 0) return std::nullopt;                 // not an extension record
    if (*first >= record.size()) return std::nullopt;

    ExtensionData ext;
    ext.base_record = *base & kRecordNumberMask;

    std::size_t off = *first;
    for (int guard = 0; guard < 65536; ++guard) {
        auto type = c.peek_le_at<std::uint32_t>(off + attr::kType);
        if (!type || *type == kAttrEnd) break;
        auto len = c.peek_le_at<std::uint32_t>(off + attr::kLength);
        if (!len || *len < 16) break;
        auto endp = checked_add(off, *len);
        if (!endp || *endp > record.size()) break;

        if (*type == kAttrFileName) {
            read_file_name(c, off, ext);
        } else if (*type == kAttrReparsePoint) {
            ext.is_link = ext.is_link || is_link(c, off);
        } else if (*type == kAttrData) {
            add_data(c, off, *len, ext.logical, ext.allocated);
        }
        off = *endp;
    }
    return ext;
}

std::vector<Run> parse_runlist(std::span<const std::byte> mp) {
    std::vector<Run> runs;
    ByteCursor c(mp);
    std::int64_t lcn = 0;
    for (;;) {
        auto hdr = c.read_le<std::uint8_t>();
        if (!hdr || *hdr == 0) break;
        const std::size_t len_sz = *hdr & 0x0F;
        const std::size_t off_sz = (*hdr >> 4) & 0x0F;
        if (len_sz == 0 || len_sz > 8 || off_sz > 8) break;

        std::uint64_t length = 0;
        for (std::size_t i = 0; i < len_sz; ++i) {
            auto b = c.read_le<std::uint8_t>(); if (!b) return runs;
            length |= static_cast<std::uint64_t>(*b) << (8 * i);
        }
        std::int64_t delta = 0;
        for (std::size_t i = 0; i < off_sz; ++i) {
            auto b = c.read_le<std::uint8_t>(); if (!b) return runs;
            delta |= static_cast<std::int64_t>(*b) << (8 * i);
        }
        if (off_sz > 0 && off_sz < 8 && (static_cast<std::uint8_t>(delta >> (8 * (off_sz - 1))) & 0x80))
            delta |= static_cast<std::int64_t>(~0ull << (8 * off_sz));   // sign-extend
        if (off_sz == 0) continue;               // sparse run (no offset) — skip
        // lcn is never negative here, so only a positive delta can overflow.
        if (delta > 0 && lcn > INT64_MAX - delta) break;
        lcn += delta;
        if (lcn < 0) break;
        runs.push_back({ lcn, length });
    }
    return runs;
}

std::vector<AttributeListEntry> parse_attribute_list(std::span<const std::byte> data) {
    std::vector<AttributeListEntry> entries;
    ByteCursor c(data);
    std::size_t pos = 0;
    while (pos + attrlist::kMinEntrySize <= data.size()) {
        c.seek(pos);
        auto entry_size = c.peek_le_at<std::uint16_t>(pos + attrlist::kEntrySize);
        if (!entry_size || *entry_size < attrlist::kMinEntrySize) break;
        if (pos + *entry_size > data.size()) break;

        AttributeListEntry e;
        e.type        = c.peek_le_at<std::uint32_t>(pos + attrlist::kType).value_or(0xFFFFFFFF);
        if (e.type == kAttrEnd) break;   // end marker
        e.name_length = c.peek_le_at<std::uint8_t>(pos + attrlist::kNameLength).value_or(0);
        e.name_offset = c.peek_le_at<std::uint16_t>(pos + attrlist::kNameOffset).value_or(0);
        e.lowest_vcn  = c.peek_le_at<std::uint64_t>(pos + attrlist::kLowestVcn).value_or(0);
        auto ref      = c.peek_le_at<std::uint64_t>(pos + attrlist::kRecordRef);
        if (ref) {
            e.record_ref = *ref & kRecordNumberMask;
            e.record_seq = static_cast<std::uint16_t>(*ref >> 48);
        }
        entries.push_back(e);
        pos += *entry_size;
    }
    return entries;
}

std::vector<AttrListRef> find_data_extensions(std::span<const std::byte> attr_list_value) {
    auto entries = parse_attribute_list(attr_list_value);
    std::vector<AttrListRef> refs;
    for (const auto& e : entries) {
        if (e.type == kAttrData && e.name_length == 0) {
            AttrListRef r;
            r.record   = e.record_ref;
            r.sequence = e.record_seq;
            refs.push_back(r);
        }
    }
    // Deduplicate — multiple VCN ranges can point to the same extension record.
    std::sort(refs.begin(), refs.end(), [](const auto& a, const auto& b) {
        return a.record < b.record || (a.record == b.record && a.sequence < b.sequence);
    });
    refs.erase(std::unique(refs.begin(), refs.end(), [](const auto& a, const auto& b) {
        return a.record == b.record && a.sequence == b.sequence;
    }), refs.end());
    return refs;
}

} // namespace wtng::ntfs
