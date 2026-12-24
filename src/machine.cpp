// Hardware behaviour follows the BSD-3-Clause MAME drivers/devices by Olivier Galibert,
// David Haywood and others (asterix.cpp, k053244_k053245, k053251, k054156_k054157_k056832,
// k053260, eepromser). See LICENSES.txt.
#include "machine.h"
#include <algorithm>
#include <cstring>
#include "miniz.h"
#include "ymfm_opm.h"
extern "C" {
#include "m68k.h"
#include "z80.h"
void ax_cpu_restore(const void *src);
}
namespace ax {
int debug_layers = 0xff;
void (*on_write)(uint32_t, uint8_t, uint32_t) = nullptr;

static std::vector<uint8_t> prog, zrom, tiles_raw, spr_raw, pcm, tile_px, spr_px;
static uint8_t nv_default[128];
static uint32_t prog_crc;

struct Voice {
    uint32_t position, start; int32_t pan_vol[2]; uint16_t counter, length, pitch; int8_t output;
    uint8_t playing, volume, pan, loop, kadpcm, reverse;
};
struct St {
    uint8_t ram[0x8000], sprx[0x800], pal[0x1000], zram[0x800], nv[128];
    uint16_t spr[0x400], sprbuf[0x400], vram[0x11000], vr[0x20], vrb[4];
    uint8_t sreg[16], pri[16]; uint32_t sprbank; uint16_t spritebank;
    int tilebank; uint32_t selpage, gfxbank;
    uint16_t prot[2];
    uint8_t in0h, in0l, in1h, in1l;
    // eeprom
    int es, ebits, eaddr, ecmd, elocked, edi, ecs, eclk; uint32_t eacc, eshift;
    // sound
    uint8_t ymaddr, port[4], keyon, kmode; Voice v[4];
    int nmi_line, vpos; uint32_t nmi_block; int m68_over, z_over;
    uint32_t ytimer[2]; uint8_t yton[2];
    int irq;
    int view; uint32_t view_map; // widescreen: horizontal shift that keeps the view inside the map
};
static St s;
static z80 zc;

struct YmIf : ymfm::ymfm_interface {
    void ymfm_set_timer(uint32_t t, int32_t d) override { s.yton[t] = d >= 0; s.ytimer[t] = d >= 0 ? d : 0; }
    void tick(uint32_t clocks) {
        for (int t = 0; t < 2; t++)
            if (s.yton[t]) {
                if (s.ytimer[t] <= clocks) { s.yton[t] = 0; m_engine->engine_timer_expired(t); }
                else s.ytimer[t] -= clocks;
            }
    }
};
static YmIf ymif;
static ymfm::ym2151 ym(ymif);

// ---------------------------------------------------------------- ROM loading
static bool get(mz_zip_archive &z, const char *name, uint32_t size, std::vector<uint8_t> &out, std::string &err) {
    int i = mz_zip_reader_locate_file(&z, name, nullptr, MZ_ZIP_FLAG_IGNORE_PATH);
    size_t n = 0;
    void *p = i < 0 ? nullptr : mz_zip_reader_extract_to_heap(&z, i, &n, 0);
    if (!p || n != size) { if (p) mz_free(p); err = std::string("ROM file missing or wrong size: ") + name; return false; }
    out.assign((uint8_t *)p, (uint8_t *)p + n); mz_free(p); return true;
}
bool load_roms(const std::string &path, std::string &err) {
    mz_zip_archive z; memset(&z, 0, sizeof z);
    if (!mz_zip_reader_init_file(&z, path.c_str(), 0)) { err = "Cannot open " + path; return false; }
    std::vector<uint8_t> a[4], b[2], c[2], nv; bool ok = false;
    static const char *sets[][3] = {{"068_ea_d01.8c", "068_ea_d02.8d", "asterix.nv"}, {"068_ea_c01.8c", "068_ea_c02.8d", "asterixeac.nv"},
        {"068_ea_a01.8c", "068_ea_a02.8d", "asterixeaa.nv"}, {"068_aa_d01.8c", "068_aa_d02.8d", "asterixaad.nv"}, {"068_ja_d01.8c", "068_ja_d02.8d", "asterixj.nv"}};
    const char **set = sets[0];
    for (auto &q : sets) if (mz_zip_reader_locate_file(&z, q[0], nullptr, MZ_ZIP_FLAG_IGNORE_PATH) >= 0) { set = q; break; }
    ok = get(z, set[0], 0x20000, a[0], err) && get(z, set[1], 0x20000, a[1], err) && get(z, "068a03.7c", 0x20000, a[2], err) &&
         get(z, "068a04.7d", 0x20000, a[3], err) && get(z, "068_a05.5f", 0x10000, zrom, err) && get(z, "068a12.16k", 0x80000, b[0], err) &&
         get(z, "068a11.12k", 0x80000, b[1], err) && get(z, "068a08.7k", 0x200000, c[0], err) && get(z, "068a07.3k", 0x200000, c[1], err) &&
         get(z, "068a06.1e", 0x200000, pcm, err);
    std::string dummy;
    if (ok && get(z, set[2], 128, nv, dummy)) memcpy(nv_default, nv.data(), 128); else memset(nv_default, 0xff, 128);
    mz_zip_reader_end(&z);
    if (!ok) return false;
    memcpy(s.nv, nv_default, 128);
    prog_crc = (uint32_t)mz_crc32(MZ_CRC32_INIT, a[0].data(), a[0].size());
    prog.assign(0x100000, 0xff);
    for (int i = 0; i < 0x20000; i++) { prog[i * 2] = a[0][i]; prog[i * 2 + 1] = a[1][i]; prog[0x80000 + i * 2] = a[2][i]; prog[0x80001 + i * 2] = a[3][i]; }
    auto weave = [](std::vector<uint8_t> &d, std::vector<uint8_t> *w) {
        d.resize(w[0].size() * 2);
        for (size_t i = 0; i < w[0].size(); i += 2) { d[i * 2] = w[0][i]; d[i * 2 + 1] = w[0][i + 1]; d[i * 2 + 2] = w[1][i]; d[i * 2 + 3] = w[1][i + 1]; }
    };
    weave(tiles_raw, b); weave(spr_raw, c);
    tile_px.resize(tiles_raw.size() * 2);
    static const int nib[8] = {2, 3, 0, 1, 6, 7, 4, 5};
    for (size_t r = 0; r < tiles_raw.size(); r += 4)
        for (int x = 0; x < 8; x++) { uint8_t v = tiles_raw[r + nib[x] / 2]; tile_px[r * 2 + x] = nib[x] & 1 ? v & 15 : v >> 4; }
    spr_px.resize(spr_raw.size() * 2);
    for (size_t t = 0; t < spr_raw.size() / 128; t++)
        for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) {
            const uint8_t *q = &spr_raw[t * 128 + (y & 7) * 4 + (y >> 3) * 64 + (x >> 3) * 32]; int k = 7 - (x & 7);
            spr_px[t * 256 + y * 16 + x] = ((q[3] >> k) & 1) << 3 | ((q[2] >> k) & 1) << 2 | ((q[1] >> k) & 1) << 1 | ((q[0] >> k) & 1);
        }
    return true;
}

