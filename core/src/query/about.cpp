// about.cpp — see about.hpp.
#include "wtng/about.hpp"

namespace wtng {

std::string_view meaning(Category c) noexcept {
    switch (c) {
        case Category::Build:     return "Made by a build or a package manager, which usually makes it again.";
        case Category::Cache:     return "Caches, logs and temporary files. Programs usually make them again.";
        case Category::Container: return "Images and disks of containers and virtual machines.";
        case Category::Ai:        return "Models and data of AI programs. They can be large, and are downloaded again if needed.";
        case Category::App:       return "Programs and what they keep for themselves.";
        case Category::System:    return "Belongs to the system.";
        case Category::Trash:     return "Deleted already. The space is free once the trash is emptied.";
        case Category::Other:     return "Neither its place nor its name tells what it is.";
        default:                  return {};
    }
}

About about(const FileStoreEpoch& ep, const Labels& labels, MainKind most, NodeId node, SpentQuery q) {
    About a;
    a.is_dir = ep.is_dir(node);
    a.label = labels[raw(node)];
    a.most = most;
    a.unreadable = has(ep.flags(node), NodeFlags::AccessDenied);
    if (!a.is_dir) {
        a.beyond_end = ep.beyond_end(node);
        const std::int64_t added = ep.added(node);
        const bool appeared = added != 0 && added >= q.since;
        std::optional<std::uint64_t> was;       // what it took at the start of the period, if the history has it
        if (q.before) {
            if (const auto it = q.before->find(raw(node)); it != q.before->end()) was = it->second;
        }
        a.change = appeared && !was ? About::Change::New : appeared || ep.mtime(node) >= q.since ? About::Change::Written : About::Change::None;
        if (was && a.change == About::Change::Written) a.grew = ep.allocated(node) > *was ? ep.allocated(node) - *was : 0;
        return a;
    }
    a.of_one_kind = !category_text(a.label, true).empty();
    q.top = node;
    q.max_files = q.max_heaps = 0;
    const Spent in = spent(ep, labels, q);
    a.sum = in.sum;
    a.beyond_end_inside = in.beyond_end;
    const auto bytes = [](const SpentSum& s) { return s.added.allocated + s.modified.allocated; };
    constexpr std::size_t kNamed = 3;
    const std::uint64_t little = bytes(in.sum) / 50;        // not worth a word
    for (const SpentCategory& c : in.categories) {
        if (a.kinds.size() < kNamed && bytes(c.sum) > little) a.kinds.push_back(c);
    }
    for (const SpentApp& p : in.apps) {
        if (a.programs.size() < kNamed && p.app != AppId::None && bytes(p.sum) > little) a.programs.push_back(p);
    }
    for (const SpentFolder& f : in.folders) {
        if (a.inside.size() == kNamed || bytes(f.sum) <= bytes(in.sum) / 20) break;
        a.inside.push_back(f);
    }
    return a;
}

} // namespace wtng
