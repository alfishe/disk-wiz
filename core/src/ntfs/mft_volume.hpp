// mft_volume.hpp — finding and reading the $MFT of a volume. All access goes through a read
// callback, so a fragmented table can be tested without a volume that has one.
#pragma once

#include "ntfs/mft_parser.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <stop_token>
#include <vector>

namespace wtng::ntfs {

// Reads `bytes` at byte `offset` of the volume. Offsets and sizes are whole sectors.
using VolumeRead = std::function<bool(std::uint64_t offset, void* dst, std::uint32_t bytes)>;

struct MftLayout {
    std::uint32_t record_size = 0, sector_size = 0, cluster_size = 0;
    std::uint64_t mft_lcn = 0;          // cluster of the table's first record
    std::uint64_t total_records = 0;
    std::vector<Run> runs;              // where the table lies, in file order
};

// Fills `runs` from record 0 and, for a table so fragmented that its run list spills over,
// from the extension records named in its $ATTRIBUTE_LIST. The other fields are inputs.
bool load_mft_runs(const VolumeRead& read, MftLayout& layout, bool follow_attribute_list = true);

struct ReadJob {
    std::uint64_t offset;   // on the volume
    std::uint32_t bytes;
};

// The table as a sequence of reads of at most `chunk_clusters` each, in file order. Empty
// when the runs do not cover all of `total_records`.
std::vector<ReadJob> mft_read_jobs(const MftLayout& layout, std::uint32_t chunk_clusters);

// Called after each read with the start of the table and how many of its bytes are final.
using MftProgress = std::function<void(const std::byte* table, std::uint64_t bytes)>;

// Reads the whole table into `out`.
bool read_mft(const VolumeRead& read, const MftLayout& layout, std::uint32_t chunk_clusters,
              std::vector<std::byte>& out, std::stop_token cancel, const MftProgress& progress = {});

} // namespace wtng::ntfs
