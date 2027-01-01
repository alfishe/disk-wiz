/* wtng_capi.h — the stable C ABI for DiskWiz (TDD 00 §7).
 *
 * This is the boundary every shell links against (Qt in C++, Tauri in Rust, the TUI, the
 * CLI). It is C, not C++, so the ABI is stable across compilers and callable from any
 * language. No C++ type and no C++ exception ever crosses this line. */
#ifndef WTNG_CAPI_H
#define WTNG_CAPI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
#  if defined(WTNG_CAPI_BUILD)
#    define WTNG_API __declspec(dllexport)
#  else
#    define WTNG_API __declspec(dllimport)
#  endif
#else
#  define WTNG_API __attribute__((visibility("default")))
#endif

/* Opaque handle to an engine session. */
typedef struct wtng_session wtng_session;

/* Result of a scan (plain data, returned by value). */
typedef struct wtng_scan_result {
    uint64_t files;
    uint64_t dirs;
    uint64_t bytes_logical;
    uint64_t bytes_allocated;
    double   wall_ms;
    int32_t  ok;            /* 1 on success, 0 on failure */
    char     backend[32];   /* e.g. "ntfs-mft", "generic-walk", "cache" */
} wtng_scan_result;

/* Library version string, e.g. "0.1.5". */
WTNG_API const char* wtng_version(void);

/* Create / destroy a session. Returns NULL on allocation failure. */
WTNG_API wtng_session* wtng_session_create(void);
WTNG_API void          wtng_session_destroy(wtng_session* session);

/* Progress callback type. current: items processed, total: known total (or 0 if unknown). */
typedef void (*wtng_progress_cb)(uint32_t current, uint32_t total, const char* msg, void* user_data);

/* Threading: one session may be used from several threads. Scan and catch-up run one at a
 * time and never block the queries. A wtng_viewmodel holds its own snapshot and is NOT
 * thread-safe: guard each one yourself. The exception are the calls that may take long and
 * read only what never changes in a view. They may run beside each other and beside any other
 * call on the same view but wtng_vm_destroy(), so do not hold your lock for them:
 *   wtng_vm_insight_*(), wtng_vm_spent(), wtng_vm_about(), wtng_vm_trash(), wtng_vm_closed(), wtng_vm_space(), wtng_vm_growth(),
 *   wtng_vm_remember(), wtng_vm_find(), wtng_vm_treemap(), wtng_vm_snapshot(), wtng_vm_node_*().
 * Insights, spent, trash, growth, remember and a search by category or application may wait, once
 * for each view, until every file has its category: seconds for millions of files. */

/* Scan a directory or volume root (UTF-8 path). Synchronous in this build. */
WTNG_API wtng_scan_result wtng_session_scan(wtng_session* session, const char* root_utf8);
WTNG_API wtng_scan_result wtng_session_scan_with_options(wtng_session* session, const char* root_utf8, int use_cache, int cache_only, wtng_progress_cb prog_cb, void* prog_user_data);

/* Estimate the delta since the last checkpoint */
typedef struct wtng_delta_estimate {
    uint64_t events;
    uint64_t bytes_changed;
    int32_t  ok;            /* 1 on success, 0 on failure (e.g. CacheStale) */
    uint32_t _pad;
} wtng_delta_estimate;

WTNG_API wtng_delta_estimate wtng_session_estimate_delta(wtng_session* session, const char* root_utf8);
WTNG_API uint32_t wtng_session_catch_up(wtng_session* session, const char* root_utf8, wtng_progress_cb prog_cb, void* prog_user_data);

/* Ends the scan or catch-up that runs on another thread, and any that waits for it. It then
 * reports failure with WTNG_STATUS_CANCELLED, and the snapshot stays what it was. */
WTNG_API void wtng_session_cancel(wtng_session* session);

/* How the last scan or catch-up of this session ended. A catch-up that returned 0 changed
 * nothing if this is WTNG_STATUS_OK, and failed otherwise. */
