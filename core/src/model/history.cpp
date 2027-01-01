// history.cpp — see history.hpp.
#include "wtng/history.hpp"

#include "wtng/fs_entry.hpp"
#include "wtng/recent.hpp"
#include "wtng/shared_io.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <random>
#include <unordered_map>
#include <unordered_set>

#if defined(_WIN32)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include "platform/win/directory.hpp"
#endif

namespace wtng {
namespace {

namespace fs = std::filesystem;
using json = nlohmann::ordered_json;

constexpr std::int64_t kDay = 86400;
// Of the files, and in the names of their directories. Raise it when sizes come to mean something else:
// points of another version cannot be compared. 2: bytes that several files share count once.
constexpr int kVersion = kHistoryVersion;
// A directory is kept from 1/32000 of the whole. Tried on five scans of 26 GB to 1.9 TB, for 1, 7 and 30 days, against points with
// every directory: on the three large ones 1/2000 gave about half of the answers on a directory wrong by more than a tenth, and told
// up to 1.6 GB that had long been there as new, since a directory below the limit counts as empty. They take up to 0.6 MB in a point.
constexpr std::uint64_t kParts = 32000;
constexpr std::uint64_t kSmallest = 1u << 20;         // and from 1 MB
// A single file from 1/100000 of the whole and from 10 MB. In a home folder of 3.9 million files (544 GB) those are 4500 files,
// 0.6 MB more in a point than the 550 from 100 MB; of what changed in a day they hold 95 % of the bytes instead of 88 %.
constexpr std::uint64_t kFileParts = 100000;
constexpr std::uint64_t kSmallestFile = 10u << 20;
constexpr std::uint64_t kMaxFile = 256u << 20;

// Names on Linux may be any bytes, JSON takes UTF-8 only: both sides of a comparison go through
// the same replacement.
bool is_ascii(std::string_view s) { return std::all_of(s.begin(), s.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; }); }

void append_clean(std::string& out, std::string_view name) {
    if (is_ascii(name)) {
        out += name;
        return;
    }
    const json text = std::string(name);
    out += json::parse(text.dump(-1, ' ', false, json::error_handler_t::replace)).get_ref<const std::string&>();
}
std::string clean(std::string_view name) {
    std::string out;
    append_clean(out, name);
    return out;
}

// Into `key`, whose memory a loop over many names uses again and again.
void make_child_key(std::string& key, const std::string& dir, std::string_view name) {
    key = dir;
    if (!key.empty()) key += '/';
    append_clean(key, name);
}
std::string child_key(const std::string& dir, std::string_view name) {
    std::string key;
    make_child_key(key, dir, name);
    return key;
}

// Calls each(key, node) for `top` and the directories below it that have at least `smallest`.
template <typename Each>
void large_directories(const FileStoreEpoch& ep, NodeId top, std::uint64_t smallest, Each each) {
    std::vector<std::pair<std::string, NodeId>> stack{{"", top}};
    while (!stack.empty()) {
        const auto [key, dir] = std::move(stack.back());
        stack.pop_back();
        each(key, dir);
        for (const NodeId kid : ep.children(dir)) {
            if (ep.is_dir(kid) && ep.subtree_allocated(kid) >= smallest) stack.emplace_back(child_key(key, ep.name(kid)), kid);
        }
    }
}

// Whether what is in `dir` may be listed by itself: not where a directory rule claims `dir`, unless
// the question is about the inside of that claim.
bool is_open(const FileStoreEpoch& ep, const Labels& labels, NodeId dir, NodeId top) {
    if (!labels[raw(dir)].has(Label::kFromDirectory)) return true;
    for (; dir != top; dir = ep.parent(dir)) {
        if (labels[raw(dir)].has(Label::kPlace)) return false;
    }
    return true;
}

// get() would convert any number, and one with a fraction or out of range has no defined result.
std::uint64_t whole_number(const json& value) {
    if (value.is_number_unsigned()) return value.get<std::uint64_t>();
    throw json::other_error::create(599, "not a whole number", &value);
}

// Sums wrap instead of overflowing: a damaged file may hold any number.
std::uint64_t magnitude(std::uint64_t change) { return static_cast<std::int64_t>(change) < 0 ? 0 - change : change; }

std::uint64_t unreadable_directories(const FileStoreEpoch& ep) {
    std::uint64_t n = 0;
    for (std::uint32_t i = 0; i < ep.node_count(); ++i) n += has(ep.flags(NodeId{i}), NodeFlags::AccessDenied);
    return n;
}

// A few come and go with every scan; a quarter more or less does not.
bool other_rights(std::uint64_t before, std::uint64_t now) {
    const std::uint64_t apart = before > now ? before - now : now - before;
    return apart > 10 && apart > std::max(before, now) / 4;
}

} // namespace