// ---------------------------------------------------------------- EEPROM ER5911 (8 bit)
enum { E_RESET, E_START, E_CMD, E_READ, E_DATA, E_DONE };
static void ee_write(uint8_t d) {
    s.edi = d & 1;
    int cs = d >> 1 & 1, clk = d >> 2 & 1;
    bool cs_edge = cs != s.ecs;
    if (cs_edge) { s.ecs = cs; if (cs) { if (s.es == E_RESET) s.es = E_START; } else s.es = E_RESET; }
    bool rise = clk && !s.eclk; s.eclk = clk;
    if (!rise || (cs_edge && cs)) return; // a clock edge coinciding with CS rising is ignored
    switch (s.es) {
    case E_START: if (s.edi) { s.eacc = 0; s.ebits = 0; s.es = E_CMD; } break;
    case E_CMD:
        s.eacc = s.eacc << 1 | s.edi;
        if (++s.ebits == 11) {
            s.ebits = 0; s.eshift = 0; s.eaddr = s.eacc & 0x7f;
            switch (s.eacc >> 9) {
            case 0: { int op = s.eacc >> 7 & 3; s.es = E_RESET;
                if (op == 0) s.elocked = 1; else if (op == 3) s.elocked = 0; else if (op == 2 && !s.elocked) { memset(s.nv, 0xff, 128); s.es = E_DONE; } break; }
            case 2: s.es = E_READ; break;
            default: s.es = E_DATA;
            }
        } break;
    case E_READ:
        if (s.ebits++ == 0) s.eshift = (uint32_t)s.nv[s.eaddr] << 24; else s.eshift = s.eshift << 1 | 1;
        break;
    case E_DATA:
        s.eshift = s.eshift << 1 | s.edi;
        if (++s.ebits == 8) { if (!s.elocked) s.nv[s.eaddr] = (uint8_t)s.eshift; s.es = E_DONE; }
        break;
    }
}
static int ee_do() { return s.es == E_READ ? s.eshift >> 31 : 1; }

// ---------------------------------------------------------------- K053260
static const int pan_mul[8][2] = {{0, 0}, {127, 0}, {116, 52}, {104, 73}, {90, 90}, {73, 104}, {52, 116}, {0, 127}};
static void vpan(Voice &v) { v.pan_vol[0] = v.volume * pan_mul[v.pan][0]; v.pan_vol[1] = v.volume * pan_mul[v.pan][1]; }
static uint8_t k260_r(int o) {
    o &= 0x3f;
    if (o < 2) return s.port[o];
    if (o == 0x29) { uint8_t r = 0; for (int i = 0; i < 4; i++) r |= s.v[i].playing << i; return r; }
    if (o == 0x2e && (s.kmode & 1)) { Voice &v = s.v[0]; uint32_t a = v.start + v.position; v.position = (v.position + 1) & 0xffff; return pcm[a & 0x1fffff]; }
    return 0;
}
static void k260_w(int o, uint8_t d) {
    o &= 0x3f;
    if (o >= 8 && o <= 0x27) {
        Voice &v = s.v[(o - 8) / 8];
        switch (o & 7) {
        case 0: v.pitch = (v.pitch & 0xf00) | d; break;
        case 1: v.pitch = (v.pitch & 0xff) | (d << 8 & 0xf00); break;
        case 2: v.length = (v.length & 0xff00) | d; break;
        case 3: v.length = (v.length & 0xff) | d << 8; break;
        case 4: v.start = (v.start & 0x1fff00) | d; break;
        case 5: v.start = (v.start & 0x1f00ff) | d << 8; break;
        case 6: v.start = (v.start & 0xffff) | (d << 16 & 0x1f0000); break;
        case 7: v.volume = d & 0x7f; vpan(v); break;
        }
        return;
    }
    switch (o) {
    case 2: case 3: s.port[o] = d; break;
    case 0x28: {
        uint8_t rise = d & ~s.keyon;
        for (int i = 0; i < 4; i++) {
            Voice &v = s.v[i]; v.reverse = d >> (i + 4) & 1;
            if (rise >> i & 1) { v.position = v.kadpcm ? 1 : 0; v.counter = 0x1000 - 64; v.output = 0; v.playing = 1; }
            else if (!(d >> i & 1)) { v.position = 0; v.output = 0; v.playing = 0; }
        }
        s.keyon = d; break; }
    case 0x2a: for (int i = 0; i < 4; i++) { s.v[i].loop = d >> i & 1; s.v[i].kadpcm = d >> (i + 4) & 1; } break;
    case 0x2c: s.v[0].pan = d & 7; s.v[1].pan = d >> 3 & 7; vpan(s.v[0]); vpan(s.v[1]); break;
    case 0x2d: s.v[2].pan = d & 7; s.v[3].pan = d >> 3 & 7; vpan(s.v[2]); vpan(s.v[3]); break;
    case 0x2f: s.kmode = d; break;
    }
}
static void k260_play(int32_t *out) {
    static const int8_t tab[] = {0, 1, 2, 4, 8, 16, 32, 64, -128, -64, -32, -16, -8, -4, -2, -1};
    if (!(s.kmode & 2)) return;
    for (Voice &v : s.v) {
        if (!v.playing) continue;
        v.counter += 64; bool stop = false;
        while (v.counter >= 0x1000) {
            v.counter = v.counter - 0x1000 + v.pitch;
            uint32_t bp = ++v.position >> (v.kadpcm ? 1 : 0);
            if (bp > v.length) {
                if (v.loop) { v.position = 0; v.output = 0; bp = 0; } else { v.playing = 0; stop = true; break; }
            }
            uint8_t r = pcm[(v.start + (v.reverse ? -bp : bp)) & 0x1fffff];
            if (v.kadpcm) { if (v.position & 1) r >>= 4; v.output += tab[r & 15]; } else v.output = (int8_t)r;
        }
        if (stop) continue;
        out[0] += (v.output * v.pan_vol[0]) >> 6; out[1] += (v.output * v.pan_vol[1]) >> 6;
    }
}

