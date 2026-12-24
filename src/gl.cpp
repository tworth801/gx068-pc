#include "gl.h"
#include <string>
#define X(U, N) PFNGL##U##PROC p##N;
GLF(X)
#undef X
static std::string err;
const char *gl_error() { return err.c_str(); }
bool load_gl() {
    bool ok = true;
#define X(U, N) ok &= (p##N = (PFNGL##U##PROC)SDL_GL_GetProcAddress("gl" #N)) != nullptr;
    GLF(X)
#undef X
    return ok;
}
GLuint make_program(const char *vs, const char *fs, const char *name) {
    GLuint p = pCreateProgram(); GLint ok = 1; char log[2048];
    for (int i = 0; i < 2; i++) {
        const char *src = i ? fs : vs; GLuint s = pCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        pShaderSource(s, 1, &src, nullptr); pCompileShader(s); pGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) { pGetShaderInfoLog(s, sizeof log, nullptr, log); err = std::string(name) + ": " + log; return 0; }
        pAttachShader(p, s); pDeleteShader(s);
    }
    pLinkProgram(p); pGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { pGetProgramInfoLog(p, sizeof log, nullptr, log); err = std::string(name) + ": " + log; return 0; }
    return p;
}
