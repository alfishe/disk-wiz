import React from 'react';
import { press, useFocusInside } from './keys';
import type { CtxMenu } from '../types';

const IS_WINDOWS = navigator.userAgent.includes('Windows');

// ─── ContextMenu ──────────────────────────────────────────────────────────────

interface CtxMenuProps {
  ctx: CtxMenu;
  onClose: () => void;
  onFinder: () => void;
  onReveal?: () => void;     // each is absent where it leads nowhere else
  onTree?: () => void;
  onFiles?: () => void;
  onCopy: () => void;
  onProps: () => void;
  onTrash?: () => void;
}

const CTX_ITEM: React.CSSProperties = {
  display: 'flex', alignItems: 'center', justifyContent: 'space-between',
  gap: 14, padding: '7px 13px', fontSize: 12.5, color: 'var(--tx)', cursor: 'pointer',
};
export const ContextMenu: React.FC<CtxMenuProps> = ({ ctx, onClose, onFinder, onReveal, onTree, onFiles, onCopy, onProps, onTrash }) => {
  const [hov, setHov] = React.useState<string | null>(null);
  const box = useFocusInside();

  const item = (key: string, label: string, handler: () => void) => (
    <div
      key={key}
      style={{
        ...CTX_ITEM,
        background: hov === key ? 'var(--ac)' : 'transparent',
        color: hov === key ? '#fff' : 'var(--tx)',
      }}
      onFocus={() => setHov(key)}
      onMouseEnter={() => setHov(key)}
      onMouseLeave={() => setHov(null)}
      {...press(handler)} role="menuitem"
    >
      <span>{label}</span>
    </div>
  );

  return (
    <>
      <div onClick={onClose} style={{ position: 'fixed', inset: 0, zIndex: 60 }} />
      <div ref={box} role="menu" style={{
        position: 'fixed', left: ctx.x, top: ctx.y, width: 232, zIndex: 61,
        background: 'var(--bg1)', border: '1px solid var(--bd2)', borderRadius: 10,
        padding: '5px 0', boxShadow: '0 18px 50px rgba(0,0,0,0.55)', overflow: 'hidden',
      }}>
        <div style={{ padding: '5px 13px 7px', fontSize: 11.5, fontWeight: 700, color: 'var(--tx-hi)', borderBottom: '1px solid var(--bd)', marginBottom: 4 }}>{ctx.file.name}</div>
        {item('finder', IS_WINDOWS ? 'Show in Explorer' : 'Show in Finder', onFinder)}
        {onTree && item('tree', 'Show in Tree View', onTree)}
        {onFiles && item('files', 'Show in File View', onFiles)}
        {onReveal && item('reveal', 'Reveal in Treemap', onReveal)}
        {item('copy', 'Copy Path', onCopy)}
        {item('props', IS_WINDOWS ? 'Properties' : 'Get Info', onProps)}
        {onTrash && item('trash', IS_WINDOWS ? 'Move to Recycle Bin…' : 'Move to Trash…', onTrash)}
      </div>
    </>
  );
};

// ─── InsightsContextMenu ────────────────────────────────────────────────────────

interface InsightsCtxProps {
  x: number;
  y: number;
  label: string;
  cardTitle: string;
  onClose: () => void;
  onNavigateTree?: () => void;
  onNavigateSearch?: () => void;
  onNavigateTreemap?: () => void;
}

export const InsightsContextMenu: React.FC<InsightsCtxProps> = ({
  x, y, label, cardTitle, onClose, onNavigateTree, onNavigateSearch, onNavigateTreemap
}) => {
  const [hov, setHov] = React.useState<string | null>(null);
  const box = useFocusInside();

  const item = (key: string, labelText: string, handler?: () => void) => {
    if (!handler) return null;
    return (
      <div
        key={key}
        style={{
          ...CTX_ITEM,
          background: hov === key ? 'var(--ac)' : 'transparent',
          color: hov === key ? '#fff' : 'var(--tx)',
        }}
        onFocus={() => setHov(key)}
      onMouseEnter={() => setHov(key)}
        onMouseLeave={() => setHov(null)}
        {...press(() => { handler(); onClose(); })} role="menuitem"
      >
        <span>{labelText}</span>
      </div>
    );
  };

  return (
    <>
      <div onClick={onClose} style={{ position: 'fixed', inset: 0, zIndex: 60 }} />
      <div ref={box} role="menu" style={{
        position: 'fixed', left: x, top: y, width: 220, zIndex: 61,
        background: 'var(--bg1)', border: '1px solid var(--bd2)', borderRadius: 10,
        padding: '5px 0', boxShadow: '0 18px 50px rgba(0,0,0,0.55)', overflow: 'hidden',
      }}>
        <div style={{ padding: '5px 13px 7px', fontSize: 11, fontWeight: 700, color: 'var(--tx-hi)', borderBottom: '1px solid var(--bd)', marginBottom: 4, overflow: 'hidden', textOverflow: 'ellipsis', whiteSpace: 'nowrap' }}>
          {label} ({cardTitle})
        </div>
        {item('tree', 'Navigate to Folder Tree', onNavigateTree)}
        {item('search', 'Show these files', onNavigateSearch)}
        {item('treemap', 'Navigate to Treemap', onNavigateTreemap)}
      </div>
    </>
  );
};

