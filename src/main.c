/* LEGO Ninjago: Tournament — Linux loader for Anbernic H700 handhelds (RG SP).
 * Loads the original Android libLEGO_M1.so and plays the role of the Java side. */
#define _GNU_SOURCE
#define _LARGEFILE64_SOURCE
#include "port.h"
#include <SDL.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <math.h>

port_config port_cfg;
so_module port_game;

/* ------------------------------------------------------------------ helpers */
const char *port_map_path(const char *path, char *buf, size_t bufsz) {
    (void)buf; (void)bufsz;
    return path;
}

static void mkdirs(const char *path) {
    char tmp[1024];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++)
        if (*p == '/') { *p = 0; mkdir(tmp, 0755); *p = '/'; }
    mkdir(tmp, 0755);
}

static int file_exists(const char *p) { struct stat st; return stat(p, &st) == 0; }

/* ------------------------------------------------------------------ libandroid */
static int fake_asset_manager;
static void *b_AAssetManager_fromJava(void *env, void *obj) { (void)env; (void)obj; return &fake_asset_manager; }
static const so_import android_table[] = { { "AAssetManager_fromJava", (void *)b_AAssetManager_fromJava } };
const so_import *android_imports(size_t *count) { *count = 1; return android_table; }

static so_import *all_imports;
static size_t n_all_imports;
void *port_lookup_import(const char *name) {
    for (size_t i = 0; i < n_all_imports; i++)
        if (!strcmp(all_imports[i].name, name)) return all_imports[i].addr;
    return NULL;
}
static void build_imports(void) {
    const so_import *(*getters[])(size_t *) = { bionic_imports, gl_imports, sles_imports, android_imports };
    size_t total = 0, n;
    for (int i = 0; i < 4; i++) { getters[i](&n); total += n; }
    all_imports = malloc(total * sizeof(so_import));
    for (int i = 0; i < 4; i++) {
        const so_import *t = getters[i](&n);
        memcpy(all_imports + n_all_imports, t, n * sizeof(so_import));
        n_all_imports += n;
    }
}

