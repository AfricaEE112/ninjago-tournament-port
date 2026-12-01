/* A tiny fake Java VM: just enough JNI for libLEGO_M1.so. */
#define _GNU_SOURCE
#include "port.h"
#include <pthread.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

typedef int32_t jint;
typedef int64_t jlong;
typedef uint8_t jboolean;
typedef uint16_t jchar;
typedef union { jboolean z; int8_t b; jchar c; int16_t s; jint i; jlong j; float f; double d; void *l; } jvalue;

enum { K_OBJECT = 1, K_CLASS, K_STRING, K_OBJARRAY, K_PRIMARRAY };

#define MAX_FIELDS 8
typedef struct jobj {
    uint32_t magic;
    int kind;
    char *cls;              /* class name, slash-separated */
    char *str;              /* K_STRING: UTF-8 contents; K_CLASS: same as cls */
    jchar *str16;
    int n;                  /* array length */
    int elsize;
    void *data;             /* array storage */
    int nfields;
    struct { const char *name; int64_t v; } fields[MAX_FIELDS];
} jobj;
#define JMAGIC 0x4a4f424a

typedef struct { char cls[128]; char name[96]; char sig[160]; } jmember;

static pthread_mutex_t jlock = PTHREAD_MUTEX_INITIALIZER;
static jmember *members[512];
static int nmembers;
static jobj *classes[256];
static int nclasses;

static jobj *new_obj(int kind, const char *cls) {
    jobj *o = calloc(1, sizeof(jobj));
    o->magic = JMAGIC;
    o->kind = kind;
    o->cls = strdup(cls ? cls : "java/lang/Object");
    return o;
}
static jobj *as_obj(void *p) {
    jobj *o = p;
    return (o && o->magic == JMAGIC) ? o : NULL;
}

jobject jni_find_class(const char *name) {
    char n[160];
    snprintf(n, sizeof(n), "%s", name);
    for (char *c = n; *c; c++) if (*c == '.') *c = '/';
    pthread_mutex_lock(&jlock);
    for (int i = 0; i < nclasses; i++)
        if (!strcmp(classes[i]->cls, n)) { pthread_mutex_unlock(&jlock); return classes[i]; }
    jobj *c = new_obj(K_CLASS, n);
    c->str = c->cls;
    if (nclasses < 256) classes[nclasses++] = c;
    pthread_mutex_unlock(&jlock);
    return c;
}

static jmember *intern_member(const char *cls, const char *name, const char *sig) {
    pthread_mutex_lock(&jlock);
    for (int i = 0; i < nmembers; i++)
        if (!strcmp(members[i]->name, name) && !strcmp(members[i]->sig, sig) && !strcmp(members[i]->cls, cls)) {
            pthread_mutex_unlock(&jlock);
            return members[i];
        }
    jmember *m = calloc(1, sizeof(jmember));
    snprintf(m->cls, sizeof(m->cls), "%s", cls);
    snprintf(m->name, sizeof(m->name), "%s", name);
    snprintf(m->sig, sizeof(m->sig), "%s", sig);
    if (nmembers < 512) members[nmembers++] = m;
    pthread_mutex_unlock(&jlock);
    return m;
}

jobject jni_new_string(const char *s) {
    jobj *o = new_obj(K_STRING, "java/lang/String");
    o->str = strdup(s ? s : "");
    o->n = (int)strlen(o->str);
    return o;
}
jobject jni_new_object(const char *cls) { return new_obj(K_OBJECT, cls); }
jobject jni_new_object_array(const char *cls, int n) {
    jobj *o = new_obj(K_OBJARRAY, cls);
    o->n = n;
    o->elsize = sizeof(void *);
    o->data = calloc(n ? n : 1, sizeof(void *));
    return o;
}
void jni_set_array_element(jobject arr, int i, jobject v) {
    jobj *a = as_obj(arr);
    if (a && i >= 0 && i < a->n) ((void **)a->data)[i] = v;
}
static void set_field(jobj *o, const char *name, int64_t v) {
    for (int i = 0; i < o->nfields; i++)
        if (!strcmp(o->fields[i].name, name)) { o->fields[i].v = v; return; }
    if (o->nfields < MAX_FIELDS) {
        o->fields[o->nfields].name = name;
        o->fields[o->nfields++].v = v;
    }
}
static int get_field(jobj *o, const char *name, int64_t *v) {
    if (!o) return 0;
    for (int i = 0; i < o->nfields; i++)
        if (!strcmp(o->fields[i].name, name)) { *v = o->fields[i].v; return 1; }
    return 0;
}
void jni_obj_set_field_obj(jobject o, const char *n, jobject v) { set_field(as_obj(o), n, (int64_t)(uintptr_t)v); }
void jni_obj_set_field_long(jobject o, const char *n, int64_t v) { set_field(as_obj(o), n, v); }
void jni_obj_set_field_int(jobject o, const char *n, int32_t v) { set_field(as_obj(o), n, v); }

