// platform/mac/event_history.hpp — what the calls of an FSEvents stream tell, apart from the stream, so that tests can make
// up calls that the system makes once in thousands of times.
#pragma once

#include "wtng/delta_scanner.hpp"
#include "wtng/types.hpp"

#include <CoreServices/CoreServices.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <stop_token>
#include <string>

namespace wtng::mac {

struct HistoryRead {
    DeltaBatchSink& sink;
    const ScanOptions& opts;
    std::stop_token cancel;
    std::uint32_t processed = 0;
    ScanError error = ScanError::Ok;
    FSEventStreamEventId last = 0;      // of the events told: all up to it were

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
