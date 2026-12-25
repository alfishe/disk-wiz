import type { ThemeKey, Appearance, ThemePalette, NodeCat, NodeAge, VolumeKind } from './types';

// ── Colour palettes ────────────────────────────────────────────────────────────

export const THEME_PALETTES: Record<ThemeKey, ThemePalette> = {
  blue:  { accent:'#5b7cff', rgb:'91,124,255',  accent2:'#8a9bff', ramp:[0.71,0.47,0.115,0.135,262], catC:0.125, swatch:'#5b7cff' },
  green: { accent:'#23b16d', rgb:'35,177,109',  accent2:'#5fd699', ramp:[0.72,0.46,0.10,0.15,150],   catC:0.125, swatch:'#23b16d' },
  gray:  { accent:'#8b92a8', rgb:'139,146,168', accent2:'#b1b7c8', ramp:[0.74,0.40,0.008,0.02,262],  catC:0.05,  swatch:'#8b92a8' },
  multi: { accent:'#9b6dff', rgb:'155,109,255', accent2:'#c6a3ff', ramp:null, catC:0.125, swatch:'conic-gradient(from 0deg,#ff5d73,#f6c66b,#34d399,#5b7cff,#9b6dff,#ff5d73)' },
};

// ── Surface tokens ─────────────────────────────────────────────────────────────

export type CssVarMap = Record<string, string>;

export const SURFACES: Record<Appearance, CssVarMap> = {
  dark:  {'--bg0':'#0b0c11','--bg1':'#101118','--bg2':'#0e0f16','--canvas':'#090a0f','--inset':'#0b0c11','--bd':'#1d1f29','--bd2':'#20222c','--bdsoft':'#16171f','--div':'#23252f','--tx-hi':'#eef0f7','--tx':'#e7e9f2','--tx-num':'#cdd2e2','--tx-mid':'#9095a6','--tx-lo':'#868b9c','--tx-dim':'#80859a','--track':'#1a1c26','--dot':'#34374a','--chip':'#1a1c26','--pos':'#34d399','--neg':'#ff6b7e','--warn':'#f6c66b','--warn-tx':'#f6c66b','--warn-bg':'rgba(246, 198, 107, 0.12)','--warn-bd':'rgba(246, 198, 107, 0.3)'},
  light: {'--bg0':'#eceef4','--bg1':'#ffffff','--bg2':'#f6f7fb','--canvas':'#e7e9f0','--inset':'#f1f3f8','--bd':'#e1e4ec','--bd2':'#e9ebf1','--bdsoft':'#eef0f5','--div':'#e3e6ed','--tx-hi':'#13151c','--tx':'#22252e','--tx-num':'#2c3140','--tx-mid':'#5b6175','--tx-lo':'#5f6476','--tx-dim':'#636879','--track':'#e6e8ef','--dot':'#c7ccd8','--chip':'#eef0f5','--pos':'#0f774e','--neg':'#b34055','--warn':'#d48806','--warn-tx':'#8b5e00','--warn-bg':'#fff8e6','--warn-bd':'#ffd666'},
};

// ── Category hues ──────────────────────────────────────────────────────────────

export const CAT_HUE: Record<NodeCat, number> = {
  media:28, image:300, code:152, apps:266, data:306,
  system:225, cache:68, archive:200, docs:332, audio:95,
  docker:195, ai:130, mixed:250,
  video:28, bin:266, other:250,
  build:50, game:350, web:85, trash:20,
};

export const CAT_LABEL: Record<NodeCat, string> = {
  media:'Video & media', image:'Photos & images', code:'Code & config', apps:'Applications',
  data:'Data & VMs', system:'System', cache:'Caches & logs', archive:'Archives',
  docs:'Documents', audio:'Audio',
  docker:'Containers & VMs', ai:'AI & LLM', mixed:'Mixed',
  video:'Video', bin:'Apps & their data', other:'Other',
  build:'Builds & packages', game:'Games', web:'Internet & downloads', trash:'Trash',
};

// The engine's name of a category (classify.hpp) -> ours.
const ENGINE_CAT: Record<string, NodeCat> = {
  video:'video', audio:'audio', images:'image', archives:'archive', code:'code', documents:'docs',
  apps:'bin', containers:'docker', ai:'ai', other:'other', builds:'build', games:'game',
  internet:'web', caches:'cache', system:'system', trash:'trash',
};

// The engine decides what a file is; folders hold a mix.
export const catOf = (n: { is_dir?: boolean; category?: string }): NodeCat =>
  n.is_dir ? 'mixed' : ENGINE_CAT[n.category ?? ''] ?? 'other';

// Insights name categories by label.
export const catForLabel = (label: string): NodeCat =>
  Object.values(ENGINE_CAT).find(c => CAT_LABEL[c] === label) ?? 'mixed';

