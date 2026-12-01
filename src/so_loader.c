/* Minimal ELF32 shared object loader for Android NDK libraries (ARM and x86).
 * Loads the library into one RWX mapping, applies relocations and resolves
 * imports from a table supplied by the caller. */
#define _GNU_SOURCE
#include "so_loader.h"
#include <elf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#ifndef PT_ARM_EXIDX
#define PT_ARM_EXIDX 0x70000001
#endif

static void unresolved_import(void) {
    fprintf(stderr, "[so] FATAL: game called an unresolved import\n");
    abort();
}

static void *find_import(const so_import *imports, size_t n, const char *name) {
    for (size_t i = 0; i < n; i++)
        if (strcmp(imports[i].name, name) == 0) return imports[i].addr;
    return NULL;
}

int so_load(so_module *mod, const char *path, const so_import *imports, size_t nimports) {
    memset(mod, 0, sizeof(*mod));
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return -1; }
    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *file = malloc(fsize);
    if (fread(file, 1, fsize, f) != (size_t)fsize) { fclose(f); free(file); return -1; }
    fclose(f);

    Elf32_Ehdr *eh = (Elf32_Ehdr *)file;
    if (memcmp(eh->e_ident, ELFMAG, SELFMAG) != 0 || eh->e_ident[EI_CLASS] != ELFCLASS32) {
        fprintf(stderr, "[so] %s: not an ELF32 file\n", path);
        free(file);
        return -1;
    }
#ifdef __arm__
    if (eh->e_machine != EM_ARM) { fprintf(stderr, "[so] wrong arch (need ARM .so)\n"); free(file); return -1; }
#else
    if (eh->e_machine != EM_386) { fprintf(stderr, "[so] wrong arch (need x86 .so)\n"); free(file); return -1; }
#endif

    Elf32_Phdr *ph = (Elf32_Phdr *)(file + eh->e_phoff);
    uint32_t max_addr = 0;
    for (int i = 0; i < eh->e_phnum; i++)
        if (ph[i].p_type == PT_LOAD && ph[i].p_vaddr + ph[i].p_memsz > max_addr)
            max_addr = ph[i].p_vaddr + ph[i].p_memsz;
    size_t size = (max_addr + 0xfff) & ~0xfffu;

    uint8_t *base = mmap(NULL, size, PROT_READ | PROT_WRITE | PROT_EXEC,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (base == MAP_FAILED) { perror("[so] mmap"); free(file); return -1; }
    mod->base = base;
    mod->size = size;

    mod->phdr = base + eh->e_phoff; /* first PT_LOAD maps file offset 0 */
    mod->phnum = eh->e_phnum;
    Elf32_Dyn *dyn = NULL;
    for (int i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type == PT_LOAD)
            memcpy(base + ph[i].p_vaddr, file + ph[i].p_offset, ph[i].p_filesz);
        else if (ph[i].p_type == PT_DYNAMIC)
            dyn = (Elf32_Dyn *)(base + ph[i].p_vaddr);
        else if (ph[i].p_type == PT_ARM_EXIDX) {
            mod->exidx = base + ph[i].p_vaddr;
            mod->exidx_count = ph[i].p_memsz / 8;
        }
    }
    free(file);
    if (!dyn) { fprintf(stderr, "[so] no dynamic section\n"); return -1; }

    Elf32_Rel *rel = NULL, *jmprel = NULL;
    size_t relsz = 0, jmprelsz = 0;
    for (Elf32_Dyn *d = dyn; d->d_tag != DT_NULL; d++) {
        switch (d->d_tag) {
        case DT_SYMTAB: mod->dynsym = base + d->d_un.d_ptr; break;
        case DT_STRTAB: mod->dynstr = (const char *)base + d->d_un.d_ptr; break;
        case DT_HASH: mod->hash = (uint32_t *)(base + d->d_un.d_ptr); break;
        case DT_REL: rel = (Elf32_Rel *)(base + d->d_un.d_ptr); break;
        case DT_RELSZ: relsz = d->d_un.d_val; break;
        case DT_JMPREL: jmprel = (Elf32_Rel *)(base + d->d_un.d_ptr); break;
        case DT_PLTRELSZ: jmprelsz = d->d_un.d_val; break;
        case DT_INIT: mod->init = (void (*)(void))(base + d->d_un.d_ptr); break;
        case DT_INIT_ARRAY: mod->init_array = (void (**)(void))(base + d->d_un.d_ptr); break;
        case DT_INIT_ARRAYSZ: mod->init_count = d->d_un.d_val / sizeof(void *); break;
        case DT_RELA: fprintf(stderr, "[so] RELA relocations are not supported\n"); return -1;
        }
    }
    if (mod->hash) mod->nsyms = mod->hash[1];

    Elf32_Sym *syms = mod->dynsym;
    int missing = 0;
    for (int pass = 0; pass < 2; pass++) {
        Elf32_Rel *r = pass ? jmprel : rel;
        size_t n = (pass ? jmprelsz : relsz) / sizeof(Elf32_Rel);
        for (size_t i = 0; r && i < n; i++) {
            uint32_t *where = (uint32_t *)(base + r[i].r_offset);
            uint32_t type = ELF32_R_TYPE(r[i].r_info);
            uint32_t symidx = ELF32_R_SYM(r[i].r_info);
            uint32_t S = 0;
            if (symidx) {
                Elf32_Sym *s = &syms[symidx];
                const char *name = mod->dynstr + s->st_name;
                void *imp = find_import(imports, nimports, name);
                if (imp) {
                    S = (uint32_t)(uintptr_t)imp;          /* our implementation wins */
                } else if (s->st_shndx != SHN_UNDEF) {
                    S = (uint32_t)(uintptr_t)base + s->st_value;
                } else {
                    if (ELF32_ST_BIND(s->st_info) != STB_WEAK) {
                        fprintf(stderr, "[so] unresolved import: %s\n", name);
                        missing++;
                    }
                    S = (uint32_t)(uintptr_t)unresolved_import;
                }
            }
            switch (type) {
#ifdef __arm__
            case R_ARM_ABS32: *where += S; break;
            case R_ARM_GLOB_DAT:
            case R_ARM_JUMP_SLOT: *where = S; break;
            case R_ARM_RELATIVE: *where += (uint32_t)(uintptr_t)base; break;
#else
            case R_386_32: *where += S; break;
            case R_386_PC32: *where += S - (uint32_t)(uintptr_t)where; break;
            case R_386_GLOB_DAT:
            case R_386_JMP_SLOT: *where = S; break;
            case R_386_RELATIVE: *where += (uint32_t)(uintptr_t)base; break;
#endif
            case 0: break;
            default:
                fprintf(stderr, "[so] unsupported relocation type %u\n", type);
                return -1;
            }
        }
    }
    if (missing) fprintf(stderr, "[so] %d unresolved imports (will abort if called)\n", missing);
    __builtin___clear_cache((char *)base, (char *)base + size);
    return 0;
}

