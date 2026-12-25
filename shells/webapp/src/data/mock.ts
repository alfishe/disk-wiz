/**
 * Mock data fixture — structure and field names mirror the real IPC response
 * produced by the Rust core (see doc/05-data-model.md).
 *
 * All sizes are in GB (logical).  Sizes and counts on parent nodes are
 * pre-aggregated here exactly as Rust would return them, so the app never
 * needs to walk the tree to compute totals when running on real data.
 *
 * To add or adjust sample data: edit this file only.
 * To switch to real IPC data: set VITE_USE_MOCK=false (see provider.ts).
 */

import type { TreeNode, Volume, ThemePalette, InsightPanel, NodeCat, NodeAge } from '../types';
import { formatSize, formatNum, FAC_MAP, CAT_LABEL } from '../theme';

// ── Macintosh SSD tree ────────────────────────────────────────────────────────
// Sizes / counts are bottom-up aggregates (leaves first, then parents).

const MOCK_ROOT: TreeNode = {
  name: 'Macintosh SSD', path: '/', cat: 'system', age: 'mixed',
  size: 1181, count: 2513608,
  children: [
    {
      name: 'Users', path: '/Users', cat: 'mixed', age: 'mixed',
      size: 690, count: 626283,
      children: [{
        name: 'alex', path: '/Users/alex', cat: 'mixed', age: 'mixed',
        size: 690, count: 626283,
        children: [
          {
            name: 'Movies', path: '/Users/alex/Movies', cat: 'media', age: 'old',
            size: 120, count: 230,
            children: [
              { name: '4K Project', path: '/Users/alex/Movies/4K Project', cat: 'media', age: 'recent', size: 78,  count: 142 },
              { name: 'Exports',    path: '/Users/alex/Movies/Exports',    cat: 'media', age: 'mixed',  size: 42,  count: 88  },
            ],
          },
          {
            name: 'Pictures', path: '/Users/alex/Pictures', cat: 'image', age: 'old',
            size: 280, count: 51720,
            children: [
              { name: '2021',         path: '/Users/alex/Pictures/2021',         cat: 'image', age: 'old',   size: 92, count: 18420 },
              { name: '2022',         path: '/Users/alex/Pictures/2022',         cat: 'image', age: 'old',   size: 80, count: 16200 },
              { name: '2023',         path: '/Users/alex/Pictures/2023',         cat: 'image', age: 'mixed', size: 64, count: 12900 },
              { name: 'RAW Originals',path: '/Users/alex/Pictures/RAW Originals',cat: 'image', age: 'old',   size: 44, count: 4200  },
            ],
          },
          {
            name: 'Code', path: '/Users/alex/Code', cat: 'code', age: 'recent',
            size: 64, count: 503460,
            children: [
              {
                name: 'webapp', path: '/Users/alex/Code/webapp', cat: 'code', age: 'recent',
                size: 42, count: 415060,
                children: [
                  { name: 'node_modules', path: '/Users/alex/Code/webapp/node_modules', cat: 'code', age: 'recent', size: 31, count: 412900 },
                  { name: 'dist',         path: '/Users/alex/Code/webapp/dist',         cat: 'code', age: 'recent', size: 8,  count: 320    },
                  { name: 'src',          path: '/Users/alex/Code/webapp/src',          cat: 'code', age: 'recent', size: 3,  count: 1840   },
                ],
              },
              { name: 'api', path: '/Users/alex/Code/api', cat: 'code', age: 'recent', size: 22, count: 88400 },
            ],
          },
          { name: 'Downloads', path: '/Users/alex/Downloads', cat: 'mixed', age: 'old',   size: 47, count: 8842  },
          { name: 'Documents', path: '/Users/alex/Documents', cat: 'docs',  age: 'mixed', size: 39, count: 62019 },
          { name: 'Models',    path: '/Users/alex/Models',    cat: 'ai',    age: 'recent', size: 140, count: 12  },
        ],
      }],
    },
    {
      name: 'Applications', path: '/Applications', cat: 'apps', age: 'mixed',
      size: 239, count: 401344,
      children: [
        { name: 'Xcode.app',      path: '/Applications/Xcode.app',      cat: 'apps', age: 'mixed',  size: 41, count: 312044 },
        { name: 'Creative Suite', path: '/Applications/Creative Suite', cat: 'apps', age: 'mixed',  size: 26, count: 42000  },
        {
          name: 'Games', path: '/Applications/Games', cat: 'apps', age: 'recent',
          size: 172, count: 47300,
          children: [
            { name: 'Steam', path: '/Applications/Games/Steam', cat: 'apps', age: 'recent', size: 128, count: 38100 },
            { name: 'Epic',  path: '/Applications/Games/Epic',  cat: 'apps', age: 'mixed',  size: 44,  count: 9200  },
          ],
        },
      ],
    },
    {
      name: 'Library', path: '/Library', cat: 'system', age: 'mixed',
      size: 106, count: 443330,
      children: [
        { name: 'Caches',              path: '/Library/Caches',              cat: 'cache', age: 'recent', size: 52, count: 158930 },
        { name: 'Containers',          path: '/Library/Containers',          cat: 'data',  age: 'mixed',  size: 30, count: 220400 },
        { name: 'Application Support', path: '/Library/Application Support', cat: 'data',  age: 'mixed',  size: 24, count: 64000  },
      ],
    },
    { name: 'System', path: '/System', cat: 'system', age: 'mixed', size: 64, count: 288651 },
    {
      name: 'var', path: '/var', cat: 'data', age: 'recent',
      size: 82, count: 754000,
      children: [{
        name: 'lib/docker', path: '/var/lib/docker', cat: 'docker', age: 'recent',
        size: 82, count: 754000,
        children: [
          { name: 'overlay2', path: '/var/lib/docker/overlay2', cat: 'docker', age: 'recent', size: 52, count: 612000 },
          { name: 'volumes',  path: '/var/lib/docker/volumes',  cat: 'docker', age: 'recent', size: 30, count: 142000 },
        ],
      }],
    },
  ],
};

