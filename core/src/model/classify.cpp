// classify.cpp — see classify.hpp.
#include "wtng/classify.hpp"

#include "classify_rules.hpp"
#include "scan/parallel_for.hpp"
#include "wtng/ascii.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace wtng {
namespace {

using rules::DirRule;
using rules::FileRule;
using Path = std::vector<std::string_view>;   // components from the root of the disk, as named there

constexpr CategoryInfo kCategories[] = {
    {"video", "Video"}, {"audio", "Audio"}, {"images", "Photos & images"}, {"archives", "Archives"},
    {"code", "Code & config"}, {"documents", "Documents"}, {"apps", "Apps & their data"}, {"containers", "Containers & VMs"},
    {"ai", "AI & LLM"}, {"other", "Other"}, {"builds", "Builds & packages"}, {"games", "Games"},
    {"internet", "Internet & downloads"}, {"caches", "Caches & logs"}, {"system", "System"}, {"trash", "Trash"},
};
static_assert(std::size(kCategories) == kCategoryCount);

bool same(std::string_view name, std::string_view lower) noexcept {
    return name.size() == lower.size() &&
           std::equal(name.begin(), name.end(), lower.begin(), [](char a, char b) { return ascii_lower(a) == b; });
}

// A plain name, or one with a single '*'.
bool fits(std::string_view name, std::string_view pattern) noexcept {
    const auto star = pattern.find('*');
    if (star == std::string_view::npos) return same(name, pattern);
    const auto head = pattern.substr(0, star), tail = pattern.substr(star + 1);
    return name.size() >= head.size() + tail.size() && same(name.substr(0, head.size()), head) &&
           same(name.substr(name.size() - tail.size()), tail);
}

std::string_view take(std::string_view& text, char by) noexcept {
    const auto at = text.find(by);
    const auto part = text.substr(0, at);
    text = at == std::string_view::npos ? std::string_view{} : text.substr(at + 1);
    return part;
}

// A lower-case copy on the stack. Longer names are in no table.
class Key {
public:
    explicit Key(std::string_view name) noexcept {
        if (name.size() > sizeof buf_) return;
        std::transform(name.begin(), name.end(), buf_, ascii_lower);
        size_ = name.size();
    }
    std::string_view view() const noexcept { return {buf_, size_}; }
private:
    char buf_[256];
    std::size_t size_ = 0;
};

class Tables {
public:
    static const Tables& get() {
        static const Tables t;
        return t;
    }

    // The rule for the directory at the end of `path`. Components before `start` do not belong
    // to the disk. `dir` and `parent` give the markers; for directories above the scanned root
    // they are kInvalidNode and only rules without a marker can match.
    const DirRule* match(const Path& path, std::size_t start, const FileStoreEpoch& ep, NodeId dir, NodeId parent) const {
        const std::string_view name = path.back();
        const DirRule* best = nullptr;
        std::size_t best_rank = 0;
        const auto consider = [&](const Entry& e) {
            const std::size_t rank = e.parts.back() == "*" || e.parts.back() == ".*" ? 1 : e.parts.size() * 4 + (e.anchored ? 2 : 0) + (e.rule->marker ? 1 : 0);
            if (rank <= best_rank || path.size() - start < e.parts.size()) return;
            if (e.anchored && path.size() - start != e.parts.size()) return;
            for (std::size_t i = 0; i < e.parts.size(); ++i) {
                if (!fits(path[path.size() - 1 - i], e.parts[e.parts.size() - 1 - i])) return;
            }
            if (e.rule->marker && !marked(e.rule->marker, ep, dir, parent)) return;
            best = e.rule;
            best_rank = rank;
        };
        const auto among = [&](std::string_view key) {
            if (const auto it = dirs_.find(key); it != dirs_.end()) for (const Entry& e : it->second) consider(e);
        };
        const Key key(name);
        if (key.view().empty()) return nullptr;
        among(key.view());
        if (const auto dot = key.view().rfind('.'); dot != std::string_view::npos) among(key.view().substr(dot));
        for (const Entry& e : prefixes_[static_cast<unsigned char>(key.view()[0])]) consider(e);
        if (best) return best;
        // The rules for all that is in a folder, in the order of the table; the first that fits is the one.
        const std::vector<Ordered>* below = nullptr;
        if (path.size() >= 2) {
            const Key above(path[path.size() - 2]);
            if (const auto it = below_.find(above.view()); it != below_.end()) below = &it->second;
        }
        std::size_t b = 0, a = 0;
        const std::size_t n_below = below ? below->size() : 0;
        while (!best && (b < n_below || a < any_.size())) {
            const bool named = a == any_.size() || (b < n_below && (*below)[b].order < any_[a].order);
            consider(named ? (*below)[b++].entry : any_[a++].entry);
        }
        return best;
    }