std::string history_key(const fs::path& relative) {
    std::string key;
    for (const fs::path& part : relative) key = child_key(key, to_utf8(part));
    return key;
}

std::string history_key(const FileStoreEpoch& ep, NodeId node) {
    std::vector<NodeId> path;
    for (; node != ep.root(); node = ep.parent(node)) path.push_back(node);
    std::string key;
    for (auto it = path.rbegin(); it != path.rend(); ++it) key = child_key(key, ep.name(*it));
    return key;
}

HistoryPoint make_point(const FileStoreEpoch& ep, const Labels& labels, std::string root, std::int64_t taken, std::string backend) {
    HistoryPoint p;
    p.root = std::move(root);
    p.taken = taken;
    p.backend = std::move(backend);
    p.unreadable = unreadable_directories(ep);
    p.smallest = std::max(kSmallest, ep.subtree_allocated(ep.root()) / kParts);
    for (const UsageCategory& c : usage_by_category(ep, labels, ep.root(), 0)) p.categories[info(c.category).id] = c.sum.allocated;
    p.smallest_file = std::max(kSmallestFile, ep.subtree_allocated(ep.root()) / kFileParts);
    // A large file is in directories that are at least as large, but those may be below `smallest`.
    large_directories(ep, ep.root(), std::min(p.smallest, p.smallest_file), [&](const std::string& key, NodeId dir) {
        if (dir == ep.root() || ep.subtree_allocated(dir) >= p.smallest) p.directories[key] += ep.subtree_allocated(dir);
        for (const NodeId kid : ep.children(dir)) {
            if (!ep.is_dir(kid) && ep.subtree_allocated(kid) >= p.smallest_file) p.files[child_key(key, ep.name(kid))] += ep.subtree_allocated(kid);
        }
    });
    return p;
}

// ---- files ----

fs::path History::place_of(const std::string& root) const {
    std::uint64_t h = 14695981039346656037ull;   // FNV-1a: the same in every build
    for (const char c : root) h = (h ^ static_cast<unsigned char>(c)) * 1099511628211ull;
    char name[17];
    std::snprintf(name, sizeof name, "%016llx", static_cast<unsigned long long>(h));
    return dir_ / (std::string(name) + '-' + std::to_string(kVersion));
}

// As if they had never been there, like saved snapshots of an older format.
void History::remove_older_versions(const fs::path& place) const {
    const std::string name = to_utf8(place.filename());
    const std::string bare = name.substr(0, name.find('-'));
    std::error_code ec;
    for (int version = 1; version < kVersion; ++version) {
        const fs::path old = dir_ / (version == 1 ? bare : bare + '-' + std::to_string(version));   // the first had no number
        std::vector<FsEntry> found;
        (void)list_dir(old, found);
        for (const FsEntry& f : found) {
            if (f.name.ends_with(".json")) fs::remove(f.path, ec);
        }
        fs::remove(old, ec);   // stays if somebody keeps anything else in it
    }
}

