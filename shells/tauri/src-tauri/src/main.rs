//! main.rs — DiskWiz Tauri shell (secondary GUI, doc 09 ADR-3).
//!
//! The Rust layer is intentionally thin: it bridges the C ABI to Tauri commands the web
//! frontend invokes. All real work happens in the C++ engine across `ffi`. The production
//! shell adds the windowed `rows`/`rects` queries over the custom binary protocol (doc 06 §4).
#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod ffi;

use serde::{Deserialize, Serialize};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use tauri::Emitter;
use ffi::{Engine, ViewModelHandle, Row, TreemapRect as FfiTreemapRect, CategoryStat as FfiCategoryStat, AppTag as FfiAppTag};

// ---- Shared application state ----

#[derive(Clone)]
struct CachedNodeDetails {
    path: String,
    app_id: Option<String>,
    app_label: Option<String>,
    category: String,
    added_unix: i64,
}

// A line for whoever starts the program with WTNG_LOG set. A write that fails (no terminal any
// more) is ignored, where println! would panic.
macro_rules! log {
    ($($arg:tt)*) => {
        if logging() {
            use std::io::Write;
            let _ = writeln!(std::io::stderr(), $($arg)*);
        }
    };
}
fn logging() -> bool {
    static ON: std::sync::OnceLock<bool> = std::sync::OnceLock::new();
    *ON.get_or_init(|| std::env::var_os("WTNG_LOG").is_some())
}

// A command that panicked must not take all later ones with it.
fn lock<T>(m: &Mutex<T>) -> std::sync::MutexGuard<'_, T> {
    m.lock().unwrap_or_else(|e| e.into_inner())
}

// What one volume has open. Each has an engine session of its own, so that going back to a
// volume shows that volume, whatever was scanned in between.
//
// The engine needs no lock: it is thread-safe and publishes immutable snapshots. `vm` holds
// the snapshot on screen, and everything shown is read through it, so node ids stay
// consistent while a scan or catch-up runs.
//
// What a click changes or reads (open folders, rows, order, selection, what was found) is used under the lock of `vm`.
// What takes long asks through shown(), without the lock: a click must not wait for it.
struct Volume {
    engine: Engine,
    vm: Mutex<Option<Arc<View>>>,
    searches: AtomicU64,       // begun so far; of several at once only the last one is shown
}

// A view and what was worked out for its nodes: node ids mean something within one snapshot only.
struct View {
    handle: ViewModelHandle,
    details: Mutex<std::collections::HashMap<u32, Arc<CachedNodeDetails>>>,
}

impl View {
    fn new(engine: &Engine) -> Option<Arc<Self>> {
        ViewModelHandle::new(engine).map(|handle| Arc::new(Self { handle, details: Mutex::default() }))
    }
}

impl std::ops::Deref for View {
    type Target = ViewModelHandle;
    fn deref(&self) -> &ViewModelHandle { &self.handle }
}

impl Volume {
    fn new(engine: Engine) -> Self {
        Self { engine, vm: Mutex::new(None), searches: AtomicU64::new(0) }
    }

    // Show the engine's newest snapshot. Of two at once the later one stays, whichever comes last.
    fn refresh_view(&self) {
        self.show(View::new(&self.engine));
    }

    // The view on screen, for the calls that wtng_capi.h allows beside others on the same view, and no more than
    // those. It lives as long as somebody asks it, also when the volume shows a newer one by then.
    fn shown(&self, snapshot: Option<u64>) -> Result<Arc<View>, String> {
        let guard = lock(&self.vm);
        same_snapshot(guard.as_deref(), snapshot)?;
        guard.clone().ok_or_else(|| "This volume has not been scanned".into())
    }

    fn show(&self, new: Option<Arc<View>>) {
        let old = {
            let mut vm = lock(&self.vm);
            if matches!((&*vm, &new), (Some(shown), Some(new)) if shown.snapshot() > new.snapshot()) {
                new
            } else {
                std::mem::replace(&mut *vm, new)
            }
        };
        drop(old);   // may wait for its insights: not under the lock
    }

    // Err with the engine's words if the last scan or catch-up failed.
    fn outcome(&self) -> Result<(), String> {
        match self.engine.status() {
            ffi::STATUS_OK | ffi::STATUS_NO_CACHE => Ok(()),
            ffi::STATUS_CANCELLED => Err("cancelled".into()),
            _ => Err(self.engine.error()),
        }
    }
}

// The volumes by the path that the UI has for them.
#[derive(Default)]
struct AppState {
    volumes: Mutex<std::collections::HashMap<String, Arc<Volume>>>,
}

impl AppState {
    fn volume(&self, path: &str) -> Result<Arc<Volume>, String> {
        let mut all = lock(&self.volumes);
        if let Some(v) = all.get(path) {
            return Ok(v.clone());
        }
        let v = Arc::new(Volume::new(Engine::new().ok_or("The scan engine could not start")?));
        all.insert(path.to_string(), v.clone());
        Ok(v)
    }
}

// A node id means something within one snapshot only: after a scan or catch-up the same number is another file.
// So what carries ids says of which snapshot they are, and who sends one back may tell that number: if the
// volume shows another snapshot by then, nothing is done. `vm` is what is behind the lock, and the caller goes
// on to use it under the same lock.
const CHANGED: &str = "The list changed meanwhile. Nothing was done; try again";

fn same_snapshot(vm: Option<&View>, snapshot: Option<u64>) -> Result<(), String> {
    match snapshot {
        Some(seen) if vm.map(|v| v.snapshot()) != Some(seen) => Err(CHANGED.into()),
        _ => Ok(()),
    }
}

// ---- Serializable response types ----

#[derive(Serialize)]
struct ScanReport {
    ok: bool,
    files: u64,
    dirs: u64,
    bytes_logical: u64,
    bytes_allocated: u64,
    wall_ms: f64,
    backend: String,
    root_id: u32,       // not always 0: the $MFT has the root as its sixth record
    snapshot: u64,      // that root_id belongs to; 0 if there is none
}

#[derive(Serialize)]
struct RowData {
    snapshot: u64,         // that the ids belong to
    node_id: u32,
    parent_id: u32,
    name: String,
    path: String,
    logical: u64,
    allocated: u64,
    subtree_logical: u64,
    subtree_alloc: u64,
    subtree_files: u32,
    subtree_dirs: u32,
    mtime_unix: i64,
    added_unix: i64,       // when it appeared where it is; 0 if not known
    percent_parent: f32,
    is_dir: bool,
    unreadable: bool,      // a folder that could not be read
    shared: bool,          // its bytes are counted at another file
    is_expanded: bool,
    child_count: u32,
    depth: u16,
    app_id: Option<String>,
    app_label: Option<String>,
    category: String,
}

#[derive(Serialize)]
struct FileRow {
    snapshot: u64,
    node_id: u32,
    name: String,
    path: String,
    logical: u64,
    allocated: u64,
    mtime_unix: i64,
    added_unix: i64,       // when it appeared where it is; 0 if not known
    percent_parent: f32,
    is_dir: bool,
    app_id: Option<String>,
    app_label: Option<String>,
    category: String,
}

#[derive(Serialize)]
struct TileKind {
    category: String,
    app_id: Option<String>,
    app_label: Option<String>,
}

// The tiles of a large disk are 19,000, and spelt out they were 6.7 MB for the page to take in. What many of them have in
// common is sent once: `folder` and `kind` are places in these lists. shells/webapp/src/tiles.ts puts it together again.
#[derive(Serialize, Default)]
struct Treemap {
    snapshot: u64,
    folders: Vec<String>,
    kinds: Vec<TileKind>,
    tiles: Vec<Tile>,
}

const TILE_IS_DIR: u8 = 1;
const TILE_OWN_PATH: u8 = 2;      // `folder` is the path of the tile itself: its name is not part of it

#[derive(Serialize)]
struct Tile(
    f32, f32, f32, f32,           // x, y, w, h
    u32, u16, u8,                 // node_id, depth, flags
    u64, u64, i64,                // logical, allocated, mtime_unix (0: many files)
    usize, usize, String,         // folder, kind, name
);

// Each different value once, in the order of their first use.
#[derive(Default)]
struct Places(std::collections::HashMap<String, usize>);

impl Places {
    fn of(&mut self, key: &str, add: impl FnOnce()) -> usize {
        if let Some(&at) = self.0.get(key) { return at; }
        add();
        let at = self.0.len();
        self.0.insert(key.to_string(), at);
        at
    }
}

#[derive(Serialize)]
struct BreadcrumbItem {
    snapshot: u64,
    node_id: u32,
    name: String,
}

#[derive(Serialize)]
struct InsightItem {
    name: String,
    query: String,         // the search for these files
    bytes: u64,
    files: u32,
    percent: f32,
}

#[derive(Serialize)]
struct NodeInfoResponse {
    snapshot: u64,
    node_id: u32,
    parent_id: u32,
    name: String,
    path: String,
    logical: u64,
    allocated: u64,
    subtree_logical: u64,
    subtree_alloc: u64,
    subtree_files: u32,
    subtree_dirs: u32,
    mtime_unix: i64,
    added_unix: i64,       // when it appeared where it is; 0 if not known
    is_dir: bool,
    child_count: u32,
    app_id: Option<String>,
    app_label: Option<String>,
    category: String,
}

// Helper: read app tag from FFI result
fn read_app_tag(tag: &FfiAppTag) -> (Option<String>, Option<String>) {
    if tag.app_id.is_null() {
        (None, None)
    } else {
        let id = ffi::read_c_str(tag.app_id);
        let label = ffi::read_c_str(tag.app_label);
        (Some(id), Some(label))
    }
}

fn get_node_details_cached(
    node_id: u32,
    vm: &View,
) -> Arc<CachedNodeDetails> {
    let mut cache_guard = lock(&vm.details);
    if let Some(details) = cache_guard.get(&node_id) {
        return details.clone();
    }

    // Not in cache, compute it.
    let path = ffi::read_owned_c_str(unsafe { ffi::wtng_vm_node_path(vm.handle_const(), node_id) });
    let tag = unsafe { ffi::wtng_vm_node_detect_best(vm.handle_const(), node_id) };
    let (app_id, app_label) = read_app_tag(&tag);
    let category = ffi::read_c_str(unsafe { ffi::wtng_vm_node_category(vm.handle_const(), node_id) });
    let added_unix = unsafe { ffi::wtng_vm_node_added(vm.handle_const(), node_id) };

    let details = Arc::new(CachedNodeDetails {
        path,
        app_id,
        app_label,
        category,
        added_unix,
    });
    cache_guard.insert(node_id, details.clone());
    details
}

// ---- Tauri commands ----

#[tauri::command]
async fn version() -> Result<String, String> {
    Ok(Engine::version())
}

fn progress(app: tauri::AppHandle, volume: String) -> impl FnMut(u32, u32, &str) + Send {
    move |current, total, msg| {
        let _ = app.emit("scan-progress", serde_json::json!({
            "volume": volume, "current": current, "total": total, "message": msg
        }));
    }
}

fn scan_volume(
    volume: &Volume, path: &str, use_cache: bool, cache_only: bool, progress: impl FnMut(u32, u32, &str) + Send,
) -> Result<ScanReport, String> {
    let r = volume.engine.scan_with_options(path, use_cache, cache_only, progress);
    log!("scan of {path}: ok={}, files={}, wall_ms={}", r.ok, r.files, r.wall_ms);
    if r.ok != 0 {
        volume.refresh_view();
    } else {
        volume.outcome()?;      // what was shown stays
    }
    let (snapshot, root_id) = lock(&volume.vm).as_ref().map_or((0, u32::MAX), |vm| (vm.snapshot(), vm.root()));
    let nul = r.backend.iter().position(|&b| b == 0).unwrap_or(r.backend.len());
    Ok(ScanReport {
        ok: r.ok != 0,
        files: r.files,
        dirs: r.dirs,
        bytes_logical: r.bytes_logical,
        bytes_allocated: r.bytes_allocated,
        wall_ms: r.wall_ms,
        backend: String::from_utf8_lossy(&r.backend[..nul]).into_owned(),
        root_id,
        snapshot,
    })
}

