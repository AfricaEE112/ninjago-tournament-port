/* OpenSL ES (Android flavour) implemented on top of SDL2 audio.
 * Supports: engine, output mix, audio players fed by Android simple buffer
 * queues (PCM) or by file descriptors (MP3/WAV), with play/volume/seek/rate. */
#define _GNU_SOURCE
#include "port.h"
#include <SDL.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#include "dr_mp3.h"
#define DR_WAV_IMPLEMENTATION
#define DR_WAV_NO_STDIO
#include "dr_wav.h"

typedef uint32_t SLuint32;
typedef int32_t SLint32;
typedef int16_t SLint16;
typedef uint32_t SLresult;
typedef uint32_t SLboolean;
typedef const void *SLInterfaceID;

#define SL_RESULT_SUCCESS 0
#define SL_RESULT_PARAMETER_INVALID 2
#define SL_RESULT_FEATURE_UNSUPPORTED 12
#define SL_OBJECT_STATE_REALIZED 2
#define SL_PLAYSTATE_STOPPED 1
#define SL_PLAYSTATE_PAUSED 2
#define SL_PLAYSTATE_PLAYING 3
#define SL_PLAYEVENT_HEADATEND 1
#define SL_TIME_UNKNOWN 0xffffffffu
#define SL_DATALOCATOR_ANDROIDFD 0x800007BC
#define SL_DATALOCATOR_ANDROIDSIMPLEBUFFERQUEUE 0x800007BD
#define SL_DATALOCATOR_BUFFERQUEUE 6
#define SL_DATALOCATOR_URI 1
#define SL_DATAFORMAT_MIME 1
#define SL_DATAFORMAT_PCM 2

/* Interface IDs: the game compares the pointers it reads from these symbols. */
static const uint8_t iid_storage[8][16];
static const void *IID_ENGINE = iid_storage[0], *IID_PLAY = iid_storage[1], *IID_VOLUME = iid_storage[2],
                  *IID_SEEK = iid_storage[3], *IID_RATE = iid_storage[4], *IID_BQ = iid_storage[5];
SLInterfaceID SL_IID_ENGINE_v, SL_IID_PLAY_v, SL_IID_VOLUME_v, SL_IID_SEEK_v, SL_IID_PLAYBACKRATE_v, SL_IID_ANDROIDSIMPLEBUFFERQUEUE_v;

typedef struct { SLuint32 type; } locator_hdr;
typedef struct { SLuint32 type; SLint32 fd; int64_t offset; int64_t length; } locator_fd;
typedef struct { SLuint32 type; SLuint32 numBuffers; } locator_bq;
typedef struct { SLuint32 type; const char *uri; } locator_uri;
typedef struct { SLuint32 formatType, numChannels, samplesPerSec, bitsPerSample, containerSize, channelMask, endianness; } format_pcm;
typedef struct { void *pLocator; void *pFormat; } data_source;

typedef void (*bq_callback)(void *caller, void *ctx);
typedef void (*play_callback)(void *caller, void *ctx, SLuint32 event);

#define MAXQ 16
enum { OBJ_ENGINE = 1, OBJ_MIX, OBJ_PLAYER };

typedef struct player {
    /* interface "vtable pointer" slots: the address of each slot is the interface handle */
    const void *obj_vt, *engine_vt, *play_vt, *vol_vt, *seek_vt, *rate_vt, *bq_vt;
    int kind;
    struct player *next;
    /* playback */
    int state;
    int channels, bits, rate;          /* source format */
    double pos;                        /* fractional source frame position */
    float vol_l, vol_r;
    int16_t level, pan;
    int muted, pan_enabled;
    int16_t playrate;                  /* permille */
    /* buffer queue */
    struct { const uint8_t *data; uint32_t size; } q[MAXQ];
    int qhead, qcount;
    uint32_t qindex;
    bq_callback bq_cb;
    void *bq_ctx;
    void *bq_itf;
    /* play callbacks */
    play_callback play_cb;
    void *play_ctx;
    uint32_t event_mask;
    /* streamed file (fd) */
    int is_stream;
    int fd;
    int64_t f_off, f_len, f_pos;
    int codec;                         /* 1 = mp3, 2 = wav */
    drmp3 mp3;
    drwav wav;
    int16_t sbuf[4096 * 2];
    int sbuf_frames, sbuf_pos;
    int at_end;
    int loop;
    uint64_t frames_played;
} player;