/* ------------------------------------------------------------------ APK: extract the game library */
#define SINFL_IMPLEMENTATION
#include "sinfl.h"
#ifdef __arm__
#define APK_LIB "lib/armeabi-v7a/libLEGO_M1.so"
#else
#define APK_LIB "lib/x86/libLEGO_M1.so"
#endif
static uint32_t crc32_buf(const uint8_t *p, size_t n) {
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1)));
    }
    return ~c;
}
static int extract_from_apk(const char *apk, const char *out) {
    FILE *f = fopen(apk, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    long tail = size < 70000 ? size : 70000;
    uint8_t *buf = malloc(tail);
    fseek(f, size - tail, SEEK_SET);
    fread(buf, 1, tail, f);
    long eocd = -1;
    for (long i = tail - 22; i >= 0; i--)
        if (buf[i] == 0x50 && buf[i + 1] == 0x4b && buf[i + 2] == 5 && buf[i + 3] == 6) { eocd = i; break; }
    if (eocd < 0) { free(buf); fclose(f); return -1; }
    uint16_t count = buf[eocd + 10] | buf[eocd + 11] << 8;
    uint32_t cd_size = buf[eocd + 12] | buf[eocd + 13] << 8 | buf[eocd + 14] << 16 | (uint32_t)buf[eocd + 15] << 24;
    uint32_t cd_off = buf[eocd + 16] | buf[eocd + 17] << 8 | buf[eocd + 18] << 16 | (uint32_t)buf[eocd + 19] << 24;
    free(buf);
    uint8_t *cd = malloc(cd_size), *p = cd;
    fseek(f, cd_off, SEEK_SET);
    fread(cd, 1, cd_size, f);
    int rc = -1;
    for (int i = 0; i < count && p + 46 <= cd + cd_size; i++) {
        uint16_t method = p[10] | p[11] << 8;
        uint32_t crc = p[16] | p[17] << 8 | p[18] << 16 | (uint32_t)p[19] << 24;
        uint32_t csize = p[20] | p[21] << 8 | p[22] << 16 | (uint32_t)p[23] << 24;
        uint32_t usize = p[24] | p[25] << 8 | p[26] << 16 | (uint32_t)p[27] << 24;
        uint16_t nlen = p[28] | p[29] << 8, xlen = p[30] | p[31] << 8, clen = p[32] | p[33] << 8;
        uint32_t lho = p[42] | p[43] << 8 | p[44] << 16 | (uint32_t)p[45] << 24;
        if (nlen == strlen(APK_LIB) && !memcmp(p + 46, APK_LIB, nlen)) {
            uint8_t lh[30];
            fseek(f, lho, SEEK_SET);
            fread(lh, 1, 30, f);
            fseek(f, lho + 30 + (lh[26] | lh[27] << 8) + (lh[28] | lh[29] << 8), SEEK_SET);
            uint8_t *comp = malloc(csize), *data = malloc(usize);
            fread(comp, 1, csize, f);
            int n = method == 0 ? (int)csize : method == 8 ? sinflate(data, (int)usize, comp, (int)csize) : -1;
            if (method == 0) memcpy(data, comp, csize);
            if (n == (int)usize && crc32_buf(data, usize) == crc) {
                FILE *o = fopen(out, "wb");
                if (o && fwrite(data, 1, usize, o) == usize) rc = 0;
                if (o) fclose(o);
            } else LOG("APK: %s is damaged (%d of %u bytes, crc mismatch)", APK_LIB, n, usize);
            free(comp);
            free(data);
            break;
        }
        p += 46 + nlen + xlen + clen;
    }
    free(cd);
    fclose(f);
    return rc;
}
static int find_and_extract_apk(const char *out) {
    DIR *d = opendir(port_cfg.game_dir);
    if (!d) return -1;
    struct dirent64 *e;
    int rc = -1;
    while ((e = readdir64(d))) {
        size_t l = strlen(e->d_name);
        if (l > 4 && !strcasecmp(e->d_name + l - 4, ".apk")) {
            char apk[1100];
            snprintf(apk, sizeof(apk), "%s/%s", port_cfg.game_dir, e->d_name);
            LOG("extracting %s from %s", APK_LIB, e->d_name);
            if ((rc = extract_from_apk(apk, out)) == 0) break;
            LOG("APK %s does not contain a usable %s", e->d_name, APK_LIB);
        }
    }
    closedir(d);
    return rc;
}

/* ------------------------------------------------------------------ OBB (stored zip) */
static int read_obb_entries(const char *path, jobject *out_array) {
    FILE *f = fopen(path, "rb");
    if (!f) { LOG("cannot open OBB %s: %s", path, strerror(errno)); return -1; }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    long tail = size < 70000 ? size : 70000;
    uint8_t *buf = malloc(tail);
    fseek(f, size - tail, SEEK_SET);
    fread(buf, 1, tail, f);
    long eocd = -1;
    for (long i = tail - 22; i >= 0; i--)
        if (buf[i] == 0x50 && buf[i + 1] == 0x4b && buf[i + 2] == 5 && buf[i + 3] == 6) { eocd = i; break; }
    if (eocd < 0) { LOG("OBB: zip directory not found"); free(buf); fclose(f); return -1; }
    uint16_t count = buf[eocd + 10] | buf[eocd + 11] << 8;
    uint32_t cd_size = buf[eocd + 12] | buf[eocd + 13] << 8 | buf[eocd + 14] << 16 | (uint32_t)buf[eocd + 15] << 24;
    uint32_t cd_off = buf[eocd + 16] | buf[eocd + 17] << 8 | buf[eocd + 18] << 16 | (uint32_t)buf[eocd + 19] << 24;
    free(buf);
    uint8_t *cd = malloc(cd_size);
    fseek(f, cd_off, SEEK_SET);
    if (fread(cd, 1, cd_size, f) != cd_size) { LOG("OBB: short read"); free(cd); fclose(f); return -1; }

    jobject arr = jni_new_object_array("com/wbgames/LEGOgame/Fusion$APKZipFileEntry", count);
    uint8_t *p = cd;
    int compressed = 0;
    for (int i = 0; i < count; i++) {
        if (p[0] != 0x50 || p[1] != 0x4b || p[2] != 1 || p[3] != 2) { LOG("OBB: bad central entry %d", i); break; }
        uint16_t method = p[10] | p[11] << 8;
        uint32_t csize = p[20] | p[21] << 8 | p[22] << 16 | (uint32_t)p[23] << 24;
        uint16_t nlen = p[28] | p[29] << 8, xlen = p[30] | p[31] << 8, clen = p[32] | p[33] << 8;
        uint32_t lho = p[42] | p[43] << 8 | p[44] << 16 | (uint32_t)p[45] << 24;
        char name[512];
        snprintf(name, sizeof(name), "%.*s", nlen, (char *)p + 46);
        uint8_t lh[30];
        fseek(f, lho, SEEK_SET);
        fread(lh, 1, 30, f);
        uint16_t lnlen = lh[26] | lh[27] << 8, lxlen = lh[28] | lh[29] << 8;
        if (method != 0) compressed++;
        jobject e = jni_new_object("com/wbgames/LEGOgame/Fusion$APKZipFileEntry");
        jni_obj_set_field_obj(e, "fileName", jni_new_string(name));
        jni_obj_set_field_long(e, "offset", (int64_t)lho + 30 + lnlen + lxlen);
        jni_obj_set_field_long(e, "length", csize);
        jni_set_array_element(arr, i, e);
        p += 46 + nlen + xlen + clen;
    }
    free(cd);
    fclose(f);
    LOG("OBB: %d entries%s", count, compressed ? " (WARNING: some entries are compressed)" : "");
    *out_array = arr;
    return 0;
}

static int find_obb(void) {
    if (port_cfg.obb_path[0] && file_exists(port_cfg.obb_path)) return 0;
    DIR *d = opendir(port_cfg.game_dir);
    if (!d) return -1;
    struct dirent64 *e; /* readdir64: 32-bit readdir fails on 64-bit inode numbers */
    while ((e = readdir64(d))) {
        size_t l = strlen(e->d_name);
        if (!strncmp(e->d_name, "main.", 5) && l > 4 && !strcmp(e->d_name + l - 4, ".obb")) {
            snprintf(port_cfg.obb_path, sizeof(port_cfg.obb_path), "%s/%s", port_cfg.game_dir, e->d_name);
            closedir(d);
            return 0;
        }
    }
    closedir(d);
    return -1;
}

/* ------------------------------------------------------------------ game entry points */
typedef void (*fn_str)(void *, void *, jobject);
typedef void (*fn_obj)(void *, void *, jobject);
typedef void (*fn_str4)(void *, void *, jobject, jobject, jobject, jobject);
typedef void (*fn_obb)(void *, void *, jobject, jobject);
typedef void (*fn_init)(void *, void *, jobject, jobject);
typedef void (*fn_ii)(void *, void *, int, int);
typedef void (*fn_v)(void *, void *);
typedef void (*fn_z)(void *, void *, int);
typedef int (*fn_rz)(void *, void *);
typedef SOFTFP void (*fn_touch)(void *, void *, int, float, float, float);

static struct {
    fn_str set_write, set_save, set_cache, set_cmdline;
    fn_obj init_assets;
    fn_str4 set_device;
    fn_obb add_obb;
    fn_init init;
    fn_ii resize;
    fn_v render, pause, resume, done;
    fn_z focus;
    fn_rz back;
    fn_touch t_start, t_down, t_move, t_up, t_end;
    fn_v t_cancel;
} G;

static void *sym(const char *n) {
    void *p = so_symbol(&port_game, n);
    if (!p) LOG("missing game symbol %s", n);
    return p;
}

static void resolve_game(void) {
#define J(c, n) "Java_com_wbgames_LEGOgame_" c "_" n
    G.set_write = sym(J("Fusion", "nativeSetWritePath"));
    G.set_save = sym(J("Fusion", "nativeSetSavePath"));
    G.set_cache = sym(J("Fusion", "nativeSetCachePath"));
    G.set_cmdline = sym(J("Fusion", "nativeSetCommandLine"));
    G.init_assets = sym(J("Fusion", "nativeInitializeAssetManager"));
    G.set_device = sym(J("Fusion", "nativeSetDeviceStrings"));
    G.add_obb = sym(J("Fusion", "addOBBEntriesToFusion"));
    G.back = sym(J("Fusion", "nativeBackButtonPressed"));
    G.t_start = sym(J("Fusion", "nativeTouchEventGestureStart"));
    G.t_down = sym(J("Fusion", "nativeTouchEventDown"));
    G.t_move = sym(J("Fusion", "nativeTouchEventMove"));
    G.t_up = sym(J("Fusion", "nativeTouchEventUp"));
    G.t_end = sym(J("Fusion", "nativeTouchEventGestureEnd"));
    G.t_cancel = sym(J("Fusion", "nativeTouchEventCancelAll"));
    G.init = sym(J("GameGLSurfaceView", "nativeInit"));
    G.resize = sym(J("GameGLSurfaceView", "nativeResize"));
    G.render = sym(J("GameGLSurfaceView", "nativeRender"));
    G.pause = sym(J("GameGLSurfaceView", "nativePause"));
    G.resume = sym(J("GameGLSurfaceView", "nativeResume"));
    G.done = sym(J("GameGLSurfaceView", "nativeDone"));
    G.focus = sym(J("GameGLSurfaceView", "nativeWindowFocusChanged"));
}

/* ------------------------------------------------------------------ native pad
 * The engine (shared with the console versions) still has a pad device with
 * 24 controls; on Android its platform poll is empty. We fill it in.
 * Control indices (set by geControls_Init): sticks 0-3, Start 6, Select 7,
 * L 8, R 10, D-pad 12-15, North 16, East 17 (Cancel), South 18 (Confirm), West 19. */
typedef struct { float value; uint32_t a; float deadzone; uint32_t b; uint16_t pressed, released; } fn_control; /* 20 bytes */
static int native_pad = 1;      /* 1 = feed the engine's pad device with D-pad movement */
static volatile float npad[24];  /* desired values */
static float npad_prev[24];
static int npad_ready;
static void hook_controller_poll(uint8_t *dev) {
    uint32_t type = *(uint32_t *)(dev + 4), count = *(uint32_t *)(dev + 0x10);
    fn_control *c = *(fn_control **)(dev + 0x14);
    if (!npad_ready) { npad_ready = 1; LOG("pad: engine pad device type=%u controls=%u", type, count); }
    if (!native_pad || type != 1 || count < 24 || !c) return;
    *(uint32_t *)dev |= 1;   /* connected */
    for (int i = 0; i < 24; i++) {
        float v = npad[i];
        c[i].value = v;
        int now = v > 0.5f || v < -0.5f, before = npad_prev[i] > 0.5f || npad_prev[i] < -0.5f;
        if (now && !before) c[i].pressed = 1;
        if (!now && before) c[i].released = 1;
        npad_prev[i] = v;
    }
}

/* ------------------------------------------------------------------ touch emulation */
#define MAX_TOUCH 16
#define JOY_TOUCH_ID 15
static struct { int active; float x, y; } touches[MAX_TOUCH];
static int active_touches(void) { int n = 0; for (int i = 0; i < MAX_TOUCH; i++) n += touches[i].active; return n; }

/* Our logical touch slots (0..15) are mapped to Android-style pointer ids:
 * the lowest free id 0..9, exactly like MotionEvent hands them out. */
static int slot_aid[MAX_TOUCH];
static int aid_used[10];
static void touch_move_all(void) {
    void *env = jni_env();
    for (int i = 0; i < MAX_TOUCH; i++)
        if (touches[i].active) G.t_move(env, NULL, slot_aid[i], touches[i].x, touches[i].y, 1.0f);
}
static void touch_down(int id, float x, float y) {
    if (id < 0 || id >= MAX_TOUCH || touches[id].active) return;
    int aid = -1;
    for (int i = 0; i < 10; i++) if (!aid_used[i]) { aid = i; break; }
    if (aid < 0) return;
    void *env = jni_env();
    int first = active_touches() == 0;
    aid_used[aid] = 1;
    slot_aid[id] = aid;
    touches[id].active = 1; touches[id].x = x; touches[id].y = y;
    if (first) G.t_start(env, NULL, aid, x, y, 1.0f);
    G.t_down(env, NULL, aid, x, y, 1.0f);
}
static void touch_move(int id, float x, float y) {
    if (id < 0 || id >= MAX_TOUCH || !touches[id].active) return;
    touches[id].x = x; touches[id].y = y;
    touch_move_all();
}
static void touch_up(int id) {
    if (id < 0 || id >= MAX_TOUCH || !touches[id].active) return;
    void *env = jni_env();
    int aid = slot_aid[id];
    float x = touches[id].x, y = touches[id].y;
    if (active_touches() == 1) G.t_end(env, NULL, aid, x, y, 1.0f);
    else touch_move_all();
    G.t_up(env, NULL, aid, x, y, 1.0f);
    touches[id].active = 0;
    aid_used[aid] = 0;
}

/* ------------------------------------------------------------------ controls */
/* Each pad button can be bound to a tap/hold at a screen point (fractions 0..1)
 * or to a swipe. Defaults are placeholders until we know the game's HUD. */
enum { BIND_NONE, BIND_HOLD, BIND_SWIPE, BIND_DODGE };
typedef struct { int type; float x1, y1, x2, y2; int ms; } binding;
static binding binds[SDL_CONTROLLER_BUTTON_MAX];
static struct { int active; Uint32 start; int button; binding b; } swipe;

static float cursor_x, cursor_y;
static int cursor_held, cursor_visible = 1;   /* 0 = game mode (D-pad = movement), 1 = cursor mode (menus) */
static float joy_x = 0.0944f, joy_y = 0.829f, joy_r = 0.065f; /* virtual stick, fractions of width/height/width */
static int dpad[4];                           /* up down left right */
static float axis_x, axis_y;                  /* analog stick, -1..1 */
static int joy_active;
static float cur_vx, cur_vy;

static const char *button_names[SDL_CONTROLLER_BUTTON_MAX] = {
    "a", "b", "x", "y", "back", "guide", "start", "leftstick", "rightstick", "leftshoulder", "rightshoulder",
    "dpup", "dpdown", "dpleft", "dpright",
};

static void default_binds(void) {
    binding A = { BIND_HOLD, 0.9375f, 0.885f }, B = { BIND_HOLD, 0.9375f, 0.698f };
    binding X = { BIND_HOLD, 0.819f, 0.698f }, Y = { BIND_HOLD, 0.8167f, 0.885f };
    binding L = { BIND_HOLD, 0.272f, 0.865f }, R = { BIND_HOLD, 0.069f, 0.108f };
    binds[SDL_CONTROLLER_BUTTON_A] = A; binds[SDL_CONTROLLER_BUTTON_B] = B;
    binds[SDL_CONTROLLER_BUTTON_X] = X; binds[SDL_CONTROLLER_BUTTON_Y] = Y;
    binds[SDL_CONTROLLER_BUTTON_LEFTSHOULDER] = L; binds[SDL_CONTROLLER_BUTTON_RIGHTSHOULDER] = R;
    binding P = { BIND_HOLD, 0.022f, 0.492f };   /* pause icon on the left edge */
    binds[SDL_CONTROLLER_BUTTON_START] = P;
    /* dodge = quick swipe in the direction held on the D-pad */
    binding D = { BIND_DODGE, 0, 0, 0, 0, 90 };
    binds[SDL_CONTROLLER_BUTTON_RIGHTSHOULDER] = D;
    binds[SDL_CONTROLLER_BUTTON_RIGHTSTICK] = D;           /* R2 */
    binds[SDL_CONTROLLER_BUTTON_LEFTSTICK] = R;            /* L2 = portrait */
}

static void load_config(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char key[64], rest[192];
        if (line[0] == '#' || sscanf(line, " %63[^= ] = %191[^\n]", key, rest) != 2) continue;
        if (!strcmp(key, "log_jni")) port_cfg.log_jni = atoi(rest);
        else if (!strcmp(key, "log_files")) port_cfg.log_files = atoi(rest);
        else if (!strcmp(key, "fps_cap")) port_cfg.fps_cap = atoi(rest);
        else if (!strcmp(key, "cursor")) port_cfg.show_cursor = atoi(rest);
        else if (!strcmp(key, "texture_mode")) port_cfg.tex_mode = atoi(rest);
        else if (!strcmp(key, "joystick")) sscanf(rest, "%f %f %f", &joy_x, &joy_y, &joy_r);
        else if (!strcmp(key, "movement")) native_pad = strcmp(rest, "touch") != 0;
        else if (!strcmp(key, "start_in_cursor_mode")) cursor_visible = atoi(rest);
        else if (!strncmp(key, "bind_", 5) && !strcmp(rest, "none")) {
            for (int b = 0; b < SDL_CONTROLLER_BUTTON_MAX; b++)
                if (button_names[b] && !strcmp(key + 5, button_names[b])) binds[b].type = BIND_NONE;
        }
        else if (!strncmp(key, "bind_", 5)) {
            for (int b = 0; b < SDL_CONTROLLER_BUTTON_MAX; b++) {
                if (!button_names[b] || strcmp(key + 5, button_names[b])) continue;
                binding nb = {0};
                if (sscanf(rest, "hold %f %f", &nb.x1, &nb.y1) == 2) nb.type = BIND_HOLD;
                else if (sscanf(rest, "swipe %f %f %f %f %d", &nb.x1, &nb.y1, &nb.x2, &nb.y2, &nb.ms) == 5) nb.type = BIND_SWIPE;
                else if (!strncmp(rest, "dodge", 5)) { nb.type = BIND_DODGE; nb.ms = 90; sscanf(rest, "dodge %d", &nb.ms); }
                binds[b] = nb;
            }
        }
    }
    fclose(f);
}