export const queryForLabel = (label: string): string => {
  const id = Object.keys(ENGINE_CAT).find(k => CAT_LABEL[ENGINE_CAT[k]] === label);
  return id ? `cat:${id}` : '';
};

export const FAC_MAP: Record<NodeCat, number> = {
  code:0.80, cache:0.78, docs:0.86, archive:0.97, media:0.995,
  data:0.92, apps:0.97, mixed:0.92, image:0.99, audio:0.99, system:0.93,
  docker:0.80, ai:0.95, video:0.995, bin:0.97, other:0.92,
  build:0.80, game:0.97, web:0.95, trash:0.92,
};

export const MOD_MAP: Record<NodeAge, string> = {
  recent:'2 days ago', mixed:'23 days ago', old:'over a year ago',
};

// ── Volume kind display metadata ───────────────────────────────────────────────

export const KIND_META: Record<VolumeKind, { label: string; hue: number }> = {
  // The backend does not report the file system, so the labels do not name one.
  ssd: { label: 'Internal disk',         hue: 262 },
  ext: { label: 'Local disk',            hue: 152 },
  tm:  { label: 'Backup · Time Machine', hue: 40  },
  win: { label: 'Windows format',        hue: 210 },
  net: { label: 'Network drive',         hue: 186 },
  off: { label: 'Network drive · no answer', hue: 20 },
};

// ── Colour utilities ───────────────────────────────────────────────────────────

export const toCss = (c: [number, number, number]): string =>
  `oklch(${c[0].toFixed(3)} ${c[1].toFixed(3)} ${c[2]})`;

export const colorOf = (cat: NodeCat, _T: ThemePalette): string => {
  const h = CAT_HUE[cat] ?? 250;
  return toCss([0.66, 0.16, h]);
};

/** By the last change; undefined if nobody knows. */
export function ageForMtime(mtime?: number): NodeAge | undefined {
  if (!mtime) return undefined;
  const days = (Date.now() / 1000 - mtime) / 86400;
  return days <= 7 ? 'recent' : days >= 365 ? 'old' : 'mixed';
}
export const AGE_LABEL: Record<NodeAge, string> = { recent: 'Changed in the last 7 days', mixed: 'In the last year', old: 'Longer ago' };
const AGE_HUE: Record<NodeAge, number> = { recent: 262, mixed: 200, old: 74 };
const ageColor = (age: NodeAge | undefined, T: ThemePalette): [number, number, number] => age ? [0.62, T.catC, AGE_HUE[age]] : [0.62, 0, 0];

/** What the colours of a map mean. The kinds are those on the map, the largest area first. */
export function legendOf(tiles: { cat?: NodeCat; w: number; h: number }[], colorBy: string, T: ThemePalette): { label: string; color: string }[] {
  if (!tiles.length) return [];
  if (colorBy === 'age') return (['recent', 'mixed', 'old'] as const).map(a => ({ label: AGE_LABEL[a], color: toCss(ageColor(a, T)) }));
  if (colorBy === 'size') return ['Largest', 'Smallest'].map((label, rank) => ({ label, color: toCss(colorForNode('other', undefined, rank, 2, T, colorBy)) }));
  const area = new Map<NodeCat, number>();
  for (const { cat = 'other', w, h } of tiles) area.set(cat, (area.get(cat) ?? 0) + w * h);
  return [...area].sort((a, b) => b[1] - a[1]).map(([cat]) => ({
    label: cat === 'mixed' ? 'Several kinds' : CAT_LABEL[cat], color: toCss(colorForNode(cat, undefined, 0, 1, T, 'type')),
  }));
}

export const colorForNode = (
  cat: NodeCat, age: NodeAge | undefined, rank: number, sib: number,
  T: ThemePalette, colorBy: string,
): [number, number, number] => {
  if (colorBy === 'type') return [0.66, 0.16, CAT_HUE[cat] ?? 250];
  if (colorBy === 'age') return ageColor(age, T);
  let t = sib > 1 ? rank / (sib - 1) : 0;
  if (colorBy === 'size') {
    t = Math.pow(t, 0.25);
  }
  if (!T.ramp) return [0.64, 0.135, 22 + t * 306];
  const r = T.ramp;
  return [r[0] - (r[0] - r[1]) * t, r[2] + (r[3] - r[2]) * t, r[4]];
};