static pthread_mutex_t mix_lock;
static player *players;
static SDL_AudioDeviceID audio_dev;
static int out_rate = 44100;

static player *init_vt(player *p);
static player *from_itf(const void *itf, size_t slot_off) { return (player *)((char *)itf - slot_off); }
#define SELF(itf, slot) from_itf(itf, offsetof(player, slot))

static void update_gain(player *p) {
    float g = p->muted ? 0.0f : powf(10.0f, p->level / 2000.0f);
    float l = 1.0f, r = 1.0f;
    if (p->pan_enabled) {
        if (p->pan > 0) l = 1.0f - p->pan / 1000.0f;
        else r = 1.0f + p->pan / 1000.0f;
    }
    p->vol_l = g * l;
    p->vol_r = g * r;
}

/* ------------------------------------------------------------- stream decoding */
static size_t fd_read(void *u, void *out, size_t n) {
    player *p = u;
    if (p->f_len >= 0 && p->f_pos + (int64_t)n > p->f_len) n = (size_t)(p->f_len - p->f_pos);
    ssize_t r = pread(p->fd, out, n, p->f_off + p->f_pos);
    if (r <= 0) return 0;
    p->f_pos += r;
    return (size_t)r;
}
static drmp3_bool32 fd_seek_mp3(void *u, int off, drmp3_seek_origin o) {
    player *p = u;
    int64_t np = o == DRMP3_SEEK_SET ? off : o == DRMP3_SEEK_CUR ? p->f_pos + off : p->f_len + off;
    if (np < 0 || (p->f_len >= 0 && np > p->f_len)) return DRMP3_FALSE;
    p->f_pos = np;
    return DRMP3_TRUE;
}
static drmp3_bool32 fd_tell_mp3(void *u, drmp3_int64 *c) { *c = ((player *)u)->f_pos; return DRMP3_TRUE; }
static drwav_bool32 fd_seek_wav(void *u, int off, drwav_seek_origin o) {
    player *p = u;
    int64_t np = o == DRWAV_SEEK_SET ? off : o == DRWAV_SEEK_CUR ? p->f_pos + off : p->f_len + off;
    if (np < 0 || (p->f_len >= 0 && np > p->f_len)) return DRWAV_FALSE;
    p->f_pos = np;
    return DRWAV_TRUE;
}
static drwav_bool32 fd_tell_wav(void *u, drwav_int64 *c) { *c = ((player *)u)->f_pos; return DRWAV_TRUE; }

static int stream_open(player *p) {
    uint8_t magic[4] = {0};
    pread(p->fd, magic, 4, p->f_off);
    p->f_pos = 0;
    if (!memcmp(magic, "RIFF", 4)) {
        if (!drwav_init(&p->wav, fd_read, fd_seek_wav, fd_tell_wav, p, NULL)) return -1;
        p->codec = 2;
        p->channels = p->wav.channels;
        p->rate = p->wav.sampleRate;
    } else {
        if (!drmp3_init(&p->mp3, fd_read, fd_seek_mp3, fd_tell_mp3, NULL, p, NULL)) return -1;
        p->codec = 1;
        p->channels = p->mp3.channels;
        p->rate = p->mp3.sampleRate;
    }
    p->bits = 16;
    return 0;
}
static void stream_rewind(player *p) {
    if (p->codec == 1) drmp3_seek_to_pcm_frame(&p->mp3, 0);
    else if (p->codec == 2) drwav_seek_to_pcm_frame(&p->wav, 0);
    p->sbuf_frames = p->sbuf_pos = 0;
    p->pos = 0;
    p->at_end = 0;
    p->frames_played = 0;
}
static int stream_fill(player *p) {
    uint64_t n = 0, want = 4096;
    if (p->codec == 1) n = drmp3_read_pcm_frames_s16(&p->mp3, want, p->sbuf);
    else if (p->codec == 2) n = drwav_read_pcm_frames_s16(&p->wav, want, p->sbuf);
    p->sbuf_frames = (int)n;
    p->sbuf_pos = 0;
    return (int)n;
}

