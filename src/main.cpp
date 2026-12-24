// GX068-PC front end: SDL2 + OpenGL 3.3 + Dear ImGui
#include "machine.h"
#include <SDL.h>
#include "gl.h"
#include "render_gpu.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl2.h"
#include "miniz.h"
#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
// Ask laptops with two GPUs to use the fast one (RTX 4060 instead of the integrated chip)
extern "C" {
__declspec(dllexport) DWORD NvOptimusEnablement = 1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}
#endif
namespace fs = std::filesystem;

// ------------------------------------------------------------------ CPU picture on screen
static const char *VS = "#version 330 core\nout vec2 uv; void main(){ vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2); uv=vec2(p.x,1.0-p.y); gl_Position=vec4(p*2.0-1.0,0,1);}";
static const char *FS = R"(#version 330 core
in vec2 uv; out vec4 o; uniform sampler2D t; uniform vec2 src; uniform vec2 dst; uniform int mode;
vec3 px(ivec2 p){ return texelFetch(t, clamp(p, ivec2(0), ivec2(src)-1), 0).rgb; }
vec3 sharp(vec2 c){ vec2 p=c*src, s=max(floor(dst/src),vec2(1.0)), f=fract(p)-0.5, r=0.5-0.5/s;
  vec2 q=(f-clamp(f,-r,r))*s+0.5; return texture(t,(floor(p)+q)/src).rgb; }
bool eq(vec3 a, vec3 b){ return all(lessThan(abs(a-b), vec3(0.02))); }
float d(vec3 a, vec3 b){ vec3 e=abs(a-b); return dot(e, vec3(0.30,0.59,0.11)); }
// Edge-directed smoothing: rounds diagonal steps, leaves flat areas and straight edges alone.
vec3 smoothed(vec2 c){
  vec2 p=c*src; ivec2 i=ivec2(floor(p)); vec2 f=fract(p); vec3 E=px(i);
  ivec2 s=ivec2(f.x<0.5?-1:1, f.y<0.5?-1:1); vec2 q=vec2(f.x<0.5?1.0-f.x:f.x, f.y<0.5?1.0-f.y:f.y); // q: 0.5..1 towards the corner
  vec3 H=px(i+ivec2(s.x,0)), V=px(i+ivec2(0,s.y)), D=px(i+s), HO=px(i+ivec2(-s.x,s.y)), VO=px(i+ivec2(s.x,-s.y));
  float along=d(H,V)*4.0+d(E,HO)+d(E,VO), across=d(E,D)*4.0+d(H,px(i+ivec2(2*s.x,s.y)))*0.0+d(V,px(i+ivec2(0,2*s.y)))+d(H,px(i+ivec2(2*s.x,0)));
  if (along < across && !eq(E,H) && !eq(E,V)) { float w=fwidth(p.x)*0.75; float k=smoothstep(1.5-w,1.5+w,q.x+q.y); vec3 n=d(E,H)<d(E,V)?H:V; return mix(E,n,k); }
  return E; }
void main(){ vec3 c;
  if(mode==0) c=sharp(uv); else if(mode==1) c=smoothed(uv); else if(mode==2) c=texture(t,uv).rgb;
  else { c=sharp(uv); c=pow(c,vec3(2.2)); float y=fract(uv.y*src.y)-0.5; float l=dot(c,vec3(0.3,0.59,0.11));
    float k=dst.y/src.y>=3.0 ? exp(-y*y*mix(9.0,4.0,l)) : 0.9; c*=k*1.25; int m=int(gl_FragCoord.x)%3; 
    if(dst.y/src.y>=4.0) c*=vec3(m==0?1.08:0.94,m==1?1.08:0.94,m==2?1.08:0.94); c=pow(clamp(c,0.0,1.0),vec3(1.0/2.2)); }
  o=vec4(c,1); })";

// ------------------------------------------------------------------ settings
enum { F_SHARP, F_LINES, F_SOFT, F_CRT, F_LINES_CRT };
struct Config {
    int fullscreen = 1, res = 0, aspect = 0, filter = 1, glow = 1, renderer = 0, vsync = 1, volume = 80, show_fps = 0;
    int inf_lives = 1, no_continue_limit = 1, free_play = 1, lives = 3, difficulty = 4, stereo = 1, attract_sound = 1;
    int swap_buttons = 0, skip_test = 1, deadzone = 40;
    std::string rom;
} cfg;
static const struct { const char *name; int w, h; } RES[] = {{"Automatic (display)", 0, 0}, {"1280 x 720 (HD)", 1280, 720}, {"1600 x 900", 1600, 900},
    {"1920 x 1080 (Full HD)", 1920, 1080}, {"1920 x 1200", 1920, 1200}, {"2560 x 1440 (QHD)", 2560, 1440}, {"2560 x 1600", 2560, 1600}, {"3840 x 2160 (4K)", 3840, 2160}};
static fs::path base_dir, data_dir; // program folder; where settings and saves go (the same folder, unless a launcher gives another one)
#define FIELDS(X) X(fullscreen) X(res) X(aspect) X(filter) X(glow) X(renderer) X(vsync) X(volume) X(show_fps) X(inf_lives) X(no_continue_limit) X(free_play) X(lives) X(difficulty) \
    X(stereo) X(attract_sound) X(swap_buttons) X(skip_test) X(deadzone)
