/* GLES2 / EGL bridge: the game's GL imports go straight to the system driver,
 * except functions taking floats, which need soft-float wrappers on ARM. */
#define _GNU_SOURCE
#include "port.h"
#include <SDL.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>

static void *lib_gles, *lib_egl;

static const char *gl_names[] = {
    "glActiveTexture", "glAttachShader", "glBindBuffer", "glBindFramebuffer", "glBindRenderbuffer",
    "glBindTexture", "glBlendEquation", "glBlendFunc", "glBufferData", "glClear", "glClearColor",
    "glClearDepthf", "glClearStencil", "glCompileShader", "glCompressedTexImage2D", "glCreateProgram",
    "glCreateShader", "glDeleteBuffers", "glDeleteFramebuffers", "glDeleteProgram", "glDeleteRenderbuffers",
    "glDeleteShader", "glDeleteTextures", "glDepthFunc", "glDepthMask", "glDepthRangef", "glDisable",
    "glDisableVertexAttribArray", "glDrawArrays", "glDrawElements", "glEnable", "glEnableVertexAttribArray",
    "glFinish", "glFlush", "glFramebufferRenderbuffer", "glFramebufferTexture2D", "glFrontFace",
    "glGenBuffers", "glGenFramebuffers", "glGenRenderbuffers", "glGenTextures", "glGetActiveAttrib",
    "glGetActiveUniform", "glGetAttribLocation", "glGetBufferParameteriv", "glGetError", "glGetIntegerv",
    "glGetProgramInfoLog", "glGetProgramiv", "glGetShaderInfoLog", "glGetShaderiv", "glGetString",
    "glGetUniformLocation", "glLinkProgram", "glRenderbufferStorage", "glScissor", "glShaderSource",
    "glStencilFunc", "glStencilMask", "glStencilOp", "glTexImage2D", "glTexParameterf", "glTexParameteri",
    "glUniform1fv", "glUniform1i", "glUniform3fv", "glUniform4fv", "glUniformMatrix4fv", "glUseProgram",
    "glVertexAttribPointer", "glViewport",
    "eglBindAPI", "eglChooseConfig", "eglCreateContext", "eglCreatePbufferSurface", "eglGetCurrentContext",
    "eglGetCurrentDisplay", "eglGetCurrentSurface", "eglGetError", "eglGetProcAddress", "eglMakeCurrent",
    "eglSwapInterval",
};
#define NGL (sizeof(gl_names) / sizeof(gl_names[0]))

static void (*r_glClearColor)(float, float, float, float);
static void (*r_glClearDepthf)(float);
static void (*r_glDepthRangef)(float, float);
static void (*r_glTexParameterf)(unsigned, unsigned, float);
static SOFTFP void w_glClearColor(float r, float g, float b, float a) { r_glClearColor(r, g, b, a); }
static SOFTFP void w_glClearDepthf(float d) { r_glClearDepthf(d); }
static SOFTFP void w_glDepthRangef(float n, float f) { r_glDepthRangef(n, f); }
static SOFTFP void w_glTexParameterf(unsigned t, unsigned p, float v) { r_glTexParameterf(t, p, v); }

/* the loading thread's pbuffer context: some drivers refuse 1x1 pbuffers
 * without EGL_PBUFFER_BIT in the config, so we just log failures here */
static unsigned (*r_eglSwapInterval)(void *, int);
static unsigned w_eglSwapInterval(void *d, int i) { (void)d; (void)i; return 1; /* SDL owns vsync */ }

static so_import table[NGL];

/* ---- texture uploads: ATC decoding + memory accounting */
int atc_is_atc(unsigned fmt);
int atc_has_alpha(unsigned fmt);
void atc_decode(unsigned fmt, int w, int h, const uint8_t *src, uint8_t *dst);
void rgba_to_565(const uint8_t *s, uint16_t *d, int n);
void rgba_to_4444(const uint8_t *s, uint16_t *d, int n);

static void (*r_glCompressedTexImage2D)(unsigned, int, unsigned, int, int, int, int, const void *);
static void (*r_glTexImage2D)(unsigned, int, int, int, int, int, unsigned, unsigned, const void *);
static void (*r_glDeleteTextures)(int, const unsigned *);
static void (*p_glGetIntegerv)(unsigned, int *);
static void (*p_glPixelStorei)(unsigned, int);

#define MAX_TEX_ID 65536
static uint32_t tex_bytes[MAX_TEX_ID][2]; /* [id][0] = level0 bytes, [1] = mip bytes */
static uint64_t tex_total, tex_peak;

static void account(unsigned target, int level, uint32_t bytes) {
    if (target != 0x0DE1) return; /* only GL_TEXTURE_2D tracked */
    int id = 0;
    p_glGetIntegerv(0x8069 /* GL_TEXTURE_BINDING_2D */, &id);
    if (id <= 0 || id >= MAX_TEX_ID) return;
    if (level == 0) {
        tex_total -= tex_bytes[id][0] + tex_bytes[id][1];
        tex_bytes[id][0] = bytes;
        tex_bytes[id][1] = 0;
    } else tex_bytes[id][1] += bytes;
    tex_total += bytes;
    if (tex_total > tex_peak + 16 * 1024 * 1024) {
        tex_peak = tex_total;
        LOG("gl: texture memory %.1f MB", tex_total / 1048576.0);
    }
}
uint64_t gl_texture_bytes(void) { return tex_total; }

