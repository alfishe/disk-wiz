import { useCallback, useEffect, useEffectEvent, useLayoutEffect, useRef, useState } from 'react';

export const ROW_HEIGHT = 32;
const MARGIN = 5;      // rows above and below what is visible

/** Which rows of a scrolled list are on screen. `scrollTo` changes when a row has to come into view.
 *  `header`: so much of the top of the box is covered by a header that stays there. */
export function useWindow(total: number, onVisible?: (first: number, last: number) => void, scrollTo?: { index: number } | null, header = 0) {
  const ref = useRef<HTMLDivElement | null>(null);
  const [scrollTop, setScrollTop] = useState(0);
  const [height, setHeight] = useState(800);

  useLayoutEffect(() => {
    if (!ref.current) return;
    const observer = new ResizeObserver(entries => { if (entries[0]) setHeight(entries[0].contentRect.height - header); });
    observer.observe(ref.current);
    return () => observer.disconnect();
  }, [header]);

  const bringIntoView = useEffectEvent(() => {
    const el = ref.current;
    if (!scrollTo || !el) return;
    const top = scrollTo.index * ROW_HEIGHT;
    if (top >= el.scrollTop && top + ROW_HEIGHT <= el.scrollTop + height) return;
    el.scrollTop = Math.max(0, top - height / 2);
    setScrollTop(el.scrollTop);
  });
  useEffect(() => { bringIntoView(); }, [scrollTo]);

  /** Scrolls no more than it takes to have this row on screen. */
  const bring = useCallback((index: number) => {
    const el = ref.current;
    if (!el) return;
    const top = index * ROW_HEIGHT;
    if (top < el.scrollTop) el.scrollTop = top;
    else if (top + ROW_HEIGHT > el.scrollTop + height) el.scrollTop = top + ROW_HEIGHT - height;
    setScrollTop(el.scrollTop);
  }, [height]);

  const first = Math.max(0, Math.min(Math.floor(scrollTop / ROW_HEIGHT), total - 1) - MARGIN);
  const last = Math.floor((scrollTop + height) / ROW_HEIGHT) + MARGIN;
  useEffect(() => { onVisible?.(first, last); }, [first, last, total, onVisible]);

  const onScroll = useCallback((e: React.UIEvent<HTMLDivElement>) => setScrollTop(e.currentTarget.scrollTop), []);
  const indexes: number[] = [];
  for (let i = first; i <= Math.min(last, total - 1); ++i) indexes.push(i);
  return { ref, onScroll, indexes, bring, height };
}
