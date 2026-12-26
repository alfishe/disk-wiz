// "What took the space": what appeared or changed in the last days, by application, kind of data,
// day, folder and file. A click on anything filters everything else.
import React, { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { CAT_HUE, CAT_LABEL, catOf, dateText, ageText, formatNum, formatSize, hueColor } from '../theme';
import { squarify } from '../squarify';
import { type About, aboutWords } from '../about';

const GB = 1024 ** 3, DAY = 86400;
const size = (bytes: number) => formatSize(bytes / GB);
// Of the files that changed, those that the history has at the start of the period.
function comparedText(c: NonNullable<Spent['compared']>, changed: number) {
  const one = c.files === 1;
  return `${formatNum(c.files)} of these files ${one ? 'is' : 'are'} in the history of ${new Date(c.since_unix * 1000).toLocaleString()}: `
    + `${one ? 'it counts' : 'they count'} with what ${one ? 'it' : 'they'} grew by since, ${size(c.grew)}, not with the ${size(c.whole)} that ${one ? 'it takes' : 'they take'}.`
    + (changed > c.files ? '\nThe others count with their whole size: how much they grew is not known from their dates.' : '');
}

// A file system holds room ahead for a file that grows, and a program may reserve some.
const BEYOND_END = 'Such a file takes more on disk than it is long: the file system holds room ahead for a file that grows, or a program '
  + 'reserved it. It is in the sizes here, but nobody wrote it; what is not used is given back later.';

interface Sizes { added: number; modified: number; files: number }
interface Folder extends Sizes { node: number; name: string; path: string; category: string; recoverable: boolean }
/** A folder that is large because of many files, however deep: photos copied into one place. */
export interface Heap extends Sizes { node: number; name: string; path: string; category: string; mixed: boolean; last_unix: number }
export interface SpentFile {
  node: number; name: string; path: string; size: number; is_new: boolean; added_unix: number; mtime_unix: number;
  grew?: number;      // it was there before and the history has what it took then: what counts of it
  beyond_end?: number;    // what it takes on disk beyond its length, from a megabyte on
  category: string; app: string; recoverable: boolean;
}
export interface Spent {
  snapshot?: number;       // that the nodes belong to
  added: number; added_files: number; modified: number; modified_files: number; file_count: number;
  // The files of `modified` that the history has at the start of the period: they count with what they grew by.
  compared?: { files: number; whole: number; grew: number; since_unix: number };
  // Of all files that were counted, those that take more on disk than they are long, and by how much.
  beyond_end?: { files: number; bytes: number };
  categories: (Sizes & { id: string; label: string; recoverable: boolean })[];
  apps: (Sizes & { id: string; label: string })[];
  small_apps?: Sizes & { count: number };
  days: { added: number; files: number }[];
  folders: Folder[];
  heaps: Heap[];
  files: SpentFile[];
}
export interface Trash { bytes: number; files: number; complete: boolean; bins: { path: string; bytes: number; complete: boolean }[] }
/** The disk now, and what is on it besides the files. */
export interface Space {
  total: number; free: number; files: number; whole: boolean; unseen: number;
  /** What the system names of `unseen`, a line each; and how much of it their sizes explain. */
  hidden?: string[]; unseen_named?: number;
  swap: { bytes: number; outside: number; files: { path: string; bytes: number; listed: boolean }[] };
}
/** A folder or file that differs from an earlier day. `node` is -1 if it is gone. */
export interface Change { node: number; path: string; name: string; change: number; before: number; now: number; exists: boolean }
/** `from` is 0, and nothing else is there, if no earlier day is known. */
export interface Growth {
  snapshot?: number;
  from: number; to: number; late: boolean; other_backend: boolean; before: number; now: number; smallest_file: number;
  places: Change[]; grew: Change[]; grew_count: number; grew_bytes: number; shrank: Change[]; shrank_count: number; shrank_bytes: number;
}
export interface SpentQuery {
  since: number; until: number; day: number; node: number; max_files: number;
  only_day?: number; category?: string; app?: string;
}

interface Props {
  ask: <R>(command: string, args?: Record<string, unknown>) => Promise<R>;
  /** Changes with every new snapshot: node ids mean something within one only. */
  epoch: number;
  root: number;
  absolute: (enginePath: string) => string;
  onFile: (file: Pick<SpentFile, 'node' | 'path'> & { snapshot?: number }) => void;
  onReveal: (path: string) => void;
  onCopy: (path: string) => void;
  /** Not offered without it. */
  onTrash?: (file: SpentFile & { snapshot?: number }) => void;
}

const MAX_FILES = 200, MAX_PLACES = 40;
const PERIODS = [1, 7, 30, 365], HOURS = [1, 6];
const midnight = (t: Date) => new Date(t.getFullYear(), t.getMonth(), t.getDate());
const dayBefore = (n: number) => { const t = midnight(new Date()); t.setDate(t.getDate() - n); return t; };
const total = (s: Sizes) => s.added + s.modified;
const signed = (bytes: number) => (bytes < 0 ? '−' : '+') + size(Math.abs(bytes));
const dateTime = (unix: number) => new Date(unix * 1000).toLocaleString('en-US', { month: 'short', day: 'numeric', hour: '2-digit', minute: '2-digit' });
const clock = (unix: number) => new Date(unix * 1000).toLocaleTimeString('en-GB', { hour: '2-digit', minute: '2-digit' });
const shortDate = (unix: number) => new Date(unix * 1000).toLocaleDateString('en-US', { month: 'short', day: 'numeric' });

const CARD: React.CSSProperties = { background: 'var(--bg2)', border: '1px solid var(--bd)', borderRadius: 11, padding: '10px 12px', minWidth: 0 };
const TITLE: React.CSSProperties = { fontSize: 10.5, fontWeight: 700, letterSpacing: '0.03em', textTransform: 'uppercase', color: 'var(--tx-lo)', marginBottom: 6 };
const MONO: React.CSSProperties = { fontFamily: "'JetBrains Mono',monospace", fontSize: 11.5, whiteSpace: 'nowrap' };
const CUT: React.CSSProperties = { overflow: 'hidden', textOverflow: 'ellipsis', whiteSpace: 'nowrap', minWidth: 0 };
const PLAIN: React.CSSProperties = { font: 'inherit', color: 'inherit', background: 'none', border: 'none', padding: 0, textAlign: 'left', cursor: 'pointer' };
const SHOW: React.CSSProperties = { ...PLAIN, color: 'var(--tx-dim)', fontSize: 11, whiteSpace: 'nowrap', flexShrink: 0 };
const button = (on: boolean): React.CSSProperties => ({
  ...PLAIN, fontSize: 12, fontWeight: 600, padding: '5px 10px', borderRadius: 7, whiteSpace: 'nowrap',
  color: on ? 'var(--tx-hi)' : 'var(--tx-mid)', background: on ? 'rgba(var(--ac-rgb),0.18)' : 'var(--inset)',
});
/** A fact, not a promise: a film in a temporary folder is in "caches" too. */
const Kind: React.FC<{ category: string }> = ({ category }) => (
  <span title={category === 'builds' ? 'Build output and packages: usually made again by the build. Look before you delete.'
    : 'Caches, logs and temporary files: usually made again by the program. Look before you delete.'}
    style={{ fontSize: 10, color: 'var(--tx-mid)', border: '1px solid var(--bd2)', borderRadius: 4, padding: '0 4px', flexShrink: 0 }}>
    {category === 'builds' ? 'build' : 'cache'}</span>
);

const TOLD = 'rgba(var(--ac-rgb),0.10)';      // behind the row that the panel below tells about
/** What the chosen row is, where it is and what changed in it. */
const Told: React.FC<{ about: About; period: string; many: boolean; absolute: (p: string) => string }> = ({ about, period, many, absolute }) => {
  const words = aboutWords(about, period, many);
  const asked: React.CSSProperties = { color: 'var(--tx-dim)', textAlign: 'right', whiteSpace: 'nowrap' };
  const said: React.CSSProperties = { margin: 0, minWidth: 0, overflowWrap: 'anywhere' };
  return (
    <dl style={{ display: 'grid', gridTemplateColumns: 'max-content 1fr', columnGap: 12, rowGap: 3, margin: 0, fontSize: 12, color: 'var(--tx)' }}>
      <dt style={asked}>Selected</dt>
      <dd style={{ ...said, fontWeight: 700, color: 'var(--tx-hi)', borderLeft: `4px solid ${hueColor(CAT_HUE[catOf({ category: about.category })])}`, paddingLeft: 6 }}>
        {about.name || absolute(about.path)}</dd>
      <dt style={asked}>What it is</dt><dd style={said}>{words.what}</dd>
      <dt style={asked}>Where it is</dt><dd style={said}>{absolute(about.path)}{words.mostIn && <><br />Most of it is in {words.mostIn}</>}</dd>
      <dt style={asked}>What changed</dt><dd style={said}>{words.change}</dd>
    </dl>
  );
};

/** A bar per entry: what is new in full colour, what changed paler. */
const Bars: React.FC<{ title: string; empty: string; entries: { id: string; label: string; hue: number; sizes: Sizes; mark?: boolean }[];
  chosen?: string; onChoose: (id?: string) => void; rest?: string }> = ({ title, empty, entries, chosen, onChoose, rest }) => {
  const most = Math.max(1, ...entries.map(e => total(e.sizes)));
  return (
    <section aria-label={title} style={{ ...CARD, display: 'flex', flexDirection: 'column', overflow: 'hidden' }}>
      <div style={TITLE}>{title}</div>
      <div style={{ overflowY: 'auto', minHeight: 0 }}>
        {entries.length === 0 && <div style={{ fontSize: 12, color: 'var(--tx-dim)' }}>{empty}</div>}
        {entries.map(e => {
          const on = chosen === e.id;
          return (
            <button key={e.id} aria-pressed={on} onClick={() => onChoose(on ? undefined : e.id)}
              title={`${e.label}\nNew: ${size(e.sizes.added)}\nIn files that changed: ${size(e.sizes.modified)}\n${formatNum(e.sizes.files)} files`}
              style={{ ...PLAIN, display: 'block', width: '100%', padding: '3px 6px', borderRadius: 6, background: on ? 'rgba(var(--ac-rgb),0.14)' : 'none', opacity: chosen !== undefined && !on ? 0.55 : 1 }}>
              <span style={{ display: 'flex', gap: 8, fontSize: 12, color: 'var(--tx)' }}>
                <span style={{ ...CUT, flex: 1 }}>{e.label}</span>
                <span style={{ ...MONO, color: 'var(--tx-hi)' }}>{size(total(e.sizes))}</span>
              </span>
              <span style={{ display: 'flex', height: 4, borderRadius: 2, marginTop: 2, background: 'var(--track)', overflow: 'hidden' }}>
                <span style={{ width: `${e.sizes.added / most * 100}%`, background: hueColor(e.hue) }} />
                <span style={{ width: `${e.sizes.modified / most * 100}%`, background: hueColor(e.hue), opacity: 0.4 }} />
              </span>
            </button>
          );
        })}
        {rest && <div style={{ fontSize: 11, color: 'var(--tx-dim)', padding: '3px 6px' }}>{rest}</div>}
      </div>
    </section>
  );
};

/** Folders or files by how much they grew or shrank; bars to the right and to the left of the middle. */
const Changes: React.FC<{ title: string; note?: string; empty: string; changes: Change[]; label: (c: Change) => string; absolute: (p: string) => string;
  onOpen: (c: Change) => void }> = ({ title, note, empty, changes, label, absolute, onOpen }) => {
  const most = Math.max(1, ...changes.map(c => Math.abs(c.change)));
  return (
    <section aria-label={title} style={{ ...CARD, display: 'flex', flexDirection: 'column', overflow: 'hidden' }}>
      <div style={{ ...TITLE, padding: '0 6px' }}>{title}{note && <span style={{ fontWeight: 400, textTransform: 'none' }}> · {note}</span>}</div>
      <div style={{ overflowY: 'auto', minHeight: 0 }}>
        {changes.length === 0 && <div style={{ fontSize: 12, color: 'var(--tx-dim)', padding: 6 }}>{empty}</div>}
        {changes.map(c => (
          <div key={c.path} title={`${absolute(c.path)}\nBefore: ${size(c.before)}\nNow: ${c.exists ? size(c.now) : 'deleted or moved away'}`}
            style={{ display: 'flex', alignItems: 'center', gap: 6, padding: '3px 6px', fontSize: 12 }}>
            {c.node >= 0
              ? <button onClick={() => onOpen(c)} style={{ ...PLAIN, ...CUT, color: 'var(--tx)' }}>{label(c)}</button>
              : <span style={{ ...CUT, color: 'var(--tx-mid)' }}>{label(c)}</span>}
            {!c.exists && <span style={{ fontSize: 10, color: 'var(--tx-mid)', border: '1px solid var(--bd2)', borderRadius: 4, padding: '0 4px', flexShrink: 0 }}>gone</span>}
            {c.exists && c.before === 0 && <span style={{ fontSize: 10, color: 'var(--tx-mid)', border: '1px solid var(--bd2)', borderRadius: 4, padding: '0 4px', flexShrink: 0 }}>new</span>}
            <span style={{ flex: 1 }} />
            <span style={{ width: 80, height: 4, borderRadius: 2, background: 'var(--track)', flexShrink: 0, display: 'flex', justifyContent: c.change < 0 ? 'flex-end' : 'flex-start',
              paddingLeft: c.change < 0 ? 0 : 40, paddingRight: c.change < 0 ? 40 : 0, boxSizing: 'border-box' }}>
              <span style={{ width: `${Math.abs(c.change) / most * 100}%`, borderRadius: 2, background: c.change < 0 ? 'var(--pos)' : 'var(--ac)' }} />
            </span>
            <span style={{ ...MONO, width: 74, textAlign: 'right', flexShrink: 0, color: 'var(--tx-hi)' }}>{signed(c.change)}</span>
          </div>
        ))}
      </div>
    </section>
  );
};

/** The folders as tiles: the area is how much one changed, the colour whether it grew or shrank. In percent, so it needs no size. */
const GrowthMap: React.FC<{ changes: Change[]; label: (c: Change) => string; absolute: (p: string) => string; onOpen: (c: Change) => void }> =
  ({ changes, label, absolute, onOpen }) => (
    <section aria-label="Map of changes" style={{ ...CARD, flex: 1, minHeight: 200, position: 'relative', padding: 0, overflow: 'hidden' }}>
      {changes.length === 0 && <div style={{ fontSize: 12, color: 'var(--tx-dim)', padding: 12 }}>No folder changed much.</div>}
      {squarify(changes.map(c => Math.abs(c.change)), 300, 100).map(t => {
        const c = changes[t.index], goes = c.node >= 0 && c.name !== '';
        return (
          <button key={c.path} disabled={!goes} onClick={() => onOpen(c)} aria-label={`${label(c)}, ${signed(c.change)}`}
            title={`${absolute(c.path)}\n${signed(c.change)}\nBefore: ${size(c.before)}\nNow: ${c.exists ? size(c.now) : 'deleted or moved away'}`}
            style={{ ...PLAIN, position: 'absolute', left: `${t.x / 3}%`, top: `${t.y}%`, width: `${t.w / 3}%`, height: `${t.h}%`, boxSizing: 'border-box',
              border: '1px solid var(--bg1)', borderRadius: 3, overflow: 'hidden', padding: '3px 6px', textAlign: 'left', cursor: goes ? 'pointer' : 'default',
              display: 'flex', flexDirection: 'column', alignItems: 'flex-start', justifyContent: 'flex-start', fontSize: 11.5, lineHeight: 1.35, color: 'var(--tx-hi)',
              background: `color-mix(in srgb, ${c.change < 0 ? 'var(--pos)' : 'var(--neg)'} 38%, var(--bg1))` }}>
            <span style={{ ...CUT, maxWidth: '100%', flexShrink: 0 }}>{label(c)}</span>
            <span style={{ ...MONO, whiteSpace: 'nowrap', flexShrink: 0 }}>{signed(c.change)}</span>
          </button>
        );
      })}
    </section>
  );

const SpentView: React.FC<Props> = ({ ask, epoch, root, absolute, onFile, onReveal, onCopy, onTrash }) => {
  const [days, setDays] = useState(7);
  const [from, setFrom] = useState('');                      // a date instead of a number of days
  const [hours, setHours] = useState(0);                     // the last hours, by the clock, if above 0
  const [category, setCategory] = useState<string>();
  const [app, setApp] = useState<string>();
  const [onlyDay, setOnlyDay] = useState<number>();
  const [place, setPlace] = useState<{ node: number; snapshot?: number; name: string }[]>([]);     // the folder looked into, from the top
  const [answer, setAnswer] = useState<{ of: SpentQuery; spent: Spent; period: string }>();     // `period`: that of the question, in words
  const [trash, setTrash] = useState<Trash>();
  const [space, setSpace] = useState<Space | null>();
  const [growth, setGrowth] = useState<Growth & { of: number }>();
  const [shown, setShown] = useState<'dates' | 'sizes' | 'map'>('dates');   // by dates of files, or by sizes of earlier days
  const [error, setError] = useState('');
  const [daily, setDaily] = useState<boolean>();             // the sizes are kept every day; unknown: no switch
  const [switching, setSwitching] = useState(false);
  const [dailyError, setDailyError] = useState('');
  const [open, setOpen] = useState<Record<number, Folder[]>>({});
  const [chosen, setChosen] = useState<{ node: number; many: boolean }>();     // the row to tell about; none: the first
  const [about, setAbout] = useState<{ of: number; period: string; about?: About; error?: string }>();
  const asked = useRef(0);

  const period = useMemo(() => {
    const start = from ? new Date(`${from}T00:00:00`) : dayBefore(days);
    const since = Math.floor(start.getTime() / 1000), until = Math.max(since + 1, Math.floor(Date.now() / 1000));
    // By the clock: five minutes, a quarter of an hour or an hour to a bar.
    if (hours > 0 && !from) return { since: until - hours * 3600, until, day: hours <= 2 ? 300 : hours <= 12 ? 900 : 3600 };
    return { since, until, day: until - since > 70 * DAY ? 7 * DAY : DAY };
    // eslint-disable-next-line react-hooks/exhaustive-deps -- a new snapshot: the period ends now
  }, [days, from, hours, epoch]);

  // Folders of an older snapshot have other numbers.
  const [shownEpoch, setShownEpoch] = useState(epoch);
  if (shownEpoch !== epoch) {
    setShownEpoch(epoch);
    setPlace([]);
  }

  const node = shownEpoch === epoch && place.length ? place[place.length - 1].node : root;
  const snapshot = node === root ? undefined : place[place.length - 1]?.snapshot;
  const query = useMemo<SpentQuery>(() => ({ ...period, node, max_files: MAX_FILES, only_day: onlyDay, category, app }),
    [period, node, onlyDay, category, app]);

  const periodText = from ? `since ${new Date(`${from}T00:00:00`).toLocaleDateString('en-US', { year: 'numeric', month: 'short', day: 'numeric' })}`
    : hours > 0 ? (hours === 1 ? 'in the last hour' : `in the last ${hours} hours`)
    : days === 1 ? 'since yesterday' : days === 365 ? 'in the last year' : `in the last ${days} days`;

  useEffect(() => {
    ++asked.current;       // folders asked for before belong to another answer
    let gone = false;
    ask<Spent>('get_spent', { query, snapshot }).then(spent => {
      if (gone) return;
      setOpen({});
      setChosen(undefined);      // the lists are others now
      setError('');
      setAnswer({ of: query, spent, period: periodText });
    }, e => { if (!gone) setError(String(e)); });
    return () => { gone = true; };
  }, [ask, query, snapshot, periodText]);

  useEffect(() => {
    let gone = false;
    ask<Trash>('get_trash').then(t => { if (!gone) setTrash(t); }, () => { if (!gone) setTrash(undefined); });
    ask<Space | null>('get_space').then(v => { if (!gone) setSpace(v); }, () => { if (!gone) setSpace(undefined); });
    return () => { gone = true; };
  }, [ask, epoch]);

  useEffect(() => {
    let gone = false;
    ask<boolean>('get_daily').then(on => { if (!gone) setDaily(on); }, () => { if (!gone) setDaily(undefined); });
    return () => { gone = true; };
  }, [ask]);

  const switchDaily = async (on: boolean) => {
    setSwitching(true);
    setDailyError('');
    try {
      await ask('set_daily', { on });
      setDaily(on);
    } catch (e) {
      setDailyError(`${on ? 'The sizes are not kept every day' : 'This could not be switched off'}: ${String(e)}`);
    }
    setSwitching(false);
  };

  useEffect(() => {
    let gone = false;
    ask<Growth>('get_growth', { query: { since: period.since, node, max_places: MAX_PLACES, max_files: MAX_FILES }, snapshot })
      .then(g => { if (!gone) setGrowth({ ...g, of: node }); }, () => { if (!gone) setGrowth(undefined); });
    return () => { gone = true; };
  }, [ask, period.since, node, snapshot]);

  const toggle = useCallback((folder: number) => {
    if (open[folder]) { setOpen(({ [folder]: _, ...rest }) => rest); return; }
    const mine = asked.current;
    ask<Spent>('get_spent', { query: { ...query, node: folder, max_files: 0 }, snapshot: answer?.spent.snapshot }).then(s => {
      if (mine === asked.current) setOpen(o => ({ ...o, [folder]: s.folders }));
    }, e => { if (mine === asked.current) setError(String(e)); });
  }, [ask, open, query, answer]);

  // The row that the panel tells about: the one that was asked for, else the first of the lists, so that there is
  // an answer without a click: the largest of the big folders, or of the folders, or the largest file.
  const lists = answer?.spent;
  const told = chosen ?? (lists?.heaps[0] ? { node: lists.heaps[0].node, many: true } : lists?.folders[0] ? { node: lists.folders[0].node, many: false }
    : lists?.files[0] ? { node: lists.files[0].node, many: false } : undefined);
  const toldNode = told?.node;
  useEffect(() => {
    if (toldNode === undefined || !answer) return;
    let gone = false;
    ask<About>('get_about', { node: toldNode, query: { ...answer.of, max_files: 0 }, snapshot: answer.spent.snapshot })
      .then(a => { if (!gone) setAbout({ of: toldNode, period: answer.period, about: a }); },
            e => { if (!gone) setAbout({ of: toldNode, period: answer.period, error: String(e) }); });
    return () => { gone = true; };
  }, [ask, toldNode, answer]);
  /** Of a row: the button that asks the panel below to tell about it. A letter in a ring, as a word would take the room of the name. */
  const tell = (node: number, name: string, many = false) => {
    const on = told?.node === node;
    return (
      <button onClick={() => setChosen({ node, many })} aria-label={`About ${name}`} aria-pressed={on} title="What it is, where it is and what changed"
        style={{ ...PLAIN, width: 15, height: 15, flexShrink: 0, borderRadius: '50%', border: `1px solid ${on ? 'var(--ac)' : 'var(--tx-dim)'}`, textAlign: 'center',
          fontFamily: 'Georgia, serif', fontStyle: 'italic', fontSize: 10.5, lineHeight: '13px', color: on ? 'var(--tx-hi)' : 'var(--tx-dim)', background: on ? 'rgba(var(--ac-rgb),0.35)' : 'none' }}>i</button>
    );
  };

  const choosePeriod = (n: number, date = '', h = 0) => { setDays(n); setFrom(date); setHours(h); setOnlyDay(undefined); };

  const s = answer?.spent;
  const dayStart = (i: number) => (answer?.of.since ?? 0) + i * (answer?.of.day ?? DAY);
  const byClock = (answer?.of.day ?? DAY) < DAY;
  const dayName = (i: number) => byClock ? `${clock(dayStart(i))} – ${clock(Math.min(dayStart(i + 1), answer!.of.until))}`
    : answer?.of.day === DAY ? shortDate(dayStart(i)) : `${shortDate(dayStart(i))} – ${shortDate(dayStart(i + 1) - DAY / 2)}`;
  const catName = (id: string) => CAT_LABEL[catOf({ category: id })];
  const appName = (id: string) => s?.apps.find(a => a.id === id)?.label || (id ? id : 'No known application');

  const filters: { text: string; clear: () => void }[] = [];
  if (app !== undefined) filters.push({ text: appName(app), clear: () => setApp(undefined) });
  if (category !== undefined) filters.push({ text: catName(category), clear: () => setCategory(undefined) });
  if (onlyDay !== undefined) filters.push({ text: dayName(onlyDay), clear: () => setOnlyDay(undefined) });

  const folderRows: React.ReactNode[] = [];
  const mostFolder = Math.max(1, ...(s?.folders ?? []).map(total));
  const put = (folders: Folder[], depth: number, above: { node: number; name: string }[]) => {
    for (const f of folders) {
      const path = [...above, { node: f.node, snapshot: s?.snapshot, name: f.name }];
      folderRows.push(
        <div key={f.node} style={{ display: 'flex', alignItems: 'center', gap: 6, padding: '3px 6px', paddingLeft: 6 + depth * 14, fontSize: 12, borderRadius: 6, background: told?.node === f.node ? TOLD : undefined }}>
          <button aria-label={`${open[f.node] ? 'Close' : 'Open'} ${f.name}`} aria-expanded={!!open[f.node]} onClick={() => toggle(f.node)}
            style={{ ...PLAIN, width: 14, color: 'var(--tx-dim)' }}>{open[f.node] ? '▾' : '▸'}</button>
          <button onClick={() => setPlace([...place, ...path])} title={`Look into ${f.name}\nNew: ${size(f.added)}\nIn files that changed: ${size(f.modified)}\n${formatNum(f.files)} files`}
            style={{ ...PLAIN, ...CUT, color: 'var(--tx)' }}>{f.name}</button>
          {f.recoverable && <Kind category={f.category} />}
          <span style={{ flex: 1 }} />
          {tell(f.node, f.name)}
          <button onClick={() => onReveal(absolute(f.path))} aria-label={`Show the folder ${f.name}`} style={SHOW}>Show</button>
          <span style={{ width: 60, minWidth: 0, flexShrink: 100, height: 4, borderRadius: 2, background: 'var(--track)', overflow: 'hidden' }}>
            <span style={{ display: 'block', height: '100%', width: `${total(f) / mostFolder * 100}%`, background: 'var(--ac)' }} />
          </span>
          <span style={{ ...MONO, width: 66, textAlign: 'right', color: 'var(--tx-hi)' }}>{size(f.added)}</span>
          <span style={{ ...MONO, width: 66, textAlign: 'right', color: 'var(--tx-dim)' }}>{size(f.modified)}</span>
        </div>);
      if (open[f.node]) put(open[f.node], depth + 1, path);
    }
  };
  if (s) put(s.folders, 0, []);

  const mostHeap = Math.max(1, ...(s?.heaps ?? []).map(total));
  const heapRows = (s?.heaps ?? []).map(h => {
    const path = absolute(h.path);
    return (
      <div key={h.node} title={`${path}\nNew: ${size(h.added)}\nIn files that changed: ${size(h.modified)}\n${formatNum(h.files)} files, without those of other big folders in it\nThe last on ${dateText(h.last_unix)}`}
        style={{ padding: '3px 6px', fontSize: 12, borderRadius: 6, background: told?.node === h.node ? TOLD : undefined }}>
        <div style={{ display: 'flex', alignItems: 'center', gap: 6 }}>
          <span style={{ width: 8, height: 8, borderRadius: 2, flexShrink: 0, background: hueColor(CAT_HUE[catOf(h)]) }} />
          <button onClick={() => { if (h.node !== node) setPlace([...place, { node: h.node, snapshot: s?.snapshot, name: h.name }]); }} style={{ ...PLAIN, ...CUT, color: 'var(--tx)' }}>{h.name || 'Right here'}</button>
          <span style={{ flex: 1 }} />
          {tell(h.node, h.name || 'this folder', true)}
          <button onClick={() => onReveal(path)} aria-label={`Show the folder ${h.name}`} style={SHOW}>Show</button>
          <span style={{ ...MONO, width: 66, textAlign: 'right', color: 'var(--tx-hi)' }}>{size(total(h))}</span>
        </div>
        <div style={{ ...CUT, fontSize: 10.5, color: 'var(--tx-mid)', paddingLeft: 14 }}>{formatNum(h.files)} files · {h.mixed ? 'mostly ' : ''}{catName(h.category)} · {ageText(h.last_unix)}</div>
        <div style={{ ...CUT, fontSize: 10.5, color: 'var(--tx-dim)', paddingLeft: 14 }}>{h.path.includes('/') ? 'in ' + h.path.slice(h.path.indexOf('/') + 1) : 'right here'}</div>
        <div style={{ display: 'flex', height: 3, borderRadius: 2, marginTop: 2, marginLeft: 14, background: 'var(--track)', overflow: 'hidden' }}>
          <span style={{ width: `${total(h) / mostHeap * 100}%`, background: hueColor(CAT_HUE[catOf(h)]) }} />
        </div>
      </div>
    );
  });

  const bySize = shown !== 'dates';
  const known = growth && growth.from > 0 && growth.of === node ? growth : undefined;
  const net = known ? known.now - known.before : 0;
  const places = [...(known?.places ?? [])].filter(c => c.change !== 0).sort((a, b) => Math.abs(b.change) - Math.abs(a.change));
  const nameOf = (c: Change) => c.name || 'here, in smaller places';
  const openPlace = (c: Change) => { if (c.name) setPlace([...place, { node: c.node, snapshot: growth?.snapshot, name: c.name }]); };
  const changed = [...(known?.grew ?? []), ...(known?.shrank ?? [])].sort((a, b) => Math.abs(b.change) - Math.abs(a.change));
  const changedCount = (known?.grew_count ?? 0) + (known?.shrank_count ?? 0);

  const mostDay = Math.max(1, ...(s?.days ?? []).map(d => d.added));
  const head = (first: string, a: string, b: string) => (
    <div style={{ ...TITLE, display: 'flex', gap: 6, padding: '0 6px' }}><span style={{ flex: 1 }}>{first}</span>
      <span style={{ width: 66, textAlign: 'right' }}>{a}</span><span style={{ width: 66, textAlign: 'right' }}>{b}</span></div>
  );

  return (
    <div style={{ flex: 1, minHeight: 0, display: 'flex', flexDirection: 'column', gap: 10, padding: 12, overflow: 'auto' }}>
      <div style={{ display: 'flex', alignItems: 'center', gap: 6, flexWrap: 'wrap' }}>
        {HOURS.map(h => (
          <button key={`h${h}`} aria-pressed={!from && hours === h} onClick={() => choosePeriod(days, '', h)} style={button(!from && hours === h)}>
            {h === 1 ? 'Last hour' : `${h} hours`}
          </button>
        ))}
        {PERIODS.map(n => (
          <button key={n} aria-pressed={!from && !hours && days === n} onClick={() => choosePeriod(n)} style={button(!from && !hours && days === n)}>
            {n === 1 ? 'Since yesterday' : n === 365 ? 'Year' : `${n} days`}
          </button>
        ))}
        <label style={{ fontSize: 12, color: 'var(--tx-mid)', marginLeft: 4 }}>since{' '}
          <input type="date" aria-label="Since date" value={from} max={new Date().toISOString().slice(0, 10)}
            onChange={e => { const v = e.target.value; if (!v || Number(v.slice(0, 4)) > 1970) choosePeriod(days, v); }}
            style={{ font: 'inherit', color: 'var(--tx)', background: 'var(--inset)', border: '1px solid var(--bd2)', borderRadius: 6, padding: '3px 6px' }} />
        </label>
        <span style={{ flex: 1 }} />
        {daily !== undefined && (
          <label title={'Once a day the system starts this program without a window to note the sizes of this folder or drive.\nWithout gaps it can be told what grew and what was deleted since any day.'}
            style={{ display: 'flex', alignItems: 'center', gap: 5, fontSize: 12, color: 'var(--tx-mid)' }}>
            <input type="checkbox" checked={daily} disabled={switching} onChange={e => { void switchDaily(e.target.checked); }} />
            Keep the sizes every day
          </label>
        )}
        {filters.map(f => (
          <button key={f.text} onClick={f.clear} title="Remove this filter" style={button(true)}>{f.text} ×</button>
        ))}
      </div>

      {dailyError && <div role="alert" style={{ color: 'var(--neg)', fontSize: 12.5 }}>{dailyError}</div>}
      {place.length > 0 && (
        <nav aria-label="Folder" style={{ display: 'flex', flexWrap: 'wrap', gap: 4, fontSize: 12, color: 'var(--tx-mid)' }}>
          <button onClick={() => setPlace([])} style={{ ...PLAIN, color: 'var(--ac)' }}>Whole disk</button>
          {place.map((p, i) => <React.Fragment key={p.node}><span>›</span>
            <button onClick={() => setPlace(place.slice(0, i + 1))} style={{ ...PLAIN, color: i + 1 < place.length ? 'var(--ac)' : 'var(--tx-hi)' }}>{p.name}</button></React.Fragment>)}
        </nav>
      )}

      {error && <div role="alert" style={{ color: 'var(--neg)', fontSize: 12.5 }}>This could not be worked out: {error}</div>}
      {!s && !error && <div style={{ color: 'var(--tx-dim)', fontSize: 13 }}>Working it out…</div>}
      {s && (
        <>
          <div style={{ display: 'flex', alignItems: 'baseline', gap: 16, flexWrap: 'wrap' }}>
            <span style={{ fontSize: 22, fontWeight: 700, color: 'var(--tx-hi)' }}>{size(s.added)} new</span>
            <span style={{ fontSize: 12.5, color: 'var(--tx-mid)' }}>in {formatNum(s.added_files)} {s.added_files === 1 ? 'file' : 'files'}</span>
            <span style={{ fontSize: 12.5, color: 'var(--tx-mid)' }}
              title={s.compared ? comparedText(s.compared, s.modified_files) : 'Whole sizes: how much these files grew is not known from their dates'}>
              {size(s.modified)} in {formatNum(s.modified_files)} older {s.modified_files === 1 ? 'file' : 'files'} that changed
            </span>
            {s.beyond_end && (
              <span style={{ fontSize: 12.5, color: 'var(--tx-mid)' }} title={BEYOND_END}>
                {size(s.beyond_end.bytes)} of it is room beyond the end of {formatNum(s.beyond_end.files)} {s.beyond_end.files === 1 ? 'file' : 'files'}
              </span>
            )}
            {trash && (trash.files > 0 || !trash.complete) && (
              <span title={trash.bins.map(b => `${absolute(b.path)}: ${size(b.bytes)}${b.complete ? '' : ', partly unreadable'}`).join('\n')}
                style={{ fontSize: 12.5, color: 'var(--warn)' }}>
                {trash.complete ? '' : 'At least '}{size(trash.bytes)} in the trash, free once it is emptied
              </span>
            )}
          </div>

          <div role="group" aria-label="Growth" style={{ display: 'flex', alignItems: 'baseline', gap: 16, flexWrap: 'wrap', fontSize: 12.5, color: 'var(--tx-mid)' }}>
            {known ? (
              <>
                <span title={`Before: ${size(known.before)}\nNow: ${size(known.now)}\nCompared with ${dateTime(known.from)}`}>
                  <b style={{ color: 'var(--tx-hi)' }}>{signed(net)}</b> in all since {dateTime(known.from)}</span>
                {known.late && <span>the history starts then</span>}
                {known.other_backend && <span title="With and without administrator rights, for example: a part of the difference may be folders that only one of the scans could read.">the two scans were made in different ways</span>}
              </>
            ) : growth?.from === 0 && <span>What grew and what was deleted shows from tomorrow on: today is the first day of the history.</span>}
          </div>
          {space && (
            <div aria-label="Disk" role="group" style={{ display: 'flex', gap: 16, flexWrap: 'wrap', fontSize: 12.5, color: 'var(--tx-mid)' }}>
              <span>{size(space.free)} free of {size(space.total)}</span>
              {space.swap.bytes > 0 && (
                <span title={`Memory that the system keeps on the disk: swap, and the contents of the memory during sleep.\n${space.swap.outside > 0
                  ? 'It is on a volume of its own, so it is not among the files. It shrinks when programs that use much memory are closed, at the latest after a restart.'
                  : 'These files are among the others.'}\n${space.swap.files.slice(0, 5).map(f => f.path).join('\n')}${space.swap.files.length > 5 ? `\nand ${space.swap.files.length - 5} more` : ''}`}
                  style={{ color: space.swap.bytes > space.total * 0.02 ? 'var(--warn)' : undefined }}>{size(space.swap.bytes)} of memory in swap</span>
              )}
              {space.unseen >= GB && (
                <span title={['Used, but not by the files that the scan found: folders that this program may not read, snapshots, other volumes that share the disk, the file system itself.', ...(space.hidden ?? [])].join('\n')}>
                  {size(space.unseen)} not seen by the scan</span>
              )}
            </div>
          )}

          <div style={{ display: 'grid', gridTemplateColumns: '1fr 1fr 1.2fr', gridTemplateRows: '170px', gap: 10, flexShrink: 0 }}>
            <Bars title="Who" empty="Nothing" chosen={app} onChoose={setApp}
              rest={s.small_apps?.count ? `and ${formatNum(s.small_apps.count)} smaller, ${size(total(s.small_apps))} in all` : undefined}
              entries={s.apps.map((a, i) => ({ id: a.id, label: a.label || 'No known application', hue: a.id ? (i * 67 + 200) % 360 : 250, sizes: a }))} />
            <Bars title="What" empty="Nothing" chosen={category} onChoose={setCategory}
              entries={s.categories.map(c => ({ id: c.id, label: catName(c.id), hue: CAT_HUE[catOf({ category: c.id })], sizes: c }))} />
            <section aria-label="When" style={{ ...CARD, display: 'flex', flexDirection: 'column' }}>
              <div style={TITLE}>When it appeared</div>
              <div style={{ flex: 1, display: 'flex', alignItems: 'stretch', gap: s.days.length > 40 ? 1 : 3, minHeight: 0 }}>
                {s.days.map((d, i) => (
                  <button key={i} aria-label={`${dayName(i)}: ${size(d.added)}`} aria-pressed={onlyDay === i} title={`${dayName(i)}\n${size(d.added)} in ${formatNum(d.files)} files`}
                    onClick={() => setOnlyDay(onlyDay === i ? undefined : i)}
                    style={{ ...PLAIN, flex: 1, minWidth: 0, display: 'flex', alignItems: 'flex-end', opacity: onlyDay !== undefined && onlyDay !== i ? 0.4 : 1 }}>
                    <span style={{ width: '100%', height: `${d.added ? Math.max(2, d.added / mostDay * 100) : 0}%`, background: 'var(--ac)', borderRadius: '2px 2px 0 0' }} />
                  </button>
                ))}
              </div>
              <div style={{ display: 'flex', justifyContent: 'space-between', ...MONO, fontSize: 10, color: 'var(--tx-dim)', marginTop: 4 }}>
                <span>{byClock ? clock(dayStart(0)) : shortDate(dayStart(0))}</span><span>{byClock ? clock(answer!.of.until) : shortDate(answer!.of.until)}</span>
              </div>
            </section>
          </div>

          {known && (
            <div role="group" aria-label="Lists" style={{ display: 'flex', gap: 6 }}>
              <button aria-pressed={!bySize} onClick={() => setShown('dates')} style={button(!bySize)}>New and changed</button>
              <button aria-pressed={shown === 'sizes'} onClick={() => setShown('sizes')} style={button(shown === 'sizes')}>Grown and deleted</button>
              <button aria-pressed={shown === 'map'} onClick={() => setShown('map')} style={button(shown === 'map')}>Map of changes</button>
              {bySize && filters.length > 0 && <span style={{ fontSize: 12, color: 'var(--tx-dim)', alignSelf: 'center' }}>of all files: the history does not know the filters above</span>}
            </div>
          )}
          {known && shown === 'map' ? (
            <GrowthMap changes={places} absolute={absolute} label={nameOf} onOpen={openPlace} />
          ) : known && bySize ? (
            <div style={{ flex: 1, minHeight: 200, display: 'grid', gridTemplateColumns: '1fr 1fr', gap: 10 }}>
              <Changes title="Folders that changed" empty="No folder changed much." changes={places} absolute={absolute}
                label={nameOf} onOpen={openPlace} />
              <Changes title="Files that changed" empty="No large file came, went or changed its size." changes={changed} absolute={absolute}
                note={`from ${size(known.smallest_file)}${changedCount > changed.length ? `, ${changed.length} of ${formatNum(changedCount)}` : ''}`}
                label={c => c.name.slice(c.name.lastIndexOf('/') + 1)} onOpen={c => onFile({ node: c.node, snapshot: growth?.snapshot, path: c.path })} />
            </div>
          ) : (
          <div style={{ flex: '1 0 auto', minHeight: 200, display: 'grid', gridTemplateColumns: 'repeat(auto-fit, minmax(340px, 1fr))', gridAutoRows: 'minmax(200px, 1fr)', gap: 10 }}>
            <section aria-label="Big folders" style={{ ...CARD, display: 'flex', flexDirection: 'column', overflow: 'hidden' }}>
              <div title="Folders at any depth that are large because of many files, such as photos copied into one place. Large single files are in the list of files."
                style={{ ...TITLE, display: 'flex', gap: 6, padding: '0 6px' }}><span style={{ flex: 1 }}>Big folders <span style={{ fontWeight: 400, textTransform: 'none' }}>· many files each</span></span><span>Size</span></div>
              <div style={{ overflowY: 'auto', minHeight: 0, flex: '1 1 0' }}>
                {heapRows}
                {s.heaps.length === 0 && <div style={{ fontSize: 12, color: 'var(--tx-dim)', padding: 6 }}>No folder got large by many files.</div>}
              </div>
            </section>
            <section aria-label="Folders" style={{ ...CARD, display: 'flex', flexDirection: 'column', overflow: 'hidden' }}>
              {head('Folders', 'New', 'Changed')}
              <div style={{ overflowY: 'auto', minHeight: 0, flex: '1 1 0' }}>
                {folderRows}
                {s.folders.length === 0 && <div style={{ fontSize: 12, color: 'var(--tx-dim)', padding: 6 }}>No folder here has anything from this period.</div>}
              </div>
            </section>
            <section aria-label="Files" style={{ ...CARD, display: 'flex', flexDirection: 'column', overflow: 'hidden' }}>
              {head(s.file_count > s.files.length ? `Largest ${s.files.length} of ${formatNum(s.file_count)} files` : 'Files', '', 'Size')}
              <div style={{ overflowY: 'auto', minHeight: 0, flex: '1 1 0' }}>
                {s.files.map(f => {
                  const path = absolute(f.path);
                  return (
                    <div key={f.node} title={`${path}\nAdded: ${dateText(f.added_unix)}\nModified: ${dateText(f.mtime_unix)}\n${catName(f.category)}${f.app ? ` · ${f.app}` : ''}`}
                      style={{ display: 'flex', alignItems: 'center', gap: 6, padding: '3px 6px', fontSize: 12, borderRadius: 6, background: told?.node === f.node ? TOLD : undefined }}>
                      <span style={{ width: 8, height: 8, borderRadius: 2, flexShrink: 0, background: hueColor(CAT_HUE[catOf(f)]) }} />
                      <button onClick={() => onFile({ ...f, snapshot: s.snapshot })} style={{ ...PLAIN, ...CUT, color: 'var(--tx)' }}>{f.name}</button>
                      <span style={{ ...CUT, fontSize: 10.5, color: 'var(--tx-dim)', flexShrink: 4 }}>{f.is_new ? ageText(f.added_unix) : `changed ${ageText(Math.max(f.mtime_unix, f.added_unix))}`}</span>
                      {f.recoverable && <Kind category={f.category} />}
                      <span style={{ flex: 1 }} />
                      {tell(f.node, f.name)}
                      <button onClick={() => onReveal(path)} aria-label={`Show ${f.name} in its folder`} style={SHOW}>Show</button>
                      <button onClick={() => onCopy(path)} aria-label={`Copy the path of ${f.name}`} style={{ ...PLAIN, color: 'var(--tx-dim)', fontSize: 11, whiteSpace: 'nowrap', flexShrink: 0 }}>Copy path</button>
                      {onTrash && <button onClick={() => onTrash({ ...f, snapshot: s.snapshot })} aria-label={`Move ${f.name} to the trash`} title="Move to the trash" style={{ ...PLAIN, color: 'var(--tx-dim)', fontSize: 11, whiteSpace: 'nowrap', flexShrink: 0 }}>Trash</button>}
                      <span style={{ ...MONO, width: 66, textAlign: 'right', color: 'var(--tx-hi)' }}
                        title={[f.grew === undefined ? '' : `Grew by ${size(f.grew)}; ${size(f.size)} now`,
                                f.beyond_end ? `${size(f.beyond_end)} of it is room beyond its end` : ''].filter(Boolean).join('\n') || undefined}>
                        {f.grew === undefined ? size(f.size) : `+${size(f.grew)}`}
                      </span>
                    </div>
                  );
                })}
                {s.files.length === 0 && <div style={{ fontSize: 12, color: 'var(--tx-dim)', padding: 6 }}>Nothing appeared or changed.</div>}
              </div>
            </section>
          </div>
          )}
          {!(known && bySize) && told && about?.of === told.node && (
            <section aria-label="About" style={{ ...CARD, flexShrink: 0 }}>
              {about.about ? <Told about={about.about} period={about.period} many={told.many} absolute={absolute} />
                : <div role="alert" style={{ color: 'var(--neg)', fontSize: 12.5 }}>What this is could not be worked out: {about.error}</div>}
            </section>
          )}
          <div style={{ fontSize: 11, color: 'var(--tx-dim)' }}>
            {known && shown === 'map' ? 'The area is how much a folder changed, not its size. Red grew, green shrank or went.'
              : known && bySize ? 'A file that was moved counts as gone and as new.'
              : `Who wrote a file is told by its place and kind; systems do not record it. ${known ? 'What was deleted is under “Grown and deleted”.' : 'What was deleted is not in this list.'}`}
          </div>
        </>
      )}
    </div>
  );
};

export default SpentView;
