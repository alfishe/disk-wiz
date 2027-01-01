// wtng_capi.cpp — thin C++ -> C shim over wtng::Session and wtng::ViewModel.
// Every entry point catches all exceptions and converts them to an error result;
// no exception may cross into C (TDD 00 §7).
// WTNG_CAPI_BUILD is defined by the build system (capi/CMakeLists.txt).
#include "wtng_capi.h"

#include "wtng/about.hpp"
#include "wtng/daily.hpp"
#include "wtng/classify.hpp"
#include "wtng/closed.hpp"
#include "wtng/disk_space.hpp"
#include "wtng/volumes.hpp"
#include "wtng/fs_entry.hpp"
#include "wtng/history.hpp"
#include "wtng/query.hpp"
#include "wtng/recent.hpp"
#include "wtng/session.hpp"
#include "wtng/spent.hpp"
#include "wtng/state_dir.hpp"
#include "wtng/to_trash.hpp"
#include "wtng/viewmodel.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <concepts>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>
#include <new>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

static_assert(WTNG_SORT_NAME == int(wtng::SortKey::Name) && WTNG_SORT_LOGICAL == int(wtng::SortKey::Logical) &&
              WTNG_SORT_ALLOCATED == int(wtng::SortKey::Allocated) && WTNG_SORT_FILES == int(wtng::SortKey::Files) &&
              WTNG_SORT_MTIME == int(wtng::SortKey::Mtime) && WTNG_SORT_ADDED == int(wtng::SortKey::Added) &&
              WTNG_SORT_CATEGORY == int(wtng::SortKey::Category) && WTNG_SORT_APP == int(wtng::SortKey::App) &&
              WTNG_SORT_FOLDERS == int(wtng::SortKey::Folders));

namespace {
// What a wtng_session* points to.
struct Handle {
    wtng::Session session;
    const std::uint64_t number = next_number();     // of the session in this process, from 1
    mutable std::mutex mu;      // the rest
    std::stop_source stop;
    std::int32_t status = WTNG_STATUS_OK;
    std::string error;

    std::stop_token begin() {
        std::lock_guard<std::mutex> lock(mu);
        if (stop.stop_requested()) stop = {};
        return stop.get_token();
    }
    // Also called where memory ran out, so it must not throw: the text may then be missing.
    void end(wtng::ScanError e, const char* detail = "") noexcept {
        std::lock_guard<std::mutex> lock(mu);
        status = e == wtng::ScanError::Ok ? WTNG_STATUS_OK : e == wtng::ScanError::NoCache ? WTNG_STATUS_NO_CACHE
               : e == wtng::ScanError::Cancelled ? WTNG_STATUS_CANCELLED : WTNG_STATUS_FAILED;
        error.clear();
        try {
            if (e != wtng::ScanError::Ok) error = *detail ? detail : wtng::to_string(e);
        } catch (...) {}
    }

private:
    static std::uint64_t next_number() {
        static std::atomic<std::uint64_t> last{0};
        return ++last;
    }
};
Handle*       as_handle(wtng_session* s)       { return reinterpret_cast<Handle*>(s); }
const Handle* as_handle(const wtng_session* s) { return reinterpret_cast<const Handle*>(s); }
wtng::Session*       as_session(wtng_session* s)       { return &as_handle(s)->session; }
const wtng::Session* as_session(const wtng_session* s) { return &as_handle(s)->session; }

// What a wtng_viewmodel* points to.
struct View {
    std::uint64_t snapshot;     // see wtng_vm_snapshot()
    wtng::ViewModel model;

    View(const Handle& session, const wtng::EpochPtr& ep)
        : snapshot(session.number << 32 | (ep->generation() & 0xFFFFFFFFu)), model(ep) {}
};
// What a wtng_found* points to.
struct Found {
    std::uint64_t snapshot;     // of the view that was searched
    wtng::SearchResult result;
};
View*                  as_view(wtng_viewmodel* v)       { return reinterpret_cast<View*>(v); }
const View*            as_view(const wtng_viewmodel* v) { return reinterpret_cast<const View*>(v); }
wtng::ViewModel*       as_vm(wtng_viewmodel* v)       { return &as_view(v)->model; }
const wtng::ViewModel* as_vm(const wtng_viewmodel* v) { return &as_view(v)->model; }

// Helper: fill a wtng_row from a FlatRow + epoch data.
void fill_row(wtng_row& out, const wtng::FlatRow& fr, const wtng::FileStoreEpoch& ep, float pct) {
    auto id = fr.node;
    out.node_id        = wtng::raw(id);
    out.parent_id      = wtng::raw(fr.parent);
    out.logical        = ep.logical(id);
    out.allocated      = ep.allocated(id);
    out.subtree_logical = ep.subtree_logical(id);
    out.subtree_alloc  = ep.subtree_allocated(id);
    out.subtree_files  = ep.subtree_files(id);
    out.subtree_dirs   = ep.subtree_dirs(id) - (ep.is_dir(id) ? 1 : 0);
    out.mtime_unix     = ep.mtime(id);
    out.percent_parent = pct;
    out.flags          = static_cast<uint16_t>(ep.flags(id));
    out.is_dir         = ep.is_dir(id) ? 1 : 0;
    out.is_expanded    = fr.is_expanded ? 1 : 0;
    out.child_count    = static_cast<uint32_t>(ep.children(id).size());
    out.depth          = fr.depth;
    out._pad           = 0;
}

// Helper: fill a wtng_node_info from epoch data.
wtng_node_info make_node_info(const wtng::FileStoreEpoch& ep, wtng::NodeId id) {
    wtng_node_info ni{};
    ni.node_id        = wtng::raw(id);
    ni.parent_id      = wtng::raw(ep.parent(id));
    ni.logical        = ep.logical(id);
    ni.allocated      = ep.allocated(id);
    ni.subtree_logical = ep.subtree_logical(id);
    ni.subtree_alloc  = ep.subtree_allocated(id);
    ni.subtree_files  = ep.subtree_files(id);
    ni.subtree_dirs   = ep.subtree_dirs(id) - (ep.is_dir(id) ? 1 : 0);
    ni.mtime_unix     = ep.mtime(id);
    ni.flags          = static_cast<uint16_t>(ep.flags(id));
    ni.is_dir         = ep.is_dir(id) ? 1 : 0;
    ni.child_count    = static_cast<uint32_t>(ep.children(id).size());
    return ni;
}

// Helper: allocate a C string copy (caller frees with wtng_free_string).
char* dup_string(const std::string& s) {
    char* p = static_cast<char*>(std::malloc(s.size() + 1));
    if (p) { std::memcpy(p, s.c_str(), s.size() + 1); }
    return p;
}
using nlohmann::json;

// Writes JSON text. Not a tree of json values: destroying one allocates, and without memory that would
// end the process.
class Writer {
public:
    Writer& open(char bracket) { comma(); out_ += bracket; first_ = true; return *this; }
    Writer& close(char bracket) { out_ += bracket; first_ = false; return *this; }
    Writer& key(const char* name) { comma(); out_ += '"'; out_ += name; out_ += "\":"; first_ = true; return *this; }
    Writer& value(std::string_view text) {       // names on disk need not be valid UTF-8
        comma();
        out_ += json(std::string(text)).dump(-1, ' ', false, json::error_handler_t::replace);
        return *this;
    }
    Writer& value(const char* text) { return value(std::string_view(text)); }
    Writer& value(bool b) { comma(); out_ += b ? "true" : "false"; return *this; }
    template <std::integral T>
    Writer& value(T number) { comma(); out_ += std::to_string(number); return *this; }
    template <typename T>
    Writer& put(const char* name, const T& v) { return key(name).value(v); }
    char* take() const { return dup_string(out_); }

private:
    void comma() {
        if (!first_) out_ += ',';
        first_ = false;
    }
    std::string out_;
    bool first_ = true;
};

void put_sizes(Writer& w, const wtng::SpentSum& s) {
    w.put("added", s.added.allocated).put("modified", s.modified.allocated).put("files", s.added.files + s.modified.files);
}

wtng::History history_at(const char* dir) { return wtng::History(dir ? wtng::utf8_path(dir) : wtng::history_dir()); }

void put_change(Writer& w, const wtng::FileStoreEpoch& ep, wtng::NodeId top, const wtng::SizeChange& c) {
    const wtng::NodeId node = find_change(ep, c);
    std::string path = ep.path_of(node == wtng::kInvalidNode ? ep.root() : node);
    if (node == wtng::kInvalidNode) {   // gone, or a name that the history could not keep as it is
        if (!path.ends_with('/') && !path.ends_with('\\')) path += '/';
        path += c.path;
    }
    w.open('{').put("node", node == wtng::kInvalidNode ? std::int64_t{-1} : std::int64_t{raw(node)}).put("path", std::string_view(path));
    w.put("name", std::string_view(name_below(ep, top, c)));
    w.put("change", c.change).put("before", c.before).put("now", c.now).put("exists", c.exists).close('}');
}

// What the programs that wrote it usually make again when it is gone; no promise for a single file.
bool recoverable(wtng::Category c) { return c == wtng::Category::Cache || c == wtng::Category::Build; }

} // namespace

