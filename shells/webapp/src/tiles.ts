/** The answer of `get_treemap`. Thousands of tiles have few folders and kinds between them, so each of those comes once. */
export interface Treemap {
  snapshot: number;
  folders: string[];
  kinds: { category: string; app_id: string | null; app_label: string | null }[];
  /** x, y, w, h, node_id, depth, flags, logical, allocated, mtime_unix, folder, kind, name */
  tiles: [number, number, number, number, number, number, number, number, number, number, number, number, string][];
}

const IS_DIR = 1;
/** `folder` is the path of the tile itself: its name is not part of it. */
const OWN_PATH = 2;

export interface Tile {
  x: number; y: number; w: number; h: number;
  snapshot: number; node_id: number; name: string; depth: number; is_dir: boolean;
  logical: number; allocated: number;
  path: string;
  app_id: string | null; app_label: string | null; category: string;
  /** 0: many files */
  mtime_unix: number;
}

export function tilesOf(map: Treemap): Tile[] {
  return map.tiles.map(([x, y, w, h, node_id, depth, flags, logical, allocated, mtime_unix, folder, kind, name]) => ({
    x, y, w, h, snapshot: map.snapshot, node_id, name, depth, is_dir: (flags & IS_DIR) !== 0, logical, allocated,
    path: flags & OWN_PATH ? map.folders[folder] : map.folders[folder] + name,
    ...map.kinds[kind], mtime_unix,
  }));
}
