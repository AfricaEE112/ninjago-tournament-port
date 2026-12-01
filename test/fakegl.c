/* Test-only GL/EGL replacement (no rendering) for running the ARM build under qemu. */
#include "port.h"
#include <string.h>
static unsigned next_id = 1;
static void f_nop(void) {}
static int f_one(void) { return 1; }
static int f_zero(void) { return 0; }
static unsigned f_id(void) { return next_id++; }
static void f_gen(int n, unsigned *ids) { for (int i = 0; i < n; i++) ids[i] = next_id++; }
static void f_getiv(unsigned o, unsigned p, int *v) { (void)o; *v = (p == 0x8B89 || p == 0x8B86 || p == 0x8741) ? 0 : 1; }
static void f_getintegerv(unsigned p, int *v) { v[0] = (p == 0x8B4D || p == 0x8869) ? 16 : 1; if (p == 0x0BA2 || p == 0x0C10) { v[0] = v[1] = 0; v[2] = 720; v[3] = 480; } }
static const char *f_getstring(unsigned p) { return p == 0x1F03 ? "GL_OES_depth24 GL_OES_packed_depth_stencil GL_OES_get_program_binary GL_OES_rgb8_rgba8 GL_OES_element_index_uint" : "fake"; }
static void f_infolog(unsigned o, int sz, int *len, char *b) { (void)o; if (len) *len = 0; if (sz) b[0] = 0; }
static void *f_ptr(void) { return (void *)0x10; }
static unsigned f_choose(void *d, const int *a, void **c, int n, int *num) { (void)d; (void)a; if (c && n) c[0] = (void *)0x10; if (num) *num = 1; return 1; }
static unsigned f_query(void *d, void *c, int a, int *v) { (void)d; (void)c; (void)a; *v = 1; return 1; }
static void f_activeattr(unsigned p, unsigned i, int bs, int *l, int *sz, unsigned *t, char *n) { (void)p; (void)i; if (l) *l = 1; *sz = 1; *t = 0x1406; if (bs > 1) { n[0] = 'a'; n[1] = 0; } }
static void f_progbin(unsigned p, int bs, int *len, unsigned *fmt, void *b) { (void)p; (void)bs; (void)b; if (len) *len = 0; if (fmt) *fmt = 0; }
void *fake_gl_proc(const char *n);
static void *fake_proc_addr(const char *n) { return fake_gl_proc(n); }
void *fake_gl_proc(const char *n) {
    if (!strcmp(n, "glGetProgramBinaryOES")) return f_progbin;
    if (!strncmp(n, "glGen", 5)) return f_gen;
    if (!strcmp(n, "glCreateProgram") || !strcmp(n, "glCreateShader")) return f_id;
    if (!strcmp(n, "glGetShaderiv") || !strcmp(n, "glGetProgramiv") || !strcmp(n, "glGetBufferParameteriv")) return f_getiv;
    if (!strcmp(n, "glGetIntegerv")) return f_getintegerv;
    if (!strcmp(n, "glGetString")) return f_getstring;
    if (!strcmp(n, "glGetShaderInfoLog") || !strcmp(n, "glGetProgramInfoLog")) return f_infolog;
    if (!strcmp(n, "glGetActiveAttrib") || !strcmp(n, "glGetActiveUniform")) return f_activeattr;
    if (!strcmp(n, "glGetUniformLocation") || !strcmp(n, "glGetAttribLocation")) return f_zero;
    if (!strcmp(n, "glGetError") || !strcmp(n, "eglGetError")) return strcmp(n, "eglGetError") ? (void *)f_zero : (void *)f_ptr;
    if (!strcmp(n, "glIsEnabled")) return f_zero;
    if (!strcmp(n, "eglChooseConfig")) return f_choose;
    if (!strcmp(n, "eglQueryContext")) return f_query;
    if (!strncmp(n, "eglGetCurrent", 13) || !strcmp(n, "eglCreateContext") || !strcmp(n, "eglCreatePbufferSurface")) return f_ptr;
    if (!strcmp(n, "eglGetProcAddress")) return fake_proc_addr;
    if (!strncmp(n, "egl", 3)) return f_one;
    if (!strncmp(n, "gl", 2)) return f_nop;
    return NULL;
}
