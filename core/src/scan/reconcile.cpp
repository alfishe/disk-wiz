// reconcile.cpp — see reconcile.hpp.
#include "wtng/reconcile.hpp"
#include "wtng/fs_entry.hpp"
#include "scan/parallel_for.hpp"

#include <algorithm>
#include <chrono>
#include <map>
#include <unordered_map>
#include <unordered_set>

namespace wtng {

namespace fs = std::filesystem;

namespace {

class Reconciler {
public:
    Reconciler(const FileStoreEpoch& epoch, const fs::path& root) : ep_(epoch), root_(root) {
        FsEntry top;
        if (stat_entry(root_, top)) device_ = top.device;
    }

    // Queue the directory that lists `path`, climbing until one exists both on disk and in
    // the epoch and is reachable by a scan.
    void add_hint(const fs::path& path) {
        const fs::path rel = path.lexically_relative(root_);
        if (rel.empty() || *rel.begin() == "..") return;
        std::vector<std::string> parts;
        for (const auto& part : rel) {
            if (part != "." && !part.empty()) parts.push_back(to_utf8(part));
        }

        fs::path dir = root_;
        std::string known = std::string(ep_.name(ep_.root()));
        std::size_t depth = 0;
        for (; depth + 1 < parts.size(); ++depth) {
            const fs::path next = dir / utf8_path(parts[depth]);
            const std::string next_known = join(known, parts[depth]);
            if (!reachable(next, next_known)) break;
            dir = next;
            known = next_known;
        }
        dirs_.try_emplace({to_utf8(dir), known}, false);

        // The hinted path may itself be a directory. It may then be a different one under the
        // same name (renamed into place), so everything below it has to be compared.
        if (parts.size() == depth + 1) {
            const std::string self = join(known, parts[depth]);
            const fs::path place = dir / utf8_path(parts[depth]);
            if (reachable(place, self)) dirs_[{to_utf8(place), self}] = true;
        }
    }

    // In the names that this class gives them.
    void add_open(const fs::path& path) {
        std::string known(ep_.name(ep_.root()));
        for (const auto& part : path.lexically_relative(root_)) known = join(known, to_utf8(part));
        open_.insert(std::move(known));
    }

    std::vector<DeltaEvent> run(const Told& told) {
        // std::map orders by disk path, so a parent is compared before its children.
        const std::size_t step = std::max<std::size_t>(dirs_.size() / 200, 1);
        std::size_t done = 0;
        for (const auto& [dir, deep] : dirs_) {
            if (told && done % step == 0) told(done, dirs_.size());
            compare(utf8_path(dir.first), dir.second, deep);
            ++done;
        }
        if (told && done > 0) told(done, done);
        read_partners();
        return std::move(out_);
    }

private:
    // Whether a scan goes into this directory, and the epoch has it. The disk is asked once for each: hundreds of thousands of
    // changes lie in a few thousand folders, and asking for every folder above every change took nine tenths of a catch-up.
    bool reachable(const fs::path& place, const std::string& known) {
        if (const auto it = reachable_.find(known); it != reachable_.end()) return it->second;
        const NodeId node = ep_.find_by_path(known);
        if (node == kInvalidNode || !ep_.is_dir(node)) return false;
        FsEntry e;
        const bool yes = stat_entry(place, e) && should_descend(e, device_);
        reachable_.emplace(known, yes);
        return yes;
    }

    static std::string join(const std::string& dir, const std::string& leaf) {
        std::string s = dir;
        if (!s.empty() && s.back() != '/' && s.back() != '\\') s.push_back('/');
        return s + leaf;
    }

    // As the epoch has the times: a file that was only moved is not new. For every entry that goes into an event.
    void settle(FsEntry& e) const {
        if (e.device == device_) e.added = ep_.arrivals().settle(e.inode, e.created, e.added);
    }

    DeltaEvent event(DeltaAction action, std::string path, const FsEntry* e) const {
        DeltaEvent d;
        d.action = action;
        d.path = std::move(path);
        if (e) {
            d.logical = e->logical;
            d.allocated = e->allocated;
            d.mtime_unix = e->mtime_unix;
            d.added = e->added;
            d.flags = e->flags;
            d.sharing = e->sharing;
            if (e->device == device_ && e->created != 0) d.number = e->inode;
        }
        return d;
    }