    // `may_run`: the file system says that somebody may run the file (NodeFlags::Executable).
    const FileRule* file(std::string_view name, std::uint64_t size, bool may_run) const {
        if (name.size() <= kLongestName) {
            if (const auto it = names_.find(Key(name).view()); it != names_.end()) return it->second;
        }
        const auto dot = name.rfind('.');
        if (dot == std::string_view::npos) return may_run ? &rules::kProgram : nullptr;
        // A library with its version behind its ending (libz.so.1.3) is what it is without the version; this comes
        // before the parts, since a version may end in three digits (libnvidia-ml.so.580.126).
        constexpr std::string_view kDigits = "0123456789";
        if (const auto library = name.rfind(".so."); library != std::string_view::npos && kDigits.find(name.back()) != std::string_view::npos &&
                                                   name.find_first_not_of("0123456789.", library + 4) == std::string_view::npos) {
            return by_ending(name.substr(0, library + 3), size);
        }
        const std::string_view ending = name.substr(dot + 1);
        if (ending.size() == 3 && ending.find_first_not_of(kDigits) == std::string_view::npos) {
            const FileRule* whole = by_ending(name.substr(0, dot), size);
            return whole ? whole : &rules::kPart;
        }
        return by_ending(name, size);
    }

private:
    static constexpr std::size_t kLongestName = 16;   // of the names and extensions in kFiles

    const FileRule* by_ending(std::string_view name, std::uint64_t size) const {
        const auto dot = name.rfind('.');
        if (dot == std::string_view::npos || name.size() - dot > kLongestName) return nullptr;
        const Key ext(name.substr(dot + 1));
        if (size >= rules::kBigFile) {
            if (const auto it = big_.find(ext.view()); it != big_.end()) return it->second;
        }
        const auto it = extensions_.find(ext.view());
        return it == extensions_.end() ? nullptr : it->second;
    }

    struct Entry {
        const DirRule* rule;
        std::vector<std::string_view> parts;
        bool anchored;
    };

    Tables() {
        for (const DirRule& rule : rules::kDirs) {
            Entry e{&rule, {}, rule.pattern[0] == '/'};
            std::string_view rest = rule.pattern;
            if (e.anchored) rest.remove_prefix(1);
            while (!rest.empty()) e.parts.push_back(take(rest, '/'));
            const std::string_view last = e.parts.back();
            if (last == "*") {
                // For all that is in a folder of one name: found by that name, and not tried for every directory.
                const Ordered each{e, n_each_++};
                const bool named = e.parts.size() >= 2 && e.parts[e.parts.size() - 2].find('*') == std::string_view::npos;
                if (named) below_[e.parts[e.parts.size() - 2]].push_back(each);
                else any_.push_back(each);
            }
            else if (last.ends_with('*')) prefixes_[static_cast<unsigned char>(last[0])].push_back(e);
            else if (last.find('*') != std::string_view::npos) dirs_[last.substr(last.rfind('.'))].push_back(e);
            else dirs_[last].push_back(e);
        }
        for (const FileRule& rule : rules::kFiles) {
            std::string_view rest = rule.names;
            while (!rest.empty()) (rule.whole_name ? names_ : rule.big ? big_ : extensions_).emplace(take(rest, ' '), &rule);
        }
    }

