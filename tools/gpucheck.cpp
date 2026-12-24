// Test: plays by itself and compares every drawn frame of the GPU renderer with the CPU renderer.
// gpucheck rom.zip state.sav|- stage*10+scene frames extra step [out.png-prefix w h at...]
#include "gl.h"
#include "machine.h"
#include "render_gpu.h"
#include "miniz.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
using namespace ax;
static void png(const std::string &f, const void *p, int w, int h, bool flip) { size_t z; void *q = tdefl_write_image_to_png_file_in_memory_ex(p, w, h, 4, &z, 6, flip); std::ofstream(f, std::ios::binary).write((char *)q, z); mz_free(q); }
int main(int c, char **v) {
    std::string e; if (c < 7 || !load_roms(v[1], e)) { puts(e.c_str()); return 1; }
    int st = atoi(v[3]), N = atoi(v[4]), ex = atoi(v[5]), step = atoi(v[6]);
    SDL_Init(SDL_INIT_VIDEO); SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3); SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3); SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_Window *w = SDL_CreateWindow("t", 0, 0, 64, 64, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN); if (!w || !SDL_GL_CreateContext(w) || !load_gl()) { puts(SDL_GetError()); return 1; }
    if (!gpu::init()) { printf("init failed %s\n", gl_error()); return 1; }
    srand(1); set_option(OPT_FREE_PLAY, 1); set_option(OPT_CONTINUE_LIMIT, 0); reset(); gpu::load_graphics();
    if (st > 0) { std::ifstream f(v[2], std::ios::binary); std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), {}); if (!load_state(d)) { puts("state?"); return 1; } work_ram()[0x40d3] = st / 10; work_ram()[0x40d8] = (uint8_t)(st % 10 - 1); }
    static uint32_t a[MAX_W * H], b[MAX_W * H]; static VideoState q; std::vector<int16_t> au; int bad = 0, n = 0, dir = 0, glow = 0, views = 0; size_t most = 0; int shot = 10;
    GLuint out = 0, fb = 0; int ow = c > 9 ? atoi(v[8]) : 0, oh = c > 9 ? atoi(v[9]) : 0;
    if (ow) { glGenTextures(1, &out); glBindTexture(GL_TEXTURE_2D, out); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, ow, oh, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr); pGenFramebuffers(1, &fb); pBindFramebuffer(GL_FRAMEBUFFER, fb); pFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, out, 0); }
    for (int f = 0; f < N; f++) {
        if (st < 0 && f == 640) { uint8_t *P = prog_rom(); int g = -st / 10, sc = -st % 10; uint32_t o = 0x2b452 + 4 * g; P[0x74d3] = (uint8_t)g; P[0x74db] = (uint8_t)sc; P[0x74cb] = P[(P[o] << 24 | P[o + 1] << 16 | P[o + 2] << 8 | P[o + 3]) + sc]; } // new games start there
        Input in; for (int p = 0; p < 2; p++) { if ((f / 20) % 2) in.p[p] |= START; if (f % 40 == 0) dir = rand() % 10; in.p[p] |= dir < 7 ? RIGHT : dir == 7 ? LEFT : 0; if (dir == 8 || dir == 1) in.p[p] |= UP; if (dir == 9 || dir == 2) in.p[p] |= DOWN; if ((f / 4) % 2) in.p[p] |= B1; if (rand() % 60 == 0) in.p[p] |= B2; }
        bool d = f % step == 0, s = shot < c && f == atoi(v[shot]); keep_lives(3); au.clear(); run_frame(in, ex, d ? a : nullptr, au, d || s ? &q : nullptr);
        if (d) { gpu::upload(q); gpu::read_native(b); n++; most = std::max(most, q.cells.size()); for (auto &k : q.cells) if (k.glow) { static int kinds[4]; glow++; if (kinds[k.glow]++ % 25 == 0) printf("glow %d at frame %d x %d y %d\n", k.glow, f, k.x, k.y); break; } views += q.layer[0].view != 0;
            if (memcmp(a, b, (NATIVE_W + 2 * ex) * H * 4)) { if (!bad++) { int m = 0, fx = 0, fy = 0, wd = NATIVE_W + 2 * ex; for (int i = 0; i < wd * H; i++) if (a[i] != b[i] && !m++) { fx = i % wd; fy = i / wd; } printf("frame %d: %d pixels differ, first %d,%d cpu %08x gpu %08x\n", f, m, fx, fy, a[fy * wd + fx], b[fy * wd + fx]); if (c > 7) { png(std::string(v[7]) + "bad_cpu.png", a, wd, H, false); png(std::string(v[7]) + "bad_gpu.png", b, wd, H, false); } } } }
        if (s) { if (!d) gpu::upload(q); for (int m = 0; m < 4; m++) { gpu::Look l; l.lines = m > 0; l.glow = m == 2 ? 1 : m == 3 ? 2 : 0; pBindFramebuffer(GL_FRAMEBUFFER, fb); gpu::present(l, 0, 0, ow, oh); std::vector<uint32_t> o(ow * oh); glReadPixels(0, 0, ow, oh, GL_RGBA, GL_UNSIGNED_BYTE, o.data()); png(std::string(v[7]) + v[shot] + "_" + std::to_string(m) + ".png", o.data(), ow, oh, true); } shot++; }
    }
    printf("stage %d extra %d: %d frames compared, %d different, most cells %zu, frames with glow %d, shifted view %d, gl error %x\n", st, ex, n, bad, most, glow, views, glGetError()); return bad != 0;
}