// ---------------------------------------------------------------- Z80 bus
static uint8_t zr(void *, uint16_t a) {
    if (a < 0xf000) return zrom[a];
    if (a < 0xf800) return s.zram[a & 0x7ff];
    if (a == 0xf801) return ym.read_status();
    if (a >= 0xfa00 && a < 0xfa30) return k260_r(a & 0xff);
    return 0xff;
}
static void zw(void *, uint16_t a, uint8_t d) {
    if (a >= 0xf000 && a < 0xf800) s.zram[a & 0x7ff] = d;
    else if (a == 0xf801) ym.write_data(d);
    else if (a == 0xfe00) ym.write_address(d);
    else if (a >= 0xfa00 && a < 0xfa30) k260_w(a & 0xff, d);
    else if (a == 0xfc00) { s.nmi_line = 0; s.nmi_block = 1; }
}
static uint8_t zin(z80 *, uint8_t) { return 0xff; }
static void zout(z80 *, uint8_t, uint8_t) {}

// ---------------------------------------------------------------- K053244 / K056832 registers
static void clear_buf() { for (int i = 0; i < 0x400; i += 8) s.sprbuf[i] = 0; }
static uint8_t k244_r(int o) {
    if (o == 6) memcpy(s.sprbuf, s.spr, sizeof s.spr);
    else if (o == 7) clear_buf();
    else if (o >= 12) return spr_raw[((s.sprbank << 19) | (s.sreg[11] & 7) << 18 | s.sreg[8] << 10 | s.sreg[9] << 2 | ((o & 3) ^ 1)) & 0x3fffff];
    return 0;
}
static void k244_w(int o, uint8_t d) { s.sreg[o] = d; if (o == 6) memcpy(s.sprbuf, s.spr, sizeof s.spr); else if (o == 7) clear_buf(); }
static void vr_update() {
    s.selpage = s.vr[0] & 2 ? 16 : ((s.vr[0x19] >> 1 & 0xc) | (s.vr[0x19] & 3));
    s.gfxbank = ((s.vr[0x1a] >> 8) | (s.vr[0x1b] << 4) | (s.tilebank << 6)) % (tiles_raw.size() / 0x2000);
}