/* ------------------------------------------------------------------ method dispatch */
static int read_args(const char *sig, va_list ap, jvalue *out, int max) {
    int n = 0;
    const char *p = sig + 1;
    while (*p && *p != ')' && n < max) {
        char t = *p;
        while (*p == '[') p++;
        if (*p == 'L') { while (*p && *p != ';') p++; }
        if (t == '[' || t == 'L') out[n++].l = va_arg(ap, void *);
        else if (t == 'J') out[n++].j = va_arg(ap, int64_t);
        else if (t == 'F' || t == 'D') out[n++].d = va_arg(ap, double);
        else out[n++].i = va_arg(ap, int);
        if (*p) p++;
    }
    return n;
}
static int read_args_a(const char *sig, const jvalue *in, jvalue *out, int max) {
    int n = 0;
    const char *p = sig + 1;
    while (*p && *p != ')' && n < max) {
        char t = *p;
        while (*p == '[') p++;
        if (*p == 'L') { while (*p && *p != ';') p++; }
        out[n] = in[n];
        if (t == 'F') out[n].d = in[n].f;
        n++;
        if (*p) p++;
    }
    return n;
}
static const char *str_arg(jvalue v) {
    jobj *o = as_obj(v.l);
    return (o && o->kind == K_STRING) ? o->str : "(null)";
}

static jvalue invoke(jmember *m, jobj *self, jvalue *a, int na) {
    jvalue r;
    r.j = 0;
    (void)self; (void)na;
    const char *n = m->name;
    if (!strcmp(n, "getClassLoader")) { r.l = jni_new_object("java/lang/ClassLoader"); }
    else if (!strcmp(n, "loadClass")) { r.l = jni_find_class(str_arg(a[0])); }
    else if (!strcmp(n, "GetCurrentLanguageAsISO3Letter")) { r.l = jni_new_string("eng"); }
    else if (!strcmp(n, "getName")) { r.l = jni_new_string(self && self->cls ? self->cls : "main"); }
    else if (!strcmp(n, "shutdownApp")) { LOG("game requested shutdown"); exit(0); }
    else if (!strcmp(n, "openBrowser")) { LOG("openBrowser(%s) ignored", str_arg(a[0])); }
    else if (!strcmp(n, "startMoviePlayback")) {
        LOG("startMoviePlayback(%s, %d, %s) -> skipped", str_arg(a[0]), a[1].i, na > 2 ? str_arg(a[2]) : "");
        r.z = 0;
    }
    else if (!strncmp(n, "Flurry_", 7) || !strcmp(n, "stopMoviePlayback") ||
             !strcmp(n, "setMoviePlaybackAttributes") || !strcmp(n, "setNewSubTitleInfo") ||
             !strcmp(n, "addSubtitle")) { /* nothing */ }
    else { LOG("JNI: unhandled call %s.%s%s", m->cls, n, m->sig); }
    if (port_cfg.log_jni) LOG("JNI call %s.%s%s", m->cls, n, m->sig);
    return r;
}

static jvalue call_v(void *self, void *mid, va_list ap) {
    jmember *m = mid;
    jvalue a[16];
    int na = read_args(m->sig, ap, a, 16);
    return invoke(m, as_obj(self), a, na);
}
static jvalue call_a(void *self, void *mid, const jvalue *in) {
    jmember *m = mid;
    jvalue a[16];
    int na = in ? read_args_a(m->sig, in, a, 16) : 0;
    return invoke(m, as_obj(self), a, na);
}

