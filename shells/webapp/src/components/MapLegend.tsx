import React from 'react';

/** What the colours of a map mean. */
const MapLegend: React.FC<{ entries: { label: string; color: string }[] }> = ({ entries }) => (
  <div role="group" aria-label="What the colours mean" style={{ display: 'flex', flexWrap: 'wrap', gap: '2px 10px', minWidth: 0 }}>
    {entries.map(g => (
      <div key={g.label} style={{ display: 'flex', alignItems: 'center', gap: 5, flexShrink: 0 }}>
        <div style={{ width: 9, height: 9, borderRadius: 2, background: g.color }} />
        <span style={{ fontSize: 10.5, color: 'var(--tx-mid)', whiteSpace: 'nowrap' }}>{g.label}</span>
      </div>
    ))}
  </div>
);

export default MapLegend;
