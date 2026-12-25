// treemap.hpp — squarified treemap layout (TDD 13). Pure geometry over an epoch: it turns a
// subtree into a flat list of rectangles a shell can draw. No rendering here, so it is
// unit-testable without a GUI and shared by every shell (ADR-2).
#pragma once

#include "wtng/file_store.hpp"

#include <vector>

namespace wtng {

// One drawable tile. Coordinates are in the caller's units (e.g. pixels), origin top-left.
struct TreemapRect {
    float         x, y, w, h;
    NodeId        node;
    std::uint16_t depth;     // 1 = a child of the layout root
    bool          is_dir;
};

// Lay out `root`'s subtree into the rectangle [0,width] x [0,height] using the squarified
// algorithm (Bruls/Huizing/van Wijk), weighting tiles by subtree logical size. Recurses into
// directories until `max_depth`, a tile gets too small (< min_side on a side), or a leaf is
// reached — emitting one terminal tile per stopping point. Terminal tiles exactly tile the
// area, so their areas are proportional to the nodes' sizes (TDD 13 §1).
// If `root` has more children than `max_rects` allows, the largest get tiles and one tile, whose
// node is `root` itself, stands for the rest.
std::vector<TreemapRect> build_treemap(const FileStoreEpoch& epoch, NodeId root,
                                       float width, float height,
                                       int max_depth = 8, float min_side = 3.0f,
                                       std::size_t max_rects = 20000);

// The arrow keys: the tile on that side of tile `from`, next to its middle if there is one. `from` itself at the edge.
enum class Side { Left, Right, Up, Down };
std::size_t next_tile(const std::vector<TreemapRect>& tiles, std::size_t from, Side side);

// The same layout for a plain list, for values that are not sizes, such as growth. Largest first gives
// the best shapes. One rectangle for each value, in the same order; empty for a value of 0 or less.
struct PlainRect { double x = 0, y = 0, w = 0, h = 0; };
std::vector<PlainRect> lay_out(const std::vector<double>& values, double width, double height);

} // namespace wtng
