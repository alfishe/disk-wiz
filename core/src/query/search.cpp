// search.cpp — the files that a query names, in any order (doc 06 §3).
//
// The query is understood once; then every file is looked at, in one slice of the columns per thread.
#include "scan/parallel_for.hpp"
#include "wtng/ascii.hpp"
#include "wtng/period.hpp"
#include "wtng/query.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <optional>
#include <string>
#include <thread>

namespace wtng {

namespace {

// '*' and '?' wildcards. Backtracks to the last '*' only, so it is O(pattern * name).
bool match_glob_nocase(std::string_view pattern, std::string_view str) noexcept {
    size_t p = 0, s = 0, star = std::string_view::npos, resume = 0;
    while (s < str.size()) {
        if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            resume = s;
        } else if (p < pattern.size() && (pattern[p] == '?' || ascii_lower(pattern[p]) == ascii_lower(str[s]))) {
            ++p;
            ++s;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            s = ++resume;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') ++p;
    return p == pattern.size();
}

inline bool is_space(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

// Helper to parse size string like ">=100m", "<1gb", "=50k" into bytes
bool parse_size_filter(std::string_view term, std::string& op, uint64_t& out_bytes) {
    if (term.empty()) return false;
    size_t i = 0;
    if (term.substr(0, 2) == ">=") { op = ">="; i = 2; }
    else if (term.substr(0, 2) == "<=") { op = "<="; i = 2; }
    else if (term[0] == '>') { op = ">"; i = 1; }
    else if (term[0] == '<') { op = "<"; i = 1; }
    else if (term[0] == '=') { op = "="; i = 1; }
    else return false;

    std::string_view val_str = term.substr(i);
    char* endptr = nullptr;
    std::string s(val_str);
    double val = std::strtod(s.c_str(), &endptr);
    if (endptr == s.c_str()) {
        return false;
    }
    std::string_view unit = s.c_str() + (endptr - s.c_str());
    while (!unit.empty() && is_space(unit.front())) unit.remove_prefix(1);
    while (!unit.empty() && is_space(unit.back())) unit.remove_suffix(1);

    double factor = 1.0;
    if (!unit.empty()) {
        char u0 = ascii_lower(unit[0]);
        if (u0 == 'g') {
            factor = 1024.0 * 1024.0 * 1024.0;
        } else if (u0 == 'm') {
            factor = 1024.0 * 1024.0;
        } else if (u0 == 'k') {
            factor = 1024.0;
        }
    }
    const double bytes = val * factor;
    if (!(bytes >= 0.0)) out_bytes = 0;                       // negative or NaN
    else if (bytes >= 1.8e19) out_bytes = UINT64_MAX;         // beyond uint64, including "inf"
    else out_bytes = static_cast<uint64_t>(bytes);
    return true;
}

// "age>=365d", "added<6h", "added<7": `word`, an operator and a period (period.hpp); a number alone is days.
bool parse_days_filter(std::string_view word, std::string_view term, std::string& op, double& out_days) {
    if (term.size() <= word.size()) return false;
    for (std::size_t i = 0; i < word.size(); ++i) {
        if (ascii_lower(term[i]) != word[i]) return false;
    }
    std::string_view rest = term.substr(word.size());
    size_t i = 0;
    if (rest.substr(0, 2) == ">=") { op = ">="; i = 2; }
    else if (rest.substr(0, 2) == "<=") { op = "<="; i = 2; }
    else if (rest[0] == '>') { op = ">"; i = 1; }
    else if (rest[0] == '<') { op = "<"; i = 1; }
    else if (rest[0] == '=') { op = "="; i = 1; }
    else return false;

    const auto seconds = parse_period(rest.substr(i));
    if (!seconds) return false;
    out_days = *seconds / 86400.0;
    return true;
}

constexpr std::string_view kIn = "in:";

// The path of `in:path` or `in:"a path"`, where "" stands for a quote. What follows the closing quote belongs to no path.
std::optional<std::string> folder_of(std::string_view word) {
    if (!word.starts_with(kIn)) return std::nullopt;
    word.remove_prefix(kIn.size());
    if (!word.starts_with('"')) return std::string(word);
    std::string path;
    for (std::size_t i = 1; i < word.size(); ++i) {
        if (word[i] == '"' && (i + 1 == word.size() || word[++i] != '"')) break;
        path += word[i];
    }
    return path;
}

// For each directory, whether it or an ancestor is what a term asks for. Filled on demand,
// so a search walks every directory once per term instead of once per file below it.
struct DirHits {
    std::string_view term;             // as it stands in the query: its place there tells it from the others
    std::vector<std::uint8_t> state;   // 0 unknown, 1 no, 2 yes
};

struct PathEvaluator {
    const FileStoreEpoch* epoch;
    NodeId id;
    std::vector<DirHits>* cache;

    // True if a directory above the file (the root included) has `token` in its name.
    bool contains_nocase_search(std::string_view token) const {
        return any_above(token, [&](NodeId dir) { return contains_nocase(epoch->name(dir), token); });
    }

    // True if the file is below the folder `top`, or is that itself.
    bool is_below(std::string_view token, NodeId top) const {
        return top != kInvalidNode && (id == top || any_above(token, [&](NodeId dir) { return dir == top; }));
    }

    template <typename Wanted>
    bool any_above(std::string_view token, Wanted wanted) const {
        DirHits* hits = nullptr;
        for (auto& h : *cache) {
            if (h.term.data() == token.data() && h.term.size() == token.size()) { hits = &h; break; }
        }
        if (!hits) {
            cache->push_back(DirHits{token, std::vector<std::uint8_t>(epoch->node_count(), 0)});
            hits = &cache->back();
        }
        if (id == epoch->root()) return false;

        const NodeId dir = epoch->parent(id);
        std::uint8_t result = 1;
        NodeId curr = dir;
        for (; curr != kInvalidNode; curr = epoch->parent(curr)) {
            if (hits->state[raw(curr)] != 0) { result = hits->state[raw(curr)]; break; }
            if (wanted(curr)) { result = hits->state[raw(curr)] = 2; break; }
            if (curr == epoch->root()) break;
        }
        // Everything between the file and where the walk stopped shares the answer.
        for (NodeId n = dir; n != curr && n != kInvalidNode; n = epoch->parent(n)) hits->state[raw(n)] = result;
        if (curr != kInvalidNode && hits->state[raw(curr)] == 0) hits->state[raw(curr)] = result;
        return result == 2;
    }

    size_t length() const {
        size_t len = 0;
        NodeId curr = id;
        while (curr != epoch->root() && curr != kInvalidNode) {
            len += epoch->name(curr).size() + 1; // +1 for slash
            curr = epoch->parent(curr);
        }
        if (curr == epoch->root() && curr != kInvalidNode) {
            len += epoch->name(curr).size();
        }
        return len;
    }
};

enum class Op { Less, LessEqual, Equal, GreaterEqual, Greater };
std::optional<Op> op_by_name(std::string_view s) {
    if (s == ">=") return Op::GreaterEqual;
    if (s == "<=") return Op::LessEqual;
    if (s == ">") return Op::Greater;
    if (s == "<") return Op::Less;
    if (s == "=") return Op::Equal;
    return std::nullopt;
}
template <typename T>
bool holds(Op op, T value, T wanted) {
    switch (op) {
        case Op::Less:         return value < wanted;
        case Op::LessEqual:    return value <= wanted;
        case Op::Equal:        return value == wanted;
        case Op::GreaterEqual: return value >= wanted;
        case Op::Greater:      return value > wanted;
    }
    return false;
}

// One word of a query, understood once and then asked of every file.
struct Term {
    enum class Kind { Nothing, Everything, Category, App, Inside, Without, Size, Age, AgeAdded, PathLonger, AnyOf, Name, Text };
    struct Choice { std::string_view text; bool glob; };

    Kind kind = Kind::Nothing;
    std::string_view text;              // in the query
    Op op = Op::Equal;
    std::uint64_t number = 0;           // bytes or characters
    double days = 0;
    Category category = Category::Other;
    AppId app = AppId::None;
    std::vector<Choice> choices;
    std::string folder;                 // Inside: its path,
    NodeId top = kInvalidNode;          // and what that is in the snapshot
};

bool is_glob(std::string_view s) { return s.find_first_of("*?") != std::string_view::npos; }

Term understand(std::string_view token) {
    using Kind = Term::Kind;
    Term t;
    t.text = token;
    // What classify() says: cat:builds, app:steam. An unknown name matches nothing.
    if (token.starts_with("cat:")) {
        if (const auto category = category_by_name(token.substr(4))) { t.kind = Kind::Category; t.category = *category; }
        return t;
    }
    if (token.starts_with("app:")) {
        if (const auto app = app_by_name(token.substr(4))) { t.kind = Kind::App; t.app = *app; }
        return t;
    }
    if (auto folder = folder_of(token)) {
        t.kind = Kind::Inside;
        t.folder = std::move(*folder);
        return t;
    }
    if (token[0] == '!') {
        t.text = token.substr(1);
        t.kind = t.text.empty() ? Kind::Everything : Kind::Without;
        return t;
    }
    std::string op;
    if (parse_size_filter(token, op, t.number)) {
        if (const auto known = op_by_name(op)) { t.kind = Kind::Size; t.op = *known; }
        return t;
    }
    // Days since the last change, or since the file appeared here (where that is known).
    const bool by_added = parse_days_filter("added", token, op, t.days);
    if (by_added || parse_days_filter("age", token, op, t.days)) {
        if (const auto known = op_by_name(op)) { t.kind = by_added ? Kind::AgeAdded : Kind::Age; t.op = *known; }
        return t;
    }
    if (constexpr std::string_view kLonger = "pathlen>"; token.starts_with(kLonger)) {
        if (token.size() > kLonger.size()) {
            t.kind = Kind::PathLonger;
            t.number = std::strtoul(std::string(token.substr(kLonger.size())).c_str(), nullptr, 10);
        }
        return t;
    }
    if (token.find('|') != std::string_view::npos) {
        t.kind = Kind::AnyOf;
        for (std::size_t start = 0; start < token.size();) {
            const std::size_t end = std::min(token.find('|', start), token.size());
            if (const auto choice = token.substr(start, end - start); !choice.empty()) t.choices.push_back({choice, is_glob(choice)});
            start = end + 1;
        }
        return t;
    }
    t.kind = is_glob(token) ? Kind::Name : Kind::Text;
    return t;
}

bool matches(const Term& t, const FileStoreEpoch& ep, NodeId id, std::int64_t now, const PathEvaluator& path, const Label* label) {
    const auto age_is = [&](std::int64_t since) { return holds(t.op, (static_cast<double>(now) - static_cast<double>(since)) / 86400.0, t.days); };
    switch (t.kind) {
        case Term::Kind::Nothing:    return false;
        case Term::Kind::Everything: return true;
        case Term::Kind::Category:   return label->category == t.category;
        case Term::Kind::App:        return label->app == t.app;
        case Term::Kind::Inside:     return path.is_below(t.text, t.top);
        case Term::Kind::Without:    return !contains_nocase(ep.name(id), t.text) && !path.contains_nocase_search(t.text);
        case Term::Kind::Size:       return holds(t.op, ep.logical(id), t.number);
        case Term::Kind::Age:        return age_is(ep.mtime(id));
        case Term::Kind::AgeAdded:   return ep.added(id) != 0 && age_is(ep.added(id));
        case Term::Kind::PathLonger: return path.length() > t.number;
        case Term::Kind::AnyOf:
            return std::any_of(t.choices.begin(), t.choices.end(), [&](const Term::Choice& c) {
                return c.glob ? match_glob_nocase(c.text, ep.name(id)) : contains_nocase(ep.name(id), c.text) || path.contains_nocase_search(c.text);
            });
        case Term::Kind::Name:       return match_glob_nocase(t.text, ep.name(id));
        case Term::Kind::Text:       return contains_nocase(ep.name(id), t.text) || path.contains_nocase_search(t.text);
    }
    return false;
}
} // namespace

namespace {

bool about_labels(const Term& t) { return t.kind == Term::Kind::Category || t.kind == Term::Kind::App; }

// A name with its first bytes as a number, which decides most comparisons without a look at the text.
struct NameRank {
    std::uint64_t    start = 0;
    std::string_view name;

    NameRank() = default;
    explicit NameRank(std::string_view n) : name(n) {
        for (std::size_t i = 0; i < 8; ++i) start = start << 8 | (i < n.size() ? static_cast<unsigned char>(n[i]) : 0u);
    }
    bool operator<(const NameRank& o) const { return start != o.start ? start < o.start : name < o.name; }
    bool operator!=(const NameRank& o) const { return start != o.start || name != o.name; }
};

// The first `limit` of `files` by `rank`, a value of each that can be compared. Equal ones by node, so that the
// order is the same every time.
template <typename Rank>
void keep_first(std::vector<NodeId>& files, std::size_t limit, bool ascending, Rank rank) {
    using Value = decltype(rank(NodeId{}));
    std::vector<std::pair<Value, NodeId>> ranked;      // side by side: the columns are far apart in memory
    ranked.reserve(files.size());
    for (const NodeId id : files) ranked.emplace_back(rank(id), id);
    const auto before = [ascending](const auto& a, const auto& b) {
        if (a.first != b.first) return ascending ? a.first < b.first : b.first < a.first;
        return raw(a.second) < raw(b.second);
    };
    if (limit < ranked.size()) {
        std::nth_element(ranked.begin(), ranked.begin() + static_cast<std::ptrdiff_t>(limit), ranked.end(), before);
        ranked.resize(limit);
    }
    std::sort(ranked.begin(), ranked.end(), before);
    files.resize(ranked.size());
    std::transform(ranked.begin(), ranked.end(), files.begin(), [](const auto& r) { return r.second; });
}

} // namespace

std::vector<std::string_view> query_words(std::string_view query) {
    std::vector<std::string_view> words;
    for (std::size_t start = 0; start < query.size();) {
        if (is_space(query[start])) { ++start; continue; }
        std::size_t end = start;
        bool quoted = false;
        // A doubled quote closes and opens again, which comes to the same.
        const bool may_quote = query.substr(start).starts_with(kIn) && query.substr(start + kIn.size()).starts_with('"');
        for (; end < query.size() && (quoted || !is_space(query[end])); ++end) quoted ^= may_quote && query[end] == '"';
        words.push_back(query.substr(start, end - start));
        start = end;
    }
    return words;
}

std::string query_in_folder(std::string_view path) {
    std::string word = std::string(kIn) + '"';
    for (const char c : path) word.append(c == '"' ? 2 : 1, c);
    return word + '"';
}

bool search_needs_labels(std::string_view query) {
    const auto tokens = query_words(query);
    return std::any_of(tokens.begin(), tokens.end(), [](std::string_view t) { return about_labels(understand(t)); });
}

std::optional<std::int64_t> search_period(std::string_view query) {
    std::optional<std::int64_t> shortest;
    for (const std::string_view token : query_words(query)) {
        const Term t = understand(token);
        if (t.kind != Term::Kind::Age && t.kind != Term::Kind::AgeAdded) continue;
        if (t.op != Op::Less && t.op != Op::LessEqual) continue;
        const auto seconds = static_cast<std::int64_t>(std::clamp(t.days, 0.0, 1e6) * 86400);
        if (!shortest || seconds < *shortest) shortest = seconds;
    }
    return shortest;
}

SearchResult search_files(const FileStoreEpoch& ep, const Labels* labels, std::string_view query, std::uint32_t max_results,
                          SortKey key, bool ascending) {
    std::vector<Term> terms;
    for (const std::string_view token : query_words(query)) {
        terms.push_back(understand(token));
        if (Term& t = terms.back(); t.kind == Term::Kind::Inside) t.top = ep.find_by_path(t.folder);
    }
    const std::int64_t now = std::time(nullptr);
    const auto n = ep.node_count();
    if (!labels && (key == SortKey::Category || key == SortKey::App || std::any_of(terms.begin(), terms.end(), about_labels))) return {};

    const auto match_range = [&](std::size_t first, std::size_t last, std::vector<NodeId>& found) {
        std::vector<DirHits> dir_hits;
        for (std::size_t i = first; i < last; ++i) {
            const NodeId id{static_cast<std::uint32_t>(i)};
            if (ep.is_dir(id)) continue;   // files only
            const Label* label = labels ? &(*labels)[i] : nullptr;
            const PathEvaluator path{&ep, id, &dir_hits};
            if (std::all_of(terms.begin(), terms.end(), [&](const Term& t) { return matches(t, ep, id, now, path, label); })) found.push_back(id);
        }
    };

    // Large trees are searched in one slice per thread. The slices are joined in node order, so
    // the result does not depend on how many threads there were.
    constexpr std::size_t kNodesPerThread = 32 * 1024;
    const std::size_t slices = std::clamp<std::size_t>(n / kNodesPerThread, 1, std::clamp(std::thread::hardware_concurrency(), 1u, 8u));
    std::vector<std::vector<NodeId>> found(slices);
    detail::parallel_for(slices, static_cast<unsigned>(slices), [&](std::size_t s) {
        match_range(n * s / slices, n * (s + 1) / slices, found[s]);
    }, 1);

    SearchResult out;
    for (const auto& slice : found) out.files.insert(out.files.end(), slice.begin(), slice.end());
    out.matches = static_cast<std::uint32_t>(out.files.size());
    for (const NodeId id : out.files) out.logical += ep.logical(id);

    const std::size_t limit = max_results > 0 ? max_results : out.files.size();
    switch (key) {
        case SortKey::Name:      keep_first(out.files, limit, ascending, [&](NodeId id) { return NameRank(ep.name(id)); }); break;
        case SortKey::Folders:   // of a file: always none
        case SortKey::Files:     // of a file: always one
        case SortKey::Logical:   keep_first(out.files, limit, ascending, [&](NodeId id) { return ep.logical(id); }); break;
        case SortKey::Allocated: keep_first(out.files, limit, ascending, [&](NodeId id) { return ep.allocated(id); }); break;
        case SortKey::Mtime:     keep_first(out.files, limit, ascending, [&](NodeId id) { return ep.mtime(id); }); break;
        case SortKey::Added:     keep_first(out.files, limit, ascending, [&](NodeId id) { return ep.added(id); }); break;
        case SortKey::Category:  keep_first(out.files, limit, ascending, [&](NodeId id) { return category_text((*labels)[raw(id)], false); }); break;
        case SortKey::App:       keep_first(out.files, limit, ascending, [&](NodeId id) { return app_text((*labels)[raw(id)]); }); break;
    }
    return out;
}

} // namespace wtng