// Long work must not hold a worker of the async runtime: there is one per core.
async fn blocking<T: Send + 'static>(f: impl FnOnce() -> Result<T, String> + Send + 'static) -> Result<T, String> {
    tauri::async_runtime::spawn_blocking(f).await.map_err(|e| e.to_string())?
}

/// `ok` is false only if the saved snapshot was asked for and there is none; every other
/// failure is an error.
#[tauri::command]
async fn scan(path: String, use_cache: Option<bool>, cache_only: Option<bool>, state: tauri::State<'_, AppState>, app: tauri::AppHandle) -> Result<ScanReport, String> {
    let volume = state.volume(&path)?;
    blocking(move || {
        let report = scan_volume(&volume, &path, use_cache.unwrap_or(true), cache_only.unwrap_or(false), progress(app, path.clone()))?;
        if report.ok { remember_later(volume); }     // also a saved one: a scan is about to replace it
        Ok(report)
    }).await
}

#[tauri::command]
async fn cancel_scan(path: String, state: tauri::State<'_, AppState>) -> Result<(), String> {
    state.volume(&path)?.engine.cancel();
    Ok(())
}

#[derive(serde::Serialize)]
struct DeltaEstimateResult {
    events: u64,
    bytes_changed: u64,
    ok: bool,
}

#[tauri::command]
async fn estimate_cache_delta(path: String, state: tauri::State<'_, AppState>) -> Result<DeltaEstimateResult, String> {
    let volume = state.volume(&path)?;
    blocking(move || {
        let c_path = std::ffi::CString::new(path).map_err(|e| e.to_string())?;
        let est = unsafe { ffi::wtng_session_estimate_delta(volume.engine.handle(), c_path.as_ptr()) };
        Ok(DeltaEstimateResult { events: est.events, bytes_changed: est.bytes_changed, ok: est.ok != 0 })
    }).await
}

fn catch_up_volume(volume: &Volume, path: &str, progress: impl FnMut(u32, u32, &str) + Send) -> Result<u32, String> {
    let applied = volume.engine.catch_up(path, progress);
    volume.outcome()?;
    if volume.engine.status() != ffi::STATUS_OK {
        return Err(volume.engine.error());
    }
    if applied > 0 {
        volume.refresh_view();
    }
    Ok(applied)
}

/// How many changes were applied. 0 means there were none; a failure is an error.
#[tauri::command]
async fn catch_up(path: String, state: tauri::State<'_, AppState>, app: tauri::AppHandle) -> Result<u32, String> {
    let volume = state.volume(&path)?;
    blocking(move || {
        let applied = catch_up_volume(&volume, &path, progress(app, path.clone()))?;
        if applied > 0 { remember_later(volume); }
        Ok(applied)
    }).await
}

fn row_data(snapshot: u64, row: &Row, name: String, details: &CachedNodeDetails) -> RowData {
    RowData {
        snapshot,
        node_id: row.node_id,
        parent_id: row.parent_id,
        name,
        path: details.path.clone(),
        logical: row.logical,
        allocated: row.allocated,
        subtree_logical: row.subtree_logical,
        subtree_alloc: row.subtree_alloc,
        subtree_files: row.subtree_files,
        subtree_dirs: row.subtree_dirs,
        mtime_unix: row.mtime_unix,
        added_unix: details.added_unix,
        percent_parent: row.percent_parent,
        is_dir: row.is_dir != 0,
        unreadable: row.flags & ffi::FLAG_UNREADABLE != 0,
        shared: row.flags & ffi::FLAG_SHARED != 0,
        is_expanded: row.is_expanded != 0,
        child_count: row.child_count,
        depth: row.depth,
        app_id: details.app_id.clone(),
        app_label: details.app_label.clone(),
        category: details.category.clone(),
    }
}

/// The largest files and folders directly in a folder, whatever the tree has open. Rows as from get_rows, with
/// depth 0 and is_expanded false. Nothing for a file and for a node that is not there.
#[tauri::command]
async fn largest_children(volume: String, node_id: u32, max_results: u32, snapshot: Option<u64>, state: tauri::State<'_, AppState>) -> Result<Vec<RowData>, String> {
    let volume = state.volume(&volume)?;
    let guard = lock(&volume.vm);
    same_snapshot(guard.as_deref(), snapshot)?;
    let Some(vm) = guard.as_ref() else { return Ok(vec![]) };
    let node = |id: u32| unsafe { ffi::wtng_vm_node_get(vm.handle_const(), id) };
    let all = node(node_id);
    let mut ids = vec![0u32; max_results.min(10_000).min(all.child_count) as usize];
    let found = unsafe { ffi::wtng_vm_largest_children(vm.handle_const(), node_id, ids.as_mut_ptr(), ids.len() as u32) };
    ids.truncate(found as usize);
    Ok(ids.into_iter().map(|id| {
        let n = node(id);
        let percent_parent = if all.subtree_logical == 0 { 0.0 } else { (n.subtree_logical as f64 / all.subtree_logical as f64) as f32 };
        let row = Row {
            node_id: id, parent_id: n.parent_id, logical: n.logical, allocated: n.allocated, subtree_logical: n.subtree_logical,
            subtree_alloc: n.subtree_alloc, subtree_files: n.subtree_files, subtree_dirs: n.subtree_dirs, mtime_unix: n.mtime_unix,
            percent_parent, flags: n.flags, is_dir: n.is_dir, child_count: n.child_count, ..Row::default()
        };
        let name = ffi::read_c_str(unsafe { ffi::wtng_vm_node_name(vm.handle_const(), id) });
        row_data(vm.snapshot(), &row, name, &get_node_details_cached(id, vm))
    }).collect())
}

#[derive(Serialize)]
struct SnapshotInfo {
    snapshot: u64,
    root_id: u32,
}

/// The snapshot that the volume shows now, null if there is none.
#[tauri::command]
async fn get_snapshot(volume: String, state: tauri::State<'_, AppState>) -> Result<Option<SnapshotInfo>, String> {
    let volume = state.volume(&volume)?;
    let guard = lock(&volume.vm);
    Ok(guard.as_ref().map(|vm| SnapshotInfo { snapshot: vm.snapshot(), root_id: vm.root() }))
}

#[tauri::command]
async fn get_rows(volume: String, first: u32, count: u32, state: tauri::State<'_, AppState>) -> Result<Vec<RowData>, String> {
    let volume = state.volume(&volume)?;
    log!("get_rows called: first={}, count={}", first, count);
    let vm_guard = lock(&volume.vm);
    let vm = match vm_guard.as_ref() {
        Some(v) => {
            log!("get_rows: ViewModel exists");
            v
        },
        None => {
            log!("get_rows: No ViewModel exists");
            return Ok(vec![]);
        }
    };

    let count = count.min(unsafe { ffi::wtng_vm_total_rows(vm.handle_const()) }.saturating_sub(first));
    let mut buf = vec![Row::default(); count as usize];

    let actual = unsafe {
        ffi::wtng_vm_get_rows(vm.handle_const(), first, count, buf.as_mut_ptr())
    };
    log!("get_rows: actual rows fetched from FFI = {}", actual);

    let res: Vec<RowData> = (0..actual as usize).map(|i| {
        let name = ffi::read_c_str(unsafe { ffi::wtng_vm_row_name(vm.handle_const(), first + i as u32) });
        let details = get_node_details_cached(buf[i].node_id, vm);
        row_data(vm.snapshot(), &buf[i], name, &details)
    }).collect();
    log!("get_rows returning {} rows", res.len());
    Ok(res)
}

#[tauri::command]
async fn total_rows(volume: String, state: tauri::State<'_, AppState>) -> Result<u32, String> {
    let volume = state.volume(&volume)?;
    let vm_guard = lock(&volume.vm);
    let r = match vm_guard.as_ref() {
        Some(vm) => unsafe { ffi::wtng_vm_total_rows(vm.handle_const()) },
        None => 0,
    };
    log!("total_rows returning {}", r);
    Ok(r)
}

#[tauri::command]
async fn toggle_expand(volume: String, node_id: u32, snapshot: Option<u64>, state: tauri::State<'_, AppState>) -> Result<u32, String> {
    let volume = state.volume(&volume)?;
    log!("toggle_expand called for node_id={}", node_id);
    let vm_guard = lock(&volume.vm);
    same_snapshot(vm_guard.as_deref(), snapshot)?;
    let r = if let Some(vm) = vm_guard.as_ref() {
        unsafe { ffi::wtng_vm_toggle_expand(vm.handle(), node_id) };
        unsafe { ffi::wtng_vm_total_rows(vm.handle_const()) }
    } else { 0 };
    log!("toggle_expand done, total_rows is now {}", r);
    Ok(r)
}

#[tauri::command]
async fn set_sort(volume: String, sort_key: i32, ascending: bool, state: tauri::State<'_, AppState>) -> Result<u32, String> {
    let volume = state.volume(&volume)?;
    log!("set_sort called: key={}, asc={}", sort_key, ascending);
    let vm_guard = lock(&volume.vm);
    let r = if let Some(vm) = vm_guard.as_ref() {
        unsafe { ffi::wtng_vm_set_sort(vm.handle(), sort_key, if ascending { 1 } else { 0 }) };
        unsafe { ffi::wtng_vm_total_rows(vm.handle_const()) }
    } else { 0 };
    log!("set_sort done, total_rows is now {}", r);
    Ok(r)
}

#[tauri::command]
async fn set_zoom(volume: String, node_id: u32, snapshot: Option<u64>, state: tauri::State<'_, AppState>) -> Result<u32, String> {
    let volume = state.volume(&volume)?;
    log!("set_zoom called: node_id={}", node_id);
    let vm_guard = lock(&volume.vm);
    same_snapshot(vm_guard.as_deref(), snapshot)?;
    let r = if let Some(vm) = vm_guard.as_ref() {
        unsafe { ffi::wtng_vm_set_zoom(vm.handle(), node_id) };
        unsafe { ffi::wtng_vm_total_rows(vm.handle_const()) }
    } else { 0 };
    log!("set_zoom done, total_rows is now {}", r);
    Ok(r)
}

#[tauri::command]
async fn get_breadcrumb(volume: String, state: tauri::State<'_, AppState>) -> Result<Vec<BreadcrumbItem>, String> {
    let volume = state.volume(&volume)?;
    let vm_guard = lock(&volume.vm);
    let vm = match vm_guard.as_ref() {
        Some(v) => v,
        None => {
            log!("get_breadcrumb: no ViewModel exists");
            return Ok(vec![]);
        }
    };

    let mut ids = vec![0u32; 64];
    let n = loop {
        let n = unsafe { ffi::wtng_vm_breadcrumb(vm.handle_const(), ids.as_mut_ptr(), ids.len() as u32) } as usize;
        if n < ids.len() {
            break n;
        }
        ids.resize(ids.len() * 4, 0);     // there may be more
    };

    let res: Vec<BreadcrumbItem> = (0..n).map(|i| {
        let name = ffi::read_c_str(unsafe { ffi::wtng_vm_node_name(vm.handle_const(), ids[i]) });
        BreadcrumbItem { snapshot: vm.snapshot(), node_id: ids[i], name }
    }).collect();
    log!("get_breadcrumb returning items: {:?}", res.iter().map(|x| &x.name).collect::<Vec<_>>());
    Ok(res)
}

/// The question of the view "What took the space"; the answer is described in wtng_capi.h.
#[derive(Deserialize)]
struct SpentArgs {
    since: i64,
    until: i64,
    day: i64,
    max_files: u32,
    node: u32,
    only_day: Option<u32>,
    category: Option<String>,
    app: Option<String>,
}