// ── Volume list ───────────────────────────────────────────────────────────────
// Matches the Volume[] shape of DataProvider.listVolumes().

export const MOCK_VOLUMES: Volume[] = [
  {
    name: 'Macintosh SSD', cap: 1907, kind: 'ssd',
    root: MOCK_ROOT,
  },
  {
    name: 'External 4TB', cap: 3815, kind: 'ext',
    root: {
      name: 'External 4TB', path: '/', cat: 'archive', age: 'old', size: 2180, count: 94200,
      children: [
        {
          name: 'Final Cut Libraries', path: '/Final Cut Libraries', cat: 'media', age: 'mixed', size: 1238, count: 7260,
          children: [
            { name: 'Wedding 2024.fcpbundle', path: '/Final Cut Libraries/Wedding 2024.fcpbundle', cat: 'media', age: 'recent', size: 412, count: 1840 },
            { name: 'Travel 4K.fcpbundle',    path: '/Final Cut Libraries/Travel 4K.fcpbundle',    cat: 'media', age: 'mixed',  size: 286, count: 1220 },
            { name: 'Archive Projects',       path: '/Final Cut Libraries/Archive Projects',       cat: 'media', age: 'old',    size: 540, count: 4200 },
          ]
        },
        {
          name: 'Photo Masters', path: '/Photo Masters', cat: 'image', age: 'old', size: 494, count: 64200,
          children: [
            { name: 'RAW 2021', path: '/Photo Masters/RAW 2021', cat: 'image', age: 'old',   size: 188, count: 24100 },
            { name: 'RAW 2022', path: '/Photo Masters/RAW 2022', cat: 'image', age: 'old',   size: 164, count: 21200 },
            { name: 'RAW 2023', path: '/Photo Masters/RAW 2023', cat: 'image', age: 'mixed', size: 142, count: 18900 },
          ]
        },
        { name: 'Lightroom Catalogs',        path: '/Lightroom Catalogs',        cat: 'docs',    age: 'mixed', size: 38,  count: 420 },
        { name: 'TimeCapsule.sparsebundle',  path: '/TimeCapsule.sparsebundle',  cat: 'archive', age: 'mixed', size: 880, count: 62  },
      ]
    }
  },
  {
    name: 'Time Machine', cap: 4096, kind: 'tm',
    root: {
      name: 'Time Machine', path: '/', cat: 'archive', age: 'old', size: 3266, count: 10450700,
      children: [
        { name: '2026-06 backups', path: '/2026-06 backups', cat: 'archive', age: 'recent', size: 642,  count: 1840200 },
        { name: '2026-05 backups', path: '/2026-05 backups', cat: 'archive', age: 'mixed',  size: 588,  count: 1720400 },
        { name: '2026-04 backups', path: '/2026-04 backups', cat: 'archive', age: 'mixed',  size: 556,  count: 1680100 },
        { name: 'Older snapshots', path: '/Older snapshots', cat: 'archive', age: 'old',    size: 1480, count: 5210000 },
      ]
    }
  },
  {
    name: 'BOOTCAMP', cap: 512, kind: 'win',
    root: {
      name: 'BOOTCAMP', path: '/', cat: 'system', age: 'mixed', size: 406, count: 1255401,
      children: [
        { name: 'Windows',       path: '/Windows',       cat: 'system', age: 'mixed',  size: 64,  count: 412900 },
        { name: 'Program Files', path: '/Program Files', cat: 'apps',   age: 'mixed',  size: 88,  count: 288400 },
        { name: 'Users',         path: '/Users',         cat: 'mixed',  age: 'mixed',  size: 142, count: 512000 },
        { name: 'Games',         path: '/Games',         cat: 'apps',   age: 'recent', size: 96,  count: 42100  },
        { name: 'pagefile.sys',  path: '/pagefile.sys',  cat: 'data',   age: 'recent', size: 16,  count: 1      },
      ]
    }
  }
];

