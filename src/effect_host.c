/*
 * What the decompiled effect modules need from the host (port/docs/effects.md, "Layout").
 *
 * The effect structs keep the console layout on the host: every pointer member is 32 bits wide
 * (port/include/port_effect_prelude.h for textures, FX_P32 in include/effect/lib/fxlib.h for the rest). Two things
 * follow.
 *
 *   - Textures are handles. A module keeps `GameTexBuf*` values it got from asset_get_image / fx_tex_slot_get and gives them
 *     back to prim_set_tex_keep_mode / prim_set_tex / efb_tex_capture; it never looks inside. The value it holds is a number from the
 *     table below (port_fx_tex_handle), the prelude's wrappers translate it back (port_fx_tex_real). The table maps
 *     a handle to the game's pointer for the whole run: a pointer that comes back (the same asset, the same render
 *     texture) gets its old handle.
 *   - The few pointers that point into the module's own work area (`w->beam.table = w->noise`) are real addresses, so
 *     the work areas (4 x 0x8000 bytes, the console's arena + 0x148000 + slot * 0x8000) are in the low 4 GB. One block
 *     is reserved at a fixed low address at the first use, with the self test's private work area after the slots.
 *     When the system will not give one (VirtualAlloc on Windows, mmap elsewhere), the C modules are not used
 *     (port_effect_low_memory_ok() is 0 and the loader falls back to the stub).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#include "effect_modules.h"

#define POOL_BYTES 0x40000u

static unsigned char* pool;
static int pool_tried;

static unsigned char* alloc_low(size_t size)
{
#ifdef _WIN32
    uintptr_t base;

    for (base = 0x10000000u; base < 0x70000000u; base += 0x01000000u) {
        void* p = VirtualAlloc((void*)base, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);

        if (p != NULL) {
            if ((uintptr_t)p + size <= 0xFFFFFFFFu) {
                return (unsigned char*)p;
            }
            VirtualFree(p, 0, MEM_RELEASE);
        }
    }
#else
    /* The same search with mmap. MAP_FIXED_NOREPLACE (Linux 4.17) fails instead of replacing a mapping that is already there;
     * without it the address is only a hint, so the result is checked either way. */
    uintptr_t base;
#ifdef MAP_FIXED_NOREPLACE
    const int fixed = MAP_FIXED_NOREPLACE;
#else
    const int fixed = 0;
#endif

    for (base = 0x10000000u; base < 0x70000000u; base += 0x01000000u) {
        void* p = mmap((void*)base, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | fixed, -1, 0);

        if (p != MAP_FAILED) {
            if ((uintptr_t)p + size <= 0xFFFFFFFFu) {
                return (unsigned char*)p;
            }
            munmap(p, size);
        }
    }
#endif
    return NULL;
}

static void pool_init(void)
{
    if (pool_tried) {
        return;
    }
    pool_tried = 1;
    pool = alloc_low(POOL_BYTES);
    if (pool == NULL) {
        fprintf(stderr, "[effects] no memory below 4 GB: the decompiled effect modules are not used\n");
        return;
    }
    memset(pool, 0, POOL_BYTES);
}

int port_effect_low_memory_ok(void)
{
    pool_init();
    return pool != NULL;
}

void* port_effect_work_area(int slot)
{
    pool_init();
    if (pool == NULL || slot < 0 || slot >= 4) {
        return NULL;
    }
    return pool + (unsigned)slot * EFFECT_WORK_BYTES;
}

void* port_effect_test_area(void)
{
    pool_init();
    return pool != NULL ? pool + 4u * EFFECT_WORK_BYTES : NULL;
}

/* ---- texture handles ---------------------------------------------------------------------------------------------- */

/*
 * Handle n (1 based) is TEX_BASE + (n - 1) * TEX_STEP: a number that looks like a small address and is not mapped, so
 * a module that looked inside one would fault at once. 0 is NULL.
 */
#define TEX_BASE 0x00100000u
#define TEX_STEP 16u
#define TEX_MAX 8192u

static const void* tex_real[TEX_MAX];
static unsigned tex_count;
static unsigned tex_bad;

unsigned port_fx_tex_bad_count(void)
{
    return tex_bad;
}

unsigned port_fx_tex_handle(const void* real)
{
    unsigned i;

    if (real == NULL) {
        return 0;
    }
    for (i = 0; i < tex_count; i++) {
        if (tex_real[i] == real) {
            return TEX_BASE + i * TEX_STEP;
        }
    }
    if (tex_count >= TEX_MAX) {
        static int warned;

        if (!warned) {
            warned = 1;
            fprintf(stderr, "[effects] more than %u distinct textures requested by effects: the rest are refused\n", TEX_MAX);
        }
        return 0;
    }
    tex_real[tex_count] = real;
    return TEX_BASE + tex_count++ * TEX_STEP;
}

void* port_fx_tex_real(unsigned handle)
{
    if (handle == 0) {
        return NULL;
    }
    if (handle < TEX_BASE || ((handle - TEX_BASE) % TEX_STEP) != 0 || (handle - TEX_BASE) / TEX_STEP >= tex_count) {
        tex_bad++;
        if (tex_bad <= 8) {
            fprintf(stderr, "[effects] a texture handle %08X that was never issued reached the game: treated as NULL\n", handle);
        }
        return NULL;
    }
    return (void*)tex_real[(handle - TEX_BASE) / TEX_STEP];
}
