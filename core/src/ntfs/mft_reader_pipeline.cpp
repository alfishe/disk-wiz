// mft_reader_pipeline.cpp — in-memory MFT parse pipeline, extracted for testability.
// The mft_scanner.cpp uses these same functions; tests exercise them with synthetic data.
#include "ntfs/mft_reader_types.hpp"
#include "ntfs/mft_parser.hpp"
#include "ntfs/ntfs_layout.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <exception>
#include <mutex>
#include <thread>
#include <string>
#include <string_view>

namespace wtng::detail {
namespace {

// Name space first, then the base record over an extension, then the earlier record.
std::uint64_t rank_of(int priority, bool base, std::uint64_t record) {
    constexpr std::uint64_t kRecords = (1ull << 40) - 1;
    return (static_cast<std::uint64_t>(priority) << 41) | (std::uint64_t{base} << 40) | (kRecords - record);
}

// A name has at most 255 UTF-16 units: its length in bytes always fits the columns.
std::uint32_t keep_text(RecordColumns& cols, std::string_view name) {
    const auto at = static_cast<std::uint32_t>(cols.name_blob.size());
    cols.name_blob.insert(cols.name_blob.end(), name.begin(), name.end());
    return at;
}

void add_name(RecordColumns& cols, std::size_t idx, std::uint32_t parent, std::string_view name) {
    if (name.empty()) return;
    const std::uint32_t at = keep_text(cols, name);
    cols.more_names.push_back({static_cast<std::uint32_t>(idx), parent, at, static_cast<std::uint16_t>(name.size())});
}

bool is_dos_only(std::uint64_t rank) { return (rank >> 41) <= 1; }

// The best name goes into the columns, the others, unless DOS-only, to more_names.
void offer_name(RecordColumns& cols, std::size_t idx, std::uint64_t rank, std::uint32_t parent,
                std::string_view name) {
    const std::uint64_t held = cols.name_rank[idx];
    if (rank <= held) {
        if (!is_dos_only(rank)) add_name(cols, idx, parent, name);
        return;
    }
    if (!is_dos_only(held) && cols.name_len[idx] > 0) {
        cols.more_names.push_back({static_cast<std::uint32_t>(idx), cols.parent[idx], cols.name_off[idx], cols.name_len[idx]});
    }
    cols.name_rank[idx] = rank;
    cols.parent[idx] = parent;
    cols.name_off[idx] = keep_text(cols, name);
    cols.name_len[idx] = static_cast<std::uint16_t>(name.size());
}

wtng::Sharing sharing_of(const RecordColumns& cols, std::size_t rec, std::uint64_t volume) {
    if (!(cols.state[rec] & RecordColumns::kManyNames) || cols.allocated[rec] == 0) return {};
    return wtng::Sharing::hard_link(volume, static_cast<std::uint64_t>(rec) | static_cast<std::uint64_t>(cols.sequence[rec]) << 48);
}

}  // namespace

ParseRangeResult parse_mft_range(const std::byte* mft_data,
                                 std::uint32_t rec_size,
                                 std::uint32_t sector_size,
                                 std::uint64_t total_records,
                                 std::uint64_t rec_lo,
                                 std::uint64_t rec_hi,
                                 RecordColumns& cols) {
    ParseRangeResult pr{};
    // Temporary buffer for fixup-in-place operations.
    // Stack buffer is fine — rec_size is typically 1024, max 4096.
    std::byte tmp[4096];

    for (std::uint64_t r = rec_lo; r < rec_hi && r < total_records; ++r) {
        if (rec_size > sizeof(tmp)) continue;

        // Copy the record so fixup can work in-place.
        std::memcpy(tmp, mft_data + r * rec_size, rec_size);
        auto rec = std::span<std::byte>(tmp, rec_size);
        if (!ntfs::apply_fixups(rec, sector_size)) continue;
        std::span<const std::byte> crec(tmp, rec_size);

        // Extension record: what it holds belongs to its base record.
        if (auto ext = ntfs::parse_extension_data(crec)) {
            const std::size_t base_idx = static_cast<std::size_t>(ext->base_record);
            if (base_idx < cols.state.size()) {
                cols.logical[base_idx]   += ext->logical;
                cols.allocated[base_idx] += ext->allocated;
                if (ext->is_link) cols.state[base_idx] |= RecordColumns::kLink;
                if (ext->name_priority >= 0 && base_idx != ntfs::kRootRecord) {
                    offer_name(cols, base_idx, rank_of(ext->name_priority, false, r),
                               static_cast<std::uint32_t>(ext->parent), ext->name);
                    for (const auto& more : ext->more_names) add_name(cols, base_idx, static_cast<std::uint32_t>(more.parent), more.name);
                }
            }
            continue;
        }

        ntfs::ParsedRecord parsed;
        if (ntfs::parse_file_record(crec, parsed) != ntfs::ParseStatus::Ok) continue;

        const std::size_t idx = static_cast<std::size_t>(r);
        cols.state[idx] |= RecordColumns::kInUse;
        if (parsed.is_dir) cols.state[idx] |= RecordColumns::kDirectory;
        if (parsed.is_link) cols.state[idx] |= RecordColumns::kLink;
        cols.mtime[idx]      = parsed.mtime_unix;
        cols.added[idx]      = parsed.added;
        cols.sequence[idx]   = parsed.sequence;
        cols.logical[idx]   += parsed.logical;
        cols.allocated[idx] += parsed.allocated;

        // Root record (record 5) gets an empty name — the caller provides the volume label.
        if (r == ntfs::kRootRecord) {
            cols.parent[idx] = static_cast<std::uint32_t>(ntfs::kRootRecord);
        } else if (parsed.name_priority >= 0) {
            offer_name(cols, idx, rank_of(parsed.name_priority, true, r),
                       static_cast<std::uint32_t>(parsed.parent), parsed.name);
            for (const auto& more : parsed.more_names) add_name(cols, idx, static_cast<std::uint32_t>(more.parent), more.name);
        }

        if (parsed.is_dir) pr.dirs++;
        else pr.files++;
    }
    return pr;
}

struct MftParsePool::State {
    State(std::uint32_t rec, std::uint32_t sector, std::uint64_t total, unsigned threads,
          std::uint64_t task)
        : rec_size(rec), sector_size(sector), total_records(total), task_records(std::max<std::uint64_t>(task, 1)),
          tasks((total + task_records - 1) / task_records),
          parts(std::max(1u, threads)), counts(parts.size()), failures(parts.size()) {}

