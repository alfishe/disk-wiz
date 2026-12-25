// parallel_for.hpp — the fork/join the walkers and the file search share.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

namespace wtng::detail {

// Runs work(i) for every i below `count` on up to `threads` threads and rethrows the first
// exception. A thread is only started for every `items_per_thread` items: a small tree has many
// small levels, and starting threads can cost far more than listing a handful of directories.
template <typename Work>
void parallel_for(std::size_t count, unsigned threads, Work work, std::size_t items_per_thread = 8) {
    const std::size_t workers = std::min<std::size_t>(threads, count / items_per_thread);
    if (workers < 2) {
        for (std::size_t i = 0; i < count; ++i) work(i);
        return;
    }
    std::atomic<std::size_t> next{0};
    std::exception_ptr failure;
    std::mutex failure_mutex;
    const auto run = [&] {
        try {
            for (std::size_t i = next++; i < count; i = next++) work(i);
        } catch (...) {
            std::lock_guard<std::mutex> lock(failure_mutex);
            if (!failure) failure = std::current_exception();
        }
    };
    {
        std::vector<std::jthread> pool;
        for (std::size_t t = 1; t < workers; ++t) pool.emplace_back(run);
        run();
    }
    if (failure) std::rethrow_exception(failure);
}

} // namespace wtng::detail