#define WTNG_STATUS_OK        0
#define WTNG_STATUS_NO_CACHE  1   /* only the saved snapshot was asked for, and there is none */
#define WTNG_STATUS_CANCELLED 2
#define WTNG_STATUS_FAILED    3
WTNG_API int32_t wtng_session_status(const wtng_session* session);
/* The reason in words, "" for WTNG_STATUS_OK.  Caller must free with wtng_free_string(). */
WTNG_API char* wtng_session_error(const wtng_session* session);

/* Totals of the most recently produced snapshot (zero if no scan has run). */
WTNG_API uint64_t wtng_session_total_bytes(const wtng_session* session);
WTNG_API uint64_t wtng_session_total_files(const wtng_session* session);

/* ---------- Node queries (individual lookups) ---------- */

/* In `flags`: a directory that could not be read, so what is in it is missing. */
#define WTNG_FLAG_UNREADABLE 0x40
/* A file that shares its bytes with another one (hard link, clone), and they are counted there:
 * `allocated` is 0. */
#define WTNG_FLAG_SHARED 0x10

/* Per-node info, returned by value.  Name is variable-length — use wtng_node_name(). */
typedef struct wtng_node_info {
    uint32_t node_id;
    uint32_t parent_id;
    uint64_t logical;
    uint64_t allocated;
    uint64_t subtree_logical;
    uint64_t subtree_alloc;
    uint32_t subtree_files;
    uint32_t subtree_dirs;
    int64_t  mtime_unix;
    uint16_t flags;          /* NodeFlags bitfield, see WTNG_FLAG_* */
    uint8_t  is_dir;
    uint8_t  _pad;
    uint32_t child_count;
} wtng_node_info;

/* Query a single node.  Returns zeroed struct with node_id == 0xFFFFFFFF on invalid id. */
WTNG_API wtng_node_info wtng_node_get(const wtng_session* s, uint32_t node_id);

/* Node name (UTF-8, null-terminated).  Returns "" on invalid id.
 * The pointer is valid until the next scan or catch-up replaces the epoch; when those run on
 * another thread use wtng_vm_node_name() instead. */
WTNG_API const char* wtng_node_name(const wtng_session* s, uint32_t node_id);

/* Full materialized path (UTF-8, null-terminated).  Caller must free with wtng_free_string(). */
WTNG_API char* wtng_node_path(const wtng_session* s, uint32_t node_id);

/* Free a string returned by this library with that request.  Safe to call with NULL. */
WTNG_API void wtng_free_string(char* s);

/* Root node id of the current epoch.  Returns 0xFFFFFFFF if no epoch exists. */
WTNG_API uint32_t wtng_session_root(const wtng_session* s);

/* ========================================================================
 *  ViewModel — stateful view over a session's epoch.
 *
 *  Owns: expand/collapse set, sort order, zoom root, flattened visible-row list.
 *  Shells call actions (toggle, sort, zoom) and read rows by window.
 *  One ViewModel per window/view; the session can have multiple.
 * ======================================================================== */

typedef struct wtng_viewmodel wtng_viewmodel;

/* Create a ViewModel attached to a session.  Starts with the epoch root expanded.
 * Returns NULL if no epoch is available.  Destroy with wtng_vm_destroy(). */
WTNG_API wtng_viewmodel* wtng_vm_create(wtng_session* s);
WTNG_API void            wtng_vm_destroy(wtng_viewmodel* vm);

/* The number of the snapshot that this view shows.  A node id means something together with it only:
 * after a scan or catch-up the same id may be another file.  Two views have the same number only if they
 * show the same snapshot of the same session of this process; of one session, a later snapshot has a
 * larger one.  Below 2^53, so that a double (JavaScript) holds it.  0 for NULL. */
WTNG_API uint64_t        wtng_vm_snapshot(const wtng_viewmodel* vm);

/* Sort key constants. */
#define WTNG_SORT_NAME      0
#define WTNG_SORT_LOGICAL   1
#define WTNG_SORT_ALLOCATED 2
#define WTNG_SORT_FILES     3
#define WTNG_SORT_MTIME     4
#define WTNG_SORT_ADDED     5   /* wtng_vm_node_added() */
#define WTNG_SORT_CATEGORY  6
#define WTNG_SORT_APP       7
#define WTNG_SORT_FOLDERS   8

