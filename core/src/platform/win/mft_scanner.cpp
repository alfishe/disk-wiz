// platform/win/mft_scanner.cpp — Windows raw-$MFT scanner (compiled only on Windows).
//
// Ported from the verified poc/win-fs-bench reader (TDD 01 §3): opens the volume read-only,
// reads the whole MFT, and drives the pure parser in core/src/ntfs/ to emit one FileEvent
// per name of every file and directory in use.
//
// Supports:
//   - Configurable single-threaded or multi-threaded parsing
//   - Synchronous or overlapped (IOCP-based) I/O
//   - $ATTRIBUTE_LIST following for heavily-fragmented MFT files
//
// SAFETY: GENERIC_READ only; the sole DeviceIoControl is the read-only
// FSCTL_GET_NTFS_VOLUME_DATA; nothing is ever written.
#include "ntfs/mft_parser.hpp"
#include "ntfs/mft_reader_types.hpp"
#include "ntfs/mft_volume.hpp"
#include "ntfs/ntfs_layout.hpp"
#include "platform/win/directory.hpp"
#include "platform/win/mft_scanner.hpp"
#include "platform/win/walk_scanner.hpp"
#include "wtng/scanner.hpp"

#include <exception>
#include <windows.h>
#include <winioctl.h>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <mutex>
#include <numeric>
#include <span>
#include <stop_token>
#include <string>
#include <optional>
#include <thread>
#include <vector>