std::vector<std::int64_t> History::times(const std::string& root) const {
    std::vector<std::int64_t> out;
    std::vector<FsEntry> found;
    (void)list_dir(place_of(root), found);
    for (const FsEntry& f : found) {
        std::int64_t t = 0;
        const auto [at, err] = std::from_chars(f.name.data(), f.name.data() + f.name.size(), t);
        if (err == std::errc{} && t > 0 && std::string_view(at, f.name.data() + f.name.size()) == ".json") out.push_back(t);
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool History::wants(const std::string& root, std::int64_t taken, std::int64_t apart) const {
    std::lock_guard<std::mutex> lock(mu_);
    const auto all = times(root);
    return std::none_of(all.begin(), all.end(), [&](std::int64_t t) { return std::abs(t - taken) < apart; });
}

std::vector<std::int64_t> superseded(const std::vector<std::int64_t>& times, std::int64_t now) {
    std::vector<std::int64_t> out;
    std::int64_t last_length = 0, last_bucket = -1;
    for (const std::int64_t t : times) {
        const std::int64_t age = now - t;
        if (age <= 2 * kDay) break;
        const std::int64_t length = age > 400 * kDay ? 30 * kDay : age > 35 * kDay ? 7 * kDay : kDay;
        // The first of each day, week or 30 days stays, so what stays does not change from one hour to the next.
        if (length == last_length && t / length == last_bucket) out.push_back(t);
        last_length = length;
        last_bucket = t / length;
    }
    return out;
}

bool History::save(const HistoryPoint& p) const {
    json directories = json::array();
    for (const auto& [key, size] : p.directories) directories.push_back({key, size});
    json files = json::array();
    for (const auto& [key, size] : p.files) files.push_back({key, size});
    json file = {{"version", kVersion}, {"root", p.root}, {"taken", p.taken}, {"backend", p.backend}, {"smallest", p.smallest},
                       {"categories", p.categories}, {"directories", std::move(directories)},
                       {"smallest_file", p.smallest_file}, {"files", std::move(files)}};
    if (p.unreadable) file["unreadable"] = *p.unreadable;
    if (!p.closed.empty()) {
        json& closed = file["closed"] = json::array();
        for (const ClosedFolder& c : p.closed) {
            if (closed.size() == kMaxClosed) break;
            closed.push_back({c.key, id_of(c.why)});
        }
    }
    std::lock_guard<std::mutex> lock(mu_);
    const fs::path place = place_of(p.root);
    std::error_code ec;
    fs::create_directories(place, ec);
    remove_older_versions(place);
    const fs::path target = place / (std::to_string(p.taken) + ".json");
    // Never over a file that is there: the same time is the same snapshot, so the first one does. A window and the
    // server may keep the same snapshot at once, and Windows neither replaces a file that somebody reads nor lets
    // anybody read one that is being replaced. The same on every system, so that what holds on one holds on all.
    if (!fs::is_regular_file(target, ec)) {
        fs::path temporary = target;
        temporary += "." + std::to_string(std::random_device{}()) + ".tmp";   // the server and a window may do this at once
        {
            std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
            out << file.dump(-1, ' ', false, json::error_handler_t::replace);
            out.close();
            if (!out) {
                fs::remove(temporary, ec);
                return false;
            }
        }
#if defined(_WIN32)
        if (!::MoveFileExW(temporary.c_str(), target.c_str(), 0)) {
            fs::remove(temporary, ec);
            if (!fs::is_regular_file(target, ec)) return false;     // not because another one was faster
        }
#else
        fs::rename(temporary, target, ec);      // over the same state of another one that was faster
        if (ec) {
            fs::remove(temporary, ec);
            return false;
        }
#endif
    }
    for (const std::int64_t t : superseded(times(p.root), p.taken)) fs::remove(place / (std::to_string(t) + ".json"), ec);
    return true;
}

std::optional<HistoryPoint> History::load(const std::string& root, std::int64_t taken) const {
    std::lock_guard<std::mutex> lock(mu_);
    const fs::path path = place_of(root) / (std::to_string(taken) + ".json");
    std::error_code ec;
    if (const auto size = fs::file_size(path, ec); ec || size > kMaxFile) return std::nullopt;
    auto p = parse_point(read_file(path));
    if (!p || p->root != clean(root) || p->taken != taken) return std::nullopt;
    p->root = root;
    return p;
}

std::optional<std::pair<HistoryPoint, fs::path>>
History::nearest(const fs::path& path, std::int64_t wanted, std::int64_t limit, const std::function<bool(const fs::path&)>& covers) const {
    std::vector<std::pair<std::int64_t, fs::path>> known;
    for (fs::path root = path; covers(root); root = root.parent_path()) {
        for (const std::int64_t t : times(to_utf8(root))) {
            if (t < limit) known.emplace_back(t, root);
        }
        if (root == root.parent_path()) break;
    }
    std::stable_sort(known.begin(), known.end(), [&](const auto& a, const auto& b) {
        const bool early = a.first <= wanted;
        if (early != (b.first <= wanted)) return early;
        return early ? a.first > b.first : a.first < b.first;
    });
    for (const auto& [t, root] : known) {
        if (auto point = load(to_utf8(root), t)) return std::pair{std::move(*point), root};
    }
    return std::nullopt;
}

std::optional<HistoryPoint> parse_point(const std::string& text) {
    const json file = json::parse(text, nullptr, false);
    try {
        if (file.at("version") != kVersion) return std::nullopt;
        HistoryPoint p;
        p.root = file.at("root").get<std::string>();
        p.taken = static_cast<std::int64_t>(whole_number(file.at("taken")));
        p.backend = file.at("backend").get<std::string>();
        if (file.contains("unreadable")) p.unreadable = whole_number(file.at("unreadable"));
        if (file.contains("closed")) {
            for (const json& c : file.at("closed")) {
                // A reason that a later version may have is no damage.
                p.closed.push_back({c.at(0).get<std::string>(), why_closed_by_id(c.at(1).get<std::string>()).value_or(WhyClosed::Failed)});
            }
        }
        p.smallest = whole_number(file.at("smallest"));
        for (const auto& [id, size] : file.at("categories").items()) p.categories[id] = whole_number(size);
        for (const json& d : file.at("directories")) p.directories[d.at(0).get<std::string>()] = whole_number(d.at(1));
        p.smallest_file = whole_number(file.at("smallest_file"));
        for (const json& f : file.at("files")) p.files[f.at(0).get<std::string>()] = whole_number(f.at(1));
        return p;
    } catch (const json::exception&) {
        return std::nullopt;   // damaged
    }
}

// ---- comparison ----

Growth compare(const HistoryPoint& before, const std::string& before_key, const FileStoreEpoch& ep, const Labels& labels, NodeId top,
               std::size_t max_places) {
    struct Entry {
        std::uint64_t before = 0, now = 0;
        bool exists = false, open = true, can_be_place = true;
        std::uint64_t rest = 0;     // change that is not claimed below; two's complement
    };
    std::map<std::string, Entry> all;   // by the path below `top`; a directory sorts before what is in it
    const std::string prefix = before_key.empty() ? "" : before_key + '/';
    for (auto it = before.directories.lower_bound(before_key); it != before.directories.end(); ++it) {
        if (it->first == before_key) all[""].before = it->second;
        else if (it->first.starts_with(prefix)) all[it->first.substr(prefix.size())].before = it->second;
        else if (it->first > prefix) break;
    }
    // Small ones only as far as they were large before.
    std::vector<std::pair<std::string, NodeId>> stack{{"", top}};
    while (!stack.empty()) {
        const auto [key, dir] = std::move(stack.back());
        stack.pop_back();
        std::string name;
        const bool was_large = all.contains(key);
        Entry& e = all[key];
        e.now += ep.subtree_allocated(dir);
        e.exists = true;
        e.open = is_open(ep, labels, dir, top);
        e.can_be_place = e.open || labels[raw(dir)].has(Label::kPlace);
        for (const NodeId kid : ep.children(dir)) {
            if (!ep.is_dir(kid)) continue;
            const bool large = ep.subtree_allocated(kid) >= before.smallest;
            if (!large && !was_large) continue;     // nothing in a small directory was large
            make_child_key(name, key, ep.name(kid));
            if (large || all.contains(name)) stack.emplace_back(name, kid);
        }
    }
    const auto parent_of = [&](const std::string& key) -> Entry& {
        const auto cut = key.rfind('/');
        return all[cut == std::string::npos ? std::string() : key.substr(0, cut)];
    };

    Growth out;
    out.before = all[""].before;
    out.now = all[""].now;
    for (auto& [key, e] : all) {   // a directory comes before what is in it
        e.rest += e.now - e.before;
        if (key.empty()) continue;
        Entry& parent = parent_of(key);
        parent.rest -= e.now - e.before;
        if (!e.exists) e.open = e.can_be_place = parent.open;   // it has no label any more
    }
    std::uint64_t moved = 0;
    for (const auto& [key, e] : all) moved += magnitude(e.rest);
    const std::uint64_t share = std::max<std::uint64_t>(1, moved / (2 * std::max<std::size_t>(1, max_places)));

    const std::string base = history_key(ep, top);
    for (auto it = all.rbegin(); it != all.rend(); ++it) {   // what is inside comes before the directory
        const auto& [key, e] = *it;
        if (e.rest == 0) continue;
        if (key.empty() || (e.can_be_place && magnitude(e.rest) >= share)) {
            out.places.push_back({key.empty() ? base : base.empty() ? key : base + '/' + key, static_cast<std::int64_t>(e.rest), e.before, e.now, e.exists});
        } else {
            parent_of(key).rest += e.rest;
        }
    }
    std::stable_sort(out.places.begin(), out.places.end(), [](const SizeChange& a, const SizeChange& b) { return a.change > b.change; });
    return out;
}

namespace {

struct NameHash {
    using is_transparent = void;
    std::size_t operator()(std::string_view s) const noexcept { return std::hash<std::string_view>{}(s); }
};
template <typename Names>
bool has_name(const Names& names, std::string_view name) {
    return is_ascii(name) ? names.contains(name) : names.contains(clean(name));
}

} // namespace

std::vector<SizeChange> compare_files(const HistoryPoint& before, const std::string& before_key, const FileStoreEpoch& ep, NodeId top) {
    std::vector<SizeChange> out;
    if (before.smallest_file == 0) return out;
    struct Entry {
        std::uint64_t before = 0, now = 0;
        bool exists = false;
    };
    std::map<std::string, Entry> all;            // by the path below `top`
    // What to look at in a directory however small it is now: names of files that were large, and of directories
    // on the way to one. By name, not by path: this is asked of every file beside them.
    std::unordered_map<std::string, std::unordered_set<std::string, NameHash, std::equal_to<>>> wanted;
    const std::string prefix = before_key.empty() ? "" : before_key + '/';
    for (auto it = before.files.lower_bound(prefix); it != before.files.end() && it->first.starts_with(prefix); ++it) {
        std::string key = it->first.substr(prefix.size());
        all[key].before = it->second;
        for (;;) {
            const auto cut = key.rfind('/');
            const std::size_t name = cut == std::string::npos ? 0 : cut + 1;
            if (!wanted[key.substr(0, cut == std::string::npos ? 0 : cut)].insert(key.substr(name)).second || name <= 1) break;
            key.resize(cut);
        }
    }
    std::vector<std::pair<std::string, NodeId>> stack{{"", top}};
    while (!stack.empty()) {
        const auto [dir_key, dir] = std::move(stack.back());
        stack.pop_back();
        const auto names = wanted.find(dir_key);        // none: only what is large now matters
        for (const NodeId kid : ep.children(dir)) {
            const std::uint64_t size = ep.subtree_allocated(kid);
            if (size < before.smallest_file && (names == wanted.end() || !has_name(names->second, ep.name(kid)))) continue;
            std::string key = child_key(dir_key, ep.name(kid));
            if (ep.is_dir(kid)) {
                stack.emplace_back(std::move(key), kid);
            } else {
                Entry& e = all[std::move(key)];
                e.now += size;
                e.exists = true;
            }
        }
    }
    const std::string base = history_key(ep, top);
    for (const auto& [key, e] : all) {
        if (e.now != e.before) out.push_back({base.empty() ? key : base + '/' + key, static_cast<std::int64_t>(e.now - e.before), e.before, e.now, e.exists});
    }
    std::stable_sort(out.begin(), out.end(), [](const SizeChange& a, const SizeChange& b) { return a.change > b.change; });
    return out;
}

std::unordered_map<std::uint32_t, std::uint64_t> sizes_before(const HistoryPoint& before, const std::string& before_key,
                                                             const FileStoreEpoch& ep, NodeId top) {
    std::unordered_map<std::uint32_t, std::uint64_t> out;
    if (raw(top) >= ep.node_count() || !ep.is_dir(top)) return out;
    std::unordered_map<std::string, std::uint64_t> files;      // by the path below `top`
    std::unordered_set<std::string> on_the_way;                 // the directories above them
    const std::string prefix = before_key.empty() ? "" : before_key + '/';
    for (auto it = before.files.lower_bound(prefix); it != before.files.end() && it->first.starts_with(prefix); ++it) {
        const std::string key = it->first.substr(prefix.size());
        files[key] = it->second;
        for (auto cut = key.rfind('/'); cut != std::string::npos && cut != 0; cut = key.rfind('/', cut - 1)) {
            if (!on_the_way.insert(key.substr(0, cut)).second) break;
        }
    }
    if (files.empty()) return out;
    std::vector<std::pair<std::string, NodeId>> stack{{"", top}};
    std::string key;
    while (!stack.empty()) {
        const auto [dir_key, dir] = std::move(stack.back());
        stack.pop_back();
        for (const NodeId kid : ep.children(dir)) {
            make_child_key(key, dir_key, ep.name(kid));
            if (ep.is_dir(kid)) {
                if (on_the_way.contains(key)) stack.emplace_back(key, kid);
            } else if (const auto was = files.find(key); was != files.end()) {
                out.emplace(raw(kid), was->second);
            }
        }
    }
    return out;
}

std::optional<EarlierSizes> sizes_at(const History& history, const FileStoreEpoch& ep, std::int64_t since) {
    const fs::path root = utf8_path(ep.location());
    if (root.empty() || ep.node_count() == 0) return std::nullopt;
    const auto found = history.nearest(root, since, ep.taken(), [&](const fs::path& p) { return p == root; });
    if (!found || found->first.taken > since) return std::nullopt;
    EarlierSizes out{sizes_before(found->first, "", ep, ep.root()), found->first.taken};
    if (out.sizes.empty()) return std::nullopt;
    return out;
}

std::optional<ChangesSince> changes_since(const History& history, const FileStoreEpoch& ep, const Labels& labels, NodeId top,
                                          std::int64_t since, std::size_t max_places) {
    const fs::path root = utf8_path(ep.location());
    const auto found = history.nearest(root, since, ep.taken(), [&](const fs::path& p) { return p == root && !root.empty(); });
    if (!found) return std::nullopt;
    const HistoryPoint& point = found->first;
    const std::string key = history_key(ep, top);
    ChangesSince out{point.taken, ep.taken(), point.taken > since,
                     point.backend != ep.backend() || (point.unreadable && other_rights(*point.unreadable, unreadable_directories(ep))), point.smallest_file,
                     compare(point, key, ep, labels, top, max_places), {}, {}, {}};
    for (SizeChange& c : compare_files(point, key, ep, top)) (c.change < 0 ? out.shrank : out.grew).push_back(std::move(c));
    std::reverse(out.shrank.begin(), out.shrank.end());   // what lost most comes first
    if (top == ep.root()) {
        std::map<std::string, std::uint64_t> change;      // two's complement
        for (const auto& [id, size] : point.categories) change[id] -= size;
        for (const UsageCategory& c : usage_by_category(ep, labels, top, 0)) change[info(c.category).id] += c.sum.allocated;
        for (const auto& [id, by] : change) {
            const auto category = category_by_name(id);
            if (by != 0 && category) out.categories.emplace_back(*category, static_cast<std::int64_t>(by));
        }
    }
    return out;
}

Kept remember(const History& history, const FileStoreEpoch& ep, const Labels& labels) {
    if (ep.node_count() == 0 || ep.location().empty() || ep.taken() <= 0) return Kept::Failed;
    if (!history.wants(ep.location(), ep.taken())) return Kept::Known;
    HistoryPoint point = make_point(ep, labels, ep.location(), ep.taken(), ep.backend());
    point.closed = closed_folders(ep);
    return history.save(point) ? Kept::Added : Kept::Failed;
}

NodeId find_change(const FileStoreEpoch& ep, const SizeChange& c) {
    if (!c.exists) return kInvalidNode;
    return c.path.empty() ? ep.root() : ep.find_by_path(std::string(ep.name(ep.root())) + '/' + c.path);
}

std::string name_below(const FileStoreEpoch& ep, NodeId top, const SizeChange& c) {
    const std::string key = history_key(ep, top);
    return c.path.substr(key.empty() ? 0 : std::min(c.path.size(), key.size() + 1));
}

} // namespace wtng
