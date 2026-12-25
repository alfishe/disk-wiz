// inotify_tracker.cpp — ChangeTracker over inotify. Linux keeps no change journal an
// ordinary user can read, so changes are collected while the process runs: a checkpoint from
// an earlier run is answered with NoCache and the session rescans.
//
// Not seen by inotify: writes through a memory mapping, changes made by another machine on a
// network file system, and writes through a hard link that lies outside the root.
#include "wtng/change_tracker.hpp"
#include "platform/linux/inotify_watcher.hpp"
#include "scan/open_files.hpp"

#include <map>

namespace wtng {
namespace {

namespace fs = std::filesystem;
using inotify_detail::Watcher;
using inotify_detail::watch_budget;
constexpr std::size_t kMaxRoots = 4;

class InotifyTracker final : public ChangeTracker {
public:
    std::string checkpoint(const fs::path& root) override {
        std::lock_guard<std::mutex> lock(mu_);
        auto it = watchers_.find(root);
        if (it != watchers_.end() && !it->second->ok()) {
            watchers_.erase(it);
            it = watchers_.end();
        }
        if (it == watchers_.end()) {
            // A tree that did not fit is not walked again until the limit is raised: finding
            // that out costs about as much as scanning it.
            if (const auto big = too_big_.find(root); big != too_big_.end() && watch_budget() <= big->second) {
                return {};
            }
            auto watcher = std::make_shared<Watcher>(root, ++ids_);
            if (!watcher->ok()) {
                if (watcher->over_budget()) too_big_[root] = watcher->budget();
                return {};
            }
            too_big_.erase(root);
            if (watchers_.size() >= kMaxRoots) {
                // The one started longest ago: its tree is the least likely to be asked about.
                auto oldest = watchers_.begin();
                for (auto w = watchers_.begin(); w != watchers_.end(); ++w) {
                    if (w->second->id() < oldest->second->id()) oldest = w;
                }
                watchers_.erase(oldest);
            }
            it = watchers_.emplace(root, std::move(watcher)).first;
        }
        return it->second->checkpoint();
    }

    ScanError changes(const fs::path& root, const std::string& checkpoint, DeltaBatchSink& sink,
                      std::stop_token cancel) override {
        std::shared_ptr<Watcher> watcher;
        {
            std::lock_guard<std::mutex> lock(mu_);
            const auto it = watchers_.find(root);
            if (it != watchers_.end()) watcher = it->second;
        }
        std::vector<std::string> paths;
        if (!watcher || !watcher->changes(checkpoint, paths)) return ScanError::NoCache;
        for (std::string& path : paths) {
            if (cancel.stop_requested()) return ScanError::Cancelled;
            DeltaEvent ev;
            ev.action = DeltaAction::Modified;
            ev.path = std::move(path);
            sink.emit_delta(ev);
        }
        return ScanError::Ok;
    }

private:
    std::mutex mu_;
    std::map<fs::path, std::shared_ptr<Watcher>> watchers_;
    std::map<fs::path, std::size_t> too_big_;   // root -> the budget it did not fit
    std::uint64_t ids_ = 0;
};

} // namespace

std::vector<std::string> files_being_written(const std::filesystem::path&, std::stop_token) { return {}; }

ChangeTracker* platform_change_tracker() {
    static InotifyTracker tracker;
    return &tracker;
}

} // namespace wtng
