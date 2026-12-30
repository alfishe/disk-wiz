// arrivals.hpp — when a file came to the disk, where the system tells only when it came into its folder.
//
// macOS keeps the time at which an entry was put into its folder ("added"), and that is what tells of an unpacked
// or copied file that it is new: its creation time goes back with an old mtime. But moving a file to another folder
// sets the added time as well, so a model of last month that was put in order today looked like 60 GB of new data.
//
// The number of the file decides. APFS and HFS+ give them out in rising order, a moved file keeps its number and a
// copy gets a new one. So a file was made no later than any file with a higher number came. Of 3.7 million files of
// two folders none contradicted that; a film made at 19:56 and moved at 23:04 is told to be of 20:03 at the latest.
//
// Not every added time can be a witness: the files inside a cloned folder keep theirs, older than the clone. Left
// out are therefore files that may share blocks, empty files and folders, and whoever claims to have come before
// files with lower numbers were made. And no single one is believed, only the fourth of a kind.
#pragma once

#include "wtng/types.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace wtng {

class Arrivals {
public:
    // Every file with this number or a lower one was made at `before` or earlier. Saved as it is in memory.
    struct Point {
        std::uint64_t number = 0;
        std::uint64_t before = 0;      // Unix seconds
        bool operator==(const Point&) const = default;
    };
    struct Seen {
        std::uint64_t number = 0;      // of the file
        std::uint32_t created = 0;     // 0 of either: not known
        std::uint32_t added = 0;
        bool witness = false;          // whether its added time may speak for others
    };

    Arrivals() = default;
    explicit Arrivals(std::vector<Point> points) : points_(std::move(points)) {}

    // `at(i)` gives the i-th of `count` files, in any order; it is asked twice for each. Creation times after `now`
    // say nothing.
    template <typename At>
    static Arrivals of(std::size_t count, At at, std::int64_t now) {
        Builder b;
        for (std::size_t i = 0; i < count; ++i) b.range(at(i));
        if (!b.begin()) return {};
        for (std::size_t i = 0; i < count; ++i) b.created(at(i), now);
        b.settle_created();
        for (std::size_t i = 0; i < count; ++i) b.witness(at(i));
        return Arrivals(b.finish());
    }

    // The added time of a file, taken back to when it was made if it was only moved since. Never before its creation
    // time, never later than `added`; `added` itself where nothing is known.
    std::uint32_t settle(std::uint64_t number, std::uint32_t created, std::uint32_t added) const noexcept;

    // An update at `when` saw a file of this number: whatever was made after the scan and is moved later has a bound too.
    void note(std::uint64_t number, std::int64_t when);

    const std::vector<Point>& points() const noexcept { return points_; }
    // Both rise from point to point, as everything here relies on.
    static bool valid(std::span<const Point> points) noexcept;

    // Numbers from here on are of the sealed system volume that / shows together with the data; they follow no order.
    static constexpr std::uint64_t kNumbersEnd = std::uint64_t{1} << 48;

private:
    class Builder {
    public:
        void range(const Seen&) noexcept;
        bool begin();
        void created(const Seen&, std::int64_t now) noexcept;
        void settle_created() noexcept;
        void witness(const Seen&) noexcept;
        std::vector<Point> finish() const;

    private:
        static constexpr std::size_t kRanges = 16384;
        static constexpr std::size_t kAgree = 4;
        struct Range {
            std::uint32_t made[kAgree] = {};        // the latest creation times in it
            std::uint32_t not_before = 0;           // files here were made no earlier than this
            std::uint32_t came_count = 0;
            Point came[kAgree] = {};                // the earliest witnesses in it
        };
        static bool usable(const Seen& f) noexcept { return f.number != 0 && f.number < kNumbersEnd && f.created != 0 && f.added != 0; }
        static void keep_earliest(Point (&list)[kAgree], std::uint32_t& count, const Point& p) noexcept;
        Range& range_of(std::uint64_t number) noexcept { return ranges_[static_cast<std::size_t>((number - lowest_) / width_)]; }

        std::uint64_t lowest_ = kNumbersEnd, highest_ = 0, width_ = 1;
        std::vector<Range> ranges_;
    };

    std::vector<Point> points_;
};

} // namespace wtng
