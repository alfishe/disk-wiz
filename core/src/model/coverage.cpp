// coverage.cpp — see coverage.hpp.
#include "wtng/coverage.hpp"

#include "wtng/ascii.hpp"

#include <algorithm>
#include <string_view>
#include <unordered_map>

namespace wtng {
namespace {

std::vector<CoveragePlace> places(const FileStoreEpoch& ep, NodeId top, const std::vector<std::uint64_t>& below, std::size_t most, std::uint64_t parts) {
    std::vector<CoveragePlace> out;
    const std::uint64_t whole = below[raw(top)];
    const std::uint64_t least = std::max<std::uint64_t>(1, whole / std::max<std::uint64_t>(1, parts));
    if (whole == 0) return out;
    std::vector<NodeId> open{top};
    while (!open.empty()) {
        const NodeId dir = open.back();
        open.pop_back();
        const std::uint64_t here = below[raw(dir)];
        std::uint64_t taken = 0;
        std::vector<NodeId> large;
        for (const NodeId kid : ep.children(dir)) {
            if (ep.is_dir(kid) && below[raw(kid)] >= least) large.push_back(kid);
        }
        // The large directories below are looked into; what lies beside them is of this one, if it is much.
        for (const NodeId kid : large) {
            open.push_back(kid);
            taken += below[raw(kid)];
        }
        if (here - taken >= least) out.push_back({dir, here - taken});
    }
    std::sort(out.begin(), out.end(), [](const CoveragePlace& a, const CoveragePlace& b) { return a.bytes != b.bytes ? a.bytes > b.bytes : raw(a.dir) < raw(b.dir); });
    if (out.size() > most) out.resize(most);
    return out;
}

// "gz" of "a.tar.GZ"; nothing for a name without a dot, with the dot in front only, or with an ending that is too long
// to be one.
std::string ending_of(std::string_view name) {
    constexpr std::size_t kLongest = 12;
    const auto dot = name.rfind('.');
    if (dot == std::string_view::npos || dot == 0 || name.size() - dot - 1 > kLongest) return {};     // "a." has an empty one
    std::string out(name.substr(dot + 1));
    std::transform(out.begin(), out.end(), out.begin(), [](char c) { return ascii_lower(c); });
    return out;
}

} // namespace

Coverage coverage(const FileStoreEpoch& ep, const Labels& labels, std::int64_t since, std::size_t most, std::uint64_t parts, NodeId top) {
    Coverage out;
    const std::size_t n = ep.node_count();
    if (n == 0 || labels.size() < n) return out;
    if (top == kInvalidNode) top = ep.root();
    if (raw(top) >= n || !ep.is_dir(top)) return out;
    std::vector<std::uint64_t> no_program(n, 0), other(n, 0);
    std::unordered_map<std::string, std::uint64_t> endings;
    std::vector<NodeId> open{top};
    std::vector<NodeId> files;
    while (!open.empty()) {
        const NodeId dir = open.back();
        open.pop_back();
        for (const NodeId kid : ep.children(dir)) (ep.is_dir(kid) ? open : files).push_back(kid);
    }
    for (const NodeId node : files) {
        const std::uint32_t i = raw(node);
        const std::uint64_t bytes = ep.allocated(node);
        if (bytes == 0) continue;
        // What is of the system has an owner, the system.
        const bool unnamed = labels[i].app == AppId::None && labels[i].category != Category::System, unkind = labels[i].category == Category::Other;
        for (CoverageSum* sum : {&out.all, ep.mtime(node) >= since ? &out.recent : nullptr}) {
            if (!sum) continue;
            sum->bytes += bytes;
            if (unnamed) sum->no_program += bytes;
            if (unkind) sum->other += bytes;
            if (unnamed && unkind) sum->neither += bytes;
        }
        if (!unnamed && !unkind) continue;
        if (unkind) endings[ending_of(ep.name(node))] += bytes;
        // Up to the top, which every file here is below.
        for (NodeId at = node; at != top;) {
            at = ep.parent(at);
            if (unnamed) no_program[raw(at)] += bytes;
            if (unkind) other[raw(at)] += bytes;
        }
    }
    out.no_program = places(ep, top, no_program, most, parts);
    out.other = places(ep, top, other, most, parts);
    out.other_endings.assign(endings.begin(), endings.end());
    std::sort(out.other_endings.begin(), out.other_endings.end(), [](const auto& a, const auto& b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
    if (out.other_endings.size() > most) out.other_endings.resize(most);
    return out;
}

} // namespace wtng