/* ------------------------------------------------------------- mixer */
static void fire_play_event(player *p, uint32_t ev) {
    if (p->play_cb && (p->event_mask & ev)) p->play_cb(&p->play_vt, p->play_ctx, ev);
}

/* returns 0 when out of data */
static int next_frame_bq(player *p, int *l, int *r) {
    while (p->qcount) {
        int fsz = p->channels * (p->bits / 8);
        uint32_t idx = (uint32_t)p->pos;
        const uint8_t *buf = p->q[p->qhead].data;
        uint32_t frames = p->q[p->qhead].size / fsz;
        if (idx < frames) {
            const uint8_t *s = buf + idx * fsz;
            if (p->bits == 16) {
                *l = ((const int16_t *)s)[0];
                *r = p->channels > 1 ? ((const int16_t *)s)[1] : *l;
            } else {
                *l = ((int)s[0] - 128) << 8;
                *r = p->channels > 1 ? ((int)s[1] - 128) << 8 : *l;
            }
            return 1;
        }
        /* buffer finished */
        p->pos -= frames;
        p->qhead = (p->qhead + 1) % MAXQ;
        p->qcount--;
        p->qindex++;
        if (p->bq_cb) p->bq_cb(p->bq_itf, p->bq_ctx); /* may enqueue (recursive lock) */
    }
    return 0;
}
static int next_frame_stream(player *p, int *l, int *r) {
    for (;;) {
        int idx = (int)p->pos;
        if (idx < p->sbuf_frames) {
            const int16_t *s = p->sbuf + idx * p->channels;
            *l = s[0];
            *r = p->channels > 1 ? s[1] : s[0];
            return 1;
        }
        p->pos -= p->sbuf_frames;
        if (p->at_end) return 0;
        if (stream_fill(p) == 0) {
            if (p->loop) { stream_rewind(p); if (stream_fill(p) == 0) { p->at_end = 1; return 0; } }
            else { p->at_end = 1; return 0; }
        }
    }
}

static void audio_cb(void *ud, Uint8 *stream, int len) {
    (void)ud;
    int frames = len / 4;
    static int32_t acc[8192 * 2];
    if (frames > 8192) frames = 8192;
    memset(acc, 0, frames * 2 * sizeof(int32_t));
    pthread_mutex_lock(&mix_lock);
    for (player *p = players; p; p = p->next) {
        if (p->kind != OBJ_PLAYER || p->state != SL_PLAYSTATE_PLAYING || !p->rate) continue;
        double step = (double)p->rate / out_rate * (p->playrate / 1000.0);
        for (int i = 0; i < frames; i++) {
            int l, r;
            int ok = p->is_stream ? next_frame_stream(p, &l, &r) : next_frame_bq(p, &l, &r);
            if (!ok) {
                if (p->is_stream && p->at_end) {
                    p->state = SL_PLAYSTATE_PAUSED; /* Android pauses at end of a non-looping stream */
                    fire_play_event(p, SL_PLAYEVENT_HEADATEND);
                }
                break;
            }
            acc[i * 2] += (int32_t)(l * p->vol_l);
            acc[i * 2 + 1] += (int32_t)(r * p->vol_r);
            p->pos += step;
            p->frames_played++;
        }
    }
    pthread_mutex_unlock(&mix_lock);
    int16_t *out = (int16_t *)stream;
    for (int i = 0; i < frames * 2; i++) {
        int32_t v = acc[i];
        out[i] = v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)v;
    }
    static FILE *dump;
    static int dump_init;
    if (!dump_init) { dump_init = 1; if (getenv("NINJAGO_AUDIO_DUMP")) dump = fopen(getenv("NINJAGO_AUDIO_DUMP"), "wb"); }
    if (dump) fwrite(out, 4, frames, dump);
}

static int audio_open(void);
int sles_audio_init(void) {
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&mix_lock, &a);
    return audio_open();
}
/* close the ALSA device before suspend and open it fresh afterwards: a PCM that
 * was open across suspend-to-RAM does not recover in SDL 2.0.12 */