/* --- Actions (mutate ViewModel state) --- */

/* Toggle expand/collapse of a directory node.  No-op on files. */
WTNG_API void wtng_vm_toggle_expand(wtng_viewmodel* vm, uint32_t node_id);

/* Expand a directory node (no-op if already expanded or a file). */
WTNG_API void wtng_vm_expand(wtng_viewmodel* vm, uint32_t node_id);

/* Collapse a directory node (no-op if already collapsed or a file). */
WTNG_API void wtng_vm_collapse(wtng_viewmodel* vm, uint32_t node_id);

/* Set sort column and direction.  Invalidates the flattened row list. */
WTNG_API void wtng_vm_set_sort(wtng_viewmodel* vm, int sort_key, int ascending);

/* Change the zoom root.  Collapses everything, expands the new root. */
WTNG_API void wtng_vm_set_zoom(wtng_viewmodel* vm, uint32_t node_id);

/* --- Queries (read ViewModel state) --- */

/* Total number of visible (flattened) rows. */
WTNG_API uint32_t wtng_vm_total_rows(const wtng_viewmodel* vm);

/* One visible row, pre-formatted for display. */
typedef struct wtng_row {
    uint32_t node_id;
    uint32_t parent_id;
    uint64_t logical;
    uint64_t allocated;
    uint64_t subtree_logical;
    uint64_t subtree_alloc;
    uint32_t subtree_files;
    uint32_t subtree_dirs;
    int64_t  mtime_unix;
    float    percent_parent;  /* 0.0–1.0: subtree_logical / parent's subtree_logical */
    uint16_t flags;
    uint8_t  is_dir;
    uint8_t  is_expanded;
    uint32_t child_count;
    uint16_t depth;          /* indent level (0 = zoom root's children) */
    uint16_t _pad;
    /* name fetched via wtng_vm_row_name(). */
} wtng_row;

/* Read a window of visible rows.  Writes up to `count` rows into `out_rows`.
 * Returns the actual number of rows written (≤ count). */
WTNG_API uint32_t wtng_vm_get_rows(const wtng_viewmodel* vm,
                                   uint32_t first, uint32_t count,
                                   wtng_row* out_rows);

/* Flat index of a node's row, UINT32_MAX if it has none (a folder above it is closed). */
WTNG_API uint32_t wtng_vm_row_of(const wtng_viewmodel* vm, uint32_t node_id);

/* The largest files and folders directly in a folder, by subtree_logical, those of one size by id.
 * Does not look at what is expanded, sorted or zoomed.  Writes up to `max_ids` ids into `out_ids` and
 * returns how many; 0 for a file or an invalid id. */
WTNG_API uint32_t wtng_vm_largest_children(const wtng_viewmodel* vm, uint32_t node_id,
                                           uint32_t* out_ids, uint32_t max_ids);

/* Name of the row at flat index `row_index`.  Returns "" on out-of-bounds. */
WTNG_API const char* wtng_vm_row_name(const wtng_viewmodel* vm, uint32_t row_index);

/* Current zoom root. */
WTNG_API uint32_t wtng_vm_zoom_root(const wtng_viewmodel* vm);

/* Breadcrumb: path segments from epoch root to the current zoom root.
 * Writes up to `max_items` NodeIds into `out_ids`.
 * Returns the actual depth written (≤ max_items). */
WTNG_API uint32_t wtng_vm_breadcrumb(const wtng_viewmodel* vm,
                                     uint32_t* out_ids, uint32_t max_items);

/* --- Treemap layout (operates on the ViewModel's zoom root) --- */

typedef struct wtng_treemap_rect {
    float    x, y, w, h;
    uint32_t node_id;
    uint16_t depth;
    uint8_t  is_dir;
    uint8_t  _pad;
} wtng_treemap_rect;

