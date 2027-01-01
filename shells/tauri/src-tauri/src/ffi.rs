//! ffi.rs — Rust bindings to the DiskWiz C ABI (capi/include/wtng_capi.h).
//!
//! This is the entire boundary between the Rust shell and the C++ engine. The Tauri shell
//! is the one place Rust appears in the project (doc 09); it consumes the same C ABI the Qt
//! shell could use, so the engine stays single-sourced.
//!
//! Rust is a pure pass-through — no business logic here.

#![allow(dead_code)]

use std::ffi::{c_char, c_float, c_int, c_void, CStr, CString};

// ---- Opaque handles ----

#[allow(non_camel_case_types)]
type wtng_session = c_void;

#[allow(non_camel_case_types)]
type wtng_viewmodel = c_void;

#[allow(non_camel_case_types)]
type wtng_found = c_void;

/// WTNG_FLAG_UNREADABLE in `flags`.
pub const FLAG_UNREADABLE: u16 = 0x40;
/// WTNG_FLAG_SHARED in `flags`.
pub const FLAG_SHARED: u16 = 0x10;
/// WTNG_STATUS_*
pub const STATUS_OK: i32 = 0;
pub const STATUS_NO_CACHE: i32 = 1;
pub const STATUS_CANCELLED: i32 = 2;

// ---- C structs (must match wtng_capi.h exactly) ----