#define BIND_TOUCH_ID(b) (2 + (b) % 12)

static void update_joystick(void) {
    float dx = (dpad[3] - dpad[2]) + axis_x, dy = (dpad[1] - dpad[0]) + axis_y;
    float len = sqrtf(dx * dx + dy * dy);
    if (cursor_visible) len = 0;
    float cx = joy_x * port_cfg.width, cy = joy_y * port_cfg.height, r = joy_r * port_cfg.width;
    if (len < 0.25f) {
        if (joy_active) { touch_up(JOY_TOUCH_ID); joy_active = 0; }
        return;
    }
    if (len > 1.0f) { dx /= len; dy /= len; }
    if (!joy_active) { touch_down(JOY_TOUCH_ID, cx, cy); joy_active = 1; }
    touch_move(JOY_TOUCH_ID, cx + dx * r, cy + dy * r);
}

static int quit_requested;
static Uint32 cursor_move_start;

static void set_cursor_mode(int on) {
    if (on == cursor_visible) return;
    cursor_visible = on;
    if (cursor_held) { cursor_held = 0; touch_up(0); }
    cur_vx = cur_vy = 0;
    memset(dpad, 0, sizeof(dpad));
    npad[0] = npad[1] = 0;
    for (int i = 12; i < 16; i++) npad[i] = 0;
    update_joystick();
    LOG("%s mode", on ? "cursor" : "game");
}