/* Lay out the zoom root's subtree into the given pixel rectangle.
 * out_rects — caller-provided buffer, capacity max_rects.
 * Returns actual count written (≤ max_rects). */
WTNG_API uint32_t wtng_vm_treemap(const wtng_viewmodel* vm, uint32_t node_id, float width, float height,
                                  int max_depth, float min_side,
                                  wtng_treemap_rect* out_rects, uint32_t max_rects);

/* ========================================================================
 *  File View — flat file search with filters.
 *
 *  The query string supports a compact syntax:
 *    *.mp3|*.wav       glob OR
 *    ≥100m             minimum size (k/m/g suffix)
 *    ≥today-30         modified within N days
 *    !cache            exclude path segment
 *    pathlen>180       path length filter
 *    in:"Data/a dir"   all below that folder, by its path in the snapshot (wtng_vm_node_path); "" is a quote in it
 *  Multiple terms separated by whitespace.
 * ======================================================================== */

/* Execute a search.  Results are cached inside the ViewModel.
 * max_results: 0 = unlimited.  Returns the length of the list. */
WTNG_API uint32_t wtng_vm_search(wtng_viewmodel* vm, const char* query_utf8,
                                 uint32_t max_results);
/* The same in another order: WTNG_SORT_*. The list then has the first max_results in that order. */
WTNG_API uint32_t wtng_vm_search_sorted(wtng_viewmodel* vm, const char* query_utf8,
                                        uint32_t max_results, int sort_key, int ascending);
/* The same in two steps.  The first takes the time and leaves the view as it is, so it needs no lock.  The second,
 * under the lock, makes what was found the search of the view, takes `found` over and returns the length of the
 * list; if `found` came from another snapshot it is freed, the view stays as it is and the result is 0xFFFFFFFF.
 * NULL: a bad argument or no memory.  What is not shown is freed with wtng_found_free(). */
typedef struct wtng_found wtng_found;
WTNG_API wtng_found* wtng_vm_find(const wtng_viewmodel* vm, const char* query_utf8,
                                  uint32_t max_results, int sort_key, int ascending);
WTNG_API uint32_t wtng_vm_show_found(wtng_viewmodel* vm, wtng_found* found);
WTNG_API void wtng_found_free(wtng_found* found);

/* Clear the current search results. */
WTNG_API void wtng_vm_search_clear(wtng_viewmodel* vm);

/* All files that matched the last search, also those beyond max_results. */
WTNG_API uint32_t wtng_vm_search_matches(const wtng_viewmodel* vm);
WTNG_API uint64_t wtng_vm_search_matches_logical(const wtng_viewmodel* vm);

/* The list of the last search: at most max_results files. */
WTNG_API uint32_t wtng_vm_search_total(const wtng_viewmodel* vm);
WTNG_API uint64_t wtng_vm_search_total_logical(const wtng_viewmodel* vm);

/* Read a window of search results.  Same row struct as the tree view.
 * depth is always 0 for flat results.
 * Returns actual count written (≤ count). */
WTNG_API uint32_t wtng_vm_search_get_rows(const wtng_viewmodel* vm,
                                          uint32_t first, uint32_t count,
                                          wtng_row* out_rows);

/* Name of the file at search result index. */
WTNG_API const char* wtng_vm_search_row_name(const wtng_viewmodel* vm, uint32_t index);

/* Full path of the file at search result index.
 * Caller must free with wtng_free_string(). */
WTNG_API char* wtng_vm_search_row_path(const wtng_viewmodel* vm, uint32_t index);

/* ========================================================================
 *  Insights — pre-computed analytics over the current epoch.
 * ======================================================================== */

/* Insight type constants. */
#define WTNG_INSIGHT_FILE_TYPE    0   /* Extensions grouped into media classes */
#define WTNG_INSIGHT_AGE          1   /* Mtime buckets: ≤1d, 1-7d, 7-30d, 30d-1y, >1y */
#define WTNG_INSIGHT_EXTENSION    2   /* Top extensions by total size */
#define WTNG_INSIGHT_SIZE_BUCKET  3   /* Huge/Large/Medium/Small/Tiny */

