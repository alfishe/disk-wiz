import React, { useState, useCallback, useEffect, useEffectEvent, useLayoutEffect, useRef } from 'react';
import type {
  AppState, AppMode, ProView, Appearance, ThemeKey,
  TreeNode, FileItem, Volume, MapTile,
  InsightPanel, InsightRow, TreeGridRow,
  NodeCat, TreeSort, NodeRef,
  Closed,
} from './types';
import { tilesOf, type Tile, type Treemap } from './tiles';
import { SORT, SORT_TEXT } from './types';
import {
  THEME_PALETTES, FAC_MAP, MOD_MAP, CAT_HUE, CAT_LABEL, KIND_META,
  catOf, catForLabel, queryForLabel,
  ACTIVITY_MAP, ACTIVITY_META, AGE_DAYS,
  toCss, colorOf, colorForNode, hueColor, extToGroup, sourceFor,
  formatSize, formatNum, pct, rootStyle, squarify, ageForMtime, legendOf, formatAge, ageText, dateText,
} from './theme';
import { useRows } from './data/rows';
import { dataProvider, USE_MOCK, NoSavedScan } from './data/provider';
import { getMockSearchRows } from './data/mock';
import { invoke } from '@tauri-apps/api/core';
import { OFFER_TRASH, loadSettings, saveSettings } from './settings';
import { insightSearch } from './insights';
import { engineFolderOf, folderOf, inFolder, toAbsolutePath, getAgeGroupRank, getSizeBucketRank } from './paths';
import { listen } from '@tauri-apps/api/event';

import { CatchUpProgress, type Progress } from './components/CatchUpProgress';
import TitleBar from './components/TitleBar';
import Rail from './components/Rail';
import TopBar from './components/TopBar';
import StatsRibbon from './components/StatsRibbon';
import { press } from './components/keys';
import TreeView from './components/TreeView';
import SpentView from './components/SpentView';
import FileView from './components/FileView';
import type { FileRow } from './components/FileView';
import TreemapView from './components/TreemapView';
import MapLegend from './components/MapLegend';
import MapTiles, { type DrawnTile } from './components/MapTiles';
import InsightsView from './components/InsightsView';
import SimpleView, { type SimpleRow } from './components/SimpleView';
import { ContextMenu, PropsDialog, Toast, InsightsContextMenu, FdaPromptDialog, TrashDialog, type TrashRequest } from './components/Overlays';
import type { PropsRow } from './components/Overlays';

/** What names a node to the backend: the number alone may be another file by now. */
const sent = (n: NodeRef) => ({ nodeId: n.node_id, snapshot: n.snapshot });

// ── Tree utilities ─────────────────────────────────────────────────────────────

function buildIndex(n: TreeNode, idx: Record<string, TreeNode>): void {
  idx[n.path] = n;
  n.children?.forEach(c => buildIndex(c, idx));
}

// The demo data has no dates, only an age, and what is on disk follows from the size.
function sortMock(nodes: TreeNode[], { key, ascending }: TreeSort): TreeNode[] {
  const age = { old: 0, mixed: 1, recent: 2 };
  const value = (n: TreeNode) => key === SORT.files ? n.count
    : key === SORT.modified || key === SORT.added ? age[n.age]
    : key === SORT.onDisk ? n.size * (FAC_MAP[n.cat] ?? 0.95) : n.size;
  const order = (a: TreeNode, b: TreeNode) => key === SORT.name ? a.name.localeCompare(b.name) : value(a) - value(b);
  return nodes.slice().sort((a, b) => ascending ? order(a, b) : order(b, a));
}

// ── Initial state ──────────────────────────────────────────────────────────────

const INITIAL_STATE: AppState = {
  appearance:'dark', theme:'blue', colorBy:'size', mode:'pro', proView: USE_MOCK ? 'tree' : 'spent',
  selectedPath:'/', expanded:{'/':true,'/Users':true,'/Users/alex':true,'/Applications':true},
  searchQuery:'', searchMax:1000,
  scanning:false, revealFrac:1, tmW:0, tmH:0, mapW:0, mapH:0,
  lensTag:null, ctx:null, insightsCtx:null, propsFile:null, toastMsg:null,
  volIdx:0, volMenu:false, bcMenu:false,
};

// ── App ────────────────────────────────────────────────────────────────────────

interface SmallMapTile extends DrawnTile {
  name: string; showLabel: boolean;
  labelStyle: React.CSSProperties; nameStyle: React.CSSProperties;
  cat: NodeCat;
}

const MOCK_NOW = Date.now();
const smallMapLabel = (t: SmallMapTile) => t.showLabel && <div style={t.labelStyle}><div style={t.nameStyle}>{t.name}</div></div>;