static void update_move(void) {
    /* D-pad -> movement: the engine's own pad stick (native) or the on-screen stick */
    if (native_pad) {
        npad[0] = (float)(dpad[3] - dpad[2]) + axis_x;
        npad[1] = (float)(dpad[1] - dpad[0]) + axis_y;
        npad[12] = (float)dpad[0]; npad[13] = (float)dpad[1]; npad[14] = (float)dpad[2]; npad[15] = (float)dpad[3];
    } else update_joystick();
}

static void pad_button(int b, int down) {
    int W = port_cfg.width, H = port_cfg.height;
    static int select_held, select_used;
    if (b == SDL_CONTROLLER_BUTTON_BACK) {
        select_held = down;
        if (down) select_used = 0;
        else if (!select_used) set_cursor_mode(!cursor_visible);   /* Select tap: toggle cursor */
        return;
    }
    if (select_held && down) select_used = 1;
    if (b == SDL_CONTROLLER_BUTTON_START && select_held) { if (down) { LOG("Select+Start: quit"); quit_requested = 1; } return; }
    if (b == SDL_CONTROLLER_BUTTON_GUIDE) { if (down) { LOG("Menu: quit"); quit_requested = 1; } return; }
    if (b == SDL_CONTROLLER_BUTTON_B && select_held) { if (down && G.back) G.back(jni_env(), NULL); return; }

    int dir = b == SDL_CONTROLLER_BUTTON_DPAD_UP ? 0 : b == SDL_CONTROLLER_BUTTON_DPAD_DOWN ? 1
            : b == SDL_CONTROLLER_BUTTON_DPAD_LEFT ? 2 : b == SDL_CONTROLLER_BUTTON_DPAD_RIGHT ? 3 : -1;

    if (cursor_visible) {
        /* cursor mode: D-pad moves the cursor, A touches, B returns to game mode */
        if (dir >= 0) {
            dpad[dir] = down;
            if (down) cursor_move_start = SDL_GetTicks();
            return;
        }
        if (b == SDL_CONTROLLER_BUTTON_A) {
            if (down && !cursor_held) { cursor_held = 1; touch_down(0, cursor_x, cursor_y); }
            else if (!down && cursor_held) { cursor_held = 0; touch_up(0); }
            return;
        }
        if (b == SDL_CONTROLLER_BUTTON_B) { if (down) set_cursor_mode(0); return; }
        if (b != SDL_CONTROLLER_BUTTON_START) return;   /* Start still works as pause */
    }
    if (dir >= 0) { dpad[dir] = down; update_move(); return; }
    binding *bd = &binds[b];
    if (bd->type == BIND_HOLD) {
        if (down) touch_down(BIND_TOUCH_ID(b), bd->x1 * W, bd->y1 * H);
        else touch_up(BIND_TOUCH_ID(b));
    } else if (bd->type == BIND_DODGE && down && !swipe.active) {
        float dx = (dpad[3] - dpad[2]) + axis_x, dy = (dpad[1] - dpad[0]) + axis_y;
        float len = sqrtf(dx * dx + dy * dy);
        if (len < 0.25f) { dx = 1; dy = 0; len = 1; }   /* nothing held: dodge right */
        dx /= len; dy /= len;
        binding sw = { BIND_SWIPE, 0.5f, 0.42f, 0.5f + dx * 0.22f, 0.42f + dy * 0.22f * W / H, bd->ms };
        swipe.active = 1; swipe.start = SDL_GetTicks(); swipe.button = b; swipe.b = sw;
        touch_down(BIND_TOUCH_ID(b), sw.x1 * W, sw.y1 * H);
    } else if (bd->type == BIND_SWIPE && down && !swipe.active) {
        swipe.active = 1; swipe.start = SDL_GetTicks(); swipe.button = b; swipe.b = *bd;
        touch_down(BIND_TOUCH_ID(b), bd->x1 * W, bd->y1 * H);
    }
}

static void release_all_input(void) {
    for (int i = 0; i < MAX_TOUCH; i++) if (touches[i].active) touch_up(i);
    memset(dpad, 0, sizeof(dpad));
    for (int i = 0; i < 24; i++) npad[i] = 0;
    axis_x = axis_y = 0;
    cursor_held = 0;
    joy_active = 0;
    swipe.active = 0;
}

static void pad_axis(int axis, int value) {
    float v = value / 32767.0f;
    if (v > -0.2f && v < 0.2f) v = 0;
    if (axis == SDL_CONTROLLER_AXIS_LEFTX) axis_x = v;
    else if (axis == SDL_CONTROLLER_AXIS_LEFTY) axis_y = v;
    else return;
    if (!cursor_visible) update_move();
}

static void update_input(float dt) {
    if (cursor_visible) {
        float dx = (dpad[3] - dpad[2]) + axis_x, dy = (dpad[1] - dpad[0]) + axis_y;
        cur_vx = cur_vy = 0;
        if (dx || dy) {
            /* accelerate: 250 px/s at first (precise), up to 900 px/s when held */
            float held = (SDL_GetTicks() - cursor_move_start) / 1000.0f;
            float sp = 250.0f + (held > 0.25f ? (held - 0.25f) * 1300.0f : 0);
            if (sp > 900.0f) sp = 900.0f;
            sp *= port_cfg.width / 720.0f;
            cur_vx = dx * sp; cur_vy = dy * sp;
        }
    }
    if (cursor_visible && (cur_vx || cur_vy)) {
        cursor_x += cur_vx * dt; cursor_y += cur_vy * dt;
        if (cursor_x < 0) cursor_x = 0;
        if (cursor_y < 0) cursor_y = 0;
        if (cursor_x > port_cfg.width - 1) cursor_x = port_cfg.width - 1;
        if (cursor_y > port_cfg.height - 1) cursor_y = port_cfg.height - 1;
        if (cursor_held) touch_move(0, cursor_x, cursor_y);
    }
    if (swipe.active) {
        float t = (SDL_GetTicks() - swipe.start) / (float)(swipe.b.ms > 0 ? swipe.b.ms : 120);
        int id = BIND_TOUCH_ID(swipe.button);
        if (t >= 1.0f) {
            touch_move(id, swipe.b.x2 * port_cfg.width, swipe.b.y2 * port_cfg.height);
            touch_up(id);
            swipe.active = 0;
        } else {
            touch_move(id, (swipe.b.x1 + (swipe.b.x2 - swipe.b.x1) * t) * port_cfg.width,
                       (swipe.b.y1 + (swipe.b.y2 - swipe.b.y1) * t) * port_cfg.height);
        }
    }
}

