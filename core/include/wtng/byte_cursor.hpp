// byte_cursor.hpp — bounds-checked little-endian reader for on-disk structures (TDD 00 §8.2).
// All raw filesystem parsing goes through this; it never reads past the end of its span.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <type_traits>

namespace wtng {

class ByteCursor {
public:
    explicit ByteCursor(std::span<const std::byte> b) noexcept : buf_(b) {}

    std::size_t pos() const noexcept { return pos_; }
    std::size_t remaining() const noexcept { return buf_.size() - pos_; }
    void seek(std::size_t p) noexcept { pos_ = (p <= buf_.size()) ? p : buf_.size(); }

    template <class T>
    std::optional<T> read_le() noexcept {
        static_assert(std::is_trivially_copyable_v<T>);
        if (remaining() < sizeof(T)) return std::nullopt;
        T v{};
        std::memcpy(&v, buf_.data() + pos_, sizeof(T));
        pos_ += sizeof(T);
        return v;
    }

    template <class T>
    std::optional<T> peek_le_at(std::size_t off) const noexcept {
        static_assert(std::is_trivially_copyable_v<T>);
        if (off + sizeof(T) > buf_.size()) return std::nullopt;
        T v{};
        std::memcpy(&v, buf_.data() + off, sizeof(T));
        return v;
    }

    std::optional<std::span<const std::byte>> take(std::size_t n) noexcept {
        if (remaining() < n) return std::nullopt;
        auto s = buf_.subspan(pos_, n);
        pos_ += n;
        return s;
    }

private:
    std::span<const std::byte> buf_;
    std::size_t pos_ = 0;
};

// Checked addition for disk-supplied offsets/lengths: nullopt on overflow.
inline std::optional<std::uint64_t> checked_add(std::uint64_t a, std::uint64_t b) noexcept {
    if (a > UINT64_MAX - b) return std::nullopt;
    return a + b;
}

} // namespace wtng