typedef struct wtng_category_stat {
    uint64_t bytes;
    uint32_t files;
    float    percent;     /* 0.0–1.0: bytes / total_bytes */
    /* Name fetched via wtng_vm_insight_name(). */
} wtng_category_stat;

/* Number of categories for an insight type. */
WTNG_API uint32_t wtng_vm_insight_count(const wtng_viewmodel* vm, int insight_type);

/* Read categories.  Writes up to max_items into out.
 * Returns actual count written (≤ max_items).  Sorted descending by bytes. */
WTNG_API uint32_t wtng_vm_insight_get(const wtng_viewmodel* vm, int insight_type,
                                      wtng_category_stat* out, uint32_t max_items);

/* Category name for the given insight type and index. */
WTNG_API const char* wtng_vm_insight_name(const wtng_viewmodel* vm,
                                          int insight_type, uint32_t index);

/* The search that finds the files of that category, for wtng_vm_search(). */
WTNG_API const char* wtng_vm_insight_query(const wtng_viewmodel* vm,
                                           int insight_type, uint32_t index);

/* ========================================================================
 *  Selection & status bar.
 * ======================================================================== */

/* Select a node (updates status bar info). */
WTNG_API void wtng_vm_select(wtng_viewmodel* vm, uint32_t node_id);

/* Currently selected node info.  Returns zeroed with node_id=0xFFFFFFFF if none. */
WTNG_API wtng_node_info wtng_vm_selected(const wtng_viewmodel* vm);

/* ========================================================================
 *  Content Detection — identifies which application owns a file (TDD 07).
 * ======================================================================== */

#define WTNG_CONFIDENCE_LOW     0
#define WTNG_CONFIDENCE_MEDIUM  1
#define WTNG_CONFIDENCE_HIGH    2

typedef struct wtng_app_tag {
    const char* app_id;       /* machine key, e.g. "ollama"   (static, do not free) */
    const char* app_label;    /* display name, e.g. "Ollama"  (static, do not free) */
    uint8_t     confidence;   /* HIGH: by its directory; MEDIUM: by the file's own name */
} wtng_app_tag;

/* Detect application ownership for a node.
 * Writes up to max_tags results into out_tags.
 * Returns actual count written: 1, or 0 if no application is known. */
WTNG_API uint32_t wtng_node_detect_content(const wtng_session* s,
                                            uint32_t node_id,
                                            wtng_app_tag* out_tags,
                                            uint32_t max_tags);

/* The application a node belongs to.
 * Returns zeroed struct with app_id == NULL if no match. */
WTNG_API wtng_app_tag wtng_node_detect_best(const wtng_session* s,
                                             uint32_t node_id);

/* ========================================================================
 *  Node queries against the snapshot a ViewModel shows. Node ids from its rows stay valid
 *  here even after the session has published a newer epoch.
 * ======================================================================== */

/* --- Where the space of the last days went --- */

typedef struct wtng_spent_query {
    int64_t     since, until;  /* Unix time; days are counted from `since` */
    int64_t     day;           /* length of one entry of "days" in seconds, 86400 for days */
    uint32_t    node;          /* a directory: only what is below it */
    uint32_t    max_files;     /* length of "files" */
    int32_t     only_day;      /* index into "days", -1 for all */
    int32_t     _pad;
    const char* category;      /* "video", ...; NULL for all */
    const char* app;           /* "ollama", ...; "" for files of no known application, NULL for all */
} wtng_spent_query;