/* ---- raw evdev input (H700 built-in pad is a gpio-keys device, not an SDL controller) */
#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#define MAX_EVDEV 8
static int evdev_fd[MAX_EVDEV], n_evdev;
static struct { int min, max; } ev_abs[ABS_CNT];

static int evdev_map_key(int code) {
    switch (code) {
    case BTN_SOUTH: return SDL_CONTROLLER_BUTTON_A;       /* 304 */
    case BTN_EAST: return SDL_CONTROLLER_BUTTON_B;        /* 305 */
    case BTN_NORTH: return SDL_CONTROLLER_BUTTON_X;       /* 307 */
    case BTN_C: return SDL_CONTROLLER_BUTTON_Y;           /* 306 */
    case BTN_WEST: return SDL_CONTROLLER_BUTTON_Y;        /* 308 on some pads */
    case BTN_TL: return SDL_CONTROLLER_BUTTON_LEFTSHOULDER;
    case BTN_TR: return SDL_CONTROLLER_BUTTON_RIGHTSHOULDER;
    case BTN_SELECT: return SDL_CONTROLLER_BUTTON_BACK;   /* 314? see below */
    case BTN_START: return SDL_CONTROLLER_BUTTON_START;
    case BTN_MODE: return SDL_CONTROLLER_BUTTON_GUIDE;
    case KEY_UP: return SDL_CONTROLLER_BUTTON_DPAD_UP;
    case KEY_DOWN: return SDL_CONTROLLER_BUTTON_DPAD_DOWN;
    case KEY_LEFT: return SDL_CONTROLLER_BUTTON_DPAD_LEFT;
    case KEY_RIGHT: return SDL_CONTROLLER_BUTTON_DPAD_RIGHT;
    }
    return -1;
}

/* H700 gpio-keys codes (from NextUI's h700 platform.h) */
static int h700_map_key(int code) {
    switch (code) {
    case 304: return SDL_CONTROLLER_BUTTON_A;
    case 305: return SDL_CONTROLLER_BUTTON_B;
    case 307: return SDL_CONTROLLER_BUTTON_X;
    case 306: return SDL_CONTROLLER_BUTTON_Y;
    case 308: return SDL_CONTROLLER_BUTTON_LEFTSHOULDER;
    case 309: return SDL_CONTROLLER_BUTTON_RIGHTSHOULDER;
    case 310: return SDL_CONTROLLER_BUTTON_BACK;
    case 311: return SDL_CONTROLLER_BUTTON_START;
    case 312: return SDL_CONTROLLER_BUTTON_GUIDE;          /* MENU */
    case 314: return SDL_CONTROLLER_BUTTON_LEFTSTICK;      /* L2 -> spare */
    case 315: return SDL_CONTROLLER_BUTTON_RIGHTSTICK;     /* R2 -> spare */
    case KEY_UP: return SDL_CONTROLLER_BUTTON_DPAD_UP;
    case KEY_DOWN: return SDL_CONTROLLER_BUTTON_DPAD_DOWN;
    case KEY_LEFT: return SDL_CONTROLLER_BUTTON_DPAD_LEFT;
    case KEY_RIGHT: return SDL_CONTROLLER_BUTTON_DPAD_RIGHT;
    }
    return evdev_map_key(code);
}

static void evdev_open_all(void) {
    for (int i = 0; i < 16 && n_evdev < MAX_EVDEV; i++) {
        char path[64], name[128] = "";
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        unsigned long keybits[(KEY_MAX + 1) / (8 * sizeof(long)) + 1] = {0};
        ioctl(fd, EVIOCGNAME(sizeof(name)), name);
        ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keybits)), keybits);
#define HASBIT(a, b) ((a[(b) / (8 * sizeof(long))] >> ((b) % (8 * sizeof(long)))) & 1)
        if (!HASBIT(keybits, 304) && !HASBIT(keybits, BTN_START) && !HASBIT(keybits, KEY_POWER)) { close(fd); continue; }
        for (int a = 0; a < ABS_CNT && a < 8; a++) {
            struct input_absinfo ai;
            if (ioctl(fd, EVIOCGABS(a), &ai) == 0) { ev_abs[a].min = ai.minimum; ev_abs[a].max = ai.maximum; }
        }
        LOG("input: %s (%s)", path, name);
        evdev_fd[n_evdev++] = fd;
    }
}

/* ---- sleep: lid close or power button -> pause the game and suspend like NextUI does */
#define HALLKEY "/sys/class/power_supply/axp2202-battery/hallkey"
static int sleep_requested;
static Uint32 ignore_power_until;
static int read_int_file(const char *p, int def) {
    FILE *f = fopen(p, "r");
    if (!f) return def;
    int v = def;
    if (fscanf(f, "%d", &v) != 1) v = def;
    fclose(f);
    return v;
}
static void write_str_file(const char *p, const char *v) {
    FILE *f = fopen(p, "w");
    if (f) { fputs(v, f); fclose(f); }
}
static void release_all_input(void);
static void evdev_drain(void) {
    struct input_event ev[32];
    for (int i = 0; i < n_evdev; i++) while (read(evdev_fd[i], ev, sizeof(ev)) > 0) {}
}
static void do_sleep(void) {
    LOG("sleep: suspending");
    void *env = jni_env();
    release_all_input();
    G.focus(env, NULL, 0);
    G.pause(env, NULL);
    sles_audio_suspend();
    write_str_file("/sys/class/graphics/fb0/blank", "1");
    sync();
    char script[600] = "";
    const char *sp = getenv("SYSTEM_PATH");
    if (sp) snprintf(script, sizeof(script), "%s/bin/suspend", sp);
    if (!script[0] || access(script, X_OK) != 0) snprintf(script, sizeof(script), "/mnt/SDCARD/.system/h700/bin/suspend");
    if (access(script, X_OK) == 0) {
        int r = system(script);
        LOG("sleep: suspend script returned %d", r);
    } else {
        LOG("sleep: no suspend script, using /sys/power/state");
        do {
            write_str_file("/sys/power/state", "mem");
            SDL_Delay(500);
        } while (access(HALLKEY, R_OK) == 0 && read_int_file(HALLKEY, 1) == 0);
    }
    write_str_file("/sys/class/graphics/fb0/blank", "0");
    evdev_drain();
    ignore_power_until = SDL_GetTicks() + 1500;
    sles_audio_resume();
    G.resume(env, NULL);
    G.focus(env, NULL, 1);
    LOG("sleep: resumed");
}
static void check_lid(void) {
    static int last = -1;
    static Uint32 next;
    Uint32 now = SDL_GetTicks();
    if (now < next) return;
    next = now + 200;
    if (access(HALLKEY, R_OK) != 0) return;
    int open_ = read_int_file(HALLKEY, 1);
    if (last == 1 && open_ == 0) sleep_requested = 1;
    last = open_;
}

