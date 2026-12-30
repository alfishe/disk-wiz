// cleanup.cpp — see cleanup.hpp. One walk from the root down, which skips every folder smaller than what is asked for.
#include "wtng/cleanup.hpp"

#include "wtng/ascii.hpp"

#include <algorithm>
#include <map>
#include <string>

namespace wtng {

namespace {

constexpr std::int64_t kDay = 86400, kOldTemporary = kDay, kOldConversation = 30 * kDay;
constexpr std::uint64_t kDataLeast = 1 << 20;   // a smaller database is that of the cache itself
constexpr std::uint64_t kCopiesLeast = 20;

// Ends of paths, in lower case with '/'. One that begins with '/' is the whole path, without a drive letter.
constexpr std::string_view kRemade[] = {
    ".npm/_cacache", "npm-cache/_cacache", "caches/yarn", ".cache/yarn", "caches/pip", ".cache/pip", "pip/cache", ".cache/uv", "uv/cache", "caches/uv",
    "caches/homebrew", ".ccache", ".cache/ccache", "caches/ccache", "appdata/local/ccache", "caches/go-build", ".cache/go-build", "local/go-build",
    ".cargo/registry/cache", ".gradle/caches", "caches/cocoapods", "caches/org.swift.swiftpm", "xcode/deriveddata", "xcode/ios devicesupport",
    "caches/node-gyp", ".cache/node-gyp", "/var/cache/apt/archives", "/var/cache/dnf", "/var/cache/pacman/pkg", "/windows/softwaredistribution/download",
    ".wtng_cache", "wtng_cache",        // the scans of this program
};
constexpr std::string_view kConversations[] = {".claude/projects", ".codex/sessions"};
constexpr std::string_view kTemporary[] = {"/tmp", "/private/tmp", "/var/tmp", "/private/var/tmp", "/temp", "/windows/temp", "appdata/local/temp"};
constexpr std::string_view kLogs[] = {"library/logs", "/var/log", "/private/var/log"};
// Every folder in them belongs to another program, so each is told on its own.
constexpr std::string_view kShelves[] = {"library/caches", ".cache", "/var/cache", "/private/var/folders", "appdata/local/cache",
                                          "/var/cache/apt", "/windows/softwaredistribution", "npm-cache"};     // more than what is made anew

bool is_at(std::string_view path, std::string_view place) {
    if (place.front() == '/') return path == place || (path.size() == place.size() + 2 && path[1] == ':' && path.ends_with(place));
    return path.ends_with(place) && (path.size() == place.size() || path[path.size() - place.size() - 1] == '/');
}
template <std::size_t N>
bool is_one_of(std::string_view path, const std::string_view (&places)[N]) {
    return std::any_of(std::begin(places), std::end(places), [&](std::string_view p) { return is_at(path, p); });
}
// /private/var/folders/xx/yyyy/T
bool is_mac_temporary(std::string_view path) {
    return path.ends_with("/t") && path.starts_with("/private/var/folders/") && std::count(path.begin(), path.end(), '/') == 6;
}

std::string lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](char c) { return ascii_lower(c); });
    return out;
}

std::string_view ending(std::string_view name) {
    const auto dot = name.rfind('.');
    return dot == std::string_view::npos || dot == 0 ? std::string_view() : name.substr(dot + 1);
}

class Walk {
public:
    Walk(const FileStoreEpoch& ep, const Labels& labels, std::int64_t now, std::uint64_t least) : ep_(ep), labels_(labels), now_(now), least_(least) {}

    std::vector<CleanupPlace> run() {
        std::string at = lower(ep_.location().empty() ? ep_.path_of(ep_.root()) : ep_.location());
        if (at.size() > 1 && at[1] == ':') std::replace(at.begin(), at.end(), '\\', '/');
        while (at.ends_with('/')) at.pop_back();
        // Folders to visit, not calls: a tree may be deeper than the stack.
        std::vector<std::pair<NodeId, std::string>> todo{{ep_.root(), at}};
        while (!todo.empty()) {
            const auto [dir, path] = std::move(todo.back());
            todo.pop_back();
            if (visit(dir, path)) continue;
            for (const NodeId kid : ep_.children(dir)) {
                if (ep_.is_dir(kid) && ep_.subtree_allocated(kid) >= least_) todo.emplace_back(kid, path + '/' + lower(ep_.name(kid)));
            }
        }
        std::sort(out_.begin(), out_.end(), [](const CleanupPlace& a, const CleanupPlace& b) {
            return a.bytes != b.bytes ? a.bytes > b.bytes : raw(a.node) < raw(b.node);
        });
        return std::move(out_);
    }

private:
    // True if nothing below it is to be looked at any more.
    bool visit(NodeId dir, const std::string& path) {
        const Label& label = labels_[raw(dir)];
        if (label.category == Category::Trash) return take(Cleanup::Trash, dir, true);
        if (is_one_of(path, kRemade) || (path.ends_with("/ccache") && is_store_of_ccache(dir))) return take(Cleanup::Remade, dir, true);
        if (is_one_of(path, kConversations)) return take_old(Cleanup::Conversations, dir, kOldConversation, false);
        if (is_one_of(path, kTemporary) || is_mac_temporary(path)) return take_old(Cleanup::Temporary, dir, kOldTemporary, true);
        if (is_one_of(path, kLogs)) return take(Cleanup::Logs, dir, false);
        if (is_pile(dir, path)) return take(Cleanup::Copies, dir, false);
        // Below /private/var/folders/xx/yyyy/C are the programs; above that nothing is one place.
        const bool shelf = is_one_of(path, kShelves) || (path.starts_with("/private/var/folders/") && std::count(path.begin(), path.end(), '/') <= 6);
        if (shelf || dir == ep_.root()) return false;
        if (label.category == Category::Cache && label.has(Label::kPlace)) return take(Cleanup::Cache, dir, false);
        if (path.ends_with("cache") || path.ends_with("/caches")) return take(Cleanup::CalledCache, dir, false);
        return false;
    }