// ---------------------------------------------------------------- 68000 bus
static uint8_t r8(uint32_t a) {
    a &= 0xffffff;
    if (a < 0x100000) {
        return prog[a];
    }
    if (a < 0x108000) return s.ram[a & 0x7fff];
    if (a >= 0x180000 && a < 0x180800) { uint16_t w = s.spr[a >> 1 & 0x3ff]; return a & 1 ? w : w >> 8; }
    if (a >= 0x180800 && a < 0x181000) return s.sprx[a & 0x7ff];
    if (a >= 0x200000 && a < 0x200010) return k244_r(a & 15);
    if (a >= 0x300000 && a < 0x300020) return a & 1 ? k244_r(a >> 1 & 15) : 0;
    if (a >= 0x280000 && a < 0x281000) return s.pal[a & 0xfff];
    switch (a) {
    case 0x380000: return s.in0h;
    case 0x380001: return s.in0l;
    case 0x380002: return (s.in1h & ~3) | ee_do() | 2;
    case 0x380003: return s.in1l;
    case 0x380201: case 0x380203: return s.port[2 + (a >> 1 & 1)];
    }
    if (a >= 0x400000 && a < 0x401000) { uint16_t w = s.vram[(s.selpage << 12) + ((a & 0xffe) | 1)]; return a & 1 ? w : w >> 8; }
    if (a >= 0x420000 && a < 0x422000) return tiles_raw[0x2000 * s.gfxbank + (a & 0x1fff)];
    return 0;
}
static void w8(uint32_t a, uint8_t d);
static void prot_go() {
    uint32_t cmd = s.prot[0] << 16 | s.prot[1];
    if (cmd >> 24 != 0x64) return;
    cmd &= 0xffffff; uint32_t p[2] = {0, 0};
    for (int i = 0; i < 8; i++) p[i / 4] = p[i / 4] << 8 | r8(cmd + i);
    if (p[0] >> 24 != 0x22) return;
    uint32_t n = ((p[1] >> 24) + 1) * 2;
    for (uint32_t i = 0; i < n; i += 2) { uint8_t h = r8((p[0] & 0xffffff) + i), l = r8((p[0] & 0xffffff) + i + 1); w8((p[1] & 0xffffff) + i, h); w8((p[1] & 0xffffff) + i + 1, l); }
}
static void w8(uint32_t a, uint8_t d) {
    a &= 0xffffff;
    auto put = [&](uint16_t &w) { w = a & 1 ? (w & 0xff00) | d : (w & 0xff) | d << 8; };
    if (a >= 0x100000 && a < 0x108000) { if (on_write) on_write(a, d, m68k_get_reg(nullptr, M68K_REG_PPC)); s.ram[a & 0x7fff] = d; return; }
    if (a >= 0x180000 && a < 0x180800) { put(s.spr[a >> 1 & 0x3ff]); return; }
    if (a >= 0x180800 && a < 0x181000) { s.sprx[a & 0x7ff] = d; return; }
    if (a >= 0x200000 && a < 0x200010) { k244_w(a & 15, d); return; }
    if (a >= 0x300000 && a < 0x300020) { if (a & 1) k244_w(a >> 1 & 15, d); return; }
    if (a >= 0x280000 && a < 0x281000) { s.pal[a & 0xfff] = d; return; }
    if (a >= 0x400000 && a < 0x401000) { if (on_write) on_write(a, d, m68k_get_reg(nullptr, M68K_REG_PPC)); put(s.vram[(s.selpage << 12) + ((a & 0xffe) | 1)]); return; }
    if (a >= 0x440000 && a < 0x440040) { put(s.vr[a >> 1 & 0x1f]); vr_update(); return; }
    if (a >= 0x380700 && a < 0x380708) { put(s.vrb[a >> 1 & 3]); return; }
    if (a >= 0x380500 && a < 0x380520) { if (a & 1) s.pri[a >> 1 & 15] = d & 0x3f; return; }
    switch (a) {
    case 0x380101: ee_write(d); s.tilebank = d >> 5 & 1; vr_update(); return;
    case 0x380201: case 0x380203: s.port[a >> 1 & 1] = d; return;
    case 0x380301: z80_gen_int(&zc, 0xff); return;
    case 0x380400: case 0x380401: put(s.spritebank); s.sprbank = s.spritebank & 7; return;
    case 0x380800: case 0x380801: case 0x380802: case 0x380803: put(s.prot[a >> 1 & 1]); return;
    }
}