// An answer of the engine that has node ids in it.
fn with_snapshot(mut answer: serde_json::Value, vm: &ViewModelHandle) -> serde_json::Value {
    if let Some(fields) = answer.as_object_mut() { fields.insert("snapshot".into(), vm.snapshot().into()); }
    answer
}

// The question as the engine takes it: `ask` gets it while the texts that it points to are there.
fn with_query<R>(args: &SpentArgs, ask: impl FnOnce(&ffi::SpentQuery) -> R) -> Result<R, String> {
    let c_text = |t: &Option<String>| t.as_deref().map(std::ffi::CString::new).transpose().map_err(|_| "The filter has a NUL character".to_string());
    let (category, app) = (c_text(&args.category)?, c_text(&args.app)?);
    let pointer = |t: &Option<std::ffi::CString>| t.as_ref().map_or(std::ptr::null(), |c| c.as_ptr());
    let query = ffi::SpentQuery {
        since: args.since, until: args.until, day: args.day, node: args.node, max_files: args.max_files.min(10_000),
        only_day: args.only_day.map_or(-1, |d| d.min(i32::MAX as u32) as i32), pad: 0, category: pointer(&category), app: pointer(&app),
    };
    Ok(ask(&query))
}

// `history`: where the sizes of earlier days are, as for growth(): a file that was there and changed counts with what
// it grew by, where that is known.
fn spent(vm: &ViewModelHandle, history: Option<&std::ffi::CStr>, args: &SpentArgs) -> Result<serde_json::Value, String> {
    let dir = history.map_or(std::ptr::null(), |d| d.as_ptr());
    let answer = with_query(args, |query| ffi::read_owned_c_str(unsafe { ffi::wtng_vm_spent_since(vm.handle_const(), dir, query) }))?;
    if answer.is_empty() { return Err("There is no such folder, category or application".into()); }
    serde_json::from_str(&answer).map_err(|e| e.to_string())
}

// What one file or folder is, whose it is and what changed in it in the period of the question; the answer is
// described in wtng_capi.h (wtng_vm_about). `node` of the question is not used.
fn about(vm: &ViewModelHandle, history: Option<&std::ffi::CStr>, node: u32, args: &SpentArgs) -> Result<serde_json::Value, String> {
    let dir = history.map_or(std::ptr::null(), |d| d.as_ptr());
    let answer = with_query(args, |query| ffi::read_owned_c_str(unsafe { ffi::wtng_vm_about(vm.handle_const(), dir, node, query) }))?;
    if answer.is_empty() { return Err("There is no such file or folder, category or application".into()); }
    serde_json::from_str(&answer).map_err(|e| e.to_string())
}

#[tauri::command]
async fn get_about(volume: String, node: u32, query: SpentArgs, snapshot: Option<u64>, state: tauri::State<'_, AppState>) -> Result<serde_json::Value, String> {
    let volume = state.volume(&volume)?;
    blocking(move || {
        let vm = volume.shown(snapshot)?;
        Ok(with_snapshot(about(&vm, None, node, &query)?, &vm))
    }).await
}

#[tauri::command]
async fn get_spent(volume: String, query: SpentArgs, snapshot: Option<u64>, state: tauri::State<'_, AppState>) -> Result<serde_json::Value, String> {
    let volume = state.volume(&volume)?;
    blocking(move || {      // the first one may wait until every file has its category
        let vm = volume.shown(snapshot)?;
        Ok(with_snapshot(spent(&vm, None, &query)?, &vm))
    }).await
}

#[tauri::command]
async fn get_trash(volume: String, state: tauri::State<'_, AppState>) -> Result<serde_json::Value, String> {
    let volume = state.volume(&volume)?;
    blocking(move || {
        let vm = volume.shown(None)?;
        let answer = serde_json::from_str(&ffi::read_owned_c_str(unsafe { ffi::wtng_vm_trash(vm.handle_const()) })).map_err(|e| e.to_string())?;
        Ok(with_snapshot(answer, &vm))
    }).await
}

/// The folders that the scan could not list, and why.
#[tauri::command]
async fn get_closed(volume: String, max_folders: u32, state: tauri::State<'_, AppState>) -> Result<serde_json::Value, String> {
    let volume = state.volume(&volume)?;
    blocking(move || {      // opens each of them
        let vm = volume.shown(None)?;
        let answer = serde_json::from_str(&ffi::read_owned_c_str(unsafe { ffi::wtng_vm_closed(vm.handle_const(), max_folders) })).map_err(|e| e.to_string())?;
        Ok(with_snapshot(answer, &vm))
    }).await
}

/// The disk of the snapshot: its size, swap, and what no scan sees.
#[tauri::command]
async fn get_space(volume: String, state: tauri::State<'_, AppState>) -> Result<serde_json::Value, String> {
    let volume = state.volume(&volume)?;
    blocking(move || {
        let vm = volume.shown(None)?;
        serde_json::from_str(&ffi::read_owned_c_str(unsafe { ffi::wtng_vm_space(vm.handle_const()) })).map_err(|e| e.to_string())
    }).await
}

#[derive(Deserialize)]
struct GrowthArgs {
    since: i64,
    node: u32,
    max_places: u32,
    max_files: u32,
}

// `history`: where the sizes of earlier days are; None is the place that the agent server uses too.
fn growth(vm: &ViewModelHandle, history: Option<&std::ffi::CStr>, args: &GrowthArgs) -> Result<serde_json::Value, String> {
    let query = ffi::GrowthQuery { since: args.since, node: args.node, max_places: args.max_places, max_files: args.max_files.min(10_000), pad: 0 };
    let dir = history.map_or(std::ptr::null(), |d| d.as_ptr());
    let answer = ffi::read_owned_c_str(unsafe { ffi::wtng_vm_growth(vm.handle_const(), dir, &query) });
    if answer.is_empty() { return Err("There is no such folder".into()); }
    serde_json::from_str(&answer).map_err(|e| e.to_string())
}

/// What grew and what went since the last state before `since`.
#[tauri::command]
async fn get_growth(volume: String, query: GrowthArgs, snapshot: Option<u64>, state: tauri::State<'_, AppState>) -> Result<serde_json::Value, String> {
    let volume = state.volume(&volume)?;
    blocking(move || {
        let vm = volume.shown(snapshot)?;
        Ok(with_snapshot(growth(&vm, None, &query)?, &vm))
    }).await
}

// Keeps the sizes of the newest snapshot for later comparisons, if today's are not there yet. Through a view of
// its own, since telling what kind of data every file is takes a while and the one on screen has to answer.
fn remember(volume: &Volume, history: Option<&std::ffi::CStr>) -> i32 {
    ViewModelHandle::new(&volume.engine).map_or(-1, |vm| {
        unsafe { ffi::wtng_vm_remember(vm.handle_const(), history.map_or(std::ptr::null(), |d| d.as_ptr())) }
    })
}

fn remember_later(volume: Arc<Volume>) {
    std::thread::spawn(move || {
        let kept = remember(&volume, None);
        log!("sizes of today: {}", match kept { 1 => "kept", 0 => "known", _ => "could not be kept" });
    });
}

// `path` is what the user saw and agreed to. It has to fit as well as the snapshot, if that is told.
fn trash_node(volume: &Volume, node_id: u32, path: &str, snapshot: Option<u64>) -> Result<(), String> {
    {
        let guard = lock(&volume.vm);
        let vm = guard.as_ref().ok_or("This volume has not been scanned")?;
        same_snapshot(Some(vm), snapshot)?;
        if ffi::read_owned_c_str(unsafe { ffi::wtng_vm_node_location(vm.handle_const(), node_id) }) != path {
            return Err(CHANGED.into());
        }
        let mut problem = std::ptr::null_mut();
        if unsafe { ffi::wtng_session_trash(volume.engine.handle(), vm.handle_const(), node_id, &mut problem) } != 1 {
            let why = ffi::read_owned_c_str(problem);
            return Err(if why.is_empty() { "It could not be moved to the trash".into() } else { why });
        }
    }
    volume.refresh_view();
    Ok(())
}

#[tauri::command]
async fn move_to_trash(volume: String, node_id: u32, path: String, snapshot: Option<u64>, state: tauri::State<'_, AppState>) -> Result<(), String> {
    let volume = state.volume(&volume)?;
    blocking(move || trash_node(&volume, node_id, &path, snapshot)).await
}

/// Whether the sizes of this volume are kept every day.
#[tauri::command]
async fn get_daily(volume: String) -> Result<bool, String> {
    blocking(move || {
        let path = std::ffi::CString::new(volume).map_err(|e| e.to_string())?;
        Ok(unsafe { ffi::wtng_daily(path.as_ptr()) } == 1)
    }).await
}

#[tauri::command]
async fn set_daily(volume: String, on: bool) -> Result<(), String> {
    blocking(move || {
        let path = std::ffi::CString::new(volume).map_err(|e| e.to_string())?;
        let mut problem = std::ptr::null_mut();
        if unsafe { ffi::wtng_set_daily(path.as_ptr(), on as i32, &mut problem) } == 1 {
            return Ok(());
        }
        let why = ffi::read_owned_c_str(problem);
        Err(if why.is_empty() { "The scheduler of the system could not be asked".into() } else { why })
    }).await
}

/// Where the row of a node is, if the folders above it are open.
#[tauri::command]
async fn row_of(volume: String, node_id: u32, snapshot: Option<u64>, state: tauri::State<'_, AppState>) -> Result<Option<u32>, String> {
    let volume = state.volume(&volume)?;
    let guard = lock(&volume.vm);
    same_snapshot(guard.as_deref(), snapshot)?;
    let row = guard.as_ref().map(|vm| unsafe { ffi::wtng_vm_row_of(vm.handle_const(), node_id) });
    Ok(row.filter(|r| *r != u32::MAX))
}

#[tauri::command]
async fn select_node(volume: String, node_id: u32, snapshot: Option<u64>, state: tauri::State<'_, AppState>) -> Result<Option<NodeInfoResponse>, String> {
    let volume = state.volume(&volume)?;
    log!("select_node called with node_id={}", node_id);
    let vm_guard = lock(&volume.vm);
    same_snapshot(vm_guard.as_deref(), snapshot)?;
    let vm = match vm_guard.as_ref() {
        Some(v) => v,
        None => {
            log!("select_node: no ViewModel exists");
            return Ok(None);
        }
    };

    // Expand all ancestors to make the selected node visible in the tree view
    let mut current_id = node_id;
    loop {
        let ni = unsafe { ffi::wtng_vm_node_get(vm.handle_const(), current_id) };
        if ni.node_id == 0xFFFFFFFF || ni.parent_id == current_id {     // no such node, or the root
            break;
        }
        unsafe { ffi::wtng_vm_expand(vm.handle(), ni.parent_id) };
        current_id = ni.parent_id;
    }

    unsafe { ffi::wtng_vm_select(vm.handle(), node_id) };
    let ni = unsafe { ffi::wtng_vm_selected(vm.handle_const()) };
    if ni.node_id == 0xFFFFFFFF {
        log!("select_node: wtng_vm_selected returned 0xFFFFFFFF (invalid)");
        return Ok(None);
    }

    let name = ffi::read_c_str(unsafe { ffi::wtng_vm_node_name(vm.handle_const(), ni.node_id) });
    let details = get_node_details_cached(ni.node_id, vm);
    let res = NodeInfoResponse {
        snapshot: vm.snapshot(),
        node_id: ni.node_id,
        parent_id: ni.parent_id,
        name: name.clone(),
        path: details.path.clone(),
        logical: ni.logical,
        allocated: ni.allocated,
        subtree_logical: ni.subtree_logical,
        subtree_alloc: ni.subtree_alloc,
        subtree_files: ni.subtree_files,
        subtree_dirs: ni.subtree_dirs,
        mtime_unix: ni.mtime_unix,
        added_unix: details.added_unix,
        is_dir: ni.is_dir != 0,
        child_count: ni.child_count,
        app_id: details.app_id.clone(),
        app_label: details.app_label.clone(),
        category: details.category.clone(),
    };
    log!("select_node returning node: name='{}', id={}, is_dir={}, subtree_logical={}, subtree_files={}", res.name, res.node_id, res.is_dir, res.subtree_logical, res.subtree_files);
    Ok(Some(res))
}