/* ------------------------------------------------------------------ JNIEnv functions */
typedef void *E; /* JNIEnv* */
static jint GetVersion(E e) { (void)e; return 0x00010006; }
static void *FindClass(E e, const char *n) { (void)e; return jni_find_class(n); }
static void *GetSuperclass(E e, void *c) { (void)e; (void)c; return NULL; }
static jboolean IsAssignableFrom(E e, void *a, void *b) { (void)e; (void)a; (void)b; return 1; }
static jint Throw(E e, void *o) { (void)e; (void)o; return 0; }
static jint ThrowNew(E e, void *c, const char *m) { (void)e; (void)c; LOG("JNI ThrowNew: %s", m ? m : ""); return 0; }
static void *ExceptionOccurred(E e) { (void)e; return NULL; }
static void ExceptionNoop(E e) { (void)e; }
static void FatalError(E e, const char *m) { (void)e; LOG("JNI FatalError: %s", m); abort(); }
static jint PushLocalFrame(E e, jint c) { (void)e; (void)c; return 0; }
static void *PopLocalFrame(E e, void *r) { (void)e; return r; }
static void *NewRef(E e, void *o) { (void)e; return o; }
static void DeleteRef(E e, void *o) { (void)e; (void)o; }
static jboolean IsSameObject(E e, void *a, void *b) { (void)e; return a == b; }
static jint EnsureLocalCapacity(E e, jint c) { (void)e; (void)c; return 0; }
static void *AllocObject(E e, void *c) { (void)e; jobj *k = as_obj(c); return new_obj(K_OBJECT, k ? k->cls : NULL); }
static void *NewObject(E e, void *c, void *mid, ...) { (void)mid; return AllocObject(e, c); }
static void *NewObjectV(E e, void *c, void *mid, va_list ap) { (void)mid; (void)ap; return AllocObject(e, c); }
static void *NewObjectA(E e, void *c, void *mid, const jvalue *a) { (void)mid; (void)a; return AllocObject(e, c); }
static void *GetObjectClass(E e, void *o) { (void)e; jobj *x = as_obj(o); return jni_find_class(x ? x->cls : "java/lang/Object"); }
static jboolean IsInstanceOf(E e, void *o, void *c) { (void)e; (void)c; return o != NULL; }
static void *GetMethodID(E e, void *c, const char *n, const char *s) {
    (void)e;
    jobj *k = as_obj(c);
    if (port_cfg.log_jni) LOG("JNI GetMethodID %s.%s%s", k ? k->cls : "?", n, s);
    return intern_member(k ? k->cls : "?", n, s);
}

/* Call<Type>Method family: one generic implementation per return kind */
#define CALLS(Name, T, field)                                                                         \
    static T Call##Name##Method(E e, void *o, void *m, ...) {                                         \
        (void)e; va_list ap; va_start(ap, m); jvalue r = call_v(o, m, ap); va_end(ap); return (T)r.field; } \
    static T Call##Name##MethodV(E e, void *o, void *m, va_list ap) { (void)e; return (T)call_v(o, m, ap).field; } \
    static T Call##Name##MethodA(E e, void *o, void *m, const jvalue *a) { (void)e; return (T)call_a(o, m, a).field; } \
    static T CallNonvirtual##Name##Method(E e, void *o, void *c, void *m, ...) {                     \
        (void)e; (void)c; va_list ap; va_start(ap, m); jvalue r = call_v(o, m, ap); va_end(ap); return (T)r.field; } \
    static T CallNonvirtual##Name##MethodV(E e, void *o, void *c, void *m, va_list ap) { (void)e; (void)c; return (T)call_v(o, m, ap).field; } \
    static T CallNonvirtual##Name##MethodA(E e, void *o, void *c, void *m, const jvalue *a) { (void)e; (void)c; return (T)call_a(o, m, a).field; } \
    static T CallStatic##Name##Method(E e, void *c, void *m, ...) {                                  \
        (void)e; (void)c; va_list ap; va_start(ap, m); jvalue r = call_v(NULL, m, ap); va_end(ap); return (T)r.field; } \
    static T CallStatic##Name##MethodV(E e, void *c, void *m, va_list ap) { (void)e; (void)c; return (T)call_v(NULL, m, ap).field; } \
    static T CallStatic##Name##MethodA(E e, void *c, void *m, const jvalue *a) { (void)e; (void)c; return (T)call_a(NULL, m, a).field; }