export const formatSize = (gb: number): string => {
  const bytes = gb * 1073741824;
  const absBytes = Math.abs(bytes);
  if (absBytes >= 1099511627776) {
    const t = bytes / 1099511627776;
    return (t >= 10 ? t.toFixed(1) : t.toFixed(2)) + ' TB';
  }
  if (absBytes >= 1073741824) {
    const g = bytes / 1073741824;
    if (g >= 100) return g.toFixed(0) + ' GB';
    return g.toFixed(1) + ' GB';
  }
  if (absBytes >= 1048576) {
    const m = bytes / 1048576;
    if (m >= 100) return m.toFixed(0) + ' MB';
    return m.toFixed(1) + ' MB';
  }
  if (absBytes >= 1024) {
    const k = bytes / 1024;
    if (k >= 100) return k.toFixed(0) + ' KB';
    return k.toFixed(1) + ' KB';
  }
  return Math.round(bytes) + ' B';
};

export const formatNum = (n: number): string => Math.round(n).toLocaleString('en-US');

export const formatAge = (days: number): string => {
  if (days < 0) return 'just now';
  if (days < 1) return '< 1 day ago';
  if (days < 7) {
    const d = Math.floor(days);
    return d === 1 ? '1 day ago' : `${d} days ago`;
  }
  if (days < 30) {
    const d = Math.floor(days);
    return `${d} days ago`;
  }
  if (days < 365) {
    const m = Math.floor(days / 30.437);
    return m <= 1 ? '1 month ago' : `${m} months ago`;
  }
  const y = Math.floor(days / 365.25);
  return y <= 1 ? '1 year ago' : `${y} years ago`;
};

/** Unix seconds as an age and as a date; 0 means not known. */
export const ageText = (unix?: number): string => unix ? formatAge((Date.now() / 1000 - unix) / 86400) : '—';
export const dateText = (unix?: number): string => unix ? new Date(unix * 1000).toLocaleString('en-US') : '—';

export const pct = (v: number): string => {
  if (v < 0.1) return '<0.1%';
  if (v >= 10) return v.toFixed(0) + '%';
  return v.toFixed(1) + '%';
};

export const rootStyle = (appearance: Appearance, T: ThemePalette): React.CSSProperties =>
  ({
    height: '100vh', width: '100%', display: 'flex', flexDirection: 'column',
    overflow: 'hidden', background: 'var(--bg0)',
    ...SURFACES[appearance],
    '--ac': T.accent, '--ac2': T.accent2, '--ac-rgb': T.rgb,
  } as React.CSSProperties);

// ── File-type groups ───────────────────────────────────────────────────────────

export interface TypeGroup { key: string; label: string; hue: number; exts: string[]; }

export const TYPE_GROUPS: TypeGroup[] = [
  { key:'video',     label:'Video',              hue:20,  exts:['mov','mp4','mkv','avi','m4v'] },
  { key:'photo',     label:'Photos & images',    hue:300, exts:['heic','jpg','jpeg','png','gif','webp','raw','cr2','nef','dng','arw'] },
  { key:'audioL',    label:'Lossless audio',     hue:95,  exts:['wav','flac','aiff','alac'] },
  { key:'audioC',    label:'Compressed audio',   hue:120, exts:['mp3','aac','m4a','ogg'] },
  { key:'docs',      label:'Documents',          hue:332, exts:['pdf','docx','xlsx','key','md','csv','txt','pages'] },
  { key:'archive',   label:'Archives',           hue:200, exts:['zip','tar.gz','tgz','7z','rar','gz'] },
  { key:'disk',      label:'Disk images',        hue:225, exts:['dmg','iso','img','vhd','qcow2','sparsebundle'] },
  { key:'code',      label:'Code & config',      hue:152, exts:['ts','js','json','map','lock','py','plist','h','swift'] },
  { key:'db',        label:'Databases',          hue:262, exts:['sqlite','db','parquet','lrcat'] },
  { key:'bin',       label:'App binaries',       hue:266, exts:['app','dylib','dll','pak','car','exe','efi','bin'] },
  { key:'cache',     label:'Caches & temp',      hue:68,  exts:['cache','dat','tmp','log'] },
  { key:'installer', label:'Installers',         hue:50,  exts:['pkg','msi'] },
  { key:'docker',    label:'Docker files',       hue:195, exts:['dockerfile','dockerignore'] },
  { key:'ai',        label:'AI/LLM files',       hue:130, exts:['safetensors','ckpt','gguf','onnx','pth','pt','h5','model'] },
];

export const extToGroup = (ext: string): TypeGroup | null =>
  TYPE_GROUPS.find(g => g.exts.includes(ext.toLowerCase())) ?? null;

// ── Software / source list ─────────────────────────────────────────────────────

export interface SourceEntry { key: string; label: string; hue: number; match: (p: string) => boolean; }