static void save_cfg() {
    std::ofstream f(data_dir / "settings.ini");
#define X(n) f << #n << "=" << cfg.n << "\n";
    FIELDS(X)
#undef X
    f << "rom=" << cfg.rom << "\n";
}
static void take_over_old_files() { // earlier versions used Dutch names; never overwrites newer files
    std::error_code ec; auto mv = [&](fs::path a, fs::path b) { if (fs::exists(base_dir / a, ec) && !fs::exists(base_dir / b, ec)) fs::rename(base_dir / a, base_dir / b, ec); };
    mv("instellingen.ini", "settings.ini"); mv("opslag", "saves"); mv(fs::path("saves") / "snelopslag.sav", fs::path("saves") / "quicksave.sav");
}
static void load_cfg() {
    std::ifstream f(data_dir / "settings.ini"); std::string l; bool older = f.good() && data_dir == base_dir;
    while (std::getline(f, l)) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        size_t e = l.find('='); if (e == std::string::npos) continue;
        std::string k = l.substr(0, e), v = l.substr(e + 1);
#define X(n) if (k == #n) cfg.n = atoi(v.c_str());
        FIELDS(X)
#undef X
        if (k == "glow") older = false;
        if (k == "rom") cfg.rom = v;
    }
    if (older && cfg.filter == 0) cfg.filter = F_LINES; // settings from before the comic lines existed: start with the new look
    cfg.res = std::clamp(cfg.res, 0, (int)std::size(RES) - 1); cfg.aspect = std::clamp(cfg.aspect, 0, 2); cfg.filter = std::clamp(cfg.filter, 0, 4); cfg.glow = std::clamp(cfg.glow, 0, 2); cfg.renderer = std::clamp(cfg.renderer, 0, 1);
    cfg.volume = std::clamp(cfg.volume, 0, 100); cfg.lives = std::clamp(cfg.lives, 1, 5); cfg.difficulty = std::clamp(cfg.difficulty, 0, 7); cfg.deadzone = std::clamp(cfg.deadzone, 10, 90);
}

// ------------------------------------------------------------------ state
static SDL_Window *win; static SDL_AudioDeviceID adev; static SDL_AudioStream *astream;
static SDL_GameController *pads[2]; static bool menu, running, quit; static std::string message; static uint32_t message_until;
static std::vector<uint32_t> pixels(ax::MAX_W *ax::H); static int cur_extra, coin_pulse[2];
static void toast(const std::string &m) { message = m; message_until = SDL_GetTicks() + 2500; }
static bool gpu_ok; static ax::VideoState frame; static bool frame_new; // the picture as drawn by the graphics card
static bool on_gpu() { return gpu_ok && !cfg.renderer; }
static int extra_for() { return cfg.aspect == 0 ? 48 : cfg.aspect == 1 ? 28 : 0; }

static fs::path nv_path() { return data_dir / "saves" / "asterix.nv"; }
static void write_nv() {
    if (!running) return;
    std::error_code ec; fs::create_directories(data_dir / "saves", ec);
    std::ofstream(nv_path(), std::ios::binary).write((char *)ax::nvram(), 128);
}
static std::array<int, 6> applied; // options that only count after a restart
static std::array<int, 6> wanted() { return {cfg.free_play, cfg.no_continue_limit, cfg.lives, cfg.difficulty, cfg.stereo, cfg.attract_sound}; }
static bool pending() { return running && applied != wanted(); }
static void restart() {
    applied = wanted();
    ax::set_option(ax::OPT_FREE_PLAY, cfg.free_play); ax::set_option(ax::OPT_CONTINUE_LIMIT, !cfg.no_continue_limit);
    ax::set_option(ax::OPT_LIVES, cfg.lives); ax::set_option(ax::OPT_DIFFICULTY, cfg.difficulty);
    ax::set_option(ax::OPT_MONO, !cfg.stereo); ax::set_option(ax::OPT_ATTRACT_SOUND, cfg.attract_sound);
    ax::reset();
    if (cfg.skip_test) { std::vector<int16_t> a; for (int i = 0; i < 640; i++) { a.clear(); ax::run_frame({}, 0, nullptr, a); } }
    if (astream) SDL_AudioStreamClear(astream);
}
static bool open_rom(const std::string &p, std::string &err) {
    if (running) write_nv();
    if (!ax::load_roms(p, err)) return false;
    cfg.rom = p; running = true; if (gpu_ok) gpu::load_graphics();
    std::ifstream f(nv_path(), std::ios::binary); char b[128];
    if (f.read(b, 128)) {
        memcpy(ax::nvram(), b, 128); uint8_t *n = ax::nvram();
        if ((n[0] ^ n[2]) != 0xff || (n[1] ^ n[3]) != 0xff) ax::factory_nvram();
    }
    restart(); save_cfg(); return true;
}
static std::string pick_rom() {
#ifdef _WIN32
    wchar_t b[2048] = L""; OPENFILENAMEW o{}; o.lStructSize = sizeof o; o.lpstrFilter = L"Asterix ROM (*.zip)\0*.zip\0"; o.lpstrFile = b; o.nMaxFile = 2048;
    o.lpstrTitle = L"Choose your asterix.zip"; o.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&o)) return fs::path(b).u8string();