    static bool marked(std::string_view marker, const FileStoreEpoch& ep, NodeId dir, NodeId parent) {
        const NodeId where = marker.starts_with("in:") ? dir : parent;
        if (where == kInvalidNode) return false;
        marker.remove_prefix(3);
        const auto kids = ep.children(where);
        while (!marker.empty()) {
            const auto want = take(marker, '|');
            if (std::any_of(kids.begin(), kids.end(), [&](NodeId k) { return fits(ep.name(k), want); })) return true;
        }
        return false;
    }

    struct Ordered {
        Entry entry;
        std::size_t order;      // among the rules that end in "*", as the table has them
    };

    std::unordered_map<std::string_view, std::vector<Entry>> dirs_;   // by the last component, or by ".ext"
    std::unordered_map<std::string_view, std::vector<Ordered>> below_;   // "name/*", by the name
    std::vector<Ordered> any_;                                        // "*" in a folder that is not named
    std::size_t n_each_ = 0;
    std::array<std::vector<Entry>, 256> prefixes_;                    // "x*", by the first byte
    std::unordered_map<std::string_view, const FileRule*> names_, extensions_, big_;
};

// The programs that got their name from a folder. Names are only added, so reading one needs no lock.
class Named {
public:
    static Named& get() {
        static Named n;
        return n;
    }

    // `folder` as it is on the disk. None if it is not the name of a program, or if there are too many.
    AppId id_of(std::string_view folder) {
        std::string_view name = folder;
        if (name.size() > 4 && same(name.substr(name.size() - 4), ".app")) name.remove_suffix(4);
        // A package of the Microsoft Store: Microsoft.WindowsTerminal_1.25.3131.0_x64__8wekyb3d8bbwe
        constexpr std::size_t kPublisher = 13;
        if (const auto at = name.rfind('_'); at != std::string_view::npos && name.size() - at - 1 == kPublisher) name = name.substr(0, name.find('_'));
        for (const std::string_view tail : {"-updater", ".ShipIt"}) if (name.ends_with(tail)) name.remove_suffix(tail.size());      // brings the new version
        while (name.starts_with('.')) name.remove_prefix(1);        // ~/.foo
        if (name.empty() || name.size() > kLongest) return AppId::None;
        std::string id(name);
        std::transform(id.begin(), id.end(), id.begin(), [](char c) { return c == ' ' ? '-' : ascii_lower(c); });
        const std::lock_guard lock(mutex_);
        if (const auto it = ids_.find(id); it != ids_.end()) return it->second;
        const std::size_t at = count_.load(std::memory_order_relaxed);
        if (at == all_.size()) return AppId::None;
        const std::string& kept = texts_.emplace_back(std::move(id));
        const std::string& label = texts_.emplace_back(name);
        all_[at] = {kept.c_str(), label.c_str()};
        const auto app = static_cast<AppId>(rules::kAppCount + at);
        ids_.emplace(kept, app);
        count_.store(at + 1, std::memory_order_release);
        return app;
    }

    std::optional<AppId> find(std::string_view id) {
        const Key key(id);
        const std::lock_guard lock(mutex_);
        const auto it = ids_.find(key.view());
        if (it == ids_.end() || it->second == AppId::None) return std::nullopt;
        return it->second;
    }

    std::size_t count() const noexcept { return count_.load(std::memory_order_acquire); }
    const AppInfo& operator[](std::size_t i) const noexcept { return all_[i]; }

private:
    static constexpr std::size_t kLongest = 100, kMost = 8192;

