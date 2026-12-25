import React from 'react';

interface Props {
  scopeLabel: string;
  scopeSizeText: string;
  scopeFilesText: string;
  scopeFoldersText: string;
  allocText: string;
  scanTimeText: string;
  capUsedStyle: React.CSSProperties;
}

interface StatCell {
  value: string;
  label: string;
  large?: boolean;
}

const StatsRibbon: React.FC<Props> = ({
  scopeLabel, scopeSizeText, scopeFilesText, scopeFoldersText, allocText, scanTimeText, capUsedStyle,
}) => {
  const stats: StatCell[] = [
    { value: scopeSizeText, label: scopeLabel, large: true },
    { value: scopeFilesText, label: 'Files' },
    { value: scopeFoldersText, label: 'Folders' },
    { value: allocText, label: 'On disk' },
  ];

  return (
    <div style={{
      height: 56, flexShrink: 0, display: 'flex', alignItems: 'center',
      gap: 24, padding: '0 16px', borderBottom: '1px solid var(--bd)',
      background: 'var(--bg2)', whiteSpace: 'nowrap', overflow: 'hidden',
    }}>
      {stats.map((s, i) => (
        <React.Fragment key={s.label}>
          {i > 0 && <div style={{ width: 1, height: 28, background: 'var(--div)', flexShrink: 0 }} />}
          <div>
            <div style={{
              fontFamily: "'JetBrains Mono',monospace",
              fontSize: s.large ? 18 : 14,
              fontWeight: 600,
              color: s.large ? 'var(--tx-hi)' : 'var(--tx-num)',
              lineHeight: 1,
            }}>
              {s.value}
            </div>
            <div style={{
              fontSize: 10, color: 'var(--tx-lo)',
              marginTop: s.large ? 4 : 5,
              letterSpacing: '0.03em', textTransform: 'uppercase',
            }}>
              {s.label}
            </div>
          </div>
        </React.Fragment>
      ))}

      {/* Cap bar */}
      <div style={{ flex: 1, display: 'flex', alignItems: 'center', gap: 12, minWidth: 0 }}>
        <div style={{
          flex: 1, maxWidth: 220, height: 8, background: 'var(--track)',
          borderRadius: 4, overflow: 'hidden',
        }}>
          <div style={capUsedStyle} />
        </div>
      </div>

      <div style={{
        fontFamily: "'JetBrains Mono',monospace",
        fontSize: 12, fontWeight: 600, color: 'var(--pos)',
        flexShrink: 0,
      }}>
        {scanTimeText}
      </div>
    </div>
  );
};

export default StatsRibbon;
