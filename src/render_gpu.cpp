#include "render_gpu.h"
#include "gl.h"
#include "machine.h"
#include "omniscale.h"
#include <algorithm>
#include <cstring>
#include <string>
using namespace ax;
namespace gpu {
// ------------------------------------------------------------------ shaders
static const char *VS_FULL = "#version 330 core\nout vec2 uv; void main(){ vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2); uv=vec2(p.x,1.0-p.y); gl_Position=vec4(p*2.0-1.0,0,1);}";
// All four scenery layers at once, as colour numbers (0 = transparent). Same rules as draw_layer in machine.cpp.
static const char *FS_LAYERS = R"(#version 330 core
layout(location=0) out uint o0; layout(location=1) out uint o1; layout(location=2) out uint o2; layout(location=3) out uint o3;
uniform usampler2D vram, tiles; uniform int extra, assoc, page_layer[16]; uniform int cbase[4], tbank[4];
uniform ivec4 scroll[4], place[4]; uniform int board[4]; // scroll: rs rn cs cn, place: dx dy mode line_base
uniform int view[4];
int wrap(int a, int n){ return ((a % n) + n) % n; }
uint layer(int l, ivec2 p){
  int h = scroll[l].y * 256, w = scroll[l].w * 512, dy = place[l].y, dx = place[l].x;
  int nx = p.x - extra + view[l]; bool outside = nx < 0 || nx >= 288; if (outside && board[l] != 0) return 0u;
  int sy = wrap(p.y + 16 + dy, h);
  if (place[l].z == 2) { int idx = ((scroll[l].y == 1 ? p.y + 16 + dy : sy) & 511) & ~7, a = place[l].w + idx;
    int v = int(texelFetch(vram, ivec2(a & 63, a >> 6), 0).r); dx = (v >= 32768 ? v - 65536 : v) + 7 - 2 * l; }
  int sx = wrap(16 + nx + dx, w);
  int page = ((scroll[l].x + (sy >> 8)) & 3) << 2 | ((scroll[l].z + (sx >> 9)) & 3);
  if (page_layer[page] != l && (assoc != 0 || page_layer[page] < 0)) return 0u;
  uvec4 t = texelFetch(vram, ivec2((sx & 511) >> 3, page * 32 + ((sy & 255) >> 3)), 0);
  if (outside && t.b == 0u) return 0u;
  uint c = outside ? t.g : t.r; int fx = (c & 0x1000u) != 0u ? 7 - (sx & 7) : sx & 7;
  int n = int(c & 0x3ffu) | tbank[int(c >> 10 & 3u)], a = (n * 64 + (sy & 7) * 8 + fx) & 0x1fffff;
  uint q = texelFetch(tiles, ivec2(a & 2047, a >> 11), 0).r;
  return q == 0u ? 0u : ((uint(cbase[l]) + (c >> 13)) & 0x7fu) << 4 | q; }
void main(){ ivec2 p = ivec2(gl_FragCoord.xy); o0 = layer(0,p); o1 = layer(1,p); o2 = layer(2,p); o3 = layer(3,p); })";
// Sprites: one quad per 16x16 cell. Depth = list order, so the first in the list wins, as on the board.
static const char *VS_CELL = R"(#version 330 core
uniform isampler2D cells; uniform ivec2 size; flat out ivec4 org, inf;
void main(){ int n = gl_InstanceID; ivec2 a = ivec2((n & 255) * 3, n >> 8);
  ivec4 r = texelFetch(cells, a, 0); org = texelFetch(cells, a + ivec2(1,0), 0); inf = texelFetch(cells, a + ivec2(2,0), 0);
  ivec2 k = ivec2(gl_VertexID & 1, gl_VertexID >> 1); vec2 p = vec2(k.x == 0 ? r.x : r.z, k.y == 0 ? r.y : r.w);
  gl_Position = vec4(p / vec2(size) * 2.0 - 1.0, float(n + 1) / 8192.0 * 2.0 - 1.0, 1); })";
