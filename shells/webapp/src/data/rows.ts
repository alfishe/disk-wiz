// A long list of which only the pages near the visible part are fetched.
import { useCallback, useLayoutEffect, useRef, useState } from 'react';

export const PAGE = 100;

interface Loaded { total: number; pages: Record<number, any[]> }
const NOTHING: Loaded = { total: 0, pages: {} };

export function useRows(fetchRows: (first: number, count: number) => Promise<any[]>, onError: (e: unknown) => void) {
  const [loaded, setLoaded] = useState<Loaded>(NOTHING);
  const now = useRef(loaded);
  const list = useRef(0);                        // which list the pages belong to
  const visible = useRef({ first: 0, last: 0 });
  const asked = useRef(new Set<number>());       // of this list
  const fetcher = useRef(fetchRows);
  const failed = useRef(onError);
  useLayoutEffect(() => { fetcher.current = fetchRows; failed.current = onError; });

  const put = (next: Loaded) => { now.current = next; setLoaded(next); };
  const page = async (p: number, total: number): Promise<any[]> =>
    fetcher.current(p * PAGE, Math.min(PAGE, total - p * PAGE));
  const pagesOf = (first: number, last: number) => {
    const out: number[] = [];
    for (let p = Math.floor(first / PAGE); p <= Math.floor(last / PAGE); ++p) out.push(p);
    return out;
  };

  /** These rows are on screen. */
  const show = useCallback((first: number, last: number) => {
    visible.current = { first, last };
    const { total } = now.current;
    if (total === 0) return;
    const mine = list.current;
    for (const p of pagesOf(Math.min(first, total - 1), Math.min(last, total - 1))) {
      if (now.current.pages[p] || asked.current.has(p)) continue;
      asked.current.add(p);
      page(p, total).then(rows => {
        if (mine === list.current) put({ total, pages: { ...now.current.pages, [p]: rows } });
      }, e => {
        if (mine !== list.current) return;
        asked.current.delete(p);
        failed.current(e);
      });
    }
  }, []);

  /** The list has changed and has `total` rows now. What was shown stays until the new rows are here. */
  const reload = useCallback(async (total: number, fromTop = false) => {
    const mine = ++list.current;
    asked.current = new Set();
    if (fromTop) visible.current = { first: 0, last: visible.current.last - visible.current.first };
    if (total === 0) { put(NOTHING); return; }
    const last = Math.min(visible.current.last, total - 1);
    const first = Math.min(visible.current.first, last);
    const wanted = pagesOf(first, last);
    wanted.forEach(p => asked.current.add(p));
    const rows = await Promise.all(wanted.map(p => page(p, total)));
    if (mine !== list.current) return;
    put({ total, pages: Object.fromEntries(wanted.map((p, i) => [p, rows[i]])) });
    show(visible.current.first, visible.current.last);     // scrolled in the meantime
  }, [show]);

  const clear = useCallback(() => { ++list.current; asked.current = new Set(); visible.current = { first: 0, last: 0 }; put(NOTHING); }, []);
  const at = (i: number) => loaded.pages[Math.floor(i / PAGE)]?.[i % PAGE];
  return { total: loaded.total, at, show, reload, clear };
}