// ---------------------------------------------------------------- video
// Widescreen: the game only keeps tiles for its own 288 pixel window (plus a little) in video RAM. Outside
// that window the picture is built from the level map in ROM, with the game's own layout rules, so the game
// itself runs completely unmodified.
struct MapLayer { bool ok; uint32_t map, blocks; int col0, row0, width; bool grid; };
static MapLayer ml[16];
static int ram32(int o) { return (int)((uint32_t)s.ram[o] << 24 | s.ram[o + 1] << 16 | s.ram[o + 2] << 8 | s.ram[o + 3]); }
static uint16_t map_tile(const MapLayer &m, int tx, int ty, bool &valid) {
    int c = m.col0 + ((tx - m.col0) & 63), r = m.row0 + ((ty - m.row0) & 31); uint32_t o;
    if (c < 0 || r < 0) { valid = false; return 0; }
    if (m.grid) o = (uint32_t)((r >> 2) * m.width + (c >> 2)); // free scrolling stages: rows of blocks
    else o = (uint32_t)(((c >> 2) << 3 & ~0x3f) + ((r & 31) >> 2) * 8 + (c >> 2 & 7)); // side scrolling stages: screens of 8x8 blocks
    uint32_t q = (m.blocks + prog[(m.map + o) & 0xfffff] * 32 + ((r & 3) * 4 + (c & 3)) * 2) & 0xfffff; valid = true;
    return prog[q] << 8 | prog[q + 1];
}
static void link_maps(int layer) { // is this layer's page showing the level map right now?
    static const struct { int page, map, blocks, sx, sy, width; } L[] = {{0, 0x4124, 0x4130, 0x414e, 0x417c, 0x4154}, {1, 0x4128, 0x4134, 0x415a, 0x4186, 0x4160}, {5, 0x412c, 0x4138, 0x4166, 0, 0}};
    static const int xo[4] = {7, 5, 3, 1};
    int page = (s.vr[8 + layer] >> 3 & 3) << 2 | (s.vr[12 + layer] >> 3 & 3); MapLayer &m = ml[page]; 
    if ((s.vr[8 + layer] & 3) || (s.vr[12 + layer] & 3) || (s.vr[5] >> (layer * 2) & 3) == 2) return; // rows that scroll by themselves repeat every 512 pixels: video RAM is complete
    if (layer == 3) for (int l : {0, 1}) if (page == ((s.vr[8 + l] >> 3 & 3) << 2 | (s.vr[12 + l] >> 3 & 3))) return; // unused layer, page belongs to another one
    for (auto &q : L) if (q.page == page) {
        uint32_t mp = ram32(q.map), bl = ram32(q.blocks); if (mp < 0x80000 || mp >= 0x100000 || bl >= 0x100000 || !bl) return;
        int sx = ram32(q.sx) >> 8, sy = q.sy ? ram32(q.sy) >> 8 : 0; bool grid = s.ram[0x4122] & 0x80; if (grid && !q.width) return;
        int hx = 16 + (int16_t)s.vr[20 + layer] + xo[layer]; // source pixel at the native left edge
        int d = ((hx - sx) & 511); if (d > 255) d -= 512; if (d < -12 || d > 12) return;
        int left = sx + d; m.map = mp; m.blocks = bl; m.grid = grid; m.width = grid ? s.ram[q.width] << 8 | s.ram[q.width + 1] : 0;
        int hy = 16 + (int16_t)s.vr[16 + layer]; if (grid) { int e = (hy - sy) & 255; if (e > 127) e -= 256; if (e < -40 || e > 40) return; m.row0 = ((sy + e) >> 3) - 1; } else m.row0 = 0;
        m.col0 = (left - 112) >> 3;
        int same = 0, all = 0; // compare with what the game itself put on screen
        for (int y = 0; y < 224; y += 8) for (int x = 8; x < 280; x += 8) {
            int tx = ((left + x) & 511) >> 3, ty = ((hy + y) & 255) >> 3; bool v; uint16_t w = map_tile(m, tx, ty, v);
            all++; same += v && w == s.vram[(page << 12) + (ty * 64 + tx) * 2 + 1];
        }
        m.ok = same * 10 >= all * 8; return;
    }
}
static bool board(int layer) { // the score bar, and boards that do not belong to the level map: they keep their place and end at the original window
    int page = (s.vr[8 + layer] >> 3 & 3) << 2 | (s.vr[12 + layer] >> 3 & 3);
    return layer == 2 || (layer == 3 && !ml[page].ok);
}
static void draw_layer(int layer, int code, int extra, uint16_t *bm, uint8_t *pm, int W, const int *page_layer, bool assoc, const int *cbase, const int *tbank) {
    static const int xo[4] = {7, 5, 3, 1};
    int rs = s.vr[8 + layer] >> 3 & 3, rn = (s.vr[8 + layer] & 3) + 1, cs = s.vr[12 + layer] >> 3 & 3, cn = (s.vr[12 + layer] & 3) + 1;
    int dy = (int16_t)s.vr[16 + layer], dx0 = (int16_t)s.vr[20 + layer];
    int sbank = (s.vr[0x18] >> 1 & 0xc) | (s.vr[0x18] & 3), mode = s.vr[5] >> (layer * 2) & 3, h = rn * 256, w = cn * 512;
    bool fixed = board(layer); int view = fixed ? 0 : s.view;
    for (int y = 0; y < H; y++) {
        int sy = (((y + 16 + dy) % h) + h) % h, dx = dx0;
        if (mode == 2) { int idx = ((rn == 1 ? y + 16 + dy : sy) & 511) & ~7; dx = (int16_t)s.vram[(sbank << 12) + (layer << 10) + idx * 2 + 1]; }
        int sx = (((16 - extra + view + dx + xo[layer]) % w) + w) % w;
        for (int x = 0; x < W; x++, sx = sx + 1 == w ? 0 : sx + 1) {
            int page = ((rs + (sy >> 8)) & 3) << 2 | ((cs + (sx >> 9)) & 3);
            if (page_layer[page] != layer && (assoc || page_layer[page] < 0)) continue;
            uint16_t c = s.vram[(page << 12) + (((sy & 255) >> 3) * 64 + ((sx & 511) >> 3)) * 2 + 1];
            int nx = x - extra + view; // position in the original window
            if (fixed && (nx < 0 || nx >= NATIVE_W)) continue;
            if ((nx < 0 || nx >= NATIVE_W) && ml[page].ok) { bool v; uint16_t w = map_tile(ml[page], (sx & 511) >> 3, (sy & 255) >> 3, v); if (!v) continue; c = w; }
            int t = (c & 0x3ff) | tbank[c >> 10 & 3], fx = c & 0x1000 ? 7 - (sx & 7) : sx & 7;
            uint8_t p = tile_px[(((size_t)t * 64) & (tile_px.size() - 1)) + (sy & 7) * 8 + fx];
            if (p) { bm[y * W + x] = ((cbase[layer] + (c >> 13)) & 0x7f) << 4 | p; pm[y * W + x] |= code; }
        }
    }
}
static bool hud_portrait(int code, int y) { // faces of the players in the score bar
    return y < 48 && ((code >= 0x1100 && code < 0x1120) || (code >= 0x1330 && code < 0x1340) || (code >= 0x1740 && code < 0x17c0));
}
static int glow_kind(int c) { // cells of the potion bottle with its flash, and of flames
    if (c == 0xce0 || c == 0xce1 || c == 0xce8 || c == 0xce9 || (c >= 0xd00 && c < 0xd14)) return 1;
    return c >= 0x4cf0 && c < 0x4d10 ? 2 : 0;
}
static void list_sprites(int extra, int W, const int *lp, std::vector<SpriteCell> &out) { // front to back
    out.clear();
    int16_t list[128]; std::fill(list, list + 128, -1);
    for (int o = 0; o < 0x400; o += 8) { uint16_t p = s.sprbuf[o]; if (p & 0x8000 && list[p & 0x7f] < 0) list[p & 0x7f] = o; }
    int offx = s.sreg[0] << 8 | s.sreg[1], offy = s.sreg[2] << 8 | s.sreg[3], cb = 32 * (s.pri[9] >> 2 & 3);
    int bank[4] = {s.spritebank << 12 & 0x7000, s.spritebank << 9 & 0x7000, s.spritebank << 6 & 0x7000, s.spritebank << 3 & 0x7000};
    for (int pc = 127; pc >= 0; pc--) {
        if (list[pc] < 0) continue;
        const uint16_t *b = &s.sprbuf[list[pc]];
        int code = b[1]; code = (code & 0xffe1) + ((code & 0x10) >> 2) + ((code & 8) << 1) + ((code & 4) >> 1) + ((code & 2) << 2);
        int col = b[6] & 0xff, pr = (col & 0xe0) >> 2;
        int rank = pr <= lp[2] ? 0 : pr <= lp[1] ? 1 : pr <= lp[0] ? 2 : 3;
        col = cb | (col & 0x1f); code = (code & 0xfff) | bank[code >> 12 & 3];
        int w = 1 << (b[0] >> 8 & 3), h = 1 << (b[0] >> 10 & 3), zy = b[4], zx;
        if (zy > 0x2000) continue;
        zy = zy ? (0x400000 + zy / 2) / zy : 0x800000;
        if (!(b[0] & 0x4000)) { zx = b[5]; if (zx > 0x2000) continue; zx = zx ? (0x400000 + zx / 2) / zx : 0x800000; } else zx = zy;
        int ox = b[3] + offx - 96 - 3, oy = b[2] - 1;
        bool mx = b[6] & 0x100, my = b[6] & 0x200, shadow = b[6] & 0x80, flx = (b[0] & 0x1000) && !mx, fly = b[0] & 0x2000;
        ox = (ox + 0x5d) & 0x3ff; if (ox >= 768) ox -= 1024;
        oy = (-(oy + offy + 7)) & 0x3ff; if (oy >= 640) oy -= 1024;
        int view = hud_portrait(code, oy - 16) ? 0 : s.view;
        int cx0 = std::max(ox - 0x200, 16 - extra + view), cx1 = std::min(ox + 0x1ff, 16 - extra + view + W - 1), cy0 = std::max(oy - 0x100, 16), cy1 = std::min(oy + 0xff, 239);
        ox -= (int)(((int64_t)zx * w) >> 13); oy -= (int)(((int64_t)zy * h) >> 13);
        for (int y = 0; y < h; y++) {
            int sy = oy + (int)(((int64_t)zy * y + 2048) >> 12), zh = oy + (int)(((int64_t)zy * (y + 1) + 2048) >> 12) - sy;
            if (zh <= 0) continue;
            for (int x = 0; x < w; x++) {
                int sx = ox + (int)(((int64_t)zx * x + 2048) >> 12), zwd = ox + (int)(((int64_t)zx * (x + 1) + 2048) >> 12) - sx;
                if (zwd <= 0) continue;
                int c = code; bool fx, fy;
                if (mx) { if ((!flx) ^ (2 * x < w)) { c += w - x - 1; fx = true; } else { c += x; fx = false; } }
                else { c += flx ? w - 1 - x : x; fx = flx; }
                if (my) { if ((!fly) ^ (2 * y >= h)) { c += 8 * (h - y - 1); fy = true; } else { c += 8 * y; fy = false; } }
                else { c += 8 * (fly ? h - 1 - y : y); fy = fly; }
                c = (c & 0x3f) | (code & ~0x3f);
                SpriteCell q{}; int ofs = extra - view - 16;
                q.x0 = std::max(sx, cx0) + ofs; q.x1 = std::min(sx + zwd, cx1 + 1) + ofs; q.y0 = std::max(sy, cy0) - 16; q.y1 = std::min(sy + zh, cy1 + 1) - 16;
                if (q.x0 >= q.x1 || q.y0 >= q.y1) continue;
                q.x = sx + ofs; q.y = sy - 16; q.w = zwd; q.h = zh; q.code = c & 0x7fff; q.col = col; q.rank = rank; q.glow = glow_kind(q.code);
                q.flags = (fx ? CELL_FX : 0) | (fy ? CELL_FY : 0) | (shadow ? CELL_SHADOW : 0);
                out.push_back(q);
            }
        }
    }
}
static void draw_sprites(const std::vector<SpriteCell> &cells, uint16_t *bm, uint8_t *pm, int W) {
    static const uint32_t MASK[4] = {0x80000000u, 0x800000f0u, 0x800000fcu, 0x800000feu};
    for (auto &q : cells) {
        const uint8_t *g = &spr_px[((size_t)q.code * 256) & (spr_px.size() - 1)];
        uint32_t stx = (16 << 16) / q.w, sty = (16 << 16) / q.h, mask = MASK[q.rank];
        for (int y = q.y0; y < q.y1; y++) {
            int v = ((y - q.y) * sty) >> 16; if (q.flags & CELL_FY) v = 15 - v;
            for (int x = q.x0; x < q.x1; x++) {
                int u = ((x - q.x) * stx) >> 16; if (q.flags & CELL_FX) u = 15 - u;
                uint8_t p = g[v * 16 + u]; if (!p) continue;
                size_t at = (size_t)y * W + x;
                bool vis = !((1u << (pm[at] & 31)) & mask);
                if (p == 15 && (q.flags & CELL_SHADOW)) { if (!(pm[at] & 0x80) && vis) { bm[at] |= 0x8000; pm[at] |= 0x80; } }
                else { if (vis) bm[at] = q.col << 4 | p; pm[at] = 31; }
            }
        }
    }
}
static void render(int extra, uint32_t *rgb, VideoState *snap) {
    int W = NATIVE_W + 2 * extra;
    static uint16_t bm[MAX_W * H]; static uint8_t pm[MAX_W * H];
    int pl[16]; std::fill(pl, pl + 16, -1); bool assoc = true;
    for (int l = 0; l < 4; l++) {
        int y = s.vr[8 + l], x = s.vr[12 + l];
        if ((y & 0x1b) == 3 && (x & 0x1b) == 3) assoc = false;
        for (int r = 0; r <= (y & 3); r++) for (int c = 0; c <= (x & 3); c++) { int &p = pl[(((y >> 3) + r) & 3) << 2 | (((x >> 3) + c) & 3)]; if (p < 0) p = l; }
    }
    int cb[4] = {32 * (s.pri[9] & 3), 32 * (s.pri[9] >> 4 & 3), 16 * (s.pri[10] & 7), 16 * (s.pri[10] >> 3 & 7)}, tb[4];
    for (int i = 0; i < 4; i++) tb[i] = ((s.vr[0x1c] >> (i * 4) & 15) | s.tilebank << 4) << 10;
    int lay[3] = {0, 1, 3}, lp[3] = {s.pri[0], s.pri[2], s.pri[4]};
    auto sw = [&](int a, int b) { if (lp[a] < lp[b]) { std::swap(lp[a], lp[b]); std::swap(lay[a], lay[b]); } };
    sw(0, 1); sw(0, 2); sw(1, 2);
    static std::vector<SpriteCell> own; std::vector<SpriteCell> &cells = snap ? snap->cells : own;
    list_sprites(extra, W, lp, cells);
    uint32_t pal[2][2048];
    for (int i = 0; i < 2048; i++) {
        int v = s.pal[i * 2] << 8 | s.pal[i * 2 + 1], c[3] = {v & 31, v >> 5 & 31, v >> 10 & 31}; pal[0][i] = pal[1][i] = 0xff000000u;
        for (int k = 0; k < 3; k++) { int e = c[k] << 3 | c[k] >> 2; pal[0][i] |= e << (8 * k); pal[1][i] |= (uint32_t)(e * 6 / 10) << (8 * k); }
    }
    bool black = extra && !in_level(); // still screens park unused graphics off-screen
    if (snap) {
        VideoState &q = *snap; static const int xo[4] = {7, 5, 3, 1}; int sbank = (s.vr[0x18] >> 1 & 0xc) | (s.vr[0x18] & 3);
        q.extra = extra; q.black_margins = black; q.assoc = assoc; memcpy(q.pal, pal, sizeof pal);
        std::copy(pl, pl + 16, q.page_layer); std::copy(cb, cb + 4, q.cbase); std::copy(tb, tb + 4, q.tbank); std::copy(lay, lay + 3, q.lay);
        for (int l = 0; l < 4; l++) q.layer[l] = {s.vr[8 + l] >> 3 & 3, (s.vr[8 + l] & 3) + 1, s.vr[12 + l] >> 3 & 3, (s.vr[12 + l] & 3) + 1,
            (int16_t)s.vr[20 + l] + xo[l], (int16_t)s.vr[16 + l], s.vr[5] >> (l * 2) & 3, (sbank << 11) + (l << 9), board(l) ? 0 : s.view, board(l)};
        for (int pg = 0; pg < VRAM_PAGES; pg++) { bool map = extra && pg < 16 && ml[pg].ok;
            for (int i = 0; i < 2048; i++) { Tile &d = q.tiles[pg * 2048 + i]; d.in_view = d.margin = s.vram[(pg << 12) + i * 2 + 1]; d.margin_ok = 1;
                if (map) { bool v; d.margin = map_tile(ml[pg], i & 63, i >> 6, v); d.margin_ok = v; } } }
    }
    if (!rgb) return;
    memset(bm, 0, sizeof bm); memset(pm, 0, sizeof pm);
    for (int i = 0; i < 3; i++) if (debug_layers >> lay[i] & 1) draw_layer(lay[i], 1 << i, extra, bm, pm, W, pl, assoc, cb, tb);
    if (debug_layers & 16) draw_sprites(cells, bm, pm, W);
    if (debug_layers & 4) draw_layer(2, 0, extra, bm, pm, W, pl, assoc, cb, tb);
    for (int i = 0; i < W * H; i++) rgb[i] = pal[bm[i] >> 15][bm[i] & 0x7ff];
    if (black) for (int y = 0; y < H; y++) { std::fill_n(rgb + y * W, extra, 0xff000000u); std::fill_n(rgb + y * W + W - extra, extra, 0xff000000u); }
}