static void w_glDeleteTextures(int n, const unsigned *ids) {
    for (int i = 0; i < n; i++)
        if (ids[i] < MAX_TEX_ID) {
            tex_total -= tex_bytes[ids[i]][0] + tex_bytes[ids[i]][1];
            tex_bytes[ids[i]][0] = tex_bytes[ids[i]][1] = 0;
        }
    r_glDeleteTextures(n, ids);
}
static void w_glTexImage2D(unsigned t, int lvl, int ifmt, int w, int h, int b, unsigned fmt, unsigned type, const void *d) {
    int bpp = (type == 0x1401) ? (fmt == 0x1908 ? 4 : fmt == 0x1907 ? 3 : 1) : 2;
    account(t, lvl, (uint32_t)w * h * bpp);
    r_glTexImage2D(t, lvl, ifmt, w, h, b, fmt, type, d);
}
static void w_glCompressedTexImage2D(unsigned t, int lvl, unsigned fmt, int w, int h, int b, int sz, const void *d) {
    if (!atc_is_atc(fmt) || !d) {
        account(t, lvl, sz);
        r_glCompressedTexImage2D(t, lvl, fmt, w, h, b, sz, d);
        return;
    }
    int n = w * h;
    uint8_t *rgba = malloc((size_t)((w + 3) & ~3) * ((h + 3) & ~3) * 4);
    atc_decode(fmt, w, h, d, rgba);
    p_glPixelStorei(0x0CF5 /* GL_UNPACK_ALIGNMENT */, 1);
    int alpha = atc_has_alpha(fmt);
    if (!alpha && port_cfg.tex_mode != 2) {
        rgba_to_565(rgba, (uint16_t *)rgba, n);
        account(t, lvl, n * 2);
        r_glTexImage2D(t, lvl, 0x1907, w, h, 0, 0x1907, 0x8363 /* GL_UNSIGNED_SHORT_5_6_5 */, rgba);
    } else if (alpha && port_cfg.tex_mode == 1) {
        rgba_to_4444(rgba, (uint16_t *)rgba, n);
        account(t, lvl, n * 2);
        r_glTexImage2D(t, lvl, 0x1908, w, h, 0, 0x1908, 0x8033 /* GL_UNSIGNED_SHORT_4_4_4_4 */, rgba);
    } else {
        account(t, lvl, n * 4);
        r_glTexImage2D(t, lvl, 0x1908, w, h, 0, 0x1908, 0x1401, rgba);
    }
    p_glPixelStorei(0x0CF5, 4);
    free(rgba);
}

static void gl_missing_stub(void) {}
static void *(*r_eglGetProcAddress)(const char *);
static void *w_eglGetProcAddress(const char *n) {
    void *p = r_eglGetProcAddress ? r_eglGetProcAddress(n) : NULL;
    if (!p) p = port_gl_proc(n);
    if (!p) { LOG("gl: extension %s not available, using no-op", n); p = (void *)gl_missing_stub; }
    return p;
}

#ifdef FAKE_PLATFORM
void *fake_gl_proc(const char *n);
#endif
void *port_gl_proc(const char *name) {
    void *p = NULL;
#ifdef FAKE_PLATFORM
    return fake_gl_proc(name);
#endif
    if (lib_gles) p = dlsym(lib_gles, name);
    if (!p && lib_egl) p = dlsym(lib_egl, name);
    if (!p) p = SDL_GL_GetProcAddress(name);
    return p;
}

static void *open_first(const char **names) {
    for (int i = 0; names[i]; i++) {
        void *h = dlopen(names[i], RTLD_NOW | RTLD_GLOBAL);
        if (h) { LOG("gl: using %s", names[i]); return h; }
    }
    return NULL;
}

int gl_init(void) {
#ifndef FAKE_PLATFORM
    static const char *gles_names[] = { "libGLESv2.so.2", "libGLESv2.so", "libmali.so.0", "libmali.so", NULL };
    static const char *egl_names[] = { "libEGL.so.1", "libEGL.so", "libmali.so.0", "libmali.so", NULL };
#endif
#ifdef FAKE_PLATFORM
    lib_gles = lib_egl = (void *)1;
#else
    lib_gles = open_first(gles_names);
    lib_egl = open_first(egl_names);
#endif
    if (!lib_gles || !lib_egl) { LOG("gl: cannot open GLES2/EGL libraries"); return -1; }
    for (size_t i = 0; i < NGL; i++) {
        table[i].name = gl_names[i];
        table[i].addr = port_gl_proc(gl_names[i]);
        if (!table[i].addr) LOG("gl: missing %s", gl_names[i]);
    }
#define WRAP(n) do { r_##n = port_gl_proc(#n); for (size_t i = 0; i < NGL; i++) if (!strcmp(table[i].name, #n)) table[i].addr = (void *)w_##n; } while (0)
    WRAP(glClearColor);
    WRAP(glClearDepthf);
    WRAP(glDepthRangef);
    WRAP(glTexParameterf);
    WRAP(eglSwapInterval);
    WRAP(eglGetProcAddress);
    WRAP(glCompressedTexImage2D);
    WRAP(glTexImage2D);
    WRAP(glDeleteTextures);
    p_glGetIntegerv = port_gl_proc("glGetIntegerv");
    p_glPixelStorei = port_gl_proc("glPixelStorei");
    return 0;
}

const so_import *gl_imports(size_t *count) {
    *count = NGL;
    return table;
}
