// classify.hpp — what kind of data a file is and which application it belongs to.
//
// File systems do not record who wrote a file, so this is an attribution by place and name. A
// directory rule names whole path components (`.ollama`, `steamapps/common`) and holds for
// everything below it; the deepest matching directory wins. Files that no directory claims go
// by extension. Every file has exactly one category, so categories add up to the total.
#pragma once

#include "wtng/file_store.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace wtng {

enum class Category : std::uint8_t {
    Video, Audio, Image, Archive, Code, Document, App, Container, Ai, Other,
    Build, Game, Internet, Cache, System, Trash,
};
inline constexpr std::size_t kCategoryCount = 16;

struct CategoryInfo {
    const char* id;      // machine name, also what `cat:` takes
    const char* label;
};
const CategoryInfo& info(Category) noexcept;
// By id or one of the other accepted names ("llm", "docker"); any letter case.
std::optional<Category> category_by_name(std::string_view name) noexcept;

// 0 is "no known application". The ids below apps().size() are the applications of the table. The others are programs
// that no table knows, named by the folder that belongs to them alone (Application Support/Neo4j Desktop, X.app); they
// are given out by classify() as it meets them and mean the same until the process ends. Two folders of one name, also
// if one is that of a known application, are one program.
enum class AppId : std::uint16_t { None = 0 };
struct AppInfo {
    const char* id;      // also what `app:` takes: lower case, without blanks
    const char* label;
};
std::span<const AppInfo> apps() noexcept;      // of the table
std::size_t app_count();              // every id given out so far is below it
const AppInfo& info(AppId) noexcept;
std::optional<AppId> app_by_name(std::string_view id);

struct Label {
    static constexpr std::uint8_t kFromDirectory = 1;  // a directory rule gave the category
    static constexpr std::uint8_t kPlace = 2;          // directories: that rule matched here
    static constexpr std::uint8_t kWhole = 4;          // nothing below can change it

    Category category = Category::Other;
    AppId app = AppId::None;
    std::uint8_t flags = 0;

    bool has(std::uint8_t flag) const noexcept { return (flags & flag) != 0; }
};

// One label per node of the epoch.
using Labels = std::vector<Label>;
using LabelsPtr = std::shared_ptr<const Labels>;
Labels classify(const FileStoreEpoch&);
// The same for one node, without going through the tree. Its kPlace may be that of a directory above.
Label classify(const FileStoreEpoch&, NodeId);
// And for everything directly in `dir`, in the order of children(dir): much faster than one by one.
Labels classify_children(const FileStoreEpoch&, NodeId dir);

// What most of the bytes on disk below a node are; of a file, its own kind.
struct MainKind {
    Category kind = Category::Other;
    std::uint8_t percent = 0;       // of these bytes, rounded down; 0 if there are none
};
std::vector<MainKind> main_kinds(const FileStoreEpoch&, const Labels&);     // of every node
MainKind main_kind(const FileStoreEpoch&, const Labels&, NodeId);           // of one: main_kinds()[node], by what is below it alone

// What a list shows for a node; empty if there is nothing to say. A directory that no rule claims
// holds a mix and has no category of its own.
std::string_view category_text(const Label&, bool is_dir);
std::string_view app_text(const Label&);

// Why a directory has its category: the rule, as text. Empty if no directory rule gave it.
std::string reason(const FileStoreEpoch&, NodeId dir);

// ---- sums ----

struct UsageSum {
    std::uint64_t allocated = 0, logical = 0, files = 0;
    void add(const UsageSum& o) noexcept { allocated += o.allocated; logical += o.logical; files += o.files; }
};
// Of the files that changed in a period, those whose size at its start is known (sizes_before() of history.hpp).
// They count with what they grew by, not with their whole size.
struct ComparedFiles {
    std::uint64_t files = 0;
    std::uint64_t whole = 0;    // what they take now
    std::uint64_t grew = 0;     // what they grew by, which is what the sums have of them; one that shrank has 0
    void add(const ComparedFiles& o) noexcept { files += o.files; whole += o.whole; grew += o.grew; }
};
// Of some files, those that take more on disk than they are long (FileStoreEpoch::beyond_end()), and by how much.
struct BeyondEnd {
    std::uint64_t files = 0, bytes = 0;
    void add(std::uint64_t of_one_file) noexcept {
        if (of_one_file == 0) return;
        ++files;
        bytes += of_one_file;
    }
};
struct UsageApp {
    AppId app;
    UsageSum sum;
};
// The bytes of one category that belong to one directory: all below it that its rule claims,
// or, where files went by their own names, the files directly in it.
struct UsagePlace {
    NodeId node;
    bool by_rule;
    UsageSum sum;
};
struct UsageCategory {
    Category category;
    UsageSum sum;
    std::vector<UsageApp> apps;        // largest first, without AppId::None
    std::vector<UsagePlace> places;    // the largest, at most `max_places`
    std::uint64_t place_count = 0;     // of all
};
// The non-empty categories below `top`, largest first. The places of a category add up to it
// and the categories to the subtree sizes of `top`.
std::vector<UsageCategory> usage_by_category(const FileStoreEpoch&, const Labels&, NodeId top, std::size_t max_places);

// ---- the trash ----

// What was deleted and still takes space.
struct TrashBin {
    NodeId dir;
    UsageSum sum;
    bool complete;   // false if a part of it could not be read, so there may be more
};
// Every trash directory of the snapshot, the largest first; also empty ones.
std::vector<TrashBin> trash_bins(const FileStoreEpoch&, const Labels&);

} // namespace wtng