static int hat_x, hat_y;
static void evdev_poll(void) {
    struct input_event ev[32];
    for (int i = 0; i < n_evdev; i++) {
        ssize_t r;
        while ((r = read(evdev_fd[i], ev, sizeof(ev))) > 0) {
            for (int k = 0; k < (int)(r / sizeof(struct input_event)); k++) {
                struct input_event *e = &ev[k];
                if (e->type == EV_KEY && e->code == KEY_POWER) {
                    if (e->value == 0 && SDL_GetTicks() > ignore_power_until) sleep_requested = 1;
                    continue;
                }
                if (e->type == EV_KEY && e->value != 2) {
                    int b = h700_map_key(e->code);
                    if (b >= 0) pad_button(b, e->value);
                } else if (e->type == EV_ABS) {
                    if (e->code == ABS_HAT0X || e->code == ABS_HAT0Y) {
                        int *h = e->code == ABS_HAT0X ? &hat_x : &hat_y;
                        int neg = e->code == ABS_HAT0X ? SDL_CONTROLLER_BUTTON_DPAD_LEFT : SDL_CONTROLLER_BUTTON_DPAD_UP;
                        int pos = e->code == ABS_HAT0X ? SDL_CONTROLLER_BUTTON_DPAD_RIGHT : SDL_CONTROLLER_BUTTON_DPAD_DOWN;
                        int v = e->value < 0 ? -1 : e->value > 0 ? 1 : 0;
                        if (*h == -1 && v != -1) pad_button(neg, 0);
                        if (*h == 1 && v != 1) pad_button(pos, 0);
                        if (v == -1 && *h != -1) pad_button(neg, 1);
                        if (v == 1 && *h != 1) pad_button(pos, 1);
                        *h = v;
                    } else if (e->code == ABS_X || e->code == ABS_Y) {
                        int mn = ev_abs[e->code].min, mx = ev_abs[e->code].max;
                        if (mx > mn) {
                            int v = (int)((2.0f * (e->value - mn) / (mx - mn) - 1.0f) * 32767);
                            pad_axis(e->code == ABS_X ? SDL_CONTROLLER_AXIS_LEFTX : SDL_CONTROLLER_AXIS_LEFTY, v);
                        }
                    }
                }
            }
        }
    }
}

/* draw the cursor with scissored clears (no GL state besides scissor touched) */
static void draw_cursor(void) {
    if (!port_cfg.show_cursor || !cursor_visible) return;
    static void (*Enable)(unsigned), (*Disable)(unsigned), (*Scissor)(int, int, int, int), (*Clear)(unsigned);
    static void (*ClearColor)(float, float, float, float);
    static unsigned char (*IsEnabled)(unsigned);
    static void (*GetIntegerv)(unsigned, int *), (*GetFloatv)(unsigned, float *);
    if (!Enable) {
        Enable = port_gl_proc("glEnable"); Disable = port_gl_proc("glDisable"); Scissor = port_gl_proc("glScissor");
        Clear = port_gl_proc("glClear"); ClearColor = port_gl_proc("glClearColor"); IsEnabled = port_gl_proc("glIsEnabled");
        GetIntegerv = port_gl_proc("glGetIntegerv"); GetFloatv = port_gl_proc("glGetFloatv");
    }
    int sc_on = IsEnabled(0x0C11), box[4];
    float cc[4];
    GetIntegerv(0x0C10, box);
    GetFloatv(0x0C22, cc);
    Enable(0x0C11);
    int x = (int)cursor_x, y = port_cfg.height - 1 - (int)cursor_y;
    ClearColor(0, 0, 0, 1); Scissor(x - 5, y - 5, 11, 11); Clear(0x4000);
    if (cursor_held) ClearColor(1, 0.8f, 0, 1); else ClearColor(1, 1, 1, 1);
    Scissor(x - 3, y - 3, 7, 7); Clear(0x4000);
    ClearColor(cc[0], cc[1], cc[2], cc[3]);
    Scissor(box[0], box[1], box[2], box[3]);
    if (!sc_on) Disable(0x0C11);
}

static void save_screenshot(const char *path) {
    void (*ReadPixels)(int, int, int, int, unsigned, unsigned, void *) = port_gl_proc("glReadPixels");
    int w = port_cfg.width, h = port_cfg.height;
    uint8_t *px = malloc(w * h * 4);
    ReadPixels(0, 0, w, h, 0x1908, 0x1401, px);
    FILE *f = fopen(path, "wb");
    if (f) {
        fprintf(f, "P6\n%d %d\n255\n", w, h);
        for (int y = h - 1; y >= 0; y--)
            for (int x = 0; x < w; x++) fwrite(px + (y * w + x) * 4, 1, 3, f);
        fclose(f);
        LOG("screenshot saved: %s", path);
    }
    free(px);
}

#include <ucontext.h>
/* test automation: NINJAGO_SCRIPT="frame cmd args; ..." (tap x y | down id x y | up id |
 * move id x y | swipe x1 y1 x2 y2 frames | shot | back) */
typedef struct { int frame; char cmd[8]; float a[5]; } script_ev;
static script_ev script[256];
static int nscript, script_pos;
static struct { int active, id, f0, n; float x1, y1, x2, y2; } sswipe;
static void load_script(const char *s) {
    while (s && *s && nscript < 256) {
        script_ev *e = &script[nscript];
        char seg[128];
        const char *n = strchr(s, ';');
        size_t l = n ? (size_t)(n - s) : strlen(s);
        (void)0;
        if (l > 127) l = 127;
        memcpy(seg, s, l);
        seg[l] = 0;
        memset(e, 0, sizeof(*e));
        if (sscanf(seg, " %d %7s %f %f %f %f %f", &e->frame, e->cmd, &e->a[0], &e->a[1], &e->a[2], &e->a[3], &e->a[4]) >= 2) nscript++;
        s = n ? n + 1 : NULL;
    }
    /* stable insertion sort by frame */
    for (int i = 1; i < nscript; i++)
        for (int j = i; j > 0 && script[j].frame < script[j - 1].frame; j--) { script_ev t = script[j]; script[j] = script[j - 1]; script[j - 1] = t; }
}
static void save_screenshot(const char *path);
static int pending_shot;
static int script_cmp(const void *a, const void *b) { return ((const script_ev *)a)->frame - ((const script_ev *)b)->frame; }
static void run_script(int frame) {
    if (sswipe.active) {
        float t = (frame - sswipe.f0) / (float)sswipe.n;
        if (t >= 1) { touch_move(sswipe.id, sswipe.x2, sswipe.y2); touch_up(sswipe.id); sswipe.active = 0; }
        else touch_move(sswipe.id, sswipe.x1 + (sswipe.x2 - sswipe.x1) * t, sswipe.y1 + (sswipe.y2 - sswipe.y1) * t);
    }
    while (script_pos < nscript && script[script_pos].frame <= frame) {
        script_ev *e = &script[script_pos++];
        LOG("script @%d: %s %.0f %.0f %.0f %.0f", frame, e->cmd, e->a[0], e->a[1], e->a[2], e->a[3]);
        if (!strcmp(e->cmd, "tap")) {
            touch_down(5, e->a[0], e->a[1]);
            script_ev *u = &script[nscript < 255 ? nscript++ : 255];
            u->frame = frame + 4; strcpy(u->cmd, "up"); u->a[0] = 5;
            /* keep events sorted */
            for (int i = nscript - 1; i > script_pos && script[i].frame < script[i - 1].frame; i--) {
                script_ev t = script[i]; script[i] = script[i - 1]; script[i - 1] = t;
            }
        } else if (!strcmp(e->cmd, "down")) touch_down((int)e->a[0], e->a[1], e->a[2]);
        else if (!strcmp(e->cmd, "move")) touch_move((int)e->a[0], e->a[1], e->a[2]);
        else if (!strcmp(e->cmd, "up")) touch_up((int)e->a[0]);
        else if (!strcmp(e->cmd, "swipe")) {
            sswipe.active = 1; sswipe.id = 6; sswipe.f0 = frame; sswipe.n = e->a[4] > 0 ? (int)e->a[4] : 6;
            sswipe.x1 = e->a[0]; sswipe.y1 = e->a[1]; sswipe.x2 = e->a[2]; sswipe.y2 = e->a[3];
            touch_down(6, e->a[0], e->a[1]);
        } else if (!strcmp(e->cmd, "back")) G.back(jni_env(), NULL);
        else if (!strcmp(e->cmd, "pad")) pad_button((int)e->a[0], (int)e->a[1]);
        else if (!strcmp(e->cmd, "audiore")) { sles_audio_suspend(); SDL_Delay(500); sles_audio_resume(); }
        else if (!strcmp(e->cmd, "shot")) pending_shot = 1;
    }
}