#[derive(serde::Serialize)]
struct SearchResultSummary {
    count: u32,
    matches: u32,       // also those that the list leaves out
    total_bytes: u64,
}

// The page has asked for something else since, and does not wait for this answer any more.
const SEARCHED_AGAIN: &str = "Another search has been started";

// `this`: the number of the search, from volume.searches.
fn search_volume(volume: &Volume, this: u64, query: &std::ffi::CStr, max_results: u32, sort_key: i32, ascending: bool) -> Result<SearchResultSummary, String> {
    let start = std::time::Instant::now();
    loop {
        let Ok(vm) = volume.shown(None) else { return Ok(SearchResultSummary { count: 0, matches: 0, total_bytes: 0 }) };
        let found = unsafe { ffi::wtng_vm_find(vm.handle_const(), query.as_ptr(), max_results, sort_key, ascending as i32) };
        if found.is_null() { return Err("The search could not be made".into()); }
        let guard = lock(&volume.vm);
        if volume.searches.load(Ordering::Relaxed) != this {
            unsafe { ffi::wtng_found_free(found) };
            return Err(SEARCHED_AGAIN.into());
        }
        let Some(vm) = guard.as_ref() else { unsafe { ffi::wtng_found_free(found) }; continue };
        let count = unsafe { ffi::wtng_vm_show_found(vm.handle(), found) };
        if count == u32::MAX { continue; }      // a scan has brought another snapshot meanwhile: again, in that one
        let matches = unsafe { ffi::wtng_vm_search_matches(vm.handle_const()) };
        let total_bytes = unsafe { ffi::wtng_vm_search_matches_logical(vm.handle_const()) };
        log!("search for {:?}: {} of {} files, {:?}", query, count, matches, start.elapsed());
        return Ok(SearchResultSummary { count, matches, total_bytes });
    }
}

#[tauri::command]
async fn search(volume: String, query: String, max_results: u32, sort_key: i32, ascending: bool, state: tauri::State<'_, AppState>) -> Result<SearchResultSummary, String> {
    let volume = state.volume(&volume)?;
    let query = std::ffi::CString::new(query).map_err(|_| "The search text has a NUL character")?;
    let this = volume.searches.fetch_add(1, Ordering::Relaxed) + 1;
    blocking(move || search_volume(&volume, this, &query, max_results, sort_key, ascending)).await
}

#[tauri::command]
async fn search_rows(volume: String, first: u32, count: u32, state: tauri::State<'_, AppState>) -> Result<Vec<FileRow>, String> {
    let volume = state.volume(&volume)?;
    let start = std::time::Instant::now();
    log!("search_rows command called: first={}, count={}", first, count);
    let vm_guard = lock(&volume.vm);
    let vm = match vm_guard.as_ref() {
        Some(v) => v,
        None => {
            log!("search_rows: ViewModel is None, took {:?}", start.elapsed());
            return Ok(vec![]);
        }
    };

    let count = count.min(10_000);
    let mut buf = vec![Row::default(); count as usize];

    let actual = unsafe {
        ffi::wtng_vm_search_get_rows(vm.handle_const(), first, count, buf.as_mut_ptr())
    };
    let ffi_elapsed = start.elapsed();
    log!("search_rows: actual rows fetched from FFI = {}, took {:?}", actual, ffi_elapsed);

    let res: Vec<FileRow> = (0..actual as usize).map(|i| {
        let name = ffi::read_c_str(unsafe { ffi::wtng_vm_search_row_name(vm.handle_const(), first + i as u32) });
        let details = get_node_details_cached(buf[i].node_id, vm);
        FileRow {
            snapshot: vm.snapshot(),
            node_id: buf[i].node_id,
            name,
            path: details.path.clone(),
            logical: buf[i].logical,
            allocated: buf[i].allocated,
            mtime_unix: buf[i].mtime_unix,
            added_unix: details.added_unix,
            percent_parent: buf[i].percent_parent,
            is_dir: buf[i].is_dir != 0,
            app_id: details.app_id.clone(),
            app_label: details.app_label.clone(),
            category: details.category.clone(),
        }
    }).collect();
    log!("search_rows returning {} rows, total took {:?}", res.len(), start.elapsed());
    Ok(res)
}

#[tauri::command]
async fn get_insights(volume: String, insight_type: i32, state: tauri::State<'_, AppState>) -> Result<Vec<InsightItem>, String> {
    let volume = state.volume(&volume)?;
    blocking(move || {      // the first one waits until every file has its category
        let Ok(vm) = volume.shown(None) else { return Ok(vec![]) };
        let count = unsafe { ffi::wtng_vm_insight_count(vm.handle_const(), insight_type) };
        let mut buf = vec![FfiCategoryStat { bytes: 0, files: 0, percent: 0.0 }; count as usize];
        let actual = unsafe { ffi::wtng_vm_insight_get(vm.handle_const(), insight_type, buf.as_mut_ptr(), count) };
        Ok((0..actual as usize).map(|i| {
            let name = ffi::read_c_str(unsafe { ffi::wtng_vm_insight_name(vm.handle_const(), insight_type, i as u32) });
            let query = ffi::read_c_str(unsafe { ffi::wtng_vm_insight_query(vm.handle_const(), insight_type, i as u32) });
            InsightItem { name, query, bytes: buf[i].bytes, files: buf[i].files, percent: buf[i].percent }
        }).collect())
    }).await
}

fn treemap_of(vm: &View, node_id: u32, width: f32, height: f32) -> Treemap {
    let max_rects: u32 = 20000;
    let mut buf = vec![FfiTreemapRect { x: 0.0, y: 0.0, w: 0.0, h: 0.0,
        node_id: 0, depth: 0, is_dir: 0, _pad: 0 }; max_rects as usize];

    let treemap_start = std::time::Instant::now();
    let actual = unsafe {
        ffi::wtng_vm_treemap(vm.handle_const(), node_id, width, height, 8, 12.0, buf.as_mut_ptr(), max_rects)
    };
    let treemap_time = treemap_start.elapsed();

    let loop_start = std::time::Instant::now();
    let mut map = Treemap { snapshot: vm.snapshot(), ..Default::default() };
    let (mut folders, mut kinds) = (Places::default(), Places::default());
    for t in &buf[..actual as usize] {
        let name = ffi::read_c_str(unsafe { ffi::wtng_vm_node_name(vm.handle_const(), t.node_id) });
        let details = get_node_details_cached(t.node_id, vm);
        let ni = unsafe { ffi::wtng_vm_node_get(vm.handle_const(), t.node_id) };
        // One tile stands for all that is too small for a tile of its own; its area says how much that is.
        let rest = t.node_id == node_id && actual > 1;
        let share = if rest { (t.w as f64 * t.h as f64) / (width as f64 * height as f64) } else { 1.0 };
        let part = |bytes: u64| if rest { (bytes as f64 * share) as u64 } else { bytes };
        let px = |v: f32| (v * 100.0).round() / 100.0;      // nobody sees more, and it is much text
        let is_dir = t.is_dir != 0;
        let folder = if rest { None } else { details.path.strip_suffix(name.as_str()) };
        let flags = if is_dir { TILE_IS_DIR } else { 0 } | if folder.is_none() { TILE_OWN_PATH } else { 0 };
        let folder = folder.unwrap_or(&details.path);
        let kind = format!("{}\0{}\0{}", details.category, details.app_id.as_deref().unwrap_or(""), details.app_label.as_deref().unwrap_or(""));
        map.tiles.push(Tile(
            px(t.x), px(t.y), px(t.w), px(t.h), t.node_id, t.depth, flags,
            part(if is_dir { ni.subtree_logical } else { ni.logical }),
            part(if is_dir { ni.subtree_alloc } else { ni.allocated }),
            if rest { 0 } else { ni.mtime_unix },
            folders.of(folder, || map.folders.push(folder.to_string())),
            kinds.of(&kind, || map.kinds.push(TileKind {
                category: details.category.clone(), app_id: details.app_id.clone(), app_label: details.app_label.clone(),
            })),
            if rest { "smaller items".to_string() } else { name },
        ));
    }
    let loop_time = loop_start.elapsed();

    log!("get_treemap: actual={} tiles, treemap={:?}, loop={:?}, total={:?}",
             actual, treemap_time, loop_time, treemap_start.elapsed());
    map
}

#[tauri::command]
async fn get_treemap(volume: String, node_id: u32, width: f32, height: f32, snapshot: Option<u64>, state: tauri::State<'_, AppState>) -> Result<Treemap, String> {
    let volume = state.volume(&volume)?;
    blocking(move || {
        if snapshot.is_none() && lock(&volume.vm).is_none() { return Ok(Treemap::default()); }
        Ok(treemap_of(&*volume.shown(snapshot)?, node_id, width, height))
    }).await
}

// ---- System Volumes ----

#[derive(Serialize)]
struct SystemVolume {
    name: String,
    path: String,
    cap_gb: f64,
    used_gb: f64,
    kind: String,
}

/// For the check that starts a built package (tools/run_checks): with WTNG_STARTED_FILE set, the first question of the
/// page to the engine writes the engine's version into that file and ends the program. So the check knows that the
/// program started out of the package, found its page and its engine library, and that the two talk.
fn tell_started() {
    if let Some(file) = std::env::var_os("WTNG_STARTED_FILE") {
        let written = std::fs::write(&file, Engine::version());
        std::process::exit(if written.is_ok() { 0 } else { 3 });
    }
}

/// A drive as the engine lists it (wtng_volumes): the server and the other window have the same list.
#[derive(serde::Deserialize)]
struct EngineVolume {
    path: String,
    label: String,
    file_system: String,
    total: u64,
    free: u64,
    available: u64,
    network: bool,
    ready: bool,
}

/// What the page shows of a drive.
fn shown_volume(v: EngineVolume) -> SystemVolume {
    const GB: f64 = 1024.0 * 1024.0 * 1024.0;
    // Windows: "C:\"
    let letter = v.path.strip_suffix(":\\").filter(|l| l.len() == 1).map(str::to_string);
    let name = match &letter {
        Some(l) if v.label.trim().is_empty() => format!("{} ({}:)", if v.network { "Network Drive" } else { "Local Disk" }, l),
        Some(l) => format!("{} ({}:)", v.label, l),
        None if !v.label.is_empty() => v.label.clone(),
        None if v.path == "/" => "Root filesystem".to_string(),
        None => v.path.clone(),
    };
    let kind = if !v.ready {
        "off"
    } else if v.network {
        "net"
    } else if name.contains("Time Machine") {
        "tm"
    } else if matches!(v.file_system.to_lowercase().as_str(), "ntfs" | "ntfs3" | "fuseblk" | "msdos" | "vfat" | "fat" | "fat32" | "exfat" | "refs") {
        "win"
    } else {
        "ext"
    };
    // Used, as the page has always shown it: on Windows what is not free on the disk, elsewhere what this user
    // cannot write.
    let unused = if letter.is_some() { v.free } else { v.available };
    SystemVolume {
        name,
        cap_gb: v.total as f64 / GB,
        used_gb: v.total.saturating_sub(unused) as f64 / GB,
        kind: kind.to_string(),
        path: v.path,
    }
}

fn shown_volumes(listed: &str) -> Result<Vec<SystemVolume>, String> {
    let all: Vec<EngineVolume> = serde_json::from_str(listed).map_err(|e| e.to_string())?;
    Ok(all.into_iter().map(shown_volume).collect())
}

