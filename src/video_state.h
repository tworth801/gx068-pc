// Everything a renderer needs to draw one frame, copied out of the emulated video chips.
// Filled read-only at the start of vertical blanking; drawing from it can never influence the game.
#pragma once
#include <cstdint>
#include <vector>
namespace ax {
struct SpriteCell {            // one 16x16 graphic of a (possibly bigger) sprite; list is front to back
    int16_t x0, y0, x1, y1;    // clipped rectangle on the picture, x1/y1 exclusive
    int16_t x, y, w, h;        // unclipped position and zoomed size
    uint16_t code; uint8_t col, rank; // rank 0 = in front of all scenery layers ... 3 = behind all of them
    uint8_t flags, glow;       // glow: 0 none, 1 potion, 2 fire
    uint16_t pad;
};
enum { CELL_FX = 1, CELL_FY = 2, CELL_SHADOW = 4 };
constexpr int VRAM_PAGES = 17;
struct Tile { uint16_t in_view, margin, margin_ok, pad; }; // video RAM word, word to use outside the original window
struct VideoState {
    int extra = 0; bool black_margins = false;
    Tile tiles[VRAM_PAGES * 2048];
    int page_layer[16]; int assoc;
    int cbase[4], tbank[4], lay[3];     // lay: scenery layers from back to front
    struct { int rs, rn, cs, cn, dx, dy, mode, line_base, view, board; } layer[4]; // board: ends at the original window
    uint32_t pal[2][2048];              // normal and shadowed, 0xAABBGGRR
    std::vector<SpriteCell> cells;
};
}