extern "C" {

// ---- Session lifecycle ----

const char* wtng_version(void) { return WTNG_VERSION; }

wtng_session* wtng_session_create(void) {
    try {
        return reinterpret_cast<wtng_session*>(new Handle());
    } catch (...) {
        return nullptr;
    }
}

void wtng_session_destroy(wtng_session* session) {
    delete as_handle(session);
}

static void copy_backend(wtng_scan_result& r, const std::string& backend) {
    std::strncpy(r.backend, backend.c_str(), sizeof(r.backend) - 1);
    r.backend[sizeof(r.backend) - 1] = '\0';
}

wtng_scan_result wtng_session_scan(wtng_session* session, const char* root_utf8) {
    wtng_scan_result r{};
    if (!session || !root_utf8) return r;
    try {
        wtng::ScanStats st;
        wtng::ScanOptions opts;
        opts.cancel = as_handle(session)->begin();
        wtng::ScanError err = as_session(session)->scan({ wtng::utf8_path(root_utf8) }, opts, st);
        as_handle(session)->end(err, st.error.c_str());
        if (err != wtng::ScanError::Ok) {
            std::fprintf(stderr, "[CAPI ERROR] wtng_session_scan failed for '%s' with code %d. msg: %s\n",
                         root_utf8, static_cast<int>(err), st.error.c_str());
        }
        r.files = st.files;
        r.dirs = st.dirs;
        r.bytes_logical = st.bytes_logical;
        r.bytes_allocated = st.bytes_allocated;
        r.wall_ms = st.wall_ms;
        r.ok = (err == wtng::ScanError::Ok) ? 1 : 0;
        copy_backend(r, st.backend);
    } catch (const std::exception& e) {
        as_handle(session)->end(wtng::ScanError::Io, e.what());
        std::fprintf(stderr, "[CAPI ERROR] wtng_session_scan caught exception for '%s': %s\n", root_utf8, e.what());
        r.ok = 0;
    } catch (...) {
        as_handle(session)->end(wtng::ScanError::Io);
        std::fprintf(stderr, "[CAPI ERROR] wtng_session_scan caught unknown exception for '%s'\n", root_utf8);
        r.ok = 0;
    }
    return r;
}

wtng_scan_result wtng_session_scan_with_options(wtng_session* session, const char* root_utf8, int use_cache, int cache_only, wtng_progress_cb prog_cb, void* prog_user_data) {
    wtng_scan_result r{};
    if (!session || !root_utf8) return r;
    try {
        wtng::ScanStats st;
        wtng::ScanOptions opts;
        opts.use_cache = (use_cache != 0);
        opts.cache_only = (cache_only != 0);
        opts.prefer_raw = true; // Use fast scanner to get FSEvents checkpoints!
        if (prog_cb) {
            opts.progress_cb = [prog_cb, prog_user_data](uint32_t current, uint32_t total, const char* msg) {
                prog_cb(current, total, msg, prog_user_data);
            };
        }
        opts.cancel = as_handle(session)->begin();
        wtng::ScanError err = as_session(session)->scan({ wtng::utf8_path(root_utf8) }, opts, st);
        as_handle(session)->end(err, st.error.c_str());
        if (err != wtng::ScanError::Ok) {
            std::fprintf(stderr, "[CAPI ERROR] wtng_session_scan_with_options failed for '%s' (use_cache=%d, cache_only=%d) with code %d. msg: %s\n",
                         root_utf8, use_cache, cache_only, static_cast<int>(err), st.error.c_str());
        }
        r.files = st.files;
        r.dirs = st.dirs;
        r.bytes_logical = st.bytes_logical;
        r.bytes_allocated = st.bytes_allocated;
        r.wall_ms = st.wall_ms;
        r.ok = (err == wtng::ScanError::Ok) ? 1 : 0;
        copy_backend(r, st.backend);
    } catch (const std::exception& e) {
        as_handle(session)->end(wtng::ScanError::Io, e.what());
        std::fprintf(stderr, "[CAPI ERROR] wtng_session_scan_with_options caught exception for '%s': %s\n", root_utf8, e.what());
        r.ok = 0;
    } catch (...) {
        as_handle(session)->end(wtng::ScanError::Io);
        std::fprintf(stderr, "[CAPI ERROR] wtng_session_scan_with_options caught unknown exception for '%s'\n", root_utf8);
        r.ok = 0;
    }
    return r;
}

wtng_delta_estimate wtng_session_estimate_delta(wtng_session* session, const char* root_utf8) {
    wtng_delta_estimate est = {};
    if (!session || !root_utf8) return est;
    try {
        wtng::ScanOptions opts;
        opts.use_cache = true;
        wtng::DeltaEstimate de;
        wtng::ScanError err = as_session(session)->estimate_delta({wtng::utf8_path(root_utf8)}, opts, de);
        if (err == wtng::ScanError::Ok) {
            est.events = de.events;
            est.bytes_changed = de.estimated_bytes_changed;
            est.ok = 1;
        }
    } catch (...) {}
    return est;
}

uint32_t wtng_session_catch_up(wtng_session* session, const char* root_utf8, wtng_progress_cb prog_cb, void* prog_user_data) {
    if (!session || !root_utf8) return 0;
    try {
        wtng::ScanOptions opts;
        opts.use_cache = true;
        opts.prefer_raw = true;
        if (prog_cb) {
            opts.progress_cb = [prog_cb, prog_user_data](uint32_t current, uint32_t total, const char* msg) {
                prog_cb(current, total, msg, prog_user_data);
            };
        }
        uint32_t applied = 0;
        opts.cancel = as_handle(session)->begin();
        wtng::ScanStats st;
        wtng::ScanError err = as_session(session)->catch_up({wtng::utf8_path(root_utf8)}, opts, applied, &st);
        as_handle(session)->end(err, st.error.c_str());
        if (err != wtng::ScanError::Ok) {
            std::fprintf(stderr, "[CAPI ERROR] wtng_session_catch_up failed for '%s' with code %d.\n", root_utf8, static_cast<int>(err));
        }
        if (err == wtng::ScanError::Ok) {
            std::fprintf(stderr, "[CAPI INFO] wtng_session_catch_up success for '%s', applied=%u\n", root_utf8, applied);
            return applied;
        }
    } catch (const std::exception& e) {
        as_handle(session)->end(wtng::ScanError::Io, e.what());
        std::fprintf(stderr, "[CAPI ERROR] wtng_session_catch_up exception for '%s': %s\n", root_utf8, e.what());
    } catch (...) {
        as_handle(session)->end(wtng::ScanError::Io);
        std::fprintf(stderr, "[CAPI ERROR] wtng_session_catch_up unknown exception for '%s'\n", root_utf8);
    }
    return 0;
}

void wtng_session_cancel(wtng_session* session) {
    if (!session) return;
    try {
        std::stop_source stop;
        {
            std::lock_guard<std::mutex> lock(as_handle(session)->mu);
            stop = as_handle(session)->stop;
        }
        stop.request_stop();
    } catch (...) {}
}

int32_t wtng_session_status(const wtng_session* session) {
    if (!session) return WTNG_STATUS_FAILED;
    std::lock_guard<std::mutex> lock(as_handle(session)->mu);
    return as_handle(session)->status;
}

char* wtng_session_error(const wtng_session* session) {
    if (!session) return dup_string("no session");
    std::lock_guard<std::mutex> lock(as_handle(session)->mu);
    return dup_string(as_handle(session)->error);
}

uint64_t wtng_session_total_bytes(const wtng_session* session) {
    if (!session) return 0;
    try {
        if (auto ep = as_session(session)->epoch()) return ep->subtree_logical(ep->root());
    } catch (...) {}
    return 0;
}

uint64_t wtng_session_total_files(const wtng_session* session) {
    if (!session) return 0;
    try {
        if (auto ep = as_session(session)->epoch()) return ep->subtree_files(ep->root());
    } catch (...) {}
    return 0;
}

// ---- Node queries ----

wtng_node_info wtng_node_get(const wtng_session* s, uint32_t node_id) {
    wtng_node_info ni{};
    ni.node_id = 0xFFFFFFFFu;
    if (!s) return ni;
    try {
        auto ep = as_session(s)->epoch();
        if (!ep || node_id >= ep->node_count()) return ni;
        return make_node_info(*ep, static_cast<wtng::NodeId>(node_id));
    } catch (...) {}
    return ni;
}

const char* wtng_node_name(const wtng_session* s, uint32_t node_id) {
    if (!s) return "";
    try {
        auto ep = as_session(s)->epoch();
        if (!ep || node_id >= ep->node_count()) return "";
        auto sv = ep->name(static_cast<wtng::NodeId>(node_id));
        // string_view from the NameArena — stable until next scan.
        return sv.empty() ? "" : sv.data();
    } catch (...) {}
    return "";
}

char* wtng_node_path(const wtng_session* s, uint32_t node_id) {
    if (!s) return nullptr;
    try {
        auto ep = as_session(s)->epoch();
        if (!ep || node_id >= ep->node_count()) return nullptr;
        return dup_string(ep->path_of(static_cast<wtng::NodeId>(node_id)));
    } catch (...) {}
    return nullptr;
}

void wtng_free_string(char* str) {
    std::free(str);
}

uint32_t wtng_session_root(const wtng_session* s) {
    if (!s) return 0xFFFFFFFFu;
    try {
        auto ep = as_session(s)->epoch();
        if (!ep) return 0xFFFFFFFFu;
        return wtng::raw(ep->root());
    } catch (...) {}
    return 0xFFFFFFFFu;
}

// ---- ViewModel lifecycle ----

wtng_viewmodel* wtng_vm_create(wtng_session* s) {
    if (!s) return nullptr;
    try {
        auto ep = as_session(s)->epoch();
        if (!ep) return nullptr;
        return reinterpret_cast<wtng_viewmodel*>(new View(*as_handle(s), ep));
    } catch (...) {}
    return nullptr;
}

void wtng_vm_destroy(wtng_viewmodel* vm) {
    delete as_view(vm);
}

uint64_t wtng_vm_snapshot(const wtng_viewmodel* vm) {
    return vm ? as_view(vm)->snapshot : 0;
}

// ---- ViewModel actions ----

void wtng_vm_toggle_expand(wtng_viewmodel* vm, uint32_t node_id) {
    if (!vm) return;
    try { as_vm(vm)->toggle_expand(static_cast<wtng::NodeId>(node_id)); } catch (...) {}
}

void wtng_vm_expand(wtng_viewmodel* vm, uint32_t node_id) {
    if (!vm) return;
    try { as_vm(vm)->expand(static_cast<wtng::NodeId>(node_id)); } catch (...) {}
}

void wtng_vm_collapse(wtng_viewmodel* vm, uint32_t node_id) {
    if (!vm) return;
    try { as_vm(vm)->collapse(static_cast<wtng::NodeId>(node_id)); } catch (...) {}
}

void wtng_vm_set_sort(wtng_viewmodel* vm, int sort_key, int ascending) {
    if (!vm) return;
    try {
        as_vm(vm)->set_sort(static_cast<wtng::SortKey>(sort_key), ascending != 0);
    } catch (...) {}
}

void wtng_vm_set_zoom(wtng_viewmodel* vm, uint32_t node_id) {
    if (!vm) return;
    try { as_vm(vm)->set_zoom(static_cast<wtng::NodeId>(node_id)); } catch (...) {}
}

// ---- ViewModel tree queries ----

uint32_t wtng_vm_total_rows(const wtng_viewmodel* vm) {
    if (!vm) return 0;
    try { return as_vm(vm)->total_rows(); } catch (...) {}
    return 0;
}

uint32_t wtng_vm_row_of(const wtng_viewmodel* vm, uint32_t node_id) {
    if (!vm) return UINT32_MAX;
    try { return as_vm(vm)->row_of(wtng::NodeId{node_id}).value_or(UINT32_MAX); } catch (...) {}
    return UINT32_MAX;
}

uint32_t wtng_vm_largest_children(const wtng_viewmodel* vm, uint32_t node_id, uint32_t* out_ids, uint32_t max_ids) {
    if (!vm || !out_ids) return 0;
    try {
        const wtng::FileStoreEpoch& ep = as_vm(vm)->epoch();
        const wtng::NodeId dir{node_id};
        if (!as_vm(vm)->valid(dir)) return 0;
        const std::vector<wtng::NodeId> first = wtng::largest_children(ep, dir, max_ids);
        std::transform(first.begin(), first.end(), out_ids, [](wtng::NodeId n) { return raw(n); });
        return static_cast<uint32_t>(first.size());
    } catch (...) {}
    return 0;
}

uint32_t wtng_vm_get_rows(const wtng_viewmodel* vm, uint32_t first, uint32_t count,
                          wtng_row* out_rows) {
    if (!vm || !out_rows) return 0;
    try {
        uint32_t actual = 0;
        auto* rows = as_vm(vm)->get_rows(first, count, actual);
        if (!rows) return 0;
        const auto& ep = as_vm(vm)->epoch();
        for (uint32_t i = 0; i < actual; ++i) {
            float pct = as_vm(vm)->row_percent_parent(first + i);
            fill_row(out_rows[i], rows[i], ep, pct);
        }
        return actual;
    } catch (...) {}
    return 0;
}

const char* wtng_vm_row_name(const wtng_viewmodel* vm, uint32_t row_index) {
    if (!vm) return "";
    try {
        auto sv = as_vm(vm)->row_name(row_index);
        return sv.empty() ? "" : sv.data();
    } catch (...) {}
    return "";
}

uint32_t wtng_vm_zoom_root(const wtng_viewmodel* vm) {
    if (!vm) return 0xFFFFFFFFu;
    try { return wtng::raw(as_vm(vm)->zoom_root()); } catch (...) {}
    return 0xFFFFFFFFu;
}

uint32_t wtng_vm_breadcrumb(const wtng_viewmodel* vm, uint32_t* out_ids, uint32_t max_items) {
    if (!vm || !out_ids) return 0;
    try {
        auto bc = as_vm(vm)->breadcrumb();
        uint32_t n = std::min(static_cast<uint32_t>(bc.size()), max_items);
        for (uint32_t i = 0; i < n; ++i)
            out_ids[i] = wtng::raw(bc[i]);
        return n;
    } catch (...) {}
    return 0;
}

// ---- Treemap ----

uint32_t wtng_vm_treemap(const wtng_viewmodel* vm, uint32_t node_id, float width, float height,
                         int max_depth, float min_side,
                         wtng_treemap_rect* out_rects, uint32_t max_rects) {
    if (!vm || !out_rects) return 0;
    try {
        auto rects = as_vm(vm)->treemap(wtng::NodeId{node_id}, width, height, max_depth, min_side, max_rects);
        uint32_t n = std::min(static_cast<uint32_t>(rects.size()), max_rects);
        for (uint32_t i = 0; i < n; ++i) {
            out_rects[i].x = rects[i].x;
            out_rects[i].y = rects[i].y;
            out_rects[i].w = rects[i].w;
            out_rects[i].h = rects[i].h;
            out_rects[i].node_id = wtng::raw(rects[i].node);
            out_rects[i].depth = rects[i].depth;
            out_rects[i].is_dir = rects[i].is_dir ? 1 : 0;
            out_rects[i]._pad = 0;
        }
        return n;
    } catch (...) {}
    return 0;
}

// ---- File View search ----

uint32_t wtng_vm_search(wtng_viewmodel* vm, const char* query_utf8, uint32_t max_results) {
    if (!vm || !query_utf8) return 0;
    try { return as_vm(vm)->search(query_utf8, max_results); } catch (...) {}
    return 0;
}

uint32_t wtng_vm_search_sorted(wtng_viewmodel* vm, const char* query_utf8, uint32_t max_results, int sort_key, int ascending) {
    if (!vm || !query_utf8 || sort_key < WTNG_SORT_NAME || sort_key > WTNG_SORT_FOLDERS) return 0;
    try { return as_vm(vm)->search(query_utf8, max_results, static_cast<wtng::SortKey>(sort_key), ascending != 0); } catch (...) {}
    return 0;
}

wtng_found* wtng_vm_find(const wtng_viewmodel* vm, const char* query_utf8, uint32_t max_results, int sort_key, int ascending) {
    if (!vm || !query_utf8 || sort_key < WTNG_SORT_NAME || sort_key > WTNG_SORT_FOLDERS) return nullptr;
    try {
        return reinterpret_cast<wtng_found*>(new Found{as_view(vm)->snapshot,
            as_vm(vm)->find(query_utf8, max_results, static_cast<wtng::SortKey>(sort_key), ascending != 0)});
    } catch (...) {}
    return nullptr;
}

uint32_t wtng_vm_show_found(wtng_viewmodel* vm, wtng_found* found) {
    const std::unique_ptr<Found> f(reinterpret_cast<Found*>(found));
    if (!vm || !f || f->snapshot != as_view(vm)->snapshot) return 0xFFFFFFFFu;
    as_vm(vm)->show(std::move(f->result));
    return as_vm(vm)->search_total();
}

void wtng_found_free(wtng_found* found) { delete reinterpret_cast<Found*>(found); }

void wtng_vm_search_clear(wtng_viewmodel* vm) {
    if (!vm) return;
    try { as_vm(vm)->search_clear(); } catch (...) {}
}

uint32_t wtng_vm_search_matches(const wtng_viewmodel* vm) {
    return vm ? as_vm(vm)->search_matches() : 0;
}

uint64_t wtng_vm_search_matches_logical(const wtng_viewmodel* vm) {
    return vm ? as_vm(vm)->search_matches_logical() : 0;
}

uint32_t wtng_vm_search_total(const wtng_viewmodel* vm) {
    if (!vm) return 0;
    try { return as_vm(vm)->search_total(); } catch (...) {}
    return 0;
}

uint64_t wtng_vm_search_total_logical(const wtng_viewmodel* vm) {
    if (!vm) return 0;
    try { return as_vm(vm)->search_total_logical(); } catch (...) {}
    return 0;
}

uint32_t wtng_vm_search_get_rows(const wtng_viewmodel* vm, uint32_t first, uint32_t count,
                                 wtng_row* out_rows) {
    if (!vm || !out_rows) return 0;
    try {
        uint32_t actual = 0;
        auto* rows = as_vm(vm)->search_get_rows(first, count, actual);
        if (!rows) return 0;
        const auto& ep = as_vm(vm)->epoch();
        for (uint32_t i = 0; i < actual; ++i) {
            fill_row(out_rows[i], rows[i], ep, 0.0f);
        }
        return actual;
    } catch (...) {}
    return 0;
}

const char* wtng_vm_search_row_name(const wtng_viewmodel* vm, uint32_t index) {
    if (!vm) return "";
    try {
        auto sv = as_vm(vm)->search_row_name(index);
        return sv.empty() ? "" : sv.data();
    } catch (...) {}
    return "";
}

char* wtng_vm_search_row_path(const wtng_viewmodel* vm, uint32_t index) {
    if (!vm) return nullptr;
    try {
        auto s = as_vm(vm)->search_row_path(index);
        return s.empty() ? nullptr : dup_string(s);
    } catch (...) {}
    return nullptr;
}

// ---- Insights ----

uint32_t wtng_vm_insight_count(const wtng_viewmodel* vm, int insight_type) {
    if (!vm) return 0;
    try {
        return as_vm(vm)->insight_count(static_cast<wtng::InsightType>(insight_type));
    } catch (...) {}
    return 0;
}

uint32_t wtng_vm_insight_get(const wtng_viewmodel* vm, int insight_type,
                             wtng_category_stat* out, uint32_t max_items) {
    if (!vm || !out) return 0;
    try {
        const auto& stats = as_vm(vm)->insight(static_cast<wtng::InsightType>(insight_type));
        uint32_t n = std::min(static_cast<uint32_t>(stats.size()), max_items);
        for (uint32_t i = 0; i < n; ++i) {
            out[i].bytes   = stats[i].bytes;
            out[i].files   = stats[i].files;
            out[i].percent = stats[i].percent;
        }
        return n;
    } catch (...) {}
    return 0;
}

const char* wtng_vm_insight_name(const wtng_viewmodel* vm, int insight_type, uint32_t index) {
    if (!vm) return "";
    try {
        const auto& stats = as_vm(vm)->insight(static_cast<wtng::InsightType>(insight_type));
        if (index >= stats.size()) return "";
        return stats[index].label.c_str();
    } catch (...) {}
    return "";
}

const char* wtng_vm_insight_query(const wtng_viewmodel* vm, int insight_type, uint32_t index) {
    if (!vm) return "";
    try {
        const auto& stats = as_vm(vm)->insight(static_cast<wtng::InsightType>(insight_type));
        if (index < stats.size()) return stats[index].query.c_str();
    } catch (...) {}
    return "";
}

// ---- Selection ----

void wtng_vm_select(wtng_viewmodel* vm, uint32_t node_id) {
    if (!vm) return;
    try { as_vm(vm)->select(static_cast<wtng::NodeId>(node_id)); } catch (...) {}
}

wtng_node_info wtng_vm_selected(const wtng_viewmodel* vm) {
    wtng_node_info ni{};
    ni.node_id = 0xFFFFFFFFu;
    if (!vm) return ni;
    try {
        auto sel = as_vm(vm)->selected();
        if (sel == wtng::kInvalidNode) return ni;
        return make_node_info(as_vm(vm)->epoch(), sel);
    } catch (...) {}
    return ni;
}

// ---- Content Detection ----

static wtng_app_tag best_tag(const wtng::FileStoreEpoch& ep, wtng::NodeId nid, const wtng::Label& label) {
    wtng_app_tag result{};
    if (label.app == wtng::AppId::None) return result;
    result.app_id     = wtng::info(label.app).id;
    result.app_label  = wtng::info(label.app).label;
    result.confidence = ep.is_dir(nid) || label.has(wtng::Label::kFromDirectory) ? WTNG_CONFIDENCE_HIGH : WTNG_CONFIDENCE_MEDIUM;
    return result;
}

uint32_t wtng_node_detect_content(const wtng_session* s, uint32_t node_id,
                                   wtng_app_tag* out_tags, uint32_t max_tags) {
    if (!s || !out_tags || max_tags == 0) return 0;
    try {
        auto ep = as_session(s)->epoch();
        if (!ep || node_id >= ep->node_count()) return 0;
        out_tags[0] = best_tag(*ep, static_cast<wtng::NodeId>(node_id), wtng::classify(*ep, static_cast<wtng::NodeId>(node_id)));
        return out_tags[0].app_id ? 1 : 0;
    } catch (...) {}
    return 0;
}

wtng_app_tag wtng_node_detect_best(const wtng_session* s, uint32_t node_id) {
    if (!s) return {};
    try {
        auto ep = as_session(s)->epoch();
        if (!ep || node_id >= ep->node_count()) return {};
        return best_tag(*ep, static_cast<wtng::NodeId>(node_id), wtng::classify(*ep, static_cast<wtng::NodeId>(node_id)));
    } catch (...) {}
    return {};
}

// ---- Node queries against a ViewModel's own snapshot ----

namespace {

// `history`: where to look for what the files took at the start of the period; none for whole sizes.
// The period and the filters; false if it names a kind or a program that is not known.
bool period_of(const wtng_spent_query& query, wtng::SpentQuery& q) {
    q.since = query.since;
    q.until = query.until;
    q.day = query.day;
    if (query.only_day >= 0) q.only_day = static_cast<std::uint32_t>(query.only_day);
    if (query.category) {
        q.category = wtng::category_by_name(query.category);
        if (!q.category) return false;
    }
    if (query.app) {
        q.app = *query.app ? wtng::app_by_name(query.app) : wtng::AppId::None;
        if (!q.app) return false;
    }
    return true;
}

char* spent_answer(const wtng_viewmodel* vm, const wtng_spent_query* query, const wtng::History* history) {
    if (!vm || !query) return nullptr;
    try {
        const wtng::ViewModel& view = *as_vm(vm);
        const wtng::FileStoreEpoch& ep = view.epoch();
        wtng::SpentQuery q;
        q.top = wtng::NodeId{query->node};
        q.max_files = query->max_files;
        q.max_heaps = std::min<std::size_t>(q.max_heaps, q.max_files);
        if (!period_of(*query, q)) return nullptr;
        if (raw(q.top) >= ep.node_count() || !ep.is_dir(q.top)) return nullptr;

        const wtng::Labels& labels = view.labels();
        const auto earlier = history ? wtng::sizes_at(*history, ep, q.since) : std::nullopt;
        if (earlier) q.before = &earlier->sizes;
        const wtng::Spent found = wtng::spent(ep, labels, q);
        Writer w;
        w.open('{');
        w.put("added", found.sum.added.allocated).put("added_files", found.sum.added.files);
        w.put("modified", found.sum.modified.allocated).put("modified_files", found.sum.modified.files);
        w.put("file_count", found.file_count);
        if (earlier && found.sum.compared.files > 0) {
            const wtng::ComparedFiles& c = found.sum.compared;
            w.key("compared").open('{').put("files", c.files).put("whole", c.whole).put("grew", c.grew).put("since_unix", earlier->taken).close('}');
        }
        if (found.beyond_end.files > 0) {
            w.key("beyond_end").open('{').put("files", found.beyond_end.files).put("bytes", found.beyond_end.bytes).close('}');
        }
        w.key("categories").open('[');
        for (const auto& c : found.categories) {
            w.open('{').put("id", info(c.category).id).put("label", info(c.category).label).put("recoverable", recoverable(c.category));
            put_sizes(w, c.sum);
            w.close('}');
        }
        w.close(']').key("apps").open('[');
        for (const auto& a : found.apps) {
            const bool known = a.app != wtng::AppId::None;
            w.open('{').put("id", known ? info(a.app).id : "").put("label", known ? info(a.app).label : "");
            put_sizes(w, a.sum);
            w.close('}');
        }
        w.close(']').key("small_apps").open('{').put("count", static_cast<std::uint64_t>(found.small_apps));
        put_sizes(w, found.small_apps_sum);
        w.close('}').key("days").open('[');
        for (const auto& day : found.days) w.open('{').put("added", day.allocated).put("files", day.files).close('}');
        w.close(']').key("folders").open('[');
        for (const auto& f : found.folders) {
            const wtng::Label& label = labels[raw(f.dir)];
            const bool one_kind = label.has(wtng::Label::kFromDirectory);
            w.open('{').put("node", raw(f.dir)).put("name", ep.name(f.dir)).put("path", std::string_view(ep.path_of(f.dir)));
            w.put("category", one_kind ? info(label.category).id : "");
            w.put("recoverable", one_kind && recoverable(label.category));
            put_sizes(w, f.sum);
            w.close('}');
        }
        w.close(']').key("heaps").open('[');
        for (const auto& h : found.heaps) {
            const std::uint64_t all = h.sum.added.allocated + h.sum.modified.allocated;
            w.open('{').put("node", raw(h.dir)).put("name", ep.name(h.dir)).put("path", std::string_view(ep.path_of(h.dir)));
            w.put("category", info(h.main).id).put("mixed", h.main_bytes < all - all / 20).put("last_unix", h.last);
            put_sizes(w, h.sum);
            w.close('}');
        }
        w.close(']').key("files").open('[');
        for (const auto& f : found.files) {
            const wtng::Label& label = labels[raw(f.file)];
            w.open('{').put("node", raw(f.file)).put("name", ep.name(f.file)).put("path", std::string_view(ep.path_of(f.file)));
            w.put("size", ep.allocated(f.file)).put("is_new", f.added).put("added_unix", ep.added(f.file)).put("mtime_unix", ep.mtime(f.file));
            if (f.compared) w.put("grew", f.counted);
            if (const std::uint64_t beyond = ep.beyond_end(f.file)) w.put("beyond_end", beyond);
            w.put("category", info(label.category).id).put("app", label.app == wtng::AppId::None ? "" : info(label.app).label);
            w.put("recoverable", recoverable(label.category)).close('}');
        }
        w.close(']').close('}');
        return w.take();
    } catch (...) {}
    return nullptr;
}

} // namespace

char* wtng_vm_spent(const wtng_viewmodel* vm, const wtng_spent_query* query) { return spent_answer(vm, query, nullptr); }

char* wtng_vm_spent_since(const wtng_viewmodel* vm, const char* history_dir_utf8, const wtng_spent_query* query) {
    try {
        const wtng::History history = history_at(history_dir_utf8);
        return spent_answer(vm, query, &history);
    } catch (...) {}
    return nullptr;
}

char* wtng_vm_about(const wtng_viewmodel* vm, const char* history_dir_utf8, uint32_t node_id, const wtng_spent_query* query) {
    if (!vm || !query) return nullptr;
    try {
        const wtng::ViewModel& view = *as_vm(vm);
        const wtng::FileStoreEpoch& ep = view.epoch();
        const wtng::NodeId node{node_id};
        wtng::SpentQuery q;
        if (node_id >= ep.node_count() || !period_of(*query, q)) return nullptr;
        const wtng::Labels& labels = view.labels();
        const wtng::History history = history_at(history_dir_utf8);
        const auto earlier = wtng::sizes_at(history, ep, q.since);
        if (earlier) q.before = &earlier->sizes;
        const wtng::About a = wtng::about(ep, labels, wtng::main_kind(ep, labels, node), node, q);

        // A folder that no rule gives to one kind holds a mix: it has no kind of its own, only what most of it is.
        const bool mixed = a.is_dir && !a.of_one_kind;
        const wtng::Category kind = mixed ? a.most.kind : a.label.category;
        const bool known = a.label.app != wtng::AppId::None;
        Writer w;
        w.open('{').put("node", node_id).put("name", ep.name(node)).put("path", std::string_view(ep.path_of(node)));
        w.put("is_dir", a.is_dir).put("unreadable", a.unreadable);
        w.put("category", info(kind).id).put("label", info(kind).label).put("meaning", wtng::meaning(kind));
        w.put("one_kind", !mixed).put("percent", mixed ? std::uint32_t{a.most.percent} : std::uint32_t{100});
        w.put("app", known ? info(a.label.app).id : "").put("app_label", known ? info(a.label.app).label : "");
        if (!a.is_dir) {
            w.put("size", ep.allocated(node)).put("added_unix", ep.added(node)).put("mtime_unix", ep.mtime(node));
            w.put("change", a.change == wtng::About::Change::New ? "added" : a.change == wtng::About::Change::Written ? "modified" : "none");
            if (a.grew && earlier) w.put("grew", *a.grew).put("compared_unix", earlier->taken);
            if (a.beyond_end) w.put("beyond_end", a.beyond_end);
        } else {
            w.put("size", ep.subtree_allocated(node)).put("files", ep.subtree_files(node));
            w.put("added", a.sum.added.allocated).put("added_files", a.sum.added.files);
            w.put("modified", a.sum.modified.allocated).put("modified_files", a.sum.modified.files);
            if (a.beyond_end_inside.files > 0) {
                w.key("beyond_end_inside").open('{').put("files", a.beyond_end_inside.files).put("bytes", a.beyond_end_inside.bytes).close('}');
            }
            w.key("categories").open('[');
            for (const auto& c : a.kinds) {
                w.open('{').put("id", info(c.category).id).put("label", info(c.category).label);
                put_sizes(w, c.sum);
                w.close('}');
            }
            w.close(']').key("apps").open('[');
            for (const auto& p : a.programs) {
                w.open('{').put("id", info(p.app).id).put("label", info(p.app).label);
                put_sizes(w, p.sum);
                w.close('}');
            }
            w.close(']').key("inside").open('[');
            for (const auto& f : a.inside) {
                w.open('{').put("node", raw(f.dir)).put("name", ep.name(f.dir));
                put_sizes(w, f.sum);
                w.close('}');
            }
            w.close(']');
        }
        w.close('}');
        return w.take();
    } catch (...) {}
    return nullptr;
}

char* wtng_vm_closed(const wtng_viewmodel* vm, uint32_t max_folders) {
    if (!vm) return nullptr;
    try {
        const wtng::FileStoreEpoch& ep = as_vm(vm)->epoch();
        const std::vector<wtng::NodeId> closed = wtng::unreadable_folders(ep);
        const std::vector<wtng::WhyClosed> reasons = wtng::reasons_now(ep, closed);
        Writer w;
        w.open('{').put("count", std::uint64_t{closed.size()}).key("reasons").open('[');
        for (std::size_t i = 0; i < wtng::kWhyClosedCount; ++i) {
            const auto why = static_cast<wtng::WhyClosed>(i);
            const auto count = static_cast<std::uint64_t>(std::count(reasons.begin(), reasons.end(), why));
            if (count) w.open('{').put("id", wtng::id_of(why)).put("count", count).put("text", wtng::in_words(why, true)).close('}');
        }
        w.close(']').key("folders").open('[');
        for (std::size_t i = 0; i < std::min<std::size_t>(reasons.size(), max_folders); ++i) {
            w.open('{').put("node", raw(closed[i])).put("path", std::string_view(wtng::to_utf8(wtng::place_on_disk(ep, closed[i]))));
            w.put("reason", wtng::id_of(reasons[i])).close('}');
        }
        w.close(']').close('}');
        return w.take();
    } catch (...) {}
    return nullptr;
}

char* wtng_vm_trash(const wtng_viewmodel* vm) {
    if (!vm) return nullptr;
    try {
        const wtng::ViewModel& view = *as_vm(vm);
        const auto bins = wtng::trash_bins(view.epoch(), view.labels());
        wtng::UsageSum all;
        bool complete = true;
        for (const wtng::TrashBin& bin : bins) {
            all.add(bin.sum);
            complete = complete && bin.complete;
        }
        Writer w;
        w.open('{').put("bytes", all.allocated).put("files", all.files).put("complete", complete).key("bins").open('[');
        for (const wtng::TrashBin& bin : bins) {
            w.open('{').put("node", raw(bin.dir)).put("path", std::string_view(view.epoch().path_of(bin.dir)));
            w.put("bytes", bin.sum.allocated).put("files", bin.sum.files).put("complete", bin.complete).close('}');
        }
        w.close(']').close('}');
        return w.take();
    } catch (...) {}
    return nullptr;
}

char* wtng_vm_space(const wtng_viewmodel* vm) {
    if (!vm) return nullptr;
    try {
        const wtng::FileStoreEpoch& ep = as_vm(vm)->epoch();
        if (ep.node_count() == 0 || ep.location().empty()) return nullptr;
        const auto space = wtng::disk_space(wtng::utf8_path(ep.location()));
        if (!space) return nullptr;
        const std::uint64_t files = ep.subtree_allocated(ep.root());
        Writer w;
        w.open('{').put("total", space->total).put("free", space->free).put("files", files);
        w.put("whole", space->whole).put("unseen", space->unseen(files));
        std::uint64_t named = 0;
        w.key("hidden").open('[');
        if (space->whole) {
            for (const wtng::Hidden& h : wtng::hidden_on_disk(wtng::utf8_path(ep.location()), ep.backend().starts_with("ntfs-mft"))) {
                w.value(std::string_view(wtng::in_words(h)));
                if (!h.among_files) named += h.bytes;
            }
        }
        w.close(']').put("unseen_named", std::min(named, space->unseen(files)));
        w.key("swap").open('{').put("bytes", space->swap_bytes(true) + space->swap_bytes(false));
        w.put("outside", space->swap_bytes(false)).key("files").open('[');
        for (const wtng::SwapFile& f : space->swap) {
            w.open('{').put("path", std::string_view(f.path)).put("bytes", f.bytes).put("listed", f.listed).close('}');
        }
        w.close(']').close('}').close('}');
        return w.take();
    } catch (...) {}
    return nullptr;
}

int32_t wtng_disk_size(const char* path_utf8, uint64_t* total, uint64_t* free_bytes, uint64_t* available) {
    if (!path_utf8) return 0;
    try {
        const auto size = wtng::disk_size(wtng::utf8_path(path_utf8));
        if (!size) return 0;
        if (total) *total = size->total;
        if (free_bytes) *free_bytes = size->free;
        if (available) *available = size->available;
        return 1;
    } catch (...) {}
    return 0;
}

char* wtng_volumes(void) {
    try {
        Writer w;
        w.open('[');
        for (const wtng::Volume& v : wtng::volumes()) {
            w.open('{').put("path", std::string_view(v.path)).put("label", std::string_view(v.label));
            w.put("file_system", std::string_view(v.file_system)).put("total", v.total).put("free", v.free);
            w.put("available", v.available).put("network", v.network).put("ready", v.ready).close('}');
        }
        w.close(']');
        return w.take();
    } catch (...) {}
    return nullptr;
}

int32_t wtng_session_trash(wtng_session* session, const wtng_viewmodel* vm, uint32_t node_id, char** problem) {
    if (problem) *problem = nullptr;
    if (!session || !vm) return 0;
    try {
        const wtng::Trashed result = as_session(session)->trash(as_vm(vm)->epoch(), wtng::NodeId{node_id});
        if (result.ok) return 1;
        if (problem) *problem = dup_string(result.problem);
    } catch (...) {}
    return 0;
}

int32_t wtng_daily(const char* root_utf8) {
    if (!root_utf8) return 0;
    try {
        const auto roots = wtng::daily_of_the_user(/*console=*/false).roots();
        return std::find(roots.begin(), roots.end(), wtng::daily_root(wtng::utf8_path(root_utf8))) != roots.end();
    } catch (...) {}
    return 0;
}

int32_t wtng_set_daily(const char* root_utf8, int32_t on, char** problem) {
    if (problem) *problem = nullptr;
    if (!root_utf8) return 0;
    try {
        const std::string why = wtng::switch_daily(wtng::utf8_path(root_utf8), on != 0);
        if (why.empty()) return 1;
        if (problem) *problem = dup_string(why);
    } catch (...) {}
    return 0;
}

int32_t wtng_daily_run(void) { return wtng::run_daily(); }

char* wtng_vm_node_location(const wtng_viewmodel* vm, uint32_t node_id) {
    if (!vm) return nullptr;
    try {
        const auto id = static_cast<wtng::NodeId>(node_id);
        if (as_vm(vm)->valid(id) && !as_vm(vm)->epoch().location().empty()) return dup_string(wtng::to_utf8(wtng::place_on_disk(as_vm(vm)->epoch(), id)));
    } catch (...) {}
    return nullptr;
}

int32_t wtng_vm_remember(const wtng_viewmodel* vm, const char* history_dir_utf8) {
    if (!vm) return -1;
    try {
        const wtng::ViewModel& view = *as_vm(vm);
        const wtng::FileStoreEpoch& ep = view.epoch();
        switch (wtng::remember(history_at(history_dir_utf8), ep, view.labels())) {
            case wtng::Kept::Added: return 1;
            case wtng::Kept::Known: return 0;
            case wtng::Kept::Failed: break;
        }
    } catch (...) {}
    return -1;
}

char* wtng_vm_growth(const wtng_viewmodel* vm, const char* history_dir_utf8, const wtng_growth_query* query) {
    if (!vm || !query || query->max_places < 1 || query->max_places > 1000) return nullptr;
    try {
        const wtng::ViewModel& view = *as_vm(vm);
        const wtng::FileStoreEpoch& ep = view.epoch();
        const wtng::NodeId top{query->node};
        if (query->node >= ep.node_count() || !ep.is_dir(top)) return nullptr;
        const auto found = changes_since(history_at(history_dir_utf8), ep, view.labels(), top, query->since, query->max_places);
        Writer w;
        if (!found) return w.open('{').put("from", 0).close('}').take();
        w.open('{').put("from", found->from).put("to", found->to).put("late", found->late);
        w.put("other_backend", found->other_backend).put("before", found->growth.before).put("now", found->growth.now);
        w.put("smallest_file", found->smallest_file).key("places").open('[');
        for (const wtng::SizeChange& c : found->growth.places) put_change(w, ep, top, c);
        w.close(']');
        const auto put_files = [&](const char* list, const char* count, const char* sum, const std::vector<wtng::SizeChange>& files) {
            std::int64_t bytes = 0;
            for (const wtng::SizeChange& c : files) bytes += c.change;
            w.key(list).open('[');
            for (std::size_t i = 0; i < files.size() && i < query->max_files; ++i) put_change(w, ep, top, files[i]);
            w.close(']').put(count, files.size()).put(sum, bytes);
        };
        put_files("grew", "grew_count", "grew_bytes", found->grew);
        put_files("shrank", "shrank_count", "shrank_bytes", found->shrank);
        w.key("categories").open('[');
        for (const auto& [category, by] : found->categories) {
            w.open('{').put("id", info(category).id).put("label", info(category).label).put("change", by).close('}');
        }
        return w.close(']').close('}').take();
    } catch (...) {}
    return nullptr;
}

wtng_node_info wtng_vm_node_get(const wtng_viewmodel* vm, uint32_t node_id) {
    wtng_node_info ni{};
    ni.node_id = 0xFFFFFFFFu;
    if (!vm) return ni;
    try {
        const auto id = static_cast<wtng::NodeId>(node_id);
        if (as_vm(vm)->valid(id)) return make_node_info(as_vm(vm)->epoch(), id);
    } catch (...) {}
    return ni;
}

const char* wtng_vm_node_name(const wtng_viewmodel* vm, uint32_t node_id) {
    if (!vm) return "";
    try {
        const auto id = static_cast<wtng::NodeId>(node_id);
        if (!as_vm(vm)->valid(id)) return "";
        auto sv = as_vm(vm)->epoch().name(id);
        return sv.empty() ? "" : sv.data();
    } catch (...) {}
    return "";
}

char* wtng_vm_node_path(const wtng_viewmodel* vm, uint32_t node_id) {
    if (!vm) return nullptr;
    try {
        const auto id = static_cast<wtng::NodeId>(node_id);
        if (as_vm(vm)->valid(id)) return dup_string(as_vm(vm)->epoch().path_of(id));
    } catch (...) {}
    return nullptr;
}

wtng_app_tag wtng_vm_node_detect_best(const wtng_viewmodel* vm, uint32_t node_id) {
    if (!vm) return {};
    try {
        const auto id = static_cast<wtng::NodeId>(node_id);
        if (as_vm(vm)->valid(id)) return best_tag(as_vm(vm)->epoch(), id, as_vm(vm)->label(id));
    } catch (...) {}
    return {};
}

const char* wtng_vm_node_category(const wtng_viewmodel* vm, uint32_t node_id) {
    if (!vm) return "";
    try {
        const auto id = static_cast<wtng::NodeId>(node_id);
        if (as_vm(vm)->valid(id)) return wtng::info(as_vm(vm)->label(id).category).id;
    } catch (...) {}
    return "";
}

int64_t wtng_vm_node_added(const wtng_viewmodel* vm, uint32_t node_id) {
    if (!vm) return 0;
    const auto id = static_cast<wtng::NodeId>(node_id);
    return as_vm(vm)->valid(id) ? int64_t{as_vm(vm)->epoch().added(id)} : 0;
}

} // extern "C"