CALLS(Object, void *, l)
CALLS(Boolean, jboolean, z)
CALLS(Byte, int8_t, b)
CALLS(Char, jchar, c)
CALLS(Short, int16_t, s)
CALLS(Int, jint, i)
CALLS(Long, jlong, j)

/* float/double returns must use the soft-float ABI on ARM */
#define CALLSF(Name, T)                                                                               \
    static SOFTFP T Call##Name##Method(E e, void *o, void *m, ...) { (void)e; (void)o; (void)m; return 0; } \
    static SOFTFP T Call##Name##MethodV(E e, void *o, void *m, va_list ap) { (void)e; (void)ap; call_v(o, m, ap); return 0; } \
    static SOFTFP T Call##Name##MethodA(E e, void *o, void *m, const jvalue *a) { (void)e; call_a(o, m, a); return 0; } \
    static SOFTFP T CallNonvirtual##Name##Method(E e, void *o, void *c, void *m, ...) { (void)e; (void)o; (void)c; (void)m; return 0; } \
    static SOFTFP T CallNonvirtual##Name##MethodV(E e, void *o, void *c, void *m, va_list ap) { (void)e; (void)c; call_v(o, m, ap); return 0; } \
    static SOFTFP T CallNonvirtual##Name##MethodA(E e, void *o, void *c, void *m, const jvalue *a) { (void)e; (void)c; call_a(o, m, a); return 0; } \
    static SOFTFP T CallStatic##Name##Method(E e, void *c, void *m, ...) { (void)e; (void)c; (void)m; return 0; } \
    static SOFTFP T CallStatic##Name##MethodV(E e, void *c, void *m, va_list ap) { (void)e; (void)c; call_v(NULL, m, ap); return 0; } \
    static SOFTFP T CallStatic##Name##MethodA(E e, void *c, void *m, const jvalue *a) { (void)e; (void)c; call_a(NULL, m, a); return 0; }
CALLSF(Float, float)
CALLSF(Double, double)

static void CallVoidMethod(E e, void *o, void *m, ...) { (void)e; va_list ap; va_start(ap, m); call_v(o, m, ap); va_end(ap); }
static void CallVoidMethodV(E e, void *o, void *m, va_list ap) { (void)e; call_v(o, m, ap); }
static void CallVoidMethodA(E e, void *o, void *m, const jvalue *a) { (void)e; call_a(o, m, a); }
static void CallNonvirtualVoidMethod(E e, void *o, void *c, void *m, ...) { (void)e; (void)c; va_list ap; va_start(ap, m); call_v(o, m, ap); va_end(ap); }
static void CallNonvirtualVoidMethodV(E e, void *o, void *c, void *m, va_list ap) { (void)e; (void)c; call_v(o, m, ap); }
static void CallNonvirtualVoidMethodA(E e, void *o, void *c, void *m, const jvalue *a) { (void)e; (void)c; call_a(o, m, a); }
static void CallStaticVoidMethod(E e, void *c, void *m, ...) { (void)e; (void)c; va_list ap; va_start(ap, m); call_v(NULL, m, ap); va_end(ap); }
static void CallStaticVoidMethodV(E e, void *c, void *m, va_list ap) { (void)e; (void)c; call_v(NULL, m, ap); }
static void CallStaticVoidMethodA(E e, void *c, void *m, const jvalue *a) { (void)e; (void)c; call_a(NULL, m, a); }