// ── Mock Insights Generation ──────────────────────────────────────────────────

interface MockFile {
  id: number;
  name: string;
  ext: string;
  cat: NodeCat;
  size: number;
  alloc: number;
  days: number;
  t: number;
  path: string;
  full: string;
}

const SOURCE_LIST = [
  { key: 'node', label: 'Node / npm', hue: 152, match: (p: string) => p.includes('/node_modules') },
  { key: 'docker', label: 'Docker & VMs', hue: 306, match: (p: string) => p.startsWith('/var') },
  { key: 'xcode', label: 'Xcode', hue: 225, match: (p: string) => p.includes('/Applications/Xcode.app') },
  { key: 'adobe', label: 'Adobe Creative', hue: 340, match: (p: string) => p.includes('/Creative Suite') },
  { key: 'games', label: 'Games (Steam/Epic)', hue: 20, match: (p: string) => p.includes('/Applications/Games') },
  { key: 'photos', label: 'Photo library', hue: 300, match: (p: string) => p.includes('/Pictures') },
  { key: 'video', label: 'Video projects', hue: 40, match: (p: string) => p.includes('/Movies') },
  { key: 'code', label: 'Code projects', hue: 160, match: (p: string) => p.includes('/Code') },
  { key: 'downloads', label: 'Downloads', hue: 90, match: (p: string) => p.includes('/Downloads') },
  { key: 'documents', label: 'Documents', hue: 332, match: (p: string) => p.includes('/Documents') },
  { key: 'caches', label: 'System caches', hue: 68, match: (p: string) => p.includes('/Library/Caches') },
  { key: 'system', label: 'System & app data', hue: 210, match: (p: string) => p.includes('/System') || p.includes('/Library') },
  { key: 'apps', label: 'Applications', hue: 266, match: (p: string) => p.includes('/Applications') },
  { key: 'other', label: 'Other', hue: 250, match: () => true }
];

function sourceFor(path: string) {
  for (const s of SOURCE_LIST) {
    if (s.match(path)) return s;
  }
  return SOURCE_LIST[SOURCE_LIST.length - 1];
}

const ACTIVITY_MAP: Record<string, string> = {
  node: 'dev', docker: 'dev', xcode: 'dev', code: 'dev',
  games: 'game',
  adobe: 'art', photos: 'art', video: 'art',
  documents: 'prod', downloads: 'prod',
  caches: 'sys', system: 'sys', apps: 'sys', other: 'sys'
};

const ACTIVITY_META: Record<string, { label: string; hue: number }> = {
  dev:  { label: 'Development',          hue: 160 },
  game: { label: 'Gaming',               hue: 20  },
  art:  { label: 'Art & creative',       hue: 300 },
  prod: { label: 'Productivity',         hue: 332 },
  sys:  { label: 'System & maintenance', hue: 210 }
};

const TYPE_GROUPS = [
  { key: 'video',     label: 'Video',            hue: 20,  exts: ['mov', 'mp4', 'mkv', 'avi', 'm4v'] },
  { key: 'photo',     label: 'Photos & images',  hue: 300, exts: ['heic', 'jpg', 'jpeg', 'png', 'gif', 'webp', 'raw', 'cr2', 'nef', 'dng', 'arw'] },
  { key: 'audioL',    label: 'Lossless audio',   hue: 95,  exts: ['wav', 'flac', 'aiff', 'alac'] },
  { key: 'audioC',    label: 'Compressed audio', hue: 120, exts: ['mp3', 'aac', 'm4a', 'ogg'] },
  { key: 'docs',      label: 'Documents',        hue: 332, exts: ['pdf', 'docx', 'xlsx', 'key', 'md', 'csv', 'txt', 'pages'] },
  { key: 'archive',   label: 'Archives',         hue: 200, exts: ['zip', 'tar.gz', 'tgz', '7z', 'rar', 'gz'] },
  { key: 'disk',      label: 'Disk images',      hue: 225, exts: ['dmg', 'iso', 'img', 'vhd', 'qcow2', 'sparsebundle'] },
  { key: 'code',      label: 'Code & config',    hue: 152, exts: ['ts', 'js', 'json', 'map', 'lock', 'py', 'plist', 'h', 'swift'] },
  { key: 'db',        label: 'Databases',        hue: 262, exts: ['sqlite', 'db', 'parquet', 'lrcat'] },
  { key: 'bin',       label: 'App binaries',     hue: 266, exts: ['app', 'dylib', 'dll', 'pak', 'car', 'exe', 'efi', 'bin'] },
  { key: 'cache',     label: 'Caches & temp',    hue: 68,  exts: ['cache', 'dat', 'tmp', 'log'] },
  { key: 'installer', label: 'Installers',       hue: 50,  exts: ['pkg', 'msi'] },
  { key: 'docker',    label: 'Docker files',     hue: 195, exts: ['dockerfile', 'dockerignore'] },
  { key: 'ai',        label: 'AI/LLM files',     hue: 130, exts: ['safetensors', 'ckpt', 'gguf', 'onnx', 'pth', 'pt', 'h5', 'model'] }
];