// ---------------------------------------------------------------- scheduling
static void nmi_poll() { if (!s.nmi_block && !s.nmi_line) { s.nmi_line = 1; z80_gen_nmi(&zc); } }
static void run_unit(std::vector<int16_t> &audio) { // 16 us: 192 68000 cycles, 96 Z80 cycles, one 62.5 kHz sample
    int want = 192 - s.m68_over;
    if (want > 0) s.m68_over = m68k_execute(want) - want; else s.m68_over = -want;
    nmi_poll(); // SH1 pulse
    int zwant = 96 - s.z_over, done = 0;
    while (done < zwant) {
        uint32_t block = s.nmi_block; unsigned long c0 = zc.cyc; z80_step(&zc); done += (int)(zc.cyc - c0);
        if (block) s.nmi_block = 0;
    }
    s.z_over = done - zwant;
    ymfm::ym2151::output_data o; ym.generate(&o); ymif.tick(64);
    int32_t k[2] = {0, 0}; k260_play(k);
    for (int i = 0; i < 2; i++) audio.push_back((int16_t)std::clamp(o.data[i] / 2 + (int)(std::clamp(k[i], -32768, 32767) * 0.375), -32768, 32767));
}
void reset() {
    uint8_t nv[128]; memcpy(nv, s.nv, 128);
    memset(&s, 0, sizeof s); memcpy(s.nv, nv, 128); s.elocked = 1; vr_update();
    s.in0h = s.in0l = 0xff; s.in1h = 0x07; s.in1l = 0xff;
    m68k_init(); m68k_set_cpu_type(M68K_CPU_TYPE_68000); m68k_pulse_reset();
    z80_init(&zc); zc.read_byte = zr; zc.write_byte = zw; zc.port_in = zin; zc.port_out = zout;
    ym.reset(); s.nmi_line = 1; z80_gen_nmi(&zc);
}
bool in_level() { // the current map pointer is a data ROM address while a stage, race or demo is running
    uint32_t v = s.ram[0x4124] << 24 | s.ram[0x4125] << 16 | s.ram[0x4126] << 8 | s.ram[0x4127];
    return v >= 0x80000 && v < 0x100000;
}
static void update_view(int extra) {
    for (auto &m : ml) m.ok = false;
    if (!extra || !in_level()) { s.view = 0; s.view_map = 0; return; }
    for (int l : {0, 1, 3}) link_maps(l);
    if (!ml[0].ok) { s.view_map = 0; if (s.vr[5] & 3 && (s.vr[5] & 3) == 2) s.view = 0; return; }
    int scr = ram32(0x414e) >> 8, end = ram32(0x4174) >> 8, first = scr - 1, want = 0; // map pixel at the native left edge
    if (ml[1].ok) first = std::min(first, (ram32(0x415a) >> 8) - 1);
    if (ml[5].ok) first = std::min(first, (ram32(0x4166) >> 8) - 1); // far sky or near scenery on a third layer
    if (end > 0 && scr <= end) want = -std::clamp(extra - (end - scr), 0, extra);
    if (first < extra - (want < 0 ? -want : 0) && !want) want = std::clamp(extra - first, 0, extra + 1);
    uint32_t map = ram32(0x4124);
    s.view = want; s.view_map = map; // follows the camera exactly, so nothing outside the map ever shows
}
void render_only(int extra, uint32_t *rgb, VideoState *snap) { update_view(extra); render(extra, rgb, snap); }
const std::vector<uint8_t> &tile_pixels() { return tile_px; }
const std::vector<uint8_t> &sprite_pixels() { return spr_px; }
int view_shift() { return s.view; }
void run_frame(const Input &in, int extra, uint32_t *rgb, std::vector<int16_t> &audio, VideoState *snap) {
    s.in0l = ~in.p[0]; s.in1l = ~in.p[1];
    s.in0h = 0xff & ~((in.coin[0] ? 1 : 0) | (in.coin[1] ? 2 : 0) | (in.service ? 4 : 0));
    s.in1h = in.test ? 0 : 4;
    for (int line = 0; line < 262; line++) {
        if (line == 240) {
            update_view(extra);
            if (rgb || snap) render(extra, rgb, snap);
            if (s.vr[3] & 1) { s.irq = 1; m68k_set_irq(5); } }
        for (int u = 0; u < 4; u++) run_unit(audio);
    }
}
extern "C" int ax_int_ack(int) { s.irq = 0; m68k_set_irq(0); return M68K_INT_ACK_AUTOVECTOR; }