static void *GetFieldID(E e, void *c, const char *n, const char *s) {
    (void)e;
    jobj *k = as_obj(c);
    if (port_cfg.log_jni) LOG("JNI GetFieldID %s.%s %s", k ? k->cls : "?", n, s);
    return intern_member(k ? k->cls : "?", n, s);
}
static int64_t field_value(void *o, void *f) {
    jmember *m = f;
    int64_t v = 0;
    if (!get_field(as_obj(o), m->name, &v))
        LOG("JNI: read of unknown field %s.%s", m->cls, m->name);
    return v;
}
static void *GetObjectField(E e, void *o, void *f) { (void)e; return (void *)(uintptr_t)field_value(o, f); }
static jboolean GetBooleanField(E e, void *o, void *f) { (void)e; return (jboolean)field_value(o, f); }
static int8_t GetByteField(E e, void *o, void *f) { (void)e; return (int8_t)field_value(o, f); }
static jchar GetCharField(E e, void *o, void *f) { (void)e; return (jchar)field_value(o, f); }
static int16_t GetShortField(E e, void *o, void *f) { (void)e; return (int16_t)field_value(o, f); }
static jint GetIntField(E e, void *o, void *f) { (void)e; return (jint)field_value(o, f); }
static jlong GetLongField(E e, void *o, void *f) { (void)e; return field_value(o, f); }
static SOFTFP float GetFloatField(E e, void *o, void *f) { (void)e; (void)o; (void)f; return 0; }
static SOFTFP double GetDoubleField(E e, void *o, void *f) { (void)e; (void)o; (void)f; return 0; }
static void SetObjectField(E e, void *o, void *f, void *v) { (void)e; set_field(as_obj(o), ((jmember *)f)->name, (int64_t)(uintptr_t)v); }
static void SetIntField(E e, void *o, void *f, jint v) { (void)e; if (as_obj(o)) set_field(as_obj(o), ((jmember *)f)->name, v); }
static void SetLongField(E e, void *o, void *f, jlong v) { (void)e; if (as_obj(o)) set_field(as_obj(o), ((jmember *)f)->name, v); }
static void SetFieldNoop(E e, void *o, void *f, ...) { (void)e; (void)o; (void)f; }

static void *GetStaticFieldID(E e, void *c, const char *n, const char *s) { return GetFieldID(e, c, n, s); }
static int64_t GetStaticZero(E e, void *c, void *f) { (void)e; (void)c; LOG("JNI: static field %s read", ((jmember *)f)->name); return 0; }
static SOFTFP float GetStaticFloat(E e, void *c, void *f) { (void)e; (void)c; (void)f; return 0; }
static SOFTFP double GetStaticDouble(E e, void *c, void *f) { (void)e; (void)c; (void)f; return 0; }

static void *NewString(E e, const jchar *u, jint len) {
    (void)e;
    char *s = malloc(len + 1);
    for (int i = 0; i < len; i++) s[i] = u[i] < 128 ? (char)u[i] : '?';
    s[len] = 0;
    void *o = jni_new_string(s);
    free(s);
    return o;
}
static jint GetStringLength(E e, void *s) { (void)e; jobj *o = as_obj(s); return o && o->str ? (jint)strlen(o->str) : 0; }
static const jchar *GetStringChars(E e, void *s, jboolean *c) {
    (void)e;
    jobj *o = as_obj(s);
    if (c) *c = 0;
    if (!o || !o->str) return NULL;
    if (!o->str16) {
        size_t n = strlen(o->str);
        o->str16 = calloc(n + 1, sizeof(jchar));
        for (size_t i = 0; i < n; i++) o->str16[i] = (uint8_t)o->str[i];
    }
    return o->str16;
}
static void ReleaseStringChars(E e, void *s, const jchar *c) { (void)e; (void)s; (void)c; }
static void *NewStringUTF(E e, const char *s) { (void)e; return jni_new_string(s); }
static const char *GetStringUTFChars(E e, void *s, jboolean *c) { (void)e; if (c) *c = 0; jobj *o = as_obj(s); return o ? o->str : ""; }
static void ReleaseStringUTFChars(E e, void *s, const char *c) { (void)e; (void)s; (void)c; }
static void GetStringUTFRegion(E e, void *s, jint start, jint len, char *buf) {
    (void)e;
    jobj *o = as_obj(s);
    if (o && o->str) { memcpy(buf, o->str + start, len); buf[len] = 0; }
}

