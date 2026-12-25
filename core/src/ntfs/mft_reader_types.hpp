// mft_reader_types.hpp — in-memory MFT parsing types shared between the reader and tests.
// Extracted from mft_scanner.cpp for testability.
#pragma once

#include "ntfs/mft_parser.hpp"
#include "ntfs/ntfs_layout.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace wtng::detail {

// Per-record parsed columns (used for the two-pass approach).
struct RecordColumns {
    std::vector<std::uint8_t>  state;     // kInUse, kDirectory, kLink
    std::vector<std::uint32_t> parent;
    std::vector<std::uint64_t> logical;
    std::vector<std::uint64_t> allocated;
    std::vector<std::int64_t>  mtime;
    std::vector<std::uint32_t> added;
    std::vector<std::uint32_t> name_off;
    std::vector<std::uint16_t> name_len;
    std::vector<std::uint64_t> name_rank; // of the name held; 0 = none. Higher wins.
    std::vector<char>          name_blob;
    std::vector<std::uint16_t> sequence;  // of the record; with its number the identity of the file

    // The other names of files with hard links, in any order until settle_names().
    struct MoreName {
        std::uint32_t record, parent, name_off;
        std::uint16_t name_len;
    };
    std::vector<MoreName> more_names;

    static constexpr std::uint8_t kInUse = 1, kDirectory = 2, kLink = 4, kManyNames = 8;

    explicit RecordColumns(std::size_t n)
        : state(n, 0), parent(n, 0), logical(n, 0), allocated(n, 0), mtime(n, 0), added(n, 0),
          name_off(n, 0xFFFFFFFFu), name_len(n, 0), name_rank(n, 0), sequence(n, 0) {}
};

// Result of parsing a range of records.
struct ParseRangeResult {
    std::uint64_t files = 0;
    std::uint64_t dirs  = 0;
};

// Configuration for the MFT reader.
struct MftReaderConfig {
    unsigned    parse_threads    = 0;      // 0 = auto (hardware_concurrency)
    bool        overlapped_io    = false;  // use IOCP-based async reads
    unsigned    io_queue_depth   = 8;      // max concurrent reads (overlapped only)
    unsigned    chunk_mb         = 8;      // read chunk size in MB
    bool        follow_attr_list = true;   // follow $ATTRIBUTE_LIST for fragmented MFT
};

// Parse a contiguous range of MFT records from a memory buffer.
// Thread-safe when operating on non-overlapping record ranges.
// Each call gets its own name_blob for name data.
ParseRangeResult parse_mft_range(const std::byte* mft_data,
                                 std::uint32_t rec_size,
                                 std::uint32_t sector_size,
                                 std::uint64_t total_records,
                                 std::uint64_t rec_lo,
                                 std::uint64_t rec_hi,
                                 RecordColumns& cols);

// Parses the table while it is still being read. The reader tells how much of the table is in
// memory (publish) and the workers take the records that are complete, a task of records at a
// time, so parsing runs during the read instead of after it. Each worker keeps columns of its
// own and finish() merges them: the result is that of parse_mft_range over the whole table.
class MftParsePool {
public:
    // A task is `task_records` records: enough to keep a worker busy, small enough that the
    // last ones finish soon after the read does. Tests and fuzzing use small ones.
    MftParsePool(std::uint32_t rec_size, std::uint32_t sector_size, std::uint64_t total_records,
                 unsigned threads, std::uint64_t task_records = 16 * 1024);
    ~MftParsePool();
    MftParsePool(const MftParsePool&) = delete;
    MftParsePool& operator=(const MftParsePool&) = delete;

    // The first `ready_bytes` of the table at `base` are final. Never goes backwards; `base`
    // must stay valid until finish().
    void publish(const std::byte* base, std::uint64_t ready_bytes);

    // Waits for the workers. With complete == false the rest of the table is abandoned (the
    // read failed or was cancelled) and false is returned. Rethrows what a worker threw.
    bool finish(bool complete, RecordColumns& cols, ParseRangeResult& total);

private:
    struct State;
    std::unique_ptr<State> state_;
};

// Adds what `part`, parsed from other records of the same table, knows. The result does not
// depend on how the records were divided or in which order the parts are merged.
void merge_columns(RecordColumns& into, const RecordColumns& part);

// After the last merge: puts more_names in an order that does not depend on how the table was divided, drops those of what is no
// file, and marks the files that have them.
void settle_names(RecordColumns& cols);

// The event for record `rec`, or false if it is not an in-use file or directory. `name`
// points into `cols` or `root_name`. `volume` tells the files of this disk from those of others in FileEvent::sharing.
bool event_at(const RecordColumns& cols, std::size_t rec, std::string_view root_name, std::uint64_t volume,
              wtng::FileEvent& event, std::string_view& name);

// The same for more_names[i]: an entry of its own, as in a directory walk, that shares its bytes with the others.
bool event_of_name(const RecordColumns& cols, std::size_t i, std::uint64_t volume, wtng::FileEvent& event, std::string_view& name);

// Emit FileEvents from parsed columns into a collector.
// Used by tests to verify the full parse → emit pipeline.
struct CollectedEvent {
    wtng::FileKey id = 0;
    wtng::FileKey parent_id = 0;
    std::uint64_t logical = 0;
    std::uint64_t allocated = 0;
    std::int64_t  mtime_unix = 0;
    wtng::NodeFlags flags = wtng::NodeFlags::None;
    std::string   name;
    std::uint32_t added = 0;
    wtng::Sharing sharing{};
};

std::vector<CollectedEvent> emit_events(const RecordColumns& cols,
                                        std::uint64_t total_records,
                                        const std::string& root_name);

} // namespace wtng::detail