// ─── TrashDialog ──────────────────────────────────────────────────────────────

export interface TrashRequest { nodeId: number; snapshot?: number; name: string; path: string; sizeText: string; isFolder: boolean }

export const TrashDialog: React.FC<{ what: TrashRequest; busy: boolean; onClose: () => void; onConfirm: () => void }> = ({ what, busy, onClose, onConfirm }) => {
  const box = useFocusInside();
  const bin = IS_WINDOWS ? 'Recycle Bin' : 'Trash';
  const button: React.CSSProperties = { font: 'inherit', fontSize: 12.5, padding: '8px 16px', borderRadius: 8, border: '1px solid var(--bd2)', background: 'none', color: 'var(--tx)', cursor: 'pointer' };
  return (
    <>
      <div onClick={busy ? undefined : onClose} style={{ position: 'fixed', inset: 0, zIndex: 70, background: 'rgba(0,0,0,0.45)' }} />
      <div ref={box} role="alertdialog" aria-label={`Move to ${bin}`} onKeyDown={e => { if (e.key === 'Escape' && !busy) onClose(); }} style={{
        position: 'fixed', top: '50%', left: '50%', transform: 'translate(-50%,-50%)', width: 460, maxWidth: '90vw', zIndex: 71, background: 'var(--bg1)',
        border: '1px solid var(--bd2)', borderRadius: 14, boxShadow: '0 32px 80px rgba(0,0,0,0.65)', padding: '20px 22px',
      }}>
        <div style={{ fontSize: 15, fontWeight: 700, color: 'var(--tx-hi)', overflowWrap: 'anywhere' }}>Move “{what.name}” to the {bin}?</div>
        <div style={{ fontSize: 12.5, color: 'var(--tx-mid)', lineHeight: 1.5, margin: '10px 0 18px' }}>
          <div style={{ fontFamily: "'JetBrains Mono',monospace", fontSize: 11.5, overflowWrap: 'anywhere', marginBottom: 8 }}>{what.path}</div>
          {what.isFolder ? `The folder and everything in it, ${what.sizeText}.` : `${what.sizeText}.`} The space is free once the {bin} is emptied; until then it can be put back.
        </div>
        <div style={{ display: 'flex', gap: 10, justifyContent: 'flex-end' }}>
          <button autoFocus disabled={busy} onClick={onClose} style={button}>Cancel</button>
          <button disabled={busy} onClick={onConfirm} style={{ ...button, background: 'var(--neg)', borderColor: 'var(--neg)', color: '#fff' }}>{busy ? 'Moving…' : `Move to ${bin}`}</button>
        </div>
      </div>
    </>
  );
};

// ─── PropsDialog ──────────────────────────────────────────────────────────────

export interface PropsRow { k: string; v: string; }

interface PropsDialogProps {
  name: string;
  iconColor: string;
  rows: PropsRow[];
  onClose: () => void;
}

export const PropsDialog: React.FC<PropsDialogProps> = ({ name, iconColor, rows, onClose }) => {
  const box = useFocusInside();
  return (
  <>
    <div onClick={onClose} style={{ position: 'fixed', inset: 0, zIndex: 70, background: 'rgba(0,0,0,0.45)' }} />
    <div ref={box} role="dialog" aria-label={name} style={{
      position: 'fixed', top: '50%', left: '50%', transform: 'translate(-50%,-50%)',
      width: 480, maxHeight: '80vh', zIndex: 71, background: 'var(--bg1)',
      border: '1px solid var(--bd2)', borderRadius: 14, overflow: 'hidden',
      boxShadow: '0 32px 80px rgba(0,0,0,0.65)',
    }}>
      <div style={{ display: 'flex', alignItems: 'center', gap: 12, padding: '16px 18px', borderBottom: '1px solid var(--bd)' }}>
        <div style={{ width: 32, height: 32, borderRadius: 8, background: iconColor }} />
        <span style={{ fontSize: 15, fontWeight: 700, color: 'var(--tx-hi)', flex: 1, overflow: 'hidden', textOverflow: 'ellipsis', whiteSpace: 'nowrap' }}>{name}</span>
        <div {...press(onClose)} aria-label="Close" style={{ cursor: 'pointer', color: 'var(--tx-dim)', fontSize: 18, lineHeight: 1, padding: 4 }}>×</div>
      </div>
      <div style={{ overflowY: 'auto', maxHeight: 'calc(80vh - 64px)', padding: '4px 0' }}>
        {rows.map((r) => (
          <div key={r.k} style={{ display: 'flex', gap: 16, padding: '7px 18px', borderBottom: '1px solid var(--bdsoft)' }}>
            <div style={{ width: 120, flexShrink: 0, fontSize: 11.5, color: 'var(--tx-dim)', textAlign: 'right', paddingTop: 1 }}>{r.k}</div>
            <div style={{ flex: 1, fontSize: 11.5, color: 'var(--tx)', fontFamily: "'JetBrains Mono',monospace", wordBreak: 'break-all' }}>{r.v}</div>
          </div>
        ))}
      </div>
    </div>
  </>
  );
};