#define CELL_PIXEL R"(#version 330 core
flat in ivec4 org, inf; uniform usampler2D gfx;
uint pixel(){ ivec2 d = ivec2(gl_FragCoord.xy) - org.xy; ivec2 u = (d * ((16 << 16) / org.zw)) >> 16;
  if ((inf.z & 1) != 0) u.x = 15 - u.x; if ((inf.z & 2) != 0) u.y = 15 - u.y;
  int a = (inf.x & 0x7fff) * 256 + u.y * 16 + u.x; return texelFetch(gfx, ivec2(a & 4095, a >> 12), 0).r; }
)"
// inf: code, colour | rank << 8, flags, glow.  Result: colour number 11 bits, rank 2 bits, glow 2 bits, present
static const char *FS_CELL = CELL_PIXEL R"(out uint o; void main(){ uint p = pixel(); if (p == 0u || (p == 15u && (inf.z & 4) != 0)) discard;
  o = uint(inf.y & 0x7f) << 4 | p | uint(inf.y >> 8) << 11 | uint(inf.w) << 13 | 0x8000u; })";
static const char *FS_SHADOW = CELL_PIXEL R"(out vec4 o; void main(){ if (pixel() != 15u || (inf.z & 4) == 0) discard; o = vec4(float(4 - (inf.y >> 8)) / 4.0); })";
// Common mixing rules. L = scenery back to front, S = front-most sprite pixel, H = nearest shadow in front of S (r) and any shadow (g)
#define MIX_COMMON R"(#version 330 core
in vec2 uv; uniform usampler2D L0, L1, L2, LT, S; uniform sampler2D H; uniform sampler2D pal; uniform ivec2 size; uniform int extra, black;
vec4 colour(uint i, int dark){ return vec4(texelFetch(pal, ivec2(int(i & 0x7ffu), dark), 0).rgb, 1); }
int rank_of(float v){ return 4 - int(v * 4.0 + 0.5); } // 4 = none
bool margin(int x){ return black != 0 && (x < extra || x >= size.x - extra); }
)"
static const char *FS_NATIVE = MIX_COMMON R"(
layout(location=0) out vec4 o; layout(location=1) out vec4 glow; uniform int want_glow;
void main(){ ivec2 p = ivec2(gl_FragCoord.xy); glow = vec4(0); if (margin(p.x)) { o = vec4(0,0,0,1); return; }
  uint a = texelFetch(L0,p,0).r, b = texelFetch(L1,p,0).r, c = texelFetch(L2,p,0).r, t = texelFetch(LT,p,0).r, s = texelFetch(S,p,0).r;
  int top = c != 0u ? 3 : b != 0u ? 2 : a != 0u ? 1 : 0; // a sprite of rank r is visible when top <= 3 - r
  if (t != 0u) { o = colour(t, 0); return; }
  if (s != 0u && top <= 3 - int(s >> 11 & 3u)) { o = colour(s, 0); int g = int(s >> 13 & 3u);
    if (g != 0 && want_glow != 0) { vec3 l = pow(o.rgb, vec3(2.2)); float m = max(o.r, max(o.g, o.b)); glow = vec4(l * smoothstep(0.35, 0.95, m) * (g == 2 ? vec3(1.0, 0.66, 0.34) : vec3(0.75, 0.9, 0.9)), 1); }
    return; }
  int r = rank_of(texelFetch(H,p,0).r); o = colour(c != 0u ? c : b != 0u ? b : a, r < 4 && top <= 3 - r ? 1 : 0); })";
// The same planes in real colours, ready for smoothing: scenery, text and sprites each keep their own outline.
static const char *FS_PLANES = MIX_COMMON R"(
layout(location=0) out vec4 o0; layout(location=1) out vec4 o1; layout(location=2) out vec4 o2; layout(location=3) out vec4 o3; layout(location=4) out vec4 o4; layout(location=5) out vec4 o5;
vec4 c(uint i){ return i == 0u ? vec4(0) : colour(i, 0); }
// The scenery is full of dots that only suggest an in-between colour: melt neighbours that differ little, keep real outlines.
vec4 scenery(usampler2D l, ivec2 p){ vec4 m = c(texelFetch(l,p,0).r); if (m.a == 0.0) return m; vec3 s = m.rgb * 2.0; float w = 2.0;
  for (int y = -1; y <= 1; y++) for (int x = -1; x <= 1; x++) { if (x == 0 && y == 0) continue; vec4 q = c(texelFetch(l, clamp(p + ivec2(x,y), ivec2(0), size - 1), 0).r); if (q.a == 0.0) continue;
    vec3 e = q.rgb - m.rgb; float k = exp(-dot(e,e) / 0.022) * (x == 0 || y == 0 ? 2.0 : 1.0); s += q.rgb * k; w += k; }
  return vec4(s / w, 1); }