namespace wtng {
namespace {

using ntfs::ParsedRecord;
using ntfs::ParseStatus;
using detail::RecordColumns;
using detail::ParseRangeResult;
using detail::event_at;
using detail::MftReaderConfig;

// ---- RAII wrappers ----

struct Handle {
    HANDLE h = INVALID_HANDLE_VALUE;
    Handle() = default;
    explicit Handle(HANDLE handle) : h(handle) {}
    Handle(Handle&& other) noexcept : h(other.h) { other.h = INVALID_HANDLE_VALUE; }
    Handle& operator=(Handle&& other) noexcept {
        if (this != &other) {
            if (h != INVALID_HANDLE_VALUE) ::CloseHandle(h);
            h = other.h;
            other.h = INVALID_HANDLE_VALUE;
        }
        return *this;
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { if (h != INVALID_HANDLE_VALUE) ::CloseHandle(h); }
    explicit operator bool() const { return h != INVALID_HANDLE_VALUE; }
};

struct AlignedBuf {
    void* p = nullptr;
    std::size_t size = 0;
    explicit AlignedBuf(std::size_t n) : size(n) {
        p = ::VirtualAlloc(nullptr, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    }
    ~AlignedBuf() { if (p) ::VirtualFree(p, 0, MEM_RELEASE); }
    std::byte* bytes() { return static_cast<std::byte*>(p); }
};

// ---- I/O helpers ----

Handle open_volume(const std::wstring& vol) {
    std::wstring dev = L"\\\\.\\" + vol;
    return Handle{ ::CreateFileW(dev.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 nullptr, OPEN_EXISTING, 0, nullptr) };
}

ntfs::VolumeRead reader_of(HANDLE h) {
    return [h](std::uint64_t off, void* dst, std::uint32_t bytes) {
        LARGE_INTEGER li; li.QuadPart = static_cast<LONGLONG>(off);
        if (!::SetFilePointerEx(h, li, nullptr, FILE_BEGIN)) return false;
        DWORD rd = 0;
        return ::ReadFile(h, dst, bytes, &rd, nullptr) && rd == bytes;
    };
}

// The geometry from the file system, the location of the whole $MFT from its own records.
bool read_layout(HANDLE h, ntfs::MftLayout& layout, bool follow_attr_list) {
    NTFS_VOLUME_DATA_BUFFER vd{}; DWORD got = 0;
    if (!::DeviceIoControl(h, FSCTL_GET_NTFS_VOLUME_DATA, nullptr, 0, &vd, sizeof vd, &got, nullptr))
        return false;
    if (vd.BytesPerFileRecordSegment == 0) return false;
    layout.record_size = vd.BytesPerFileRecordSegment;
    layout.sector_size = vd.BytesPerSector;
    layout.cluster_size = vd.BytesPerCluster;
    layout.mft_lcn = static_cast<std::uint64_t>(vd.MftStartLcn.QuadPart);
    layout.total_records = static_cast<std::uint64_t>(vd.MftValidDataLength.QuadPart) / layout.record_size;
    return ntfs::load_mft_runs(reader_of(h), layout, follow_attr_list);
}

// Full overlapped I/O implementation using IOCP. Takes the volume path to open a new handle.
bool read_mft_overlapped_with_path(const std::wstring& vol, const ntfs::MftLayout& layout,
                                   std::vector<std::byte>& out,
                                   std::uint32_t chunk_clusters, unsigned queue_depth,
                                   std::stop_token cancel, const ntfs::MftProgress& progress) {
    const std::uint64_t total_bytes = layout.total_records * layout.record_size;
    const auto jobs = ntfs::mft_read_jobs(layout, chunk_clusters);
    if (jobs.empty()) return false;
    out.resize(static_cast<std::size_t>(total_bytes));

    std::wstring dev = L"\\\\.\\" + vol;
    Handle hov{ ::CreateFileW(dev.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr) };
    if (!hov) return false;

    HANDLE iocp = ::CreateIoCompletionPort(hov.h, nullptr, 0, 0);
    if (!iocp) return false;

    const std::uint32_t chunk_bytes = chunk_clusters * layout.cluster_size;
    struct Slot {
        OVERLAPPED ov{};
        void* buf = nullptr;
        std::uint64_t dst_offset = 0;
        std::size_t job = 0;
    };
    std::vector<Slot> slots(queue_depth);
    for (auto& s : slots)
        s.buf = ::VirtualAlloc(nullptr, chunk_bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);

    std::size_t next_job = 0;
    unsigned in_flight = 0;
    std::byte* dst = out.data();
    std::uint64_t next_dst = 0;

    auto issue = [&](Slot& s) -> bool {
        if (next_job >= jobs.size()) return false;
        s.job = next_job;
        auto& j = jobs[next_job++];
        s.dst_offset = next_dst;
        next_dst += j.bytes;
        std::memset(&s.ov, 0, sizeof(s.ov));
        s.ov.Offset     = static_cast<DWORD>(j.offset & 0xFFFFFFFF);
        s.ov.OffsetHigh = static_cast<DWORD>(j.offset >> 32);
        DWORD rd = 0;
        BOOL ok = ::ReadFile(hov.h, s.buf, j.bytes, &rd, &s.ov);
        return ok || ::GetLastError() == ERROR_IO_PENDING;
    };

    // Issue initial batch.
    for (unsigned i = 0; i < queue_depth && next_job < jobs.size(); ++i)
        if (issue(slots[i])) ++in_flight;

    std::uint64_t bytes_done = 0;
    std::vector<char> finished(jobs.size(), 0);
    std::size_t contiguous = 0;
    std::uint64_t contiguous_bytes = 0;
    while (in_flight > 0) {
        if (cancel.stop_requested()) {
            // Cancel all pending I/O.
            ::CancelIo(hov.h);
            break;
        }
        DWORD bytes = 0; ULONG_PTR key = 0; LPOVERLAPPED pov = nullptr;
        BOOL ok = ::GetQueuedCompletionStatus(iocp, &bytes, &key, &pov, 100);  // 100ms timeout for cancel checks
        if (!pov) {
            if (!ok) {
                // Timeout or error — check cancel, then continue.
                if (cancel.stop_requested()) { ::CancelIo(hov.h); break; }
                continue;
            }
            continue;
        }
        Slot* s = reinterpret_cast<Slot*>(pov);
        --in_flight;

        // Copy completed data to the output buffer.
        if (ok && bytes > 0 && s->dst_offset + bytes <= total_bytes) {
            std::memcpy(dst + s->dst_offset, s->buf, bytes);
            bytes_done += bytes;
            // Reads finish in any order; what the parser may use is the unbroken start.
            finished[s->job] = 1;
            const std::size_t before = contiguous;
            while (contiguous < jobs.size() && finished[contiguous]) contiguous_bytes += jobs[contiguous++].bytes;
            if (progress && contiguous != before) progress(out.data(), contiguous_bytes);
        }

        // Issue next read.
        if (next_job < jobs.size() && issue(*s)) ++in_flight;
    }

    // Drain remaining completions.
    while (in_flight > 0) {
        DWORD bytes = 0; ULONG_PTR key = 0; LPOVERLAPPED pov = nullptr;
        if (!::GetQueuedCompletionStatus(iocp, &bytes, &key, &pov, 0)) break;
        if (pov) --in_flight;
    }

    for (auto& s : slots) if (s.buf) ::VirtualFree(s.buf, 0, MEM_RELEASE);
    ::CloseHandle(iocp);

    return bytes_done == total_bytes;
}

// ---- Utilities ----

std::wstring volume_of(const std::filesystem::path& p) {
    auto root = p.root_name();            // "C:" on Windows
    return root.empty() ? std::wstring{} : root.wstring();
}

std::string narrow_ascii(const std::wstring& w) {
    std::string s; s.reserve(w.size());
    for (wchar_t c : w) s.push_back(c < 128 ? static_cast<char>(c) : '?');
    return s;
}

// An open volume and where its $MFT lies: what checking that the reader applies leaves behind.
struct Primed {
    Handle handle;
    ntfs::MftLayout layout;
};

// The first read of the table on a volume handle can take a second or more when the volume has
// been written to lately (measured: 0.3-2.4 s on a busy 3.7 TB volume, nothing on an idle
// one), and that is a cost per handle. So checking that the reader applies and then scanning
// share one handle and one layout instead of paying it twice.
std::optional<Primed> prime(const std::wstring& vol, bool follow_attr_list) {
    Primed p;
    p.handle = open_volume(vol);
    if (!p.handle || !read_layout(p.handle.h, p.layout, follow_attr_list)) return std::nullopt;
    return p;
}

// ---- MftReader: the core engine, separate from the Scanner interface ----

struct MftReader {
    MftReader(std::wstring vol, MftReaderConfig cfg, std::optional<Primed> primed = std::nullopt)
        : vol_(std::move(vol)), cfg_(cfg), primed_(std::move(primed)) {}