#[tauri::command]
async fn get_system_volumes() -> Result<Vec<SystemVolume>, String> {
    tell_started();
    // A network drive whose server is gone holds this up for less than a second: the engine waits no longer.
    shown_volumes(&ffi::read_owned_c_str(unsafe { ffi::wtng_volumes() }))
}

#[tauri::command]
async fn log_js(msg: String) -> Result<(), String> {
    log!("[JS LOG] {}", msg);
    Ok(())
}

// Exactly the path that was asked for, or an error: revealing some other file that happens
// to exist would mislead.
fn reveal_target(path: &str) -> Result<std::path::PathBuf, String> {
    let target = std::path::PathBuf::from(path);
    // The entry itself: a link whose target is gone can still be shown.
    std::fs::symlink_metadata(&target).map_err(|e| format!("{path}: {e}"))?;
    Ok(target)
}

#[tauri::command]
async fn show_in_folder(path: String) -> Result<(), String> {
    log!("show_in_folder called for: {}", path);
    let path_buf = reveal_target(&path)?;

    #[cfg(target_os = "windows")]
    {
        use std::os::windows::process::CommandExt;
        // Explorer has quoting rules of its own, and its exit code is 1 when all went well.
        let mut arg = std::ffi::OsString::from("/select,\"");
        arg.push(&path_buf);     // a path cannot hold a quotation mark
        arg.push("\"");
        std::process::Command::new("explorer.exe").raw_arg(arg).status().map_err(|e| e.to_string())?;
        Ok(())
    }

    #[cfg(target_os = "macos")]
    return run(std::process::Command::new("open").arg("-R").arg(&path_buf));

    #[cfg(not(any(target_os = "windows", target_os = "macos")))]
    {
        // The file manager marks the entry if it knows this call; else its folder is opened.
        let marked = run(std::process::Command::new("dbus-send").args([
            "--session", "--print-reply", "--reply-timeout=5000", "--dest=org.freedesktop.FileManager1", "/org/freedesktop/FileManager1",
            "org.freedesktop.FileManager1.ShowItems", &format!("array:string:{}", file_uri(&path_buf)), "string:",
        ]));
        marked.or_else(|_| run(std::process::Command::new("xdg-open").arg(path_buf.parent().unwrap_or(&path_buf))))
    }
}

/// Runs a program to its end; an error if it says that it failed.
#[cfg(any(test, not(target_os = "windows")))]
fn run(command: &mut std::process::Command) -> Result<(), String> {
    let name = command.get_program().to_string_lossy().into_owned();
    let out = command.stdin(std::process::Stdio::null()).output().map_err(|e| format!("{name}: {e}"))?;
    if out.status.success() {
        return Ok(());
    }
    let said = String::from_utf8_lossy(&out.stderr);
    Err(format!("{name}: {}", if said.trim().is_empty() { out.status.to_string() } else { said.trim().to_string() }))
}

/// `file://` and the path, every byte escaped that is not plain. (A comma would end the item for dbus-send.)
#[cfg(any(test, not(any(target_os = "windows", target_os = "macos"))))]
fn file_uri(path: &std::path::Path) -> String {
    let mut out = String::from("file://");
    for b in path.as_os_str().as_encoded_bytes() {
        match b {
            b'A'..=b'Z' | b'a'..=b'z' | b'0'..=b'9' | b'/' | b'-' | b'_' | b'.' | b'~' => out.push(*b as char),
            _ => out.push_str(&format!("%{b:02X}")),
        }
    }
    out
}

// Only a refusal tells that access is missing: a file that is not there tells nothing.
#[cfg(any(target_os = "macos", test))]
fn may_read_protected(probe: &std::path::Path) -> bool {
    !matches!(std::fs::File::open(probe), Err(e) if e.kind() == std::io::ErrorKind::PermissionDenied)
}

#[tauri::command]
async fn check_macos_fda() -> Result<bool, String> {
    #[cfg(target_os = "macos")]
    {
        Ok(may_read_protected(std::path::Path::new("/Library/Application Support/com.apple.TCC/TCC.db")))
    }
    #[cfg(not(target_os = "macos"))]
    {
        Ok(true)
    }
}

#[tauri::command]
async fn open_macos_fda_settings() -> Result<(), String> {
    #[cfg(target_os = "macos")]
    {
        let _ = std::process::Command::new("open")
            .arg("x-apple.systempreferences:com.apple.preference.security?Privacy_AllFiles")
            .status();
    }
    Ok(())
}

// ---- Main ----

fn main() {
    // Started by the scheduler of the system: no window.
    if std::env::args_os().skip(1).take(2).eq(["daily", "run"]) {
        std::process::exit(unsafe { ffi::wtng_daily_run() });
    }
    tauri::Builder::default()
        .manage(AppState::default())
        .invoke_handler(tauri::generate_handler![
            version,
            scan,
            cancel_scan,
            estimate_cache_delta,
            catch_up,
            get_snapshot,
            get_rows,
            largest_children,
            total_rows,
            toggle_expand,
            set_sort,
            set_zoom,
            get_breadcrumb,
            select_node,
            row_of,
            get_spent,
            get_about,
            get_trash,
            get_closed,
            get_space,
            get_growth,
            move_to_trash,
            get_daily,
            set_daily,
            search,
            search_rows,
            get_insights,
            get_treemap,
            get_system_volumes,
            log_js,
            show_in_folder,
            check_macos_fda,
            open_macos_fda_settings,
        ])
        .run(tauri::generate_context!())
        .expect("error while running the DiskWiz Tauri shell");
}


#[cfg(test)]
mod tests {
    use super::*;
    use std::mem::size_of;
    use std::path::PathBuf;
    use std::sync::atomic::AtomicBool;
    use std::sync::OnceLock;