function extToGroup(ext: string) {
  const e = ext.toLowerCase();
  for (const g of TYPE_GROUPS) {
    if (g.exts.includes(e)) return g;
  }
  return null;
}

class MockCorpusGenerator {
  private cid = 0;
  private now = Date.now();
  private seed = 20260615;

  private nextRand() {
    this.seed = (this.seed + 0x6D2B79F5) | 0;
    let t = Math.imul(this.seed ^ (this.seed >>> 15), 1 | this.seed);
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  }

  private relDays(age: NodeAge) {
    const rng = this.nextRand();
    if (age === 'recent') return Math.floor(rng * 60);
    if (age === 'old') return 365 + Math.floor(rng * 1100);
    return Math.floor(rng * 720);
  }

  private mkFile(name: string, ext: string, cat: NodeCat, sizeGB: number, days: number, path: string): MockFile {
    const fac = FAC_MAP[cat] ?? 0.95;
    const full = (path === '/' ? '' : path) + '/' + name;
    return {
      id: this.cid++,
      name,
      ext,
      cat,
      size: sizeGB,
      alloc: sizeGB * fac,
      days,
      t: this.now - days * 86400000,
      path,
      full
    };
  }

  build(root: TreeNode): MockFile[] {
    const extList: Record<string, string[]> = {
      media: ['mov', 'mp4', 'mkv', 'heic', 'png', 'jpg', 'wav'],
      image: ['jpg', 'png', 'heic', 'webp', 'tiff'],
      code: ['ts', 'js', 'json', 'map', 'lock', 'py'],
      apps: ['app', 'dylib', 'dll', 'plist', 'pak', 'car'],
      data: ['img', 'sqlite', 'db', 'parquet', 'bin', 'log'],
      docs: ['pdf', 'xlsx', 'docx', 'key', 'md', 'csv'],
      archive: ['zip', 'tar.gz', 'dmg', 'iso', '7z'],
      cache: ['cache', 'dat', 'tmp', 'pkg'],
      system: ['dylib', 'plist', 'bin', 'efi'],
      audio: ['mp3', 'aac', 'flac', 'm4a'],
      docker: ['dockerfile', 'dockerignore'],
      ai: ['safetensors', 'ckpt', 'gguf', 'onnx', 'pth', 'pt', 'h5', 'model'],
      mixed: ['txt', 'json', 'csv', 'dat', 'bin']
    };

    const wList: Record<string, string[]> = {
      media: ['render_final', 'timelapse_4k', 'IMG_4821', 'clip_b2', 'poster_master', 'promo_v3', 'beach_sunset', 'b_roll', 'drone_pass'],
      image: ['photo_01', 'avatar', 'background', 'logo_raw', 'gallery_main', 'snapshot', 'texture_diffuse', 'icon_hd'],
      code: ['index', 'bundle.min', 'vendor.chunk', 'app.module', 'runtime', 'polyfills', 'main', 'worker', 'service'],
      apps: ['Resources', 'libcore', 'Frameworks', 'Electron', 'helper', 'updater', 'plugin', 'renderer', 'core'],
      data: ['blob_3f9a', 'wal', 'store', 'snapshot', 'journal', 'dataset_v2', 'shard_07', 'index_seg', 'vol_meta'],
      docs: ['report_q4', 'notes', 'budget', 'keynote', 'contract', 'invoice_2024', 'spec_v2', 'meeting', 'draft'],
      archive: ['backup_2024', 'old_logs', 'release', 'source', 'export_full', 'vault', 'mirror', 'dump', 'bundle'],
      cache: ['cache_3a8', 'thumb_44', 'tmp_install', 'shader_cache', 'blob_cache', 'pkg_tmp', 'dl_part', 'scratch'],
      system: ['kernel', 'launchd', 'dyld_shared', 'boot', 'libsystem', 'coreservices', 'daemon', 'kext'],
      audio: ['track_01', 'podcast_ep3', 'voice_memo', 'bgm_loop', 'sfx_explosion', 'intro_music'],
      docker: ['Dockerfile', 'dockerfile', 'dockerignore', 'docker-compose'],
      ai: ['llama3-8b', 'stable-diffusion-v1-5', 'resnet50', 'mistral-7b-instruct', 'gemma-2b-it', 'weights_final', 'model_checkpoint'],
      mixed: ['file_01', 'readme', 'data', 'export', 'misc', 'config', 'log_07', 'temp', 'sample']
    };

    const leaves: TreeNode[] = [];
    const collect = (n: TreeNode) => {
      if (!n.children || n.children.length === 0) {
        leaves.push(n);
      } else {
        n.children.forEach(collect);
      }
    };
    collect(root);

    const corpus: MockFile[] = [];
    leaves.forEach(leaf => {
      const cat = leaf.cat;
      const ep = extList[cat] ?? extList.mixed;
      const wp = wList[cat] ?? wList.mixed;
      const N = Math.max(4, Math.min(40, Math.round((leaf.count || 40) / 4000)));

      let ws = 0;
      const wt: number[] = [];
      for (let i = 0; i < N; i++) {
        const x = 1 / Math.pow(i + 1, 1.25);
        wt.push(x);
        ws += x;
      }

      for (let i = 0; i < N; i++) {
        const e = ep[Math.floor(this.nextRand() * ep.length)];
        let base = wp[Math.floor(this.nextRand() * wp.length)];
        if (this.nextRand() < 0.5) {
          base += '_' + (Math.floor(this.nextRand() * 900) + 1);
        }
        const name = base + '.' + e;
        const sizeGB = Math.max(0.004, (leaf.size || 0.5) * (wt[i] / ws) * (0.6 + this.nextRand() * 0.8));
        corpus.push(this.mkFile(name, e, cat, sizeGB, this.relDays(leaf.age), leaf.path));
      }
    });

    const dups = [
      { n: 'react-dom.production.min.js', e: 'js', c: 'code' as const, s: 0.0012, d: 12, p: ['/Users/alex/Code/webapp/node_modules', '/Users/alex/Code/api', '/var/lib/docker/overlay2'] },
      { n: 'libswiftCore.dylib', e: 'dylib', c: 'apps' as const, s: 0.031, d: 48, p: ['/Applications/Xcode.app', '/Applications/Creative Suite', '/Applications/Games/Steam'] },
      { n: 'wallpaper_5k.png', e: 'png', c: 'media' as const, s: 0.094, d: 140, p: ['/Users/alex/Pictures/2022', '/Users/alex/Pictures/2023', '/Users/alex/Downloads'] },
      { n: 'ubuntu-24.04.iso', e: 'iso', c: 'archive' as const, s: 5.9, d: 150, p: ['/Users/alex/Downloads', '/Library/Application Support'] },
      { n: 'node-v20.pkg', e: 'pkg', c: 'cache' as const, s: 0.08, d: 60, p: ['/Library/Caches', '/Users/alex/Downloads', '/Users/alex/Code/webapp/node_modules'] }
    ];

    const pathSet = new Set<string>();
    const idx = (n: TreeNode) => {
      pathSet.add(n.path);
      n.children?.forEach(idx);
    };
    idx(root);

    dups.forEach(g => {
      g.p.forEach(p => {
        if (pathSet.has(p)) {
          corpus.push(this.mkFile(g.n, g.e, g.c, g.s, g.d, p));
        }
      });
    });

    // Add explicit docker.raw test file
    if (pathSet.has('/var/lib/docker')) {
      corpus.push(this.mkFile('docker.raw', 'raw', 'docker', 52.0, 3, '/var/lib/docker'));
    }

    return corpus;
  }
}