    ScanError read(BatchSink& sink, std::stop_token cancel) {
        Handle h;
        ntfs::MftLayout g;
        if (primed_) {
            // Only the first read: a second scan of this object looks at the volume again.
            h = std::move(primed_->handle);
            g = std::move(primed_->layout);
            primed_.reset();
        } else {
            h = open_volume(vol_);
            if (!h) return ScanError::AccessDenied;
            if (!read_layout(h.h, g, cfg_.follow_attr_list)) return ScanError::NotSupported;
        }

        const std::string root_name = narrow_ascii(vol_);
        const std::size_t n = static_cast<std::size_t>(g.total_records);
        // Every thread keeps columns for the whole table and they are merged afterwards, so
        // more threads cost more than they save: on a 64-thread machine, 2.5M records, 64
        // threads took 1.5 s to parse and merge and 8 took 0.2 s. Parsing is not the bottleneck.
        const unsigned threads = cfg_.parse_threads > 0
            ? cfg_.parse_threads
            : std::clamp(std::thread::hardware_concurrency(), 1u, 8u);

        const std::uint32_t chunk_clusters =
            std::max<std::uint32_t>(1, (static_cast<std::uint32_t>(cfg_.chunk_mb) * 1024 * 1024) / g.cluster_size);

        // ---- Phase 1+2: read the MFT into RAM and parse it as it arrives ----
        std::vector<std::byte> mft;
        RecordColumns cols(n);
        ParseRangeResult total{};
        detail::MftParsePool pool(g.record_size, g.sector_size, g.total_records, threads);
        const ntfs::MftProgress progress = [&](const std::byte* table, std::uint64_t bytes) {
            pool.publish(table, bytes);
        };
        bool io_ok;
        if (cfg_.overlapped_io) {
            io_ok = read_mft_overlapped_with_path(vol_, g, mft, chunk_clusters,
                                                  cfg_.io_queue_depth, cancel, progress);
        } else {
            io_ok = ntfs::read_mft(reader_of(h.h), g, chunk_clusters, mft, cancel, progress);
        }
        const bool parsed = pool.finish(io_ok, cols, total);
        if (!io_ok || !parsed) {
            if (cancel.stop_requested()) return ScanError::Cancelled;
            return ScanError::Io;
        }

        if (cancel.stop_requested()) return ScanError::Cancelled;

        // ---- Phase 3: emit one FileEvent per name of every file and directory ----
        detail::settle_names(cols);
        const std::uint64_t volume = win::volume_with_links(win::Handle(vol_ + L"\\", FILE_READ_ATTRIBUTES, 0).get());     // as the walker has it
        for (std::size_t rec = 0; rec < n; ++rec) {
            FileEvent e;
            std::string_view name;
            if (event_at(cols, rec, root_name, volume, e, name)) sink.emit(e, name);
        }
        for (std::size_t i = 0; i < cols.more_names.size(); ++i) {
            FileEvent e;
            std::string_view name;
            if (detail::event_of_name(cols, i, volume, e, name)) sink.emit(e, name);
        }
        return ScanError::Ok;
    }

private:
    std::wstring vol_;
    MftReaderConfig cfg_;
    std::optional<Primed> primed_;
};

// ---- MftScanner: adapts MftReader to the Scanner interface ----

class MftScanner final : public Scanner {
public:
    explicit MftScanner(std::wstring vol, MftReaderConfig cfg = {}, std::optional<Primed> primed = std::nullopt)
        : reader_(std::move(vol), std::move(cfg), std::move(primed)) {}