    #[test]
    fn reveals_only_the_path_it_was_given() {
        let dir = temp_dir("reveal");
        let file = dir.join("a.txt");
        std::fs::write(&file, b"x").unwrap();
        assert_eq!(reveal_target(file.to_str().unwrap()), Ok(file.clone()));

        let missing = dir.join("absent");
        assert!(reveal_target(missing.to_str().unwrap()).is_err());
        // An existing folder tail under a prefix that does not exist is still missing.
        assert!(reveal_target("/no-such-root/a.txt").is_err());
        assert!(reveal_target("").is_err());
        std::fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn a_program_that_fails_is_an_error() {
        let cargo = |arg: &str| run(std::process::Command::new("cargo").arg(arg));
        assert_eq!(cargo("--version"), Ok(()));
        assert!(cargo("--no-such-option").unwrap_err().starts_with("cargo: "));
        assert!(run(&mut std::process::Command::new("wtng-no-such-program")).is_err());
    }

    #[test]
    fn a_path_becomes_an_address() {
        assert_eq!(file_uri(std::path::Path::new("/a b/50%,x\\y#?.txt")), "file:///a%20b/50%25%2Cx%5Cy%23%3F.txt");
        assert_eq!(file_uri(std::path::Path::new("/\u{444}")), "file:///%D1%84");
    }

    // Never the system's folder for temporary files: a test that is killed leaves its trees behind.
    fn temp_root() -> PathBuf {
        let scratch = concat!(env!("CARGO_MANIFEST_DIR"), "/../../../scratch/tmp");
        let dir = PathBuf::from(std::env::var_os("WTNG_TEST_TMPDIR").unwrap_or_else(|| scratch.into()));
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::canonicalize(dir).unwrap()
    }

    fn temp_dir(tag: &str) -> PathBuf {
        let stamp = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let dir = temp_root().join(format!("wtng_rs_{tag}_{}_{stamp}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::canonicalize(&dir).unwrap()
    }

    // The engine writes its cache under HOME / LOCALAPPDATA: keep tests out of the real one.
    fn isolate_cache() {
        static HOME: OnceLock<PathBuf> = OnceLock::new();
        extern "C" fn remove_home() {
            if let Some(home) = HOME.get() {
                let _ = std::fs::remove_dir_all(home);
            }
        }
        HOME.get_or_init(|| {
            let home = temp_dir("home");
            std::env::set_var(if cfg!(windows) { "LOCALAPPDATA" } else { "HOME" }, &home);
            // The directory is shared by all tests, so it goes when the test process does.
            unsafe { libc::atexit(remove_home) };
            home
        });
    }

    // canonicalize() on Windows yields a \\?\ path, which the shell never passes.
    fn plain(p: &std::path::Path) -> String {
        let s = p.to_string_lossy().into_owned();
        s.strip_prefix(r"\\?\").map(str::to_owned).unwrap_or(s)
    }

    fn scanned(tag: &str) -> (Volume, PathBuf, String) {
        isolate_cache();
        let root = temp_dir(tag);
        std::fs::write(root.join("файл.txt"), b"12345").unwrap();
        let state = Volume::new(Engine::new().unwrap());
        let path = plain(&root);
        let r = state.engine.scan_with_options(&path, false, false, |_, _, _| {});
        assert_eq!(r.ok, 1);
        state.refresh_view();
        (state, root, path)
    }

    fn rows(state: &Volume) -> Vec<(u32, String)> {
        let guard = lock(&state.vm);
        let vm = guard.as_ref().unwrap();
        let count = unsafe { ffi::wtng_vm_total_rows(vm.handle_const()) };
        let mut buf = vec![unsafe { std::mem::zeroed::<Row>() }; count as usize];
        let got = unsafe { ffi::wtng_vm_get_rows(vm.handle_const(), 0, count, buf.as_mut_ptr()) };
        buf[..got as usize]
            .iter()
            .map(|r| (r.node_id, get_node_details_cached(r.node_id, vm).path.clone()))
            .collect()
    }

    #[test]
    fn a_drive_of_the_engine_is_shown_as_the_page_knows_drives() {
        let listed = r#"[
            {"path":"/","label":"","file_system":"ext4","total":4294967296,"free":2147483648,"available":1073741824,"network":false,"ready":true},
            {"path":"/","label":"Macintosh HD","file_system":"apfs","total":1073741824,"free":0,"available":0,"network":false,"ready":true},
            {"path":"/Volumes/Time Machine 2","label":"Time Machine 2","file_system":"apfs","total":1,"free":1,"available":1,"network":false,"ready":true},
            {"path":"/media/u/stick","label":"stick","file_system":"fuseblk","total":1,"free":1,"available":1,"network":false,"ready":true},
            {"path":"/nas","label":"nas","file_system":"nfs4","total":8589934592,"free":1,"available":0,"network":true,"ready":true},
            {"path":"/gone","label":"gone","file_system":"cifs","total":0,"free":0,"available":0,"network":true,"ready":false},
            {"path":"C:\\","label":"","file_system":"NTFS","total":2147483648,"free":1073741824,"available":0,"network":false,"ready":true},
            {"path":"D:\\","label":"Data","file_system":"ReFS","total":1,"free":1,"available":1,"network":false,"ready":true},
            {"path":"Z:\\","label":"","file_system":"NTFS","total":1,"free":1,"available":1,"network":true,"ready":true}
        ]"#;
        let got = shown_volumes(listed).unwrap();
        let seen: Vec<(&str, &str, &str)> = got.iter().map(|v| (v.name.as_str(), v.path.as_str(), v.kind.as_str())).collect();
        assert_eq!(seen, [
            ("Root filesystem", "/", "ext"), ("Macintosh HD", "/", "ext"), ("Time Machine 2", "/Volumes/Time Machine 2", "tm"),
            ("stick", "/media/u/stick", "win"), ("nas", "/nas", "net"), ("gone", "/gone", "off"),
            ("Local Disk (C:)", "C:\\", "win"), ("Data (D:)", "D:\\", "win"), ("Network Drive (Z:)", "Z:\\", "net"),
        ]);
        // What this user cannot write counts as used; on Windows what is not free on the disk.
        assert_eq!((got[0].cap_gb, got[0].used_gb), (4.0, 3.0));
        assert_eq!((got[6].cap_gb, got[6].used_gb), (2.0, 1.0));
        assert_eq!((got[5].cap_gb, got[5].used_gb), (0.0, 0.0));
        assert!(shown_volumes("").is_err());
        assert!(shown_volumes("[]").unwrap().is_empty());
    }

    #[test]
    fn the_engine_lists_the_drives_of_this_computer() {
        let listed = ffi::read_owned_c_str(unsafe { ffi::wtng_volumes() });
        let got = shown_volumes(&listed).unwrap();
        assert!(!got.is_empty(), "{listed}");
        for v in &got {
            assert!(std::path::Path::new(&v.path).is_absolute(), "{}", v.path);
            assert!(!v.name.is_empty(), "{}", v.path);
            assert!(v.used_gb <= v.cap_gb, "{}", v.path);
        }
    }

    // The same numbers are static_asserted in capi/test/test_capi.cpp.
    #[test]
    fn struct_layouts_match_the_c_abi() {
        assert_eq!(size_of::<ffi::ScanResult>(), 80);
        assert_eq!(size_of::<ffi::DeltaEstimate>(), 24);
        assert_eq!(size_of::<ffi::SpentQuery>(), 40 + 2 * size_of::<usize>());
        assert_eq!(size_of::<ffi::GrowthQuery>(), 24);
        assert_eq!(size_of::<ffi::NodeInfo>(), 64);
        assert_eq!(size_of::<Row>(), 72);
        assert_eq!(size_of::<ffi::TreemapRect>(), 24);
        assert_eq!(size_of::<ffi::CategoryStat>(), 16);
        assert_eq!(size_of::<ffi::AppTag>(), 3 * size_of::<usize>());
    }

    #[test]
    fn rows_sort_by_what_the_ui_asks_for() {
        let (state, root, path) = scanned("sort");
        std::fs::create_dir(root.join(".ollama")).unwrap();
        state.engine.scan_with_options(&path, false, false, |_, _, _| {});
        state.refresh_view();
        let first = |key: i32, ascending: i32| {
            unsafe { ffi::wtng_vm_set_sort(state.vm.lock().unwrap().as_ref().unwrap().handle(), key, ascending) };
            rows(&state)[0].1.ends_with(".ollama")
        };
        assert!(!first(1, 0), "the file is larger");
        assert!(first(7, 0), "the one with an application");
        assert!(!first(7, 1));
        let guard = lock(&state.vm);
        let vm = guard.as_ref().unwrap();
        let details = get_node_details_cached(1, vm);
        assert_eq!(details.added_unix, unsafe { ffi::wtng_vm_node_added(vm.handle_const(), 1) });
        drop(guard);
        let _ = std::fs::remove_dir_all(root);
    }

    #[test]
    fn refresh_drops_details_cached_for_the_old_snapshot() {
        let (state, root, path) = scanned("cache");
        assert!(rows(&state)[0].1.ends_with("файл.txt"));

        // Larger than the old file, so it takes the first row and likely its node id.
        std::fs::write(root.join("bigger"), vec![0u8; 100]).unwrap();
        std::thread::sleep(std::time::Duration::from_millis(1100));
        assert!(state.engine.catch_up(&path, |_, _, _| {}) > 0);
        assert!(rows(&state)[0].1.ends_with("файл.txt"), "the old view is still the old snapshot");

        state.refresh_view();
        let after = rows(&state);
        assert_eq!(after.len(), 2);
        assert!(after[0].1.ends_with("bigger"), "{after:?}");
        assert!(after[1].1.ends_with("файл.txt"), "{after:?}");
        let _ = std::fs::remove_dir_all(root);
    }

    #[test]
    fn views_stay_usable_while_catching_up() {
        let (state, root, path) = scanned("concurrent");
        let stop = AtomicBool::new(false);
        std::thread::scope(|s| {
            for _ in 0..3 {
                s.spawn(|| {
                    while !stop.load(Ordering::Relaxed) {
                        for (_, p) in rows(&state) {
                            assert!(!p.is_empty());
                        }
                    }
                });
            }
            for i in 0..20 {
                std::fs::write(root.join(format!("f{i}")), vec![1u8; i + 1]).unwrap();
                state.engine.catch_up(&path, |_, _, _| {});
                state.refresh_view();
            }
            stop.store(true, Ordering::Relaxed);
        });
        std::thread::sleep(std::time::Duration::from_millis(1100));
        state.engine.catch_up(&path, |_, _, _| {});
        state.refresh_view();
        assert_eq!(rows(&state).len(), 21);
        let _ = std::fs::remove_dir_all(root);
    }

    #[test]
    fn every_volume_keeps_its_own_data() {
        isolate_cache();
        let state = AppState::default();
        let (a, b) = (temp_dir("vol_a"), temp_dir("vol_b"));
        std::fs::write(a.join("in_a"), b"1").unwrap();
        std::fs::write(b.join("in_b"), b"22").unwrap();
        for root in [&a, &b] {
            let v = state.volume(&plain(root)).unwrap();
            let r = scan_volume(&v, &plain(root), false, false, |_, _, _| {}).unwrap();
            assert!(r.ok && r.files == 1 && r.root_id != 0xFFFFFFFF);
        }
        let first = |root: &std::path::Path| rows(&state.volume(&plain(root)).unwrap())[0].1.clone();
        assert!(first(&a).ends_with("in_a"), "{}", first(&a));
        assert!(first(&b).ends_with("in_b"));
        std::thread::sleep(std::time::Duration::from_millis(1100));
        std::fs::write(a.join("later"), b"333").unwrap();
        // macOS may report a change some time after it was made.
        let reported = (0..100).any(|_| {
            catch_up_volume(&state.volume(&plain(&a)).unwrap(), &plain(&a), |_, _, _| {}).unwrap() > 0 || {
                std::thread::sleep(std::time::Duration::from_millis(100));
                false
            }
        });
        assert!(reported);
        assert!(first(&a).ends_with("later"));
        assert!(first(&b).ends_with("in_b"));
        for root in [a, b] { std::fs::remove_dir_all(root).unwrap(); }
    }

    #[test]
    fn tells_what_took_the_space() {
        let root = temp_dir("spent");
        std::fs::create_dir_all(root.join("sub")).unwrap();
        std::fs::write(root.join("sub").join("new.mp4"), vec![1u8; 50_000]).unwrap();
        std::fs::write(root.join("b.txt"), b"1").unwrap();
        let volume = Volume::new(Engine::new().unwrap());
        let report = scan_volume(&volume, &plain(&root), false, false, |_, _, _| {}).unwrap();
        let guard = lock(&volume.vm);
        let vm = guard.as_ref().unwrap();
        let now = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_secs() as i64;
        // As the web app sends it.
        let args = |more: serde_json::Value| {
            let mut q = serde_json::json!({"since": now - 86400, "until": now + 60, "day": 86400, "node": report.root_id, "max_files": 10});
            q.as_object_mut().unwrap().extend(more.as_object().unwrap().clone());
            serde_json::from_value::<SpentArgs>(q).unwrap()
        };
        // A place of its own for the history, so that the one of this user is not read.
        let history = std::ffi::CString::new(root.join("no history").to_string_lossy().as_bytes()).unwrap();
        let spent = |vm: &ViewModelHandle, args: &SpentArgs| spent(vm, Some(&history), args);
        let all = spent(vm, &args(serde_json::json!({}))).unwrap();
        assert_eq!(all["file_count"], 2);
        assert_eq!(all["files"][0]["name"], "new.mp4");
        assert_eq!(all["folders"][0]["name"], "sub");
        assert_eq!(all["heaps"], serde_json::json!([]));        // one large file is no heap
        let node = &all["folders"][0]["node"];
        assert_eq!(spent(vm, &args(serde_json::json!({"node": node}))).unwrap()["file_count"], 1);
        assert_eq!(spent(vm, &args(serde_json::json!({"app": "ollama"}))).unwrap()["file_count"], 0);
        assert!(spent(vm, &args(serde_json::json!({"category": "nonsense"}))).is_err());
        assert!(spent(vm, &args(serde_json::json!({"category": "a\u{0}b"}))).is_err());
        drop(guard);
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn keeps_a_state_a_day_and_compares_with_it() {
        let (volume, root, _) = scanned("growth");
        let kept = temp_dir("history");
        let dir = std::ffi::CString::new(plain(&kept)).unwrap();
        let ask = |volume: &Volume, more: serde_json::Value| {
            let guard = lock(&volume.vm);
            let mut q = serde_json::json!({"since": 0, "node": 0, "max_places": 10, "max_files": 10});   // as the web app sends it
            q.as_object_mut().unwrap().extend(more.as_object().unwrap().clone());
            growth(guard.as_ref().unwrap(), Some(&dir), &serde_json::from_value::<GrowthArgs>(q).unwrap())
        };
        assert_eq!(ask(&volume, serde_json::json!({})).unwrap(), serde_json::json!({"from": 0}));
        assert_eq!(remember(&volume, Some(&dir)), 1);
        assert_eq!(remember(&volume, Some(&dir)), 0);
        std::thread::sleep(std::time::Duration::from_millis(1100));   // a state is compared with earlier ones
        scan_volume(&volume, &plain(&root), false, false, |_, _, _| {}).unwrap();
        let same = ask(&volume, serde_json::json!({})).unwrap();
        assert_eq!(same["late"], true);
        assert_eq!(same["now"], same["before"]);
        assert!(same["places"].as_array().unwrap().iter().all(|p| p["change"] == 0));
        assert!(ask(&volume, serde_json::json!({"max_places": 0})).is_err());
        assert!(ask(&volume, serde_json::json!({"node": 4_000_000_000u32})).is_err());
        assert_eq!(remember(&Volume::new(Engine::new().unwrap()), Some(&dir)), -1);
        for d in [root, kept] { std::fs::remove_dir_all(d).unwrap(); }
    }

    // Only what is refused: the trash is the user's own. The engine's tests move real files and take them out again.
    #[test]
    fn only_what_the_user_saw_goes_to_the_trash() {
        let (volume, root, _) = scanned("trash");
        volume.refresh_view();
        let top = unsafe { ffi::wtng_session_root(volume.engine.handle()) };
        let err = trash_node(&volume, top, &plain(&root.join("other")), None).err().unwrap();
        assert!(err.contains("changed meanwhile"), "{err}");
        let err = trash_node(&volume, top, &plain(&root), None).err().unwrap();
        assert!(err.contains("all that was scanned"), "{err}");
        // The path fits, and still nothing goes if it was seen in another snapshot. The root is refused in any case.
        let seen = lock(&volume.vm).as_ref().unwrap().snapshot();
        let err = trash_node(&volume, top, &plain(&root), Some(seen)).err().unwrap();
        assert!(err.contains("all that was scanned"), "{err}");
        for other in [0, seen - 1, seen + 1, u64::MAX] {
            assert_eq!(trash_node(&volume, top, &plain(&root), Some(other)), Err(CHANGED.into()));
        }
        volume.engine.scan_with_options(&plain(&root), false, false, |_, _, _| {});
        volume.refresh_view();
        assert_eq!(trash_node(&volume, top, &plain(&root), Some(seen)), Err(CHANGED.into()));
        assert!(trash_node(&volume, u32::MAX, "", None).is_err());
        assert!(trash_node(&Volume::new(Engine::new().unwrap()), 0, "/", None).is_err());
        assert!(root.join("файл.txt").exists());
        std::fs::remove_dir_all(root).unwrap();
    }

    // Only what is refused before the scheduler of the system is asked: that is the user's own.
    #[test]
    fn a_folder_that_is_not_there_is_not_kept_every_day() {
        isolate_cache();
        let none = plain(&temp_root().join("wtng_no_such_folder"));
        tauri::async_runtime::block_on(async {
            assert_eq!(get_daily(none.clone()).await, Ok(false));
            assert!(set_daily(none.clone(), true).await.unwrap_err().contains("no such folder"));
            assert!(set_daily(none, false).await.unwrap_err().contains("not on the list"));
            assert!(get_daily("a\0b".into()).await.is_err());
            assert!(set_daily("a\0b".into(), true).await.is_err());
        });
    }

    #[test]
    fn the_way_to_a_deep_folder_is_whole() {
        use tauri::Manager;
        isolate_cache();
        let root = temp_dir("deep");
        // 64 with the root is what the first buffer holds; a short path, as Windows allows 260 characters.
        let mut deepest = root.clone();
        for _ in 0..70 {
            deepest.push("d");
        }
        std::fs::create_dir_all(&deepest).unwrap();
        let mock = tauri::test::mock_app();
        mock.manage(AppState::default());
        let app = mock.handle().clone();
        let path = plain(&root);
        tauri::async_runtime::block_on(async {
            let volume = app.state::<AppState>().volume(&path).unwrap();
            volume.engine.scan_with_options(&path, false, false, |_, _, _| {});
            volume.refresh_view();
            let mut node = unsafe { ffi::wtng_session_root(volume.engine.handle()) };
            for depth in 1..=70 {
                node = largest_children(path.clone(), node, 1, None, app.state()).await.unwrap()[0].node_id;
                if ![62, 63, 64, 70].contains(&depth) {
                    continue;
                }
                set_zoom(path.clone(), node, None, app.state()).await.unwrap();
                let way = get_breadcrumb(path.clone(), app.state()).await.unwrap();
                assert_eq!(way.len(), depth + 1);
                assert_eq!(way.last().unwrap().node_id, node);
            }
        });
        std::fs::remove_dir_all(root).unwrap();
    }

    // Every command that takes a node id, as the web view calls it.
    #[test]
    fn an_id_of_another_snapshot_is_refused_everywhere() {
        use tauri::Manager;
        isolate_cache();
        let root = temp_dir("stale");
        std::fs::create_dir(root.join("d")).unwrap();
        std::fs::write(root.join("d").join("inner.txt"), vec![1u8; 100]).unwrap();
        let mock = tauri::test::mock_app();
        mock.manage(AppState::default());
        let app = mock.handle().clone();
        let path = plain(&root);
        let volume = app.state::<AppState>().volume(&path).unwrap();
        // The errors of all of them, in one order.
        let ask = |node: u32, seen: Option<u64>| -> Vec<Option<String>> {
            let v = || path.clone();
            let spent = SpentArgs { since: 0, until: i64::MAX, day: 86400, max_files: 5, node, only_day: None, category: None, app: None };
            let period = SpentArgs { since: 0, until: i64::MAX, day: 86400, max_files: 0, node: 0, only_day: None, category: None, app: None };
            let growth = GrowthArgs { since: 0, node, max_places: 5, max_files: 5 };
            tauri::async_runtime::block_on(async {
                vec![
                    toggle_expand(v(), node, seen, app.state()).await.err(),
                    toggle_expand(v(), node, seen, app.state()).await.err(),       // closed again
                    select_node(v(), node, seen, app.state()).await.err(),
                    row_of(v(), node, seen, app.state()).await.err(),
                    get_treemap(v(), node, 800.0, 600.0, seen, app.state()).await.err(),
                    largest_children(v(), node, 5, seen, app.state()).await.err(),
                    set_zoom(v(), node, seen, app.state()).await.err(),
                    get_spent(v(), spent, seen, app.state()).await.err(),
                    get_growth(v(), growth, seen, app.state()).await.err(),
                    get_about(v(), node, period, seen, app.state()).await.err(),
                ]
            })
        };
        let now = || tauri::async_runtime::block_on(get_snapshot(path.clone(), app.state())).unwrap();
        assert!(now().is_none());
        assert!(ask(0, Some(0))[..7].iter().all(|e| e.as_deref() == Some(CHANGED)), "nothing was scanned, so no number is right");
        assert!(ask(0, None)[..7].iter().all(Option::is_none));

        let report = scan_volume(&volume, &path, false, false, |_, _, _| {}).unwrap();
        let first = now().unwrap();
        assert_eq!((first.snapshot, first.root_id), (report.snapshot, report.root_id));
        assert_eq!(ask(first.root_id, Some(first.snapshot)), vec![None; 10]);
        assert_eq!(ask(first.root_id, None), vec![None; 10], "the number may be left out");
        assert_eq!(ask(first.root_id, Some(first.snapshot + 1)), vec![Some(CHANGED.to_string()); 10]);

        // While the engine has a newer snapshot and the screen does not, the ids on the screen are good.
        volume.engine.scan_with_options(&path, false, false, |_, _, _| {});
        assert_eq!(ask(first.root_id, Some(first.snapshot)), vec![None; 10]);
        volume.refresh_view();
        let (total, zoomed) = (rows(&volume).len(), lock(&volume.vm).as_ref().unwrap().root());
        assert_eq!(ask(first.root_id, Some(first.snapshot)), vec![Some(CHANGED.to_string()); 10]);
        assert_eq!((rows(&volume).len(), lock(&volume.vm).as_ref().unwrap().root()), (total, zoomed), "and nothing was done");

        // What carries ids tells whose they are.
        let second = now().unwrap();
        assert!(second.snapshot > first.snapshot);
        let v = || path.clone();
        tauri::async_runtime::block_on(async {
            let row = &get_rows(v(), 0, 1, app.state()).await.unwrap()[0];
            assert_eq!((row.name.as_str(), row.snapshot), ("d", second.snapshot));
            assert_eq!(select_node(v(), row.node_id, Some(row.snapshot), app.state()).await.unwrap().unwrap().snapshot, second.snapshot);
            assert_eq!(get_breadcrumb(v(), app.state()).await.unwrap()[0].snapshot, second.snapshot);
            assert_eq!(get_treemap(v(), second.root_id, 800.0, 600.0, None, app.state()).await.unwrap().snapshot, second.snapshot);
            search(v(), "inner".into(), 10, 1, false, app.state()).await.unwrap();
            assert_eq!(search_rows(v(), 0, 10, app.state()).await.unwrap()[0].snapshot, second.snapshot);
            let query = serde_json::from_value(serde_json::json!({"since": 0, "until": 9_999_999_999i64, "day": 86400, "node": second.root_id, "max_files": 5})).unwrap();
            assert_eq!(get_spent(v(), query, None, app.state()).await.unwrap()["snapshot"], second.snapshot);
            // What a row is: the folder that was scanned, and the one row that is in it.
            let period = || serde_json::from_value::<SpentArgs>(serde_json::json!({"since": 0, "until": 9_999_999_999i64, "day": 86400, "node": 0, "max_files": 0})).unwrap();
            let top = get_about(v(), second.root_id, period(), None, app.state()).await.unwrap();
            assert_eq!((&top["snapshot"], &top["is_dir"], &top["node"]), (&second.snapshot.into(), &true.into(), &second.root_id.into()), "{top}");
            assert!(top["size"].as_u64().unwrap() > 0 && top["files"].as_u64().unwrap() > 0 && top["inside"].is_array(), "{top}");
            let inner = get_about(v(), row.node_id, period(), Some(row.snapshot), app.state()).await.unwrap();
            assert_eq!((inner["name"].as_str(), inner["path"].as_str().map(|p| p.ends_with('d'))), (Some("d"), Some(true)), "{inner}");
            assert!(get_about(v(), 4_000_000_000, period(), None, app.state()).await.is_err(), "no such row");
            let mut unknown = period();
            unknown.category = Some("no such".into());
            assert!(get_about(v(), row.node_id, unknown, None, app.state()).await.is_err());
            assert_eq!(get_growth(v(), GrowthArgs { since: 0, node: second.root_id, max_places: 5, max_files: 5 }, None, app.state()).await.unwrap()["snapshot"], second.snapshot);
            assert_eq!(get_trash(v(), app.state()).await.unwrap()["snapshot"], second.snapshot);
            let closed = get_closed(v(), 10, app.state()).await.unwrap();
            assert_eq!((&closed["snapshot"], &closed["count"], &closed["folders"]), (&second.snapshot.into(), &0.into(), &serde_json::json!([])), "{closed}");
        });
        // A node that is not there opens nothing.
        let open = || rows(&volume).len();
        let before = open();
        unsafe { ffi::wtng_vm_set_zoom(lock(&volume.vm).as_ref().unwrap().handle(), second.root_id) };
        assert!(tauri::async_runtime::block_on(select_node(v(), 4_000_000_000, None, app.state())).unwrap().is_none());
        assert_eq!(open(), before);
        lock(&app.state::<AppState>().volumes).clear();
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn a_search_that_comes_late_does_not_replace_a_newer_one() {
        let (volume, root, _) = scanned("late");
        std::fs::write(root.join("second"), b"12").unwrap();
        scan_volume(&volume, &plain(&root), false, false, |_, _, _| {}).unwrap();
        volume.searches.store(2, Ordering::Relaxed);        // the first one is still under way
        let ask = |this, text: &std::ffi::CStr| search_volume(&volume, this, text, 10, 0, true).map(|r| (r.count, r.matches, r.total_bytes));
        assert_eq!(ask(2, c"second"), Ok((1, 1, 2)));
        assert_eq!(ask(1, c""), Err(SEARCHED_AGAIN.into()));
        let guard = lock(&volume.vm);
        assert_eq!(unsafe { ffi::wtng_vm_search_matches(guard.as_ref().unwrap().handle_const()) }, 1);
        drop(guard);
        assert!(search_volume(&volume, 2, c"second", 10, -1, true).is_err(), "there is no such order");
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn a_treemap_names_each_folder_and_kind_once() {
        let (volume, root, path) = scanned("tiles");
        std::fs::create_dir(root.join("d")).unwrap();
        for i in 0..40 { std::fs::write(root.join("d").join(format!("{i}.mp4")), vec![1u8; 50_000]).unwrap(); }
        for i in 0..400 { std::fs::write(root.join("d").join(format!("{i}.txt")), b"1").unwrap(); }
        scan_volume(&volume, &path, false, false, |_, _, _| {}).unwrap();
        let view = volume.shown(None).unwrap();
        let zoom = view.root();
        let map = treemap_of(&view, zoom, 400.0, 300.0);
        assert_eq!(map.snapshot, view.snapshot());
        assert!(map.tiles.len() > 40, "{}", map.tiles.len());
        let mut once = map.folders.clone();
        once.sort();
        once.dedup();
        assert_eq!(once.len(), map.folders.len());
        assert!(map.folders.len() <= 4, "{:?}", map.folders);
        assert!(map.kinds.len() <= 4);
        for Tile(_, _, w, h, node, _, flags, logical, _, _, folder, kind, name) in &map.tiles {
            assert!(*w >= 0.0 && *h >= 0.0);
            let whole = if flags & TILE_OWN_PATH != 0 { map.folders[*folder].clone() } else { map.folders[*folder].clone() + name };
            assert_eq!(whole, get_node_details_cached(*node, &view).path);
            assert_eq!(map.kinds[*kind].category, get_node_details_cached(*node, &view).category);
            if name.ends_with(".mp4") { assert_eq!((*logical, flags & TILE_IS_DIR), (50_000, 0)); }
        }
        let bytes = serde_json::to_string(&map).unwrap().len();
        assert!(bytes / map.tiles.len() < 160, "{bytes} bytes for {} tiles", map.tiles.len());
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn a_long_query_keeps_its_view_and_leaves_the_lock() {
        let (volume, root, path) = scanned("long");
        let vm = volume.shown(None).unwrap();
        let old = vm.snapshot();
        assert!(volume.vm.try_lock().is_ok(), "a click can go on");
        volume.engine.scan_with_options(&path, false, false, |_, _, _| {});
        volume.refresh_view();
        let args = || SpentArgs { since: 0, until: i64::MAX, day: 86400, max_files: 5, node: vm.root(), only_day: None, category: None, app: None };
        let history = std::ffi::CString::new(root.join("no history").to_string_lossy().as_bytes()).unwrap();
        assert!(spent(&vm, Some(&history), &args()).unwrap()["file_count"].as_u64().unwrap() > 0, "the view that was asked still answers");
        assert_eq!(volume.shown(Some(old)).err().as_deref(), Some(CHANGED));
        assert!(volume.shown(None).unwrap().snapshot() > old);
        assert!(Volume::new(Engine::new().unwrap()).shown(None).is_err());
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn the_later_snapshot_stays_on_the_screen() {
        let (volume, root, path) = scanned("later");
        let old = View::new(&volume.engine).unwrap();
        volume.engine.scan_with_options(&path, false, false, |_, _, _| {});
        volume.refresh_view();
        let shown = lock(&volume.vm).as_ref().unwrap().snapshot();
        assert!(old.snapshot() < shown);
        volume.show(Some(old));      // as from a thread that was slower
        assert_eq!(lock(&volume.vm).as_ref().unwrap().snapshot(), shown);
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn the_largest_children_whatever_the_tree_shows() {
        use tauri::Manager;
        isolate_cache();
        let root = temp_dir("largest");
        std::fs::create_dir_all(root.join("d").join("deep")).unwrap();
        for (name, size) in [("d/deep/x.mp4", 600), ("d/a.txt", 300), ("d/b.txt", 100), ("top", 1)] {
            std::fs::write(root.join(name), vec![1u8; size]).unwrap();
        }
        let mock = tauri::test::mock_app();
        mock.manage(AppState::default());
        let app = mock.handle().clone();
        let path = plain(&root);
        let largest = |node: u32, max: u32| tauri::async_runtime::block_on(largest_children(path.clone(), node, max, None, app.state())).unwrap();
        assert!(largest(0, 5).is_empty(), "not scanned yet");
        let volume = app.state::<AppState>().volume(&path).unwrap();
        let report = scan_volume(&volume, &path, false, false, |_, _, _| {}).unwrap();
        let tree = |first: u32, count: u32| serde_json::to_value(tauri::async_runtime::block_on(get_rows(path.clone(), first, count, app.state())).unwrap()).unwrap();
        let before = tree(0, 100);
        assert_eq!(serde_json::to_value(largest(report.root_id, 100)).unwrap(), before, "a closed tree in its first order shows the same");

        let d = largest(report.root_id, 1)[0].node_id;
        let kids = largest(d, 100);
        assert_eq!(kids.iter().map(|r| (r.name.as_str(), r.subtree_logical, r.is_dir)).collect::<Vec<_>>(), [("deep", 600, true), ("a.txt", 300, false), ("b.txt", 100, false)]);
        assert!((kids[0].percent_parent - 0.6).abs() < 1e-6);
        assert!(kids[0].path.ends_with("/d/deep") && kids[0].subtree_files == 1 && kids[0].parent_id == d);
        assert_eq!(largest(d, 2).len(), 2);
        assert!(largest(d, 0).is_empty());
        assert!(largest(kids[1].node_id, 5).is_empty(), "a file");
        assert!(largest(u32::MAX, u32::MAX).is_empty());
        assert_eq!(tree(0, 100), before, "nothing was opened");
        lock(&app.state::<AppState>().volumes).clear();
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn a_failure_is_an_error_and_keeps_what_was_shown() {
        let (volume, root, _) = scanned("fail");
        let before = rows(&volume);
        let err = scan_volume(&volume, "/no/such/place", false, false, |_, _, _| {}).err().unwrap();
        assert!(!err.is_empty());
        assert_eq!(rows(&volume), before);
        assert!(catch_up_volume(&volume, "/no/such/place", |_, _, _| {}).is_err());
        assert_eq!(rows(&volume), before);
        // That nothing was saved yet is no failure.
        let fresh = Volume::new(Engine::new().unwrap());
        let unsaved = temp_dir("unsaved");
        assert!(!scan_volume(&fresh, &plain(&unsaved), true, true, |_, _, _| {}).unwrap().ok);
        std::fs::remove_dir_all(unsaved).unwrap();
        std::fs::remove_dir_all(root).unwrap();
    }

    // The commands themselves, as the web view calls them: from many threads, while files come and go, scans run
    // and are stopped. WTNG_STRESS_SECONDS makes it longer, for valgrind and the sanitizers.
    #[test]
    fn any_command_in_any_order() {
        use tauri::Manager;
        isolate_cache();
        let root = temp_dir("stress");
        let file = |n: u32| root.join(format!("d{}", n % 7)).join(format!("f{}.{}", n % 60, if n.is_multiple_of(2) { "cpp" } else { "mp4" }));
        for i in 0..300 {
            std::fs::create_dir_all(file(i).parent().unwrap()).unwrap();
            std::fs::write(file(i), vec![1u8; i as usize * 50]).unwrap();
        }
        let mock = tauri::test::mock_app();
        mock.manage(AppState::default());
        let app = mock.handle().clone();
        let path = plain(&root);
        scan_volume(&app.state::<AppState>().volume(&path).unwrap(), &path, false, false, |_, _, _| {}).unwrap();

        let seconds = std::env::var("WTNG_STRESS_SECONDS").ok().and_then(|s| s.parse().ok()).unwrap_or(1.5);
        let end = std::time::Instant::now() + std::time::Duration::from_secs_f64(seconds);
        let [answers, kept, refused] = [const { std::sync::atomic::AtomicUsize::new(0) }; 3];
        // A busy machine may have done nothing yet when the time is over: then it goes on.
        let more = || {
            let now = std::time::Instant::now();
            let done = answers.load(Ordering::Relaxed) > 20 && kept.load(Ordering::Relaxed) + refused.load(Ordering::Relaxed) > 0;
            now < end || (!done && now < end + std::time::Duration::from_secs(60))
        };
        let step = |seed: &mut u32| { *seed ^= *seed << 13; *seed ^= *seed >> 17; *seed ^= *seed << 5; *seed };     // xorshift
        std::thread::scope(|s| {
            s.spawn(|| {
                let mut dice = 1u32;
                while more() {
                    let at = file(step(&mut dice));
                    let _ = match step(&mut dice) % 5 {
                        0 => std::fs::remove_file(at),
                        1 => std::fs::remove_dir_all(at.parent().unwrap()),
                        _ => std::fs::create_dir_all(at.parent().unwrap()).and_then(|_| std::fs::write(&at, vec![2u8; step(&mut dice) as usize % 5000])),
                    };
                    std::thread::sleep(std::time::Duration::from_millis(2));
                }
            });
            s.spawn(|| {
                let mut dice = 2u32;
                while more() {
                    let volume = app.state::<AppState>().volume(&path).unwrap();
                    if step(&mut dice).is_multiple_of(3) {
                        let _ = tauri::async_runtime::block_on(estimate_cache_delta(path.clone(), app.state()));
                        volume.engine.catch_up(&path, |_, _, _| {});
                        volume.refresh_view();
                    } else {
                        let _ = scan_volume(&volume, &path, step(&mut dice).is_multiple_of(2), false, |_, _, _| {});     // may be stopped
                    }
                }
            });
            for seed in 3..6u32 {
                let (app, path, answers, kept, refused, more) = (&app, &path, &answers, &kept, &refused, &more);
                s.spawn(move || {
                    let mut dice = seed;
                    let mut on_screen: Vec<RowData> = Vec::new();     // rows as a page keeps them, while snapshots come and go
                    while more() {
                        let (what, node, v) = (step(&mut dice) % 20, step(&mut dice) % 400, path.clone());
                        let lucky = step(&mut dice).is_multiple_of(4);     // else no number is told
                        let now = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_secs() as i64;
                        tauri::async_runtime::block_on(async {
                            let seen = if lucky { get_snapshot(path.clone(), app.state()).await.unwrap().map(|s| s.snapshot) } else { None };
                            match what {
                                0 => for r in get_rows(v, node % 50, 40, app.state()).await.unwrap() { assert!(!r.path.is_empty()); },
                                1 => { total_rows(v, app.state()).await.unwrap(); }
                                2 => { let _ = toggle_expand(v, node, seen, app.state()).await; }
                                3 => { set_sort(v, (node % 8) as i32, node.is_multiple_of(2), app.state()).await.unwrap(); }
                                4 => { let _ = set_zoom(v, node, seen, app.state()).await; }
                                5 => { get_breadcrumb(v, app.state()).await.unwrap(); }
                                6 => { let _ = select_node(v, node, seen, app.state()).await; }
                                7 => { let _ = row_of(v, node, seen, app.state()).await; }
                                8 => { search(v, ["f1", "*.mp4", ">1k", "cat:code", ""][node as usize % 5].into(), 100, (node % 8) as i32, node.is_multiple_of(2), app.state()).await.map_or_else(|e| assert_eq!(e, SEARCHED_AGAIN), |_| ()); }
                                9 => { search_rows(v, node % 50, 50, app.state()).await.unwrap(); }
                                10 => { get_insights(v, (node % 4) as i32, app.state()).await.unwrap(); }
                                11 => { let _ = get_treemap(v, node, 800.0, 600.0, seen, app.state()).await; }
                                12 => {
                                    let period = || SpentArgs { since: now - 7 * 86400, until: now, day: 86400, max_files: 50, node, only_day: None, category: None, app: None };
                                    let _ = get_spent(v.clone(), period(), seen, app.state()).await;
                                    let _ = get_about(v, node, period(), seen, app.state()).await;
                                }
                                13 => { let _ = get_growth(v, GrowthArgs { since: now - 86400, node, max_places: 20, max_files: 20 }, seen, app.state()).await; }
                                14 => { get_trash(v.clone(), app.state()).await.unwrap(); get_closed(v, 5, app.state()).await.unwrap(); }
                                15 => { let _ = get_space(v, app.state()).await; }
                                16 => { assert!(move_to_trash(v, node, "/not/what/was/seen".into(), seen, app.state()).await.is_err()); }
                                17 => for r in largest_children(v.clone(), node, 10, seen, app.state()).await.unwrap_or_default() { assert_eq!(r.parent_id, node); },
                                // An id with its number is that file or nothing, however many snapshots came since.
                                18 => {
                                    for r in std::mem::take(&mut on_screen) {
                                        match select_node(v.clone(), r.node_id, Some(r.snapshot), app.state()).await {
                                            Ok(n) => { assert_eq!(n.unwrap().path, r.path); kept.fetch_add(1, Ordering::Relaxed); }
                                            Err(e) => { assert_eq!(e, CHANGED); refused.fetch_add(1, Ordering::Relaxed); }
                                        }
                                    }
                                    on_screen = get_rows(v, node % 50, 5, app.state()).await.unwrap();
                                }
                                _ => if node.is_multiple_of(10) { cancel_scan(v, app.state()).await.unwrap(); },
                            }
                        });
                        answers.fetch_add(1, Ordering::Relaxed);
                    }
                });
            }
        });
        println!("{answers:?} answers, {kept:?} ids were still good, {refused:?} were not");
        assert!(answers.load(Ordering::Relaxed) > 20);
        assert!(kept.load(Ordering::Relaxed) + refused.load(Ordering::Relaxed) > 0);
        assert_eq!(app.state::<AppState>().volumes.lock().unwrap().len(), 1);
        lock(&app.state::<AppState>().volumes).clear();     // tauri's mock app never frees its state: valgrind would blame us
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn a_lock_survives_a_panic_under_it() {
        let m = Arc::new(Mutex::new(1));
        let other = m.clone();
        let _ = std::thread::spawn(move || { let _held = other.lock().unwrap(); panic!("on purpose"); }).join();
        assert_eq!(*lock(&m), 1);
    }

    #[test]
    fn only_a_refusal_means_that_access_is_missing() {
        assert!(may_read_protected(std::path::Path::new("/no/such/file")));
    }
}