    Named() {
        for (const char* nobody : rules::kNobody) {
            std::string& id = texts_.emplace_back(nobody);
            std::replace(id.begin(), id.end(), ' ', '-');
            ids_.emplace(id, AppId::None);
        }
        for (std::size_t i = 1; i < rules::kAppCount; ++i) {
            std::string& label = texts_.emplace_back(rules::kApps[i].label);
            std::transform(label.begin(), label.end(), label.begin(), [](char c) { return c == ' ' ? '-' : ascii_lower(c); });
            ids_.emplace(label, static_cast<AppId>(i));
        }
        for (std::size_t i = 1; i < rules::kAppCount; ++i) {
            if (static_cast<AppId>(i) != rules::app("os")) ids_[rules::kApps[i].id] = static_cast<AppId>(i);     // a folder "os" is anybody's
        }
        for (const rules::AlsoNamed& also : rules::kAlsoNamed) {
            std::string& id = texts_.emplace_back(also.name);
            std::replace(id.begin(), id.end(), ' ', '-');
            ids_[id] = also.app;
        }
    }

    std::mutex mutex_;
    std::deque<std::string> texts_;                             // never move
    std::unordered_map<std::string_view, AppId> ids_;
    std::array<AppInfo, kMost> all_{};
    std::atomic<std::size_t> count_ = 0;
};

constexpr AppId kSystem = rules::app("os");

// The label as it is told: what is of the system and of no program has an owner too. Not passed on to what is below, where a
// program is named by its folder only as long as nobody is known (/var/lib/postgresql).
Label owned(Label l) noexcept {
    if (l.category == Category::System && l.app == AppId::None) l.app = kSystem;
    return l;
}

// What a directory passes on to what is in it.
struct Scope {
    Label label;
    std::size_t start = 0;   // the component where the disk begins
};

Scope enter(const Scope& above, const DirRule* rule, std::size_t depth, std::string_view name) {
    Scope s = above;
    s.label.flags &= static_cast<std::uint8_t>(~Label::kPlace);
    if (!rule) return s;
    if (rule->flags & rules::kRoot) return {{}, depth};
    // What belongs to a program stays its own whatever it is: its caches, the browser that a tool brings along.
    if (rule->app != AppId::None) s.label.app = rule->app;
    else if ((rule->flags & rules::kNamed) && s.label.app == AppId::None) s.label.app = Named::get().id_of(name);
    if (rule->category == Category::Other) return s;
    const bool news = !above.label.has(Label::kFromDirectory) || rule->category != above.label.category ||
                      s.label.app != above.label.app || (rule->flags & rules::kEach);
    s.label.category = rule->category;
    s.label.flags = Label::kFromDirectory;
    if (news) s.label.flags |= Label::kPlace;
    if (rule->flags & rules::kWhole) s.label.flags |= Label::kWhole;
    return s;
}

// `dir` as it is told, or as it is passed on.
Label file_label(const Label& dir, std::string_view name, std::uint64_t size, bool may_run) {
    Label l = dir;
    l.flags &= Label::kFromDirectory;
    if (dir.has(Label::kWhole)) return owned(l);
    const FileRule* rule = Tables::get().file(name, size, may_run);
    if (!rule || (dir.has(Label::kFromDirectory) && !rule->strong) || rule->category == dir.category) return owned(l);
    if (l.app == kSystem) l.app = AppId::None;       // a model in a folder of the system need not be the system's
    l.category = rule->category;
    if (rule->app != AppId::None) l.app = rule->app;
    l.flags = 0;
    return owned(l);
}

// What is above the scanned root counts too.
Path root_path(const FileStoreEpoch& ep) {
    Path path;
    std::string_view rest = ep.location().empty() ? ep.name(ep.root()) : std::string_view(ep.location());
    while (!rest.empty()) {
        const auto at = rest.find_first_of("/\\");
        const auto part = rest.substr(0, at);
        rest = at == std::string_view::npos ? std::string_view{} : rest.substr(at + 1);
        if (!part.empty() && part.back() != ':' && part != "?" && part != ".") path.push_back(part);
    }
    return path;
}

struct Trace {
    Scope scope;
    const DirRule* rule = nullptr;   // that gave the category
};

// One directory on its own, from the root of the disk down to it.
Trace trace(const FileStoreEpoch& ep, NodeId dir) {
    Path path = root_path(ep);
    std::vector<NodeId> nodes(path.size(), kInvalidNode);   // of each component; none above the scanned root
    if (!nodes.empty()) nodes.back() = ep.root();
    const auto known = static_cast<std::ptrdiff_t>(path.size());
    for (NodeId n = dir; n != ep.root(); n = ep.parent(n)) {
        path.push_back(ep.name(n));
        nodes.push_back(n);
    }
    std::reverse(path.begin() + known, path.end());
    std::reverse(nodes.begin() + known, nodes.end());

    Trace t;
    Path part;
    for (std::size_t i = 0; i < path.size() && !t.scope.label.has(Label::kWhole); ++i) {
        part.push_back(path[i]);
        const NodeId parent = nodes[i] == kInvalidNode || nodes[i] == ep.root() ? kInvalidNode : ep.parent(nodes[i]);
        const DirRule* rule = Tables::get().match(part, t.scope.start, ep, nodes[i], parent);
        t.scope = enter(t.scope, rule, part.size(), path[i]);
        if (t.scope.label.has(Label::kPlace)) t.rule = rule;
    }
    return t;
}

} // namespace