    ScannerCaps capabilities() const noexcept override {
        return ScannerCaps{/*needs_elevation=*/true, /*whole_volume_only=*/true,
                           /*reports_allocated=*/true, /*reports_hardlinks=*/false};
    }
    std::string_view name() const noexcept override { return "ntfs-mft"; }

    ScanError scan(const ScanTarget&, const ScanOptions&, BatchSink& sink,
                   std::stop_token cancel) override {
        return reader_.read(sink, cancel);
    }

    // USN journal records carry neither full paths nor sizes, so catch-up uses a full rescan.
    std::string get_current_checkpoint(const ScanTarget&) override { return ""; }

    ScanError estimate_delta(const ScanTarget&, const ScanOptions&, DeltaEstimate&) override {
        return ScanError::Unsupported;
    }

    ScanError scan_delta(const ScanTarget&, const ScanOptions&,
                         DeltaBatchSink&, std::stop_token) override {
        return ScanError::Unsupported;
    }

private:
    MftReader reader_;
};

} // namespace

std::unique_ptr<Scanner> make_mft_scanner(std::wstring volume, detail::MftReaderConfig config) {
    return std::make_unique<MftScanner>(std::move(volume), config);
}

// The $MFT reader where it applies (a whole NTFS volume, administrator rights), else the walker.
std::unique_ptr<Scanner> make_platform_scanner(const ScanTarget& target, const ScanOptions& opts) {
    if (target.roots.empty()) return nullptr;
    const std::string& wanted = opts.scanner_override;
    if (!wanted.empty() && wanted != "ntfs-mft" && wanted != "win-walk") return nullptr;
    const std::wstring vol = volume_of(target.roots.front());
    // The MFT reader emits the whole volume; a folder target needs the walker.
    if (wanted != "win-walk" && opts.prefer_raw && !vol.empty() &&
        target.roots.front().relative_path().empty()) {
        MftReaderConfig config;
        if (auto primed = prime(vol, config.follow_attr_list)) {
            return std::make_unique<MftScanner>(vol, config, std::move(primed));
        }
    }
    if (!opts.prefer_raw && wanted.empty()) return nullptr;   // the portable walker was asked for
    return make_win_walker();
}

} // namespace wtng