    bool take(Cleanup what, NodeId dir, bool safe) {
        CleanupPlace p{what, dir, ep_.subtree_allocated(dir), ep_.subtree_files(dir), true, safe, false};
        if (!safe) each_file(dir, [&](NodeId file) { p.has_data = p.has_data || is_data(file); });
        out_.push_back(p);
        return true;
    }

    // Of the files below `dir` only those that nobody wrote to for a while. `apart`: a large one is an entry of its own.
    bool take_old(Cleanup what, NodeId dir, std::int64_t age, bool apart) {
        CleanupPlace rest{what, dir, 0, 0, true, false, false};
        each_file(dir, [&](NodeId file) {
            const std::uint64_t bytes = ep_.allocated(file);
            if (std::max<std::int64_t>(ep_.mtime(file), ep_.added(file)) > now_ - age) {
                rest.whole = false;
            } else if (apart && bytes >= least_) {
                rest.whole = false;
                out_.push_back({what, file, bytes, 1, true, false, is_data(file)});
            } else {
                rest.bytes += bytes;
                ++rest.files;
                rest.has_data = rest.has_data || is_data(file);
            }
        });
        if (rest.bytes >= least_) out_.push_back(rest);
        return true;
    }

    // Wherever a project keeps it. The name alone could be that of its source code: the store has a folder for each hex digit,
    // of which a new one may lack a few.
    bool is_store_of_ccache(NodeId dir) const {
        const auto kids = ep_.children(dir);
        return std::count_if(kids.begin(), kids.end(), [&](NodeId kid) {
            const std::string_view name = ep_.name(kid);
            return ep_.is_dir(kid) && name.size() == 1 && std::string_view("0123456789abcdef").find(name[0]) != std::string_view::npos;
        }) >= 12;
    }

    // A folder of backups with many files of one ending directly in it.
    bool is_pile(NodeId dir, std::string_view path) const {
        const std::string_view name = path.substr(path.rfind('/') + 1);
        if (name.find("backup") == std::string_view::npos) return false;
        std::map<std::string, std::uint64_t> endings;
        std::uint64_t files = 0, most = 0, bytes = 0;
        for (const NodeId kid : ep_.children(dir)) {
            if (ep_.is_dir(kid)) continue;
            ++files;
            bytes += ep_.allocated(kid);
            most = std::max(most, ++endings[lower(ending(ep_.name(kid)))]);
        }
        return files >= kCopiesLeast && most * 10 >= files * 9 && bytes * 2 >= ep_.subtree_allocated(dir);
    }

    bool is_data(NodeId file) const {
        if (ep_.full_allocated(file) < kDataLeast) return false;
        const std::string name = lower(ep_.name(file));
        if (name.starts_with("cache")) return false;        // Cache.db: how macOS keeps what was loaded from the net
        const std::string_view end = ending(name);
        return end == "db" || end == "sqlite" || end == "sqlite3" || end == "vscdb" || end == "jsonl";
    }

    template <typename F>
    void each_file(NodeId top, F use) const {
        std::vector<NodeId> todo{top};
        while (!todo.empty()) {
            const NodeId n = todo.back();
            todo.pop_back();
            for (const NodeId kid : ep_.children(n)) {
                if (ep_.is_dir(kid)) todo.push_back(kid);
                else use(kid);
            }
        }
    }

    const FileStoreEpoch& ep_;
    const Labels& labels_;
    const std::int64_t now_;
    const std::uint64_t least_;
    std::vector<CleanupPlace> out_;
};

} // namespace

std::string_view id_of(Cleanup what) {
    switch (what) {
        case Cleanup::Trash:         return "trash";
        case Cleanup::Remade:        return "remade";
        case Cleanup::Cache:         return "cache";
        case Cleanup::CalledCache:   return "called_cache";
        case Cleanup::Temporary:     return "temporary";
        case Cleanup::Logs:          return "logs";
        case Cleanup::Conversations: return "conversations";
        case Cleanup::Copies:        return "copies";
    }
    return "";
}

std::string_view reason_of(const CleanupPlace& p) {
    switch (p.what) {
        case Cleanup::Trash:         return "deleted already; emptying the trash is final";
        case Cleanup::Remade:        return "downloaded or built again when it is needed";
        case Cleanup::Cache:         return p.has_data ? "a cache, but databases or conversations are in it" : "a cache; close its program first";
        case Cleanup::CalledCache:   return p.has_data ? "called a cache, but databases or conversations are in it" : "called a cache; whether it can be made anew is not known";
        case Cleanup::Temporary:     return p.has_data ? "temporary, unchanged for a day; databases or conversations are among it" : "temporary, unchanged for a day";
        case Cleanup::Logs:          return "logs";
        case Cleanup::Conversations: return "conversations of an agent, unchanged for 30 days; they could not be continued";
        case Cleanup::Copies:        return "many backups of one kind; the newest may be enough";
    }
    return "";
}

std::vector<CleanupPlace> cleanup_places(const FileStoreEpoch& ep, const Labels& labels, std::int64_t now, std::uint64_t least) {
    if (ep.node_count() == 0) return {};
    return Walk(ep, labels, now, std::max<std::uint64_t>(least, 1)).run();
}

} // namespace wtng