const CategoryInfo& info(Category c) noexcept { return kCategories[static_cast<std::size_t>(c)]; }

std::optional<Category> category_by_name(std::string_view name) noexcept {
    for (std::size_t i = 0; i < kCategoryCount; ++i) {
        if (same(name, kCategories[i].id)) return static_cast<Category>(i);
    }
    for (const auto& a : rules::kAliases) {
        if (same(name, a.name)) return a.category;
    }
    return std::nullopt;
}

std::span<const AppInfo> apps() noexcept { return rules::kApps; }
std::size_t app_count() { return rules::kAppCount + Named::get().count(); }
const AppInfo& info(AppId app) noexcept {
    const auto i = static_cast<std::size_t>(app);
    return i < rules::kAppCount ? rules::kApps[i] : Named::get()[i - rules::kAppCount];
}

std::optional<AppId> app_by_name(std::string_view id) {
    for (std::size_t i = 1; i < rules::kAppCount; ++i) {
        if (same(id, rules::kApps[i].id)) return static_cast<AppId>(i);
    }
    return Named::get().find(id);
}

Labels classify(const FileStoreEpoch& ep) {
    Labels labels(ep.node_count());
    if (labels.empty()) return labels;
    struct Frame {
        NodeId dir;
        std::size_t depth;   // components of the path above it; not used for the root
        Scope scope;         // of the directory itself
    };
    // The directories first, from the root down and one after the other: a rule looks at the path above, and a
    // program that is named by its folder gets its number when the folder is met, so the order must not change.
    Path path = root_path(ep);
    std::vector<Frame> stack;
    std::vector<NodeId> dirs;       // all of them
    stack.push_back({ep.root(), 0, trace(ep, ep.root()).scope});
    while (!stack.empty()) {
        const Frame f = stack.back();
        stack.pop_back();
        labels[raw(f.dir)] = owned(f.scope.label);
        dirs.push_back(f.dir);
        if (f.dir != ep.root()) {
            path.resize(f.depth);
            path.push_back(ep.name(f.dir));
        }
        const std::size_t depth = path.size();
        for (const NodeId kid : ep.children(f.dir)) {
            if (!ep.is_dir(kid)) continue;
            const auto name = ep.name(kid);
            path.push_back(name);
            const DirRule* rule = f.scope.label.has(Label::kWhole) ? nullptr : Tables::get().match(path, f.scope.start, ep, kid, f.dir);
            path.pop_back();
            stack.push_back({kid, depth, enter(f.scope, rule, depth + 1, name)});
        }
    }
    // Then the files. A file asks nothing but the label of the directory that it is in, so the directories are
    // dealt out in slices, a thread for each; a small tree has one slice and starts no thread.
    constexpr std::size_t kSlice = 1024;
    const std::size_t slices = (dirs.size() + kSlice - 1) / kSlice;
    detail::parallel_for(slices, std::clamp(std::thread::hardware_concurrency(), 1u, 8u), [&](std::size_t s) {
        const std::size_t end = std::min(dirs.size(), (s + 1) * kSlice);
        for (std::size_t i = s * kSlice; i < end; ++i) {
            const Label above = labels[raw(dirs[i])];
            for (const NodeId kid : ep.children(dirs[i])) {
                if (ep.is_dir(kid)) continue;
                labels[raw(kid)] = file_label(above, ep.name(kid), ep.logical(kid), has(ep.flags(kid), NodeFlags::Executable));
            }
        }
    }, 2);
    return labels;
}

