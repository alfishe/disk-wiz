import React from 'react';
import { press, useListKeys } from './keys';
import { ROW_HEIGHT, useWindow } from './useWindow';

interface Seg { label: string; style: React.CSSProperties; onClick: () => void; }
interface Chip { text: string; style: React.CSSProperties; }
interface Col { label: string; arrow: string; style: React.CSSProperties; onClick: () => void; }

export interface FileRow {
  nodeId?: number;
  fullPath?: string;
  name: string; dotColor: string; sizeText: string; allocText: string;
  pctText: string; modified: string; added: string; path: string;
  onClick: () => void; onCtx: (e: React.MouseEvent) => void;
  onReveal?: () => void;
  showDup: boolean; dupMark: boolean; dupText: string; dupSizeText: string;
  dupColor: string; nameColor: string;
  tooltipText?: string;
  appLabel?: string;
}

interface Props {
  searchQuery: string; hasQuery: boolean;
  onQuery: (e: React.ChangeEvent<HTMLInputElement>) => void;
  clearQuery: () => void;
  maxSegs: Seg[];
  lensTag: string | null; hasLensTag: boolean; clearLens: () => void;
  showPresets: boolean; showChips: boolean; rowBLabel: string;
  presets: { label: string; style: React.CSSProperties; onClick: () => void }[];
  queryChips: Chip[]; searchAndText: string;
  searchCols: Col[];
  total: number;
  rowAt: (index: number) => FileRow | undefined;           // undefined while it is being fetched
  onVisible?: (first: number, last: number) => void;
  searchFoot: string; searchHeadText?: string;
  loading?: boolean;
  error?: string;
  dupSummaryShown: boolean; dupSummary: string;
  dupTagStyle: React.CSSProperties;
  selectedNodeId?: number;
  selectedPath?: string;
  scrollTo?: { index: number } | null;
}

const MONO: React.CSSProperties = { fontFamily: "'JetBrains Mono',monospace" };

const HEADER_HEIGHT = 30;

