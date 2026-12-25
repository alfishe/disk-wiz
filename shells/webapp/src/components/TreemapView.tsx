import React, { useMemo } from 'react';
import type { MapTile } from '../types';
import MapLegend from './MapLegend';
import MapTiles from './MapTiles';

interface LegendItem { label: string; color: string; }

interface Props {
  mapTiles: MapTile[];
  selectedPath?: string;        // in the snapshot; none if it is the folder shown
  mapCaption: string;
  mapLegend: LegendItem[];
  setMapRef: (el: HTMLDivElement | null) => void;
  width: number;
  height: number;
}

const label = (tile: MapTile) => tile.label && (
  <div style={tile.labelStyle}>
    <span style={{ overflow: 'hidden', textOverflow: 'ellipsis', whiteSpace: 'nowrap', minWidth: 0 }}>{tile.name}</span>
    <span style={{ flexShrink: 0, marginLeft: 7, opacity: 0.82, fontWeight: 600 }}>{tile.sizeText}</span>
  </div>
);

// What is selected is outlined: its tile, those of what is in it, or the tile of the smaller items if it has none.
function marked(tiles: MapTile[], selected?: string): MapTile[] {
  if (!selected) return tiles;
  const isIn = (path = '', folder = '') => path === folder || path.startsWith(folder.endsWith('/') ? folder : folder + '/');
  const own = tiles.some(t => !t.rest && isIn(t.path, selected));
  return tiles.map(t => (t.rest ? !own && isIn(selected, t.path) : isIn(t.path, selected)) ? { ...t, on: true } : t);
}

const TreemapView: React.FC<Props> = ({ mapTiles, selectedPath, mapCaption, mapLegend, setMapRef, width, height }) => {
  // Not in App: the handlers of the tiles hold all that a closure of App uses, so each map would keep the one before it.
  const tiles = useMemo(() => marked(mapTiles, selectedPath), [mapTiles, selectedPath]);
  return (
    <>
      {/* Header */}
      <div style={{
        flexShrink: 0, display: 'flex', alignItems: 'center', gap: 10,
        padding: '9px 14px', borderBottom: '1px solid var(--bd)', background: 'var(--bg2)',
      }}>
        <span style={{ fontSize: 12, fontWeight: 700, color: 'var(--tx)' }}>Treemap</span>
        <span style={{ fontFamily: "'JetBrains Mono',monospace", fontSize: 10.5, color: 'var(--tx-dim)' }}>{mapCaption}</span>
        <div style={{ flex: 1 }} />
        <MapLegend entries={mapLegend} />
      </div>

      {/* Canvas */}
      <div
        ref={setMapRef}
        style={{ flex: 1, position: 'relative', background: '#05060a', overflow: 'hidden', minHeight: 0 }}
      >
        {mapTiles.length > 0 && width > 0 && height > 0 && (
          <MapTiles tiles={tiles} width={width} height={height} label={label} />
        )}

        {mapTiles.length === 0 && (
          <div style={{
            position: 'absolute', inset: 0, display: 'flex', alignItems: 'center', justifyContent: 'center',
            color: 'var(--tx-dim)', fontSize: 12,
          }}>
            Calculating treemap layout…
          </div>
        )}
      </div>
    </>
  );
};

export default TreemapView;
