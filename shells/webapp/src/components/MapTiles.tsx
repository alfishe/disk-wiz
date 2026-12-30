import React, { useState } from 'react';

export interface DrawnTile {
  key: string;
  x: number;
  y: number;
  w: number;
  h: number;
  color: string;
  tooltip?: string;
  onClick?: (() => void) | null;
  onCtx?: (e: React.MouseEvent) => void;   // the right button, or the menu key for the tile that the arrow keys chose
  on?: boolean;                 // the selected one
}

interface Props<T extends DrawnTile> {
  tiles: T[];
  width: number;                // of the layout; the drawing stretches to its box
  height: number;
  label: (tile: T) => React.ReactNode;   // null: none; the same function every time, or all is drawn again
}

const GAP = 0.5;

// Thousands of elements: they are made again only when the tiles change. What the mouse is over is up to
// index.css (.tile), so moving it costs no rendering.
const Tiles = React.memo(<T extends DrawnTile>({ tiles, width, height, label }: Props<T>) => (
  <svg viewBox={`0 0 ${width} ${height}`} width="100%" height="100%" preserveAspectRatio="none"
    style={{ position: 'absolute', left: 0, top: 0, width: '100%', height: '100%', display: 'block' }}>
    {tiles.map(t => {
      const box = { x: t.x + GAP, y: t.y + GAP, width: Math.max(0, t.w - GAP * 2), height: Math.max(0, t.h - GAP * 2) };
      const text = box.width > 10 && box.height > 10 ? label(t) : null;
      return (
        <g key={t.key} className="tile" onClick={t.onClick ?? undefined} onContextMenu={t.onCtx}>
          <rect {...box} fill={t.color} stroke={t.on ? '#ffffff' : undefined} strokeWidth={t.on ? 2 : undefined}>
            <title>{t.tooltip}</title>
          </rect>
          {text && (
            <foreignObject {...box} pointerEvents="none">
              <div style={{ width: '100%', height: '100%', position: 'relative', overflow: 'hidden' }}>{text}</div>
            </foreignObject>
          )}
        </g>
      );
    })}
  </svg>
)) as <T extends DrawnTile>(props: Props<T>) => React.ReactNode;

const ARROWS: Record<string, [number, number]> = { ArrowLeft: [-1, 0], ArrowRight: [1, 0], ArrowUp: [0, -1], ArrowDown: [0, 1] };

/** The tile on that side, next to the middle of this one if there is one; as `next_tile` of the engine. */
export function nextTile(tiles: DrawnTile[], from: number, [dx, dy]: [number, number]): number {
  const along = (t: DrawnTile) => dx ? [t.x, t.x + t.w] : [t.y, t.y + t.h];
  const beside = (t: DrawnTile) => dx ? [t.y, t.y + t.h] : [t.x, t.x + t.w];
  const here = along(tiles[from]), wide = beside(tiles[from]), middle = (wide[0] + wide[1]) / 2;
  let best = from, least = Infinity;
  tiles.forEach((t, i) => {
    const there = along(t), side = beside(t);
    const gap = dx + dy > 0 ? there[0] - here[1] : here[0] - there[1];
    if (i === from || gap < -0.5) return;
    const far = Math.max(gap, 0) + 2 * Math.max(side[0] - middle, middle - side[1], 0);
    if (far < least) { best = i; least = far; }
  });
  return best;
}

// The arrow keys choose a tile, Enter does what a click does. It has an outline of its own, so the tiles are not made again.
const MapTiles = <T extends DrawnTile>(props: Props<T>) => {
  const { tiles, width, height } = props;
  const [cursor, setCursor] = useState<{ key: string; tooltip?: string } | null>(null);
  const [focused, setFocused] = useState(false);
  // Keys may only be numbers: another map has other tiles under them.
  const at = cursor && focused ? tiles.findIndex(t => t.key === cursor.key && t.tooltip === cursor.tooltip) : -1;
  const tile = at < 0 ? undefined : tiles[at];

  const onKeyDown = (e: React.KeyboardEvent) => {
    if (e.metaKey || e.ctrlKey || e.altKey || !tiles.length) return;
    const arrow = ARROWS[e.key];
    if (arrow) {
      e.preventDefault();
      const largest = () => tiles.reduce((most, t, i) => t.w * t.h > tiles[most].w * tiles[most].h ? i : most, 0);
      const chosen = tiles.findIndex(t => t.on);
      const { key, tooltip } = tiles[at >= 0 ? nextTile(tiles, at, arrow) : chosen >= 0 ? chosen : largest()];
      setCursor({ key, tooltip });
    } else if ((e.key === 'Enter' || e.key === ' ') && tile) {
      e.preventDefault();
      tile.onClick?.();
    }
  };

  return (
    <div role="group" aria-label="Map: arrow keys choose, Enter opens" tabIndex={0} onKeyDown={onKeyDown}
      onContextMenu={e => { if (e.target === e.currentTarget) tile?.onCtx?.(e); }}
      onFocus={() => setFocused(true)} onBlur={() => setFocused(false)} style={{ position: 'absolute', inset: 0 }}>
      <Tiles {...props} />
      {tile && (
        <div data-cursor="" style={{ position: 'absolute', boxSizing: 'border-box', pointerEvents: 'none', border: '2px solid #fff', outline: '2px solid #000',
          left: `${tile.x / width * 100}%`, top: `${tile.y / height * 100}%`, width: `${tile.w / width * 100}%`, height: `${tile.h / height * 100}%` }} />
      )}
      <div role="status" style={{ position: 'absolute', left: 0, right: 0, [tile && tile.y + tile.h / 2 > height / 2 ? 'top' : 'bottom']: 0, pointerEvents: 'none', whiteSpace: 'pre-line',
        overflowWrap: 'anywhere', fontSize: 11, color: 'var(--tx)', background: 'var(--bg2)', padding: tile ? '4px 8px' : 0 }}>{tile?.tooltip}</div>
    </div>
  );
};

export default MapTiles;