#[repr(C)]
#[derive(Clone, Copy)]
pub struct ScanResult {
    pub files: u64,
    pub dirs: u64,
    pub bytes_logical: u64,
    pub bytes_allocated: u64,
    pub wall_ms: f64,
    pub ok: i32,
    pub backend: [u8; 32],
    pub _pad: [u8; 4],      // MSVC pads struct to multiple of max align (8, from f64)
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct DeltaEstimate {
    pub events: u64,
    pub bytes_changed: u64,
    pub ok: i32,
    pub _pad: u32,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct NodeInfo {
    pub node_id: u32,
    pub parent_id: u32,
    pub logical: u64,
    pub allocated: u64,
    pub subtree_logical: u64,
    pub subtree_alloc: u64,
    pub subtree_files: u32,
    pub subtree_dirs: u32,
    pub mtime_unix: i64,
    pub flags: u16,
    pub is_dir: u8,
    pub _pad: u8,
    pub child_count: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Row {
    pub node_id: u32,
    pub parent_id: u32,
    pub logical: u64,
    pub allocated: u64,
    pub subtree_logical: u64,
    pub subtree_alloc: u64,
    pub subtree_files: u32,
    pub subtree_dirs: u32,
    pub mtime_unix: i64,
    pub percent_parent: f32,
    pub flags: u16,
    pub is_dir: u8,
    pub is_expanded: u8,
    pub child_count: u32,
    pub depth: u16,
    pub _pad: u16,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct TreemapRect {
    pub x: f32,
    pub y: f32,
    pub w: f32,
    pub h: f32,
    pub node_id: u32,
    pub depth: u16,
    pub is_dir: u8,
    pub _pad: u8,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct CategoryStat {
    pub bytes: u64,
    pub files: u32,
    pub percent: f32,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct AppTag {
    pub app_id: *const c_char,
    pub app_label: *const c_char,
    pub confidence: u8,
}

// ---- C ABI function declarations ----

extern "C" {
    // Session
    pub fn wtng_version() -> *const c_char;
    pub fn wtng_session_create() -> *mut wtng_session;
    pub fn wtng_session_destroy(s: *mut wtng_session);
    pub fn wtng_session_scan(s: *mut wtng_session, root_utf8: *const c_char) -> ScanResult;
    pub fn wtng_session_scan_with_options(
        session: *mut c_void,
        root_utf8: *const c_char,
        use_cache: c_int,
        cache_only: c_int,
        prog_cb: Option<extern "C" fn(current: u32, total: u32, msg: *const c_char, user_data: *mut c_void)>,
        prog_user_data: *mut c_void,
    ) -> ScanResult;
    pub fn wtng_session_estimate_delta(
        session: *mut c_void,
        root_utf8: *const c_char,
    ) -> DeltaEstimate;
    pub fn wtng_session_catch_up(
        session: *mut c_void,
        root_utf8: *const c_char,
        prog_cb: Option<extern "C" fn(current: u32, total: u32, msg: *const c_char, user_data: *mut c_void)>,
        prog_user_data: *mut c_void,
    ) -> u32;
    pub fn wtng_session_total_bytes(s: *const wtng_session) -> u64;
    pub fn wtng_session_total_files(s: *const wtng_session) -> u64;

    // Node queries
    pub fn wtng_node_get(s: *const wtng_session, node_id: u32) -> NodeInfo;
    pub fn wtng_node_name(s: *const wtng_session, node_id: u32) -> *const c_char;
    pub fn wtng_node_path(s: *const wtng_session, node_id: u32) -> *mut c_char;
    pub fn wtng_free_string(s: *mut c_char);
    pub fn wtng_session_cancel(s: *mut wtng_session);
    pub fn wtng_session_status(s: *const wtng_session) -> i32;
    pub fn wtng_session_error(s: *const wtng_session) -> *mut c_char;
    pub fn wtng_session_root(s: *const wtng_session) -> u32;

    // ViewModel lifecycle
    pub fn wtng_vm_create(s: *mut wtng_session) -> *mut wtng_viewmodel;
    pub fn wtng_vm_destroy(vm: *mut wtng_viewmodel);
    pub fn wtng_vm_snapshot(vm: *const wtng_viewmodel) -> u64;

    // ViewModel actions
    pub fn wtng_vm_toggle_expand(vm: *mut wtng_viewmodel, node_id: u32);
    pub fn wtng_vm_expand(vm: *mut wtng_viewmodel, node_id: u32);
    pub fn wtng_vm_collapse(vm: *mut wtng_viewmodel, node_id: u32);
    pub fn wtng_vm_set_sort(vm: *mut wtng_viewmodel, sort_key: c_int, ascending: c_int);
    pub fn wtng_vm_set_zoom(vm: *mut wtng_viewmodel, node_id: u32);

    // ViewModel tree queries
    pub fn wtng_vm_total_rows(vm: *const wtng_viewmodel) -> u32;
    pub fn wtng_vm_get_rows(
        vm: *const wtng_viewmodel,
        first: u32,
        count: u32,
        out_rows: *mut Row,
    ) -> u32;
    pub fn wtng_vm_row_name(vm: *const wtng_viewmodel, row_index: u32) -> *const c_char;
    pub fn wtng_vm_zoom_root(vm: *const wtng_viewmodel) -> u32;
    pub fn wtng_vm_breadcrumb(
        vm: *const wtng_viewmodel,
        out_ids: *mut u32,
        max_items: u32,
    ) -> u32;

    // Treemap
    pub fn wtng_vm_treemap(
        vm: *const wtng_viewmodel,
        node_id: u32,
        width: c_float,
        height: c_float,
        max_depth: c_int,
        min_side: c_float,
        out_rects: *mut TreemapRect,
        max_rects: u32,
    ) -> u32;

    // Search (File View)
    pub fn wtng_vm_search_sorted(
        vm: *mut wtng_viewmodel,
        query_utf8: *const c_char,
        max_results: u32,
        sort_key: i32,
        ascending: i32,
    ) -> u32;
    pub fn wtng_vm_find(vm: *const wtng_viewmodel, query_utf8: *const c_char, max_results: u32, sort_key: i32, ascending: i32) -> *mut wtng_found;
    pub fn wtng_vm_show_found(vm: *mut wtng_viewmodel, found: *mut wtng_found) -> u32;
    pub fn wtng_found_free(found: *mut wtng_found);
    pub fn wtng_vm_search_clear(vm: *mut wtng_viewmodel);
    pub fn wtng_vm_search_total(vm: *const wtng_viewmodel) -> u32;
    pub fn wtng_vm_search_total_logical(vm: *const wtng_viewmodel) -> u64;
    pub fn wtng_vm_search_matches(vm: *const wtng_viewmodel) -> u32;
    pub fn wtng_vm_search_matches_logical(vm: *const wtng_viewmodel) -> u64;
    pub fn wtng_vm_row_of(vm: *const wtng_viewmodel, node_id: u32) -> u32;
    pub fn wtng_vm_largest_children(vm: *const wtng_viewmodel, node_id: u32, out_ids: *mut u32, max_ids: u32) -> u32;
    pub fn wtng_vm_search_get_rows(
        vm: *const wtng_viewmodel,
        first: u32,
        count: u32,
        out_rows: *mut Row,
    ) -> u32;
    pub fn wtng_vm_search_row_name(vm: *const wtng_viewmodel, index: u32) -> *const c_char;
    pub fn wtng_vm_search_row_path(vm: *const wtng_viewmodel, index: u32) -> *mut c_char;

    // Insights
    pub fn wtng_vm_insight_count(vm: *const wtng_viewmodel, insight_type: c_int) -> u32;
    pub fn wtng_vm_insight_get(
        vm: *const wtng_viewmodel,
        insight_type: c_int,
        out: *mut CategoryStat,
        max_items: u32,
    ) -> u32;
    pub fn wtng_vm_insight_name(
        vm: *const wtng_viewmodel,
        insight_type: c_int,
        index: u32,
    ) -> *const c_char;
    pub fn wtng_vm_insight_query(vm: *const wtng_viewmodel, insight_type: c_int, index: u32) -> *const c_char;

    // Selection
    pub fn wtng_vm_select(vm: *mut wtng_viewmodel, node_id: u32);
    pub fn wtng_vm_selected(vm: *const wtng_viewmodel) -> NodeInfo;

    // Node queries against a ViewModel's snapshot
    pub fn wtng_vm_node_get(vm: *const wtng_viewmodel, node_id: u32) -> NodeInfo;
    pub fn wtng_vm_node_name(vm: *const wtng_viewmodel, node_id: u32) -> *const c_char;
    pub fn wtng_vm_node_path(vm: *const wtng_viewmodel, node_id: u32) -> *mut c_char;
    pub fn wtng_vm_node_detect_best(vm: *const wtng_viewmodel, node_id: u32) -> AppTag;
    pub fn wtng_vm_node_category(vm: *const wtng_viewmodel, node_id: u32) -> *const c_char;
    pub fn wtng_vm_node_added(vm: *const wtng_viewmodel, node_id: u32) -> i64;

    pub fn wtng_vm_spent(vm: *const wtng_viewmodel, query: *const SpentQuery) -> *mut c_char;
    pub fn wtng_vm_spent_since(vm: *const wtng_viewmodel, history_dir: *const c_char, query: *const SpentQuery) -> *mut c_char;
    pub fn wtng_vm_about(vm: *const wtng_viewmodel, history_dir: *const c_char, node_id: u32, query: *const SpentQuery) -> *mut c_char;
    pub fn wtng_vm_trash(vm: *const wtng_viewmodel) -> *mut c_char;
    pub fn wtng_vm_closed(vm: *const wtng_viewmodel, max_folders: u32) -> *mut c_char;
    pub fn wtng_vm_space(vm: *const wtng_viewmodel) -> *mut c_char;
    pub fn wtng_disk_size(path_utf8: *const c_char, total: *mut u64, free_bytes: *mut u64, available: *mut u64) -> i32;
    pub fn wtng_volumes() -> *mut c_char;
    pub fn wtng_session_trash(session: *mut wtng_session, vm: *const wtng_viewmodel, node_id: u32, problem: *mut *mut c_char) -> i32;
    pub fn wtng_daily(root: *const c_char) -> i32;
    pub fn wtng_set_daily(root: *const c_char, on: i32, problem: *mut *mut c_char) -> i32;
    pub fn wtng_daily_run() -> i32;
    pub fn wtng_vm_node_location(vm: *const wtng_viewmodel, node_id: u32) -> *mut c_char;
    pub fn wtng_vm_remember(vm: *const wtng_viewmodel, history_dir: *const c_char) -> i32;
    pub fn wtng_vm_growth(vm: *const wtng_viewmodel, history_dir: *const c_char, query: *const GrowthQuery) -> *mut c_char;

    // Content Detection
    pub fn wtng_node_detect_best(s: *const wtng_session, node_id: u32) -> AppTag;
}

// ---- Safe wrappers ----

/// Owns a session handle for its lifetime.
pub struct Engine {
    handle: *mut wtng_session,
}

// The C ABI allows one session to be used from several threads (see wtng_capi.h): scan and
// catch-up serialize inside the engine and never block the queries.
unsafe impl Send for Engine {}
unsafe impl Sync for Engine {}

impl Engine {
    pub fn new() -> Option<Self> {
        let handle = unsafe { wtng_session_create() };
        if handle.is_null() { None } else { Some(Self { handle }) }
    }

    pub fn scan(&self, path: &str) -> ScanResult {
        let c = CString::new(path).unwrap_or_default();
        unsafe { wtng_session_scan(self.handle, c.as_ptr()) }
    }

    pub fn scan_with_options<F>(&self, root: &str, use_cache: bool, cache_only: bool, progress: F) -> ScanResult 
    where
        F: FnMut(u32, u32, &str) + Send,
    {
        let c_root = CString::new(root).unwrap_or_default();
        
        // Setup trampoline for the closure
        let mut progress_closure = progress;
        let user_data = &mut progress_closure as *mut F as *mut c_void;
        
        extern "C" fn trampoline<F: FnMut(u32, u32, &str)>(current: u32, total: u32, msg: *const c_char, user_data: *mut c_void) {
            let closure = unsafe { &mut *(user_data as *mut F) };
            let msg_str = unsafe { CStr::from_ptr(msg).to_string_lossy() };
            closure(current, total, &msg_str);
        }
        
        unsafe {
            wtng_session_scan_with_options(
                self.handle,
                c_root.as_ptr(),
                if use_cache { 1 } else { 0 },
                if cache_only { 1 } else { 0 },
                Some(trampoline::<F>),
                user_data
            )
        }
    } 

    pub fn catch_up<F>(&self, root: &str, progress: F) -> u32 
    where
        F: FnMut(u32, u32, &str) + Send,
    {
        let c_root = CString::new(root).unwrap_or_default();
        
        let mut progress_closure = progress;
        let user_data = &mut progress_closure as *mut F as *mut c_void;
        
        extern "C" fn trampoline<F: FnMut(u32, u32, &str)>(current: u32, total: u32, msg: *const c_char, user_data: *mut c_void) {
            let closure = unsafe { &mut *(user_data as *mut F) };
            let msg_str = unsafe { CStr::from_ptr(msg).to_string_lossy() };
            closure(current, total, &msg_str);
        }
        
        unsafe {
            wtng_session_catch_up(
                self.handle,
                c_root.as_ptr(),
                Some(trampoline::<F>),
                user_data
            )
        }
    }

    pub fn cancel(&self) {
        unsafe { wtng_session_cancel(self.handle) }
    }

    /// How the last scan or catch-up ended: one of STATUS_*.
    pub fn status(&self) -> i32 {
        unsafe { wtng_session_status(self.handle) }
    }
    pub fn error(&self) -> String {
        read_owned_c_str(unsafe { wtng_session_error(self.handle) })
    }

    /// The root of the newest snapshot, 0xFFFFFFFF if there is none.
    pub fn root(&self) -> u32 {
        unsafe { wtng_session_root(self.handle) }
    }

    pub fn version() -> String {
        unsafe { CStr::from_ptr(wtng_version()).to_string_lossy().into_owned() }
    }

    pub fn handle(&self) -> *mut wtng_session {
        self.handle
    }
}

impl Drop for Engine {
    fn drop(&mut self) {
        unsafe { wtng_session_destroy(self.handle) }
    }
}

/// Owns a ViewModel handle for its lifetime.
pub struct ViewModelHandle {
    handle: *mut wtng_viewmodel,
}

unsafe impl Send for ViewModelHandle {}
// Shared between threads only through Volume::shown(), whose users keep to the calls that wtng_capi.h allows beside
// others; every other call is made under the lock of the volume.
unsafe impl Sync for ViewModelHandle {}

impl ViewModelHandle {
    pub fn new(engine: &Engine) -> Option<Self> {
        let handle = unsafe { wtng_vm_create(engine.handle()) };
        if handle.is_null() { None } else { Some(Self { handle }) }
    }

    pub fn handle(&self) -> *mut wtng_viewmodel {
        self.handle
    }

    pub fn handle_const(&self) -> *const wtng_viewmodel {
        self.handle as *const wtng_viewmodel
    }

    /// The number of the snapshot that the node ids of this view belong to.
    pub fn snapshot(&self) -> u64 {
        unsafe { wtng_vm_snapshot(self.handle) }
    }

    /// The root of that snapshot.
    pub fn root(&self) -> u32 {
        let mut id = u32::MAX;
        unsafe { wtng_vm_breadcrumb(self.handle, &mut id, 1) };
        id
    }
}

impl Drop for ViewModelHandle {
    fn drop(&mut self) {
        unsafe { wtng_vm_destroy(self.handle) }
    }
}

// ---- Helpers for name/path reading ----

/// wtng_spent_query
#[repr(C)]
pub struct SpentQuery {
    pub since: i64,
    pub until: i64,
    pub day: i64,
    pub node: u32,
    pub max_files: u32,
    pub only_day: i32,
    pub pad: i32,
    pub category: *const c_char,
    pub app: *const c_char,
}

/// Mirrors wtng_growth_query.
#[repr(C)]
pub struct GrowthQuery {
    pub since: i64,
    pub node: u32,
    pub max_places: u32,
    pub max_files: u32,
    pub pad: u32,
}

pub fn read_c_str(ptr: *const c_char) -> String {
    if ptr.is_null() {
        String::new()
    } else {
        unsafe { CStr::from_ptr(ptr).to_string_lossy().into_owned() }
    }
}

pub fn read_owned_c_str(ptr: *mut c_char) -> String {
    if ptr.is_null() {
        String::new()
    } else {
        let s = unsafe { CStr::from_ptr(ptr).to_string_lossy().into_owned() };
        unsafe { wtng_free_string(ptr) };
        s
    }
}