// ─── FdaPromptDialog ──────────────────────────────────────────────────────────

interface FdaPromptDialogProps {
  onClose: () => void;
  onOpenSettings: () => void;
  onScanAnyway: () => void;
}

export const FdaPromptDialog: React.FC<FdaPromptDialogProps> = ({ onClose, onOpenSettings, onScanAnyway }) => {
  const box = useFocusInside();
  return (
  <>
    <div onClick={onClose} style={{ position: 'fixed', inset: 0, zIndex: 70, background: 'rgba(0,0,0,0.45)' }} />
    <div ref={box} role="dialog" aria-label={"Full Disk Access Required"} style={{
      position: 'fixed', top: '50%', left: '50%', transform: 'translate(-50%,-50%)',
      width: 440, zIndex: 71, background: 'var(--bg1)',
      border: '1px solid var(--bd2)', borderRadius: 14,
      boxShadow: '0 32px 80px rgba(0,0,0,0.65)', padding: '24px 24px 20px',
    }}>
      <div style={{ display: 'flex', alignItems: 'center', gap: 12, marginBottom: 12 }}>
        <div style={{
          width: 36, height: 36, borderRadius: 10, background: 'var(--ac)',
          display: 'flex', alignItems: 'center', justifyContent: 'center', color: '#fff', fontSize: 18
        }}>
          🛡️
        </div>
        <div style={{ fontSize: 15, fontWeight: 700, color: 'var(--tx-hi)' }}>Full Disk Access Required</div>
      </div>
      <div style={{ fontSize: 13, color: 'var(--tx-mid)', lineHeight: '1.5', marginBottom: 16 }}>
        macOS restricts scanning system and user directories (such as the Library, Mail, or other user folders) unless the application is granted Full Disk Access.
      </div>
      <div style={{
        background: 'rgba(255,255,255,0.03)', border: '1px solid var(--bd)', borderRadius: 8,
        padding: '12px 14px', fontSize: 12, color: 'var(--tx-dim)', marginBottom: 20, lineHeight: '1.6'
      }}>
        <strong style={{ color: 'var(--tx-hi)', display: 'block', marginBottom: 4 }}>How to enable:</strong>
        1. Open <strong>System Settings &gt; Privacy & Security &gt; Full Disk Access</strong>.<br />
        2. Click the <strong>+</strong> button (or drag <strong>Disk Wiz</strong> into the list).<br />
        3. Turn the toggle next to <strong>Disk Wiz</strong> to <strong>On</strong>.
      </div>
      <div style={{ display: 'flex', gap: 10, justifyContent: 'flex-end' }}>
        <div {...press(onClose)} style={{ padding: '8px 16px', borderRadius: 8, border: '1px solid var(--bd2)', cursor: 'pointer', fontSize: 12.5, color: 'var(--tx-mid)', transition: 'background 0.2s' }}>Cancel</div>
        <div {...press(onScanAnyway)} style={{ padding: '8px 16px', borderRadius: 8, border: '1px solid var(--bd2)', cursor: 'pointer', fontSize: 12.5, color: 'var(--tx)', transition: 'background 0.2s' }}>Scan Anyway</div>
        <div {...press(onOpenSettings)} style={{ padding: '8px 16px', borderRadius: 8, background: 'var(--ac)', cursor: 'pointer', fontSize: 12.5, fontWeight: 700, color: '#fff', transition: 'background 0.2s' }}>Open Settings</div>
      </div>
    </div>
  </>
  );
};

// ─── Toast ────────────────────────────────────────────────────────────────────

interface ToastProps { message: string; }

export const Toast: React.FC<ToastProps> = ({ message }) => (
  <div style={{
    position: 'fixed', bottom: 28, left: '50%', transform: 'translateX(-50%)',
    zIndex: 80, background: 'var(--bg1)', border: '1px solid var(--bd2)',
    borderRadius: 10, padding: '9px 18px', boxShadow: '0 12px 40px rgba(0,0,0,0.5)',
    fontSize: 12.5, color: 'var(--tx)', whiteSpace: 'nowrap',
    animation: 'none', pointerEvents: 'none',
  }}>
    {message}
  </div>
);