/* What appeared or changed in the period, as JSON.
 * The answer, sizes in bytes on disk, lists with the largest first:
 *   {"added", "added_files", "modified", "modified_files", "file_count",
 *    "categories": [{"id", "label", "added", "modified", "files", "recoverable"}],
 *    "apps":       [{"id", "label", "added", "modified", "files"}],
 *    "small_apps": {"count", "added", "modified", "files"},   the programs too small for "apps"
 *    "days":       [{"added", "files"}],
 *    "folders":    [{"node", "name", "path", "added", "modified", "files", "category", "recoverable"}],
 *    "heaps":      [{"node", "name", "path", "added", "modified", "files", "category", "mixed", "last_unix"}],
 *    "files":      [{"node", "name", "path", "size", "is_new", "added_unix", "mtime_unix", "category",
 *                    "app", "recoverable"}]}
 * "categories", "apps" and "days" do not obey their own filter, so that the other choices stay in
 * view.  "modified" is the whole size of files that were there before, not their growth.
 * "heaps" are the folders that are large because of many files, however deep they lie, such as photos
 * copied into one place; "category" is the kind with the most bytes, "mixed" that there is more than a
 * little of others.  Not made if max_files is 0.
 * "recoverable": caches, temporary files and build output, which programs usually make again.
 * A file system gives a file that grows room ahead and takes back later what was not used, and a program may
 * reserve room for a file: such a file takes more on disk than it is long.  From a megabyte on, an entry of
 * "files" has that as "beyond_end", and the answer has
 *   "beyond_end": {"files", "bytes"}
 * for all files that were counted, if there are any.  It is in the sizes, but nobody wrote it.
 * NULL if the query is not valid.  Caller frees with wtng_free_string(). */
WTNG_API char* wtng_vm_spent(const wtng_viewmodel* vm, const wtng_spent_query* query);

/* The same, and a file that was there before and changed counts with what it grew by, where the history has what
 * it took at the start of the period: single files from 10 MB, in the state that is nearest to `since` and not
 * after it.  A disk of a virtual machine that is written to every day is then not the largest entry of every day.
 * A file of that state that a program has put anew in its place since (an update) was there before too: it is not
 * new ("is_new" false) and counts with what it grew by.
 * history_dir_utf8: as for wtng_vm_growth(), NULL for the place of this user.  The answer has in addition
 *   "compared": {"files", "whole", "grew", "since_unix"}
 * if there are such files: how many of "modified_files" they are, what they take now, what they grew by (which is
 * what every "modified" has of them) and when that state was taken.  Such an entry of "files" has "grew"; its
 * "size" is the whole file as ever.  Lists are in the order of what counts.
 * NULL if the query is not valid.  Caller frees with wtng_free_string(). */
WTNG_API char* wtng_vm_spent_since(const wtng_viewmodel* vm, const char* history_dir_utf8, const wtng_spent_query* query);

/* What one file or folder is, whose it is and what changed in it in the period, as JSON; sizes in bytes on disk:
 *   {"node", "name", "path", "is_dir", "unreadable", "size",
 *    "category", "label", "meaning", "one_kind", "percent", "app", "app_label",
 *    a file:   "change": "added" | "modified" | "none", "added_unix", "mtime_unix"
 *    a folder: "files", "added", "added_files", "modified", "modified_files",
 *              "categories": [{"id", "label", "added", "modified", "files"}],
 *              "apps":       [{"id", "label", "added", "modified", "files"}],
 *              "inside":     [{"node", "name", "added", "modified", "files"}]}
 * "meaning" says what the kind is, for whoever does not know the word; "" where the name says it.
 * A folder that a rule gives to one kind as a whole (a cache, node_modules) has "one_kind" true and that kind.
 * Any other folder holds a mix: "category" is what most of its bytes are and "percent" how much of them, rounded
 * down, 0 if nothing in it takes space.  "app" is "" if no program is known.
 * A file that was there before and changed has "grew" and "compared_unix" if the history has what it took at the
 * start of the period (see wtng_vm_spent_since()), and any file "beyond_end" if it takes more than it is long.
 * Of a folder, "added" and "modified" obey the filters of the query; "categories" and "apps" are the largest three
 * of what is new and changed in it that are more than 1/50 of that, programs that are known only; "inside" the
 * folders directly in it with more than 1/20 of it, three at most; "beyond_end_inside": {"files", "bytes"} if such
 * files are among them.  "unreadable": it could not be listed, so what is in it is not counted.
 * `node`, `max_files` of the query are not used.  history_dir_utf8: as for wtng_vm_growth().
 * NULL if there is no such node, kind or program.  Caller frees with wtng_free_string(). */