void main(){ ivec2 p = ivec2(gl_FragCoord.xy); o0 = scenery(L0,p); o1 = scenery(L1,p); o2 = scenery(L2,p); o3 = c(texelFetch(LT,p,0).r);
  uint s = texelFetch(S,p,0).r; o4 = c(s);
  // Shadow plane: alpha = present, red = rank. Continued one pixel under the sprites, so their smoothed edge has shadow behind it.
  float v = texelFetch(H,p,0).r; if (s != 0u) { v = texelFetch(H,p,0).g; for (int y = -1; y <= 1; y++) for (int x = -1; x <= 1; x++) { ivec2 q = clamp(p + ivec2(x,y), ivec2(0), size - 1); if (texelFetch(S,q,0).r == 0u) v = max(v, texelFetch(H,q,0).r); } }
  o5 = vec4(v, 0, 0, v > 0.0 ? 1.0 : 0.0); })";
static const char *FS_LINES_HEAD = R"(#version 330 core
in vec2 uv; out vec4 o; uniform sampler2D P0, P1, P2, P3, P4, P5, pal; uniform usampler2D S; uniform sampler2D bloom0, bloom1, native, emit;
uniform ivec2 size; uniform vec2 dst; uniform int extra, black, lines, crt, used; uniform float glow;
vec4 texel(int n, ivec2 p){ p = clamp(p, ivec2(0), size - 1);
  if (n == 0) return texelFetch(P0,p,0); if (n == 1) return texelFetch(P1,p,0); if (n == 2) return texelFetch(P2,p,0); if (n == 3) return texelFetch(P3,p,0);
  if (n == 4) return texelFetch(P4,p,0); return vec4(0,0,0,texelFetch(P5,p,0).a); }
)";
static const char *FS_LINES_MAIN = R"(
int srank(ivec2 p){ uint s = texelFetch(S, clamp(p, ivec2(0), size - 1), 0).r; return s == 0u ? 4 : int(s >> 11 & 3u); }
int hrank(ivec2 p){ return 4 - int(texelFetch(P5, clamp(p, ivec2(0), size - 1), 0).r * 4.0 + 0.5); }
vec4 plane(int n){ if ((used >> n & 1) == 0) return vec4(0); coarse = n < 3 ? 5.0 : 1.0; return scale(n, uv, vec2(size), dst); }
vec3 smooth_picture(){
  ivec2 i = ivec2(floor(uv * vec2(size))); vec2 f = fract(uv * vec2(size)); ivec2 d = ivec2(f.x > 0.5 ? 1 : -1, f.y > 0.5 ? 1 : -1);
  ivec2 a = i + ivec2(d.x,0), b = i + ivec2(0,d.y), c = i + d;
  int sr = srank(i); if (sr == 4) sr = min(srank(a), min(srank(b), srank(c)));
  int hr = hrank(i); if (hr == 4) hr = min(hrank(a), min(hrank(b), hrank(c)));
  vec4 sp = sr < 4 ? plane(4) : vec4(0); float sh = hr < 4 ? 1.0 - 0.4 * plane(5).a : 1.0;
  vec4 t = plane(3); vec3 col = t.rgb; float left = 1.0 - t.a; // from front to back
  for (int k = 3; k >= 0 && left > 0.002; k--) { // k = number of scenery layers that lie behind this step
    if (sr == 3 - k) { col += left * sp.rgb; left *= 1.0 - sp.a; if (left <= 0.002) break; }
    vec4 q = k == 0 ? vec4(texelFetch(pal, ivec2(0), 0).rgb, 1) : plane(k - 1);
    col += left * q.rgb * (hr <= 3 - k ? sh : 1.0); left *= 1.0 - q.a; }
  return col; }
