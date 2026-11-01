/*
 * Host version of the texture asset registry (src/game/asset_path.c): TPL files are converted to host layout
 * when they arrive.
 *
 * The game relocates a freshly read TPL in place (tpl_unpack): three small structs (TplPalette,
 * TplDescriptor, TplImage/TplClut) with 32-bit offsets that become 32-bit pointers. On the host the structs are
 * wider and the file's fields are big-endian, so that relocation cannot run (it fails on the magic, and on a
 * little-endian machine it would have no room for the pointers). Per the user's decisions of 2026-10-07 the structs
 * are rebuilt in host layout at load from the type descriptors (src/tpl_convert.c over dat_convert.c), typed
 * fields are swapped once, and texel and palette bytes stay big-endian where they are, for Aurora.
 *
 * The decomp file is compiled as part of this unit (included below, not copied; the same idea as dvd_host.c),
 * with two calls that leave it redirected, so asset_path.c itself is not edited:
 *
 *   - dvd_request_queue (queue a file read): the two completion callbacks that relocate a TPL, asset_on_loaded (one TPL
 *     asset, kind 0..6) and asset_on_picture_archive_loaded (the PICTURE.MRG archive), are replaced by host versions below. They do
 *     what the originals do, with tpl_unpack replaced by the conversion. The originals stay linked and are never
 *     called. Keep the two host callbacks in step with them if the decomp versions change.
 *   - asset_register (register a TPL that is already in memory): text.c registers the font table, a complete TPL image
 *     in the DOL's .rodata whose pointers are absolute GameCube addresses (the 0x10084-byte run 0x80148EBC..0x80158F40, read
 *     from the disc image's main.dol at start: port_doldata_font). In this unit the decomp function is
 *     renamed asset_register_decomp (its own call, in the PICTURE callback, goes there), and the exported
 *     asset_register that text.c reaches converts that table first.
 *
 * Where the converted structs live:
 *   - a TPL asset read by asset_load/asset_load_file (the loader allocated the buffer, the entry owns it): one game_alloc
 *     block holding the structs and a copy of the file (the texels are copied once, at load); the entry's palette
 *     pointer is the block, so the game's own free (asset_free) releases everything, and the loader's buffer is
 *     freed here. An unconverted buffer is never visible to the game.
 *   - a TPL in a buffer somebody else owns (the 178 members of PICTURE.MRG sit at a fixed stride in the caller's
 *     buffer and cannot move; the host structs do not fit between a member's header and its data): the structs go
 *     into a malloc'd block that is freed once no asset entry points into it any more (checked on the next such
 *     conversion).
 *   - the font: a malloc'd block that lives for the whole run; its texels stay in a malloc'd copy of the disc's font bytes.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/os.h>
#include <game/asset_path.h>
#include <game/dvd_file.h>
#include <game/sys_init.h>

#include "port_debug.h"
#include "port_dol_data.h"
#include "port_mods.h"
#include "port_monsters.h"
#include "tpl_convert.h"

#include <game/card.h>
#include <game/card_data.h>

/* The font table (text.c, extern u8 font_image[], registered with asset_register(8, 0, 0, font_image)). On the console it is the TPL
 * in main.dol's .rodata; the PC program has no copy: font_image is only the token text.c passes, and asset_register below swaps in the
 * disc's font (port_doldata_font, read from the disc image's main.dol at start), converted to host layout. */
u8 font_image[4];
#define PORT_FONT_ADDR 0x80148EBCu
#define PORT_FONT_SIZE 0x10084u
static uint8_t* g_font_bytes; /* the disc's font bytes the converted table points into (a copy: the disc's tables may be reloaded) */

DvdRequest* port_asset_queue(s32 id, s32 priority, const char* path, void* dest, s32 size, s32 offset,
                             DvdRequestCallback callback, void* user);
int asset_register_decomp(u8 kind, AssetSub sub, char* name, TplPalette* table);
s32 asset_load_decomp(u8 kind, AssetSub sub, int id);
TplDescriptor* asset_get_image_decomp(u8 kind, AssetSub sub, int index);

/* The game's loader, unchanged (src/game/asset_path.c), with two calls redirected and asset_load and asset_get_image wrapped (the minimaps
 * of new stages and the pictures of new monsters, below). */
#define dvd_request_queue port_asset_queue
#define asset_register asset_register_decomp
#define asset_load asset_load_decomp
#define asset_get_image asset_get_image_decomp
#include "game/asset_path.c" /* the decomp's, through its src/ on the include path */
#undef dvd_request_queue
#undef asset_register
#undef asset_load
#undef asset_get_image

static int tpl_trace_enabled(void)
{
    return port_debug(PORT_DBG_TRACE_DVD); /* PORT_TRACE_DVD, switchable in the menu (port_debug.h) */
}

