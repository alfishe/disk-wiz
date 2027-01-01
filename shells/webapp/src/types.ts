// ─── Tree / File model ────────────────────────────────────────────────────────

export type NodeCat =
  | 'media' | 'image' | 'code' | 'apps' | 'data'
  | 'system' | 'cache' | 'archive' | 'docs' | 'audio' | 'docker' | 'ai' | 'mixed'
  | 'video' | 'bin' | 'other' | 'build' | 'game' | 'web' | 'trash';

export type NodeAge = 'recent' | 'mixed' | 'old';

export interface TreeNode {
  name: string;
  path: string;
  cat: NodeCat;
  age: NodeAge;
  size: number;        // GB
  count: number;       // total file count (recursive)
  children?: TreeNode[];
}

/** A node as the backend names it. `snapshot` is missing for the root, which is the root in every snapshot. */
export interface NodeRef { node_id: number; snapshot?: number }

export interface FileItem {
  id: number;
  snapshot?: number;
  name: string;
  ext: string;
  cat: NodeCat;
  size: number;   // GB logical
  alloc: number;  // GB on-disk
  days: number;
  t: number;      // timestamp ms
  path: string;   // parent folder path
  full: string;   // full path including filename
}

// ─── Volume ───────────────────────────────────────────────────────────────────

// 'net': a network drive; 'off': one whose server does not answer.
export type VolumeKind = 'ssd' | 'ext' | 'tm' | 'win' | 'net' | 'off';

export interface Volume {
  name: string;
  cap: number;   // GB
  used?: number; // GB
  kind: VolumeKind;
  root: TreeNode;
  scanTimeSec?: number;
  scanSpeedText?: string;
  scanBackend?: string;
  rootId?: number;       // the node id of the root in the engine's snapshot; set once there is one
}

// ─── Theme ────────────────────────────────────────────────────────────────────

export type ThemeKey = 'blue' | 'green' | 'gray' | 'multi';
export type Appearance = 'dark' | 'light';
export const COLOR_BY = ['size', 'type', 'age'] as const;
export type ColorBy = typeof COLOR_BY[number];
export type AppMode = 'pro' | 'simple';
export const PRO_VIEWS = ['spent', 'tree', 'file', 'map', 'insights'] as const;
export type ProView = typeof PRO_VIEWS[number];

export interface ThemePalette {
  accent: string;
  rgb: string;
  accent2: string;
  ramp: [number, number, number, number, number] | null;
  catC: number;
  swatch: string;
}

// ─── UI State ─────────────────────────────────────────────────────────────────

export interface CtxMenu {
  x: number;
  y: number;
  file: FileItem & { isFolder?: boolean; kidCount?: number };
  folder?: string;         // the folder itself, or the one that the file is in: its path in the snapshot
  fromMap?: boolean;       // so the view beside the map is another place to go to
}

export interface InsightsCtxState {
  x: number;
  y: number;
  label: string;
  cardTitle: string;
  query?: string;          // of the row
}

export interface AppState {
  appearance: Appearance;
  theme: ThemeKey;
  colorBy: ColorBy;
  mode: AppMode;
  proView: ProView;
  selectedPath: string;
  expanded: Record<string, boolean>;
  searchQuery: string;
  searchMax: number;
  scanning: boolean;
  revealFrac: number;
  tmW: number;
  tmH: number;
  mapW: number;
  mapH: number;
  lensTag: string | null;
  ctx: CtxMenu | null;
  insightsCtx: InsightsCtxState | null;
  propsFile: (FileItem & { isFolder?: boolean; kidCount?: number }) | null;
  toastMsg: string | null;
  volIdx: number;
  volMenu: boolean;
  bcMenu: boolean;
  catchingUp?: boolean;
}

// ─── Treemap tile ─────────────────────────────────────────────────────────────

export interface MapTile {
  key: string;
  onClick: (() => void) | null;
  onCtx?: (e: React.MouseEvent) => void;
  label: boolean;
  name: string;
  sizeText: string;
  x: number;
  y: number;
  w: number;
  h: number;
  color: string;
  labelStyle: React.CSSProperties;
  tooltip?: string;
  cat: NodeCat;
  path?: string;           // in the snapshot
  rest?: boolean;          // it stands for all smaller items; its path is that of the folder shown
  on?: boolean;            // it is what is selected, or in it
}

// ─── Insight panel ────────────────────────────────────────────────────────────

export interface InsightRow {
  label: string;
  dotColor: string;
  sizeText: string;
  pctText: string;
  countText: string;
  barStyle: React.CSSProperties;
  onClick: () => void;
  onCtx?: (e: React.MouseEvent, label: string, cardTitle: string) => void;
  query?: string;          // the engine's search for the files of the row
}

export interface InsightPanel {
  title: string;
  sub: string;
  totalText: string;
  stacked: { style: React.CSSProperties }[];
  rows: InsightRow[];
}

/** The folders that the scan could not list; `folders` are not all of them if there are many. */
export interface Closed {
  count: number;
  snapshot: number;
  reasons: { id: string; count: number; text: string }[];
  folders: { node: number; path: string; reason: string }[];
}

// ─── Tree sorting ─────────────────────────────────────────────────────────────

/** WTNG_SORT_* of the engine (capi/include/wtng_capi.h). */
export const SORT = { name: 0, size: 1, onDisk: 2, files: 3, modified: 4, added: 5, folders: 8 } as const;
export const SORT_TEXT = ['name', 'size', 'size on disk', 'number of files', 'date modified', 'date added', 'category', 'application', 'number of folders'];
export interface TreeSort { key: number; ascending: boolean; }

// ─── Tree grid row ────────────────────────────────────────────────────────────

export interface TreeGridRow {
  path: string;
  name: string;
  hasChildren: boolean;
  expanded: boolean;
  depth: number;
  indentStyle: React.CSSProperties;
  caretBox: React.CSSProperties;
  caretStyle: React.CSSProperties;
  dotStyle: React.CSSProperties;
  nameStyle: React.CSSProperties;
  rowStyle: React.CSSProperties;
  pctBarStyle: React.CSSProperties;
  pctText: string;
  sizeText: string;
  allocText: string;
  filesText: string;
  foldersText: string;
  modified: string;
  added: string;       // when it appeared where it is
  unreadable?: boolean;
  shared?: boolean;
  tooltipText?: string;
  onRowClick: () => void;
  onToggle: (e: React.SyntheticEvent) => void;
  onCtx: (e: React.MouseEvent) => void;
}
