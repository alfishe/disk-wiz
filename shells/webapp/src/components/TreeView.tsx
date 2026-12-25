import React from 'react';
import { SORT, type TreeGridRow, type TreeSort } from '../types';
import { press, useListKeys } from './keys';
import { ROW_HEIGHT, useWindow } from './useWindow';

interface Props {
  total: number;
  rowAt: (index: number) => TreeGridRow | undefined;       // undefined while it is being fetched
  onVisible?: (first: number, last: number) => void;
  scrollTo?: { index: number } | null;                     // a new object: bring this row into view
  selected?: string;                                       // the path of the row that is selected
  sort: TreeSort;
  onSort: (sort: TreeSort) => void;
}

const COL_HDR: React.CSSProperties = {
  fontSize: 10.5, fontWeight: 700, letterSpacing: '0.03em',
  textTransform: 'uppercase', color: 'var(--tx-lo)',
};

const MONO: React.CSSProperties = { fontFamily: "'JetBrains Mono',monospace" };

const COLUMNS: { label: string; key?: number; style: React.CSSProperties }[] = [
  { label: 'Folder',      key: SORT.name,     style: { flex: 1, minWidth: 240 } },
  { label: '% of parent', key: SORT.size,     style: { width: 96, flexShrink: 0 } },
  { label: 'Size',        key: SORT.size,     style: { width: 90, flexShrink: 0, textAlign: 'right' } },
  { label: 'On disk',     key: SORT.onDisk,   style: { width: 90, flexShrink: 0, textAlign: 'right' } },
  { label: 'Files',       key: SORT.files,    style: { width: 85, flexShrink: 0, textAlign: 'right' } },
  { label: 'Folders',     key: SORT.folders,  style: { width: 85, flexShrink: 0, textAlign: 'right' } },
  { label: 'Modified',    key: SORT.modified, style: { width: 120, flexShrink: 0 } },
  { label: 'Added',       key: SORT.added,    style: { width: 120, flexShrink: 0 } },
];

const HEADER_HEIGHT = 32;
// All columns at their smallest, the gaps and the padding: a narrower window scrolls sideways, the header with the rows.
const MIN_WIDTH = 240 + 96 + 2 * 90 + 2 * 85 + 2 * 120 + 7 * 10 + 2 * 16;

