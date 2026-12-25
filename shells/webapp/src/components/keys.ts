// Use without a mouse: what can be clicked can be pressed, lists follow the arrow keys, menus and dialogs hold the focus.
import { useCallback, useEffect, useLayoutEffect, useRef, useState } from 'react';
import { ROW_HEIGHT } from './useWindow';

/** For an element that is drawn as a button but is none. Without a handler: one that cannot be used now. */
export const press = (onClick?: (e: React.MouseEvent<any>) => void) => onClick === undefined ? { role: 'button', 'aria-disabled': true } : ({
  role: 'button', tabIndex: 0, onClick,
  onKeyDown: (e: React.KeyboardEvent<any>) => {
    if (e.key !== 'Enter' && e.key !== ' ') return;
    e.preventDefault();
    e.currentTarget.click();
  },
});

/** A menu or a dialog: it takes the focus, keeps it, and gives it back at the end. Arrow keys go through it. */
export function useFocusInside() {
  const ref = useRef<HTMLDivElement | null>(null);
  useEffect(() => {
    const before = document.activeElement;
    const box = ref.current!;
    const all = () => [...box.querySelectorAll<HTMLElement>('button:not(:disabled), [tabindex="0"]')];
    if (!box.contains(before)) all()[0]?.focus({ preventScroll: true });
    const onKey = (e: KeyboardEvent) => {
      const step = e.key === 'ArrowDown' || (e.key === 'Tab' && !e.shiftKey) ? 1 : e.key === 'ArrowUp' || (e.key === 'Tab' && e.shiftKey) ? -1 : 0;
      const items = all();
      if (!step || !items.length) return;
      e.preventDefault();
      const at = items.indexOf(document.activeElement as HTMLElement);
      items[at < 0 ? 0 : (at + step + items.length) % items.length].focus();
    };
    box.addEventListener('keydown', onKey);
    return () => {
      box.removeEventListener('keydown', onKey);
      if (before instanceof HTMLElement && before.isConnected) before.focus({ preventScroll: true });
    };
  }, []);
  return ref;
}

interface List<Row> {
  total: number;
  rowAt: (index: number) => Row | undefined;
  idOf: (row: Row) => unknown;
  selected: unknown;                     // the id of what is selected
  choose: (row: Row) => void;
  indexes: number[];                     // of the rows that are drawn
  bring: (index: number) => void;        // into view
  height: number;
}

/** The arrow keys in a long list. The row that is wanted may have to be fetched first. */
export function useListKeys<Row>({ total, rowAt, idOf, selected, choose, indexes, bring, height }: List<Row>) {
  const [wanted, setWanted] = useState<number | null>(null);
  const cursor = useRef<{ index: number; id: unknown } | null>(null);

  // Chosen elsewhere. In the step that shows the choice, not later with the other effects: a key may come in between,
  // and it would go on from where the keys were before.
  useLayoutEffect(() => { if (cursor.current?.id !== selected) cursor.current = null; }, [selected]);
  useEffect(() => {
    const row = wanted === null ? undefined : rowAt(wanted);
    if (!row) return;
    cursor.current = { index: wanted!, id: idOf(row) };
    setWanted(null);
    choose(row);
  }, [wanted, rowAt, idOf, choose]);

  const go = useCallback((index: number) => {
    const to = Math.max(0, Math.min(index, total - 1));
    if (total === 0) return;
    bring(to);
    setWanted(to);
  }, [bring, total]);

  /** Where the keys start from; -1: nowhere yet. */
  const current = () => {
    if (wanted !== null) return wanted;
    const c = cursor.current, there = c && rowAt(c.index);
    if (c && there && idOf(there) === c.id) return c.index;
    return indexes.find(i => { const row = rowAt(i); return row !== undefined && idOf(row) === selected; }) ?? -1;
  };

  /** True if the key was one of these. */
  const onKey = (e: React.KeyboardEvent) => {
    if (e.target !== e.currentTarget || e.metaKey || e.ctrlKey || e.altKey) return false;
    const page = Math.max(1, Math.floor(height / ROW_HEIGHT) - 1);
    const steps: Record<string, number> = { ArrowDown: 1, ArrowUp: -1, PageDown: page, PageUp: -page, Home: -Infinity, End: Infinity };
    const step = steps[e.key];
    if (step === undefined) return false;
    e.preventDefault();
    const from = current();
    go(from < 0 && Math.abs(step) === 1 ? indexes.find(i => rowAt(i)) ?? 0 : Math.max(from, 0) + step);
    return true;
  };
  return { onKey, go, current };
}