/* ---- structs in a block of their own, for TPLs in buffers that the entry does not own -------------------------- */

typedef struct TplAside {
    struct TplAside* next;
    uint8_t* mem; /* 16-byte aligned, inside this allocation */
    size_t size;
} TplAside;

static TplAside* aside_list;

static int aside_in_use(const TplAside* a)
{
    const AssetEntry* e;

    for (e = asset_state.head; e != NULL; e = e->next) {
        const uint8_t* p = (const uint8_t*)e->palette;

        if (p >= a->mem && p < a->mem + a->size) {
            return 1;
        }
    }
    return 0;
}

/* Allocates `size` bytes for converted structs (after freeing the blocks no entry refers to any more). */
static TplAside* aside_alloc(size_t size)
{
    TplAside** pp = &aside_list;
    TplAside* a;

    while (*pp != NULL) {
        if (aside_in_use(*pp)) {
            pp = &(*pp)->next;
        } else {
            TplAside* dead = *pp;

            *pp = dead->next;
            free(dead);
        }
    }
    a = (TplAside*)malloc(sizeof(TplAside) + size + 16);
    if (a == NULL) {
        return NULL;
    }
    a->mem = (uint8_t*)(((uintptr_t)(a + 1) + 15u) & ~(uintptr_t)15u);
    a->size = size;
    a->next = aside_list;
    aside_list = a;
    return a;
}

/* ---- the conversion hooks ---------------------------------------------------------------------------------------- */

/* A loader-allocated buffer -> one game_alloc block (structs + copy of the file); frees `raw` on success. */
static TplPalette* tpl_adopt(uint8_t* raw, size_t size)
{
    size_t need = port_tpl_struct_bytes(raw, size, 0);
    size_t head = (need + 31u) & ~(size_t)31u;
    uint8_t* block;
    TplPalette* tpl;

    if (need == 0) {
        printf("[tpl] a loaded TPL has a bad header (%zu bytes)\n", size);
        return NULL;
    }
    block = (uint8_t*)game_alloc((s32)(head + size));
    if (block == NULL) {
        printf("[tpl] out of game memory for a TPL of %zu bytes\n", size);
        return NULL;
    }
    memcpy(block + head, raw, size);
    tpl = port_tpl_convert(block + head, size, 0, block, head);
    if (tpl == NULL) {
        game_free(block);
        return NULL;
    }
    game_free(raw);
    return tpl;
}

/* Host version of asset_on_loaded: the DvdRequestCallback of a TPL read by asset_load_file. */
static void port_tpl_loaded(DvdRequest* req, int ok)
{
    AssetEntry* entry = (AssetEntry*)req->user;

    if (ok != 0) {
        TplPalette* tpl = NULL;

        if (entry->owns_buffer) {
            tpl = tpl_adopt((uint8_t*)req->dest, (size_t)req->size);
        } else {
            size_t need = port_tpl_struct_bytes((const uint8_t*)req->dest, (size_t)req->size, 0);
            TplAside* a = need != 0 ? aside_alloc(need) : NULL;

            if (a != NULL) {
                tpl = port_tpl_convert((uint8_t*)req->dest, (size_t)req->size, 0, a->mem, need);
            }
        }
        if (tpl != NULL) {
            entry->palette = tpl;
            if (tpl_trace_enabled()) {
                printf("[tpl] kind %d sub %d: %u image(s), %d bytes, converted\n", entry->kind, entry->sub,
                       (unsigned)tpl->count, (int)req->size);
            }
        } else {
            /* as the original on a bad file: the entry points at the raw buffer so that asset_free frees it */
            entry->palette = (TplPalette*)req->dest;
            ok = 0;
        }
    } else {
        entry->palette = NULL;
    }
    if (ok == 0) {
        asset_free(entry);
    }
}

/*
 * Host version of asset_on_picture_archive_loaded: the DvdRequestCallback of the PICTURE.MRG archive (188 members of 0x1240 bytes). It
 * registers the original's subs (0..0xB0 from members 0..0xB0, the blank 0xB1 from member 0xBB). The pictures of new monsters (mods stage 3)
 * are registered when the game first asks for them (asset_get_image below; docs/monster-limit.md 5.1).
 */