static jint GetArrayLength(E e, void *a) { (void)e; jobj *o = as_obj(a); return o ? o->n : 0; }
static void *NewObjectArray(E e, jint n, void *c, void *init) {
    (void)e;
    jobj *k = as_obj(c);
    jobj *a = jni_new_object_array(k ? k->cls : "java/lang/Object", n);
    for (int i = 0; i < n; i++) ((void **)a->data)[i] = init;
    return a;
}
static void *GetObjectArrayElement(E e, void *a, jint i) {
    (void)e;
    jobj *o = as_obj(a);
    return (o && o->kind == K_OBJARRAY && i >= 0 && i < o->n) ? ((void **)o->data)[i] : NULL;
}
static void SetObjectArrayElement(E e, void *a, jint i, void *v) { (void)e; jni_set_array_element(a, i, v); }
static void *new_prim(int n, int sz) {
    jobj *o = new_obj(K_PRIMARRAY, "[");
    o->n = n;
    o->elsize = sz;
    o->data = calloc(n ? n : 1, sz);
    return o;
}
static void *NewBooleanArray(E e, jint n) { (void)e; return new_prim(n, 1); }
static void *NewShortArray(E e, jint n) { (void)e; return new_prim(n, 2); }
static void *NewIntArray(E e, jint n) { (void)e; return new_prim(n, 4); }
static void *NewLongArray(E e, jint n) { (void)e; return new_prim(n, 8); }
static void *GetArrayElements(E e, void *a, jboolean *c) { (void)e; if (c) *c = 0; jobj *o = as_obj(a); return o ? o->data : NULL; }
static void ReleaseArrayElements(E e, void *a, void *p, jint mode) { (void)e; (void)a; (void)p; (void)mode; }
static void GetArrayRegion(E e, void *a, jint s, jint l, void *buf) {
    (void)e;
    jobj *o = as_obj(a);
    if (o) memcpy(buf, (char *)o->data + s * o->elsize, l * o->elsize);
}
static void SetArrayRegion(E e, void *a, jint s, jint l, const void *buf) {
    (void)e;
    jobj *o = as_obj(a);
    if (o) memcpy((char *)o->data + s * o->elsize, buf, l * o->elsize);
}
static jint RegisterNatives(E e, void *c, const void *m, jint n) { (void)e; (void)c; (void)m; LOG("JNI RegisterNatives(%d) ignored", n); return 0; }
static jint Monitor(E e, void *o) { (void)e; (void)o; return 0; }
static jint GetJavaVM(E e, void **vm) { (void)e; *vm = jni_vm(); return 0; }
static void *GetCritical(E e, void *a, jboolean *c) { return GetArrayElements(e, a, c); }
static jboolean ExceptionCheck(E e) { (void)e; return 0; }
static void *NewDirectByteBuffer(E e, void *addr, jlong cap) { (void)e; jobj *o = new_obj(K_OBJECT, "java/nio/ByteBuffer"); o->data = addr; o->n = (int)cap; return o; }
static void *GetDirectBufferAddress(E e, void *b) { (void)e; jobj *o = as_obj(b); return o ? o->data : NULL; }
static jlong GetDirectBufferCapacity(E e, void *b) { (void)e; jobj *o = as_obj(b); return o ? o->n : 0; }
static jint GetObjectRefType(E e, void *o) { (void)e; (void)o; return 1; }

/* ------------------------------------------------------------------ tables */
static void *env_table[233];
static void **env_ptr = env_table;
static int stub_index[233];

#define UNIMPL(i) static int unimpl_##i(void) { LOG("JNI: unimplemented function #%d", i); return 0; }

static int generic_unimpl(void) { LOG("JNI: unimplemented JNIEnv function called"); return 0; }

static void *invoke_table[8];
static void **vm_ptr = invoke_table;
static jint DestroyJavaVM(void *vm) { (void)vm; return 0; }
static jint AttachCurrentThread(void *vm, void **env, void *args) { (void)vm; (void)args; *env = jni_env(); return 0; }
static jint DetachCurrentThread(void *vm) { (void)vm; return 0; }
static jint GetEnv(void *vm, void **env, jint v) { (void)vm; (void)v; *env = jni_env(); return 0; }

void *jni_env(void) { return &env_ptr; }
void *jni_vm(void) { return &vm_ptr; }