vec3 sharp(vec2 c){ vec2 p=c*vec2(size), s=max(floor(dst/vec2(size)),vec2(1.0)), f=fract(p)-0.5, r=0.5-0.5/s;
  vec2 q=(f-clamp(f,-r,r))*s+0.5; return texture(native,(floor(p)+q)/vec2(size)).rgb; }
void main(){
  float x = uv.x * float(size.x); if (black != 0 && (x < float(extra) || x >= float(size.x - extra))) { o = vec4(0,0,0,1); return; }
  vec3 c = lines == 1 ? smooth_picture() : lines == 2 ? texture(native, uv).rgb : sharp(uv);
  if (glow > 0.0) { vec3 g = (texture(bloom0, uv).rgb * 0.9 + texture(bloom1, uv).rgb * 1.6) * glow;
    vec3 own = texture(emit, uv).rgb; g *= 1.0 - 0.75 * min(1.0, max(own.r, max(own.g, own.b)) * 1.5); // keep the drawing of the flame itself
    if (max(g.r, max(g.g, g.b)) > 0.0008) c = pow(1.0 - (1.0 - pow(clamp(c, 0.0, 1.0), vec3(2.2))) * exp(-g), vec3(1.0/2.2)); }
  if (crt != 0) { vec2 src = vec2(size); c = pow(c, vec3(2.2)); float y = fract(uv.y*src.y)-0.5; float l = dot(c, vec3(0.3,0.59,0.11));
    float k = dst.y/src.y >= 3.0 ? exp(-y*y*mix(9.0,4.0,l)) : 0.9; c *= k*1.25; int m = int(gl_FragCoord.x)%3;
    if (dst.y/src.y >= 4.0) c *= vec3(m==0?1.08:0.94,m==1?1.08:0.94,m==2?1.08:0.94); c = pow(clamp(c,0.0,1.0), vec3(1.0/2.2)); }
  o = vec4(c, 1); })";
static const char *FS_BLUR = R"(#version 330 core
in vec2 uv; out vec4 o; uniform sampler2D t; uniform ivec2 dir; uniform float sigma;
void main(){ ivec2 p = ivec2(gl_FragCoord.xy), n = textureSize(t, 0); vec3 s = vec3(0); float w = 0.0; int r = int(sigma * 3.0);
  for (int i = -r; i <= r; i++) { float k = exp(-float(i*i) / (2.0*sigma*sigma)); ivec2 q = p + dir * i; w += k; if (all(greaterThanEqual(q, ivec2(0))) && all(lessThan(q, n))) s += texelFetch(t, q, 0).rgb * k; }
  o = vec4(s / w, 1); })";

// ------------------------------------------------------------------ objects
enum { T_VRAM, T_TILES, T_GFX, T_CELLS, T_PAL, T_L0, T_L1, T_L2, T_L3, T_S, T_DEPTH, T_H, T_NATIVE, T_EMIT, T_B0, T_B1, T_TMP, T_P0, T_P1, T_P2, T_P3, T_P4, T_P5, T_COUNT };
static GLuint tex[T_COUNT], vao, f_layers, f_sprites, f_shadow, f_native, f_planes, f_blur, p_layers, p_cell, p_shadow, p_native, p_planes, p_final, p_blur;
static int W, extra, black, order[3], used; static bool ready, have_planes, has_glow, have_bloom, have_frame;
struct Fmt { GLint in; GLenum fmt, type; };
static const Fmt U8{GL_R8UI, GL_RED_INTEGER, GL_UNSIGNED_BYTE}, U16{GL_R16UI, GL_RED_INTEGER, GL_UNSIGNED_SHORT}, U16x4{GL_RGBA16UI, GL_RGBA_INTEGER, GL_UNSIGNED_SHORT},
    I16x4{GL_RGBA16I, GL_RGBA_INTEGER, GL_SHORT}, RGBA8{GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE}, F16{GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT}, DEPTH{GL_DEPTH_COMPONENT24, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT};