const hueColor = (h: number) => `oklch(0.66 0.158 ${h})`;

interface Entry {
  label: string;
  size: number;
  count: number;
  color: string;
  test?: (f: MockFile) => boolean;
  onClick?: () => void;
}

function mkRows(entries: Entry[], limit: number, keepOrder = false) {
  let valid = entries.filter(e => e.size > 0);
  if (!keepOrder) {
    valid = valid.sort((a, b) => b.size - a.size);
  }
  const tot = valid.reduce((a, e) => a + e.size, 0) || 1;
  const top = valid.slice(0, limit);
  const max = Math.max(...top.map(e => e.size), 1e-9);

  const stacked = top.map((e, i) => ({
    style: {
      width: (e.size / tot * 100) + '%',
      height: '100%',
      background: e.color,
      filter: 'saturate(1.35) brightness(1.08)',
      boxShadow: i > 0 ? 'inset 1px 0 0 rgba(255,255,255,0.16)' : 'none'
    } as React.CSSProperties
  }));

  const rows = top.map(e => ({
    label: e.label,
    dotColor: e.color,
    sizeText: formatSize(e.size),
    pctText: (e.size / tot * 100).toFixed(1) + '%',
    countText: formatNum(e.count),
    barStyle: {
      width: Math.max(2, e.size / max * 100) + '%',
      height: '100%',
      background: e.color,
      borderRadius: '3px'
    } as React.CSSProperties,
    onClick: e.onClick || (() => {})
  }));

  return { tot, stacked, rows };
}