static void port_picture_loaded(DvdRequest* req, int ok)
{
    u8 kind = (u8)(uintptr_t)req->user;
    int i;

    if (ok != 0) {
        switch (kind) {
        case 0: {
            uint8_t* members[0xB2];
            u8 subs[0xB2];
            int n = 0;
            size_t total = 0;
            size_t used = 0;
            TplAside* a;

            for (i = 0; i < 0xB1; i++) {
                subs[n] = (u8)i;
                members[n++] = (uint8_t*)req->dest + i * 0x1240;
            }
            subs[n] = 0xB1;
            members[n++] = (uint8_t*)req->dest + 0xD54C0;
            for (i = 0; i < n; i++) {
                total += port_tpl_struct_bytes(members[i], 0x1240, 0);
            }
            a = total != 0 ? aside_alloc(total) : NULL;
            if (a == NULL) {
                break;
            }
            for (i = 0; i < n; i++) {
                size_t need = port_tpl_struct_bytes(members[i], 0x1240, 0);
                TplPalette* tpl;

                if (need == 0) {
                    continue; /* the original skips a member whose magic is wrong */
                }
                tpl = port_tpl_convert(members[i], 0x1240, 0, a->mem + used, need);
                used += need;
                if (tpl != NULL) {
                    asset_register(1, subs[i], NULL, tpl);
                }
            }
            break;
        }
        }
    }
}

DvdRequest* port_asset_queue(s32 id, s32 priority, const char* path, void* dest, s32 size, s32 offset,
                             DvdRequestCallback callback, void* user)
{
    if (callback == asset_on_loaded) {
        callback = port_tpl_loaded;
    } else if (callback == asset_on_picture_archive_loaded) {
        callback = port_picture_loaded;
    }
    return dvd_request_queue(id, priority, path, dest, size, offset, callback, user);
}

/* The font table of text.c: converted once, on first registration. */
static TplPalette* port_font_table(void)
{
    static TplPalette* font;

    if (font == NULL) {
        uint8_t* src;
        size_t need;
        void* arena;

        port_doldata_init();
        src = port_doldata_font(); /* the disc's font (checked to convert) */
        if (src == NULL) {
            OSPanic(__FILE__, __LINE__, "the font of the disc's main.dol was not read");
        }
        /* converted in a copy that lives as long as the process: the disc's tables are freed when they are read again (self test) */
        g_font_bytes = (uint8_t*)malloc(PORT_FONT_SIZE);
        if (g_font_bytes == NULL) {
            OSPanic(__FILE__, __LINE__, "out of memory for the font");
        }
        memcpy(g_font_bytes, src, PORT_FONT_SIZE);
        src = g_font_bytes;
        need = port_tpl_struct_bytes(src, PORT_FONT_SIZE, PORT_FONT_ADDR);
        arena = need != 0 ? malloc(need) : NULL; /* never freed: the font lives as long as the process */
        if (arena != NULL) {
            font = port_tpl_convert(src, PORT_FONT_SIZE, PORT_FONT_ADDR, arena, need);
        }
        if (font == NULL) {
            OSPanic(__FILE__, __LINE__, "the font table in the DOL data (font_image) did not convert to a TPL");
        }
    }
    return font;
}

/* The bytes the font's images point into (NULL before the font was registered): for the self test. */
const uint8_t* port_font_bytes(void)
{
    return g_font_bytes;
}

/*
 * The minimap of a stage is record `stage` of Texture/MINIMAP.MRG (asset kind 2). The game's asset_load takes only the 23 retail records (ids
 * below 0x17); for a stage of 23 or more whose record a mod gives (an appended record, a new stage's minimap: docs/new-maps.md) the
 * same read is queued here, through the game's own asset_load_file and with the offset and size the game uses for the others. Without such
 * a record the call goes to the game's function as before (it loads nothing for those ids).
 */
s32 asset_load(u8 kind, AssetSub sub, int id)
{
    char path[48];

    if (kind == 2 && id >= 0x17 && id < 0x20 && asset_load_mode.mode != 0 && port_mods_live_record_mod(asset_archive_names[2], (uint32_t)id) != NULL) {
        return asset_load_file(kind, sub, (char*)asset_archive_names[2], NULL, 0x1240, (u32)id * 0x1240);
    }
    /* a new monster's own picture (mods stage 3): its own file, read whole, the way the game reads a record (docs/monster-limit.md 5.1) */
    if (kind == 1 && asset_load_mode.mode != 0 && port_monsters_picture_own(sub) && port_monsters_file_path(sub, 1, path, sizeof(path))) {
        return asset_load_file(kind, sub, path, NULL, -1, 0);
    }
    return asset_load_decomp(kind, sub, id);
}

/*
 * Pictures of new monsters on demand (docs/monster-limit.md 5.1). The card menu reads Texture/PICTURE.MRG whole and registers the retail
 * pictures; a new monster's picture is registered the first time the game asks for it and finds no entry at all (none loaded, none
 * loading): a borrowed picture as a second entry on the donor's archive member (only when that member belongs to the archive, which
 * owns it, never to an entry the game may free), an own picture read from its file into a block of its own. PIC_CACHE such entries at
 * most: the one asked for the longest time ago is released first (the grid draws 12 cells, a battle or the map at most 6 monsters).
 * Retail subs, and new monsters' pictures the game loaded itself (asset_load in the map and the battle), are not touched.
 */
