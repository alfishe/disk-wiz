// platform/mac/event_history.hpp — what the calls of an FSEvents stream tell, apart from the stream, so that tests can make
// up calls that the system makes once in thousands of times.
#pragma once

#include "wtng/delta_scanner.hpp"
#include "wtng/types.hpp"

#include <CoreServices/CoreServices.h>

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>

namespace wtng::mac {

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

struct HistoryRead {
    DeltaBatchSink& sink;
    const ScanOptions& opts;
    std::stop_token cancel;
    std::uint32_t processed = 0;
    ScanError error = ScanError::Ok;
    FSEventStreamEventId last = 0;      // the largest id of the events told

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
            ev.path = paths[i];
            sink.emit_delta(ev);
            last = std::max(last, ids[i]);
            ++processed;
            if (opts.progress_cb && (processed == 1 || processed % 100 == 0)) {
                const std::string msg = "Catching up: " + std::to_string(processed) + " changes...";
                opts.progress_cb(processed, 0, msg.c_str());
            }
        }
        return done;
    }
};

} // namespace wtng::mac