__attribute__((constructor)) static void jni_init(void) {
    for (int i = 0; i < 233; i++) { env_table[i] = (void *)generic_unimpl; stub_index[i] = i; }
    void **t = env_table;
    t[4] = GetVersion; t[6] = FindClass; t[10] = GetSuperclass; t[11] = IsAssignableFrom;
    t[13] = Throw; t[14] = ThrowNew; t[15] = ExceptionOccurred; t[16] = ExceptionNoop; t[17] = ExceptionNoop;
    t[18] = FatalError; t[19] = PushLocalFrame; t[20] = PopLocalFrame; t[21] = NewRef; t[22] = DeleteRef;
    t[23] = DeleteRef; t[24] = IsSameObject; t[25] = NewRef; t[26] = EnsureLocalCapacity;
    t[27] = AllocObject; t[28] = NewObject; t[29] = NewObjectV; t[30] = NewObjectA;
    t[31] = GetObjectClass; t[32] = IsInstanceOf; t[33] = GetMethodID;
#define SET3(i, N) t[i] = Call##N##Method; t[i + 1] = Call##N##MethodV; t[i + 2] = Call##N##MethodA;
#define SETNV3(i, N) t[i] = CallNonvirtual##N##Method; t[i + 1] = CallNonvirtual##N##MethodV; t[i + 2] = CallNonvirtual##N##MethodA;
#define SETS3(i, N) t[i] = CallStatic##N##Method; t[i + 1] = CallStatic##N##MethodV; t[i + 2] = CallStatic##N##MethodA;
    SET3(34, Object) SET3(37, Boolean) SET3(40, Byte) SET3(43, Char) SET3(46, Short) SET3(49, Int)
    SET3(52, Long) SET3(55, Float) SET3(58, Double) SET3(61, Void)
    SETNV3(64, Object) SETNV3(67, Boolean) SETNV3(70, Byte) SETNV3(73, Char) SETNV3(76, Short) SETNV3(79, Int)
    SETNV3(82, Long) SETNV3(85, Float) SETNV3(88, Double) SETNV3(91, Void)
    t[94] = GetFieldID; t[95] = GetObjectField; t[96] = GetBooleanField; t[97] = GetByteField;
    t[98] = GetCharField; t[99] = GetShortField; t[100] = GetIntField; t[101] = GetLongField;
    t[102] = GetFloatField; t[103] = GetDoubleField; t[104] = SetObjectField;
    for (int i = 105; i <= 112; i++) t[i] = SetFieldNoop;
    t[108] = SetIntField; t[109] = SetLongField;
    t[113] = GetMethodID; /* GetStaticMethodID has the same shape */
    SETS3(114, Object) SETS3(117, Boolean) SETS3(120, Byte) SETS3(123, Char) SETS3(126, Short) SETS3(129, Int)
    SETS3(132, Long) SETS3(135, Float) SETS3(138, Double) SETS3(141, Void)
    t[144] = GetStaticFieldID;
    for (int i = 145; i <= 153; i++) t[i] = GetStaticZero;
    t[152] = GetStaticFloat; t[153] = GetStaticDouble;
    for (int i = 154; i <= 162; i++) t[i] = SetFieldNoop;
    t[163] = NewString; t[164] = GetStringLength; t[165] = GetStringChars; t[166] = ReleaseStringChars;
    t[167] = NewStringUTF; t[168] = GetStringLength; t[169] = GetStringUTFChars; t[170] = ReleaseStringUTFChars;
    t[171] = GetArrayLength; t[172] = NewObjectArray; t[173] = GetObjectArrayElement; t[174] = SetObjectArrayElement;
    t[175] = NewBooleanArray; t[176] = NewBooleanArray; t[177] = NewShortArray; t[178] = NewShortArray;
    t[179] = NewIntArray; t[180] = NewLongArray; t[181] = NewIntArray; t[182] = NewLongArray;
    for (int i = 183; i <= 190; i++) t[i] = GetArrayElements;
    for (int i = 191; i <= 198; i++) t[i] = ReleaseArrayElements;
    for (int i = 199; i <= 206; i++) t[i] = GetArrayRegion;
    for (int i = 207; i <= 214; i++) t[i] = SetArrayRegion;
    t[215] = RegisterNatives; t[216] = Monitor; t[217] = Monitor; t[218] = Monitor; t[219] = GetJavaVM;
    t[221] = GetStringUTFRegion; t[222] = GetCritical; t[223] = ReleaseArrayElements;
    t[224] = GetStringChars; t[225] = ReleaseStringChars; t[226] = NewRef; t[227] = DeleteRef;
    t[228] = ExceptionCheck; t[229] = NewDirectByteBuffer; t[230] = GetDirectBufferAddress;
    t[231] = GetDirectBufferCapacity; t[232] = GetObjectRefType;
    env_table[0] = env_table[1] = env_table[2] = env_table[3] = NULL;
    invoke_table[3] = DestroyJavaVM; invoke_table[4] = AttachCurrentThread; invoke_table[5] = DetachCurrentThread;
    invoke_table[6] = GetEnv; invoke_table[7] = AttachCurrentThread;
}
