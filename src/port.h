#pragma once
#include "so_loader.h"
#include <stdint.h>
#include <stdio.h>

#define LOG(...) do { fprintf(stderr, "[port] " __VA_ARGS__); fputc('\n', stderr); fflush(stderr); } while (0)

typedef struct {
    char game_dir[512];   /* where libLEGO_M1.so and the OBB live */
    char data_dir[512];   /* saves / cache (writable) */
    char obb_path[600];
    int width, height;
    int log_files;
    int log_jni;
    int fps_cap;
    int show_cursor;
    int tex_mode;         /* ATC textures: 0 = RGB565 + RGBA8, 1 = RGB565 + RGBA4444, 2 = all RGBA8 */
} port_config;

extern port_config port_cfg;
extern so_module port_game;

const char *port_map_path(const char *path, char *buf, size_t bufsz);
void *port_lookup_import(const char *name);
void *port_gl_proc(const char *name);

/* tables */
const so_import *bionic_imports(size_t *count);
const so_import *gl_imports(size_t *count);
const so_import *sles_imports(size_t *count);
const so_import *android_imports(size_t *count);

/* GL / EGL (resolved at runtime) */
int gl_init(void);
uint64_t gl_texture_bytes(void);

/* audio */
int sles_audio_init(void);
void sles_pause_all(int pause);
void sles_audio_suspend(void);
void sles_audio_resume(void);

/* fake JNI */
typedef void *jobject;
void *jni_env(void);
void *jni_vm(void);
jobject jni_new_string(const char *s);
jobject jni_new_object(const char *cls);
jobject jni_new_object_array(const char *cls, int n);
void jni_set_array_element(jobject arr, int i, jobject v);
void jni_obj_set_field_obj(jobject o, const char *name, jobject v);
void jni_obj_set_field_long(jobject o, const char *name, int64_t v);
void jni_obj_set_field_int(jobject o, const char *name, int32_t v);
jobject jni_find_class(const char *name);