export function getMockInsights(root: TreeNode, selectedPath: string, _T: ThemePalette): InsightPanel[] {
  const generator = new MockCorpusGenerator();
  const corpus = generator.build(root);

  // Scoped corpus for local drilldown
  const scopedCorpus = corpus.filter(f =>
    selectedPath === '/' || f.path === selectedPath || f.path.startsWith(selectedPath + '/')
  );

  const panels: InsightPanel[] = [];

  // 1. By software / source
  {
    const softwareMap: Record<string, { size: number; count: number }> = {};
    scopedCorpus.forEach(f => {
      const so = sourceFor(f.full);
      if (!softwareMap[so.key]) softwareMap[so.key] = { size: 0, count: 0 };
      softwareMap[so.key].size += f.size;
      softwareMap[so.key].count++;
    });
    const softwareEntries = SOURCE_LIST.map(so => {
      const m = softwareMap[so.key] ?? { size: 0, count: 0 };
      return {
        label: so.label,
        size: m.size,
        count: m.count,
        color: hueColor(so.hue)
      };
    });
    const rSoftware = mkRows(softwareEntries, 8);
    panels.push({
      title: 'By software / source',
      sub: 'Click a source to list its files',
      totalText: formatSize(rSoftware.tot),
      stacked: rSoftware.stacked,
      rows: rSoftware.rows
    });
  }

  // 2. By file type
  {
    const typeMap: Record<string, { size: number; count: number }> = {};
    scopedCorpus.forEach(f => {
      const g = extToGroup(f.ext);
      if (!g) return;
      if (!typeMap[g.key]) typeMap[g.key] = { size: 0, count: 0 };
      typeMap[g.key].size += f.size;
      typeMap[g.key].count++;
    });
    const typeEntries = TYPE_GROUPS.map(g => {
      const m = typeMap[g.key] ?? { size: 0, count: 0 };
      return {
        label: g.label,
        size: m.size,
        count: m.count,
        color: hueColor(g.hue)
      };
    });
    const rType = mkRows(typeEntries, 12);
    panels.push({
      title: 'By file type',
      sub: 'Extensions grouped into media classes',
      totalText: formatSize(rType.tot),
      stacked: rType.stacked,
      rows: rType.rows
    });
  }

  // 3. By activity profile
  {
    const activityMapData: Record<string, { size: number; count: number }> = {};
    scopedCorpus.forEach(f => {
      const so = sourceFor(f.full);
      const act = ACTIVITY_MAP[so.key] ?? 'sys';
      if (!activityMapData[act]) activityMapData[act] = { size: 0, count: 0 };
      activityMapData[act].size += f.size;
      activityMapData[act].count++;
    });
    const activityEntries = Object.keys(ACTIVITY_META).map(k => {
      const m = activityMapData[k] ?? { size: 0, count: 0 };
      return {
        label: ACTIVITY_META[k].label,
        size: m.size,
        count: m.count,
        color: hueColor(ACTIVITY_META[k].hue)
      };
    });
    const rActivity = mkRows(activityEntries, 6);
    panels.push({
      title: 'By activity profile',
      sub: 'What the space is actually used for',
      totalText: formatSize(rActivity.tot),
      stacked: rActivity.stacked,
      rows: rActivity.rows
    });
  }

  // 4. By age
  {
    const exLbl = ['≤ 1 day', '1–7 days', '7–30 days', '30 days – 1 year', '> 1 year'];
    const exTest = [
      (f: MockFile) => f.days < 1,
      (f: MockFile) => f.days >= 1 && f.days < 7,
      (f: MockFile) => f.days >= 7 && f.days < 30,
      (f: MockFile) => f.days >= 30 && f.days < 365,
      (f: MockFile) => f.days >= 365
    ];
    const ageEntries = exLbl.map((lbl, i) => {
      let size = 0;
      let count = 0;
      scopedCorpus.forEach(f => {
        if (exTest[i](f)) {
          size += f.size;
          count++;
        }
      });
      return {
        label: lbl,
        size,
        count,
        color: hueColor(262 - (i / 4) * (262 - 74))
      };
    });
    const rAge = mkRows(ageEntries, 5, true);
    panels.push({
      title: 'By age',
      sub: 'Newest → oldest · when files were last modified',
      totalText: formatSize(rAge.tot),
      stacked: rAge.stacked,
      rows: rAge.rows
    });
  }

  // 5. By extension
  {
    const extMap: Record<string, { size: number; count: number }> = {};
    scopedCorpus.forEach(f => {
      const k = f.ext || '(none)';
      if (!extMap[k]) extMap[k] = { size: 0, count: 0 };
      extMap[k].size += f.size;
      extMap[k].count++;
    });
    const extEntries = Object.keys(extMap).map(k => {
      const g = extToGroup(k);
      return {
        label: '.' + k,
        size: extMap[k].size,
        count: extMap[k].count,
        color: hueColor(g ? g.hue : 250)
      };
    });
    const rExt = mkRows(extEntries, 10);
    panels.push({
      title: 'By extension',
      sub: 'Top file extensions by size',
      totalText: formatSize(rExt.tot),
      stacked: rExt.stacked,
      rows: rExt.rows
    });
  }

  // 6. By size bucket
  {
    const bk = [
      { label: 'Huge · > 1 GB', min: 1024, max: 1e12 },
      { label: 'Large · 100 MB – 1 GB', min: 100, max: 1024 },
      { label: 'Medium · 10 – 100 MB', min: 10, max: 100 },
      { label: 'Small · 1 – 10 MB', min: 1, max: 10 },
      { label: 'Tiny · < 1 MB', min: 0, max: 1 }
    ];
    const sizeEntries = bk.map((b, i) => {
      let size = 0;
      let count = 0;
      scopedCorpus.forEach(f => {
        const mb = f.size * 1024;
        if (mb >= b.min && mb < b.max) {
          size += f.size;
          count++;
        }
      });
      return {
        label: b.label,
        size,
        count,
        color: hueColor(262 - (i / 4) * (262 - 30))
      };
    });
    const rSize = mkRows(sizeEntries, 5);
    panels.push({
      title: 'By size bucket',
      sub: 'A few huge files vs many small ones',
      totalText: formatSize(rSize.tot),
      stacked: rSize.stacked,
      rows: rSize.rows
    });
  }

  // 7. By system user
  {
    const totalSize = root.size || 1;
    let alexSize = 0;
    let alexCount = 0;
    const findAlex = (n: TreeNode) => {
      if (n.path === '/Users/alex') {
        alexSize = n.size;
        alexCount = n.count;
      } else {
        n.children?.forEach(findAlex);
      }
    };
    findAlex(root);
    const sysSize = Math.max(0, totalSize - alexSize - 156 - 42 - 8);

    const userEntries = [
      { label: 'alex (you)', size: alexSize, count: alexCount, color: hueColor(262) },
      { label: 'maria', size: 156, count: 48210, color: hueColor(300) },
      { label: 'Shared', size: 42, count: 1820, color: hueColor(120) },
      { label: 'guest', size: 8, count: 640, color: hueColor(60) },
      { label: 'system (no user)', size: sysSize, count: 0, color: hueColor(210) }
    ];
    const rUser = mkRows(userEntries, 5);
    panels.push({
      title: 'By system user',
      sub: 'Per /Users profile size (sample)',
      totalText: formatSize(rUser.tot),
      stacked: rUser.stacked,
      rows: rUser.rows
    });
  }

  // 8. Reclaimable space
  {
    const reclaimEntries = [];
    const tCache = (f: MockFile) => ['cache', 'tmp', 'log', 'dat'].includes(f.ext) || f.cat === 'cache';
    let aSize = 0, aCount = 0;
    scopedCorpus.forEach(f => { if (tCache(f)) { aSize += f.size; aCount++; } });
    reclaimEntries.push({ label: 'Caches & temp', size: aSize, count: aCount, color: hueColor(68) });

    const tNode = (f: MockFile) => f.full.includes('/node_modules');
    aSize = 0; aCount = 0;
    scopedCorpus.forEach(f => { if (tNode(f)) { aSize += f.size; aCount++; } });
    reclaimEntries.push({ label: 'node_modules', size: aSize, count: aCount, color: hueColor(152) });

    const tInst = (f: MockFile) => ['dmg', 'iso', 'pkg', 'msi'].includes(f.ext);
    aSize = 0; aCount = 0;
    scopedCorpus.forEach(f => { if (tInst(f)) { aSize += f.size; aCount++; } });
    reclaimEntries.push({ label: 'Installers (.dmg/.iso/.pkg)', size: aSize, count: aCount, color: hueColor(50) });

    const groups: Record<string, MockFile[]> = {};
    scopedCorpus.forEach(f => {
      const k = f.name.toLowerCase() + '|' + Math.round(f.size * 1073741824);
      if (!groups[k]) groups[k] = [];
      groups[k].push(f);
    });
    let dupSize = 0, dupCount = 0;
    Object.keys(groups).forEach(k => {
      const g = groups[k];
      if (g.length > 1) {
        dupSize += (g.length - 1) * g[0].size;
        dupCount += (g.length - 1);
      }
    });
    reclaimEntries.push({ label: 'Duplicate copies', size: dupSize, count: dupCount, color: hueColor(0) });

    const tOld = (f: MockFile) => f.days > 365 && f.size * 1024 >= 100;
    aSize = 0; aCount = 0;
    scopedCorpus.forEach(f => { if (tOld(f)) { aSize += f.size; aCount++; } });
    reclaimEntries.push({ label: 'Old & large (>1y, >100MB)', size: aSize, count: aCount, color: hueColor(40) });

    const rReclaim = mkRows(reclaimEntries, 6);
    const totReclaim = reclaimEntries.reduce((x, y) => x + y.size, 0);
    panels.push({
      title: 'Reclaimable space',
      sub: 'Up to ' + formatSize(totReclaim) + ' likely safe to clean',
      totalText: formatSize(totReclaim),
      stacked: rReclaim.stacked,
      rows: rReclaim.rows
    });
  }

  return panels;
}