    void compare(const fs::path& dir, const std::string& known, bool deep) {
        const NodeId node = ep_.find_by_path(known);
        if (node == kInvalidNode || !ep_.is_dir(node)) return;
        if (!compared_.insert(known).second) return;   // already covered from above
        std::vector<FsEntry> entries;
        // A partial listing must not be read as "the other entries were deleted".
        const bool complete = list_dir(dir, entries);
        const bool unreadable = !complete && exists(dir);
        FsEntry self;
        if (unreadable != has(ep_.flags(node), NodeFlags::AccessDenied) && stat_entry(dir, self)) {
            settle(self);
            if (unreadable) self.flags |= NodeFlags::AccessDenied;
            out_.push_back(event(DeltaAction::Modified, known, &self));
        }

        std::unordered_map<std::string_view, NodeId> old;
        for (NodeId kid : ep_.children(node)) old.emplace(ep_.name(kid), kid);

        for (FsEntry& e : entries) {
            settle(e);
            const std::string path = join(known, e.name);
            if (FsEntry asked; open_.contains(path) && stat_entry(e.path, asked) && !has(asked.flags, NodeFlags::Directory)) {
                e.logical = asked.logical;
                e.allocated = asked.allocated;
                e.mtime_unix = asked.mtime_unix;
            }
            const auto it = old.find(e.name);
            const bool is_dir = has(e.flags, NodeFlags::Directory);
            if (it == old.end() || ep_.is_dir(it->second) != is_dir) {
                out_.push_back(event(DeltaAction::Added, path, &e));
                if (should_descend(e, device_)) add_subtree(e.path, path, out_.size() - 1);
            } else {
                const NodeId k = it->second;
                // Whether it can be read is found out by listing it, not here.
                FsEntry now = e;
                now.flags |= ep_.flags(k) & NodeFlags::AccessDenied;
                if (ep_.logical(k) != e.logical || ep_.full_allocated(k) != e.allocated || shares_otherwise(k, e.sharing) ||
                    reported(ep_.flags(k)) != now.flags || ep_.added(k) != e.added ||
                    (!is_dir && ep_.mtime(k) != e.mtime_unix)) {
                    out_.push_back(event(DeltaAction::Modified, path, &now));
                }
                if (deep && is_dir && should_descend(e, device_)) compare(e.path, path, true);
            }
            if (it != old.end()) old.erase(it);
        }
        if (unreadable) return;
        for (const auto& [name, _] : old) {
            out_.push_back(event(DeltaAction::Deleted, join(known, std::string(name)), nullptr));
        }
    }

    bool shares_otherwise(NodeId k, const Sharing& now) const {
        const SharedFile* was = ep_.shared(k);
        if (was) return was->group != now.group;
        return now.group != 0 && !now.guessed;   // that it might share is no news
    }

    // What happens to one of the files that share their bytes is reported under its name only: that
    // the others got a new size, or that a file which shared nothing now has a second name or a clone.
    // Read again those that were known to share, and look for new ones among the files of that size.
    void read_partners() {
        struct Newcomer { std::uint64_t group, logical, allocated; };
        std::unordered_set<std::uint64_t> known, touched;
        for (const SharedFile& f : ep_.shared_files()) known.insert(f.group);
        std::vector<Newcomer> alone;
        std::unordered_set<std::string> reported_paths;
        for (const DeltaEvent& d : out_) {
            reported_paths.insert(d.path);
            if (d.action == DeltaAction::Deleted || d.sharing.group == 0) continue;
            if (!known.contains(d.sharing.group)) {
                if (d.allocated == 0) continue;
                if (d.sharing.guessed) {   // asking about these few costs less than looking for a partner
                    std::error_code ec;
                    if (const auto names = fs::hard_link_count(on_disk(d.path), ec); ec || names < 2) continue;
                }
                alone.push_back({d.sharing.group, d.logical, d.allocated});
            }
            touched.insert(d.sharing.group);
        }
        if (touched.empty()) return;

        std::vector<NodeId> candidates;
        for (const SharedFile& f : ep_.shared_files()) {
            if (touched.contains(f.group)) candidates.push_back(NodeId{f.node});
        }
        if (!alone.empty()) {
            const auto by_size = [](const Newcomer& a, const Newcomer& b) {
                return a.allocated != b.allocated ? a.allocated < b.allocated : a.logical < b.logical;
            };
            std::sort(alone.begin(), alone.end(), by_size);
            for (std::uint32_t i = 0; i < ep_.node_count(); ++i) {
                const NodeId n{i};
                const Newcomer size{0, ep_.logical(n), ep_.allocated(n)};
                if (size.allocated > 0 && !ep_.is_dir(n) && std::binary_search(alone.begin(), alone.end(), size, by_size)) {
                    candidates.push_back(n);
                }
            }
        }
        // The largest first, for not all may get their turn: each may cost reading a directory.
        constexpr std::size_t kMostListings = 1000;
        std::stable_sort(candidates.begin(), candidates.end(), [&](NodeId a, NodeId b) {
            return ep_.full_allocated(a) > ep_.full_allocated(b);
        });
        std::unordered_map<std::uint32_t, std::unordered_map<std::string, FsEntry>> listed;   // by directory
        for (const NodeId node : candidates) {
            const NodeId dir = ep_.parent(node);
            const std::string path = ep_.path_of(node);
            if (!reported_paths.insert(path).second) continue;
            auto it = listed.find(raw(dir));
            if (it == listed.end()) {
                if (listed.size() == kMostListings) break;
                it = listed.try_emplace(raw(dir)).first;
                std::vector<FsEntry> entries;
                (void)list_dir(on_disk(ep_.path_of(dir)), entries);
                for (FsEntry& e : entries) settle(e);
                for (FsEntry& e : entries) it->second.emplace(e.name, std::move(e));
            }
            const auto now = it->second.find(std::string(ep_.name(node)));
            if (now != it->second.end() && touched.contains(now->second.sharing.group)) {
                out_.push_back(event(DeltaAction::Modified, path, &now->second));
            }
        }
    }

