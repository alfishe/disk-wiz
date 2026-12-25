import React from 'react';
import { press } from './keys';

export interface SimpleRow {
  name: string;
  path: string;
  sizeText: string;
  pctText: string;
  dotColor: string;
  pctBarStyle: React.CSSProperties;
  onClick: () => void;
}

interface Props {
  rows: SimpleRow[];
  /** Said in place of the list while there is none. */
  empty?: string;
  volumeName: string;
  usedText: string;
  capText: string;
  capUsedStyle: React.CSSProperties;
}

const SimpleView: React.FC<Props> = ({ rows, empty, volumeName, usedText, capText, capUsedStyle }) => {
  const [hovered, setHovered] = React.useState<string | null>(null);

  return (
    <div style={{
      flex: 1, display: 'flex', flexDirection: 'column', gap: 16,
      padding: '24px 32px', overflowY: 'auto', minHeight: 0,
    }}>
      {/* Volume overview */}
      <div style={{
        background: 'var(--bg1)', border: '1px solid var(--bd)', borderRadius: 14,
        padding: '18px 20px', display: 'flex', flexDirection: 'column', gap: 10,
      }}>
        <div style={{ display: 'flex', alignItems: 'center', gap: 12, marginBottom: 4 }}>
          <svg width="22" height="22" viewBox="0 0 16 16" fill="none">
            <rect x="1.5" y="3.5" width="13" height="9" rx="1.6" stroke="var(--tx-mid)" strokeWidth="1.3" />
            <circle cx="11.5" cy="8" r="1.1" fill="var(--ac)" />
          </svg>
          <span style={{ fontSize: 15, fontWeight: 700, color: 'var(--tx-hi)' }}>{volumeName}</span>
          <div style={{ flex: 1 }} />
          <span style={{ fontFamily: "'JetBrains Mono',monospace", fontSize: 12, color: 'var(--tx-num)' }}>{usedText} / {capText}</span>
        </div>
        <div style={{ height: 10, background: 'var(--track)', borderRadius: 6, overflow: 'hidden' }}>
          <div style={capUsedStyle} />
        </div>
      </div>

      {/* Top folders */}
      <div style={{
        background: 'var(--bg1)', border: '1px solid var(--bd)', borderRadius: 14,
        padding: '16px 20px', display: 'flex', flexDirection: 'column', gap: 2,
      }}>
        <div style={{ fontSize: 12, fontWeight: 700, color: 'var(--tx-mid)', textTransform: 'uppercase', letterSpacing: '0.04em', marginBottom: 8 }}>
          Largest folders and files
        </div>
        {empty && <div style={{ fontSize: 12.5, color: 'var(--tx-dim)', padding: '6px 10px' }}>{empty}</div>}
        {rows.map((r) => (
          <div
            key={r.path}
            {...press(r.onClick)}
            onMouseEnter={() => setHovered(r.path)}
            onMouseLeave={() => setHovered(null)}
            style={{
              display: 'flex', alignItems: 'center', gap: 12, padding: '8px 10px',
              borderRadius: 9, cursor: 'pointer',
              background: hovered === r.path ? 'rgba(125,130,150,0.09)' : 'transparent',
            }}
          >
            <div style={{ width: 10, height: 10, borderRadius: 3, flexShrink: 0, background: r.dotColor }} />
            <div style={{ flex: 1, minWidth: 0 }}>
              <div style={{ fontSize: 13, fontWeight: 600, color: 'var(--tx)', overflow: 'hidden', textOverflow: 'ellipsis', whiteSpace: 'nowrap' }}>{r.name}</div>
              <div style={{ height: 5, background: 'var(--track)', borderRadius: 3, marginTop: 5, overflow: 'hidden' }}>
                <div style={r.pctBarStyle} />
              </div>
            </div>
            <div style={{ fontFamily: "'JetBrains Mono',monospace", fontSize: 13, fontWeight: 600, color: 'var(--tx-hi)', flexShrink: 0 }}>{r.sizeText}</div>
            <div style={{ fontFamily: "'JetBrains Mono',monospace", fontSize: 11, color: 'var(--tx-dim)', width: 40, textAlign: 'right', flexShrink: 0 }}>{r.pctText}</div>
          </div>
        ))}
      </div>

      {/* Hint */}
      <div style={{ textAlign: 'center', color: 'var(--tx-dim)', fontSize: 11 }}>
        Switch to <strong style={{ color: 'var(--tx-mid)' }}>Pro</strong> mode for treemap, search, and insights
      </div>
    </div>
  );
};

export default SimpleView;
