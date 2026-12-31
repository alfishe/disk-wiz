// platform/mac/event_history.hpp — what the calls of an FSEvents stream tell, apart from the stream, so that tests can make
// up calls that the system makes once in thousands of times.
#pragma once

#include "wtng/delta_scanner.hpp"
#include "wtng/types.hpp"

#include <CoreServices/CoreServices.h>
#include <sys/stat.h>

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>

namespace wtng::mac {

// The volume whose changes are those of a scan of "/", and of no other root: the one with the data, as nothing changes on that of
// the system. Everything below "/" would be told with what happens on all other disks, which a scan of "/" leaves out. While
// builds ran on another disk that was 270 000 events instead of 14 000, and some were dropped each time: then the whole disk is
// read anew. Its paths begin at its own root; the folders of it that are in "/" too are there under the same names.
inline std::optional<dev_t> volume_with_the_changes(const std::filesystem::path& root) {
    struct stat st;
    // Before macOS 10.15 there is one volume for both. Since then "/" itself has the number of the one with the data, but nobody promised that.
    if (root != "/" || (::stat("/System/Volumes/Data", &st) != 0 && ::stat("/", &st) != 0)) return {};
    return st.st_dev;
}

// Where in the history the next read begins. Events do not come in the order of their ids: nearly every burst of files has some
// that come after others with larger ids, up to 135 ms later on a busy machine. Going on after the largest id that came, nobody
// would hear of those. So a read moves the place only to what was told `kAllHaveCome` ago or earlier. What came since is told again
// by the next read, with those that were late; that a file has not changed after all costs a look at it.
struct HistoryPlace {
    static constexpr std::int64_t kAllHaveCome = 5000;      // ms

    std::uint64_t from = 0;     // everything up to this id was told
    std::uint64_t told = 0;     // the largest id that was told, but smaller ones may be missing; 0: none after `from`
    std::int64_t at = 0;        // when it was, ms since 1970

    // "<from>" or "<from>-<told>@<at>".
    static std::optional<HistoryPlace> parse(std::string_view text) {
        HistoryPlace p;
        const char* at = text.data();
        const char* const end = at + text.size();
        const auto number = [&](auto& out) {
            const auto [next, error] = std::from_chars(at, end, out);
            const bool ok = error == std::errc{} && out > 0;
            at = next;
            return ok;
        };
        if (!number(p.from)) return {};
        if (at == end) return p;
        if (*at++ != '-' || !number(p.told) || at == end || *at++ != '@' || !number(p.at) || at != end || p.told <= p.from) return {};
        return p;
    }

    std::string text() const {
        return std::to_string(from) + (told == 0 ? std::string() : "-" + std::to_string(told) + "@" + std::to_string(at));
    }

    // After a read from here that ended at `now` and was told ids up to `last` (0: none).
    HistoryPlace after(std::uint64_t last, std::int64_t now) const {
        HistoryPlace next = *this;
        if (told != 0) {
            if (now < at) next.at = now;                        // the clock was set back
            if (now < at || now - at < kAllHaveCome) return next;
            next = {told, 0, 0};
        }
        if (last > next.from) {
            next.told = last;
            next.at = now;
        }
        return next;
    }
};

// How many events there will be, if `seen` of them came up to the id `last` of the history from `from` to `upto`. Ids are given out
// on all disks together, so this is an estimate.
inline std::uint64_t events_in_all(std::uint64_t seen, std::uint64_t from, std::uint64_t last, std::uint64_t upto) {
    if (last <= from || upto <= last) return seen;
    return static_cast<std::uint64_t>(static_cast<double>(seen) * static_cast<double>(upto - from) / static_cast<double>(last - from));
}

// To two digits, so that an estimate does not look like a count.
inline std::uint64_t round_number(std::uint64_t n) {
    std::uint64_t unit = 1;
    while (n / unit >= 100) unit *= 10;
    return (n + unit / 2) / unit * unit;
}

// What was counted in a history from `from` to `upto`: all of it, or a part that came up to `last`.
inline std::uint64_t counted_or_estimated(bool all, std::uint64_t counted, std::uint64_t from, std::uint64_t last, std::uint64_t upto) {
    return all ? counted : round_number(events_in_all(counted, from, last, upto));
}

struct HistoryRead {
    DeltaBatchSink& sink;
    const ScanOptions& opts;
    std::stop_token cancel;
    std::uint32_t processed = 0;
    ScanError error = ScanError::Ok;
    FSEventStreamEventId last = 0;      // the largest id of the events told
    std::string before{};               // stands before every path
    std::uint64_t from = 0, upto = 0;   // the ids between which the history is read, to tell how far it is

    // One call of the stream. True if nobody has to wait for more: the history is told, is of no use, or was cancelled.
    bool take(std::size_t count, const char* const* paths, const FSEventStreamEventFlags* flags, const FSEventStreamEventId* ids) {
        if (error != ScanError::Ok) return true;
        if (cancel.stop_requested()) {
            error = ScanError::Cancelled;
            return true;
        }
        // Any of these means the history is incomplete: only a full rescan is correct.
        constexpr FSEventStreamEventFlags kIncomplete =
            kFSEventStreamEventFlagMustScanSubDirs | kFSEventStreamEventFlagUserDropped |
            kFSEventStreamEventFlagKernelDropped | kFSEventStreamEventFlagEventIdsWrapped |
            kFSEventStreamEventFlagRootChanged;
        bool done = false;
        for (std::size_t i = 0; i < count; ++i) {
            // What follows in the same call is told as well: left out, it is lost as soon as another call moves `last` on.
            if (flags[i] & kFSEventStreamEventFlagHistoryDone) {
                done = true;
                continue;
            }
            if (flags[i] & kIncomplete) {
                error = ScanError::NoCache;
                return true;
            }
            DeltaEvent ev;
            ev.action = DeltaAction::Modified;
            ev.path = before + paths[i];
            sink.emit_delta(ev);
            last = std::max(last, ids[i]);
            ++processed;
            if (opts.progress_cb && (processed == 1 || processed % 100 == 0)) {
                const auto total = std::min<std::uint64_t>(events_in_all(processed, from, last, upto), UINT32_MAX);
                opts.progress_cb(processed, static_cast<std::uint32_t>(total), kReadingHistory);
            }
        }
        return done;
    }
};

} // namespace wtng::mac