void so_run_init(so_module *mod) {
    if (mod->init) mod->init();
    for (size_t i = 0; i < mod->init_count; i++) {
        void (*fn)(void) = mod->init_array[i];
        if (fn && fn != (void *)-1) fn();
    }
}

void *so_symbol(so_module *mod, const char *name) {
    Elf32_Sym *syms = mod->dynsym;
    for (uint32_t i = 0; i < mod->nsyms; i++) {
        if (syms[i].st_shndx != SHN_UNDEF && strcmp(mod->dynstr + syms[i].st_name, name) == 0)
            return mod->base + syms[i].st_value;
    }
    return NULL;
}

int so_hook(so_module *mod, const char *name, void *replacement) {
    uintptr_t addr = (uintptr_t)so_symbol(mod, name);
    if (!addr) { fprintf(stderr, "[so] hook: %s not found\n", name); return -1; }
#ifdef __arm__
    if (addr & 1) { /* Thumb */
        uint16_t *p = (uint16_t *)(addr & ~1u);
        if ((uintptr_t)p & 2) *p++ = 0xbf00;       /* nop to align */
        p[0] = 0xf8df; p[1] = 0xf000;               /* ldr.w pc, [pc, #0] */
        *(uint32_t *)(p + 2) = (uint32_t)(uintptr_t)replacement;
        __builtin___clear_cache((char *)(addr & ~1u), (char *)(p + 4));
    } else {
        uint32_t *p = (uint32_t *)addr;
        p[0] = 0xe51ff004;                          /* ldr pc, [pc, #-4] */
        p[1] = (uint32_t)(uintptr_t)replacement;
        __builtin___clear_cache((char *)p, (char *)(p + 2));
    }
#else
    uint8_t *p = (uint8_t *)addr;
    p[0] = 0xe9;
    *(int32_t *)(p + 1) = (int32_t)((uintptr_t)replacement - (addr + 5));
#endif
    (void)mod;
    return 0;
}