WTNG_API char* wtng_vm_about(const wtng_viewmodel* vm, const char* history_dir_utf8, uint32_t node_id, const wtng_spent_query* query);

/* What deleted files still take, all bins of the snapshot:
 *   {"bytes", "files", "complete", "bins": [{"node", "path", "bytes", "files", "complete"}]}
 * "complete" is false if a part could not be read.  Caller frees with wtng_free_string(). */
WTNG_API char* wtng_vm_trash(const wtng_viewmodel* vm);

/* The folders that the scan could not list, and why:
 *   {"count", "reasons": [{"id", "count", "text"}], "folders": [{"node", "path", "reason"}]}
 * "count": of all; "folders": no more than max_folders of them, by place in the tree, "path" as it is on the disk.
 * "id" and "reason": "rights" (of the system or of another user), "guarded" (macOS wants Full Disk Access),
 * "sealed" (macOS lets no program in), "failed" (a fault), "passed" (it opens now, or is gone).  "text" says in
 * English what that means and what opens them.  "reasons" are in this order, only those that there are.
 * Opens every such folder when it is called, so ask from a thread that may wait.  Caller frees with wtng_free_string(). */
WTNG_API char* wtng_vm_closed(const wtng_viewmodel* vm, uint32_t max_folders);

/* The disk that holds the snapshot, as it is now, and what is on it besides the files:
 *   {"total", "free", "files", "whole", "unseen", "hidden": ["..."], "unseen_named",
 *    "swap": {"bytes", "outside", "files": [{"path", "bytes", "listed"}]}}
 * "files": what the snapshot counts.  "whole": it is of a whole file system, not of a folder.
 * "swap": also the memory saved for sleep; "outside" is the part that is not among the files.
 * "unseen": neither files nor swap, such as other volumes of an APFS container, snapshots of the
 * file system and folders that could not be read; 0 if not "whole".
 * "hidden": what the system names of it, each as a line of English with its size if it tells one
 * (other volumes of the disk, local snapshots, purgeable space, subvolumes, deleted files held
 * open, the file table of NTFS); "unseen_named": how much of "unseen" those sizes explain.
 * NULL if the system does not tell.  Caller frees with wtng_free_string(). */
WTNG_API char* wtng_vm_space(const wtng_viewmodel* vm);

/* How large the disk that holds a path is, how much of it is free, and how much this user may still fill (less under
 * a quota).  The size is that of the disk also where the system gives a user the quota for it (Windows), so "free"
 * is never above "total".  Any of the three may be NULL.  Returns 1, or 0 if the system does not tell. */
WTNG_API int32_t wtng_disk_size(const char* path_utf8, uint64_t* total, uint64_t* free_bytes, uint64_t* available);

/* The drives of this computer that are worth a scan: the one list that every window and the server offer
 * (wtng/volumes.hpp).  JSON, an array in the order of the paths of
 *   {"path", "label", "file_system", "total", "free", "available", "network", "ready"}.
 * "network": a drive of another computer; it has no history of changes, so every look at it reads it anew.
 * "ready": false for a network drive whose server did not answer in time (it is waited for less than a second, and
 * is not asked again while that answer is awaited); such a drive has no sizes.
 * NULL only if memory ran out.  Caller frees with wtng_free_string(). */
WTNG_API char* wtng_volumes(void);

/* --- Moving to the trash of the user ---
 * Never deletes for good: what the trash cannot take stays.  Refuses what is not on the disk as the
 * snapshot of `vm` shows it.  On success the session has a snapshot without it; make a new view then.
 * May wait for a scan that runs.  Returns 1, or 0 with the reason in `*problem` (if not NULL), to be
 * freed with wtng_free_string(). */
WTNG_API int32_t wtng_session_trash(wtng_session* session, const wtng_viewmodel* vm, uint32_t node_id, char** problem);

