// Built into the programs of the Qt shell only under ThreadSanitizer on Linux (CMakeLists.txt).
//
// Qt ends its threads with pthread_clockjoin_np (seen with Qt 6.10), and the sanitizer of GCC 15 does not know that call:
// to it the thread is still there. The system gives the name of the thread to the next one that starts, the
// sanitizer finds two threads of one name and stops the program with "CHECK failed: sanitizer_thread_registry.cpp".
// The thread pool of Qt does exactly that when a thread of it has rested for 30 s and the pool is used again, so
// a test run that lasts longer fails without a fault of ours. Here the call is answered with the one that the
// sanitizer does know. A program finds this one before the one of the C library.

#include <pthread.h>
#include <time.h>

extern "C" int pthread_clockjoin_np(pthread_t thread, void** result, clockid_t clock, const struct timespec* until) {
    if (until == nullptr) return pthread_join(thread, result);
    // pthread_timedjoin_np counts by the clock of the wall: the time that is left, from now by that clock.
    constexpr long long kSecond = 1'000'000'000;
    struct timespec now{}, wall{};
    if (clock_gettime(clock, &now) != 0 || clock_gettime(CLOCK_REALTIME, &wall) != 0) return pthread_join(thread, result);
    long long left = (static_cast<long long>(until->tv_sec) - now.tv_sec) * kSecond + (until->tv_nsec - now.tv_nsec);
    if (left < 0) left = 0;
    const long long at = static_cast<long long>(wall.tv_sec) * kSecond + wall.tv_nsec + left;
    const struct timespec deadline{static_cast<time_t>(at / kSecond), static_cast<long>(at % kSecond)};
    return pthread_timedjoin_np(thread, result, &deadline);
}
