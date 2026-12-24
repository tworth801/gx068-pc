// Draws a VideoState with the graphics card.
#pragma once
#include "video_state.h"
namespace gpu {
bool init();                              // needs a current OpenGL 3.3 context; false = use the CPU picture instead
void load_graphics();                     // after a ROM was loaded
void upload(const ax::VideoState &v);     // new frame: builds the native-size picture
unsigned native_picture();                // RGBA8 texture, (288 + 2*extra) x 224, equal to the CPU picture
void read_native(uint32_t *rgb);          // for tests
struct Look { int lines = 0, crt = 0, glow = 0; }; // glow 0 off, 1 subtle, 2 strong
// Draws the finished picture into the currently bound framebuffer.
void present(const Look &l, int x, int y, int w, int h);
}
