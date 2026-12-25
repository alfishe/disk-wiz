import React from 'react';
import { press } from './keys';
import type { AppMode, ProView } from '../types';

export interface Crumb {
  label: string;
  path: string;
  style: React.CSSProperties;
  onClick: () => void;
}

interface VolumeRow {
  name: string; kindLabel: string; usedText: string; capText: string;
  pctText: string; dotColor: string; barPct: number; onClick: () => void;
}

interface Props {
  diskName: string;
  crumbs: Crumb[];
  mode: AppMode;
  proView: ProView;
  scanning: boolean;
  bcMenuOpen: boolean;
  volRows: VolumeRow[];
  onToggleBcMenu: () => void;
  onCloseBcMenu: () => void;
  onSetMode: (m: AppMode) => void;
  onRescan: () => void;
  hasScanned: boolean;
}

const segStyle = (active: boolean): React.CSSProperties => ({
  padding: '5px 11px', borderRadius: 7, fontSize: 12, fontWeight: 600, cursor: 'pointer',
  color: active ? 'var(--tx-hi)' : 'var(--tx-lo)',
  background: active ? 'var(--bg0)' : 'transparent',
});

const TopBar: React.FC<Props> = ({
  diskName, crumbs, mode, scanning, bcMenuOpen, volRows,
  onToggleBcMenu, onCloseBcMenu, onSetMode, onRescan, hasScanned,
}) => {
  return (
    <div style={{
      height: 52, flexShrink: 0, display: 'flex', alignItems: 'center',
      gap: 12, padding: '0 16px', borderBottom: '1px solid var(--bd)',
    }}>
      {/* Breadcrumb */}
      <div style={{ display: 'flex', alignItems: 'center', gap: 5, minWidth: 0, position: 'relative' }}>
        <div {...press(onToggleBcMenu)} aria-expanded={bcMenuOpen} style={{
          display: 'flex', alignItems: 'center', gap: 7, padding: '4px 9px',
          borderRadius: 8, cursor: 'pointer', background: 'var(--bg1)', border: '1px solid var(--bd2)', flexShrink: 0,
        }}>
          <svg width="14" height="14" viewBox="0 0 16 16" fill="none">
            <rect x="1.5" y="3.5" width="13" height="9" rx="1.6" stroke="var(--tx-mid)" strokeWidth="1.3" />
            <circle cx="11.5" cy="8" r="1.1" fill="var(--ac)" />
          </svg>
          <span style={{ fontSize: 13, fontWeight: 700, color: 'var(--tx-hi)', whiteSpace: 'nowrap' }}>{diskName}</span>
          <span style={{ fontSize: 9, color: 'var(--tx-dim)' }}>▼</span>
        </div>
        {/* A long way down: the folders shrink, the last one the least. */}
        {crumbs.length > 1 && (
          <div style={{ display: 'flex', alignItems: 'center', gap: 5, minWidth: 0, overflow: 'hidden', whiteSpace: 'nowrap' }}>
            <span style={{ color: 'var(--tx-dim)', fontSize: 12 }}>›</span>
            <span style={crumbs[0].style} {...press(crumbs[0].onClick)}>Whole disk</span>
        {crumbs.slice(1).map((c, i) => (
          <React.Fragment key={c.path}>
            <span style={{ color: 'var(--tx-dim)', fontSize: 12 }}>›</span>
            <span title={c.label} style={{ ...c.style, minWidth: 24, flexShrink: i === crumbs.length - 2 ? 1 : 4, overflow: 'hidden', textOverflow: 'ellipsis' }} {...press(c.onClick)}>{c.label}</span>
          </React.Fragment>
        ))}
          </div>
        )}

        {bcMenuOpen && (
          <>
            <div onClick={onCloseBcMenu} style={{ position: 'fixed', inset: 0, zIndex: 40 }} />
            <div style={{
              position: 'absolute', left: 0, top: 38, zIndex: 41, width: 300,
              background: 'var(--bg1)', border: '1px solid var(--bd2)', borderRadius: 11,
              boxShadow: '0 18px 50px rgba(0,0,0,0.5)', overflow: 'hidden', padding: '5px 0',
            }}>
              <div style={{ padding: '8px 13px 9px', fontSize: 10, letterSpacing: '0.04em', textTransform: 'uppercase', color: 'var(--tx-lo)' }}>
                Select volume
              </div>
              {volRows.map((v) => (
                <div key={v.name} className="hover-bg" {...press(v.onClick)} style={{
                  display: 'flex', alignItems: 'center', gap: 11, padding: '9px 12px', cursor: 'pointer',
                  transition: 'background 0.1s'
                }}>
                  <div style={{ width: 10, height: 10, borderRadius: 3, flexShrink: 0, background: v.dotColor }} />
                  <div style={{ flex: 1, minWidth: 0 }}>
                    <div style={{ fontSize: 12.5, fontWeight: 600, color: 'var(--tx)', whiteSpace: 'nowrap', overflow: 'hidden', textOverflow: 'ellipsis' }}>{v.name}</div>
                    <div style={{ height: 5, background: 'var(--track)', borderRadius: 3, marginTop: 5, overflow: 'hidden' }}>
                      <div style={{ width: `${Math.min(100, v.barPct)}%`, height: '100%', background: v.dotColor, borderRadius: 3 }} />
                    </div>
                    <div style={{ fontFamily: "'JetBrains Mono',monospace", fontSize: 10, color: 'var(--tx-dim)', marginTop: 4 }}>
                      {v.kindLabel} · {v.usedText} / {v.capText}
                    </div>
                  </div>
                  <span style={{ fontFamily: "'JetBrains Mono',monospace", fontSize: 11, color: 'var(--tx-mid)', flexShrink: 0 }}>{v.pctText}</span>
                </div>
              ))}
            </div>
          </>
        )}
      </div>

      <div style={{ flex: 1 }} />

      <span style={{ fontSize: 11, color: 'var(--tx-lo)', letterSpacing: '0.04em', textTransform: 'uppercase' }}>Mode</span>

      {/* Mode switcher */}
      <div style={{ display: 'flex', gap: 3, padding: 3, background: 'var(--bg1)', border: '1px solid var(--bd2)', borderRadius: 10 }}>
        <div style={segStyle(mode === 'simple')} {...press(() => onSetMode('simple'))} aria-pressed={mode === 'simple'}>Simple</div>
        <div style={segStyle(mode === 'pro')} {...press(() => onSetMode('pro'))} aria-pressed={mode === 'pro'}>Pro</div>
      </div>

      {/* Rescan */}
      <div {...press(onRescan)} style={{
        display: 'flex', alignItems: 'center', gap: 7, height: 32, padding: '0 14px', flexShrink: 0, whiteSpace: 'nowrap',
        background: 'var(--ac)', borderRadius: 9, cursor: 'pointer',
        fontSize: 12.5, fontWeight: 700, color: '#fff',
        boxShadow: '0 2px 10px rgba(var(--ac-rgb),.3)',
        opacity: scanning ? 0.7 : 1,
      }}>
        <svg width="14" height="14" viewBox="0 0 14 14" fill="none">
          <path d="M11.5 7a4.5 4.5 0 1 1-1.3-3.2" stroke="#fff" strokeWidth="1.5" strokeLinecap="round" />
          <path d="M11.5 1.5V4h-2.5" stroke="#fff" strokeWidth="1.5" strokeLinecap="round" strokeLinejoin="round" />
        </svg>
        {scanning ? 'Scanning…' : hasScanned ? 'Rescan' : 'Scan'}
      </div>
    </div>
  );
};

export default TopBar;