static void crash_handler(int sig, siginfo_t *si, void *uc_) {
    ucontext_t *uc = uc_;
    uintptr_t base = (uintptr_t)port_game.base;
#ifdef __arm__
    uintptr_t pc = uc->uc_mcontext.arm_pc, lr = uc->uc_mcontext.arm_lr;
#else
    uintptr_t pc = uc->uc_mcontext.gregs[REG_EIP], lr = 0;
#endif
    fprintf(stderr, "[port] FATAL: signal %d at %p (fault addr %p)\n", sig, (void *)pc, si->si_addr);
    if (pc >= base && pc < base + port_game.size) fprintf(stderr, "[port]   pc = libLEGO_M1.so+0x%lx\n", (unsigned long)(pc - base));
    if (lr >= base && lr < base + port_game.size) fprintf(stderr, "[port]   lr = libLEGO_M1.so+0x%lx\n", (unsigned long)(lr - base));
#ifdef __arm__
    fprintf(stderr, "[port]   r0=%08lx r1=%08lx r2=%08lx r3=%08lx\n", uc->uc_mcontext.arm_r0, uc->uc_mcontext.arm_r1,
            uc->uc_mcontext.arm_r2, uc->uc_mcontext.arm_r3);
#endif
    /* scan the stack for return addresses inside the game */
    uintptr_t *sp;
#ifdef __arm__
    sp = (uintptr_t *)uc->uc_mcontext.arm_sp;
#else
    sp = (uintptr_t *)uc->uc_mcontext.gregs[REG_ESP];
#endif
    int shown = 0;
    for (int i = 0; i < 512 && shown < 12; i++)
        if (sp[i] >= base && sp[i] < base + port_game.size) {
            fprintf(stderr, "[port]   stack: libLEGO_M1.so+0x%lx\n", (unsigned long)(sp[i] - base));
            shown++;
        }
    fflush(stderr);
    _exit(128 + sig);
}

