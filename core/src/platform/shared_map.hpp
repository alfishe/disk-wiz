// platform/shared_map.hpp — whether a file is a copy that shares all its bytes, by the map of its blocks as btrfs, xfs
// (FIEMAP) and ReFS (FSCTL_GET_RETRIEVAL_POINTERS_AND_REFCOUNT) tell it.
#pragma once

#include "wtng/types.hpp"

#include <algorithm>
#include <cstdint>

namespace wtng {

// Below this a file is not asked: a third of the shared bytes were in such files, but there are ten times as many of them, and
// asking all made a scan take more than twice as long.
constexpr std::uint64_t kLeastToAskForSharing = 64 << 10;

// A piece of a file on the disk, in bytes. What lies between two pieces is a hole.
struct MapPiece {
    enum Kind : std::uint8_t {
        Shared,     // also belongs to other files
        Own,        // belongs to this file alone, or it is not known where it is
        Room,       // belongs to this file alone, but nothing was written to it
    };
    std::uint64_t logical = 0, physical = 0, length = 0;
    Kind kind = Own;
};

// What the map of a file, handed over piece by piece, says of its sharing: files whose bytes are all in the same places are one
// group. One that was changed after it was copied has some of its own and counts in full, like a clone on APFS.
class SharedMap {
public:
    explicit SharedMap(std::uint64_t size) : size_(size) {}

    // False once the rest does not matter.
    bool add(const MapPiece& p) {
        const std::uint64_t end = p.logical + p.length;
        if (end <= next_ || p.kind == MapPiece::Own) {      // a map that does not go on is broken
            own_ = true;
            return false;
        }
        next_ = end;
        // A file that was written keeps room in its holes and behind its end, and a copy does not get that.
        if (p.kind == MapPiece::Shared && p.logical < size_) {
            const std::uint64_t length = std::min(end, size_) - p.logical;
            if (p.logical == run_.logical + run_.length && p.physical == run_.physical + run_.length) {
                run_.length += length;      // the same bytes may come in other pieces
            } else {
                close_run();
                run_ = {p.logical, p.physical, length};
            }
        }
        return next_ < size_;
    }

    std::uint64_t next() const { return next_; }        // where the rest of the map begins

    Sharing group(std::uint64_t volume) {
        if (own_) return {};
        close_run();
        return key_ == 0 ? Sharing{} : Sharing{Sharing::group_of(volume, key_, 3), false};
    }

private:
    void close_run() {
        if (run_.length == 0) return;
        for (const std::uint64_t part : {run_.logical, run_.physical, run_.length}) key_ = Sharing::group_of(key_, part, 3);
        run_ = {};
    }

    const std::uint64_t size_;
    std::uint64_t next_ = 0, key_ = 0;
    struct { std::uint64_t logical = 0, physical = 0, length = 0; } run_;
    bool own_ = false;
};

} // namespace wtng
