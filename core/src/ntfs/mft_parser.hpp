// mft_parser.hpp — pure NTFS MFT parsing (no OS APIs), unit-testable on any platform.
// This is the accuracy-critical core ported from poc/win-fs-bench and specified in TDD 01.
#pragma once

#include "wtng/byte_cursor.hpp"
#include "wtng/types.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace wtng::ntfs {

// One more name of a file with hard links.
struct FileName {
    FileKey     parent = 0;
    std::string name;
};

// The fields we extract from one in-use base FILE record.
struct ParsedRecord {
    bool          is_dir = false;
    FileKey       parent = 0;          // parent MFT record number (low 48 bits of the FRN)
    std::uint16_t parent_seq = 0;      // parent sequence number (high 16 bits) — staleness check
    std::uint64_t logical = 0;         // from the unnamed $DATA attribute (TDD 01 §3.7)
    std::uint64_t allocated = 0;
    std::int64_t  mtime_unix = 0;      // from $STANDARD_INFORMATION, converted to Unix seconds
    std::uint32_t added = 0;           // creation time from the same place, see added_seconds()
    std::string   name;                // best $FILE_NAME (Win32 preferred, DOS-only dropped)
    NodeFlags     flags = NodeFlags::None;
    int           name_priority = -1;  // of `name`'s name space; -1 when there is no $FILE_NAME
    std::vector<FileName> more_names;  // the others that are no DOS names
    std::uint16_t sequence = 0;        // of the record: with its number the identity of the file
    bool          is_link = false;     // a symbolic link or junction
};

enum class ParseStatus {
    Ok,             // a usable in-use base record was parsed into `out`
    NotFileRecord,  // signature was not "FILE" (unused slot or non-record)
    NotInUse,       // the record is a deleted/free slot
    Extension,      // an extension record (its data belongs to a base record)
    Malformed,      // structurally invalid (bad offsets/lengths) — safely rejected
};

// Apply the Update Sequence Array fixups in place. Returns false on a multi-sector-transfer
// check failure (a torn/invalid record). Must run before parse_file_record (TDD 01 §3.5).
bool apply_fixups(std::span<std::byte> record, std::uint32_t sector_size) noexcept;

// Parse one already-fixed-up FILE record. `record_number` is the positional MFT index the
// reader supplies. Never reads out of bounds; malformed input yields a status, never UB.
ParseStatus parse_file_record(std::span<const std::byte> record, ParsedRecord& out);

// A heavily-fragmented or many-stream file relocates its $DATA into an extension record via
// $ATTRIBUTE_LIST (TDD 01 §3.7). The base record then has no $DATA and would size as zero.
// This extracts the relocated $DATA size from an extension record so the reader can add it to
// the base. A small $DATA that stays resident can move there too. Of a stream in several extents
// only the first (LowestVcn == 0) carries the size; continuation extents are ignored.
struct ExtensionData {
    FileKey       base_record = 0;   // MFT record number of the base this belongs to
    std::uint64_t logical = 0;
    std::uint64_t allocated = 0;
    // Names and the reparse point can be moved out of the base record too.
    FileKey       parent = 0;
    std::string   name;
    int           name_priority = -1;
    std::vector<FileName> more_names;
    bool          is_link = false;
};
// Returns the extension data when `record` is an in-use extension record (base ref != 0),
// otherwise std::nullopt (so the caller treats it as a base record instead).
std::optional<ExtensionData> parse_extension_data(std::span<const std::byte> record);

// An entry from a $ATTRIBUTE_LIST (type 0x20). When a file is heavily fragmented or has
// many attributes, NTFS stores them in extension records. The $ATTRIBUTE_LIST entry tells
// us which record holds each attribute and at which VCN range.
struct AttributeListEntry {
    std::uint32_t type = 0;           // attribute type (e.g. kAttrData)
    std::uint16_t name_length = 0;    // UTF-16 code units in the name
    std::uint32_t name_offset = 0;    // byte offset to the name within the attribute list value
    std::uint64_t lowest_vcn = 0;     // starting VCN for this attribute fragment
    FileKey       record_ref = 0;     // MFT record number (low 48 bits) that holds this attribute
    std::uint16_t record_seq = 0;     // sequence number of that record (high 16 bits)
};

// Parse all entries from a $ATTRIBUTE_LIST value (resident or read from a non-resident $DATA).
// Returns empty vector on malformed input; never reads out of bounds.
std::vector<AttributeListEntry> parse_attribute_list(std::span<const std::byte> attr_list_value);

// Decode a $DATA mapping-pairs run list into (lcn, length) extents (used to locate the MFT).
struct Run { std::int64_t lcn; std::uint64_t length; };
std::vector<Run> parse_runlist(std::span<const std::byte> mapping_pairs);

// Extract the $ATTRIBUTE_LIST entries that point to extension records for unnamed $DATA.
// This is the key operation for discovering which records hold the MFT's own fragmented data.
// Returns (record_number, sequence_number) pairs for each distinct extension record.
struct AttrListRef { std::uint64_t record; std::uint16_t sequence; };
std::vector<AttrListRef> find_data_extensions(std::span<const std::byte> attr_list_value);

// Convert a Windows FILETIME (100 ns ticks since 1601) to Unix seconds (0 stays 0).
std::int64_t filetime_to_unix(std::uint64_t filetime) noexcept;

} // namespace wtng::ntfs