const FileView: React.FC<Props> = ({
  searchQuery, hasQuery, onQuery, clearQuery,
  maxSegs,
  lensTag, hasLensTag, clearLens, showPresets, showChips, rowBLabel,
  presets, queryChips, searchAndText, searchCols,
  total, rowAt, onVisible, searchFoot, loading, error,
  dupSummaryShown, dupSummary, dupTagStyle,
  selectedNodeId, selectedPath, scrollTo,
}) => {
  const { ref, onScroll, indexes, bring, height } = useWindow(total, onVisible, scrollTo, HEADER_HEIGHT);
  const { onKey, current } = useListKeys<FileRow>({
    total, rowAt, indexes, bring, height, idOf: f => f.nodeId ?? f.fullPath, selected: selectedNodeId ?? selectedPath, choose: f => f.onClick(),
  });
  const searchInputStyle: React.CSSProperties = {
    flex: 1, minWidth: 0, border: 'none', outline: 'none',
    background: 'transparent', color: 'var(--tx)',
    ...MONO, fontSize: 12.5,
  };

  return (
    <>
      {/* Search bar */}
      <div style={{ flexShrink: 0, display: 'flex', alignItems: 'center', gap: 8, padding: '9px 14px', borderBottom: '1px solid var(--bd)', background: 'var(--bg2)' }}>
        <div style={{ flex: 1, display: 'flex', alignItems: 'center', gap: 8, height: 32, padding: '0 11px', background: 'var(--bg1)', border: '1px solid var(--bd2)', borderRadius: 9 }}>
          <svg width="14" height="14" viewBox="0 0 14 14" fill="none" style={{ flexShrink: 0 }}>
            <circle cx="6" cy="6" r="4.4" stroke="var(--tx-dim)" strokeWidth="1.4" />
            <path d="M9.4 9.4L12.5 12.5" stroke="var(--tx-dim)" strokeWidth="1.4" strokeLinecap="round" />
          </svg>
          <input value={searchQuery} onChange={onQuery}
            placeholder="*.mp3|*.wav   >=100m   age<30   added<7   !cache   pathlen>180"
            spellCheck={false} autoComplete="off" style={searchInputStyle} />
          {hasQuery && <div {...press(clearQuery)} aria-label="Clear the search" style={{ cursor: 'pointer', color: 'var(--tx-dim)', fontSize: 15, lineHeight: 1, flexShrink: 0 }}>×</div>}
        </div>
        <div style={{ display: 'flex', gap: 3, padding: 3, background: 'var(--bg1)', border: '1px solid var(--bd2)', borderRadius: 9 }}>
          {maxSegs.map((s) => <div key={s.label} style={s.style} {...press(s.onClick)}>{s.label}</div>)}
        </div>
      </div>

      {/* Chips / presets row */}
      <div style={{ flexShrink: 0, display: 'flex', alignItems: 'center', gap: 8, padding: '6px 14px', borderBottom: '1px solid var(--bd)' }}>
        {hasLensTag && (
          <div {...press(clearLens)} style={{ display: 'flex', alignItems: 'center', gap: 6, flexShrink: 0, fontSize: 11, fontWeight: 600, color: '#fff', background: 'var(--ac)', borderRadius: 7, padding: '4px 9px', cursor: 'pointer' }}>
            <span style={{ fontSize: 9, textTransform: 'uppercase', letterSpacing: '0.04em', opacity: 0.8 }}>Category</span>
            <span style={{ whiteSpace: 'nowrap' }}>{lensTag}</span>
            <span style={{ fontSize: 13, lineHeight: 1, opacity: 0.85 }}>×</span>
          </div>
        )}
        <span style={{ fontSize: 10, color: 'var(--tx-lo)', textTransform: 'uppercase', letterSpacing: '0.03em', flexShrink: 0 }}>{rowBLabel}</span>
        {showPresets && (
          <div style={{ display: 'flex', gap: 6, flexWrap: 'wrap' }}>
            {presets.map((p) => <div key={p.label} {...press(p.onClick)} style={p.style}>{p.label}</div>)}
          </div>
        )}
        {showChips && (
          <div style={{ display: 'flex', gap: 7, alignItems: 'center', overflow: 'hidden' }}>
            {queryChips.map((c) => <span key={c.text} style={c.style}>{c.text}</span>)}
          </div>
        )}
        <div style={{ flex: 1 }} />
        {searchAndText && <span style={{ ...MONO, fontSize: 10.5, color: 'var(--tx-dim)', flexShrink: 0, whiteSpace: 'nowrap' }}>{searchAndText}</span>}
      </div>

      <div ref={ref} onScroll={onScroll} role="grid" aria-label="Files" aria-rowcount={total} tabIndex={0} onKeyDown={onKey}
        onContextMenu={e => { if (e.target === e.currentTarget) rowAt(current())?.onCtx(e); }} style={{ flex: 1, minHeight: 0, overflowY: 'auto', display: 'flex', flexDirection: 'column' }}>
        {/* Column headers */}
        <div style={{ position: 'sticky', top: 0, zIndex: 10, flexShrink: 0, display: 'flex', alignItems: 'center', gap: 12, height: HEADER_HEIGHT, boxSizing: 'border-box', padding: '0 16px', borderBottom: '1px solid var(--bd)', background: 'var(--bg2)' }}>
          {searchCols.map((c) => <div key={c.label} style={c.style} {...press(c.onClick)}>{c.label}{c.arrow}</div>)}
        </div>

        {/* File list */}
        <div style={{ position: 'relative', flexShrink: 0, height: total ? total * ROW_HEIGHT : undefined }}>
          {loading && !total ? (
            <div style={{ display: 'flex', flexDirection: 'column', alignItems: 'center', justifyContent: 'center', padding: '60px 16px', gap: 14 }}>
              <div style={{
                width: 28, height: 28, border: '3px solid var(--bd2)',
                borderTopColor: 'var(--ac)', borderRadius: '50%',
                animation: 'fileview-spin 0.8s linear infinite',
              }} />
              <span style={{ fontSize: 12.5, color: 'var(--tx-dim)', fontWeight: 500 }}>Loading…</span>
              <style>{`@keyframes fileview-spin { to { transform: rotate(360deg) } }`}</style>
            </div>
          ) : error ? (
            <div role="alert" style={{ padding: '40px 16px', textAlign: 'center', color: 'var(--neg)', fontSize: 12 }}>
              The search failed: {error}
            </div>
          ) : !total ? (
            <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'center', padding: '40px 16px', color: 'var(--tx-dim)', fontSize: 12 }}>
              No files match this filter
            </div>
          ) : (
            indexes.map(i => {
              const f = rowAt(i);
              if (!f) return null;
              const isSelected = (selectedNodeId !== undefined && f.nodeId === selectedNodeId) ||
                                 (selectedPath !== undefined && f.fullPath === selectedPath);
              return (
                <div key={i} role="row" aria-selected={isSelected}
                  style={{
                    position: 'absolute', top: i * ROW_HEIGHT, left: 0, right: 0, height: ROW_HEIGHT, boxSizing: 'border-box',
                    display: 'flex', alignItems: 'center', gap: 12, padding: '0 16px',
                    borderBottom: '1px solid var(--bdsoft)', cursor: 'pointer',
                    background: isSelected ? 'rgba(var(--ac-rgb),0.07)' : 'transparent'
                  }}
                  onClick={f.onClick} onContextMenu={f.onCtx} title={f.tooltipText}
                >
                  <div style={{ flex: 1.3, minWidth: 180, display: 'flex', alignItems: 'center', gap: 9 }}>
                    <div style={{ width: 9, height: 9, borderRadius: 2, flexShrink: 0, background: f.dotColor }} />
                    {f.dupMark && <span style={dupTagStyle}>+</span>}
                    <span style={{ fontSize: 12.5, fontWeight: 600, color: isSelected ? 'var(--ac)' : f.nameColor, whiteSpace: 'nowrap', overflow: 'hidden', textOverflow: 'ellipsis' }}>{f.name}</span>
                  </div>
              <div style={{ width: 84, flexShrink: 0, textAlign: 'right', ...MONO, fontSize: 12.5, fontWeight: 600, color: 'var(--tx-hi)' }}>{f.sizeText}</div>
              <div style={{ width: 84, flexShrink: 0, textAlign: 'right', ...MONO, fontSize: 12, color: 'var(--tx-num)' }}>{f.allocText}</div>
              <div style={{ width: 58, flexShrink: 0, textAlign: 'right', ...MONO, fontSize: 11, color: 'var(--tx-mid)' }}>{f.pctText}</div>
              <div style={{ width: 120, flexShrink: 0, ...MONO, fontSize: 11.5, color: 'var(--tx-mid)', whiteSpace: 'nowrap', overflow: 'hidden', textOverflow: 'ellipsis' }}>{f.modified}</div>
              <div style={{ width: 120, flexShrink: 0, ...MONO, fontSize: 11.5, color: 'var(--tx-mid)', whiteSpace: 'nowrap', overflow: 'hidden', textOverflow: 'ellipsis' }}>{f.added}</div>
              {f.showDup && <>
                <div style={{ width: 50, flexShrink: 0, textAlign: 'right', ...MONO, fontSize: 11.5, fontWeight: 600, color: f.dupColor }}>{f.dupText}</div>
                <div style={{ width: 78, flexShrink: 0, textAlign: 'right', ...MONO, fontSize: 11.5, color: f.dupColor }}>{f.dupSizeText}</div>
              </>}
              <div style={{ width: 40, flexShrink: 0, display: 'flex', alignItems: 'center', justifyContent: 'center' }}>
                {f.onReveal && (
                  <button
                    onClick={(e) => { e.stopPropagation(); f.onReveal?.(); }}
                    tabIndex={-1} title={`${navigator.userAgent.includes('Windows') ? 'Show in Explorer' : 'Reveal in Finder'}\nParent: ${f.path}`}
                    style={{
                      background: 'none', border: 'none', padding: '4px', cursor: 'pointer',
                      display: 'flex', alignItems: 'center', justifyContent: 'center', borderRadius: 4,
                      color: 'var(--tx-dim)',
                    }}
                    onMouseEnter={(e) => { e.currentTarget.style.color = 'var(--tx)'; e.currentTarget.style.background = 'var(--bg0)'; }}
                    onMouseLeave={(e) => { e.currentTarget.style.color = 'var(--tx-dim)'; e.currentTarget.style.background = 'none'; }}
                  >
                    <svg width="15" height="15" viewBox="0 0 16 16" fill="none">
                      <path d="M1.75 3C1.75 2.31 2.31 1.75 3 1.75H6.25C6.58 1.75 6.9 1.88 7.13 2.11L8.89 3.87C9.12 4.1 9.44 4.25 9.77 4.25H13C13.69 4.25 14.25 4.81 14.25 5.5V13C14.25 13.69 13.69 14.25 13 14.25H3C2.31 14.25 1.75 13.69 1.75 13V3Z" stroke="currentColor" strokeWidth="1.3" strokeLinejoin="round" />
                      <path d="M5.5 8.75L8 11.25L10.5 8.75" stroke="currentColor" strokeWidth="1.3" strokeLinecap="round" strokeLinejoin="round" />
                      <path d="M8 5.5V11.25" stroke="currentColor" strokeWidth="1.3" strokeLinecap="round" />
                    </svg>
                  </button>
                )}
              </div>
            </div>
            );
          })
        )}
        </div>
      </div>

      {/* Footer */}
      <div style={{ flexShrink: 0, padding: '6px 16px', borderTop: '1px solid var(--bd)', display: 'flex', alignItems: 'center', gap: 12 }}>
        <span style={{ ...MONO, fontSize: 10.5, color: 'var(--tx-dim)' }}>{searchFoot}</span>
        {dupSummaryShown && <span style={{ ...MONO, fontSize: 10.5, color: 'var(--warn)' }}>{dupSummary}</span>}
      </div>
    </>
  );
};

export default FileView;
