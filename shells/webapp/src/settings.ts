// What the window looked like when it was closed. Kept by the browser part; the engine knows nothing of it.
import { COLOR_BY, PRO_VIEWS, SORT, type AppState, type TreeSort } from './types';
import { THEME_PALETTES } from './theme';

/** Moving to the trash works and is tested, but is not offered until the scans and the reasons they give are proven. */
export const OFFER_TRASH: boolean = false;

const KEY = 'diskwiz';
// 2: "What took the space" comes first. Before, the tree did, and was kept without anybody choosing it.
const PAGES = 2;

export interface Settings {
  look: Partial<Pick<AppState, 'appearance' | 'theme' | 'colorBy' | 'proView'>>;
  sort?: TreeSort;
  fileSort?: TreeSort;
  volume?: string;     // its path: the numbers of the volumes change
}

/** Only what is still valid: another version may have written it. */
export function loadSettings(): Settings {
  let raw: any;
  try { raw = JSON.parse(localStorage.getItem(KEY) ?? '{}'); } catch { raw = {}; }
  const out: Settings = { look: {} };
  if (typeof raw !== 'object' || raw === null) return out;
  if (raw.appearance === 'dark' || raw.appearance === 'light') out.look.appearance = raw.appearance;
  if (Object.keys(THEME_PALETTES).includes(raw.theme)) out.look.theme = raw.theme;
  if (COLOR_BY.includes(raw.colorBy)) out.look.colorBy = raw.colorBy;
  if (PRO_VIEWS.includes(raw.proView) && !(raw.proView === 'tree' && raw.pages !== PAGES)) out.look.proView = raw.proView;
  for (const name of ['sort', 'fileSort'] as const) {
    const s = raw[name];
    if (Object.values(SORT).includes(s?.key) && typeof s.ascending === 'boolean') out[name] = { key: s.key, ascending: s.ascending };
  }
  if (typeof raw.volume === 'string') out.volume = raw.volume;
  return out;
}

export function saveSettings({ look, sort, fileSort, volume }: Settings): void {
  // Without room or without leave there is no memory, and that is all.
  try { localStorage.setItem(KEY, JSON.stringify({ ...look, sort, fileSort, volume, pages: PAGES })); } catch { /* see above */ }
}
