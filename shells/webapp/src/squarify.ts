// Squarified treemap of a short list (Bruls, Huizing, van Wijk). The engine lays out whole
// subtrees by size; this is for values that are not sizes, such as growth.

export interface Tile { index: number; x: number; y: number; w: number; h: number }

/** Tiles that fill the area, each in proportion to its value. Values of 0 or less get none. */
export function squarify(values: number[], width: number, height: number): Tile[] {
  const items = values.map((value, index) => ({ value, index })).filter(i => i.value > 0).sort((a, b) => b.value - a.value);
  const sum = items.reduce((n, i) => n + i.value, 0);
  if (!(width > 0 && height > 0) || !(sum > 0)) return [];
  const scale = width * height / sum;
  const out: Tile[] = [];
  let x = 0, y = 0, w = width, h = height;
  for (let first = 0; first < items.length;) {
    // One row along the shorter side, as long as its worst tile gets no thinner.
    const side = Math.min(w, h);
    let area = 0, end = first, worst = Infinity;
    for (; end < items.length; ++end) {
      const next = area + items[end].value * scale;
      const thick = next / side;
      const ratio = Math.max(items[first].value * scale / thick / thick, thick * thick / (items[end].value * scale));
      if (ratio > worst) break;
      worst = ratio;
      area = next;
    }
    const thick = end === items.length ? Math.max(w, h) : area / side;   // the last row takes what rounding left
    let at = 0;
    for (let i = first; i < end; ++i) {
      const long = items[i].value * scale / area * side;
      out.push(w >= h ? { index: items[i].index, x, y: y + at, w: thick, h: long } : { index: items[i].index, x: x + at, y, w: long, h: thick });
      at += long;
    }
    if (w >= h) { x += thick; w -= thick; } else { y += thick; h -= thick; }
    first = end;
  }
  return out;
}