#endif
    return "";
}
static void state_io(bool save) {
    if (!running) return;
    fs::path p = data_dir / "saves" / "quicksave.sav"; std::error_code ec; fs::create_directories(p.parent_path(), ec);
    if (save) { auto d = ax::save_state(); std::ofstream f(p, std::ios::binary); f.write((char *)d.data(), d.size()); f.close(); toast(f ? "Game saved (F8 = load)" : "Saving failed"); }
    else { std::ifstream f(p, std::ios::binary); std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), {}); toast(ax::load_state(d) ? "Game loaded" : "No usable saved game found"); }
}
static void apply_window() {
    SDL_DisplayMode dm; int di = std::max(0, SDL_GetWindowDisplayIndex(win)); SDL_GetDesktopDisplayMode(di, &dm);
    if (cfg.fullscreen) SDL_SetWindowFullscreen(win, SDL_WINDOW_FULLSCREEN_DESKTOP);
    else {
        SDL_SetWindowFullscreen(win, 0); SDL_Rect u; SDL_GetDisplayUsableBounds(di, &u);
        int w = RES[cfg.res].w ? RES[cfg.res].w : 1280, h = RES[cfg.res].h ? RES[cfg.res].h : 720;
        float k = std::min({1.f, (float)u.w / w, (float)(u.h - 32) / h});
        SDL_SetWindowSize(win, (int)(w * k), (int)(h * k)); SDL_SetWindowPosition(win, SDL_WINDOWPOS_CENTERED_DISPLAY(di), SDL_WINDOWPOS_CENTERED_DISPLAY(di));
    }
    if (SDL_GL_SetSwapInterval(cfg.vsync ? 1 : 0) != 0) SDL_GL_SetSwapInterval(0);
}
static void scan_pads() {
    for (auto &p : pads) if (p && !SDL_GameControllerGetAttached(p)) { SDL_GameControllerClose(p); p = nullptr; }
    for (int i = 0; i < SDL_NumJoysticks(); i++) {
        if (!SDL_IsGameController(i)) continue;
        SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(i); bool used = false;
        for (auto p : pads) if (p && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(p)) == id) used = true;
        if (used) continue;
        for (int k = 0; k < 2; k++) if (!pads[k]) { pads[k] = SDL_GameControllerOpen(i); if (pads[k]) toast("Controller " + std::to_string(k + 1) + ": " + SDL_GameControllerName(pads[k])); break; }
    }
}
static bool block_input; // buttons used in the menu must be released before the game sees them
static ax::Input read_input() {
    ax::Input in; const Uint8 *k = SDL_GetKeyboardState(nullptr);
    static const int K[2][7] = {{SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT, SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_Z, SDL_SCANCODE_X, SDL_SCANCODE_1},
                                {SDL_SCANCODE_A, SDL_SCANCODE_D, SDL_SCANCODE_W, SDL_SCANCODE_S, SDL_SCANCODE_G, SDL_SCANCODE_H, SDL_SCANCODE_2}};
    static const int BIT[7] = {ax::LEFT, ax::RIGHT, ax::UP, ax::DOWN, ax::B1, ax::B2, ax::START};
    static bool prev_coin[2];
    for (int p = 0; p < 2; p++) {
        int v = 0; for (int i = 0; i < 7; i++) if (k[K[p][i]]) v |= BIT[i];
        bool coin = k[p ? SDL_SCANCODE_6 : SDL_SCANCODE_5];
        if (auto g = pads[p]) {
            auto b = [&](SDL_GameControllerButton q) { return SDL_GameControllerGetButton(g, q) != 0; };
            int dz = cfg.deadzone * 32767 / 100, x = SDL_GameControllerGetAxis(g, SDL_CONTROLLER_AXIS_LEFTX), y = SDL_GameControllerGetAxis(g, SDL_CONTROLLER_AXIS_LEFTY);
            if (b(SDL_CONTROLLER_BUTTON_DPAD_LEFT) || x < -dz) v |= ax::LEFT;
            if (b(SDL_CONTROLLER_BUTTON_DPAD_RIGHT) || x > dz) v |= ax::RIGHT;
            if (b(SDL_CONTROLLER_BUTTON_DPAD_UP) || y < -dz) v |= ax::UP;
            if (b(SDL_CONTROLLER_BUTTON_DPAD_DOWN) || y > dz) v |= ax::DOWN;
            bool one = b(SDL_CONTROLLER_BUTTON_X) || b(SDL_CONTROLLER_BUTTON_B), two = b(SDL_CONTROLLER_BUTTON_A) || b(SDL_CONTROLLER_BUTTON_Y);
            if (cfg.swap_buttons) std::swap(one, two);
            if (one) v |= ax::B1;
            if (two) v |= ax::B2;
            bool st = b(SDL_CONTROLLER_BUTTON_START), bk = b(SDL_CONTROLLER_BUTTON_BACK);
            if (st && !bk) v |= ax::START;
            if (bk && !st) coin = true;
        }
        if ((v & 3) == 3) v &= ~3; // a real joystick cannot press opposite directions
        if ((v & 12) == 12) v &= ~12;
        if (coin && !prev_coin[p]) coin_pulse[p] = 6; // the game rejects coins held too long
        prev_coin[p] = coin; in.coin[p] = coin_pulse[p] > 0; if (coin_pulse[p]) coin_pulse[p]--;
        in.p[p] = (uint8_t)v;
    }
    in.test = k[SDL_SCANCODE_F2]; in.service = k[SDL_SCANCODE_9];
    if (block_input) { if (in.p[0] | in.p[1] | in.coin[0] | in.coin[1]) return {}; block_input = false; }
    return in;
}

