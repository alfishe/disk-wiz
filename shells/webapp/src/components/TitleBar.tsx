import React from 'react';
import { press } from './keys';
import type { Appearance, ThemeKey, ThemePalette } from '../types';

interface VolumeRow {
  name: string;
  kindLabel: string;
  usedText: string;
  capText: string;
  pctText: string;
  dotColor: string;
  barPct: number;
  onClick: () => void;
}

interface Props {
  appearance: Appearance;
  theme: ThemeKey;
  diskName: string;
  usedText: string;
  capText: string;
  volMenuOpen: boolean;
  volRows: VolumeRow[];
  themePalettes: Record<ThemeKey, ThemePalette>;
  onToggleVolMenu: () => void;
  onCloseVolMenu: () => void;
  onSetAppearance: (a: Appearance) => void;
  onSetTheme: (t: ThemeKey) => void;
}

const btnStyle = (active: boolean): React.CSSProperties => ({
  padding: '5px 7px',
  borderRadius: 7,
  cursor: 'pointer',
  color: active ? 'var(--tx)' : 'var(--tx-dim)',
  background: active ? 'var(--bg0)' : 'transparent',
  display: 'flex', alignItems: 'center', justifyContent: 'center',
});

const TitleBar: React.FC<Props> = ({
  appearance, theme, diskName, usedText, capText,
  volMenuOpen, volRows, themePalettes,
  onToggleVolMenu, onCloseVolMenu, onSetAppearance, onSetTheme,
}) => {
  const themeKeys: ThemeKey[] = ['blue', 'green', 'gray', 'multi'];

  return (
    <div style={{
      height: 42, flexShrink: 0, display: 'flex', alignItems: 'center',
      gap: 14, padding: '0 14px', background: 'var(--bg2)',
      borderBottom: '1px solid var(--bd)',
    }}>
      {/* Traffic lights */}
      <div style={{ display: 'flex', gap: 8 }}>
        {['var(--dot)', 'var(--dot)', 'var(--dot)'].map((bg, i) => (
          <div key={i} style={{ width: 12, height: 12, borderRadius: '50%', background: bg }} />
        ))}
      </div>

      {/* Logo */}
      <div style={{ display: 'flex', alignItems: 'center', gap: 9, marginLeft: 8 }}>
        <div style={{
          width: 19, height: 19, borderRadius: 6, background: 'var(--ac)', position: 'relative',
          boxShadow: '0 0 0 1px rgba(var(--ac-rgb),.4),0 2px 8px rgba(var(--ac-rgb),.35)',
        }}>
          <div style={{
            position: 'absolute', right: 3, bottom: 3, width: 7, height: 7,
            borderRadius: 2, background: 'var(--ac2)',
          }} />
        </div>
        <span style={{ fontWeight: 800, fontSize: 14, letterSpacing: '-0.02em', color: 'var(--tx-hi)' }}>DiskWiz</span>
        <span style={{
          fontFamily: "'JetBrains Mono',monospace", fontSize: 10, fontWeight: 600,
          color: 'var(--ac)', border: '1px solid rgba(var(--ac-rgb),.4)',
          borderRadius: 5, padding: '1px 5px', letterSpacing: '0.04em',
        }}>NG</span>
      </div>

      <div style={{ flex: 1 }} />

      {/* Appearance toggle */}
      <div style={{
        display: 'flex', gap: 2, padding: 3, background: 'var(--bg1)',
        border: '1px solid var(--bd2)', borderRadius: 9,
      }}>
        <div aria-label="Dark" aria-pressed={appearance === 'dark'} style={btnStyle(appearance === 'dark')} {...press(() => onSetAppearance('dark'))}>
          <svg width="14" height="14" viewBox="0 0 16 16" fill="none">
            <path d="M13.4 9.6A5.6 5.6 0 1 1 7.2 2.8 4.4 4.4 0 0 0 13.4 9.6Z" fill="currentColor" />
          </svg>
        </div>
        <div aria-label="Light" aria-pressed={appearance === 'light'} style={btnStyle(appearance === 'light')} {...press(() => onSetAppearance('light'))}>
          <svg width="14" height="14" viewBox="0 0 16 16" fill="none">
            <circle cx="8" cy="8" r="3.1" stroke="currentColor" strokeWidth="1.4" />
            <path d="M8 1.4V3M8 13v1.6M1.4 8H3M13 8h1.6M3.4 3.4l1.1 1.1M11.5 11.5l1.1 1.1M12.6 3.4l-1.1 1.1M4.5 11.5l-1.1 1.1"
              stroke="currentColor" strokeWidth="1.4" strokeLinecap="round" />
          </svg>
        </div>
      </div>

      {/* Theme swatches */}
      <div style={{ display: 'flex', alignItems: 'center', gap: 7, marginLeft: 4 }}>
        {themeKeys.map((k) => (
          <div key={k} {...press(() => onSetTheme(k))} aria-label={`Colours: ${k}`} aria-pressed={theme === k} style={{
            width: 18, height: 18, borderRadius: '50%',
            background: themePalettes[k].swatch,
            border: theme === k ? '2px solid var(--tx)' : '2px solid transparent',
            cursor: 'pointer', transition: 'transform 0.1s',
          }} />
        ))}
      </div>

      <div style={{ width: 1, height: 18, background: 'var(--bd)', margin: '0 4px' }} />

      {/* Volume picker */}
      <div style={{ position: 'relative' }}>
        <div {...press(onToggleVolMenu)} aria-expanded={volMenuOpen} style={{
          display: 'flex', alignItems: 'center', gap: 8, padding: '5px 10px',
          borderRadius: 8, cursor: 'pointer', background: 'var(--bg1)', border: '1px solid var(--bd2)',
        }}>
          <svg width="14" height="14" viewBox="0 0 16 16" fill="none">
            <rect x="1.5" y="3.5" width="13" height="9" rx="1.6" stroke="var(--tx-mid)" strokeWidth="1.3" />
            <circle cx="11.5" cy="8" r="1.1" fill="var(--ac)" />
          </svg>
          <span style={{ fontFamily: "'JetBrains Mono',monospace", fontSize: 11, fontWeight: 600, color: 'var(--tx)', whiteSpace: 'nowrap' }}>{diskName}</span>
          <span style={{ fontFamily: "'JetBrains Mono',monospace", fontSize: 10.5, color: 'var(--tx-lo)', whiteSpace: 'nowrap' }}>{usedText} / {capText}</span>
          <span style={{ fontSize: 9, color: 'var(--tx-dim)' }}>▼</span>
        </div>

        {volMenuOpen && (
          <>
            <div onClick={onCloseVolMenu} style={{ position: 'fixed', inset: 0, zIndex: 40 }} />
            <div style={{
              position: 'absolute', right: 0, top: 36, zIndex: 41, width: 300,
              background: 'var(--bg1)', border: '1px solid var(--bd2)', borderRadius: 11,
              boxShadow: '0 18px 50px rgba(0,0,0,0.5)', overflow: 'hidden', padding: '5px 0',
            }}>
              <div style={{ padding: '8px 13px 9px', fontSize: 10, letterSpacing: '0.04em', textTransform: 'uppercase', color: 'var(--tx-lo)' }}>
                Select volume
              </div>
              {volRows.map((v) => (
                <div key={v.name} {...press(v.onClick)} style={{
                  display: 'flex', alignItems: 'center', gap: 11, padding: '9px 12px', cursor: 'pointer',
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
    </div>
  );
};

export default TitleBar;