const TreeView: React.FC<Props> = ({ total, rowAt, onVisible, scrollTo, selected, sort, onSort }) => {
  const { ref, onScroll, indexes, bring, height } = useWindow(total, onVisible, scrollTo, HEADER_HEIGHT);
  const { onKey, go, current } = useListKeys<TreeGridRow>({ total, rowAt, indexes, bring, height, idOf: n => n.path, selected, choose: n => n.onRowClick() });

  const onKeyDown = (e: React.KeyboardEvent) => {
    if (onKey(e) || e.target !== e.currentTarget || e.metaKey || e.ctrlKey || e.altKey) return;
    const at = current(), n = rowAt(at);
    if (!n || (e.key !== 'ArrowRight' && e.key !== 'ArrowLeft')) return;
    e.preventDefault();
    const open = n.hasChildren && n.expanded;
    if (e.key === 'ArrowRight') {
      if (open) go(at + 1);
      else if (n.hasChildren) n.onToggle(e);
    } else if (open) n.onToggle(e);
    else {
      let up = at - 1;
      while (up > 0 && (rowAt(up)?.depth ?? 0) >= n.depth) --up;     // ends at rows that are not here: their folder is above
      if (up >= 0) go(up);
    }
  };

  return (
    <div ref={ref} onScroll={onScroll} role="treegrid" aria-label="Folders" aria-rowcount={total} tabIndex={0} onKeyDown={onKeyDown}
      onContextMenu={e => { if (e.target === e.currentTarget) rowAt(current())?.onCtx(e); }} style={{ flex: 1, minHeight: 0, overflow: 'auto' }}>
      {/* Column header */}
      <div style={{
        position: 'sticky', top: 0, height: HEADER_HEIGHT, minWidth: MIN_WIDTH, boxSizing: 'border-box',
        display: 'flex', alignItems: 'center', gap: 10, padding: '0 16px', borderBottom: '1px solid var(--bd)',
        background: 'var(--bg2)', zIndex: 10
      }}>
        {COLUMNS.map(c => {
          const active = c.key === sort.key && c.label !== '% of parent';   // that one sorts as Size
          return (
            <div
              key={c.label}
              aria-sort={active ? (sort.ascending ? 'ascending' : 'descending') : undefined}
              style={{ ...COL_HDR, ...c.style, whiteSpace: 'nowrap', cursor: c.key === undefined ? 'default' : 'pointer', ...(active ? { color: 'var(--tx-hi)' } : {}) }}
              // A second click turns the order round; names start at A, everything else at the largest.
              {...(c.key === undefined ? {} : press(() => onSort({
                key: c.key!, ascending: c.key === sort.key ? !sort.ascending : c.key === SORT.name,
              })))}
              role="columnheader"
            >
              {c.label}{active ? (sort.ascending ? ' ▲' : ' ▼') : ''}
            </div>
          );
        })}
      </div>

        <div style={{ height: total * ROW_HEIGHT, minWidth: MIN_WIDTH, position: 'relative' }}>
          {indexes.map(index => {
            const n = rowAt(index);
            if (!n) return null;
            // Override rowStyle for virtualization
            const vStyle: React.CSSProperties = {
              ...n.rowStyle,
              position: 'absolute',
              top: index * ROW_HEIGHT,
              left: 0,
              right: 0,
              height: ROW_HEIGHT,
              boxSizing: 'border-box'
            };

            return (
              <div
                key={n.path}
                role="row" aria-selected={n.path === selected} aria-level={n.depth + 1} aria-expanded={n.hasChildren ? n.expanded : undefined}
                style={vStyle}
                onClick={n.onRowClick}
                onContextMenu={n.onCtx}
                title={n.tooltipText}
              >
                {/* Name column */}
                <div style={{ flex: 1, minWidth: 240, display: 'flex', alignItems: 'center', gap: 2 }}>
                  <div style={n.indentStyle} />
                  {/* Caret */}
                  <div onClick={n.onToggle} style={n.caretBox}>
                    {n.hasChildren && (
                      <svg width="9" height="9" viewBox="0 0 9 9" fill="none" style={n.caretStyle}>
                        <path d="M2.5 1.5L6 4.5L2.5 7.5" stroke="currentColor" strokeWidth="1.4" strokeLinecap="round" strokeLinejoin="round" />
                      </svg>
                    )}
                  </div>
                  <div style={n.dotStyle} />
                  <span style={n.nameStyle}>{n.name}</span>
                  {n.unreadable && <span style={{ fontSize: 10.5, color: 'var(--warn)', flexShrink: 0, marginLeft: 6 }}>no access</span>}
                  {n.shared && <span style={{ fontSize: 10.5, color: 'var(--tx-mid)', flexShrink: 0, marginLeft: 6 }}>shared</span>}
                </div>

                {/* % bar */}
                <div style={{ width: 96, flexShrink: 0, display: 'flex', alignItems: 'center', gap: 7 }}>
                  <div style={{ flex: 1, height: 6, borderRadius: 3, background: 'var(--track)', overflow: 'hidden' }}>
                    <div style={n.pctBarStyle} />
                  </div>
                  <span style={{ ...MONO, fontSize: 10, color: 'var(--tx-dim)', width: 30, textAlign: 'right' }}>{n.pctText}</span>
                </div>

                <div style={{ width: 90, flexShrink: 0, textAlign: 'right', ...MONO, fontSize: 12.5, fontWeight: 600, color: 'var(--tx-hi)' }}>{n.sizeText}</div>
                <div style={{ width: 90, flexShrink: 0, textAlign: 'right', ...MONO, fontSize: 12, color: 'var(--tx-num)' }}>{n.allocText}</div>
                <div style={{ width: 85, flexShrink: 0, textAlign: 'right', ...MONO, fontSize: 11.5, color: 'var(--tx-mid)' }}>{n.filesText}</div>
                <div style={{ width: 85, flexShrink: 0, textAlign: 'right', ...MONO, fontSize: 11.5, color: 'var(--tx-mid)' }}>{n.foldersText}</div>
                <div style={{ width: 120, flexShrink: 0, ...MONO, fontSize: 11, color: 'var(--tx-mid)', whiteSpace: 'nowrap', overflow: 'hidden', textOverflow: 'ellipsis' }}>{n.modified}</div>
                <div style={{ width: 120, flexShrink: 0, ...MONO, fontSize: 11, color: 'var(--tx-mid)', whiteSpace: 'nowrap', overflow: 'hidden', textOverflow: 'ellipsis' }}>{n.added}</div>
              </div>
            );
          })}
        </div>
    </div>
  );
};

export default TreeView;