void sles_audio_suspend(void) {
    if (!audio_dev) return;
    SDL_CloseAudioDevice(audio_dev);
    audio_dev = 0;
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
}
void sles_audio_resume(void) {
    if (audio_dev) return;
    for (int i = 0; i < 10; i++) {
        if (SDL_InitSubSystem(SDL_INIT_AUDIO) == 0 && audio_open() == 0) return;
        LOG("audio: reopen failed (%s), retrying", SDL_GetError());
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        SDL_Delay(300);
    }
}
static int audio_open(void) {
    SDL_AudioSpec want = {0}, have;
    want.freq = 44100;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    want.callback = audio_cb;
    audio_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
    if (!audio_dev) { LOG("audio: SDL_OpenAudioDevice failed: %s", SDL_GetError()); return -1; }
    out_rate = have.freq;
    SDL_PauseAudioDevice(audio_dev, 0);
    LOG("audio: %d Hz, buffer %d", have.freq, have.samples);
    return 0;
}
void sles_pause_all(int pause) { if (audio_dev) SDL_PauseAudioDevice(audio_dev, pause); }

/* ------------------------------------------------------------- SLObjectItf */
static player *new_player(int kind) {
    player *p = calloc(1, sizeof(player));
    p->kind = kind;
    p->state = SL_PLAYSTATE_STOPPED;
    p->playrate = 1000;
    p->fd = -1;
    init_vt(p);
    update_gain(p);
    pthread_mutex_lock(&mix_lock);
    p->next = players;
    players = p;
    pthread_mutex_unlock(&mix_lock);
    return p;
}

static SLresult Obj_Realize(const void *self, SLboolean async) { (void)self; (void)async; return 0; }
static SLresult Obj_Resume(const void *self, SLboolean async) { (void)self; (void)async; return 0; }
static SLresult Obj_GetState(const void *self, SLuint32 *st) { (void)self; *st = SL_OBJECT_STATE_REALIZED; return 0; }
static SLresult Obj_GetInterface(const void *self, SLInterfaceID iid, void *out) {
    player *p = SELF(self, obj_vt);
    void **o = out;
    if (iid == IID_ENGINE && p->kind == OBJ_ENGINE) *o = &p->engine_vt;
    else if (p->kind == OBJ_PLAYER && iid == IID_PLAY) *o = &p->play_vt;
    else if (p->kind == OBJ_PLAYER && iid == IID_VOLUME) *o = &p->vol_vt;
    else if (p->kind == OBJ_PLAYER && iid == IID_SEEK) *o = &p->seek_vt;
    else if (p->kind == OBJ_PLAYER && iid == IID_RATE) *o = &p->rate_vt;
    else if (p->kind == OBJ_PLAYER && iid == IID_BQ) *o = &p->bq_vt;
    else { *o = NULL; return SL_RESULT_FEATURE_UNSUPPORTED; }
    return 0;
}
static SLresult Obj_RegisterCallback(const void *self, void *cb, void *ctx) { (void)self; (void)cb; (void)ctx; return 0; }
static void Obj_Abort(const void *self) { (void)self; }
static void Obj_Destroy(const void *self) {
    player *p = SELF(self, obj_vt);
    pthread_mutex_lock(&mix_lock);
    for (player **pp = &players; *pp; pp = &(*pp)->next)
        if (*pp == p) { *pp = p->next; break; }
    pthread_mutex_unlock(&mix_lock);
    if (p->codec == 1) drmp3_uninit(&p->mp3);
    if (p->codec == 2) drwav_uninit(&p->wav);
    free(p);
}
static SLresult Obj_SetPriority(const void *s, SLint32 a, SLboolean b) { (void)s; (void)a; (void)b; return 0; }
static SLresult Obj_GetPriority(const void *s, SLint32 *a, SLboolean *b) { (void)s; *a = 0; *b = 0; return 0; }
static SLresult Obj_SetLoss(const void *s, SLint16 n, SLInterfaceID *i, SLboolean e) { (void)s; (void)n; (void)i; (void)e; return 0; }
static const void *obj_vtable[] = { Obj_Realize, Obj_Resume, Obj_GetState, Obj_GetInterface, Obj_RegisterCallback,
                                    Obj_Abort, Obj_Destroy, Obj_SetPriority, Obj_GetPriority, Obj_SetLoss };

