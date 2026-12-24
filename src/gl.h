// The OpenGL 3.3 functions this program uses, loaded through SDL.
#pragma once
#include <SDL.h>
#include <SDL_opengl.h>
#define GLF(X) X(CREATESHADER, CreateShader) X(SHADERSOURCE, ShaderSource) X(COMPILESHADER, CompileShader) X(GETSHADERIV, GetShaderiv) \
    X(GETSHADERINFOLOG, GetShaderInfoLog) X(CREATEPROGRAM, CreateProgram) X(ATTACHSHADER, AttachShader) X(LINKPROGRAM, LinkProgram) X(USEPROGRAM, UseProgram) \
    X(GETPROGRAMIV, GetProgramiv) X(GETPROGRAMINFOLOG, GetProgramInfoLog) X(DELETESHADER, DeleteShader) X(DRAWBUFFERS, DrawBuffers) X(ACTIVETEXTURE, ActiveTexture) \
    X(DRAWARRAYSINSTANCED, DrawArraysInstanced) X(BLENDEQUATION, BlendEquation) X(CLEARBUFFERUIV, ClearBufferuiv) X(CLEARBUFFERFV, ClearBufferfv) \
    X(UNIFORM1IV, Uniform1iv) X(UNIFORM4IV, Uniform4iv) X(UNIFORM1F, Uniform1f) X(UNIFORM2I, Uniform2i) \
    X(GETUNIFORMLOCATION, GetUniformLocation) X(UNIFORM1I, Uniform1i) X(UNIFORM2F, Uniform2f) X(GENVERTEXARRAYS, GenVertexArrays) \
    X(BINDVERTEXARRAY, BindVertexArray) X(GENFRAMEBUFFERS, GenFramebuffers) X(BINDFRAMEBUFFER, BindFramebuffer) \
    X(FRAMEBUFFERTEXTURE2D, FramebufferTexture2D) X(BLITFRAMEBUFFER, BlitFramebuffer) X(CHECKFRAMEBUFFERSTATUS, CheckFramebufferStatus)
#define X(U, N) extern PFNGL##U##PROC p##N;
GLF(X)
#undef X
bool load_gl();
GLuint make_program(const char *vs, const char *fs, const char *name); // 0 on failure, reason in gl_error()
const char *gl_error();