Label classify(const FileStoreEpoch& ep, NodeId node) {
    if (ep.is_dir(node) || node == ep.root()) return owned(trace(ep, node).scope.label);
    return file_label(trace(ep, ep.parent(node)).scope.label, ep.name(node), ep.logical(node), has(ep.flags(node), NodeFlags::Executable));
}

Labels classify_children(const FileStoreEpoch& ep, NodeId dir) {
    Labels labels;
    const auto kids = ep.children(dir);
    labels.reserve(kids.size());
    const Scope scope = trace(ep, dir).scope;
    Path path = root_path(ep);
    const auto known = static_cast<std::ptrdiff_t>(path.size());
    for (NodeId n = dir; n != ep.root(); n = ep.parent(n)) path.push_back(ep.name(n));
    std::reverse(path.begin() + known, path.end());
    for (const NodeId kid : kids) {
        const auto name = ep.name(kid);
        if (!ep.is_dir(kid)) {
            labels.push_back(file_label(scope.label, name, ep.logical(kid), has(ep.flags(kid), NodeFlags::Executable)));
            continue;
        }
        path.push_back(name);
        const DirRule* rule = scope.label.has(Label::kWhole) ? nullptr : Tables::get().match(path, scope.start, ep, kid, dir);
        labels.push_back(owned(enter(scope, rule, path.size(), name).label));
        path.pop_back();
    }
    return labels;
}

std::string_view category_text(const Label& label, bool is_dir) {
    if (is_dir && !label.has(Label::kFromDirectory)) return {};
    return info(label.category).label;
}

std::string_view app_text(const Label& label) {
    return label.app == AppId::None ? std::string_view{} : info(label.app).label;
}

std::string reason(const FileStoreEpoch& ep, NodeId dir) {
    const Trace t = trace(ep, dir);
    if (!t.scope.label.has(Label::kFromDirectory)) return {};
    std::string text = std::string("directory ") + t.rule->pattern;
    if (t.rule->marker) {
        const std::string_view marker = t.rule->marker;
        text += marker.starts_with("in:") ? " containing " : " next to ";
        for (const char c : marker.substr(3)) text += c == '|' ? std::string(" or ") : std::string(1, c);
    }
    return text;
}

