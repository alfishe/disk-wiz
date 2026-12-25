// What one row is, where its bytes are and what changed in it, in words. The facts are the engine's: the answer of
// `get_about` (wtng_vm_about in wtng_capi.h). The Qt window says the same sentences (SpentView::tell).
import { CAT_LABEL, ageText, catOf, formatNum, formatSize } from './theme';

interface Sizes { added: number; modified: number; files: number }
export interface About {
  snapshot?: number;       // that the nodes belong to
  node: number; name: string; path: string; is_dir: boolean; unreadable: boolean; size: number;
  /** Of a folder that no rule gives to one kind (`one_kind` false): what most of its bytes are, and how much of them. */
  category: string; meaning: string; one_kind: boolean; percent: number;
  app: string; app_label: string;
  // A file.
  change?: 'added' | 'modified' | 'none'; added_unix?: number; mtime_unix?: number;
  grew?: number; compared_unix?: number;      // it was there before, and the history has what it took then
  beyond_end?: number;
  // A folder: what is new and changed in it, after the filters of the question.
  files?: number; added?: number; added_files?: number; modified?: number; modified_files?: number;
  beyond_end_inside?: { files: number; bytes: number };
  categories?: (Sizes & { id: string })[];
  apps?: (Sizes & { id: string; label: string })[];
  inside?: (Sizes & { node: number; name: string })[];
}

const GB = 1024 ** 3;
const size = (bytes: number) => formatSize(bytes / GB);
const kindName = (id: string) => CAT_LABEL[catOf({ category: id })];
const filesText = (n: number, what = '') => `${formatNum(n)} ${what}${n === 1 ? 'file' : 'files'}`;
const total = (s: Sizes) => s.added + s.modified;
const moment = (unix: number) => new Date(unix * 1000).toLocaleString('en-US', { year: 'numeric', month: 'short', day: 'numeric', hour: '2-digit', minute: '2-digit' });
/** Finer than days where it is about the last hours. */
function ago(unix: number, now = Date.now() / 1000) {
  const seconds = now - unix;
  if (!unix || seconds >= 36 * 3600) return ageText(unix);
  if (seconds < 90) return 'just now';
  if (seconds < 5400) return `${Math.round(seconds / 60)} minutes ago`;
  return `${Math.round(seconds / 3600)} hours ago`;
}

export interface AboutWords {
  what: string;
  /** Of a folder: the folders in it that hold most of what is new, "" if no few do. */
  mostIn: string;
  change: string;
}

/** `period`: "in the last 7 days". `many`: the row is one of the folders that are large because of many files. */
export function aboutWords(a: About, period: string, many = false): AboutWords {
  const kind = kindName(a.category), by = a.app_label ? `, of ${a.app_label}` : '', meaning = a.meaning ? ' ' + a.meaning : '';
  if (!a.is_dir) {
    const change: string[] = [];
    const added = a.added_unix ?? 0, written = a.mtime_unix ?? 0;
    if (a.change === 'added') {
      change.push(`New: it appeared ${ago(added)}, on ${moment(added)}, and takes ${size(a.size)}.`);
    } else if (a.change === 'none') {
      change.push(`Not changed ${period}: it was written to ${ago(written)}, on ${moment(written)}. It takes ${size(a.size)}.`);
    } else {
      const last = Math.max(added, written);      // written to, or put anew in its place by a program: the later of the two
      const more = a.grew !== undefined && a.compared_unix ? `; it grew by ${size(a.grew)} since ${moment(a.compared_unix)}`
        : '; how much of that is new its date does not tell';
      change.push(`It was there before and was written to ${ago(last)}, on ${moment(last)}. It takes ${size(a.size)}${more}.`);
    }
    if (a.beyond_end) change.push(`${size(a.beyond_end)} of that is room beyond its end, which the file system holds for a file that grows.`);
    return { what: `${kind}${by}.${meaning}`, mostIn: '', change: change.join(' ') };
  }

  const what: string[] = [];
  if (a.one_kind) {
    what.push(`A folder of ${kind}${by}.${meaning}`);
  } else {
    what.push(a.percent === 0 ? 'A folder with nothing in it that takes space.' : a.percent >= 95 ? `A folder with ${kind}.` : `A folder, mostly ${kind} (${a.percent}%).`);
    const kinds = (a.categories ?? []).map(c => `${kindName(c.id)} (${size(total(c))})`);
    const programs = (a.apps ?? []).map(p => `${p.label} (${size(total(p))})`);
    if (kinds.length) what.push(`New and changed in it: ${kinds.join(', ')}.`);
    if (programs.length) what.push(`Of these programs: ${programs.join(', ')}.`);
  }
  const added = a.added_files ?? 0, modified = a.modified_files ?? 0;
  if (many && added + modified > 0) what.push(`It is large because of many files: ${size(((a.added ?? 0) + (a.modified ?? 0)) / (added + modified))} on average.`);
  if (a.unreadable) what.push('It could not be read: what is in it is not counted.');

  const change: string[] = [];
  if (added) change.push(`${size(a.added ?? 0)} in ${filesText(added, 'new ')}.`);
  if (modified) change.push(`${size(a.modified ?? 0)} in ${filesText(modified, 'older ')} that changed.`);
  if (added + modified === 0) change.push(`Nothing new and nothing changed ${period}.`);
  if (a.beyond_end_inside) change.push(`${size(a.beyond_end_inside.bytes)} of it is room beyond the end of ${filesText(a.beyond_end_inside.files)}.`);
  change.push(`All of the folder takes ${size(a.size)} in ${filesText(a.files ?? 0)}.`);
  return { what: what.join(' '), mostIn: (a.inside ?? []).map(f => `${f.name} (${size(total(f))})`).join(', '), change: change.join(' ') };
}