// ---------------------------------------------------------------- state
std::vector<uint8_t> save_state() {
    std::vector<uint8_t> v(8 + sizeof s + sizeof zc + m68k_context_size());
    uint32_t hd[2] = {0x31585341, prog_crc}; uint8_t *p = v.data();
    memcpy(p, hd, 8); p += 8; memcpy(p, &s, sizeof s); p += sizeof s; memcpy(p, &zc, sizeof zc); p += sizeof zc; m68k_get_context(p);
    std::vector<uint8_t> yb; ymfm::ymfm_saved_state y2(yb, true); ym.save_restore(y2);
    v.insert(v.end(), yb.begin(), yb.end());
    return v;
}
bool load_state(const std::vector<uint8_t> &v) {
    size_t base = 8 + sizeof s + sizeof zc + m68k_context_size(); uint32_t hd[2];
    if (v.size() <= base) return false;
    memcpy(hd, v.data(), 8); if (hd[0] != 0x31585341 || hd[1] != prog_crc) return false;
    const uint8_t *p = v.data() + 8; memcpy(&s, p, sizeof s); p += sizeof s; memcpy(&zc, p, sizeof zc); p += sizeof zc;
    ax_cpu_restore(p);
    zc.read_byte = zr; zc.write_byte = zw; zc.port_in = zin; zc.port_out = zout; zc.userdata = nullptr;
    std::vector<uint8_t> yb(v.begin() + base, v.end()); uint32_t t[2] = {s.ytimer[0], s.ytimer[1]}; uint8_t on[2] = {s.yton[0], s.yton[1]};
    ymfm::ymfm_saved_state y(yb, false); ym.save_restore(y);
    for (int i = 0; i < 2; i++) { s.ytimer[i] = t[i]; s.yton[i] = on[i]; }
    return true;
}
void set_option(int off, uint8_t v) { // same bytes the service menu writes: sum at 0, complement at 2
    if (s.nv[off] == v) return;
    uint16_t sum = (uint16_t)((s.nv[0] << 8 | s.nv[1]) + v - s.nv[off]);
    s.nv[off] = v; s.nv[0] = sum >> 8; s.nv[1] = (uint8_t)sum; s.nv[2] = (uint8_t)~s.nv[0]; s.nv[3] = (uint8_t)~s.nv[1];
}
uint8_t get_option(int off) { return s.nv[off]; }
void keep_lives(int n) { if (!in_level()) return; for (int a : {0x4604, 0x4624}) if (s.ram[a] >= 1 && s.ram[a] < n) s.ram[a] = (uint8_t)n; }
void factory_nvram() { memcpy(s.nv, nv_default, 128); }
uint8_t *nvram() { return s.nv; }
uint8_t *work_ram() { return s.ram; }
uint8_t *prog_rom() { return prog.data(); }
uint16_t *sprite_ram() { return s.spr; }
uint16_t *tile_ram() { return s.vram; }
uint16_t *tile_regs() { return s.vr; }
int program_id() { return (int)prog_crc; }
} // namespace ax

extern "C" {
unsigned int m68k_read_memory_8(unsigned int a) { return ax::r8(a); }
unsigned int m68k_read_memory_16(unsigned int a) { unsigned h = ax::r8(a); return h << 8 | ax::r8(a + 1); }
unsigned int m68k_read_memory_32(unsigned int a) { unsigned h = m68k_read_memory_16(a); return h << 16 | m68k_read_memory_16(a + 2); }
void m68k_write_memory_8(unsigned int a, unsigned int v) { ax::w8(a, v); }
void m68k_write_memory_16(unsigned int a, unsigned int v) {
    ax::w8(a, v >> 8); ax::w8(a + 1, v);
    if ((a & 0xffffff) == 0x380802) ax::prot_go();
}
void m68k_write_memory_32(unsigned int a, unsigned int v) { m68k_write_memory_16(a, v >> 16); m68k_write_memory_16(a + 2, v & 0xffff); }
unsigned int m68k_read_disassembler_8(unsigned int a) { return ax::r8(a); }
unsigned int m68k_read_disassembler_16(unsigned int a) { return m68k_read_memory_16(a); }
unsigned int m68k_read_disassembler_32(unsigned int a) { return m68k_read_memory_32(a); }
}