/* ------------------------------------------------------------- SLEngineItf */
static SLresult Eng_Unsupported(void) { return SL_RESULT_FEATURE_UNSUPPORTED; }
static SLresult Eng_CreateAudioPlayer(const void *self, void **out, data_source *src, void *snk,
                                      SLuint32 n, const SLInterfaceID *ids, const SLboolean *req) {
    (void)self; (void)snk; (void)n; (void)ids; (void)req;
    player *p = new_player(OBJ_PLAYER);
    locator_hdr *loc = src->pLocator;
    if (loc->type == SL_DATALOCATOR_ANDROIDSIMPLEBUFFERQUEUE || loc->type == SL_DATALOCATOR_BUFFERQUEUE) {
        format_pcm *f = src->pFormat;
        if (f && f->formatType == SL_DATAFORMAT_PCM) {
            p->channels = f->numChannels;
            p->bits = f->bitsPerSample;
            p->rate = f->samplesPerSec / 1000;
        }
    } else if (loc->type == SL_DATALOCATOR_ANDROIDFD) {
        locator_fd *fl = (locator_fd *)loc;
        p->is_stream = 1;
        p->fd = fl->fd;
        p->f_off = fl->offset;
        p->f_len = fl->length < 0 ? -1 : fl->length;
        if (stream_open(p) != 0) {
            LOG("audio: cannot decode fd %d @%lld (+%lld)", fl->fd, (long long)fl->offset, (long long)fl->length);
            Obj_Destroy(&p->obj_vt);
            *out = NULL;
            return SL_RESULT_PARAMETER_INVALID;
        }
    } else {
        LOG("audio: unsupported data locator 0x%x", loc->type);
        Obj_Destroy(&p->obj_vt);
        *out = NULL;
        return SL_RESULT_FEATURE_UNSUPPORTED;
    }
    *out = &p->obj_vt;
    return 0;
}
static SLresult Eng_CreateOutputMix(const void *self, void **out, SLuint32 n, const SLInterfaceID *ids, const SLboolean *req) {
    (void)self; (void)n; (void)ids; (void)req;
    player *p = new_player(OBJ_MIX);
    *out = &p->obj_vt;
    return 0;
}
static SLresult Eng_QueryNum(const void *s, SLuint32 *n) { (void)s; *n = 0; return 0; }
static const void *engine_vtable[] = { Eng_Unsupported, Eng_Unsupported, Eng_CreateAudioPlayer, Eng_Unsupported,
                                       Eng_Unsupported, Eng_Unsupported, Eng_Unsupported, Eng_CreateOutputMix,
                                       Eng_Unsupported, Eng_Unsupported, Eng_Unsupported, Eng_Unsupported,
                                       Eng_QueryNum, Eng_Unsupported, Eng_Unsupported };

/* ------------------------------------------------------------- SLPlayItf */
static SLresult Play_SetPlayState(const void *self, SLuint32 st) {
    player *p = SELF(self, play_vt);
    pthread_mutex_lock(&mix_lock);
    if (st == SL_PLAYSTATE_STOPPED) {
        if (p->is_stream) stream_rewind(p);
        else p->pos = 0;
    }
    if (st == SL_PLAYSTATE_PLAYING && p->is_stream && p->at_end) stream_rewind(p);
    p->state = st;
    pthread_mutex_unlock(&mix_lock);
    return 0;
}
static SLresult Play_GetPlayState(const void *self, SLuint32 *st) { *st = SELF(self, play_vt)->state; return 0; }
static SLresult Play_GetDuration(const void *self, SLuint32 *ms) {
    player *p = SELF(self, play_vt);
    *ms = SL_TIME_UNKNOWN;
    if (p->codec == 2 && p->rate) *ms = (SLuint32)(p->wav.totalPCMFrameCount * 1000 / p->rate);
    return 0;
}
static SLresult Play_GetPosition(const void *self, SLuint32 *ms) {
    player *p = SELF(self, play_vt);
    *ms = p->rate ? (SLuint32)(p->frames_played * 1000 / out_rate) : 0;
    return 0;
}
static SLresult Play_RegisterCallback(const void *self, play_callback cb, void *ctx) {
    player *p = SELF(self, play_vt);
    p->play_cb = cb;
    p->play_ctx = ctx;
    return 0;
}
static SLresult Play_SetMask(const void *self, SLuint32 m) { SELF(self, play_vt)->event_mask = m; return 0; }
static SLresult Play_GetMask(const void *self, SLuint32 *m) { *m = SELF(self, play_vt)->event_mask; return 0; }
static SLresult Play_Nop1(const void *self, SLuint32 v) { (void)self; (void)v; return 0; }
static SLresult Play_Nop0(const void *self) { (void)self; return 0; }
static SLresult Play_GetU(const void *self, SLuint32 *v) { (void)self; *v = 0; return 0; }
static const void *play_vtable[] = { Play_SetPlayState, Play_GetPlayState, Play_GetDuration, Play_GetPosition,
                                     Play_RegisterCallback, Play_SetMask, Play_GetMask, Play_Nop1, Play_Nop0,
                                     Play_GetU, Play_Nop1, Play_GetU };

