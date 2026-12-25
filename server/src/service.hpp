// service.hpp — the snapshots the server holds, the jobs that make them, and the questions
// that can be asked about them. Thread-safe; knows nothing about HTTP.
#pragma once

#include "registry.hpp"

#include "wtng/volumes.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>

namespace wtng::server {

// How old, in seconds, a snapshot may be to answer a question about a period of so many seconds: a hundredth of the
// period, an hour at most. And at least ten times what the scan or refresh behind it took (`cost_ms`), between five
// seconds and a minute, so that a system where bringing it up to date means reading the disk again does little else;
// a minute if that is not known (below 0). The newest part of a period is the one that is asked about: with a tenth,
// "what appeared in the last ten minutes" was answered from the state of a minute ago, without what had just appeared.
std::int64_t fresh_enough(std::int64_t period, std::int64_t cost_ms);

class Service {
public:
    // Called from job threads with {event, job}: "progress", "finished".
    using EventSink = std::function<void(const json& event)>;

    // The mount points of other disks; the default asks the system.
    using MountPoints = std::function<std::vector<std::string>()>;

    // The drives that listVolumes tells; the default asks the system (wtng/volumes.hpp).
    using Drives = std::function<std::vector<Volume>()>;

    // `history` is the directory for the sizes of earlier days; without one none are kept.
    explicit Service(EventSink on_event = {}, MountPoints mounts = {}, const std::filesystem::path& history = {}, Drives drives = {});
    ~Service();                      // cancels the jobs and waits for them
    Service(const Service&) = delete;
    Service& operator=(const Service&) = delete;

    void register_operations(Registry& registry);

    bool busy() const;               // a scan or refresh is running
    std::size_t labelled() const;    // how often it worked out what every file of a snapshot is: once for an epoch
    void shut_down();                // cancels jobs, releases waiting requests, refuses new jobs

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace wtng::server