static void image(int t, const Fmt &f, int w, int h, const void *d) { glBindTexture(GL_TEXTURE_2D, tex[t]); glTexImage2D(GL_TEXTURE_2D, 0, f.in, w, h, 0, f.fmt, f.type, d); }
static void update(int t, const Fmt &f, int w, int h, const void *d) { glBindTexture(GL_TEXTURE_2D, tex[t]); glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, f.fmt, f.type, d); }
static GLuint fbo(std::initializer_list<int> c, int depth = -1) {
    GLuint f; pGenFramebuffers(1, &f); pBindFramebuffer(GL_FRAMEBUFFER, f); GLenum b[8]; int n = 0;
    for (int t : c) { pFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + n, GL_TEXTURE_2D, tex[t], 0); b[n] = GL_COLOR_ATTACHMENT0 + n; n++; }
    if (depth >= 0) pFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, tex[depth], 0);
    pDrawBuffers(n, b); if (pCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) ready = false;
    return f;
}
static GLint loc(GLuint p, const char *n) { return pGetUniformLocation(p, n); }
static void bind(GLuint p, int unit, const char *name, int t) { pActiveTexture(GL_TEXTURE0 + unit); glBindTexture(GL_TEXTURE_2D, tex[t]); pUniform1i(loc(p, name), unit); }
static void resize(int w) {
    W = w;
    for (int t : {T_L0, T_L1, T_L2, T_L3, T_S}) image(t, U16, W, H, nullptr);
    image(T_DEPTH, DEPTH, W, H, nullptr);
    for (int t : {T_H, T_NATIVE, T_P0, T_P1, T_P2, T_P3, T_P4, T_P5}) image(t, RGBA8, W, H, nullptr);
    for (int t : {T_EMIT, T_B0, T_B1, T_TMP}) image(t, F16, W, H, nullptr);
}
bool init() {
    p_layers = make_program(VS_FULL, FS_LAYERS, "layers"); p_cell = make_program(VS_CELL, FS_CELL, "sprites"); p_shadow = make_program(VS_CELL, FS_SHADOW, "shadows");
    p_native = make_program(VS_FULL, FS_NATIVE, "native"); p_planes = make_program(VS_FULL, FS_PLANES, "planes"); p_blur = make_program(VS_FULL, FS_BLUR, "blur");
    std::string f = std::string(FS_LINES_HEAD) + OMNI + FS_LINES_MAIN; p_final = make_program(VS_FULL, f.c_str(), "final");
    if (!p_layers || !p_cell || !p_shadow || !p_native || !p_planes || !p_final || !p_blur) return false;
    pGenVertexArrays(1, &vao); glGenTextures(T_COUNT, tex); ready = true;
    for (int t = 0; t < T_COUNT; t++) { glBindTexture(GL_TEXTURE_2D, tex[t]); bool lin = t == T_NATIVE || t == T_EMIT || t == T_B0 || t == T_B1;
        for (GLenum e : {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER}) glTexParameteri(GL_TEXTURE_2D, e, lin ? GL_LINEAR : GL_NEAREST);
        for (GLenum e : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T}) glTexParameteri(GL_TEXTURE_2D, e, GL_CLAMP_TO_EDGE); }
    image(T_VRAM, U16x4, 64, VRAM_PAGES * 32, nullptr); image(T_CELLS, I16x4, 768, 32, nullptr); image(T_PAL, RGBA8, 2048, 2, nullptr); resize(NATIVE_W);
    f_layers = fbo({T_L0, T_L1, T_L2, T_L3}); f_sprites = fbo({T_S}, T_DEPTH); f_shadow = fbo({T_H}, T_DEPTH); f_native = fbo({T_NATIVE, T_EMIT});
    f_planes = fbo({T_P0, T_P1, T_P2, T_P3, T_P4, T_P5}); f_blur = fbo({T_B0});
    pBindFramebuffer(GL_FRAMEBUFFER, 0); return ready;
}
void load_graphics() {
    if (!ready) return;
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1); pActiveTexture(GL_TEXTURE0);
    image(T_TILES, U8, 2048, 1024, tile_pixels().data()); image(T_GFX, U8, 4096, 2048, sprite_pixels().data()); have_frame = false;
}
static void mix_inputs(GLuint p) {
    pUseProgram(p); bind(p, 0, "L0", T_L0 + order[0]); bind(p, 1, "L1", T_L0 + order[1]); bind(p, 2, "L2", T_L0 + order[2]); bind(p, 3, "LT", T_L2);
    bind(p, 4, "S", T_S); bind(p, 5, "H", T_H); bind(p, 6, "pal", T_PAL); pUniform2i(loc(p, "size"), W, H); pUniform1i(loc(p, "extra"), extra); pUniform1i(loc(p, "black"), black);
}
static void full() { glDrawArrays(GL_TRIANGLES, 0, 3); }
void upload(const VideoState &v) {
    if (!ready) return;
    pActiveTexture(GL_TEXTURE0); glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    if (NATIVE_W + 2 * v.extra != W) resize(NATIVE_W + 2 * v.extra);
    extra = v.extra; black = v.black_margins; std::copy(v.lay, v.lay + 3, order); have_planes = have_bloom = false; have_frame = true; has_glow = false;
    update(T_VRAM, U16x4, 64, VRAM_PAGES * 32, v.tiles); update(T_PAL, RGBA8, 2048, 2, v.pal);
    static int16_t c[8192 * 12]; int n = std::min<int>((int)v.cells.size(), 8192);
    for (int i = 0; i < n; i++) { auto &q = v.cells[i]; int16_t r[12] = {q.x0, q.y0, q.x1, q.y1, q.x, q.y, q.w, q.h, (int16_t)q.code, (int16_t)(q.col | q.rank << 8), q.flags, q.glow}; memcpy(c + i * 12, r, sizeof r); has_glow |= q.glow != 0; }
    if (n) update(T_CELLS, I16x4, 768, (n + 255) / 256, c);

    glDisable(GL_BLEND); glDisable(GL_SCISSOR_TEST); glDisable(GL_CULL_FACE); glDisable(GL_DEPTH_TEST); glViewport(0, 0, W, H); pBindVertexArray(vao);
    pBindFramebuffer(GL_FRAMEBUFFER, f_layers); GLuint p = p_layers; pUseProgram(p); bind(p, 0, "vram", T_VRAM); bind(p, 1, "tiles", T_TILES);
    GLint sc[16], pl[16], bo[4], vi[4]; used = 1 << 4 | 1 << 5;
    for (int l = 0; l < 4; l++) { auto &q = v.layer[l]; GLint a[4] = {q.rs, q.rn, q.cs, q.cn}, b[4] = {q.dx, q.dy, q.mode, q.line_base}; memcpy(sc + l * 4, a, sizeof a); memcpy(pl + l * 4, b, sizeof b); bo[l] = q.board; vi[l] = q.view; }
    pUniform4iv(loc(p, "scroll"), 4, sc); pUniform4iv(loc(p, "place"), 4, pl); pUniform1iv(loc(p, "board"), 4, bo); pUniform1iv(loc(p, "view"), 4, vi);
    pUniform1iv(loc(p, "page_layer"), 16, v.page_layer); pUniform1iv(loc(p, "cbase"), 4, v.cbase); pUniform1iv(loc(p, "tbank"), 4, v.tbank); pUniform1i(loc(p, "extra"), extra); pUniform1i(loc(p, "assoc"), v.assoc);
    full();
    // a layer whose page belongs to another layer is empty: skip it when smoothing
    for (int k = 0; k < 4; k++) { int l = k < 3 ? v.lay[k] : 2; auto &q = v.layer[l]; bool any = !v.assoc;
        for (int r = 0; r < q.rn; r++) for (int s = 0; s < q.cn; s++) any |= v.page_layer[((q.rs + r) & 3) << 2 | ((q.cs + s) & 3)] == l;
        if (any) used |= 1 << k; }

    static const GLuint zero[4] = {}; static const float zf[4] = {}, one = 1;
    glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LESS); glDepthMask(GL_TRUE);
    pBindFramebuffer(GL_FRAMEBUFFER, f_sprites); pClearBufferuiv(GL_COLOR, 0, zero); pClearBufferfv(GL_DEPTH, 0, &one);
    auto cells = [&](GLuint q) { pUseProgram(q); bind(q, 0, "cells", T_CELLS); bind(q, 1, "gfx", T_GFX); pUniform2i(loc(q, "size"), W, H); if (n) pDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, n); };
    cells(p_cell);
    pBindFramebuffer(GL_FRAMEBUFFER, f_shadow); glDepthMask(GL_FALSE); pClearBufferfv(GL_COLOR, 0, zf); glEnable(GL_BLEND); pBlendEquation(GL_MAX); glBlendFunc(GL_ONE, GL_ONE);
    glColorMask(1, 0, 0, 0); cells(p_shadow); glDisable(GL_DEPTH_TEST); glColorMask(0, 1, 0, 0); cells(p_shadow);
    glColorMask(1, 1, 1, 1); glDepthMask(GL_TRUE); pBlendEquation(GL_FUNC_ADD); glDisable(GL_BLEND);

    pBindFramebuffer(GL_FRAMEBUFFER, f_native); mix_inputs(p_native); pUniform1i(loc(p_native, "want_glow"), has_glow); full();
    pActiveTexture(GL_TEXTURE0); pBindFramebuffer(GL_FRAMEBUFFER, 0);
}
unsigned native_picture() { return tex[T_NATIVE]; }
void read_native(uint32_t *rgb) { pBindFramebuffer(GL_READ_FRAMEBUFFER, f_native); glReadBuffer(GL_COLOR_ATTACHMENT0); glPixelStorei(GL_PACK_ALIGNMENT, 1); glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, rgb); pBindFramebuffer(GL_READ_FRAMEBUFFER, 0); }
static void blur(int from, int to, float sigma) {
    pUseProgram(p_blur); pUniform1f(loc(p_blur, "sigma"), sigma);
    for (int i = 0; i < 2; i++) { pFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex[i ? to : T_TMP], 0); bind(p_blur, 0, "t", i ? T_TMP : from); pUniform2i(loc(p_blur, "dir"), !i, i); full(); }
}
void present(const Look &l, int x, int y, int w, int h) {
    if (!ready || !have_frame) return;
    GLint target; glGetIntegerv(GL_FRAMEBUFFER_BINDING, &target); bool glow = l.glow && has_glow;
    glDisable(GL_BLEND); glDisable(GL_SCISSOR_TEST); glDisable(GL_CULL_FACE); glDisable(GL_DEPTH_TEST); pBindVertexArray(vao); glViewport(0, 0, W, H);
    if (l.lines == 1 && !have_planes) { pBindFramebuffer(GL_FRAMEBUFFER, f_planes); mix_inputs(p_planes); full(); have_planes = true; }
    if (glow && !have_bloom) { pBindFramebuffer(GL_FRAMEBUFFER, f_blur); blur(T_EMIT, T_B0, 3.0f); blur(T_B0, T_B1, 9.0f); have_bloom = true; }
    pBindFramebuffer(GL_FRAMEBUFFER, (GLuint)target); glViewport(x, y, w, h);
    GLuint p = p_final; pUseProgram(p); static const char *const PN[] = {"P0", "P1", "P2", "P3", "P4", "P5"};
    for (int i = 0; i < 6; i++) bind(p, i, PN[i], T_P0 + i);
    bind(p, 6, "pal", T_PAL); bind(p, 7, "S", T_S); bind(p, 8, "bloom0", T_B0); bind(p, 9, "bloom1", T_B1); bind(p, 10, "native", T_NATIVE); bind(p, 11, "emit", T_EMIT);
    pUniform2i(loc(p, "size"), W, H); pUniform2f(loc(p, "dst"), (float)w, (float)h); pUniform1i(loc(p, "extra"), extra); pUniform1i(loc(p, "black"), black); pUniform1i(loc(p, "used"), used);
    pUniform1i(loc(p, "lines"), l.lines); pUniform1i(loc(p, "crt"), l.crt); pUniform1f(loc(p, "glow"), !glow ? 0.f : l.glow == 1 ? 0.8f : 2.0f);
    full(); pActiveTexture(GL_TEXTURE0);
}
}