// ------------------------------------------------------------------ F1 menu
// One page with name on the left and value on the right.
struct Item { const char *name; std::function<std::string()> value; std::function<void(int)> change; const char *help; bool gap = false, sure = false; };
static std::vector<Item> items, start_items; static int sel, sure_item = -1; static std::string rom_error, gpu_name;
static ImFont *font_normal, *font_bold; static bool nice_font;
static struct { float x, y, w, h, k; std::vector<float> row; float row_h; } panel;
static std::vector<Item> &list() { return menu ? items : start_items; }
static void set_menu(bool on) {
    if (on && !menu) { sel = 0; message_until = 0; }
    menu = on; sure_item = -1; block_input = true; if (!on) save_cfg();
    if (astream) SDL_AudioStreamClear(astream);
    SDL_ShowCursor(on || !cfg.fullscreen ? SDL_ENABLE : SDL_DISABLE);
}
static std::string yn(int v) { return v ? "On" : "Off"; }
static std::function<void(int)> cyc(int &v, int lo, int hi, std::function<void()> after = {}) {
    return [&v, lo, hi, after](int d) { v += d ? d : 1; if (v > hi) v = lo; if (v < lo) v = hi; if (after) after(); };
}
static std::function<void(int)> act(std::function<void()> f) { return [f](int d) { if (!d) f(); }; }
static void choose_rom() { auto p = pick_rom(); if (p.empty()) return; rom_error.clear(); if (open_rom(p, rom_error)) set_menu(false); else toast(rom_error); }
static void build_menu() {
    static const char *const AS[] = {"Widescreen 16:9", "Widescreen 16:10", "Original 4:3"}, *const FL[] = {"Sharp pixels (original)", "Comic lines", "Soft", "CRT tube", "Comic lines + CRT"}, *const GL[] = {"Off", "Subtle", "Strong"};
    static const char *const DI[] = {"very easy", "easy", "fairly easy", "medium", "a bit harder", "hard", "very hard", "hardest"};
    const char *later = "Takes effect after \"Restart game\".";
    items = {
        {"Resume game", nullptr, act([] { set_menu(false); }), "Back to the game."},
        {"Infinite lives", [] { return yn(cfg.inf_lives); }, cyc(cfg.inf_lives, 0, 1), "Cheat for players 1 and 2. Works immediately.", true},
        {"Unlimited continues", [] { return yn(cfg.no_continue_limit); }, cyc(cfg.no_continue_limit, 0, 1), later},
        {"Free Play (no coins needed)", [] { return yn(cfg.free_play); }, cyc(cfg.free_play, 0, 1), later},
        {"Lives per credit", [] { return std::to_string(cfg.lives); }, cyc(cfg.lives, 1, 5), later},
        {"Difficulty", [] { return std::to_string(cfg.difficulty + 1) + " - " + DI[cfg.difficulty]; }, cyc(cfg.difficulty, 0, 7), later},
        {"Resolution", [] { return std::string(RES[cfg.res].name); }, cyc(cfg.res, 0, (int)std::size(RES) - 1, apply_window), "Up to 4K. Automatic follows your display.", true},
        {"Full screen", [] { return yn(cfg.fullscreen); }, cyc(cfg.fullscreen, 0, 1, apply_window), "Also with F11 or Alt+Enter."},
        {"Aspect ratio", [] { return std::string(AS[cfg.aspect]); }, cyc(cfg.aspect, 0, 2), "Widescreen really shows more of the level."},
        {"Picture filter", [] { return std::string(FL[cfg.filter]); }, cyc(cfg.filter, 0, 4), "Comic lines: clean, smooth outlines at high resolution."},
        {"Glow", [] { return on_gpu() ? std::string(GL[cfg.glow]) : "Graphics card only"; }, cyc(cfg.glow, 0, 2), "Magic potion and fire give off light. The rest of the picture stays the same."},
        {"Renderer", [] { return std::string(!gpu_ok ? "Processor" : cfg.renderer ? "Processor (fallback)" : "Graphics card"); }, [](int) { if (gpu_ok) { cfg.renderer ^= 1; ax::render_only(cur_extra, pixels.data(), &frame); frame_new = true; } else toast("This graphics card cannot do that"); }, "Choose the processor if the picture is wrong or stutters."},
        {"VSync", [] { return yn(cfg.vsync); }, cyc(cfg.vsync, 0, 1, apply_window), "Prevents tearing."},
        {"Frame counter", [] { return yn(cfg.show_fps); }, cyc(cfg.show_fps, 0, 1), "Shows the number of frames per second."},
        {"Volume", [] { return std::to_string(cfg.volume) + "%"; }, [](int d) { cfg.volume = std::clamp(cfg.volume + 5 * d, 0, 100); }, "Left is quieter, right is louder.", true},
        {"Stereo", [] { return yn(cfg.stereo); }, cyc(cfg.stereo, 0, 1), later},
        {"Sound during the demo", [] { return yn(cfg.attract_sound); }, cyc(cfg.attract_sound, 0, 1), later},
        {"Punch / jump", [] { return std::string(cfg.swap_buttons ? "A or Y / X or B" : "X or B / A or Y"); }, cyc(cfg.swap_buttons, 0, 1), "Which Xbox controller buttons punch and jump.", true},
        {"Stick dead zone", [] { return std::to_string(cfg.deadzone) + "%"; }, [](int d) { cfg.deadzone = std::clamp(cfg.deadzone + 5 * d, 10, 90); }, "Higher: you have to push the stick further."},
        {"Swap controllers 1 and 2", nullptr, act([] { std::swap(pads[0], pads[1]); toast("Controllers swapped"); }), "Swap who is player 1 and player 2."},
        {"Skip the arcade self-test", [] { return yn(cfg.skip_test); }, cyc(cfg.skip_test, 0, 1), "The game starts up faster."},
        {"Save game", nullptr, act([] { state_io(true); set_menu(false); }), "Saves exactly where you are now. Also with F5.", true},
        {"Load game", nullptr, act([] { state_io(false); set_menu(false); }), "Back to the last saved moment. Also with F8."},
        {"Choose another ROM", nullptr, act(choose_rom), "Opens a Windows dialog (mouse or keyboard)."},
        {"Restart game", nullptr, act([] { restart(); set_menu(false); }), "Starts again from the title screen.", true, true},
        {"Quit", nullptr, act([] { quit = true; }), "Closes the program. Your settings are kept.", false, true}};
    start_items = {{"Choose ROM", nullptr, act(choose_rom), "Or put your asterix.zip next to this program, or drop it on this window."},
                   {"Quit", nullptr, act([] { quit = true; }), "Closes the program."}};
}
enum { M_UP, M_DOWN, M_LEFT, M_RIGHT, M_OK, M_BACK };
static void menu_key(int k) {
    auto &l = list(); int n = (int)l.size(); block_input = true; if (sel >= n) sel = 0;
    if (k == M_UP || k == M_DOWN) { sel = (sel + (k == M_UP ? n - 1 : 1)) % n; sure_item = -1; }
    else if (k == M_BACK) { if (menu) set_menu(false); }
    else {
        if (k == M_OK && l[sel].sure && sure_item != sel) { sure_item = sel; return; }
        auto f = l[sel].change; f(k == M_LEFT ? -1 : k == M_RIGHT ? 1 : 0);
    }
}
static void menu_pads() { // D-pad or stick moves and changes, A picks, B closes; View + Menu toggles
    static bool combo[2]; static int prev[2]; static Uint32 next[2];
    for (int i = 0; i < 2; i++) {
        auto g = pads[i]; if (!g) { prev[i] = 0; combo[i] = false; continue; }
        auto b = [&](SDL_GameControllerButton q) { return SDL_GameControllerGetButton(g, q) != 0; };
        int x = SDL_GameControllerGetAxis(g, SDL_CONTROLLER_AXIS_LEFTX), y = SDL_GameControllerGetAxis(g, SDL_CONTROLLER_AXIS_LEFTY), T = 16000;
        if (abs(x) > abs(y)) y = 0; else x = 0; // a diagonal push must not move and change at once
        bool st = b(SDL_CONTROLLER_BUTTON_START), bk = b(SDL_CONTROLLER_BUTTON_BACK);
        if (st && bk) { if (!combo[i] && running) set_menu(!menu); combo[i] = true; } else if (!st && !bk) combo[i] = false;
        int now = (b(SDL_CONTROLLER_BUTTON_DPAD_UP) || y < -T) << M_UP | (b(SDL_CONTROLLER_BUTTON_DPAD_DOWN) || y > T) << M_DOWN | (b(SDL_CONTROLLER_BUTTON_DPAD_LEFT) || x < -T) << M_LEFT |
                  (b(SDL_CONTROLLER_BUTTON_DPAD_RIGHT) || x > T) << M_RIGHT | b(SDL_CONTROLLER_BUTTON_A) << M_OK | b(SDL_CONTROLLER_BUTTON_B) << M_BACK;
        int press = now & ~prev[i]; Uint32 t = SDL_GetTicks();
        if (press & 15) next[i] = t + 400; else if ((now & 15) && SDL_TICKS_PASSED(t, next[i])) { press |= now & 15; next[i] = t + 100; }
        prev[i] = now; if (!menu && running) continue;
        for (int q = 0; q < 6; q++) if (press >> q & 1) { menu_key(q); if (running && !menu) break; }
    }
}
static int row_at(float x, float y) {
    if (x < panel.x || x >= panel.x + panel.w) return -1;
    for (int i = 0; i < (int)panel.row.size(); i++) if (y >= panel.row[i] && y < panel.row[i] + panel.row_h) return i;
    return -1;
}
static void load_fonts() {
    ImGuiIO &io = ImGui::GetIO(); std::string dir = "/usr/share/fonts/truetype/dejavu/"; const char *n = "DejaVuSans.ttf", *b = "DejaVuSans-Bold.ttf";
#ifdef _WIN32
    char w[MAX_PATH] = ""; GetWindowsDirectoryA(w, MAX_PATH); dir = std::string(w) + "\\Fonts\\"; n = "segoeui.ttf"; b = "segoeuib.ttf";
#endif
    std::error_code ec; font_normal = font_bold = io.Fonts->AddFontDefault();
    if (fs::exists(dir + n, ec) && fs::exists(dir + b, ec)) {
        ImFont *f = io.Fonts->AddFontFromFileTTF((dir + n).c_str()), *g = io.Fonts->AddFontFromFileTTF((dir + b).c_str());
        if (f && g) { font_normal = f; font_bold = g; nice_font = true; }
    }
}
static void draw_menu(int sw, int sh) { // the list itself, or the small start list when there is no ROM yet
    auto &l = list(); if (sel >= (int)l.size()) sel = 0;
    int gaps = 0; for (auto &i : l) gaps += i.gap;
    float k = std::max(.5f, std::min({sw / 960.f, sh / 720.f, sh / (52 + l.size() * 22 + gaps * 6 + 78 + 12.f)}));
    auto &p = panel; p.k = k; p.row_h = 22 * k; p.w = 700 * k; float top = 52 * k, gap = 6 * k; p.h = top + l.size() * p.row_h + gaps * gap + 78 * k;
    p.x = floorf((sw - p.w) / 2); p.y = std::max(0.f, floorf((sh - p.h) / 2)); p.row.clear();
    ImDrawList *d = ImGui::GetBackgroundDrawList(); float m = 26 * k;
    auto put = [&](float x, float y, float h, const std::string &s, ImFont *f, float px, ImU32 c, int align) { // align 0 left, 1 right, 2 centre
        ImVec2 z = f->CalcTextSizeA(px * k, 1e9f, 0, s.c_str()); if (align) x -= align == 1 ? z.x : z.x / 2;
        d->AddText(f, px * k, {floorf(x), floorf(y + (h - z.y) / 2)}, c, s.c_str());
    };
    d->AddRectFilled({0, 0}, {(float)sw, (float)sh}, IM_COL32(0, 0, 0, 120));
    d->AddRectFilled({p.x, p.y}, {p.x + p.w, p.y + p.h}, IM_COL32(18, 20, 28, 236)); d->AddRectFilled({p.x, p.y}, {p.x + p.w, p.y + 4 * k}, IM_COL32(200, 40, 32, 255));
    put(p.x + m, p.y + 6 * k, top - 8 * k, menu ? "Settings" : "GX068-PC", font_bold, 26, IM_COL32(255, 255, 255, 255), 0);
    float y = p.y + top; std::string lq = nice_font ? "\xe2\x80\xb9  " : "<  ", rq = nice_font ? "  \xe2\x80\xba" : "  >";
    for (int i = 0; i < (int)l.size(); i++) {
        if (l[i].gap) { d->AddRectFilled({p.x + m, y + gap / 2}, {p.x + p.w - m, y + gap / 2 + std::max(1.f, floorf(k))}, IM_COL32(52, 56, 70, 255)); y += gap; }
        p.row.push_back(y); bool s = i == sel; ImFont *f = s ? font_bold : font_normal; ImU32 white = IM_COL32(255, 255, 255, 255);
        if (s) d->AddRectFilled({p.x + m / 2, y}, {p.x + p.w - m / 2, y + p.row_h}, IM_COL32(150, 32, 28, 255));
        put(p.x + m, y, p.row_h, l[i].name, f, 16, s ? white : IM_COL32(205, 208, 216, 255), 0);
        std::string v = l[i].value ? l[i].value() : sure_item == i ? "Are you sure? Choose again" : "";
        if (s && l[i].value) v = lq + v + rq;
        if (!v.empty()) put(p.x + p.w - m, y, p.row_h, v, f, 16, s ? white : IM_COL32(255, 200, 90, 255), 1);
        y += p.row_h;
    }
    y += 6 * k; float h = 22 * k; ImU32 gold = IM_COL32(255, 200, 90, 255), grey = IM_COL32(150, 155, 168, 255);
    if (!menu && !rom_error.empty()) put(p.x + m, y, h, rom_error, font_normal, 14, IM_COL32(255, 120, 100, 255), 0); else put(p.x + m, y, h, SDL_GetTicks() < message_until ? message : l[sel].help, font_normal, 15, gold, 0);
    if (menu && pending()) put(p.x + p.w - m, p.y + 6 * k, top - 8 * k, "Restart the game for this change", font_normal, 15, gold, 1);
    put(p.x + m, y + h, h, menu ? "Controller: left/right changes, A selects, B closes.   Mouse: click.   Keyboard: arrows and Enter." : "Controller: A selects.   Mouse: click.   Keyboard: arrows and Enter.", font_normal, 14, grey, 0);
    int n = (pads[0] != nullptr) + (pads[1] != nullptr);
    put(p.x + m, y + 2 * h, h, gpu_name.substr(0, 48) + "   |   " + (n ? std::to_string(n) + (n == 1 ? " controller" : " controllers") : "no controller"), font_normal, 14, grey, 0);
}

