// column.hpp — the vectors that snapshots consist of. Large blocks come straight from the system and go straight
// back to it: the allocators of macOS and Linux keep freed ones for later, which after a few scans was twice as
// much as the snapshot itself. Windows gives large blocks back anyway.
#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <vector>

namespace wtng {

#if defined(_WIN32)

template <typename T>
using Column = std::vector<T>;

#else

namespace detail {
void* allocate_pages(std::size_t bytes);                    // throws std::bad_alloc
void  free_pages(void* block, std::size_t bytes) noexcept;
}

template <typename T>
struct PageAllocator {
    using value_type = T;
    static constexpr std::size_t kLarge = 1u << 20;

    PageAllocator() = default;
    template <typename U>
    PageAllocator(const PageAllocator<U>&) noexcept {}

    T* allocate(std::size_t n) {
        if (n > std::numeric_limits<std::size_t>::max() / sizeof(T)) throw std::bad_array_new_length();
        const std::size_t bytes = n * sizeof(T);
        return static_cast<T*>(bytes >= kLarge ? detail::allocate_pages(bytes) : ::operator new(bytes));
    }
    void deallocate(T* block, std::size_t n) noexcept {
        if (n * sizeof(T) >= kLarge) detail::free_pages(block, n * sizeof(T));
        else ::operator delete(block);
    }
    template <typename U>
    bool operator==(const PageAllocator<U>&) const noexcept { return true; }
};

template <typename T>
using Column = std::vector<T, PageAllocator<T>>;

#endif

} // namespace wtng