std::vector<UsageCategory> usage_by_category(const FileStoreEpoch& ep, const Labels& labels, NodeId top, std::size_t max_places) {
    struct Place {
        UsagePlace place;
        Category category;
    };
    constexpr std::size_t kNone = static_cast<std::size_t>(-1);
    std::vector<Place> places;
    const std::size_t app_kinds = app_count();
    std::vector<UsageSum> by_app(kCategoryCount * app_kinds);
    const auto own = [&](NodeId n) {
        const UsageSum s{ep.allocated(n), ep.logical(n), ep.is_dir(n) ? 0u : 1u};
        const Label& l = labels[raw(n)];
        by_app[static_cast<std::size_t>(l.category) * app_kinds + static_cast<std::size_t>(l.app)].add(s);
        return s;
    };

    struct Frame { NodeId dir; std::size_t place; };   // the place of the directory that claims it
    std::vector<Frame> stack;
    if (ep.is_dir(top)) stack.push_back({top, kNone});
    else places.push_back({{top, labels[raw(top)].has(Label::kFromDirectory), own(top)}, labels[raw(top)].category});
    while (!stack.empty()) {
        auto [dir, place] = stack.back();
        stack.pop_back();
        const Label& label = labels[raw(dir)];
        std::array<UsageSum, kCategoryCount> loose{};
        if (label.has(Label::kFromDirectory)) {
            if (place == kNone || label.has(Label::kPlace)) {
                place = places.size();
                places.push_back({{dir, true, {}}, label.category});
            }
            places[place].place.sum.add(own(dir));
        } else {
            place = kNone;
            loose[static_cast<std::size_t>(label.category)].add(own(dir));
        }
        for (const NodeId kid : ep.children(dir)) {
            if (ep.is_dir(kid)) { stack.push_back({kid, place}); continue; }
            const Label& l = labels[raw(kid)];
            if (l.has(Label::kFromDirectory)) places[place].place.sum.add(own(kid));
            else loose[static_cast<std::size_t>(l.category)].add(own(kid));
        }
        for (std::size_t c = 0; c < kCategoryCount; ++c) {
            if (loose[c].files > 0 || loose[c].allocated > 0 || loose[c].logical > 0) {
                places.push_back({{dir, false, loose[c]}, static_cast<Category>(c)});
            }
        }
    }

    std::vector<UsageCategory> out(kCategoryCount);
    std::vector<std::vector<UsagePlace>> sorted(kCategoryCount);
    for (const Place& p : places) {
        const auto c = static_cast<std::size_t>(p.category);
        out[c].sum.add(p.place.sum);
        sorted[c].push_back(p.place);
    }
    const auto larger = [](const UsageSum& a, const UsageSum& b) {
        return a.allocated != b.allocated ? a.allocated > b.allocated : a.logical > b.logical;
    };
    for (std::size_t c = 0; c < kCategoryCount; ++c) {
        out[c].category = static_cast<Category>(c);
        out[c].place_count = sorted[c].size();
        const std::size_t keep = std::min(max_places, sorted[c].size());
        std::partial_sort(sorted[c].begin(), sorted[c].begin() + static_cast<std::ptrdiff_t>(keep), sorted[c].end(),
                          [&](const UsagePlace& a, const UsagePlace& b) {
                              if (larger(a.sum, b.sum) || larger(b.sum, a.sum)) return larger(a.sum, b.sum);
                              return raw(a.node) < raw(b.node);
                          });
        sorted[c].resize(keep);
        out[c].places = std::move(sorted[c]);
        for (std::size_t a = 1; a < app_kinds; ++a) {
            const UsageSum& s = by_app[c * app_kinds + a];
            if (s.files > 0 || s.allocated > 0) out[c].apps.push_back({static_cast<AppId>(a), s});
        }
        std::stable_sort(out[c].apps.begin(), out[c].apps.end(), [&](const UsageApp& a, const UsageApp& b) { return larger(a.sum, b.sum); });
    }
    std::erase_if(out, [](const UsageCategory& c) { return c.place_count == 0; });
    std::stable_sort(out.begin(), out.end(), [&](const UsageCategory& a, const UsageCategory& b) { return larger(a.sum, b.sum); });
    return out;
}