#define PIC_CACHE 64
typedef struct PicSlot {
    int sub;
    unsigned last;
    const TplPalette* pal; /* NULL = free */
} PicSlot;
static PicSlot g_pic[PIC_CACHE];
static unsigned g_pic_clock;
static unsigned g_pic_registered; /* for the self test */

static int newmon_sub(int sub)
{
    return sub >= MONSTER_COUNT && sub < MONSTER_CAP && MON_IS_ROSTER(sub);
}

static TplPalette* own_picture(int sub)
{
    static uint8_t buf[0x1240];
    char path[48];
    int64_t n;
    size_t need, head;
    TplAside* a;

    if (!port_monsters_file_path(sub, 1, path, sizeof(path)) || (n = port_mods_live_whole_read(path, buf, sizeof(buf))) <= 0) {
        return NULL;
    }
    need = port_tpl_struct_bytes(buf, (size_t)n, 0);
    head = (need + 31u) & ~(size_t)31u;
    a = need != 0 ? aside_alloc(head + (size_t)n) : NULL; /* structs and texels in one block, freed once no entry points into it */
    if (a == NULL) {
        return NULL;
    }
    memcpy(a->mem + head, buf, (size_t)n);
    return port_tpl_convert(a->mem + head, (size_t)n, 0, a->mem, need);
}

static TplPalette* borrowed_picture(int sub)
{
    int rec = port_mon_picture(sub, monster_from_card_number(monster_card_number(sub)));
    int retail = rec >= 0 && rec < ROSTER_COUNT ? rec : rec == MONSTER_COUNT ? ROSTER_COUNT : -1; /* member 0xBB is registered as 0xB1 */
    AssetEntry* e = retail >= 0 ? asset_find_loaded(1, (AssetSub)retail) : NULL;

    return e != NULL && !e->owns_buffer ? e->palette : NULL;
}

TplDescriptor* asset_get_image(u8 kind, AssetSub sub, int index)
{
    TplDescriptor* d = asset_get_image_decomp(kind, sub, index);
    TplPalette* pal;
    int i, victim = 0;

    if (kind != 1 || !newmon_sub(sub)) {
        return d;
    }
    if (d != NULL) {
        for (i = 0; i < PIC_CACHE; i++) {
            if (g_pic[i].pal != NULL && g_pic[i].sub == sub) {
                g_pic[i].last = ++g_pic_clock;
                break;
            }
        }
        return d;
    }
    if (asset_load_mode.mode == 0 || asset_find(1, sub) != NULL) {
        return NULL; /* the loose-file mode, or the game's own load of it is under way */
    }
    pal = port_monsters_picture_own(sub) ? own_picture(sub) : borrowed_picture(sub);
    if (pal == NULL) {
        return NULL;
    }
    for (i = 0; i < PIC_CACHE; i++) {
        if (g_pic[i].pal == NULL) {
            victim = i;
            break;
        }
        if (g_pic[i].last < g_pic[victim].last) {
            victim = i;
        }
    }
    if (g_pic[victim].pal != NULL) {
        AssetEntry* e = asset_find_loaded(1, (AssetSub)g_pic[victim].sub);

        if (e != NULL && e->palette == g_pic[victim].pal) {
            asset_release(1, (AssetSub)g_pic[victim].sub); /* still ours (the game may have released it, or loaded its own since) */
        }
        g_pic[victim].pal = NULL;
    }
    if (!asset_register_decomp(1, sub, NULL, pal)) {
        return NULL;
    }
    g_pic[victim].sub = sub;
    g_pic[victim].pal = pal;
    g_pic[victim].last = ++g_pic_clock;
    g_pic_registered++;
    return asset_get_image_decomp(kind, sub, index);
}

/* Self test: how many new monsters' pictures were registered on demand, and how many of them are registered now. */
void port_asset_picture_stats(unsigned* registered, int* live)
{
    int i, n = 0;

    for (i = 0; i < PIC_CACHE; i++) {
        AssetEntry* e = g_pic[i].pal != NULL ? asset_find_loaded(1, (AssetSub)g_pic[i].sub) : NULL;

        n += e != NULL && e->palette == g_pic[i].pal;
    }
    *registered = g_pic_registered;
    *live = n;
}

int asset_register(u8 kind, AssetSub sub, char* name, TplPalette* table)
{
    if ((void*)table == (void*)font_image) {
        table = port_font_table();
    }
    return asset_register_decomp(kind, sub, name, table);
}
