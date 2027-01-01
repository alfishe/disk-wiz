import React from 'react';
import { press } from './keys';
import ClosedCard from './ClosedCard';
import type { Closed, InsightPanel } from '../types';

interface Props {
  panels: InsightPanel[];
  insightsSub: string;
  closed?: Closed;
  onFolder?: (node: number, snapshot: number) => void;
  onCtx?: (e: React.MouseEvent, label: string, cardTitle: string, query?: string) => void;
}

const InsightsView: React.FC<Props> = ({ panels, closed, onFolder, onCtx }) => {
  const [hovered, setHovered] = React.useState<string | null>(null);

  return (
    <div style={{
      flex: 1, overflowY: 'auto', padding: 12,
      display: 'grid', gridTemplateColumns: '1fr 1fr', gap: 12, alignContent: 'start',
    }}>
      {panels.map((p) => (
        <div key={p.title} style={{
          background: 'var(--bg2)', border: '1px solid var(--bd)', borderRadius: 12,
          padding: '12px 13px', display: 'flex', flexDirection: 'column', gap: 9, minWidth: 0,
        }}>
          {/* Panel header */}
          <div style={{ display: 'flex', alignItems: 'baseline', gap: 8 }}>
            <span style={{ fontSize: 12.5, fontWeight: 700, color: 'var(--tx-hi)', whiteSpace: 'nowrap', overflow: 'hidden', textOverflow: 'ellipsis' }}>
              {p.title}
            </span>
            <div style={{ flex: 1 }} />
            <span style={{ fontFamily: "'JetBrains Mono',monospace", fontSize: 12, fontWeight: 600, color: 'var(--tx-num)', flexShrink: 0 }}>
              {p.totalText}
            </span>
          </div>

          <div style={{ fontSize: 10.5, color: 'var(--tx-dim)', whiteSpace: 'nowrap', overflow: 'hidden', textOverflow: 'ellipsis' }}>
            {p.sub}
          </div>

          {/* Stacked bar */}
          <div style={{ display: 'flex', height: 8, borderRadius: 5, overflow: 'hidden', background: 'var(--track)' }}>
            {p.stacked.map((b, i) => <div key={i} style={b.style} />)}
          </div>

          {/* Rows */}
          <div style={{ display: 'flex', flexDirection: 'column' }}>
            {p.rows.map((r) => {
              const rowKey = `${p.title}:${r.label}`;
              const isHov = hovered === rowKey;
              return (
                <div
                  key={r.label}
                  style={{
                    display: 'flex', alignItems: 'center', gap: 9, padding: '5px 6px',
                    borderRadius: 7, cursor: 'pointer',
                    background: isHov ? 'rgba(125,130,150,0.09)' : 'transparent',
                  }}
                  onMouseEnter={() => setHovered(rowKey)}
                  onMouseLeave={() => setHovered(null)}
                  {...press(r.onClick)}
                  onContextMenu={(e) => {
                    if (onCtx) {
                      e.preventDefault();
                      onCtx(e, r.label, p.title, r.query);
                    }
                  }}
                >
                  <div style={{ width: 9, height: 9, borderRadius: 2, flexShrink: 0, background: r.dotColor }} />
                  <span style={{ flex: 1, minWidth: 0, fontSize: 12, fontWeight: 600, color: 'var(--tx)', whiteSpace: 'nowrap', overflow: 'hidden', textOverflow: 'ellipsis' }}>
                    {r.label}
                  </span>
                  <div style={{ width: 62, flexShrink: 0, height: 6, borderRadius: 3, background: 'var(--track)', overflow: 'hidden' }}>
                    <div style={r.barStyle} />
                  </div>
                  <span style={{ width: 66, flexShrink: 0, textAlign: 'right', fontFamily: "'JetBrains Mono',monospace", fontSize: 12, fontWeight: 600, color: 'var(--tx-hi)' }}>
                    {r.sizeText}
                  </span>
                  <span style={{ width: 42, flexShrink: 0, textAlign: 'right', fontFamily: "'JetBrains Mono',monospace", fontSize: 10.5, color: 'var(--tx-dim)' }}>
                    {r.pctText}
                  </span>
                  <span style={{ width: 68, flexShrink: 0, textAlign: 'right', fontFamily: "'JetBrains Mono',monospace", fontSize: 10.5, color: 'var(--tx-lo)' }}>
                    {r.countText}
                  </span>
                </div>
              );
            })}
          </div>
        </div>
      ))}
      {closed && closed.count > 0 && onFolder && <ClosedCard closed={closed} onFolder={onFolder} />}
    </div>
  );
};

export default InsightsView;