int main(int argc, char **argv) {
    int test_frames = 0, test_menu = 0; bool no_gpu = false; std::string test_png, arg_rom, script;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--test" && i + 2 < argc) { test_frames = atoi(argv[i + 1]); test_png = argv[i + 2]; i += 2; }
        else if (a == "--test-menu") test_menu = 1;
        else if (a == "--no-gpu") no_gpu = true;
        else if (a == "--test-pad" && i + 1 < argc) script = argv[++i];
        else if (a == "--game" && i + 1 < argc) arg_rom = argv[++i]; else arg_rom = a;
    }
    SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2"); SDL_SetHint(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, "0");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0 && SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "GX068-PC", SDL_GetError(), nullptr); return 1;
    }
    if (char *b = SDL_GetBasePath()) { base_dir = fs::u8path(b); SDL_free(b); }
    data_dir = base_dir;
#ifdef _WIN32
    if (const wchar_t *d = _wgetenv(L"RECOMPLAUNCHER_DATA"); d && *d) data_dir = d;
#else
    if (const char *d = getenv("RECOMPLAUNCHER_DATA"); d && *d) data_dir = d;
#endif
    if (data_dir == base_dir) take_over_old_files(); else { std::error_code ec; fs::create_directories(data_dir, ec); }
    load_cfg();
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3); SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3); SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    win = SDL_CreateWindow("GX068-PC", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1280, 720, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    SDL_GLContext ctx = win ? SDL_GL_CreateContext(win) : nullptr;
    if (!ctx || !load_gl()) { SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "GX068-PC", "OpenGL 3.3 is not available. Please update your graphics driver.", win); return 1; }
    std::string gpu = (const char *)glGetString(GL_RENDERER); gpu_name = gpu.substr(0, gpu.find("/"));
    apply_window(); SDL_ShowCursor(cfg.fullscreen ? SDL_DISABLE : SDL_ENABLE);

    GLuint prog = make_program(VS, FS, "screen");
    if (!prog) { SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Shader", gl_error(), win); return 1; }
    gpu_ok = !no_gpu && gpu::init(); if (!gpu_ok) SDL_Log("GPU renderer: %s", gl_error());
    GLint u_src = pGetUniformLocation(prog, "src"), u_dst = pGetUniformLocation(prog, "dst"), u_mode = pGetUniformLocation(prog, "mode");
    GLuint vao, tex, fbo, ftex; pGenVertexArrays(1, &vao); glGenTextures(1, &tex); glGenTextures(1, &ftex); pGenFramebuffers(1, &fbo); int fw = 0, fh = 0, tw = 0;
    for (GLuint t : {tex, ftex}) { glBindTexture(GL_TEXTURE_2D, t); for (GLenum e : {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER}) glTexParameteri(GL_TEXTURE_2D, e, GL_LINEAR);
        for (GLenum e : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T}) glTexParameteri(GL_TEXTURE_2D, e, GL_CLAMP_TO_EDGE); }

    ImGui::CreateContext(); ImGuiIO &io = ImGui::GetIO(); io.IniFilename = nullptr; load_fonts(); build_menu();
    ImGui_ImplSDL2_InitForOpenGL(win, ctx); ImGui_ImplOpenGL3_Init("#version 330");

    SDL_AudioSpec want{}, have{}; want.freq = 48000; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = 512;
    adev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (adev) { astream = SDL_NewAudioStream(AUDIO_S16SYS, 2, ax::AUDIO_RATE, AUDIO_S16SYS, 2, have.freq); SDL_PauseAudioDevice(adev, 0); }
    // test aid: a virtual Xbox controller driven by a script, e.g. "60:+back,60:+start,70:-back,80:shot=a.png,90:quit"
    SDL_Joystick *vpad = nullptr; std::vector<std::pair<int, std::string>> steps_todo; int tick = 0; std::string shot;
    if (!script.empty()) {
        int vi = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, SDL_CONTROLLER_AXIS_MAX, SDL_CONTROLLER_BUTTON_MAX, 0); if (vi >= 0) vpad = SDL_JoystickOpen(vi);
        std::stringstream ss(script); std::string q; while (std::getline(ss, q, ',')) { size_t c = q.find(':'); if (c != std::string::npos) steps_todo.push_back({atoi(q.c_str()), q.substr(c + 1)}); }
    }
    scan_pads(); toast("F1 or View + Menu = settings");

    std::string &err = rom_error; std::vector<std::string> cand;
    if (!arg_rom.empty()) cand.push_back(arg_rom);
    for (auto q : {base_dir / "asterix.zip", base_dir / "roms" / "asterix.zip"}) if (fs::exists(q)) cand.push_back(q.u8string());
    if (!cfg.rom.empty()) cand.push_back(cfg.rom);
    for (auto &c : cand) if (open_rom(c, err)) break;

    double acc = 0, fps = 0; Uint64 last = SDL_GetPerformanceCounter(), fps_t = last; int fps_n = 0, total = 0, nv_tick = 0;
    std::vector<int16_t> au; if (test_menu) menu = true;
    if (running) err.clear();
    while (!quit) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
            case SDL_QUIT: quit = true; break;
            case SDL_CONTROLLERDEVICEADDED: case SDL_CONTROLLERDEVICEREMOVED: scan_pads(); break;
            case SDL_DROPFILE: if (!open_rom(e.drop.file, err)) toast(err); SDL_free(e.drop.file); break;
            case SDL_MOUSEMOTION: case SDL_MOUSEBUTTONDOWN: {
                if (!menu && running) break;
                bool click = e.type == SDL_MOUSEBUTTONDOWN;
                int r = row_at(click ? e.button.x : e.motion.x, click ? e.button.y : e.motion.y); if (r < 0) break;
                if (r != sel) { sel = r; sure_item = -1; }
                if (click) { bool left = e.button.button == SDL_BUTTON_LEFT, val = list()[r].value != nullptr; if (left) menu_key(val ? M_RIGHT : M_OK); else if (e.button.button == SDL_BUTTON_RIGHT && val) menu_key(M_LEFT); }
                break; }
            case SDL_KEYDOWN:
                if (menu || !running) {
                    auto s = e.key.keysym.sym; bool alt = e.key.keysym.mod & KMOD_ALT;
                    int c = s == SDLK_UP ? M_UP : s == SDLK_DOWN ? M_DOWN : s == SDLK_LEFT ? M_LEFT : s == SDLK_RIGHT ? M_RIGHT : (s == SDLK_RETURN && !alt) || s == SDLK_KP_ENTER || s == SDLK_SPACE ? M_OK : s == SDLK_BACKSPACE ? M_BACK : -1;
                    if (c >= 0) { if (!e.key.repeat || c <= M_RIGHT) menu_key(c); break; }
                }
                if (e.key.repeat) break;
                if (e.key.keysym.sym == SDLK_F1 || e.key.keysym.sym == SDLK_ESCAPE) { if (running) set_menu(!menu); }
                else if (e.key.keysym.sym == SDLK_F5) state_io(true);
                else if (e.key.keysym.sym == SDLK_F8) state_io(false);
                else if (e.key.keysym.sym == SDLK_F11 || (e.key.keysym.sym == SDLK_RETURN && (e.key.keysym.mod & KMOD_ALT))) { cfg.fullscreen ^= 1; apply_window(); save_cfg(); }
                break;
            }
        }
        for (auto &q : steps_todo) if (q.first == tick) {
            const std::string &c = q.second; if (c == "quit") quit = true; else if (c.rfind("shot=", 0) == 0) shot = c.substr(5);
            else if (c.rfind("lx=", 0) == 0) SDL_JoystickSetVirtualAxis(vpad, SDL_CONTROLLER_AXIS_LEFTX, (Sint16)atoi(c.c_str() + 3));
            else if (c.rfind("ly=", 0) == 0) SDL_JoystickSetVirtualAxis(vpad, SDL_CONTROLLER_AXIS_LEFTY, (Sint16)atoi(c.c_str() + 3));
            else if (c.size() > 1) { auto b = SDL_GameControllerGetButtonFromString(c.c_str() + 1); if (b != SDL_CONTROLLER_BUTTON_INVALID) SDL_JoystickSetVirtualButton(vpad, b, c[0] == '+'); }
        }
        tick++; if (vpad) SDL_GameControllerUpdate();
        menu_pads();

        // timing: the board runs at 59.64 Hz; on ~60 Hz screens with VSync one game frame is shown per refresh
        Uint64 now = SDL_GetPerformanceCounter(); double dt = (double)(now - last) / SDL_GetPerformanceFrequency(); last = now;
        SDL_DisplayMode dm{}; SDL_GetCurrentDisplayMode(std::max(0, SDL_GetWindowDisplayIndex(win)), &dm);
        acc = std::min(acc + dt * ax::FPS, 4.0); int steps = (int)acc; bool lock60 = cfg.vsync && dm.refresh_rate >= 59 && dm.refresh_rate <= 60 && !test_frames && script.empty();
        if (lock60 && dt < 1.5 / 60) { steps = dt > 0.008 ? 1 : steps; acc = 0; } else acc -= steps;
        if (test_frames || !script.empty()) steps = 1;
        int want_extra = extra_for();
        if (running && !menu) for (int i = 0; i < steps; i++) {
            if (cfg.inf_lives) ax::keep_lives(3);
            au.clear(); cur_extra = want_extra; { bool draw = i == steps - 1; ax::run_frame(read_input(), cur_extra, draw && !on_gpu() ? pixels.data() : nullptr, au, draw && on_gpu() ? &frame : nullptr); frame_new |= draw; }
            if (astream) {
                for (auto &v : au) v = (int16_t)std::clamp(v * cfg.volume * 2 / 100, -32768, 32767);
                double q = SDL_GetQueuedAudioSize(adev) / 4.0 / have.freq; // seconds buffered; aim for ~50 ms by dropping or repeating a few samples
                size_t n = au.size() / 2; int adj = q > 0.12 ? -(int)n : (int)((0.05 - q) * 0.3 * n);
                adj = q > 0.12 ? -(int)n : std::clamp(adj, -8, 8);
                if (adj < 0) au.resize((n + adj) * 2); else for (int k = 0; k < adj; k++) { au.push_back(au[n * 2 - 2]); au.push_back(au[n * 2 - 1]); }
                if (!au.empty()) SDL_AudioStreamPut(astream, au.data(), (int)au.size() * 2);
                static uint8_t buf[65536]; int g; while ((g = SDL_AudioStreamGet(astream, buf, sizeof buf)) > 0) SDL_QueueAudio(adev, buf, g);
            }
            total++;
        }
        if (++nv_tick > 1800) { nv_tick = 0; if (running && !menu) write_nv(); }

        int ww, wh; SDL_GL_GetDrawableSize(win, &ww, &wh);
        bool hurry = test_frames && running && !menu && total < test_frames; // self-test: only the last frames are drawn
        if (ww > 0 && wh > 0 && !hurry) {
            int rw = cfg.fullscreen && RES[cfg.res].w ? RES[cfg.res].w : ww, rh = cfg.fullscreen && RES[cfg.res].h ? RES[cfg.res].h : wh;
            if (test_frames && RES[cfg.res].w) { rw = RES[cfg.res].w; rh = RES[cfg.res].h; }
            if (rw != fw || rh != fh) { fw = rw; fh = rh; glBindTexture(GL_TEXTURE_2D, ftex); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, fw, fh, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
                pBindFramebuffer(GL_FRAMEBUFFER, fbo); pFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ftex, 0); }
            pBindFramebuffer(GL_FRAMEBUFFER, fbo); glViewport(0, 0, fw, fh); glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT);
            if (running) {
                int W = ax::NATIVE_W + 2 * cur_extra; double asp = W * (28.0 / 27.0) / ax::H; int vw = fw, vh = (int)std::lround(fw / asp); if (vh > fh + 2) { vh = fh; vw = (int)std::lround(fh * asp); }
                int vx = (fw - vw) / 2, vy = (fh - vh) / 2;
                if (on_gpu()) {
                    if (frame_new) gpu::upload(frame);
                    static const int LINES[] = {0, 1, 2, 0, 1}; gpu::Look look; look.lines = LINES[cfg.filter]; look.crt = cfg.filter >= F_CRT; look.glow = cfg.glow;
                    pBindFramebuffer(GL_FRAMEBUFFER, fbo); gpu::present(look, vx, vy, vw, vh);
                } else {
                    static const int MODE[] = {0, 1, 2, 3, 3}; glBindTexture(GL_TEXTURE_2D, tex); // the old way: picture made by the processor
                    if (W != tw) { tw = W; glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, W, ax::H, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data()); }
                    else glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, W, ax::H, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
                    glViewport(vx, vy, vw, vh); glDisable(GL_BLEND); glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST);
                    pUseProgram(prog); pUniform2f(u_src, (float)W, (float)ax::H); pUniform2f(u_dst, (float)vw, (float)vh); pUniform1i(u_mode, MODE[cfg.filter]); pBindVertexArray(vao); glDrawArrays(GL_TRIANGLES, 0, 3);
                }
                frame_new = false;
            }
            double k = std::min((double)ww / fw, (double)wh / fh); int bw = (int)std::lround(fw * k), bh = (int)std::lround(fh * k);
            pBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0); pBindFramebuffer(GL_READ_FRAMEBUFFER, fbo); glViewport(0, 0, ww, wh); glClear(GL_COLOR_BUFFER_BIT);
            pBlitFramebuffer(0, 0, fw, fh, (ww - bw) / 2, (wh - bh) / 2, (ww - bw) / 2 + bw, (wh - bh) / 2 + bh, GL_COLOR_BUFFER_BIT, GL_LINEAR);
            pBindFramebuffer(GL_FRAMEBUFFER, 0);

            int lw, lh; SDL_GetWindowSize(win, &lw, &lh); float scale = std::max(1.f, lh / 480.f);
            ImGui_ImplOpenGL3_NewFrame(); ImGui_ImplSDL2_NewFrame(); ImGui::NewFrame();
            if (menu || !running) { draw_menu(lw, lh); if (!running) SDL_ShowCursor(SDL_ENABLE); }
            if (SDL_GetTicks() < message_until && !test_frames && !menu && running) ImGui::GetForegroundDrawList()->AddText(font_bold, 14 * scale, {10 * scale, lh - 24 * scale}, 0xffffffff, message.c_str());
            if (cfg.show_fps) { char b[64]; snprintf(b, sizeof b, "%.1f fps", fps); ImGui::GetForegroundDrawList()->AddText(font_bold, 13 * scale, {6 * scale, 4 * scale}, 0xff60ff60, b); }
            ImGui::Render(); ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            bool done = false; if (test_frames && (total >= test_frames || menu || !running)) { static int settle = 0; if (++settle > 3) { shot = test_png; done = true; } }
            if (!shot.empty()) { // self-test: save what was rendered
                bool ui = menu || !running || !test_frames; int gw = ui ? ww : fw, gh = ui ? wh : fh; std::vector<uint8_t> b(gw * gh * 4); if (!ui) pBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
                glPixelStorei(GL_PACK_ALIGNMENT, 1); glReadPixels(0, 0, gw, gh, GL_RGBA, GL_UNSIGNED_BYTE, b.data()); for (size_t i = 3; i < b.size(); i += 4) b[i] = 255;
                size_t z; void *p = tdefl_write_image_to_png_file_in_memory_ex(b.data(), gw, gh, 4, &z, 6, MZ_TRUE); std::ofstream(fs::u8path(shot), std::ios::binary).write((char *)p, z); mz_free(p);
                std::ofstream o(fs::u8path(shot + ".txt")); o << "gpu=" << gpu << "\ngpu_renderer=" << on_gpu() << "\nsize=" << gw << "x" << gh << "\naudio=" << (adev ? have.freq : 0) << "\nrunning=" << running << "\nerr=" << err << "\nmenu=" << menu << " sel=" << sel << " frames=" << total << " pads=" << (pads[0] != nullptr) << "\n";
#define X(n) o << #n << "=" << cfg.n << " ";
                FIELDS(X)
#undef X
                shot.clear(); if (done) quit = true;
            }
            SDL_GL_SwapWindow(win);
        } else if (!hurry) SDL_Delay(16);
        if (!cfg.vsync && steps == 0 && !test_frames) SDL_Delay(1);
        if (menu && !cfg.vsync) SDL_Delay(8);
        fps_n++; if (now - fps_t > SDL_GetPerformanceFrequency()) { fps = fps_n * (double)SDL_GetPerformanceFrequency() / (now - fps_t); fps_n = 0; fps_t = now; }
    }
    write_nv(); if (!test_frames) save_cfg();
    ImGui_ImplOpenGL3_Shutdown(); ImGui_ImplSDL2_Shutdown(); ImGui::DestroyContext();
    if (astream) SDL_FreeAudioStream(astream);
    SDL_GL_DeleteContext(ctx); SDL_DestroyWindow(win); SDL_Quit(); return 0;
}
