// bridge.hpp — carries JSON-RPC lines to the server and its answers back (doc 18 §2.1).
#pragma once

#include "http_client.hpp"

#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace wtng::bridge {

struct Options {
    std::optional<Endpoint> fixed;           // --url: use this server and never start one
    std::filesystem::path state_dir;         // where server.json is
    std::filesystem::path program;           // what to start; empty: nothing to start
    std::chrono::seconds start_limit{20};
    int answer_limit_seconds = 600;
    std::size_t max_in_flight = 32;
};

class Bridge {
public:
    // `write` gets one line without its end; calls do not overlap.
    Bridge(Options options, std::function<void(const std::string&)> write);

    // Every line is one message with a thread of its own, so that a long call holds back no
    // other. Returns at the end of the input, when all calls have been answered.
    void run(std::istream& in);

    void forward(const std::string& line);

private:
    struct Problem { std::string kind, message, url; };

    std::optional<Endpoint> server(bool renew, Problem& problem);
    std::optional<Endpoint> running() const;
    void write(const std::string& text);
    void fail(const std::string& line, const Problem& problem);

    const Options options_;
    const std::function<void(const std::string&)> write_;
    std::mutex write_mu_;
    std::mutex server_mu_;                   // one thread looks for the server or starts it
    std::optional<Endpoint> known_;
    // Shared with the threads: the last one lets run() return and may still hold the lock.
    struct Count {
        std::mutex mu;
        std::condition_variable less;
        std::size_t calls = 0;
    };
};

} // namespace wtng::bridge
