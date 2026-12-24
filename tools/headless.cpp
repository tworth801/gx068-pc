// Test tool. Script lines: "frame key 0/1", "frame shot file.png", "frame ram file", "frame save/load file", "frame poke addr val"
#include "machine.h"
#include "miniz.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
using namespace ax;
int main(int c, char **v) {
    if (c < 5) { puts("headless rom.zip frames extra script [audio.raw]"); return 1; }
    std::string e; if (!load_roms(v[1], e)) { puts(e.c_str()); return 1; }
    int n = atoi(v[2]), ex = atoi(v[3]); std::multimap<int, std::string> ev; std::ifstream f(v[4]); std::string l;
    while (std::getline(f, l)) { std::istringstream i(l); int t; std::string r; if (i >> t) { std::getline(i, r); ev.insert({t, r}); } }
    bool inf = false; if (getenv("FREE")) { set_option(OPT_FREE_PLAY, 1); inf = true; } if (getenv("NOLIMIT")) set_option(OPT_CONTINUE_LIMIT, 0); if (!getenv("INF")) inf = false;
    reset(); Input in; std::vector<uint32_t> px(MAX_W * H); std::vector<int16_t> au, all; std::map<uint32_t, int> freeze;
    for (int t = 0; t < n; t++) {
        auto r = ev.equal_range(t); std::vector<std::string> post;
        for (auto i = r.first; i != r.second; ++i) {
            std::istringstream q(i->second); std::string k, a; q >> k >> a; int on = atoi(a.c_str()); int p = 0; std::string kk = k;
            if (k[0] == '2') { p = 1; kk = k.substr(1); }
            static const std::map<std::string, int> b{{"left", 1}, {"right", 2}, {"up", 4}, {"down", 8}, {"b1", 16}, {"b2", 32}, {"start", 128}};
            if (b.count(kk)) { if (on) in.p[p] |= b.at(kk); else in.p[p] &= ~b.at(kk); }
            else if (kk == "coin") in.coin[p] = on; else if (k == "test") in.test = on; else if (k == "service") in.service = on;
            else if (k == "layers") debug_layers = strtol(a.c_str(), 0, 16);
            else if (k == "poke" || k == "freeze") { std::string b2; q >> b2; uint32_t ad = strtoul(a.c_str(), 0, 16); int val = strtol(b2.c_str(), 0, 16); if (k == "freeze") freeze[ad] = val; else work_ram()[ad & 0x7fff] = val; }
            else if (k == "load") { std::ifstream g(a, std::ios::binary); std::vector<uint8_t> d((std::istreambuf_iterator<char>(g)), {}); printf("load %d\n", load_state(d)); }
            else post.push_back(i->second);
        }
        for (auto &z : freeze) work_ram()[z.first & 0x7fff] = z.second;
        if (inf) keep_lives(3);
        au.clear(); run_frame(in, ex, px.data(), au); if (c > 5) all.insert(all.end(), au.begin(), au.end());
        for (auto &s : post) {
            std::istringstream q(s); std::string k, a; q >> k >> a;
            if (k == "shot") { size_t z; int W = NATIVE_W + 2 * ex; void *p = tdefl_write_image_to_png_file_in_memory(px.data(), W, H, 4, &z); std::ofstream(a, std::ios::binary).write((char *)p, z); mz_free(p); }
            if (k == "ram") std::ofstream(a, std::ios::binary).write((char *)work_ram(), 0x8000);
            if (k == "nv") std::ofstream(a, std::ios::binary).write((char *)nvram(), 128);
            if (k == "save") { auto d = save_state(); std::ofstream(a, std::ios::binary).write((char *)d.data(), d.size()); }
            if (k == "ramlog") { static FILE *rl = fopen("ramlog.bin", "wb"); fwrite(work_ram(), 1, 0x8000, rl); fflush(rl); }
            if (k == "regs") { for (int i = 0; i < 32; i++) printf("%04x ", tile_regs()[i]); puts(""); }
        }
    }
    if (c > 5) std::ofstream(v[5], std::ios::binary).write((char *)all.data(), all.size() * 2);
}
