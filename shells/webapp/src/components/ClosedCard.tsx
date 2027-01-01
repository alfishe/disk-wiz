import React from 'react';
import type { Closed } from '../types';
import { press } from './keys';

const capital = (s: string) => s.charAt(0).toUpperCase() + s.slice(1);

/** The folders that could not be read, by what would open them. */
const ClosedCard: React.FC<{ closed: Closed; onFolder: (node: number, snapshot: number) => void }> = ({ closed, onFolder }) => (
  <section aria-label="Folders that could not be read" style={{
    gridColumn: '1 / -1', background: 'var(--bg2)', border: '1px solid var(--bd)', borderRadius: 12,
    padding: '12px 13px', display: 'flex', flexDirection: 'column', gap: 9, minWidth: 0,
  }}>
    <div style={{ display: 'flex', alignItems: 'baseline', gap: 8 }}>
      <span style={{ flex: 1, fontSize: 12.5, fontWeight: 700, color: 'var(--tx-hi)' }}>Folders that could not be read</span>
      <span style={{ fontFamily: "'JetBrains Mono',monospace", fontSize: 12, fontWeight: 600, color: 'var(--tx-num)' }}>{closed.count.toLocaleString('en-US')}</span>
    </div>
    <div style={{ fontSize: 10.5, color: 'var(--tx-dim)' }}>What is in them is counted nowhere</div>
    {closed.reasons.map(r => {
      const folders = closed.folders.filter(f => f.reason === r.id);
      return (
        <div key={r.id} role="group" aria-label={r.text} style={{ minWidth: 0 }}>
          <div style={{ fontSize: 12, color: 'var(--tx)', padding: '3px 6px' }}>
            <b>{r.count.toLocaleString('en-US')}</b> {'\u00b7'} {capital(r.text)}
          </div>
          <div style={{ maxHeight: 190, overflowY: 'auto' }}>
            {folders.map(f => (
              <div key={f.node} {...press(() => onFolder(f.node, closed.snapshot))} title={f.path} style={{
                padding: '4px 6px 4px 18px', borderRadius: 7, cursor: 'pointer', fontSize: 12, color: 'var(--tx-hi)',
                whiteSpace: 'nowrap', overflow: 'hidden', textOverflow: 'ellipsis',
              }}>{f.path}</div>
            ))}
            {folders.length < r.count && (
              <div style={{ padding: '4px 6px 4px 18px', fontSize: 11, color: 'var(--tx-dim)' }}>and {(r.count - folders.length).toLocaleString('en-US')} more</div>
            )}
          </div>
        </div>
      );
    })}
  </section>
);

export default ClosedCard;