export default function App() {
  const [kept] = useState(loadSettings);
  const [S, setS] = useState<AppState>({ ...INITIAL_STATE, ...kept.look });
  const [searchQueryInput, setSearchQueryInput] = useState(INITIAL_STATE.searchQuery);
  const T = THEME_PALETTES[S.theme];
  const st = useCallback((patch: Partial<AppState>) => setS(p => ({ ...p, ...patch })), []);
  const toastTimer = useRef<ReturnType<typeof setTimeout> | null>(null);
  const toast = useCallback((msg: string) => {
    if (toastTimer.current) clearTimeout(toastTimer.current);
    st({ toastMsg: msg, ctx: null });
    toastTimer.current = setTimeout(() => st({ toastMsg: null }), 2600);
  }, [st]);

  const [volumes, setVolumes] = useState<Volume[]>([]);
  const [byPath, setByPath] = useState<Record<string, TreeNode>>({});
  const [volRoots, setVolRoots] = useState<TreeNode[]>([]);
  // What the system says of the disks, by path; asked again whenever the files changed.
  const [space, setSpace] = useState<Record<string, { cap: number; used?: number }>>({});

  // ── Real backend virtualized states ──────────────────────────────────────────
  const [treeScroll, setTreeScroll] = useState<{ index: number } | null>(null);
  const [fileScroll, setFileScroll] = useState<{ index: number } | null>(null);
  const fileToShow = useRef<number | null>(null);      // once the list of its folder is there
  const [treeSort, setTreeSort] = useState<TreeSort>(kept.sort ?? { key: SORT.size, ascending: false });
  const [fileSort, setFileSort] = useState<TreeSort>(kept.fileSort ?? { key: SORT.size, ascending: false });
  const treeSortRef = useRef(treeSort);   // for callbacks that outlive a render
  const [realCrumbs, setRealCrumbs] = useState<{ label: string; path: string; snapshot?: number }[]>([]);
  const [realSelectedNode, setRealSelectedNode] = useState<any | null>(null);
  const [realVolumeRootNode, setRealVolumeRootNode] = useState<any | null>(null);
  const [realMapTiles, setRealMapTiles] = useState<MapTile[]>([]);
  const [realTmTiles, setRealTmTiles] = useState<SmallMapTile[]>([]);
  const [mapGenW, setMapGenW] = useState(1000);
  const [mapGenH, setMapGenH] = useState(600);
  const [tmGenW, setTmGenW] = useState(1000);
  const [tmGenH, setTmGenH] = useState(120);
  const [zoomNodeId, setZoomNodeId] = useState<number>(0);
  const [realInsightsPanels, setRealInsightsPanels] = useState<InsightPanel[]>([]);
  const [closed, setClosed] = useState<Closed>();
  const [searchBytes, setSearchBytes] = useState(0);
  const [realSearchFoot, setRealSearchFoot] = useState<string>('0 files · 0 GB');
  const [searchLoading, setSearchLoading] = useState(false);
  const [searchError, setSearchError] = useState('');
  const selectRequest = useRef(0);
  const treeRequest = useRef(0);
  // Treemap caching refs
  const prevVolIdxRef = useRef<number | null>(null);
  const mainTreemapCacheRef = useRef<Tile[] | null>(null);
  const miniTreemapCacheRef = useRef<Tile[] | null>(null);
  // What the kept tiles were laid out for: volume, zoom and size.
  const mainTreemapKeyRef = useRef('');
  const miniTreemapKeyRef = useRef('');
  const mainMapRequest = useRef(0);
  const miniMapRequest = useRef(0);
  const scanRunning = useRef(false);
  const [scanningPath, setScanningPath] = useState<string | null>(null);
  const [scanError, setScanError] = useState<{ path: string; text: string } | null>(null);
  const [scanElapsed, setScanElapsed] = useState(0);
  const [scanProgress, setScanProgress] = useState<Progress | null>(null);
  const [fdaDialogOpen, setFdaDialogOpen] = useState(false);
  const [fdaPendingScan, setFdaPendingScan] = useState<(() => void) | null>(null);
  const [cacheDelta, setCacheDelta] = useState<{ events: number, bytes_changed: number } | null>(null);

  // ── Centralized data epoch — increments whenever backend data changes ────────
  const [dataEpoch, setDataEpoch] = useState(0);
  const bumpEpoch = useCallback(() => setDataEpoch(e => e + 1), []);

  // Asks about the volume on screen. If another one is on screen by the time the answer comes,
  // nobody waits for it any more, so the promise stays open and what follows it never runs.
  const volPathRef = useRef('');
  const rootIdRef = useRef(0);
  useLayoutEffect(() => {      // before any effect that asks
    volPathRef.current = volumes[S.volIdx]?.root.path ?? '';
    rootIdRef.current = volumes[S.volIdx]?.rootId ?? 0;
  });
  // A node id means something within one snapshot: what has an id also has the number of its snapshot, and both go
  // back together. The backend refuses them once it shows another snapshot. The root is the root in all of them.
  const zoomSnapshot = useRef<number | undefined>(undefined);
  const setZoom = useCallback((n: NodeRef) => { zoomSnapshot.current = n.snapshot; setZoomNodeId(n.node_id); }, []);
  const rootRef = (): NodeRef => ({ node_id: rootIdRef.current });
  const ask = useCallback(async <R,>(command: string, args: Record<string, unknown> = {}): Promise<R> => {
    const volume = volPathRef.current;
    const answer = await invoke<R>(command, { volume, ...args });
    return volume === volPathRef.current ? answer : new Promise<R>(() => {});
  }, []);

  const treeRows = useRows((first, count) => ask<any[]>('get_rows', { first, count }), e => toast('The rows could not be read: ' + e));
  const foundRows = useRows((first, count) => ask<any[]>('search_rows', { first, count }), e => toast('The results could not be read: ' + e));
  const { clear: clearTree, reload: reloadTree } = treeRows;
  const { clear: clearFound } = foundRows;

  const clearPanelContent = useCallback(() => {
    clearTree();
    setTreeScroll(null);
    setRealMapTiles([]);
    setRealTmTiles([]);
    setRealInsightsPanels([]);
    clearFound();
    setRealSelectedNode(null);
    setRealVolumeRootNode(null);
    setRealCrumbs([]);
    setRealSearchFoot('0 files · 0 GB');
  }, [clearTree, clearFound]);

  // A scan of another volume does not get in the way of this one.
  const scanningHere = S.scanning && (USE_MOCK || scanningPath === volumes[S.volIdx]?.root.path);
  const isBlocked = !USE_MOCK && (
    !volRoots[S.volIdx] ||
    volRoots[S.volIdx].count === 0 ||
    scanningHere
  );

  const handleOpenFdaSettings = useCallback(async () => {
    try { await dataProvider.openFdaSettings(); } catch (e) { toast('The settings could not be opened: ' + e); }
  }, [toast]);

  function sortTree(sort: TreeSort) {
    treeSortRef.current = sort;
    setTreeSort(sort);
    void refreshTree();
  }

  /** `show`: this row has to be on screen afterwards. */
  const refreshTree = useCallback(async (show?: NodeRef) => {
    if (USE_MOCK) return;
    const mine = ++treeRequest.current;
    try {
      // This side owns the order: a new snapshot starts with the default one.
      await ask('set_sort', { sortKey: treeSortRef.current.key, ascending: treeSortRef.current.ascending });
      const total = await ask<number>('total_rows');
      if (mine !== treeRequest.current) return;
      await reloadTree(total);
      if (show === undefined || mine !== treeRequest.current) return;
      const index = await ask<number | null>('row_of', sent(show));
      if (index !== null && mine === treeRequest.current) setTreeScroll({ index });
    } catch (e) {
      if (mine === treeRequest.current) toast('The tree could not be read: ' + e);
    }
  }, [ask, reloadTree, toast]);

  /** A row as it is drawn. Called for the rows on screen only. */
  function treeRow(i: number): TreeGridRow | undefined {
    const n = treeRows.at(i);
    if (!n) return undefined;
      const isSel = n.node_id === realSelectedNode?.node_id;
      const cat = catOf(n);
      const age = ageForMtime(n.mtime_unix);
      const clr = colorForNode(cat, age, i, treeRows.total, T, S.colorBy);
      const dotClr = toCss(clr);
      const p = n.percent_parent * 100;
      
      const sizeText = formatSize(n.subtree_logical / (1024*1024*1024));
      const allocText = formatSize(n.subtree_alloc / (1024*1024*1024));
      const filesText = formatNum(n.subtree_files);
      const foldersText = n.is_dir ? formatNum(n.subtree_dirs - 1) : '';      // in it: not itself
      const modifiedDate = dateText(n.mtime_unix);
      
      const absPath = toAbsolutePath(n.path, vol?.root?.path || '/', vol?.root?.name || '');

      return {
        path: n.node_id.toString(),
        name: n.name,
        hasChildren: n.child_count > 0,
        expanded: n.is_expanded, depth: n.depth,
        indentStyle: { width: n.depth * 16, flexShrink: 0 },
        caretBox: { width: 16, height: 16, display: 'flex', alignItems: 'center', justifyContent: 'center', flexShrink: 0, cursor: 'pointer' },
        caretStyle: { transform: n.is_expanded ? 'rotate(90deg)' : 'none', transition: 'transform 0.15s', color: 'var(--tx-dim)' },
        dotStyle: { width: 9, height: 9, borderRadius: 3, flexShrink: 0, background: dotClr, marginRight: 4 },
        nameStyle: { fontSize: 13, fontWeight: 600, color: isSel ? 'var(--ac)' : 'var(--tx)', overflow: 'hidden', textOverflow: 'ellipsis', whiteSpace: 'nowrap' },
        rowStyle: { display: 'flex', alignItems: 'center', gap: 10, padding: '7px 16px', borderBottom: '1px solid var(--bdsoft)', cursor: 'pointer', background: isSel ? 'rgba(var(--ac-rgb),0.07)' : 'transparent' },
        pctBarStyle: { width: `${Math.max(2, p)}%`, height: '100%', background: dotClr, borderRadius: 3 },
        pctText: pct(p),
        sizeText,
        allocText,
        filesText,
        foldersText,
        modified: ageText(n.mtime_unix),
        added: ageText(n.added_unix),
        unreadable: !!n.unreadable,
        shared: !!n.shared,
        tooltipText: `${n.unreadable ? 'Could not be read: what is in it is not counted\n' : ''}${n.shared ? 'A hard link or a clone: takes no space of its own, its bytes are counted at another file\n' : ''}Path: ${absPath}
Size: ${sizeText}
Allocated: ${allocText}
${n.is_dir ? `Folders: ${foldersText}\n` : ''}Files: ${filesText}
Modified: ${modifiedDate}
Added: ${dateText(n.added_unix)}${n.is_dir ? '' : `\nCategory: ${CAT_LABEL[cat]}`}${n.app_label ? `\nApplication: ${n.app_label}` : ''}`,
        onRowClick: () => selectRealNode(n),
        onToggle: (e: React.SyntheticEvent) => toggleRealNode(n, e),
        onCtx: (e: React.MouseEvent) => { e.preventDefault(); openCtxRealNode(e, n); },
      };
  }

  // `reveal`: the choice was made outside the tree, so the tree has to open up to it.
  const selectRealNode = useCallback(async (node: NodeRef, reveal = false) => {
    if (USE_MOCK) return undefined;
    const mine = ++selectRequest.current;
    try {
      const nodeInfo = await ask<any>('select_node', sent(node));
      if (mine !== selectRequest.current) return undefined;   // a later click won
      if (nodeInfo) {
        setRealSelectedNode(nodeInfo);
        if (node.node_id === rootIdRef.current) {
          setRealVolumeRootNode(nodeInfo);
        }
      }
      if (reveal) void refreshTree(node);
      const crumbsData = await ask<any[]>('get_breadcrumb');
      if (mine !== selectRequest.current) return undefined;
      setRealCrumbs(crumbsData.map(c => ({
        label: c.name,
        path: c.node_id.toString(),
        snapshot: c.snapshot,
      })));
      return nodeInfo;
    } catch (e) {
      if (mine === selectRequest.current) toast(String(e));
      return undefined;
    }
  }, [ask, refreshTree, toast]);

  async function toggleRealNode(node: NodeRef, e: React.SyntheticEvent) {
    e.stopPropagation();
    if (USE_MOCK) return;
    try {
      await ask('toggle_expand', sent(node));
      await refreshTree();
    } catch (e) {
      toast(String(e));
    }
  }

  // A tile knows less than a row, so it is asked for first. That selects it, as a click does.
  function openCtxTile(e: React.MouseEvent, tile: Tile) {
    e.preventDefault(); e.stopPropagation();
    const at = { clientX: e.clientX, clientY: e.clientY };
    void selectRealNode(tile, true).then(node => { if (node) openCtxRealNode(at, node, true); });
  }

  function openCtxRealNode(e: { clientX: number; clientY: number; preventDefault?: () => void; stopPropagation?: () => void }, node: any, fromMap = false) {
    e.preventDefault?.(); e.stopPropagation?.();
    const mw = 232, mh = 320;
    let x = e.clientX, y = e.clientY;
    if (x + mw > window.innerWidth)  x = window.innerWidth  - mw - 8;
    if (y + mh > window.innerHeight) y = window.innerHeight - mh - 8;
    const isFolder = !!node.is_dir;
    const cat = catOf(node);
    const size = ((isFolder ? node.subtree_logical : node.logical) ?? node.logical) / (1024*1024*1024);   // of a folder: with what is in it
    const vol = volumes[S.volIdx];
    const absPath = toAbsolutePath(node.path, vol?.root?.path || '/', vol?.root?.name || '');
    const ext = node.name.includes('.') ? node.name.split('.').pop() || '' : '';
    
    const parentPath = folderOf(absPath);
    const fakeFile: FileItem & { isFolder: boolean; kidCount: number; appLabel?: string; catLabel?: string; modifiedText: string; addedText: string } = {
      id: node.node_id, snapshot: node.snapshot, name: node.name, ext, cat,
      size, alloc: ((isFolder ? node.subtree_alloc : node.allocated) ?? node.allocated) / (1024*1024*1024),
      days: 120, t: node.mtime_unix * 1000,
      path: parentPath, full: absPath,
      isFolder, kidCount: node.child_count || 0,
      appLabel: node.app_label || undefined,
      catLabel: isFolder ? undefined : CAT_LABEL[cat],
      modifiedText: dateText(node.mtime_unix), addedText: dateText(node.added_unix),
    };
    st({ ctx: { x, y, file: fakeFile, folder: isFolder ? node.path : engineFolderOf(node.path), fromMap } });
  }

  async function refreshMainTreemap() {
    if (USE_MOCK) return;
    const mine = ++mainMapRequest.current;
    try {
      const vol = volumes[S.volIdx];
      let W = S.mapW || 1000;
      let H = S.mapH || 600;
      
      let rawTiles = mainTreemapCacheRef.current;
      const key = `${S.volIdx}|${zoomNodeId}|${W}|${H}`;

      if (!rawTiles || mainTreemapKeyRef.current !== key) {
        rawTiles = tilesOf(await ask<Treemap>('get_treemap', { nodeId: zoomNodeId, snapshot: zoomSnapshot.current, width: W, height: H }));
        if (mine !== mainMapRequest.current) return;     // another zoom or size was asked for since
        mainTreemapCacheRef.current = rawTiles;
        mainTreemapKeyRef.current = key;
      }

      const mapped = rawTiles.map((t, i) => {
        const cat = catOf(t);
        const hue = (CAT_HUE as any)[cat] ?? 250;
        const big = t.w > 48 && t.h > 30;
        const absPath = toAbsolutePath(t.path, vol?.root?.path || '/', vol?.root?.name || '');
        return {
          key: `m${i}`, cat,
          path: t.path, rest: t.node_id === zoomNodeId && rawTiles.length > 1,
          onClick: () => t.is_dir ? zoomRealNode(t) : selectRealNode(t, true),
          onCtx: (e: React.MouseEvent) => openCtxTile(e, t),
          label: big,
          name: t.name,
          sizeText: formatSize(t.logical / (1024*1024*1024)),
          x: t.x,
          y: t.y,
          w: t.w,
          h: t.h,
          color: toCss([0.66, 0.16, hue]),
          tooltip: `${absPath}\nSize: ${formatSize(t.logical / (1024*1024*1024))} (${formatSize(t.allocated / (1024*1024*1024))} on disk)${t.app_label ? `\nApplication: ${t.app_label}` : ''}`,
          labelStyle: { position: 'absolute' as const, left: 3, top: 2, right: 3, display: 'flex', fontSize: 10, fontWeight: 600, color: 'rgba(255,255,255,0.9)', pointerEvents: 'none' as const, overflow: 'hidden' },
        } as MapTile;
      });
      setMapGenW(W);
      setMapGenH(H);
      setRealMapTiles(mapped);
    } catch (e) {
      console.error("refreshMainTreemap error:", e);
    }
  }

  async function refreshMiniTreemap() {
    if (USE_MOCK) return;
    const mine = ++miniMapRequest.current;
    try {
      const vol = volumes[S.volIdx];
      const W = S.tmW || 1000;
      const H = S.tmH || 120;
      
      let rawTiles = miniTreemapCacheRef.current;
      const key = `${S.volIdx}|${zoomNodeId}|${W}|${H}`;

      if (!rawTiles || miniTreemapKeyRef.current !== key) {
        rawTiles = tilesOf(await ask<Treemap>('get_treemap', { nodeId: zoomNodeId, snapshot: zoomSnapshot.current, width: W, height: H }));
        if (mine !== miniMapRequest.current) return;
        miniTreemapCacheRef.current = rawTiles;
        miniTreemapKeyRef.current = key;
      }
      
      // Sort a copy of rawTiles by size descending to get size ranks
      const sortedIndices = rawTiles
        .map((t, i) => ({ size: t.logical, i }))
        .sort((a, b) => b.size - a.size);
      const sizeRanks = new Array(rawTiles.length);
      sortedIndices.forEach((item, rank) => {
        sizeRanks[item.i] = rank;
      });

      const mapped = rawTiles.map((t, idx) => {
        const cat = catOf(t);
        const rank = S.colorBy === 'size' ? sizeRanks[idx] : idx;
        const ca = colorForNode(cat, ageForMtime(t.mtime_unix), rank, rawTiles.length, T, S.colorBy);
        const L = ca[0], color = toCss(ca);
        const on = t.node_id === realSelectedNode?.node_id;
        const showLabel = t.w > 50 && t.h > 22;
        const ns = t.w > 120 && t.h > 54 ? 14 : t.w > 78 && t.h > 40 ? 12.5 : 11;
        const absPath = toAbsolutePath(t.path, vol?.root?.path || '/', vol?.root?.name || '');
        return {
          key: t.node_id.toString(), cat,
          name: t.name,
          sizeText: formatSize(t.logical / (1024*1024*1024)),
          showLabel,
          onClick: () => selectRealNode(t, true),
          onCtx: (e: React.MouseEvent) => openCtxTile(e, t),
          x: t.x,
          y: t.y,
          w: t.w,
          h: t.h,
          color,
          on,
          tooltip: `${absPath}\nSize: ${formatSize(t.logical / (1024*1024*1024))} (${formatSize(t.allocated / (1024*1024*1024))} on disk)${t.app_label ? `\nApplication: ${t.app_label}` : ''}`,
          labelStyle: { position:'absolute', left:0, top:0, padding:'7px 9px', right:0 } as React.CSSProperties,
          nameStyle:  { fontSize:`${ns}px`, fontWeight:700, color: L > 0.55 ? 'rgba(0,0,0,0.85)' : 'rgba(255,255,255,0.92)', lineHeight:1.12, whiteSpace:'nowrap', overflow:'hidden', textOverflow:'ellipsis' } as React.CSSProperties,
        };
      });
      setTmGenW(W);
      setTmGenH(H);
      setRealTmTiles(mapped);
    } catch (e) {
      console.error("refreshMiniTreemap error:", e);
    }
  }

  async function zoomRealNode(node: NodeRef) {
    if (USE_MOCK) return;
    try {
      await ask('set_zoom', sent(node));
      setZoom(node);
      await selectRealNode(node, true);   // the zoom also makes this folder the top of the tree
    } catch (e) {
      toast(String(e));
    }
  }

  /** The map of the folder that it is in, with it outlined. */
  async function revealOnMap(node: NodeRef) {
    try {
      const info = await ask<any>('select_node', sent(node));
      if (!info) return;
      const folder: NodeRef = info.node_id === rootIdRef.current ? rootRef() : { node_id: info.parent_id, snapshot: info.snapshot };
      await ask('set_zoom', sent(folder));
      setZoom(folder);
      await selectRealNode(node, true);
    } catch (e) {
      toast(String(e));
    }
  }

  // Centralized panel dispatcher — refreshes whichever panel is active + mini treemap.
  async function refreshActivePanel() {
    if (USE_MOCK) return;
    switch (S.proView) {
      case 'map':      await refreshMainTreemap(); break;
      case 'file':     await refreshSearch(); break;
      case 'insights': await refreshInsights(); break;
      case 'tree': case 'spent': break;      // these follow the data by themselves
    }
    // The small treemap is drawn outside full-map mode. It keeps its tiles until the data,
    // zoom or size changes, so calling it on a mere panel switch costs no backend work.
    if (S.proView !== 'map') await refreshMiniTreemap();
  }

  async function refreshInsights() {
    if (USE_MOCK) return;
    try {
      const panels: InsightPanel[] = [];
      const mkPanelRows = (card: string, rawItems: any[], colorFn: (name: string, i: number) => string) => {
        const tot = rawItems.reduce((s, e) => s + e.bytes, 0) || 1;
        const max = Math.max(...rawItems.map(e => e.bytes), 1e-9);
        const stacked = rawItems.map((e, i) => ({
          style: { width: `${e.percent * 100}%`, height: '100%', background: colorFn(e.name, i), filter: 'saturate(1.35) brightness(1.08)', boxShadow: i > 0 ? 'inset 1px 0 0 rgba(255,255,255,0.16)' : 'none' } as React.CSSProperties,
        }));
        const rows: InsightRow[] = rawItems.map((e, i) => ({
          label: e.name,
          dotColor: colorFn(e.name, i),
          sizeText: formatSize(e.bytes / (1024*1024*1024)),
          pctText: `${(e.percent * 100).toFixed(1)}%`,
          countText: formatNum(e.files),
          barStyle: { width: `${Math.max(2, e.bytes / max * 100)}%`, height: '100%', background: colorFn(e.name, i), borderRadius: 3 } as React.CSSProperties,
          query: e.query, onClick: () => searchInsight(card, e.name, e.query),
        }));
        return { tot, stacked, rows };
      };

      const catItems = await ask<any[]>('get_insights', { insightType: 0 });
      if (catItems.length > 0) {
        const r = mkPanelRows('By category', catItems, (name) => {
          const cat = catForLabel(name);
          return colorOf(cat, T);
        });
        panels.push({ title: 'By category', sub: 'File types across the selected volume', totalText: formatSize(r.tot / (1024*1024*1024)), stacked: r.stacked, rows: r.rows });
      }

      const ageItems = await ask<any[]>('get_insights', { insightType: 1 });
      if (ageItems.length > 0) {
        const sortedAgeItems = [...ageItems].sort((a, b) => getAgeGroupRank(a.name) - getAgeGroupRank(b.name));
        const colors = [hueColor(262), hueColor(222), hueColor(182), hueColor(140), hueColor(74)];
        const r = mkPanelRows('By age', sortedAgeItems, (name) => {
          const rank = getAgeGroupRank(name);
          return colors[rank] || hueColor(200);
        });
        panels.push({ title: 'By age', sub: 'Newest → oldest · when files were last modified', totalText: formatSize(r.tot / (1024*1024*1024)), stacked: r.stacked, rows: r.rows });
      }

      const extItems = await ask<any[]>('get_insights', { insightType: 2 });
      if (extItems.length > 0) {
        const r = mkPanelRows('By extension', extItems, (name) => {
          const ext = name.replace(/^\./, '');
          const g = extToGroup(ext);
          return hueColor(g?.hue ?? 250);
        });
        panels.push({ title: 'By extension', sub: 'Top file extensions by size', totalText: formatSize(r.tot / (1024*1024*1024)), stacked: r.stacked, rows: r.rows });
      }

      const bucketItems = await ask<any[]>('get_insights', { insightType: 3 });
      if (bucketItems.length > 0) {
        const sortedBucketItems = [...bucketItems].sort((a, b) => getSizeBucketRank(a.name) - getSizeBucketRank(b.name));
        const bucketColors = [hueColor(262), hueColor(204), hueColor(146), hueColor(88), hueColor(30)];
        const r = mkPanelRows('By size bucket', sortedBucketItems, (name) => {
          const rank = getSizeBucketRank(name);
          return bucketColors[rank] || hueColor(200);
        });
        panels.push({ title: 'By size bucket', sub: 'A few huge files vs many small ones', totalText: formatSize(r.tot / (1024*1024*1024)), stacked: r.stacked, rows: r.rows });
      }

      setRealInsightsPanels(panels);
    } catch (e) {
      toast('The insights could not be read: ' + e);
    }
    // By itself: it opens each of the folders, and the panels do not wait for that.
    try {
      const answer = await ask<Closed | null>('get_closed', { maxFolders: 1000 });
      setClosed(answer?.count ? answer : undefined);
    } catch {
      setClosed(undefined);       // what is wrong was told above
    }
  }

  async function refreshSearch() {
    if (USE_MOCK) return;
    const searchId = ++currentSearchId.current;
    setSearchLoading(true);
    setSearchError('');
    setRealSearchFoot('Searching…');       // what was found before stays until then
    try {
      let query = S.searchQuery;
      if (S.lensTag) {
        const lens = S.lensTag;
        const catQuery = queryForLabel(lens);
        
        if (catQuery) {
          query = query ? `${query} ${catQuery}` : catQuery;
        }
      }
      

      const res = await ask<{ count: number; matches: number; total_bytes: number }>('search', { query, maxResults: S.searchMax, sortKey: fileSort.key, ascending: fileSort.ascending });
      if (searchId !== currentSearchId.current) {
        return; // A newer search is in-flight — leave loading=true for it
      }
      await foundRows.reload(res.count, true);
      if (searchId !== currentSearchId.current) return;
      setSearchBytes(res.total_bytes);
      setSearchLoading(false);
      const file = fileToShow.current;
      fileToShow.current = null;
      if (file !== null && res.count > 0) {
        const index = (await ask<{ node_id: number }[]>('search_rows', { first: 0, count: Math.min(res.count, 2000) })).findIndex(r => r.node_id === file);
        if (searchId !== currentSearchId.current) return;
        if (index >= 0) setFileScroll({ index });
      }
      const all = `${formatNum(res.matches)} files · ${formatSize(res.total_bytes / (1024*1024*1024))}`;
      setRealSearchFoot(res.count < res.matches ? `${all} · the first ${formatNum(res.count)} by ${SORT_TEXT[fileSort.key]} are listed` : all);
    } catch (e) {
      // Only clear loading on error if we're still the active search
      if (searchId === currentSearchId.current) {
        setSearchLoading(false);
        setSearchError(String(e));
        setRealSearchFoot('Search failed');
      }
    }
  }

  /** A search result as it is drawn. Called for the rows on screen only. */
  function foundRow(i: number): FileRow | undefined {
    const n = foundRows.at(i);
    if (!n) return undefined;
    const vol = volumes[S.volIdx];
        const cat = catOf(n);
        const sizeText = formatSize(n.logical / (1024*1024*1024));
        const allocText = formatSize(n.allocated / (1024*1024*1024));
        const modifiedDate = dateText(n.mtime_unix);
        
        const absPath = toAbsolutePath(n.path, vol?.root?.path || '/', vol?.root?.name || '');
        const parentPath = folderOf(absPath);
        return {
          nodeId: n.node_id,
          name: n.name,
          dotColor: colorOf(cat, T),
          sizeText,
          allocText,
          pctText: pct(searchBytes > 0 ? n.logical / searchBytes * 100 : 0),
          modified: ageText(n.mtime_unix),
          added: ageText(n.added_unix),
          path: parentPath,
          onClick: () => selectRealNode(n, true),
          onCtx: (e: React.MouseEvent) => openCtxRealNode(e, n),
          onReveal: async () => {
            try {
              await invoke('show_in_folder', { path: absPath });
            } catch (err) {
              toast('Error: ' + err);
            }
          },
          showDup: false, dupMark: false, dupText: '—', dupSizeText: '—',
          dupColor: 'var(--tx-dim)', nameColor: 'var(--tx)',
          tooltipText: `Path: ${absPath}
Size: ${sizeText}
Allocated: ${allocText}
Modified: ${modifiedDate}
Added: ${dateText(n.added_unix)}${n.is_dir ? '' : `\nCategory: ${CAT_LABEL[cat]}`}${n.app_label ? `\nApplication: ${n.app_label}` : ''}`,
        };
  }

  const mapRef = useRef<HTMLDivElement | null>(null);
  const tmRef  = useRef<HTMLDivElement | null>(null);
  const resizeObserverTmRef = useRef<ResizeObserver | null>(null);
  const resizeObserverMapRef = useRef<ResizeObserver | null>(null);
  const scanTimer  = useRef<ReturnType<typeof setInterval> | null>(null);
  const mapDebounceTimer = useRef<ReturnType<typeof setTimeout> | null>(null);
  const tmDebounceTimer  = useRef<ReturnType<typeof setTimeout> | null>(null);
  const currentSearchId = useRef(0);

  // Nothing may run after the window is gone. (The timers of the panes end with their panes.)
  useEffect(() => () => {
    if (toastTimer.current) clearTimeout(toastTimer.current);
    if (scanTimer.current) clearInterval(scanTimer.current);
  }, []);

  const [trashing, setTrashing] = useState<TrashRequest & { volume: string }>();
  const [trashBusy, setTrashBusy] = useState(false);
  async function moveToTrash() {
    if (!trashing || trashBusy) return;
    setTrashBusy(true);
    try {
      await invoke('move_to_trash', { volume: trashing.volume, nodeId: trashing.nodeId, snapshot: trashing.snapshot, path: trashing.path });
      toast(`Moved “${trashing.name}” to the trash`);
      if (volumes[S.volIdx]?.root.path === trashing.volume) await tryLoadCacheForVols(S.volIdx, volumes, true);
    } catch (e) {
      toast('Not moved: ' + e);
    } finally {
      setTrashBusy(false);
      setTrashing(undefined);
    }
  }

  const attemptedCacheLoadRef = useRef<Record<number, boolean>>({});

  // Debounce searchQueryInput to S.searchQuery
  useEffect(() => {
    if (searchQueryInput === S.searchQuery) return;
    const timer = setTimeout(() => {
      st({ searchQuery: searchQueryInput });
    }, 200);
    return () => clearTimeout(timer);
  }, [searchQueryInput, S.searchQuery, st]);

  useEffect(() => {
    // The window may be gone before the listener is there.
    const listener = listen<{ volume: string, current: number, total: number, message: string }>('scan-progress', (event) => {
      const { volume, ...told } = event.payload, now = performance.now();
      if (volume === volPathRef.current) setScanProgress(was => ({ ...told, since: was?.message === told.message ? was.since : now }));
    });
    listener.catch(e => console.error('No progress of scans will be shown:', e));
    return () => { listener.then(stop => stop(), () => {}); };
  }, []);

  // Sync S.searchQuery changes back to searchQueryInput immediately
  useEffect(() => {
    setSearchQueryInput(S.searchQuery);
  }, [S.searchQuery]);

  // ── Stable ref callbacks (avoid infinite setState loop) ─────────────────────

  const setMapRef = useCallback((el: HTMLDivElement | null) => {
    mapRef.current = el;
    if (resizeObserverMapRef.current) {
      resizeObserverMapRef.current.disconnect();
      resizeObserverMapRef.current = null;
    }
    if (mapDebounceTimer.current) {
      clearTimeout(mapDebounceTimer.current);
      mapDebounceTimer.current = null;
    }
    if (el) {
      const observer = new ResizeObserver(entries => {
        for (const entry of entries) {
          const { width, height } = entry.contentRect;
          if (mapDebounceTimer.current) clearTimeout(mapDebounceTimer.current);
          mapDebounceTimer.current = setTimeout(() => {
            setS(p => (p.mapW === width && p.mapH === height ? p : { ...p, mapW: width, mapH: height }));
          }, 200);
        }
      });
      observer.observe(el);
      resizeObserverMapRef.current = observer;
    }
  }, []);

  const setTmRef = useCallback((el: HTMLDivElement | null) => {
    tmRef.current = el;
    if (resizeObserverTmRef.current) {
      resizeObserverTmRef.current.disconnect();
      resizeObserverTmRef.current = null;
    }
    if (tmDebounceTimer.current) {
      clearTimeout(tmDebounceTimer.current);
      tmDebounceTimer.current = null;
    }
    if (el) {
      const observer = new ResizeObserver(entries => {
        for (const entry of entries) {
          const { width, height } = entry.contentRect;
          if (tmDebounceTimer.current) clearTimeout(tmDebounceTimer.current);
          tmDebounceTimer.current = setTimeout(() => {
            setS(p => (p.tmW === width && p.tmH === height ? p : { ...p, tmW: width, tmH: height }));
          }, 200);
        }
      });
      observer.observe(el);
      resizeObserverTmRef.current = observer;
    }
  }, []);

  // ── Auto-load cache helper ──────────────────────────────────────────────────

  const tryLoadCacheForVols = useCallback(async (idx: number, currentVols: Volume[], caughtUp = false) => {
    if (USE_MOCK) return;
    // Only attempt cache load — never trigger a real scan on volume switch.
    try {
      const vol = currentVols[idx];
      if (!vol) return;
      const scanPath = vol.root.path;
      // cacheOnly=true, useCache=true → load from cache file only, never scan.
      const updatedVol = await dataProvider.scanVolume(scanPath, true, true);
      
      if (updatedVol.root && updatedVol.root.count > 0) {
        updatedVol.name = vol.name;
        updatedVol.kind = vol.kind;
        updatedVol.cap = vol.cap;
        updatedVol.used = vol.used;
        updatedVol.root.name = vol.name;
        
        setVolumes(prev => {
          const next = [...prev];
          next[idx] = updatedVol;
          return next;
        });
        setVolRoots(prev => {
          const next = [...prev];
          next[idx] = updatedVol.root;
          return next;
        });
        
        if (scanPath === volPathRef.current) {
          rootIdRef.current = updatedVol.rootId ?? 0;
          const pathIdx: Record<string, TreeNode> = {};
          buildIndex(updatedVol.root, pathIdx);
          setByPath(pathIdx);
          setZoom(rootRef());
          mainTreemapCacheRef.current = null;
          miniTreemapCacheRef.current = null;
          await selectRealNode(rootRef());
          
          if (updatedVol.scanBackend === 'cache') {
            try {
              const delta: any = await invoke('estimate_cache_delta', { path: scanPath });
              if (delta) {
                if (!delta.ok && caughtUp) {
                  // No change history to ask (Linux, Windows): what was just rescanned is
                  // current, so neither warn now nor keep polling.
                  setVolumes(prev => prev.map((v, i) => i === idx ? { ...v, scanBackend: 'caught-up' } : v));
                  setCacheDelta(null);
                } else if (!delta.ok) {
                  setCacheDelta({ events: -1, bytes_changed: 0 });
                } else if (delta.events > 0) {
                  setCacheDelta({ events: delta.events, bytes_changed: delta.bytes_changed });
                } else {
                  setCacheDelta(null);
                }
              } else {
                setCacheDelta(null);
              }
            } catch (err) {
              console.error("Delta estimation failed", err);
              setCacheDelta(null);
            }
          } else {
            setCacheDelta(null);
          }
          
          bumpEpoch();
        }
      }
    } catch (e) {
      if (!(e instanceof NoSavedScan)) toast('The saved scan could not be loaded: ' + e);
    }
  }, [selectRealNode, setZoom, bumpEpoch, toast]);

  // ── Periodic Cache Delta Polling ──────────────────────────────────────────────
  useEffect(() => {
    if (USE_MOCK || S.scanning || S.catchingUp) return;
    const vol = volumes[S.volIdx];
    // After a scan as well as for a saved one; 'caught-up' has no change history to ask.
    if (!vol?.scanBackend || vol.scanBackend === 'caught-up') return;

    const saved = vol.scanBackend === 'cache';
    const scanPath = vol.root.path;
    let over = false;       // an answer may come after another volume was chosen or a scan began
    const timer = setInterval(async () => {
      try {
        const delta: any = await invoke('estimate_cache_delta', { path: scanPath });
        if (delta && !over) {
          if (!delta.ok && !saved) {
            clearInterval(timer);       // no history here: what was just read is current as far as anybody knows
          } else if (!delta.ok) {
            // Checkpoint missing or FSEvents history expired
            setCacheDelta(prev => prev?.events !== -1 ? { events: -1, bytes_changed: 0 } : prev);
          } else if (delta.events > 0) {
            setCacheDelta(prev => prev?.events !== delta.events ? { events: delta.events, bytes_changed: delta.bytes_changed } : prev);
          }
        }
      } catch (err) {
        // silently ignore background poll errors
      }
    }, 5000);

    return () => { over = true; clearInterval(timer); };
  }, [S.volIdx, volumes, S.scanning, S.catchingUp]);

  // ── Load volumes from provider (mock or real IPC) ───────────────────────────

  useEffect(() => {
    dataProvider.listVolumes().then(vols => {
      const roots = vols.map(v => v.root);
      const idx: Record<string, TreeNode> = {};
      const last = Math.max(0, vols.findIndex(v => v.root.path === kept.volume));
      if (roots[last]) buildIndex(roots[last], idx);
      st({ volIdx: last });
      setVolumes(vols);
      setVolRoots(roots);
      setByPath(idx);
    }, e => toast('The disks could not be listed: ' + e));
  }, [kept.volume, st, toast]);

  // ── Volume-switch effect ─────────────────────────────────────────────────────
  // Handles clearing stale data and triggering the appropriate data load when
  // the user switches volumes.
  useEffect(() => {
    if (!volRoots.length) return;

    const volChanged = prevVolIdxRef.current !== S.volIdx;
    prevVolIdxRef.current = S.volIdx;

    if (volChanged) {
      clearPanelContent();
      setRealVolumeRootNode(null);
      setZoom(rootRef());
      mainTreemapCacheRef.current = null;
      miniTreemapCacheRef.current = null;
    }

    const idx: Record<string, TreeNode> = {};
    buildIndex(volRoots[S.volIdx], idx);
    setByPath(idx);

    if (volumes.length > 0 && volRoots[S.volIdx] && volRoots[S.volIdx].count === 0) {
      // No data yet — try loading from cache (once per volume).
      if (!attemptedCacheLoadRef.current[S.volIdx]) {
        attemptedCacheLoadRef.current[S.volIdx] = true;
        void tryLoadCacheForVols(S.volIdx, volumes);
      }
    } else if (volChanged && !USE_MOCK && volRoots[S.volIdx] && volRoots[S.volIdx].count > 0) {
      // The backend still has this volume's snapshot: show it.
      void selectRealNode(rootRef());
      bumpEpoch();
    }
  }, [S.volIdx, volRoots, volumes, tryLoadCacheForVols, clearPanelContent, bumpEpoch, selectRealNode, setZoom]);

  // ── Centralized notification effects ────────────────────────────────────────
  //
  // dataEpoch is the single "data changed" signal. It increments on:
  //   • scan complete (runActiveScan)
  //   • cache loaded (tryLoadCacheForVols)
  //   • volume switch to a volume with existing data
  //
  // All widget refresh is driven from these effects — never ad-hoc.

  // Master data effect — fetches tree + active panel whenever data changes.
  // The events below see the state of now: only what is in the lists of the effects starts them.
  const onData = useEffectEvent(async () => {
    if (USE_MOCK || dataEpoch === 0) return;
    await refreshTree();
    await refreshActivePanel();
  });
  useEffect(() => { void onData(); }, [dataEpoch]);

  // What the Simple mode shows: the largest of what is at the top of the disk.
  const [largest, setLargest] = useState<any[] | null>(null);
  useEffect(() => { setLargest(null); }, [S.volIdx]);
  useEffect(() => {
    if (USE_MOCK || dataEpoch === 0 || S.mode !== 'simple') return;
    ask<any[]>('largest_children', { nodeId: rootIdRef.current, maxResults: 10 }).then(setLargest, e => toast('The folders could not be read: ' + e));
  }, [dataEpoch, S.mode, S.volIdx, ask, toast]);

  // How full the disks are now.
  useEffect(() => {
    if (USE_MOCK || dataEpoch === 0) return;
    dataProvider.listVolumes().then(
      vols => setSpace(Object.fromEntries(vols.map(v => [v.root.path, { cap: v.cap, used: v.used }]))),
      () => {});     // what was known stays
  }, [dataEpoch]);

  useEffect(() => {
    if (!volumes.length) return;     // the last volume is not known to be there yet
    saveSettings({
      look: { appearance: S.appearance, theme: S.theme, colorBy: S.colorBy, proView: S.proView },
      sort: treeSort, fileSort, volume: volumes[S.volIdx]?.root.path,
    });
  }, [S.appearance, S.theme, S.colorBy, S.proView, treeSort, fileSort, volumes, S.volIdx]);

  // Panel-switch effect — refreshes the newly active panel.
  const onPanel = useEffectEvent(() => {
    if (USE_MOCK || dataEpoch === 0) return;
    void refreshActivePanel();
    setTreeScroll(null);
    const shown = realSelectedNode;
    if (S.proView === 'tree' && shown && shown.node_id !== rootIdRef.current) void refreshTree(shown);
  });
  useEffect(() => { onPanel(); }, [S.proView]);

  // Zoom change / resize — refresh main treemap.
  const onMainMap = useEffectEvent(() => {
    if (!USE_MOCK && dataEpoch !== 0 && S.proView === 'map') void refreshMainTreemap();
  });
  useEffect(() => { onMainMap(); }, [zoomNodeId, S.volIdx, S.mapW, S.mapH]);

  // Zoom change / resize — refresh mini treemap.
  const onMiniMap = useEffectEvent(() => {
    if (!USE_MOCK && dataEpoch !== 0 && S.proView !== 'map') void refreshMiniTreemap();
  });
  useEffect(() => { onMiniMap(); }, [zoomNodeId, S.volIdx, S.tmW, S.tmH]);

  // Visual-only re-style — re-derives colors from existing data (no IPC fetch
  // for the tree, but treemaps need re-rendering for new color mapping).
  useEffect(() => {
    onMainMap();
    onMiniMap();
  }, [S.colorBy, T]);

  // Search-specific re-query (user typed, changed lens, changed max).
  const onQuery = useEffectEvent(() => {
    if (!USE_MOCK && dataEpoch !== 0 && S.proView === 'file') void refreshSearch();
  });
  useEffect(() => { onQuery(); }, [S.searchQuery, S.lensTag, S.searchMax, fileSort]);

  // ── Derived values ─────────────────────────────────────────────────────────

  const vol  = volumes[S.volIdx];
  const root = volRoots[S.volIdx];
  const mockSelNode = root ? (byPath[S.selectedPath] ?? root) : null;
  const selNode = USE_MOCK ? mockSelNode : (realSelectedNode ? {
    name: realSelectedNode.name,
    path: realSelectedNode.node_id.toString(),
    cat: catOf(realSelectedNode),
    age: ageForMtime(realSelectedNode.mtime_unix) ?? 'mixed',
    size: realSelectedNode.subtree_logical / (1024*1024*1024),
    count: realSelectedNode.subtree_files,
    children: { length: realSelectedNode.subtree_dirs } as any,
  } as TreeNode : null);
  const total   = USE_MOCK ? (root?.size ?? 0) : ((realVolumeRootNode?.subtree_logical ?? 0) / (1024*1024*1024));
  // The files of a volume are never all that is on it, so the system is asked and not the sum of the files.
  const diskOf  = (v?: Volume) => ({ cap: v?.cap ?? 1, used: v?.used ?? 0, ...(v && space[v.root.path]) });
  const cap     = diskOf(vol).cap;
  const usedGb  = USE_MOCK ? total : diskOf(vol).used ?? total;

  // ── Helpers ─────────────────────────────────────────────────────────────────

  const parentPath = (p: string) => {
    if (!p || p === '/') return '/';
    const i = p.lastIndexOf('/');
    return i <= 0 ? '/' : p.substring(0, i);
  };

  const select = useCallback((path: string) => {
    const exp: Record<string, boolean> = { '/': true };
    let p = path;
    while (p && p !== '/') { exp[p] = true; p = parentPath(p); }
    st({ selectedPath: path, expanded: exp });
  }, [st]);

  const toggle = useCallback((path: string, e: React.SyntheticEvent) => {
    e.stopPropagation();
    st({ expanded: { ...S.expanded, [path]: !S.expanded[path] } });
  }, [S.expanded, st]);

  const runActiveScan = useCallback(async () => {
    if (scanRunning.current) return;
    const idx = S.volIdx;
    const vol = volumes[idx];
    if (!vol) return;
    const scanPath = vol.root.path;
    scanRunning.current = true;
    setScanProgress(null);
    setScanError(null);
    setScanElapsed(0);
    setScanningPath(scanPath);
    st({ scanning: true, revealFrac: 0 });
    const startTime = performance.now();
    const timer = setInterval(() => {
      setScanElapsed((performance.now() - startTime) / 1000);
    }, 100);

    try {
      const updatedVol = await dataProvider.scanVolume(scanPath, false, false);
      updatedVol.name = vol.name;
      updatedVol.kind = vol.kind;
      updatedVol.cap = vol.cap;
      updatedVol.used = vol.used;
      updatedVol.root.name = vol.name;
      setVolumes(prev => prev.map((v, i) => i === idx ? updatedVol : v));
      setVolRoots(prev => prev.map((r, i) => i === idx ? updatedVol.root : r));

      // Another volume may be on screen by now: this one is shown when the user returns to it.
      if (scanPath === volPathRef.current) {
        rootIdRef.current = updatedVol.rootId ?? 0;
        mainTreemapCacheRef.current = null;
        miniTreemapCacheRef.current = null;
        setZoom(rootRef());
        setCacheDelta(null);
        await selectRealNode(rootRef());
        bumpEpoch();
      }
    } catch (e) {
      if (String(e) !== 'cancelled') setScanError({ path: scanPath, text: String(e) });
    } finally {
      clearInterval(timer);
      scanRunning.current = false;
      setScanningPath(null);
      setScanProgress(null);
      st({ scanning: false, revealFrac: 1 });
    }
  }, [S.volIdx, volumes, st, selectRealNode, bumpEpoch, setZoom]);

  const rescan = useCallback(async () => {
    setScanElapsed(0);
    if (USE_MOCK) {
      if (scanTimer.current) clearInterval(scanTimer.current);
      const t0 = performance.now(), dur = 1700;
      st({ scanning: true, revealFrac: 0 });
      scanTimer.current = setInterval(() => {
        const e = Math.min(1, (performance.now() - t0) / dur);
        st({ revealFrac: 1 - Math.pow(1 - e, 3) });
        if (e >= 1) { clearInterval(scanTimer.current!); scanTimer.current = null; st({ scanning: false, revealFrac: 1 }); }
      }, 33);
      return;
    }

    const vol = volumes[S.volIdx];
    const scanPath = vol ? vol.root.path : "/";
    const isSystemPath = scanPath === "/" || scanPath.startsWith("/Users") || scanPath.startsWith("/System") || scanPath.startsWith("/Volumes/Macintosh");

    if (isSystemPath) {
      const hasFda = await dataProvider.checkFda().catch(() => true);     // not known: the scan says what it could not read
      if (!hasFda) {
        setFdaPendingScan(() => () => runActiveScan());
        setFdaDialogOpen(true);
        return;
      }
    }
    
    void runActiveScan();
  }, [S.volIdx, volumes, runActiveScan, st]);

  // ── Breadcrumbs ─────────────────────────────────────────────────────────────

  const mockCrumbs = (() => {
    if (!USE_MOCK) return [];
    const parts: typeof realCrumbs = [];
    let p = S.selectedPath;
    while (p) {
      const n = byPath[p];
      parts.unshift({ label: n?.name ?? p.split('/').pop() ?? p, path: p });
      if (p === '/') break;
      p = parentPath(p);
    }
    return parts;
  })();

  const crumbs = USE_MOCK ? mockCrumbs : realCrumbs;

  // ── Tree grid rows ─────────────────────────────────────────────────────────

  const mockTreeGridRows: TreeGridRow[] = (() => {
    const rows: TreeGridRow[] = [];
    const walk = (n: TreeNode, depth: number, parentSize: number, sibIdx: number, sibCount: number) => {
      if (!n) return;
      const isExp = !!S.expanded[n.path];
      const isSel = n.path === S.selectedPath;
      const clr   = colorForNode(n.cat, n.age, sibIdx, sibCount, T, S.colorBy);
      const dotClr = toCss(clr);
      const p = parentSize > 0 ? n.size / parentSize * 100 : 0;
      const sizeText = formatSize(n.size);
      const allocText = formatSize(n.size * (FAC_MAP[n.cat] ?? 0.95));
      const filesText = formatNum(n.count);
      const foldersText = formatNum(n.children?.length ?? 0);
      const modifiedText = MOD_MAP[n.age] ?? '—';

      rows.push({
        path: n.path, name: n.name, hasChildren: !!(n.children?.length), expanded: isExp, depth,
        indentStyle:   { width: depth * 16, flexShrink: 0 },
        caretBox:      { width: 16, height: 16, display: 'flex', alignItems: 'center', justifyContent: 'center', flexShrink: 0, cursor: 'pointer' },
        caretStyle:    { transform: isExp ? 'rotate(90deg)' : 'none', transition: 'transform 0.15s', color: 'var(--tx-dim)' },
        dotStyle:      { width: 9, height: 9, borderRadius: 3, flexShrink: 0, background: dotClr, marginRight: 4 },
        nameStyle:     { fontSize: 13, fontWeight: 600, color: isSel ? 'var(--ac)' : 'var(--tx)', overflow: 'hidden', textOverflow: 'ellipsis', whiteSpace: 'nowrap' },
        rowStyle:      { display: 'flex', alignItems: 'center', gap: 10, padding: '7px 16px', borderBottom: '1px solid var(--bdsoft)', cursor: 'pointer', background: isSel ? 'rgba(var(--ac-rgb),0.07)' : 'transparent' },
        pctBarStyle:   { width: `${Math.max(2, p)}%`, height: '100%', background: dotClr, borderRadius: 3 },
        pctText:       pct(p),
        sizeText,
        allocText,
        filesText,
        foldersText,
        modified:      modifiedText,
        added:         modifiedText,
        tooltipText: `Path: ${n.path}
Size: ${sizeText}
Allocated: ${allocText}
Folders: ${foldersText}
Files: ${filesText}
Modified: ${modifiedText}`,
        onRowClick:    () => select(n.path),
        onToggle:      (e) => toggle(n.path, e),
        onCtx:         (e) => { e.preventDefault(); openCtxNode(e, n); },
      });
      if (isExp && n.children)
        sortMock(n.children, treeSort).forEach((c, i) => walk(c, depth + 1, n.size, i, n.children!.length));
    };
    if (root) walk(root, 0, cap, 0, 1);
    return rows;
  })();


  // ── Context menu ────────────────────────────────────────────────────────────

  function openCtxNode(e: React.MouseEvent, node: TreeNode) {
    e.preventDefault(); e.stopPropagation();
    const mw = 232, mh = 292;
    let x = e.clientX, y = e.clientY;
    if (x + mw > window.innerWidth)  x = window.innerWidth  - mw - 8;
    if (y + mh > window.innerHeight) y = window.innerHeight - mh - 8;
    const isFolder = node.children !== undefined;
    const ext = node.name.includes('.') ? node.name.split('.').pop() || '' : '';
    const fakeFile: FileItem & { isFolder: boolean; kidCount: number } = {
      id: 0, name: node.name, ext, cat: node.cat,
      size: node.size, alloc: node.size * (FAC_MAP[node.cat] ?? 0.95),
      days: 120, t: MOCK_NOW - 120 * 86400000,
      path: node.path, full: node.path,
      isFolder, kidCount: node.children?.length ?? 0,
    };
    st({ ctx: { x, y, file: fakeFile } });
  }

  const getPathForLabel = (label: string): string | null => {
    const clean = label.toLowerCase().trim();
    if (clean.includes('node')) return '/Users/alex/Code/webapp/node_modules';
    if (clean.includes('docker')) return '/var/lib/docker';
    if (clean.includes('xcode')) return '/Applications/Xcode.app';
    if (clean.includes('creative') || clean.includes('adobe')) return '/Applications/Creative Suite';
    if (clean.includes('games') || clean.includes('steam')) return '/Applications/Games';
    if (clean.includes('photo library') || clean.includes('pictures')) return '/Users/alex/Pictures';
    if (clean.includes('video projects') || clean.includes('movies')) return '/Users/alex/Movies';
    if (clean.includes('code projects')) return '/Users/alex/Code';
    if (clean.includes('downloads')) return '/Users/alex/Downloads';
    if (clean.includes('documents')) return '/Users/alex/Documents';
    if (clean.includes('system caches') || clean.includes('caches')) return '/Library/Caches';
    if (clean.includes('system & app data')) return '/Library';
    if (clean.includes('applications')) return '/Applications';
    
    // Reclaimable space
    if (clean.includes('caches & temp')) return '/Library/Caches';
    if (clean.includes('node_modules')) return '/Users/alex/Code/webapp/node_modules';
    
    // Users
    if (clean.includes('alex')) return '/Users/alex';
    if (clean.includes('maria')) return '/Users';
    if (clean.includes('shared')) return '/Users';
    if (clean.includes('guest')) return '/Users';
    
    return null;
  };

  /** The files that a row of Insights counts. */
  // The query comes with the row: a look at the panels here would tie every set of them to the one before it.
  function searchInsight(cardTitle: string, label: string, given?: string) {
    const { query, lens } = insightSearch(cardTitle, label, given);
    setSearchQueryInput(query);
    st({ proView: 'file', searchQuery: query, lensTag: lens, insightsCtx: null });
  }

  const openInsightsCtx = (e: React.MouseEvent, label: string, cardTitle: string, query?: string) => {
    e.preventDefault(); e.stopPropagation();
    const mw = 220, mh = 140;
    let x = e.clientX, y = e.clientY;
    if (x + mw > window.innerWidth)  x = window.innerWidth  - mw - 8;
    if (y + mh > window.innerHeight) y = window.innerHeight - mh - 8;
    st({ insightsCtx: { x, y, label, cardTitle, query } });
  };

  // ── Volume rows ─────────────────────────────────────────────────────────────

  const volRows = volumes.map((v, i) => {
    const km    = KIND_META[v.kind] ?? { label: '', hue: 240 };
    const now   = diskOf(v);
    const used  = USE_MOCK ? v.used ?? (volRoots[i]?.size ?? 0) : now.used ?? 0;
    const barPct = now.cap > 0 ? (used / now.cap * 100) : 0;
    return {
      name: v.name, kindLabel: km.label,
      usedText: formatSize(used), capText: formatSize(now.cap),
      pctText:  barPct.toFixed(0) + '%',
      dotColor: toCss([0.62, 0.13, km.hue]),
      barPct,
      onClick:  () => {
        if (i === S.volIdx) { st({ volMenu: false, bcMenu: false }); return; }
        setCacheDelta(null);   // it was about the other volume
        setRealSelectedNode(null);
        clearPanelContent();
        st({ volIdx: i, volMenu: false, bcMenu: false, selectedPath: '/', expanded: { '/': true } });
      },
    };
  });

  // ── Map tiles ───────────────────────────────────────────────────────────────

  const mockMapTiles: MapTile[] = (() => {
    if (!USE_MOCK) return [];
    const W = 1000, H = 600;
    if (!selNode) return [];
    const leaves: { size: number; node: TreeNode }[] = [];
    const collect = (n: TreeNode) => {
      if (!n.children?.length) leaves.push({ size: n.size, node: n });
      else n.children.forEach(collect);
    };
    collect(selNode);
    if (!leaves.length) return [];
    return squarify(leaves, 0, 0, W, H).map((t, i) => {
      const n   = t.node as TreeNode;
      const hue = CAT_HUE[n.cat] ?? 250;
      const big = t.w > 48 && t.h > 30;
      return {
        key: `m${i}`, cat: n.cat, onClick: () => select(n.path), label: big,
        name: n.name, sizeText: formatSize(n.size),
        x: t.x,
        y: t.y,
        w: t.w,
        h: t.h,
        color: toCss([0.66, 0.16, hue]),
        tooltip: `${n.path}\nSize: ${formatSize(n.size)}`,
        labelStyle: { position: 'absolute', left: 3, top: 2, right: 3, display: 'flex', fontSize: 10, fontWeight: 600, color: 'rgba(255,255,255,0.9)', pointerEvents: 'none', overflow: 'hidden' },
      } as MapTile;
    });
  })();

  const mapTiles = USE_MOCK ? mockMapTiles : realMapTiles;

  // ── Corpus (flat leaves for panel computation) ──────────────────────────────

  const corpus = (() => {
    if (!USE_MOCK) return [];
    type Leaf = { size:number; count:number; cat:string; age:string; path:string; name:string; days:number; ext:string; full:string; };
    const leaves: Leaf[] = [];
    const volPrefix = '/Volumes/' + (vol?.name ?? 'Volume');
    const walk = (n: TreeNode) => {
      if (!n.children?.length) {
        const ext = n.name.includes('.') ? n.name.split('.').pop()!.toLowerCase() : '';
        const days = AGE_DAYS[n.age] ?? 120;
        const full = volPrefix + (n.path === '/' ? '' : n.path);
        leaves.push({ size: n.size, count: n.count, cat: n.cat, age: n.age, path: n.path, name: n.name, days, ext, full });
      } else n.children.forEach(walk);
    };
    if (root) walk(root);
    return leaves;
  })();

  // ── Mini treemap strip (persists on tree / file / insights views) ───────────

  const mockTmRoot = (() => {
    if (!USE_MOCK) return null;
    if (!root) return null;
    if (selNode?.children?.length) return selNode;
    const pp = parentPath(S.selectedPath);
    return byPath[pp] ?? root;
  })();

  const tmRoot = USE_MOCK ? mockTmRoot : (realSelectedNode ? { name: realSelectedNode.name } : null);

  const mockTmTiles = (() => {
    if (!mockTmRoot?.children?.length) return [];
    const W = 1000;
    const H = 120;
    const kids = [...mockTmRoot.children].sort((a, b) => b.size - a.size);
    const rects = squarify(kids.map(n => ({ size: n.size, node: n })), 1, 1, W - 2, H - 2);
    return rects.map((r, idx) => {
      const n = r.node as TreeNode;
      const ca = colorForNode(n.cat, n.age, idx, kids.length, T, S.colorBy);
      const L = ca[0], color = toCss(ca);
      const on = n.path === S.selectedPath;
      const showLabel = r.w > 50 && r.h > 22;
      const ns = r.w > 120 && r.h > 54 ? 14 : r.w > 78 && r.h > 40 ? 12.5 : 11;
      return {
        key: n.path, cat: n.cat, name: n.name, sizeText: formatSize(n.size), showLabel,
        onClick: () => select(n.path),
        x: r.x,
        y: r.y,
        w: r.w,
        h: r.h,
        color,
        on,
        tooltip: `${n.path}\nSize: ${formatSize(n.size)}`,
        labelStyle: { position:'absolute', left:0, top:0, padding:'7px 9px', right:0 } as React.CSSProperties,
        nameStyle:  { fontSize:`${ns}px`, fontWeight:700, color: L > 0.55 ? 'rgba(0,0,0,0.85)' : 'rgba(255,255,255,0.92)', lineHeight:1.12, whiteSpace:'nowrap', overflow:'hidden', textOverflow:'ellipsis' } as React.CSSProperties,
      };
    });
  })();

  const tmTiles = USE_MOCK ? mockTmTiles : realTmTiles;

  // ── Insights panels (8 facets) ──────────────────────────────────────────────

  const mockInsightsPanels: InsightPanel[] = (() => {
    type Entry = { label:string; size:number; count:number; color:string; onClick?:()=>void };
    const mkRows = (entries: Entry[], limit = 8, keepOrder = false) => {
      const filtered = entries.filter(e => e.size > 0);
      const sorted   = keepOrder ? filtered : [...filtered].sort((a, b) => b.size - a.size);
      const tot = sorted.reduce((s, e) => s + e.size, 0) || 1;
      const top = sorted.slice(0, limit);
      const max = Math.max(...top.map(e => e.size), 1e-9);
      const stacked = top.slice(0, 8).map((e, i) => ({
        style: { width:`${e.size/tot*100}%`, height:'100%', background:e.color, filter:'saturate(1.35) brightness(1.08)', boxShadow: i > 0 ? 'inset 1px 0 0 rgba(255,255,255,0.16)' : 'none' } as React.CSSProperties,
      }));
      const rows: InsightRow[] = top.map(e => ({
        label: e.label, dotColor: e.color, sizeText: formatSize(e.size),
        pctText: `${(e.size/tot*100).toFixed(1)}%`, countText: formatNum(e.count),
        barStyle: { width:`${Math.max(2, e.size/max*100)}%`, height:'100%', background:e.color, borderRadius:3 } as React.CSSProperties,
        onClick: e.onClick ?? (() => {}),
      }));
      return { tot, stacked, rows };
    };

    const panels: InsightPanel[] = [];

    // 1. By category
    { const m: Record<string, {size:number;count:number}> = {};
      corpus.forEach(f => { if (!m[f.cat]) m[f.cat] = {size:0,count:0}; m[f.cat].size += f.size; m[f.cat].count += f.count; });
      const e: Entry[] = Object.entries(m).map(([k, v]) => ({ label: CAT_LABEL[k as keyof typeof CAT_LABEL] ?? k, size: v.size, count: v.count, color: colorOf(k as any, T) }));
      const r = mkRows(e, 12);
      panels.push({ title:'By category', sub:'File types across the selected volume', totalText: formatSize(r.tot), stacked:r.stacked, rows:r.rows });
    }

    // 2. By software / source
    { const m: Record<string, {label:string;hue:number;size:number;count:number}> = {};
      corpus.forEach(f => {
        const so = sourceFor(f.full);
        if (!m[so.key]) m[so.key] = {label:so.label, hue:so.hue, size:0, count:0};
        m[so.key].size += f.size; m[so.key].count += f.count;
      });
      const e: Entry[] = Object.values(m).map(v => ({ label:v.label, size:v.size, count:v.count, color:hueColor(v.hue) }));
      const r = mkRows(e);
      panels.push({ title:'By software / source', sub:'Mapped from well-known folder paths', totalText: formatSize(r.tot), stacked:r.stacked, rows:r.rows });
    }

    // 3. By file type
    { const m: Record<string, {label:string;hue:number;size:number;count:number}> = {};
      corpus.forEach(f => {
        const g = extToGroup(f.ext);
        if (!g) return;
        if (!m[g.key]) m[g.key] = {label:g.label, hue:g.hue, size:0, count:0};
        m[g.key].size += f.size; m[g.key].count += f.count;
      });
      const e: Entry[] = Object.values(m).map(v => ({ label:v.label, size:v.size, count:v.count, color:hueColor(v.hue) }));
      const r = mkRows(e, 12);
      panels.push({ title:'By file type', sub:'Extensions grouped into media classes', totalText: formatSize(r.tot), stacked:r.stacked, rows:r.rows });
    }

    // 4. By activity profile
    { const m: Record<string, {size:number;count:number}> = {};
      corpus.forEach(f => {
        const so = sourceFor(f.full);
        const act = ACTIVITY_MAP[so.key] ?? 'sys';
        if (!m[act]) m[act] = {size:0, count:0};
        m[act].size += f.size; m[act].count += f.count;
      });
      const e: Entry[] = Object.entries(m).map(([k, v]) => ({ label: ACTIVITY_META[k]?.label ?? k, size:v.size, count:v.count, color:hueColor(ACTIVITY_META[k]?.hue ?? 250) }));
      const r = mkRows(e, 6);
      panels.push({ title:'By activity profile', sub:'What the space is actually used for', totalText: formatSize(r.tot), stacked:r.stacked, rows:r.rows });
    }

    // 5. By age
    { const bands = [
        { label:'≤ 1 day',          test:(d:number)=>d < 1,             color:hueColor(262) },
        { label:'1–7 days',         test:(d:number)=>d >= 1 && d < 7,   color:hueColor(222) },
        { label:'7–30 days',        test:(d:number)=>d >= 7 && d < 30,  color:hueColor(182) },
        { label:'30 days – 1 year', test:(d:number)=>d >= 30 && d < 365,color:hueColor(140) },
        { label:'> 1 year',         test:(d:number)=>d >= 365,          color:hueColor(74)  },
      ];
      const e: Entry[] = bands.map(b => {
        let size = 0, count = 0;
        corpus.forEach(f => { if (b.test(f.days)) { size += f.size; count += f.count; } });
        return { label:b.label, size, count, color:b.color };
      });
      const r = mkRows(e, 5, true);
      panels.push({ title:'By age', sub:'Newest → oldest · when files were last modified', totalText: formatSize(r.tot), stacked:r.stacked, rows:r.rows });
    }

    // 6. By extension
    { const m: Record<string, {size:number;count:number;hue:number}> = {};
      corpus.forEach(f => {
        const k = f.ext || '(none)';
        const g = extToGroup(f.ext);
        if (!m[k]) m[k] = {size:0, count:0, hue: g?.hue ?? 250};
        m[k].size += f.size; m[k].count += f.count;
      });
      const e: Entry[] = Object.entries(m).map(([k, v]) => ({ label: k === '(none)' ? k : '.'+k, size:v.size, count:v.count, color:hueColor(v.hue) }));
      const r = mkRows(e, 10);
      panels.push({ title:'By extension', sub:'Top file extensions by size', totalText: formatSize(r.tot), stacked:r.stacked, rows:r.rows });
    }

    // 7. By size bucket
    { const bk = [
        { label:'Huge · > 1 GB',          minMb:1024, maxMb:1e12 },
        { label:'Large · 100 MB – 1 GB',  minMb:100,  maxMb:1024 },
        { label:'Medium · 10 – 100 MB',   minMb:10,   maxMb:100  },
        { label:'Small · 1 – 10 MB',      minMb:1,    maxMb:10   },
        { label:'Tiny · < 1 MB',          minMb:0,    maxMb:1    },
      ];
      const e: Entry[] = bk.map((b, i) => {
        let size = 0, count = 0;
        corpus.forEach(f => { const mb = f.size * 1024; if (mb >= b.minMb && mb < b.maxMb) { size += f.size; count += f.count; } });
        return { label:b.label, size, count, color:hueColor(262 - (i / (bk.length - 1)) * (262 - 30)) };
      });
      const r = mkRows(e, 5);
      panels.push({ title:'By size bucket', sub:'A few huge files vs many small ones', totalText: formatSize(r.tot), stacked:r.stacked, rows:r.rows });
    }

    // 8. Reclaimable space
    { const isCacheTmp = (f: typeof corpus[0]) => ['cache','tmp','log','dat'].includes(f.ext) || f.cat === 'cache';
      const isNodeMods = (f: typeof corpus[0]) => f.full.includes('/node_modules');
      const isInstaller= (f: typeof corpus[0]) => ['dmg','iso','pkg','msi'].includes(f.ext);
      const isOldLarge = (f: typeof corpus[0]) => f.days > 365 && f.size * 1024 >= 100;
      const sum = (pred: (f: typeof corpus[0]) => boolean) => {
        let size = 0, count = 0;
        corpus.forEach(f => { if (pred(f)) { size += f.size; count += f.count; } });
        return { size, count };
      };
      const entries: Entry[] = [
        { label:'Caches & temp',             ...sum(isCacheTmp),  color:hueColor(68)  },
        { label:'node_modules',              ...sum(isNodeMods),  color:hueColor(152) },
        { label:'Installers (.dmg/.iso/.pkg)',...sum(isInstaller), color:hueColor(50)  },
        { label:'Old & large (>1y, >100MB)', ...sum(isOldLarge),  color:hueColor(40)  },
      ];
      const tot = entries.reduce((x, y) => x + y.size, 0);
      const r = mkRows(entries, 6);
      panels.push({ title:'Reclaimable space', sub:`Up to ${formatSize(tot)} likely safe to clean`, totalText: formatSize(tot), stacked:r.stacked, rows:r.rows });
    }

    return panels.map(p => ({ ...p, rows: p.rows.map(r => ({ ...r, onClick: () => searchInsight(p.title, r.label) })) }));
  })();

  const insightsPanels = USE_MOCK ? mockInsightsPanels : realInsightsPanels;

  // ── Simple view rows ────────────────────────────────────────────────────────

  const simpleRows: SimpleRow[] = !USE_MOCK ? (largest ?? []).map(n => {
    const share = total > 0 ? n.subtree_logical / (1024*1024*1024) / total * 100 : 0, color = colorOf(catOf(n), T);
    return {
      name: n.name, path: String(n.node_id), sizeText: formatSize(n.subtree_logical / (1024*1024*1024)), pctText: pct(share), dotColor: color,
      pctBarStyle: { width: `${Math.max(2, share)}%`, height: '100%', background: color, borderRadius: 3 },
      onClick: () => { st({ mode: 'pro', proView: 'tree' }); if (n.is_dir) void zoomRealNode(n); else void selectRealNode(n, true); },
    };
  }) : (root?.children ?? []).slice()
    .sort((a, b) => b.size - a.size)
    .slice(0, 10)
    .map(c => ({
      name: c.name, path: c.path,
      sizeText: formatSize(c.size), pctText: pct(total > 0 ? c.size / total * 100 : 0),
      dotColor: colorOf(c.cat, T),
      pctBarStyle: { width: `${Math.max(2, total > 0 ? c.size / total * 100 : 0)}%`, height: '100%', background: colorOf(c.cat, T), borderRadius: 3 } as React.CSSProperties,
      onClick: () => select(c.path),
    }));

  // ── Props rows ──────────────────────────────────────────────────────────────

  const propsRows: PropsRow[] = S.propsFile ? [
    { k: 'Name',     v: S.propsFile.name },
    { k: 'Kind',     v: S.propsFile.isFolder ? `Folder · ${(S.propsFile as any).kidCount ?? 0} subfolders` : (S.propsFile.ext ? `${S.propsFile.ext.toUpperCase()} file` : 'File') },
    { k: 'Size',     v: formatSize(S.propsFile.size) },
    { k: 'On disk',  v: formatSize(S.propsFile.alloc) },
    { k: 'Where',    v: S.propsFile.path },
    { k: 'Full path',v: S.propsFile.full },
    { k: 'Share',    v: pct(total > 0 ? S.propsFile.size / total * 100 : 0) },
    ...((S.propsFile as any).modifiedText ? [{ k: 'Modified', v: (S.propsFile as any).modifiedText }, { k: 'Added', v: (S.propsFile as any).addedText }] : []),
    ...((S.propsFile as any).catLabel ? [{ k: 'Category', v: (S.propsFile as any).catLabel }] : []),
    ...((S.propsFile as any).appLabel ? [{ k: 'Application', v: (S.propsFile as any).appLabel }] : []),
  ] : [];

  // ── Segment helper ──────────────────────────────────────────────────────────

  const segStyle = (active: boolean): React.CSSProperties => ({
    padding: '5px 11px', borderRadius: 7, fontSize: 12, fontWeight: 600, cursor: 'pointer',
    color:      active ? 'var(--tx-hi)' : 'var(--tx-lo)',
    background: active ? 'var(--bg0)'   : 'transparent',
  });

  const proViewSegs = (['spent', 'tree', 'file', 'map', 'insights'] as ProView[]).map(v => ({
    on:      S.proView === v,
    label:   v === 'spent' ? 'What took the space' : v === 'tree' ? 'Tree View' : v === 'file' ? 'File View' : v === 'map' ? 'Treemap' : 'Insights',
    style:   {
      ...segStyle(S.proView === v),
      ...(isBlocked ? { opacity: 0.5, cursor: 'not-allowed', pointerEvents: 'none' as const } : {}),
    },
    onClick: isBlocked ? undefined : () => st({ proView: v }),
  }));

  const capUsedStyle: React.CSSProperties = {
    width:      `${Math.min(100, usedGb / cap * 100)}%`,
    height:     '100%',
    background: 'linear-gradient(90deg,var(--ac),var(--ac2))',
    borderRadius: 4,
  };

  // ── File view rows ──────────────────────────────────────────────────────────

  const mockFileRows: FileRow[] = (() => {
    if (!root) return [];
    const rawFiles = getMockSearchRows(root, S.searchQuery, S.lensTag, S.searchMax);
    return rawFiles.map(n => {
      const sizeText = formatSize(n.size);
      const allocText = formatSize(n.alloc);
      const modifiedText = formatAge(n.days);
      return {
        nodeId: undefined,
        fullPath: n.full,
        name: n.name, dotColor: colorOf(n.cat, T),
        sizeText, allocText,
        pctText: pct(total > 0 ? n.size / total * 100 : 0),
        modified: modifiedText, added: modifiedText, path: n.path,
        onClick: () => select(n.path),
        onCtx: (e: React.MouseEvent) => openCtxNode(e, {
          name: n.name, path: n.path, cat: n.cat, age: ageForMtime(n.t / 1000) ?? 'mixed',
          size: n.size, count: 1, children: undefined
        }),
        onReveal: () => toast((navigator.userAgent.includes('Windows') ? 'Reveal in Explorer' : 'Reveal in Finder') + ' (Mock) → ' + n.full),
        showDup: false,
        dupMark: false,
        dupText: '—',
        dupSizeText: '—',
        dupColor: 'var(--tx-dim)',
        nameColor: 'var(--tx)',
        tooltipText: `Path: ${n.full}
Size: ${sizeText}
Allocated: ${allocText}
Modified: ${modifiedText}`,
      };
    });
  })();

  const mockSearchTotalBytes = (() => {
    if (!root) return 0;
    const rawFiles = getMockSearchRows(root, S.searchQuery, S.lensTag, 1000000);
    return rawFiles.reduce((sum, f) => sum + f.size, 0);
  })();

  const mockSearchCount = (() => {
    if (!root) return 0;
    const rawFiles = getMockSearchRows(root, S.searchQuery, S.lensTag, 1000000);
    return rawFiles.length;
  })();

  const searchFoot = USE_MOCK ? `${formatNum(mockSearchCount)} files · ${formatSize(mockSearchTotalBytes)}` : realSearchFoot;
  const colBase: React.CSSProperties = { fontSize: 10.5, fontWeight: 700, letterSpacing: '0.03em', textTransform: 'uppercase', cursor: 'pointer', whiteSpace: 'nowrap' };
  const right: React.CSSProperties = { textAlign: 'right' };
  const searchCols = ([
    ['Name', SORT.name, { flex: 1.3, minWidth: 180 }], ['Size', SORT.size, { width: 84, flexShrink: 0, ...right }],
    ['On disk', SORT.onDisk, { width: 84, flexShrink: 0, ...right }], ['%', SORT.size, { width: 58, flexShrink: 0, ...right }],
    ['Modified', SORT.modified, { width: 120, flexShrink: 0 }], ['Added', SORT.added, { width: 120, flexShrink: 0 }], ['', undefined, { width: 40, flexShrink: 0 }],
  ] as [string, number | undefined, React.CSSProperties][]).map(([label, key, style]) => {
    const on = key === fileSort.key && label !== '%';
    return {
      label, arrow: on ? (fileSort.ascending ? ' \u25B2' : ' \u25BC') : '',
      style: { ...colBase, ...style, color: on ? 'var(--tx)' : 'var(--tx-lo)', cursor: key === undefined ? 'default' : 'pointer' },
      // Again: the other way round. Another column: the largest and the newest first, names from A.
      onClick: () => key !== undefined && setFileSort(s => ({ key, ascending: s.key === key ? !s.ascending : key === SORT.name })),
    };
  });

  // Escape closes what is open, the topmost first.
  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      if (e.key !== 'Escape') return;
      if (S.propsFile) st({ propsFile: null });
      else if (S.ctx || S.insightsCtx) st({ ctx: null, insightsCtx: null });
      else if (S.bcMenu || S.volMenu) st({ bcMenu: false, volMenu: false });
    };
    window.addEventListener('keydown', onKey);
    return () => window.removeEventListener('keydown', onKey);
  }, [S.propsFile, S.ctx, S.insightsCtx, S.bcMenu, S.volMenu, st]);

  // ── Render ──────────────────────────────────────────────────────────────────

  return (
    <div style={rootStyle(S.appearance, T)}>
      <TitleBar
        appearance={S.appearance} theme={S.theme}
        diskName={vol?.name ?? ''}
        usedText={formatSize(usedGb)} capText={formatSize(cap)}
        volMenuOpen={S.volMenu} volRows={volRows}
        themePalettes={THEME_PALETTES}
        onToggleVolMenu={() => st({ volMenu: !S.volMenu })}
        onCloseVolMenu={() => st({ volMenu: false })}
        onSetAppearance={(a: Appearance) => st({ appearance: a })}
        onSetTheme={(t: ThemeKey) => st({ theme: t })}
      />

      <div style={{ flex: 1, display: 'flex', minHeight: 0 }}>
        <Rail />

        <div style={{ flex: 1, display: 'flex', flexDirection: 'column', minWidth: 0, minHeight: 0 }}>
          <TopBar
            diskName={vol?.name ?? ''}
            crumbs={crumbs.map(c => ({
              ...c,
              style: { fontSize: 13, fontWeight: 600, color: 'var(--tx)', cursor: 'pointer', padding: '4px 6px', borderRadius: 6 },
              onClick: () => {
                if (USE_MOCK) {
                  select(c.path);
                } else {
                  void zoomRealNode({ node_id: parseInt(c.path), snapshot: c.snapshot });
                }
              },
            }))}
            mode={S.mode} proView={S.proView} scanning={S.scanning}
            bcMenuOpen={S.bcMenu} volRows={volRows}
            onToggleBcMenu={() => st({ bcMenu: !S.bcMenu })}
            onCloseBcMenu={() => st({ bcMenu: false })}
            onSetMode={(m: AppMode) => st({ mode: m })}
            onRescan={rescan}
            hasScanned={USE_MOCK ? true : realSelectedNode !== null}
          />

           <StatsRibbon
            scopeLabel="Size of files"
            scopeSizeText={
              USE_MOCK
                ? formatSize(root?.size ?? 0)
                : formatSize((realVolumeRootNode?.subtree_logical ?? 0) / (1024 * 1024 * 1024))
            }
            scopeFilesText={
              USE_MOCK
                ? formatNum(root?.count ?? 0)
                : formatNum(realVolumeRootNode?.subtree_files ?? 0)
            }
            scopeFoldersText={
              USE_MOCK
                ? formatNum(Math.round((root?.count ?? 0) * 0.15))
                : formatNum(realVolumeRootNode?.subtree_dirs ?? 0)
            }
            allocText={
              USE_MOCK
                ? formatSize((root?.size ?? 0) * 0.95)
                : formatSize((realVolumeRootNode?.subtree_alloc ?? 0) / (1024 * 1024 * 1024))
            }
            scanTimeText={
              S.catchingUp
                ? 'catching up...'
                : S.scanning
                  ? scanElapsed > 5
                    ? `scanning... ${scanElapsed.toFixed(1)}s`
                    : 'scanning...'
                  : vol?.scanTimeSec !== undefined && vol?.scanSpeedText !== undefined
                    ? vol.scanBackend === 'caught-up'
                      ? 'up to date'
                      : vol.scanBackend === 'cache'
                      ? `cached · loaded in ${vol.scanTimeSec < 1 ? `${Math.round(vol.scanTimeSec * 1000)} ms` : `${vol.scanTimeSec.toFixed(2)} s`}`
                      : `scan ${vol.scanTimeSec.toFixed(2)} s · ${vol.scanSpeedText}`
                    : USE_MOCK && root
                      ? `scan 1.84 s · ${Math.round(root.count / 1.84).toLocaleString('en-US')} files/s`
                      : 'scan ready'
            }
            capUsedStyle={capUsedStyle}
          />

          {/* Catch Up Warning Banner */}
          {scanError && scanError.path === vol?.root.path && (
            <div role="alert" style={{ margin: '10px 16px 0', padding: '10px 14px', display: 'flex', alignItems: 'center', gap: 12, borderRadius: 9, border: '1px solid var(--neg)', color: 'var(--tx)', fontSize: 12.5 }}>
              <span style={{ flex: 1 }}><strong>{vol?.name} could not be scanned:</strong> {scanError.text}</span>
              <button onClick={() => setScanError(null)} style={{ border: '1px solid var(--bd2)', background: 'transparent', color: 'var(--tx-mid)', borderRadius: 6, padding: '4px 10px', cursor: 'pointer' }}>Dismiss</button>
            </div>
          )}
          {cacheDelta && !scanningHere && (
            <div style={{
              margin: '12px 16px 0', padding: '12px 16px',
              background: 'var(--warn-bg)',
              border: '1px solid var(--warn-bd)',
              borderRadius: 8,
              display: 'flex', alignItems: 'center', justifyContent: 'space-between', flexShrink: 0
            }}>
              {S.catchingUp ? <CatchUpProgress progress={scanProgress} /> : <>
              <div style={{ display: 'flex', alignItems: 'center', gap: 12 }}>
                <svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="var(--warn)" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
                  <path d="M10.29 3.86L1.82 18a2 2 0 0 0 1.71 3h16.94a2 2 0 0 0 1.71-3L13.71 3.86a2 2 0 0 0-3.42 0z"/>
                  <line x1="12" y1="9" x2="12" y2="13"/>
                  <line x1="12" y1="17" x2="12.01" y2="17"/>
                </svg>
                <div style={{ color: 'var(--warn-tx, var(--warn))', fontSize: 13, fontWeight: 500 }}>
                  {cacheDelta.events === -1 
                    ? "Cache lacks a tracking checkpoint or history is too old. A high-speed fallback scan is required to catch up."
                    : <>Cache is out of date. <strong>{formatNum(cacheDelta.events)}</strong> file events detected since last scan.</>
                  }
                </div>
              </div>
              <div style={{ display: 'flex', gap: 8 }}>
                <button 
                  onClick={async () => {
                    if (S.catchingUp || S.scanning) return;
                    setScanProgress(null);
                    st({ catchingUp: true, revealFrac: 0 });
                    try {
                      const scanPath = vol ? vol.root.path : "/";
                      const applied = await invoke('catch_up', { path: scanPath }) as number;
                      if (applied > 0) {
                        toast(`Applied ${applied.toLocaleString()} changes`);
                      }
                      
                      // Reload the volume from the cache the engine has just written:
                      // this refreshes the views and re-checks how far behind it is.
                      await tryLoadCacheForVols(S.volIdx, volumes, true);
                    } catch (e) {
                      toast('Catch up failed: ' + e);
                    } finally {
                      st({ catchingUp: false });
                    }
                  }}
                    style={{ border: 'none', outline: 'none', fontSize: 12, fontWeight: 600, color: S.appearance === 'dark' ? '#111' : '#fff', background: 'var(--warn)', padding: '5px 14px', borderRadius: 6, cursor: 'pointer' }}
                  >
                    Catch Up
                  </button>
              </div>
              </>}
            </div>
          )}

          {S.mode === 'simple' && (
            <SimpleView
              rows={simpleRows} empty={USE_MOCK || largest ? undefined : S.scanning ? 'Scanning…' : 'Scan this disk to see what takes the space.'}
              volumeName={vol?.name ?? ''}
              usedText={formatSize(usedGb)} capText={formatSize(cap)}
              capUsedStyle={capUsedStyle}
            />
          )}

          {S.mode === 'pro' && (
            <div style={{ flex: 1, display: 'flex', flexDirection: 'column', gap: 10, padding: '12px 16px', minHeight: 0, overflow: 'hidden' }}>
              {/* View switch */}
              <div style={{ flexShrink: 0, display: 'flex', alignItems: 'center', gap: 10 }}>
                <div style={{ display: 'flex', gap: 3, padding: 3, background: 'var(--bg1)', border: '1px solid var(--bd2)', borderRadius: 10 }}>
                  {proViewSegs.map(s => <div key={s.label} {...press(s.onClick)} aria-pressed={s.on} style={s.style}>{s.label}</div>)}
                </div>
                {S.proView === 'tree' && (
                  <span style={{ fontSize: 12, color: 'var(--tx-dim)', marginLeft: 8 }}>
                    sorted by {SORT_TEXT[treeSort.key]}, {treeSort.ascending ? 'ascending' : 'descending'}
                  </span>
                )}
              </div>

              {/* Data area + bottom treemap panel + detail panel */}
              <div style={{ flex: 1, display: 'flex', gap: 10, minHeight: 0 }}>
                <div style={{ flex: 1, minWidth: 0, minHeight: 0, display: 'flex', flexDirection: 'column', gap: 10 }}>
                  <div style={{ flex: 1, minHeight: 0, display: 'flex', flexDirection: 'column', background: 'var(--bg1)', border: '1px solid var(--bd)', borderRadius: 13, overflow: 'hidden', position: 'relative' }}>
                    {S.proView === 'tree' && (USE_MOCK
                      ? <TreeView total={mockTreeGridRows.length} selected={S.selectedPath} rowAt={i => mockTreeGridRows[i]} sort={treeSort} onSort={sortTree} />
                      : <TreeView total={treeRows.total} selected={realSelectedNode?.node_id.toString()} rowAt={treeRow} onVisible={treeRows.show} scrollTo={treeScroll} sort={treeSort} onSort={sortTree} />)}

                    {S.proView === 'file' && (
                      <FileView
                        searchQuery={searchQueryInput} hasQuery={!!searchQueryInput}
                        onQuery={e => setSearchQueryInput(e.target.value)}
                        clearQuery={() => { setSearchQueryInput(''); st({ searchQuery: '' }); }}
                        maxSegs={[1000, 10000, 1000000000].map(v => ({
                          label: v === 1000000000 ? 'All' : formatNum(v),
                          style: segStyle(S.searchMax === v),
                          onClick: () => st({ searchMax: v }),
                        }))}
                        lensTag={S.lensTag} hasLensTag={!!S.lensTag} clearLens={() => st({ lensTag: null })}
                        showPresets={!searchQueryInput} showChips={!!searchQueryInput}
                        rowBLabel={!searchQueryInput ? 'Try' : 'Reading as'}
                        presets={[['*.mov|*.mp4', 'Videos'], ['>=1gb', '≥ 1 GB'], ['*.zip|*.dmg', 'Archives']].map(([q, l]) => ({
                          label: l, style: { fontFamily: "'JetBrains Mono',monospace", fontSize: 10.5, color: 'var(--tx-mid)', background: 'var(--inset)', border: '1px solid var(--bd2)', borderRadius: 6, padding: '3px 8px', cursor: 'pointer', whiteSpace: 'nowrap' } as React.CSSProperties,
                          onClick: () => { setSearchQueryInput(q); st({ searchQuery: q }); },
                        }))}
                        queryChips={[]} searchAndText=""
                        searchCols={searchCols}
                        total={USE_MOCK ? mockFileRows.length : foundRows.total} rowAt={USE_MOCK ? i => mockFileRows[i] : foundRow} onVisible={USE_MOCK ? undefined : foundRows.show} loading={searchLoading} error={searchError}
                        searchFoot={searchFoot} searchHeadText={searchFoot}
                        dupSummaryShown={false} dupSummary=""
                        dupTagStyle={{ fontFamily: "'JetBrains Mono',monospace", fontSize: 10, fontWeight: 700, color: 'var(--warn-tx, var(--warn))', background: 'var(--warn-bg)', borderRadius: 4, padding: '0 4px', flexShrink: 0 }}
                        scrollTo={fileScroll}
                        selectedNodeId={realSelectedNode?.node_id}
                        selectedPath={USE_MOCK ? S.selectedPath : undefined}
                      />
                    )}

                    {S.proView === 'map' && (
                      <TreemapView
                        mapTiles={mapTiles}
                        selectedPath={realSelectedNode?.node_id === zoomNodeId ? undefined : realSelectedNode?.path}
                        mapCaption={`${formatNum(mapTiles.length)} tiles`}
                        mapLegend={legendOf(mapTiles, 'type', T)}
                        setMapRef={setMapRef}
                        width={mapGenW}
                        height={mapGenH}
                      />
                    )}

                    {S.proView === 'spent' && (USE_MOCK
                      ? <div style={{ padding: 20, color: 'var(--tx-dim)', fontSize: 13 }}>The demo data has no dates.</div>
                      : !isBlocked && dataEpoch > 0 && (
                        <SpentView
                          key={vol?.root.path} ask={ask} epoch={dataEpoch} root={vol?.rootId ?? 0}
                          absolute={p => toAbsolutePath(p, vol?.root.path || '/', vol?.root.name || '')}
                          onFile={f => { void selectRealNode({ node_id: f.node, snapshot: f.snapshot }, true); st({ proView: 'tree' }); }}
                          onTrash={!OFFER_TRASH ? undefined : f => vol && setTrashing({ volume: vol.root.path, nodeId: f.node, snapshot: f.snapshot, name: f.name, path: toAbsolutePath(f.path, vol.root.path, vol.root.name), sizeText: formatSize(f.size / 1024 ** 3), isFolder: false })}
                          onReveal={path => { invoke('show_in_folder', { path }).catch(e => toast('Error: ' + e)); }}
                          onCopy={path => { navigator.clipboard.writeText(path).then(() => toast('Path copied'), e => toast('Could not copy: ' + e)); }}
                        />
                      ))}

                    {S.proView === 'insights' && (
                      <InsightsView panels={insightsPanels} insightsSub={`${insightsPanels.length} ways to slice ${formatSize(total)}`} onCtx={openInsightsCtx}
                        closed={USE_MOCK ? undefined : closed}
                        onFolder={(node_id, snapshot) => { void selectRealNode({ node_id, snapshot }, true); st({ proView: 'tree' }); }} />
                    )}

                    {isBlocked && (
                      <div style={{
                        position: 'absolute',
                        top: 0, left: 0, right: 0, bottom: 0,
                        background: 'var(--bg1)',
                        display: 'flex',
                        flexDirection: 'column',
                        alignItems: 'center',
                        justifyContent: 'center',
                        zIndex: 10,
                        padding: 24,
                        textAlign: 'center',
                      }}>
                        <style>{`
                          @keyframes spin {
                            to { transform: rotate(360deg); }
                          }
                        `}</style>
                        {scanningHere ? (
                          <>
                            <div style={{
                              width: 48,
                              height: 48,
                              minWidth: 48,
                              minHeight: 48,
                              flexShrink: 0,
                              borderRadius: '50%',
                              border: '4px solid var(--bd2)',
                              borderTopColor: 'var(--ac)',
                              animation: 'spin 1s linear infinite',
                              marginBottom: 16,
                              boxSizing: 'border-box',
                            }} />
                            <h3 style={{ fontSize: 18, fontWeight: 600, color: 'var(--tx-hi)', marginBottom: 8 }}>
                              Scanning Volume...
                            </h3>
                            <p style={{ fontSize: 14, color: 'var(--tx-mid)', maxWidth: 400 }}>
                              We are index-building files on {vol?.name ?? 'selected volume'}.
                            </p>
                            <p style={{ fontSize: 13, color: 'var(--ac)', marginTop: 8, fontWeight: 500 }}>
                              {scanElapsed > 0 ? `${scanElapsed.toFixed(1)}s elapsed${scanProgress ? ` · ${formatNum(scanProgress.current)} items` : ''}` : 'Initializing scan...'}
                            </p>
                            {!USE_MOCK && (
                              <button
                                onClick={() => invoke('cancel_scan', { path: vol?.root.path }).catch(e => toast('Could not cancel: ' + e))}
                                style={{ marginTop: 14, border: '1px solid var(--bd2)', background: 'var(--bg1)', color: 'var(--tx)', borderRadius: 8, padding: '7px 16px', fontSize: 12.5, cursor: 'pointer' }}
                              >
                                Cancel
                              </button>
                            )}
                          </>
                        ) : (
                          <>
                            <div style={{
                              fontSize: 48,
                              marginBottom: 16,
                              filter: 'drop-shadow(0 4px 12px rgba(var(--ac-rgb), 0.3))',
                            }}>
                              💾
                            </div>
                            <h3 style={{ fontSize: 18, fontWeight: 600, color: 'var(--tx-hi)', marginBottom: 8 }}>
                              No Cached Data Available
                            </h3>
                            <p style={{ fontSize: 14, color: 'var(--tx-mid)', maxWidth: 400, marginBottom: 20 }}>
                              There is no cached scan for {vol?.name ?? 'this volume'}. Please start a rescan to view its contents.
                            </p>
                            <button
                              onClick={rescan}
                              style={{
                                display: 'inline-flex',
                                alignItems: 'center',
                                gap: 8,
                                background: 'linear-gradient(135deg, var(--ac), var(--ac2))',
                                border: 'none',
                                borderRadius: 10,
                                padding: '10px 20px',
                                color: '#fff',
                                fontSize: 13,
                                fontWeight: 600,
                                cursor: 'pointer',
                                boxShadow: '0 4px 12px rgba(var(--ac-rgb), 0.3)',
                                transition: 'transform 0.2s, box-shadow 0.2s',
                              }}
                              onMouseOver={e => {
                                e.currentTarget.style.transform = 'scale(1.02)';
                                e.currentTarget.style.boxShadow = '0 6px 16px rgba(var(--ac-rgb), 0.45)';
                              }}
                              onMouseOut={e => {
                                e.currentTarget.style.transform = 'scale(1)';
                                e.currentTarget.style.boxShadow = '0 4px 12px rgba(var(--ac-rgb), 0.3)';
                              }}
                            >
                              Scan Volume
                            </button>
                          </>
                        )}
                      </div>
                    )}
                  </div>

                  {/* Bottom Treemap Panel (beside the tree, the files and the insights) */}
                  {S.proView !== 'map' && S.proView !== 'spent' && (
                    <div style={{ height: 160, display: 'flex', flexDirection: 'column', background: 'var(--bg1)', border: '1px solid var(--bd)', borderRadius: 13, overflow: 'hidden', flexShrink: 0 }}>
                      {/* Strip header */}
                      <div style={{ flexShrink: 0, padding: '7px 10px', display: 'flex', alignItems: 'center', gap: 5, borderBottom: '1px solid var(--bd)' }}>
                        <span style={{ fontSize: 11.5, fontWeight: 700, color: 'var(--tx-hi)', whiteSpace: 'nowrap' }}>Treemap</span>
                        <span style={{ fontSize: 11, color: 'var(--tx-dim)' }}>›</span>
                        <span style={{ fontSize: 11, color: 'var(--tx-lo)', overflow: 'hidden', textOverflow: 'ellipsis', whiteSpace: 'nowrap', flex: 1, minWidth: 0 }}>
                          {tmRoot?.name ?? ''}
                        </span>
                        {(['size', 'type', 'age'] as const).map(k => (
                          <div key={k} {...press(() => st({ colorBy: k }))} aria-pressed={S.colorBy === k} style={{ fontSize: 10, fontWeight: 600, padding: '2px 7px', borderRadius: 5, cursor: 'pointer', flexShrink: 0, background: S.colorBy === k ? 'var(--bg0)' : 'transparent', color: S.colorBy === k ? 'var(--tx-hi)' : 'var(--tx-lo)' }}>
                            {k === 'size' ? 'Size' : k === 'type' ? 'Type' : 'Age'}
                          </div>
                        ))}
                      </div>
                      <div style={{ flexShrink: 0, padding: '3px 10px' }}><MapLegend entries={legendOf(tmTiles, S.colorBy, T)} /></div>
                      <div ref={setTmRef} style={{ flex: 1, position: 'relative', overflow: 'hidden', background: '#05060a' }}>
                        {tmTiles.length > 0 && (
                          <MapTiles tiles={tmTiles} width={tmGenW} height={tmGenH} label={smallMapLabel} />
                        )}
                        {!tmTiles.length && (
                          <div style={{ position: 'absolute', inset: 0, display: 'flex', alignItems: 'center', justifyContent: 'center', color: 'var(--tx-dim)', fontSize: 12 }}>
                            No data
                          </div>
                        )}
                      </div>
                    </div>
                  )}
                </div>
              </div>
            </div>
          )}
        </div>
      </div>

      {/* Overlays */}
      {S.ctx && (
        <ContextMenu
          ctx={S.ctx}
          onClose={() => st({ ctx: null })}
          onFinder={async () => {
            const p = S.ctx?.file.full;
            if (p) {
              if (USE_MOCK) {
                toast((navigator.userAgent.includes('Windows') ? 'Reveal in Explorer' : 'Reveal in Finder') + ' (Mock) → ' + p);
              } else {
                try {
                  await invoke('show_in_folder', { path: p });
                } catch (err) {
                  toast('Error: ' + err);
                }
              }
            }
            st({ ctx: null });
          }}
          onReveal={S.proView === 'map' ? undefined : () => {
            if (S.ctx?.file.path) {
              if (USE_MOCK) {
                select(S.ctx.file.path);
              } else {
                void revealOnMap({ node_id: S.ctx.file.id, snapshot: S.ctx.file.snapshot });
              }
            }
            st({ proView: 'map', ctx: null });
          }}
          onTree={USE_MOCK || (S.proView === 'tree' && !S.ctx.fromMap) ? undefined : () => {
            const f = S.ctx!.file;
            void selectRealNode({ node_id: f.id, snapshot: f.snapshot }, true);
            st({ mode: 'pro', proView: 'tree', ctx: null });
          }}
          onFiles={USE_MOCK || (S.proView === 'file' && !S.ctx.fromMap) ? undefined : () => {
            const { file, folder } = S.ctx!;
            void selectRealNode({ node_id: file.id, snapshot: file.snapshot }, true);
            const query = inFolder(folder ?? '');
            fileToShow.current = file.isFolder ? null : file.id;
            if (S.proView === 'file' && query === S.searchQuery && !S.lensTag) void refreshSearch();      // nothing else asks for it
            setSearchQueryInput(query);
            st({ mode: 'pro', proView: 'file', searchQuery: query, lensTag: null, ctx: null });
          }}
          onCopy={async () => {
            const path = S.ctx?.file.full ?? '';
            st({ ctx: null });
            try {
              await navigator.clipboard.writeText(path);
              toast('Copied: ' + path);
            } catch (err) {
              toast('Could not copy: ' + err);
            }
          }}
          onProps={() => st({ propsFile: S.ctx?.file as any ?? null, ctx: null })}
          onTrash={!OFFER_TRASH || USE_MOCK || !vol || S.ctx.file.full === vol.root.path ? undefined : () => {
            const f = S.ctx!.file;
            setTrashing({ volume: vol.root.path, nodeId: f.id, snapshot: f.snapshot, name: f.name, path: f.full ?? '', sizeText: formatSize(f.alloc), isFolder: !!f.isFolder });
            st({ ctx: null });
          }}
        />
      )}
      {trashing && <TrashDialog what={trashing} busy={trashBusy} onClose={() => setTrashing(undefined)} onConfirm={moveToTrash} />}
      {S.insightsCtx && (
        <InsightsContextMenu
          x={S.insightsCtx.x}
          y={S.insightsCtx.y}
          label={S.insightsCtx.label}
          cardTitle={S.insightsCtx.cardTitle}
          onClose={() => st({ insightsCtx: null })}
          // Only the demo data has folders that stand for a row.
          onNavigateTree={!USE_MOCK ? undefined : () => {
            const path = getPathForLabel(S.insightsCtx!.label);
            if (path) {
              select(path);
            } else {
              if (S.insightsCtx!.cardTitle.toLowerCase().includes('age')) {
                st({ colorBy: 'age' });
              } else {
                st({ colorBy: 'type' });
              }
            }
            st({ proView: 'tree' });
          }}
          onNavigateSearch={() => searchInsight(S.insightsCtx!.cardTitle, S.insightsCtx!.label, S.insightsCtx!.query)}
          onNavigateTreemap={!USE_MOCK ? undefined : () => {
            const path = getPathForLabel(S.insightsCtx!.label);
            if (path) {
              select(path);
            } else {
              if (S.insightsCtx!.cardTitle.toLowerCase().includes('age')) {
                st({ colorBy: 'age' });
              } else {
                st({ colorBy: 'type' });
              }
            }
            st({ proView: 'map' });
          }}
        />
      )}
      {S.propsFile && (
        <PropsDialog
          name={S.propsFile.name}
          iconColor={colorOf(S.propsFile.cat as any, T)}
          rows={propsRows}
          onClose={() => st({ propsFile: null })}
        />
      )}
      {fdaDialogOpen && (
        <FdaPromptDialog
          onClose={() => {
            setFdaDialogOpen(false);
            setFdaPendingScan(null);
          }}
          onOpenSettings={handleOpenFdaSettings}
          onScanAnyway={() => {
            setFdaDialogOpen(false);
            if (fdaPendingScan) {
              fdaPendingScan();
              setFdaPendingScan(null);
            }
          }}
        />
      )}
      {S.toastMsg && <Toast message={S.toastMsg} />}
    </div>
  );
}