std::vector<TrashBin> trash_bins(const FileStoreEpoch& ep, const Labels& labels) {
    std::vector<TrashBin> bins;
    std::vector<NodeId> stack;
    if (ep.node_count() > 0) stack.push_back(ep.root());
    while (!stack.empty()) {
        const NodeId dir = stack.back();
        stack.pop_back();
        if (labels[raw(dir)].category != Category::Trash) {
            for (const NodeId kid : ep.children(dir)) if (ep.is_dir(kid)) stack.push_back(kid);
            continue;
        }
        TrashBin bin{dir, {ep.subtree_allocated(dir), ep.subtree_logical(dir), ep.subtree_files(dir)}, true};
        std::vector<NodeId> inside{dir};
        while (!inside.empty() && bin.complete) {
            const NodeId n = inside.back();
            inside.pop_back();
            bin.complete = !has(ep.flags(n), NodeFlags::AccessDenied);
            for (const NodeId kid : ep.children(n)) if (ep.is_dir(kid)) inside.push_back(kid);
        }
        bins.push_back(bin);
    }
    std::sort(bins.begin(), bins.end(), [](const TrashBin& a, const TrashBin& b) {
        return a.sum.allocated != b.sum.allocated ? a.sum.allocated > b.sum.allocated : raw(a.dir) < raw(b.dir);
    });
    return bins;
}

namespace {

using Sums = std::array<std::uint64_t, kCategoryCount>;      // bytes on disk by kind

// `own`: of the directory itself, for one with nothing in it that takes space.
MainKind most_of(const Sums& sums, Category own) {
    const auto most = std::max_element(sums.begin(), sums.end());
    std::uint64_t all = 0;
    for (const std::uint64_t s : sums) all += s;
    if (!all) return {own, 0};
    return {static_cast<Category>(most - sums.begin()), static_cast<std::uint8_t>(static_cast<double>(*most) / static_cast<double>(all) * 100)};
}

} // namespace

MainKind main_kind(const FileStoreEpoch& ep, const Labels& labels, NodeId node) {
    if (!ep.is_dir(node)) return {labels[raw(node)].category, static_cast<std::uint8_t>(ep.allocated(node) ? 100 : 0)};
    Sums sums{};
    std::vector<NodeId> open{node};
    while (!open.empty()) {
        const NodeId dir = open.back();
        open.pop_back();
        for (const NodeId kid : ep.children(dir)) {
            if (ep.is_dir(kid)) open.push_back(kid);
            else sums[static_cast<std::size_t>(labels[raw(kid)].category)] += ep.allocated(kid);
        }
    }
    return most_of(sums, labels[raw(node)].category);
}

std::vector<MainKind> main_kinds(const FileStoreEpoch& ep, const Labels& labels) {
    std::vector<MainKind> out(ep.node_count());
    if (out.empty()) return out;
    struct Frame {
        NodeId dir;
        std::size_t next = 0;       // of its children
        Sums sums{};
    };
    const auto file = [&](NodeId node) {
        out[raw(node)] = {labels[raw(node)].category, static_cast<std::uint8_t>(ep.allocated(node) ? 100 : 0)};
    };
    if (!ep.is_dir(ep.root())) {
        file(ep.root());
        return out;
    }
    std::vector<Frame> stack;       // the way down to where it is, so only that many sums
    stack.push_back({ep.root()});
    while (!stack.empty()) {
        Frame& f = stack.back();
        const auto kids = ep.children(f.dir);
        NodeId below = kInvalidNode;
        while (f.next < kids.size() && below == kInvalidNode) {
            const NodeId kid = kids[f.next++];
            if (ep.is_dir(kid)) {
                below = kid;
            } else {
                file(kid);
                f.sums[static_cast<std::size_t>(labels[raw(kid)].category)] += ep.allocated(kid);
            }
        }
        if (below != kInvalidNode) {
            stack.push_back({below});
            continue;
        }
        out[raw(f.dir)] = most_of(f.sums, labels[raw(f.dir)].category);
        const Sums sums = f.sums;
        stack.pop_back();
        if (!stack.empty()) for (std::size_t c = 0; c < sums.size(); ++c) stack.back().sums[c] += sums[c];
    }
    return out;
}

} // namespace wtng