/* --- The sizes of every day ---
 * The scheduler of the system starts the program that switched it on once a day, as `<program> daily run`. Such a
 * program has to call wtng_daily_run() then, before it opens a window, and to end with what it returns. */
WTNG_API int32_t wtng_daily(const char* root_utf8);         /* 1: the sizes of this folder or drive are kept every day */
/* Returns 1, or 0 with the reason in `*problem` (if not NULL), to be freed with wtng_free_string().  Waits for the
 * scheduler of the system. */
WTNG_API int32_t wtng_set_daily(const char* root_utf8, int32_t on, char** problem);
WTNG_API int32_t wtng_daily_run(void);
/* Where a node is on the disk, as an absolute path.  Caller frees with wtng_free_string(). */
WTNG_API char* wtng_vm_node_location(const wtng_viewmodel* vm, uint32_t node_id);

/* --- What grew and what went, from the sizes of earlier days ---
 * One small file per day and root, shared with the agent server.  `history_dir_utf8`: NULL for the
 * place that all programs of this user share. */

/* Keeps the sizes of this snapshot if none of about the same day is there.  Call it for every snapshot,
 * also for a saved one before a scan replaces it.
 * 1: kept, 0: not needed, -1: could not be written. */
WTNG_API int32_t wtng_vm_remember(const wtng_viewmodel* vm, const char* history_dir_utf8);

typedef struct wtng_growth_query {
    int64_t     since;         /* Unix time: compare with the last state not after it */
    uint32_t    node;          /* a directory */
    uint32_t    max_places;    /* 1 .. 1000: a larger number splits the change into smaller places */
    uint32_t    max_files;     /* length of each of the two lists of files */
    uint32_t    _pad;
} wtng_growth_query;

/* How the snapshot differs from an earlier state:
 *   {"from", "to", "late", "other_backend", "before", "now", "smallest_file",
 *    "places": [{"node", "path", "name", "change", "before", "now", "exists"}],
 *    "grew":   [the same, single files], "grew_count", "grew_bytes",
 *    "shrank": [the same],               "shrank_count", "shrank_bytes",
 *    "categories": [{"id", "label", "change"}]}
 * "late": the history starts after `since`, so "from" is later than asked for.  "other_backend": the two were
 * read in different ways, and part of the change may come from that.  "places" add up to now - before; each
 * without what the others claim.  "node" is -1 for what is gone.  "path" is as from
 * wtng_vm_node_path(), "name" what of it is below the folder asked about, with '/', "" for that folder.
 * "grew_bytes" and "shrank_bytes" are of all large files, listed or not.  "categories": only for the root.
 * {"from": 0} if there is no earlier state.  NULL if the query is not valid.
 * Caller frees with wtng_free_string(). */
WTNG_API char* wtng_vm_growth(const wtng_viewmodel* vm, const char* history_dir_utf8, const wtng_growth_query* query);

WTNG_API wtng_node_info wtng_vm_node_get(const wtng_viewmodel* vm, uint32_t node_id);
/* Valid as long as the ViewModel lives.  Returns "" on invalid id. */
WTNG_API const char*    wtng_vm_node_name(const wtng_viewmodel* vm, uint32_t node_id);
/* Caller frees with wtng_free_string().  NULL on invalid id. */
WTNG_API char*          wtng_vm_node_path(const wtng_viewmodel* vm, uint32_t node_id);
WTNG_API wtng_app_tag   wtng_vm_node_detect_best(const wtng_viewmodel* vm, uint32_t node_id);
/* What kind of data it is: "video", "builds", "ai", … — a name that `cat:` takes in a search.
 * Static, do not free.  "" on invalid id. */
WTNG_API const char*    wtng_vm_node_category(const wtng_viewmodel* vm, uint32_t node_id);
/* When it came to this disk, whatever its modification time says: seconds since the Unix
 * epoch.  0 if the file system does not tell, or on invalid id. */
WTNG_API int64_t        wtng_vm_node_added(const wtng_viewmodel* vm, uint32_t node_id);

#ifdef __cplusplus
}
#endif

#endif /* WTNG_CAPI_H */