    // The place of an epoch path.
    fs::path on_disk(std::string_view path) const {
        path.remove_prefix(std::min(path.size(), ep_.name(ep_.root()).size()));
        while (!path.empty() && (path.front() == '/' || path.front() == '\\')) path.remove_prefix(1);
        return path.empty() ? root_ : root_ / utf8_path(path);
    }

    static bool exists(const fs::path& p) {
        std::error_code ec;
        return fs::exists(p, ec);
    }

    // A directory that is new to the epoch: its contents produced no events of their own.
    // `event_at` is the one that adds it.
    void add_subtree(const fs::path& dir, const std::string& known, std::size_t event_at) {
        std::vector<FsEntry> entries;
        if (!list_dir(dir, entries) && exists(dir)) out_[event_at].flags |= NodeFlags::AccessDenied;
        for (FsEntry& e : entries) {
            settle(e);
            const std::string path = join(known, e.name);
            out_.push_back(event(DeltaAction::Added, path, &e));
            if (should_descend(e, device_) &&
                (e.inode == 0 || visited_.insert(std::to_string(e.device) + ':' +
                                                 std::to_string(e.inode)).second)) {
                add_subtree(e.path, path, out_.size() - 1);
            }
        }
    }

    const FileStoreEpoch& ep_;
    fs::path root_;
    std::uint64_t device_ = 0;
    std::map<std::pair<std::string, std::string>, bool> dirs_;   // {disk path, epoch path} -> deep
    std::unordered_map<std::string, bool> reachable_;            // by epoch path
    std::unordered_set<std::string> open_, compared_;
    std::unordered_set<std::string> visited_;
    std::vector<DeltaEvent> out_;
};

} // namespace

std::vector<DeltaEvent> reconcile_paths(const FileStoreEpoch& epoch, const fs::path& root,
                                        std::span<const std::string> changed, std::span<const std::string> open,
                                        const Told& told) {
    if (epoch.node_count() == 0) return {};
    Reconciler r(epoch, root);
    for (const std::string& path : open) r.add_open(utf8_path(path));
    for (const std::string& path : changed) r.add_hint(utf8_path(path));
    return r.run(told);
}

namespace {

// The nodes of `paths` that are files.
void find_nodes(const FileStoreEpoch& epoch, const fs::path& root, std::span<const std::string> paths, std::vector<NodeId>& out) {
    std::string start = to_utf8(root);
    if (!start.empty() && start.back() != '/' && start.back() != '\\') start += static_cast<char>(fs::path::preferred_separator);
    for (const std::string& path : paths) {
        if (!path.starts_with(start)) continue;
        std::string known(epoch.name(epoch.root()));
        if (known.empty() || (known.back() != '/' && known.back() != '\\')) known += '/';
        const NodeId n = epoch.find_by_path(known.append(path, start.size()));
        if (n != kInvalidNode && !epoch.is_dir(n) && !has(epoch.flags(n), NodeFlags::Symlink)) out.push_back(n);
    }
}

std::vector<std::string> those_that_changed(const FileStoreEpoch&, const fs::path& root, std::vector<NodeId> ask, std::stop_token);

} // namespace

std::vector<std::string> changed_among(const FileStoreEpoch& epoch, const fs::path& root, std::span<const std::string> known_open,
                                       std::stop_token cancel) {
    std::vector<NodeId> ask;
    if (epoch.node_count() > 0) find_nodes(epoch, root, known_open, ask);
    return those_that_changed(epoch, root, std::move(ask), cancel);
}

std::vector<std::string> grown_files(const FileStoreEpoch& epoch, const fs::path& root, std::span<const std::string> known_open,
                                     std::stop_token cancel) {
    constexpr std::int64_t kRecent = 3600;
    constexpr std::uint64_t kLarge = 16 << 20;
    constexpr std::size_t kMost = 50'000;    // a second or two; after unpacking something huge there may be more
    std::vector<NodeId> ask;
    for (std::uint32_t i = 0; i < epoch.node_count(); ++i) {
        const NodeId n{i};
        const NodeFlags flags = epoch.flags(n);
        if (has(flags, NodeFlags::Directory) || has(flags, NodeFlags::Symlink) || has(flags, NodeFlags::Placeholder)) continue;
        if (epoch.logical(n) >= kLarge || epoch.mtime(n) >= epoch.taken() - kRecent) ask.push_back(n);
    }
    if (ask.size() > kMost) {
        // The large ones are few, and the disk of a virtual machine must not lose its place to 50000 small new files.
        const auto first = [&](NodeId a, NodeId b) {
            const bool large = epoch.logical(a) >= kLarge;
            return large != (epoch.logical(b) >= kLarge) ? large : epoch.mtime(a) > epoch.mtime(b);
        };
        std::nth_element(ask.begin(), ask.begin() + kMost, ask.end(), first);
        ask.resize(kMost);
    }
    if (epoch.node_count() > 0) find_nodes(epoch, root, known_open, ask);
    std::sort(ask.begin(), ask.end());
    ask.erase(std::unique(ask.begin(), ask.end()), ask.end());
    return those_that_changed(epoch, root, std::move(ask), cancel);
}

namespace {

fs::path place_of(const FileStoreEpoch& epoch, const fs::path& root, NodeId node) {
    const std::string known = epoch.path_of(node);
    std::string_view below = std::string_view(known).substr(std::min(known.size(), epoch.name(epoch.root()).size()));
    while (!below.empty() && (below.front() == '/' || below.front() == '\\')) below.remove_prefix(1);
    return below.empty() ? root : root / utf8_path(below);
}

std::vector<std::string> those_that_changed(const FileStoreEpoch& epoch, const fs::path& root, std::vector<NodeId> ask, std::stop_token cancel) {
    if (ask.empty()) return {};
    std::vector<std::string> changed(ask.size());
    const unsigned threads = std::clamp(std::thread::hardware_concurrency(), 1u, 8u);
    detail::parallel_for(ask.size(), threads, [&](std::size_t i) {
        if (cancel.stop_requested()) return;
        const fs::path path = place_of(epoch, root, ask[i]);
        FsEntry now;
        // One that is gone is told of by the history.
        if (stat_entry(path, now) && (now.logical != epoch.logical(ask[i]) || now.mtime_unix != epoch.mtime(ask[i]))) {
            changed[i] = to_utf8(path);
        }
    }, 256);
    std::erase(changed, std::string{});
    return changed;
}

} // namespace

std::vector<std::string> readable_again(const FileStoreEpoch& epoch, const fs::path& root, std::stop_token cancel) {
    std::vector<NodeId> closed;
    for (std::uint32_t i = 0; i < epoch.node_count(); ++i) {
        const NodeId n{i};
        if (epoch.is_dir(n) && has(epoch.flags(n), NodeFlags::AccessDenied)) closed.push_back(n);
    }
    if (closed.empty()) return {};
    const auto first = static_cast<std::size_t>(std::max<std::int64_t>(epoch.taken(), 0)) % closed.size();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    std::vector<std::string> open(closed.size());
    // Few threads: what refuses may do so because it is asked too much.
    detail::parallel_for(closed.size(), std::clamp(std::thread::hardware_concurrency(), 1u, 4u), [&](std::size_t i) {
        if (cancel.stop_requested() || std::chrono::steady_clock::now() > deadline) return;
        const fs::path path = place_of(epoch, root, closed[(i + first) % closed.size()]);
        std::vector<FsEntry> entries;
        if (list_dir(path, entries)) open[i] = to_utf8(path);
    }, 1);
    std::erase(open, std::string{});
    return open;
}

} // namespace wtng