export function getMockSearchRows(
  root: TreeNode,
  query: string,
  lensTag: string | null,
  maxResults: number
): MockFile[] {
  const generator = new MockCorpusGenerator();
  const corpus = generator.build(root);

  let results = corpus;

  // 1. Filter by lensTag (category)
  if (lensTag) {
    const label = lensTag.toLowerCase().trim();
    results = results.filter(f => {
      const catLabel = (CAT_LABEL[f.cat] ?? '').toLowerCase();
      if (catLabel.includes(label) || label.includes(catLabel)) return true;
      if (f.cat.toLowerCase().includes(label) || label.includes(f.cat.toLowerCase())) return true;
      if (label === 'code & config' && f.cat === 'code') return true;
      if (label === 'photos & images' && f.cat === 'image') return true;
      if (label === 'app binaries' && f.cat === 'apps') return true;
      return false;
    });
  }

  // 2. Filter by query
  if (query) {
    const q = query.toLowerCase().trim();
    const terms = q.split(/\s+/).filter(Boolean);
    
    for (const term of terms) {
      if (term.startsWith('!')) {
        const ex = term.slice(1);
        results = results.filter(f => !f.name.toLowerCase().includes(ex) && !f.full.toLowerCase().includes(ex));
        continue;
      }

      // Check size filter
      const sizeMatch = term.match(/^(>=|<=|>|<|=)(\d+(?:\.\d+)?)\s*(gb|g|mb|m|kb|k|b)?$/i);
      if (sizeMatch) {
        const op = sizeMatch[1];
        const val = parseFloat(sizeMatch[2]);
        const unit = (sizeMatch[3] ?? 'b').toLowerCase();
        let targetGb = 0;
        if (unit.startsWith('g')) targetGb = val;
        else if (unit.startsWith('m')) targetGb = val / 1024;
        else if (unit.startsWith('k')) targetGb = val / (1024 * 1024);
        else targetGb = val / (1024 * 1024 * 1024);

        if (op === '>=') results = results.filter(f => f.size >= targetGb);
        else if (op === '<=') results = results.filter(f => f.size <= targetGb);
        else if (op === '>') results = results.filter(f => f.size > targetGb);
        else if (op === '<') results = results.filter(f => f.size < targetGb);
        else if (op === '=') results = Math.abs(targetGb) < 1e-9 ? results.filter(f => f.size === 0) : results.filter(f => Math.abs(f.size - targetGb) / targetGb < 1e-4);
        continue;
      }

      // Check age filter
      const ageMatch = term.match(/^age(>=|<=|>|<|=)(\d+(?:\.\d+)?)(d|y)?$/i);
      if (ageMatch) {
        const op = ageMatch[1];
        const val = parseFloat(ageMatch[2]);
        const unit = (ageMatch[3] ?? 'd').toLowerCase();
        const targetDays = unit === 'y' ? val * 365 : val;

        if (op === '>=') results = results.filter(f => f.days >= targetDays);
        else if (op === '<=') results = results.filter(f => f.days <= targetDays);
        else if (op === '>') results = results.filter(f => f.days > targetDays);
        else if (op === '<') results = results.filter(f => f.days < targetDays);
        else if (op === '=') results = results.filter(f => Math.abs(f.days - targetDays) < 1e-2);
        continue;
      }

      if (term.indexOf('|') !== -1) {
        const patterns = term.split('|').map(x => x.trim());
        results = results.filter(f => {
          return patterns.some(pat => {
            if (pat.startsWith('*.')) {
              const ext = pat.slice(2);
              return f.ext.toLowerCase() === ext;
            } else if (pat.startsWith('*')) {
              const sub = pat.slice(1);
              return f.name.toLowerCase().includes(sub);
            } else {
              return f.name.toLowerCase().includes(pat) || f.full.toLowerCase().includes(pat);
            }
          });
        });
      } else if (term.startsWith('*.')) {
        const ext = term.slice(2);
        results = results.filter(f => f.ext.toLowerCase() === ext);
      } else if (term.startsWith('*')) {
        const sub = term.slice(1);
        results = results.filter(f => f.name.toLowerCase().includes(sub));
      } else {
        results = results.filter(f => f.name.toLowerCase().includes(term) || f.full.toLowerCase().includes(term));
      }
    }
  }

  // Sort by size descending
  return results.sort((a, b) => b.size - a.size).slice(0, maxResults);
}