export const SOURCE_LIST: SourceEntry[] = [
  { key:'node',      label:'Node / npm',          hue:152, match:p=>p.includes('/node_modules') },
  { key:'docker',    label:'Docker & VMs',         hue:306, match:p=>p.startsWith('/var') },
  { key:'xcode',     label:'Xcode',                hue:225, match:p=>p.includes('/Applications/Xcode.app') },
  { key:'adobe',     label:'Adobe Creative',       hue:340, match:p=>p.includes('/Creative Suite') },
  { key:'games',     label:'Games (Steam/Epic)',   hue:20,  match:p=>p.includes('/Applications/Games') },
  { key:'photos',    label:'Photo library',        hue:300, match:p=>p.includes('/Pictures') },
  { key:'video',     label:'Video projects',       hue:40,  match:p=>p.includes('/Movies') },
  { key:'code',      label:'Code projects',        hue:160, match:p=>p.includes('/Code') },
  { key:'downloads', label:'Downloads',            hue:90,  match:p=>p.includes('/Downloads') },
  { key:'documents', label:'Documents',            hue:332, match:p=>p.includes('/Documents') },
  { key:'caches',    label:'System caches',        hue:68,  match:p=>p.includes('/Library/Caches') },
  { key:'system',    label:'System & app data',    hue:210, match:p=>p.startsWith('/System')||p.startsWith('/Library') },
  { key:'apps',      label:'Applications',         hue:266, match:p=>p.startsWith('/Applications') },
  { key:'other',     label:'Other',                hue:250, match:()=>true },
];

export const sourceFor = (full: string): SourceEntry => {
  for (const s of SOURCE_LIST) { if (s.match(full)) return s; }
  return SOURCE_LIST[SOURCE_LIST.length - 1];
};

// ── Activity profile ───────────────────────────────────────────────────────────

export const ACTIVITY_MAP: Record<string, string> = {
  node:'dev', docker:'dev', xcode:'dev', code:'dev',
  games:'game', adobe:'art', photos:'art', video:'art',
  documents:'prod', downloads:'prod',
  caches:'sys', system:'sys', apps:'sys', other:'sys',
};

export const ACTIVITY_META: Record<string, { label: string; hue: number }> = {
  dev:  { label:'Development',           hue:160 },
  game: { label:'Gaming',                hue:20  },
  art:  { label:'Art & creative',        hue:300 },
  prod: { label:'Productivity',          hue:332 },
  sys:  { label:'System & maintenance',  hue:210 },
};

// ── Age → days mapping ─────────────────────────────────────────────────────────

export const AGE_DAYS: Record<string, number> = { recent:20, mixed:120, old:520 };

// ── Hue-keyed colour helper (fixed L/C, variable hue) ─────────────────────────

export const hueColor = (h: number): string => toCss([0.66, 0.158, h]);

// ── Squarify treemap algorithm ─────────────────────────────────────────────────

export interface SqItem { size: number; node: unknown; }
export interface SqRect { x: number; y: number; w: number; h: number; }
export interface SqOut { node: unknown; x: number; y: number; w: number; h: number; }

export function squarify(items: SqItem[], x: number, y: number, w: number, h: number): SqOut[] {
  const out: SqOut[] = [];
  if (w <= 0 || h <= 0 || !items.length) return out;
  const total = items.reduce((s, i) => s + i.size, 0);
  if (total <= 0) return out;
  const area = w * h;
  const scaled = items.map(i => ({ node: i.node, area: i.size / total * area }));
  const rect: SqRect = { x, y, w, h };

  const worst = (row: typeof scaled, side: number) => {
    const areas = row.map(r => r.area);
    const s = areas.reduce((p, c) => p + c, 0);
    const mx = Math.max(...areas), mn = Math.min(...areas);
    return Math.max((side * side * mx) / (s * s), (s * s) / (side * side * mn));
  };

  const layout = (row: typeof scaled, r: SqRect) => {
    const s = row.reduce((p, c) => p + c.area, 0);
    if (r.w >= r.h) {
      const cw = s / r.h; let yy = r.y;
      row.forEach(ri => { const hh = ri.area / cw; out.push({ node: ri.node, x: r.x, y: yy, w: cw, h: hh }); yy += hh; });
      r.x += cw; r.w -= cw;
    } else {
      const rh = s / r.w; let xx = r.x;
      row.forEach(ri => { const ww = ri.area / rh; out.push({ node: ri.node, x: xx, y: r.y, w: ww, h: rh }); xx += ww; });
      r.y += rh; r.h -= rh;
    }
  };

  let row: typeof scaled = [], i = 0;
  while (i < scaled.length) {
    const side = Math.min(rect.w, rect.h);
    if (side <= 0) { layout(row.length ? row : [scaled[i]], rect); break; }
    if (!row.length) { row.push(scaled[i++]); continue; }
    if (worst([...row, scaled[i]], side) <= worst(row, side)) {
      row.push(scaled[i++]);
    } else {
      layout(row, rect); row = [];
    }
  }
  if (row.length) layout(row, rect);
  return out;
}
