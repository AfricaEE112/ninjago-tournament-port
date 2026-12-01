#pragma once
#include <stdint.h>
#include <stddef.h>

#ifdef __arm__
/* Android armeabi-v7a code uses the soft-float calling convention.
 * Any function the game calls (or that we call in the game) with float/double
 * arguments or return values must be marked SOFTFP. */
#define SOFTFP __attribute__((pcs("aapcs")))
#else
#define SOFTFP
#endif

typedef struct {
    const char *name;
    void *addr;
} so_import;

typedef struct so_module {
    uint8_t *base;
    size_t size;
    void *dynsym;
    const char *dynstr;
    uint32_t nsyms;
    uint32_t *hash;
    void *phdr;
    int phnum;
    void *exidx;
    size_t exidx_count;
    void (**init_array)(void);
    size_t init_count;
    void (*init)(void);
} so_module;

/* Load and relocate. Imports are resolved via the given table (sorted not required).
 * Returns 0 on success. Unresolved imports are listed on stderr. */
int so_load(so_module *mod, const char *path, const so_import *imports, size_t nimports);
void so_run_init(so_module *mod);
void *so_symbol(so_module *mod, const char *name);
/* Replace the start of a game function with a jump to our own implementation. */
int so_hook(so_module *mod, const char *name, void *replacement);