/* ------------------------------------------------------------------ main */
int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = crash_handler;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
    sigaction(SIGILL, &sa, NULL);
    sigaction(SIGFPE, &sa, NULL);
    sigaction(SIGABRT, &sa, NULL);

    const char *gd = getenv("NINJAGO_DIR");
    if (!gd && argc > 1) gd = argv[1];
    if (!gd) gd = ".";
    char rp[PATH_MAX];
    if (!realpath(gd, rp)) snprintf(rp, sizeof(rp), "%s", gd);
    snprintf(port_cfg.game_dir, sizeof(port_cfg.game_dir), "%s", rp);
    snprintf(port_cfg.data_dir, sizeof(port_cfg.data_dir), "%s/data", port_cfg.game_dir);
    port_cfg.show_cursor = 1;
    char cfgpath[700];
    snprintf(cfgpath, sizeof(cfgpath), "%s/ninjago.cfg", port_cfg.game_dir);
    default_binds();
    load_config(cfgpath);
    if (getenv("NINJAGO_LOG_JNI")) port_cfg.log_jni = 1;
    if (getenv("NINJAGO_LOG_FILES")) port_cfg.log_files = 1;

    char libpath[700];
    const char *lp = getenv("NINJAGO_LIB");
    snprintf(libpath, sizeof(libpath), "%s", lp ? lp : "");
    if (!lp) snprintf(libpath, sizeof(libpath), "%s/libLEGO_M1.so", port_cfg.game_dir);
    if (!file_exists(libpath) && !lp && find_and_extract_apk(libpath) != 0) {
        LOG("ERROR: libLEGO_M1.so not found. Put your LEGO Ninjago Tournament .apk (or the extracted libLEGO_M1.so) into %s", port_cfg.game_dir);
        return 1;
    }
    if (find_obb() != 0) LOG("WARNING: no main.*.obb found in %s - the game data is missing", port_cfg.game_dir);

    /* --- SDL + GL context */
    SDL_SetHint("SDL_VIDEO_X11_FORCE_EGL", "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0) {
        LOG("SDL_Init: %s", SDL_GetError());
        return 3;
    }
    {
        SDL_version v;
        SDL_GetVersion(&v);
        char drv[256] = "";
        for (int i = 0; i < SDL_GetNumVideoDrivers(); i++) {
            strncat(drv, SDL_GetVideoDriver(i), sizeof(drv) - strlen(drv) - 2);
            strncat(drv, " ", sizeof(drv) - strlen(drv) - 1);
        }
        LOG("SDL %d.%d.%d, video driver '%s' (available: %s)", v.major, v.minor, v.patch,
            SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "none", drv);
        LOG("EGL lib: %s, GLES lib: %s", getenv("SDL_VIDEO_EGL_DRIVER") ? getenv("SDL_VIDEO_EGL_DRIVER") : "(default)",
            getenv("SDL_VIDEO_GL_DRIVER") ? getenv("SDL_VIDEO_GL_DRIVER") : "(default)");
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 1);
    SDL_DisplayMode dm;
    int W = 720, H = 480;
    if (SDL_GetDesktopDisplayMode(0, &dm) == 0 && dm.w > 0 && !getenv("NINJAGO_WINDOWED")) { W = dm.w; H = dm.h; }
    Uint32 wflags = SDL_WINDOW_OPENGL | (getenv("NINJAGO_WINDOWED") ? 0 : SDL_WINDOW_FULLSCREEN);
    SDL_Window *win = SDL_CreateWindow("LEGO Ninjago Tournament", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, W, H, wflags);
    if (!win) { LOG("SDL_CreateWindow: %s", SDL_GetError()); return 3; }
    SDL_GLContext ctx = SDL_GL_CreateContext(win);
    if (!ctx) { LOG("SDL_GL_CreateContext: %s", SDL_GetError()); return 3; }
    SDL_GL_SetSwapInterval(1);
    SDL_GL_GetDrawableSize(win, &W, &H);
    port_cfg.width = W;
    port_cfg.height = H;
    cursor_x = W / 2.0f;
    cursor_y = H / 2.0f;
    SDL_ShowCursor(SDL_DISABLE);
    LOG("display %dx%d", W, H);
    for (int i = 0; i < SDL_NumJoysticks(); i++)
        if (SDL_IsGameController(i) && SDL_GameControllerOpen(i)) LOG("controller: %s", SDL_GameControllerNameForIndex(i));

    if (gl_init() != 0) return 1;
    {
        const char *(*GetString)(unsigned) = port_gl_proc("glGetString");
        LOG("GL: %s | %s | %s", GetString(0x1F00), GetString(0x1F01), GetString(0x1F02));
        const char *ext = GetString(0x1F03);
        LOG("GL ext: ETC1=%d PVRTC=%d S3TC=%d ATC=%d program_binary=%d depth24=%d",
            !!strstr(ext, "ETC1"), !!strstr(ext, "pvrtc"), !!strstr(ext, "s3tc"), !!strstr(ext, "ATC"),
            !!strstr(ext, "get_program_binary"), !!strstr(ext, "depth24"));
    }
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) LOG("audio: SDL audio unavailable: %s", SDL_GetError());
    else sles_audio_init();
    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) != 0) LOG("SDL game controller init failed: %s", SDL_GetError());

    /* --- load the game */
    build_imports();
    if (so_load(&port_game, libpath, all_imports, n_all_imports) != 0) return 1;
    LOG("loaded %s at %p", libpath, (void *)port_game.base);
    so_run_init(&port_game);
    resolve_game();
    so_hook(&port_game, "_Z18fnaController_PollP13fnINPUTDEVICE", (void *)hook_controller_poll);
    if (getenv("NINJAGO_NATIVEPAD")) native_pad = atoi(getenv("NINJAGO_NATIVEPAD"));

    /* --- what GameActivity.onCreate does */
    void *env = jni_env();
    char p1[800], p2[800], p3[800];
    snprintf(p1, sizeof(p1), "%s/external", port_cfg.data_dir);
    snprintf(p2, sizeof(p2), "%s/files", port_cfg.data_dir);
    snprintf(p3, sizeof(p3), "%s/cache", port_cfg.data_dir);
    mkdirs(p1); mkdirs(p2); mkdirs(p3);
    G.set_write(env, NULL, jni_new_string(p1));
    G.set_save(env, NULL, jni_new_string(p2));
    G.set_cache(env, NULL, jni_new_string(p3));
    G.init_assets(env, NULL, jni_new_object("android/content/res/AssetManager"));
    G.set_cmdline(env, NULL, jni_new_string(getenv("NINJAGO_CMDLINE") ? getenv("NINJAGO_CMDLINE") : ""));
    G.set_device(env, NULL, jni_new_string("RG SP"), jni_new_string("rgsp"), jni_new_string("Anbernic"), jni_new_string("h700"));
    jobject entries;
    if (port_cfg.obb_path[0] && read_obb_entries(port_cfg.obb_path, &entries) == 0)
        G.add_obb(env, NULL, jni_new_string(port_cfg.obb_path), entries);

    /* --- what the GL renderer does */
    jobject cfg = jni_new_object("com/google/android/gles_jni/EGLConfigImpl");
    {
        void *(*GetCurrentDisplay)(void) = port_gl_proc("eglGetCurrentDisplay");
        void *(*GetCurrentContext)(void) = port_gl_proc("eglGetCurrentContext");
        unsigned (*QueryContext)(void *, void *, int, int *) = port_gl_proc("eglQueryContext");
        unsigned (*ChooseConfig)(void *, const int *, void **, int, int *) = port_gl_proc("eglChooseConfig");
        int id = 0, n = 0;
        void *conf = NULL;
        void *dpy = GetCurrentDisplay();
        if (dpy && QueryContext(dpy, GetCurrentContext(), 0x3028 /* EGL_CONFIG_ID */, &id)) {
            int attrs[] = { 0x3028, id, 0x3038 };
            ChooseConfig(dpy, attrs, &conf, 1, &n);
        }
        LOG("EGL display %p, config id %d -> %p", dpy, id, conf);
        jni_obj_set_field_int(cfg, "mEGLConfig", (int32_t)(uintptr_t)conf);
    }
    G.init(env, NULL, cfg, jni_new_object("com/lego/ninjago/toe/GameActivity"));
    G.resize(env, NULL, W, H);
    G.focus(env, NULL, 1);
    LOG("game initialised, entering main loop");

    load_script(getenv("NINJAGO_SCRIPT"));
    int max_frames = getenv("NINJAGO_FRAMES") ? atoi(getenv("NINJAGO_FRAMES")) : 0;
    int shot_every = getenv("NINJAGO_SHOT_EVERY") ? atoi(getenv("NINJAGO_SHOT_EVERY")) : 0;
    Uint32 last = SDL_GetTicks();
    Uint32 fps_t = last;
    int frames = 0, fps_frames = 0, running = 1;
    evdev_open_all();
    while (running && !quit_requested) {
        if (n_evdev) evdev_poll();
        check_lid();
        if (sleep_requested) { sleep_requested = 0; do_sleep(); last = SDL_GetTicks(); continue; }
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            switch (ev.type) {
            case SDL_QUIT: running = 0; break;
            case SDL_CONTROLLERDEVICEADDED: SDL_GameControllerOpen(ev.cdevice.which); break;
            case SDL_CONTROLLERBUTTONDOWN: if (!n_evdev) pad_button(ev.cbutton.button, 1); break;
            case SDL_CONTROLLERBUTTONUP: if (!n_evdev) pad_button(ev.cbutton.button, 0); break;
            case SDL_CONTROLLERAXISMOTION: if (!n_evdev) pad_axis(ev.caxis.axis, ev.caxis.value); break;
            case SDL_MOUSEBUTTONDOWN: touch_down(1, ev.button.x, ev.button.y); break;
            case SDL_MOUSEBUTTONUP: touch_up(1); break;
            case SDL_MOUSEMOTION: if (ev.motion.state) touch_move(1, ev.motion.x, ev.motion.y); break;
            case SDL_KEYDOWN:
                if (ev.key.keysym.sym == SDLK_ESCAPE) running = 0;
                break;
            }
        }
        Uint32 now = SDL_GetTicks();
        update_input((now - last) / 1000.0f);
        last = now;
        run_script(frames);
        G.render(env, NULL);
        draw_cursor();
        frames++;
        fps_frames++;
        if (pending_shot || (shot_every && frames % shot_every == 0)) {
            pending_shot = 0;
            char sp[800];
            snprintf(sp, sizeof(sp), "%s/shot_%05d.ppm", port_cfg.data_dir, frames);
            save_screenshot(sp);
        }
        SDL_GL_SwapWindow(win);
        if (port_cfg.fps_cap > 0) {
            Uint32 target = 1000 / port_cfg.fps_cap, spent = SDL_GetTicks() - now;
            if (spent < target) SDL_Delay(target - spent);
        }
        if (now - fps_t >= 5000) {
            long rss = 0;
            FILE *st = fopen("/proc/self/statm", "r");
            if (st) { long a; if (fscanf(st, "%ld %ld", &a, &rss) != 2) rss = 0; fclose(st); }
            LOG("fps: %.1f  mem: %ld MB  textures: %.0f MB", fps_frames * 1000.0 / (now - fps_t),
                rss * sysconf(_SC_PAGESIZE) / 1048576, gl_texture_bytes() / 1048576.0);
            fps_t = now;
            fps_frames = 0;
        }
        if (max_frames && frames >= max_frames) break;
    }
    LOG("exiting");
    G.pause(env, NULL);
    SDL_Quit();
    _exit(0);
}