/* ------------------------------------------------------------- SLVolumeItf */
static SLresult Vol_SetLevel(const void *self, SLint16 l) { player *p = SELF(self, vol_vt); p->level = l; update_gain(p); return 0; }
static SLresult Vol_GetLevel(const void *self, SLint16 *l) { *l = SELF(self, vol_vt)->level; return 0; }
static SLresult Vol_GetMax(const void *self, SLint16 *l) { (void)self; *l = 0; return 0; }
static SLresult Vol_SetMute(const void *self, SLboolean m) { player *p = SELF(self, vol_vt); p->muted = m; update_gain(p); return 0; }
static SLresult Vol_GetMute(const void *self, SLboolean *m) { *m = SELF(self, vol_vt)->muted; return 0; }
static SLresult Vol_EnablePan(const void *self, SLboolean e) { player *p = SELF(self, vol_vt); p->pan_enabled = e; update_gain(p); return 0; }
static SLresult Vol_IsPan(const void *self, SLboolean *e) { *e = SELF(self, vol_vt)->pan_enabled; return 0; }
static SLresult Vol_SetPan(const void *self, SLint16 v) { player *p = SELF(self, vol_vt); p->pan = v; update_gain(p); return 0; }
static SLresult Vol_GetPan(const void *self, SLint16 *v) { *v = SELF(self, vol_vt)->pan; return 0; }
static const void *vol_vtable[] = { Vol_SetLevel, Vol_GetLevel, Vol_GetMax, Vol_SetMute, Vol_GetMute,
                                    Vol_EnablePan, Vol_IsPan, Vol_SetPan, Vol_GetPan };

/* ------------------------------------------------------------- SLSeekItf */
static SLresult Seek_SetPosition(const void *self, SLuint32 ms, SLuint32 mode) {
    (void)mode;
    player *p = SELF(self, seek_vt);
    pthread_mutex_lock(&mix_lock);
    if (p->is_stream) {
        uint64_t fr = (uint64_t)ms * p->rate / 1000;
        if (p->codec == 1) drmp3_seek_to_pcm_frame(&p->mp3, fr);
        else if (p->codec == 2) drwav_seek_to_pcm_frame(&p->wav, fr);
        p->sbuf_frames = p->sbuf_pos = 0;
        p->pos = 0;
        p->at_end = 0;
    }
    pthread_mutex_unlock(&mix_lock);
    return 0;
}
static SLresult Seek_SetLoop(const void *self, SLboolean en, SLuint32 a, SLuint32 b) {
    (void)a; (void)b;
    SELF(self, seek_vt)->loop = en;
    return 0;
}
static SLresult Seek_GetLoop(const void *self, SLboolean *en, SLuint32 *a, SLuint32 *b) {
    *en = SELF(self, seek_vt)->loop;
    *a = 0;
    *b = SL_TIME_UNKNOWN;
    return 0;
}
static const void *seek_vtable[] = { Seek_SetPosition, Seek_SetLoop, Seek_GetLoop };