    void work(std::size_t w) {
        try {
            for (std::uint64_t t = next++; t < tasks; t = next++) {
                const std::uint64_t lo = t * task_records;
                const std::uint64_t hi = std::min(total_records, lo + task_records);
                const std::byte* data;
                {
                    std::unique_lock<std::mutex> lock(mu);
                    cv.wait(lock, [&] { return ready >= hi * rec_size || abandoned; });
                    if (abandoned) return;
                    data = base;
                }
                if (!parts[w]) parts[w] = std::make_unique<RecordColumns>(static_cast<std::size_t>(total_records));
                const ParseRangeResult r = parse_mft_range(data, rec_size, sector_size, total_records, lo, hi, *parts[w]);
                counts[w].files += r.files;
                counts[w].dirs += r.dirs;
            }
        } catch (...) {
            failures[w] = std::current_exception();
            // The others would wait for records that this worker was to parse.
            std::lock_guard<std::mutex> lock(mu);
            abandoned = true;
            cv.notify_all();
        }
    }

    const std::uint32_t rec_size, sector_size;
    const std::uint64_t total_records, task_records, tasks;
    std::mutex mu;
    std::condition_variable cv;
    const std::byte* base = nullptr;
    std::uint64_t ready = 0;
    bool abandoned = false;
    std::atomic<std::uint64_t> next{0};
    std::vector<std::unique_ptr<RecordColumns>> parts;
    std::vector<ParseRangeResult> counts;
    std::vector<std::exception_ptr> failures;
    std::vector<std::jthread> pool;
};

MftParsePool::MftParsePool(std::uint32_t rec_size, std::uint32_t sector_size,
                           std::uint64_t total_records, unsigned threads, std::uint64_t task_records)
    : state_(std::make_unique<State>(rec_size, sector_size, total_records, threads, task_records)) {
    for (std::size_t w = 0; w < state_->parts.size(); ++w) {
        state_->pool.emplace_back([s = state_.get(), w] { s->work(w); });
    }
}

MftParsePool::~MftParsePool() {
    if (!state_) return;
    {
        std::lock_guard<std::mutex> lock(state_->mu);
        state_->abandoned = true;
    }
    state_->cv.notify_all();
    state_->pool.clear();   // joins
}

void MftParsePool::publish(const std::byte* base, std::uint64_t ready_bytes) {
    {
        std::lock_guard<std::mutex> lock(state_->mu);
        state_->base = base;
        state_->ready = std::max(state_->ready, ready_bytes);
    }
    state_->cv.notify_all();
}

bool MftParsePool::finish(bool complete, RecordColumns& cols, ParseRangeResult& total) {
    if (!complete) {
        {
            std::lock_guard<std::mutex> lock(state_->mu);
            state_->abandoned = true;
        }
        state_->cv.notify_all();
    }
    state_->pool.clear();   // joins
    for (const auto& failure : state_->failures) {
        if (failure) std::rethrow_exception(failure);
    }
    if (!complete) return false;
    for (std::size_t w = 0; w < state_->parts.size(); ++w) {
        if (state_->parts[w]) merge_columns(cols, *state_->parts[w]);
        total.files += state_->counts[w].files;
        total.dirs += state_->counts[w].dirs;
        state_->parts[w].reset();
    }
    return true;
}

void merge_columns(RecordColumns& into, const RecordColumns& part) {
    for (std::size_t idx = 0; idx < into.state.size() && idx < part.state.size(); ++idx) {
        into.state[idx]     |= part.state[idx];
        into.logical[idx]   += part.logical[idx];
        into.allocated[idx] += part.allocated[idx];
        if (part.state[idx] & RecordColumns::kInUse) {
            into.mtime[idx] = part.mtime[idx];
            into.added[idx] = part.added[idx];
            into.sequence[idx] = part.sequence[idx];
            if (idx == ntfs::kRootRecord) into.parent[idx] = part.parent[idx];
        }
        if (part.name_rank[idx] != 0) {
            offer_name(into, idx, part.name_rank[idx], part.parent[idx],
                       std::string_view(part.name_blob.data() + part.name_off[idx], part.name_len[idx]));
        }
    }
    for (const auto& more : part.more_names) {
        if (more.record < into.state.size()) add_name(into, more.record, more.parent, {part.name_blob.data() + more.name_off, more.name_len});
    }
}

void settle_names(RecordColumns& cols) {
    std::erase_if(cols.more_names, [&](const RecordColumns::MoreName& m) {
        return (cols.state[m.record] & (RecordColumns::kInUse | RecordColumns::kDirectory)) != RecordColumns::kInUse;
    });
    const auto text = [&](const RecordColumns::MoreName& m) { return std::string_view(cols.name_blob.data() + m.name_off, m.name_len); };
    std::sort(cols.more_names.begin(), cols.more_names.end(), [&](const auto& a, const auto& b) {
        if (a.record != b.record) return a.record < b.record;
        return a.parent != b.parent ? a.parent < b.parent : text(a) < text(b);
    });
    for (const auto& more : cols.more_names) cols.state[more.record] |= RecordColumns::kManyNames;
}

bool event_at(const RecordColumns& cols, std::size_t rec, std::string_view root_name, std::uint64_t volume,
              wtng::FileEvent& event, std::string_view& name) {
    if (!(cols.state[rec] & RecordColumns::kInUse)) return false;
    // No name and nothing in it: the records NTFS reserves for itself (12-15), not part of any
    // directory. One with data but no readable name stays, as "?", so its size is counted.
    if (rec != ntfs::kRootRecord && cols.name_len[rec] == 0 && cols.logical[rec] == 0 &&
        cols.allocated[rec] == 0 && !(cols.state[rec] & RecordColumns::kDirectory)) {
        return false;
    }
    event = {};
    event.id = rec;
    event.parent_id = (rec == ntfs::kRootRecord) ? ntfs::kRootRecord : cols.parent[rec];
    if (cols.state[rec] & RecordColumns::kLink) {
        // As a directory walk reports it: an entry with no size and nothing below it.
        event.flags = wtng::NodeFlags::Symlink;
    } else {
        event.logical = cols.logical[rec];
        event.allocated = cols.allocated[rec];
        event.mtime_unix = cols.mtime[rec];
        event.added = cols.added[rec];
        if (cols.state[rec] & RecordColumns::kDirectory) event.flags = wtng::NodeFlags::Directory;
        event.sharing = sharing_of(cols, rec, volume);
    }
    if (cols.name_len[rec] > 0) {
        name = std::string_view(cols.name_blob.data() + cols.name_off[rec], cols.name_len[rec]);
    } else {
        name = (rec == ntfs::kRootRecord) ? root_name : std::string_view("?");
    }
    return true;
}

bool event_of_name(const RecordColumns& cols, std::size_t i, std::uint64_t volume, wtng::FileEvent& event, std::string_view& name) {
    const RecordColumns::MoreName& more = cols.more_names[i];
    if (!event_at(cols, more.record, {}, volume, event, name)) return false;
    event.id = cols.state.size() + i;           // no record has it
    event.parent_id = more.parent;
    name = std::string_view(cols.name_blob.data() + more.name_off, more.name_len);
    return true;
}

std::vector<CollectedEvent> emit_events(const RecordColumns& parsed,
                                        std::uint64_t total_records,
                                        const std::string& root_name) {
    RecordColumns cols = parsed;
    settle_names(cols);
    std::vector<CollectedEvent> events;
    wtng::FileEvent event;
    std::string_view name;
    const auto put = [&] {
        events.push_back({event.id, event.parent_id, event.logical, event.allocated,
                          event.mtime_unix, event.flags, std::string(name), event.added, event.sharing});
    };
    const std::size_t n = std::min(static_cast<std::size_t>(total_records), cols.state.size());
    for (std::size_t rec = 0; rec < n; ++rec) if (event_at(cols, rec, root_name, 1, event, name)) put();
    for (std::size_t i = 0; i < cols.more_names.size(); ++i) {
        if (cols.more_names[i].record < n && event_of_name(cols, i, 1, event, name)) put();
    }
    return events;
}

} // namespace wtng::detail
