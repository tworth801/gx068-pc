// Asterix (Konami GX068) hardware core. Loads the user's own ROM zip; contains no game data.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "video_state.h"
namespace ax {
constexpr int NATIVE_W = 288, H = 224, MAX_EXTRA = 64, MAX_W = NATIVE_W + 2 * MAX_EXTRA;
constexpr double FPS = 6000000.0 / (384 * 262);
constexpr int AUDIO_RATE = 62500;
// input bits per player (active high here)
enum { LEFT = 1, RIGHT = 2, UP = 4, DOWN = 8, B1 = 16, B2 = 32, START = 128 };
struct Input { uint8_t p[2] = {0, 0}; bool coin[2] = {false, false}; bool service = false, test = false; };

bool load_roms(const std::string &zip, std::string &err);
void reset();
// Runs one video frame. rgb = 0xAABBGGRR pixels, (NATIVE_W + 2*extra) * H. Appends stereo s16 audio.
// rgb and snap may both be null: the frame is then emulated but not drawn.
void run_frame(const Input &in, int extra, uint32_t *rgb, std::vector<int16_t> &audio, VideoState *snap = nullptr);
const std::vector<uint8_t> &tile_pixels();   // 8x8 tiles, one byte per pixel
const std::vector<uint8_t> &sprite_pixels(); // 16x16 cells, one byte per pixel
std::vector<uint8_t> save_state();
bool load_state(const std::vector<uint8_t> &);
uint8_t *nvram();              // 128 bytes
// Operator settings, stored in the EEPROM exactly like the game's own service menu does (read at boot).
enum { OPT_FREE_PLAY = 0x12, OPT_LIVES = 0x17, OPT_DIFFICULTY = 0x18, OPT_MONO = 0x1a, OPT_ATTRACT_SOUND = 0x1b, OPT_CONTINUE_LIMIT = 0x1d };
void set_option(int off, uint8_t v);
uint8_t get_option(int off);
void factory_nvram();
void keep_lives(int n);        // tops up the life counters of players who are in the game
bool in_level();
uint8_t *work_ram();           // 0x8000 bytes, big endian, mapped at 0x100000
uint8_t *prog_rom();           // 0x100000 bytes
uint16_t *sprite_ram();        // 0x400 words
uint16_t *tile_ram();          // 16 pages * 0x1000 words
uint16_t *tile_regs();
int program_id();              // CRC of the first program ROM
void render_only(int extra, uint32_t *rgb, VideoState *snap = nullptr); // for tests: draw the current state again
int view_shift();
extern int debug_layers;       // bitmask, default all
extern void (*on_write)(uint32_t addr, uint8_t v, uint32_t pc);
}