/* ------------------------------------------------------------- SLPlaybackRateItf */
static SLresult Rate_Set(const void *self, SLint16 r) { SELF(self, rate_vt)->playrate = r > 0 ? r : 1000; return 0; }
static SLresult Rate_Get(const void *self, SLint16 *r) { *r = SELF(self, rate_vt)->playrate; return 0; }
static SLresult Rate_Unsupported(void) { return SL_RESULT_FEATURE_UNSUPPORTED; }
static SLresult Rate_GetRange(const void *self, uint8_t idx, SLint16 *mn, SLint16 *mx, SLint16 *st, SLuint32 *cap) {
    (void)self;
    if (idx > 0) return SL_RESULT_PARAMETER_INVALID; /* game iterates until failure */
    *mn = 500; *mx = 2000; *st = 0; *cap = 0;
    return 0;
}
static const void *rate_vtable[] = { Rate_Set, Rate_Get, Rate_Unsupported, Rate_Unsupported, Rate_Unsupported, Rate_GetRange };

/* ------------------------------------------------------------- SLAndroidSimpleBufferQueueItf */
static SLresult BQ_Enqueue(const void *self, const void *buf, SLuint32 size) {
    player *p = SELF(self, bq_vt);
    pthread_mutex_lock(&mix_lock);
    if (p->qcount >= MAXQ) { pthread_mutex_unlock(&mix_lock); return 7; /* SL_RESULT_BUFFER_INSUFFICIENT */ }
    int i = (p->qhead + p->qcount) % MAXQ;
    p->q[i].data = buf;
    p->q[i].size = size;
    p->qcount++;
    pthread_mutex_unlock(&mix_lock);
    return 0;
}
static SLresult BQ_Clear(const void *self) {
    player *p = SELF(self, bq_vt);
    pthread_mutex_lock(&mix_lock);
    p->qcount = 0;
    p->qhead = 0;
    p->pos = 0;
    pthread_mutex_unlock(&mix_lock);
    return 0;
}
static SLresult BQ_GetState(const void *self, SLuint32 *st) {
    player *p = SELF(self, bq_vt);
    st[0] = p->qcount;
    st[1] = p->qindex;
    return 0;
}
static SLresult BQ_RegisterCallback(const void *self, bq_callback cb, void *ctx) {
    player *p = SELF(self, bq_vt);
    p->bq_cb = cb;
    p->bq_ctx = ctx;
    p->bq_itf = (void *)self;
    return 0;
}
static const void *bq_vtable[] = { BQ_Enqueue, BQ_Clear, BQ_GetState, BQ_RegisterCallback };

/* ------------------------------------------------------------- entry point */
static SLresult b_slCreateEngine(void **out, SLuint32 no, const void *opts, SLuint32 ni, const SLInterfaceID *ids, const SLboolean *req) {
    (void)no; (void)opts; (void)ni; (void)ids; (void)req;
    player *p = new_player(OBJ_ENGINE);
    *out = &p->obj_vt;
    LOG("audio: slCreateEngine");
    return 0;
}

/* every player gets every vtable; GetInterface hands out the right slot */
__attribute__((constructor)) static void sles_init_ids(void) {
    SL_IID_ENGINE_v = IID_ENGINE; SL_IID_PLAY_v = IID_PLAY; SL_IID_VOLUME_v = IID_VOLUME;
    SL_IID_SEEK_v = IID_SEEK; SL_IID_PLAYBACKRATE_v = IID_RATE; SL_IID_ANDROIDSIMPLEBUFFERQUEUE_v = IID_BQ;
}

static player *init_vt(player *p) {
    p->obj_vt = obj_vtable; p->engine_vt = engine_vtable; p->play_vt = play_vtable; p->vol_vt = vol_vtable;
    p->seek_vt = seek_vtable; p->rate_vt = rate_vtable; p->bq_vt = bq_vtable;
    return p;
}

static const so_import table[] = {
    { "slCreateEngine", (void *)b_slCreateEngine },
    { "SL_IID_ENGINE", &SL_IID_ENGINE_v },
    { "SL_IID_PLAY", &SL_IID_PLAY_v },
    { "SL_IID_VOLUME", &SL_IID_VOLUME_v },
    { "SL_IID_SEEK", &SL_IID_SEEK_v },
    { "SL_IID_PLAYBACKRATE", &SL_IID_PLAYBACKRATE_v },
    { "SL_IID_ANDROIDSIMPLEBUFFERQUEUE", &SL_IID_ANDROIDSIMPLEBUFFERQUEUE_v },
};
const so_import *sles_imports(size_t *count) {
    *count = sizeof(table) / sizeof(table[0]);
    return table;
}
