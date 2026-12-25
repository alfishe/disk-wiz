// mft_volume.cpp — see mft_volume.hpp.
#include "ntfs/mft_volume.hpp"
#include "ntfs/ntfs_layout.hpp"
#include "wtng/byte_cursor.hpp"

#include <algorithm>
#include <cstring>
#include <optional>
#include <utility>

namespace wtng::ntfs {
namespace {

// A table or a list larger than these is corrupt, not big: 2^32 records is NTFS's limit.
constexpr std::uint64_t kMaxClusters = 1ull << 40;
constexpr std::uint64_t kMaxListBytes = 16u * 1024 * 1024;

bool usable(const MftLayout& l) {
    return l.sector_size >= 256 && l.cluster_size >= l.sector_size && l.cluster_size % l.sector_size == 0 &&
           l.record_size >= l.sector_size && l.record_size % l.sector_size == 0 && l.record_size <= 65536;
}

// Reads `bytes` at `offset` of the stream that `runs` describes.
bool read_stream(const VolumeRead& read, const std::vector<Run>& runs, std::uint32_t cluster,
                 std::uint64_t offset, std::byte* dst, std::uint32_t bytes) {
    std::uint64_t start = 0;
    for (const Run& run : runs) {
        if (run.length > kMaxClusters) return false;
        const std::uint64_t length = run.length * cluster;
        if (offset < start + length && bytes > 0) {
            const std::uint64_t inside = offset - start;
            const auto part = static_cast<std::uint32_t>(std::min<std::uint64_t>(bytes, length - inside));
            if (!read(static_cast<std::uint64_t>(run.lcn) * cluster + inside, dst, part)) return false;
            dst += part;
            offset += part;
            bytes -= part;
        }
        if (bytes == 0) return true;
        start += length;
    }
    return false;
}

struct Attribute {
    std::size_t at, length;
    std::uint32_t type;
    bool non_resident;
    std::uint8_t name_length;
};

// The attributes of a fixed-up record, as far as they stay inside it.
std::vector<Attribute> attributes_of(std::span<const std::byte> record) {
    std::vector<Attribute> out;
    ByteCursor c(record);
    const auto first = c.peek_le_at<std::uint16_t>(rec::kFirstAttrOffset);
    if (!first) return out;
    std::size_t at = *first;
    while (out.size() < 256) {
        const auto type = c.peek_le_at<std::uint32_t>(at + attr::kType);
        const auto length = c.peek_le_at<std::uint32_t>(at + attr::kLength);
        if (!type || *type == kAttrEnd || !length || *length < 16 || *length > record.size() - at) break;
        const auto non_resident = c.peek_le_at<std::uint8_t>(at + attr::kNonResident);
        const auto name_length = c.peek_le_at<std::uint8_t>(at + attr::kNameLength);
        if (!non_resident || !name_length) break;
        out.push_back({at, *length, *type, *non_resident != 0, *name_length});
        at += *length;
    }
    return out;
}

std::vector<Run> runs_of(std::span<const std::byte> record, const Attribute& a) {
    ByteCursor c(record);
    const auto pairs = c.peek_le_at<std::uint16_t>(a.at + attr::kMappingPairsOff);
    if (!pairs || *pairs >= a.length) return {};
    return parse_runlist(record.subspan(a.at + *pairs, a.length - *pairs));
}

// The runs of the unnamed $DATA extent in `record` that starts at cluster `vcn`.
std::vector<Run> data_extent(std::span<const std::byte> record, std::uint64_t vcn) {
    ByteCursor c(record);
    for (const Attribute& a : attributes_of(record)) {
        if (a.type != kAttrData || !a.non_resident || a.name_length != 0) continue;
        const auto first = c.peek_le_at<std::uint64_t>(a.at + attr::kStartingVcn);
        if (first && *first == vcn) return runs_of(record, a);
    }
    return {};
}

// The value of record 0's $ATTRIBUTE_LIST, resident or not; nothing when
// it does not fit its record or cannot be read.
std::optional<std::vector<std::byte>> attribute_list(const VolumeRead& read, const MftLayout& l,
                                      std::span<const std::byte> record, const Attribute& a) {
    ByteCursor c(record);
    if (!a.non_resident) {
        const auto offset = c.peek_le_at<std::uint16_t>(a.at + attr::kValueOffset);
        const auto length = c.peek_le_at<std::uint32_t>(a.at + attr::kValueLength);
        if (!offset || !length || *offset > a.length || *length > a.length - *offset) return std::nullopt;
        const auto value = record.subspan(a.at + *offset, *length);
        return std::vector<std::byte>(value.begin(), value.end());
    }
    const auto size = c.peek_le_at<std::uint64_t>(a.at + attr::kRealSize);
    if (!size || *size == 0 || *size > kMaxListBytes) return std::nullopt;
    const std::uint64_t rounded = (*size + l.sector_size - 1) / l.sector_size * l.sector_size;
    std::vector<std::byte> value(static_cast<std::size_t>(rounded));
    if (!read_stream(read, runs_of(record, a), l.cluster_size, 0, value.data(),
                     static_cast<std::uint32_t>(rounded))) {
        return std::nullopt;
    }
    value.resize(static_cast<std::size_t>(*size));
    return value;
}

} // namespace

bool load_mft_runs(const VolumeRead& read, MftLayout& layout, bool follow_attribute_list) {
    layout.runs.clear();
    if (!usable(layout) || layout.mft_lcn > kMaxClusters) return false;

    std::vector<std::byte> record(layout.record_size);
    if (!read(layout.mft_lcn * layout.cluster_size, record.data(), layout.record_size) ||
        !apply_fixups(record, layout.sector_size)) {
        return false;
    }
    layout.runs = data_extent(record, 0);
    if (layout.runs.empty()) return false;
    if (!follow_attribute_list) return true;

    std::vector<std::byte> list;
    for (const Attribute& a : attributes_of(record)) {
        if (a.type != kAttrAttributeList) continue;
        auto value = attribute_list(read, layout, record, a);
        if (!value) return false;   // the table would silently end at its first extent
        list = std::move(*value);
    }
    // Later extents, in the order of the table: each one maps the records holding the next.
    std::vector<std::pair<std::uint64_t, std::uint64_t>> extents;   // {starting VCN, record}
    for (const AttributeListEntry& e : parse_attribute_list(list)) {
        if (e.type == kAttrData && e.name_length == 0 && e.lowest_vcn != 0 && e.record_ref != 0) {
            extents.emplace_back(e.lowest_vcn, e.record_ref);
        }
    }
    std::sort(extents.begin(), extents.end());
    for (const auto& [vcn, number] : extents) {
        std::vector<std::byte> extension(layout.record_size);
        if (number > kMaxClusters ||
            !read_stream(read, layout.runs, layout.cluster_size, number * layout.record_size,
                         extension.data(), layout.record_size) ||
            !apply_fixups(extension, layout.sector_size)) {
            return false;
        }
        const std::vector<Run> more = data_extent(extension, vcn);
        if (more.empty()) return false;
        layout.runs.insert(layout.runs.end(), more.begin(), more.end());
    }
    return true;
}

std::vector<ReadJob> mft_read_jobs(const MftLayout& layout, std::uint32_t chunk_clusters) {
    std::vector<ReadJob> jobs;
    if (!usable(layout) || layout.total_records > kMaxClusters / layout.record_size) return jobs;
    const std::uint64_t total = layout.total_records * layout.record_size;
    // Whole clusters that fit the 32 bits of one read.
    const std::uint64_t chunk = std::clamp<std::uint64_t>(chunk_clusters, 1, (1u << 30) / layout.cluster_size);
    std::uint64_t done = 0;
    for (const Run& run : layout.runs) {
        if (run.length > kMaxClusters) return {};
        std::uint64_t cluster = static_cast<std::uint64_t>(run.lcn);
        for (std::uint64_t left = run.length; left > 0 && done < total;) {
            const std::uint64_t count = std::min(left, chunk);
            const std::uint64_t bytes = std::min(count * layout.cluster_size, total - done);
            jobs.push_back({cluster * layout.cluster_size, static_cast<std::uint32_t>(bytes)});
            done += bytes;
            left -= count;
            cluster += count;
        }
    }
    if (done != total) jobs.clear();
    return jobs;
}

bool read_mft(const VolumeRead& read, const MftLayout& layout, std::uint32_t chunk_clusters,
              std::vector<std::byte>& out, std::stop_token cancel, const MftProgress& progress) {
    const auto jobs = mft_read_jobs(layout, chunk_clusters);
    if (jobs.empty()) return false;
    out.resize(static_cast<std::size_t>(layout.total_records * layout.record_size));
    std::byte* dst = out.data();
    for (const ReadJob& job : jobs) {
        if (cancel.stop_requested() || !read(job.offset, dst, job.bytes)) return false;
        dst += job.bytes;
        if (progress) progress(out.data(), static_cast<std::uint64_t>(dst - out.data()));
    }
    return true;
}

} // namespace wtng::ntfs
