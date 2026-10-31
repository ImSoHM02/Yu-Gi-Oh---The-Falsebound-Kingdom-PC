/*
 * Port-side glue for the places where the decomp's SDK/CodeWarrior assumptions
 * meet the host. Spike quality: each function says what the real version needs.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

#include <dolphin/types.h>
#include <dolphin/gx.h>
#include <dolphin/card.h>
#include <dolphin/os.h>

#include "dat_convert.h"
#include "port_card.h"
#include "port_display_gx.h"
#include "port_hud_barrier.h"

#undef GXSetArray
#undef GXCallDisplayList
#undef CARDInit
#undef CARDClose

/* PORT_TRACE_GX3D (port_gx3d.h): the display list calls show where each model's state applies. */
extern int port_gx3d_active;
void port_gx3d_log(const char* fmt, ...);
int port_gx3d_dl_skip(void); /* PORT_DL_RANGE (gx3d_trace.c) */

/*
 * CodeWarrior __frsqrte: PowerPC reciprocal square root *estimate* (12 bits).
 * src/game/math.c refines it with three Newton steps, so a true rsqrt gives the
 * same converged result to float precision; bit-exact replay would need the
 * hardware's table.
 */
double __frsqrte(double x)
{
    return 1.0 / sqrt(x);
}

/* ---- GX vertex arrays ---------------------------------------------------- */

/*
 * Aurora's GXSetArray needs (size, little-endian flag); HSD only passes (attr, base, stride).
 * Vertex arrays that come out of a model archive stay in the archive's byte order (big-endian,
 * the GPU path reads them as the console does) and the archive loader (dat_convert) records how
 * far each one extends (dat_blob_extent: up to the next thing the archive points at; checked
 * against the display lists of every model on the disc by `archive_test --check-extents`).
 * The extents outlive the conversion (model_host.c keeps each archive's table for as long as
 * the archive is loaded), so a draw finds its array's size as long as the model is loaded.
 * An array whose extent is not known here (the stock archive loader was used, or the game
 * built it at run time) is also passed big-endian, as the console's GPU reads it: the HSD model
 * code only ever points the vertex arrays at archive data, and the keyframe/vertex streams stay
 * big-endian by decision (spike section 7 item 4). Its size is a guess of 64 KiB, cut at the end
 * of the arena so the upload never reads past the emulated main memory; the first few such calls
 * are logged and counted (port_gx_array_stats), because a model whose arrays land here would be
 * drawn from bytes that are only probably right.
 */
static unsigned g_array_calls;
static unsigned g_array_unknown;

void port_gx_array_stats(unsigned* calls, unsigned* unknown)
{
    *calls = g_array_calls;
    *unknown = g_array_unknown;
}

void port_GXSetArray(GXAttr attr, const void* base, u8 stride)
{
    size_t extent = dat_blob_extent(base);

    g_array_calls++;
    if (port_gx3d_active) {
        const unsigned char* b = (const unsigned char*)base;

        unsigned h = 2166136261u;
        size_t k;

        for (k = 0; k < extent; k++) {
            h = (h ^ b[k]) * 16777619u;
        }
        port_gx3d_log("GXSetArray attr %d base %p stride %d extent %u hash %08x first bytes %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x", (int)attr,
                      base, (int)stride, (unsigned)extent, h, b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9],
                      b[10], b[11], b[12], b[13], b[14], b[15]);
    }
    if (extent == 0) {
        uintptr_t hi = (uintptr_t)OSGetArenaHi();
        uintptr_t lo = (uintptr_t)base;

        if (++g_array_unknown <= 8) {
            printf("[gx] GXSetArray(attr %d, %p, stride %d): no extent recorded, passing a 64 KiB guess\n", (int)attr, base,
                   (int)stride);
        }
        extent = 0x10000u;
        if (lo < hi && hi - lo < extent) {
            extent = hi - lo;
        }
    }
    GXSetArray(attr, base, (u32)extent, stride, false);
}

/*
 * Display lists (HSD's pobj.c, the only caller, hands over a model's PObj.display). Aurora copies the bytes into its
 * command stream at this call, so the list only has to be right now. The check below (counted, the first few
 * logged) says whether it lies in the data of an archive that is still loaded: a model that is drawn after its
 * archive was released would feed stale bytes to the command processor (which aborts on a malformed stream).
 */
static unsigned g_dl_calls;
static unsigned g_dl_stale;

void port_gx_dl_stats(unsigned* calls, unsigned* stale)
{
    *calls = g_dl_calls;
    *stale = g_dl_stale;
}

void port_GXCallDisplayList(const void* list, u32 nbytes)
{
    g_dl_calls++;
    port_hud_barrier(); /* HUD prims that are waiting come first */
    port_display_note_draw("display list");
    if (port_gx3d_active) {
        const unsigned char* d = (const unsigned char*)list;
        unsigned h = 2166136261u;
        u32 k;

        for (k = 0; k < nbytes; k++) {
            h = (h ^ d[k]) * 16777619u;
        }
        port_gx3d_log("GXCallDisplayList %p %u bytes hash %08x", list, (unsigned)nbytes, h);
    }
    if (!dat_in_live_data(list)) {
        if (++g_dl_stale <= 8) {
            printf("[gx] GXCallDisplayList(%p, %u bytes): not in the data of a loaded archive\n", list, (unsigned)nbytes);
        }
    }
    if (port_gx3d_dl_skip()) {
        return;
    }
    GXCallDisplayList(list, nbytes);
}

void port_CARDInit(void)
{
    char path[512];

    port_card_check_slot_a(); /* before Aurora mounts slot A: files it would refuse the whole card for are set aside (port_card_check.cpp) */
    CARDInit("GYFE", "A4"); /* the card folder is Aurora's user path: card.dir (--card-dir) moves it, port_card.c */
    port_card_ensure_slot_a();
    if (port_card_slot_a_path(path, (int)sizeof(path))) {
        printf("[card] slot A: %s\n", path);
    }
}

/* The SDK's CARDClose checks only the channel and returns READY; Aurora's returns NOFILE for a file that is no longer open. The game closes
 * the file it has just deleted (LOAD GAME, a damaged save, Delete: save_card_delete, then save_card_close), and save_card_close has no case
 * for NOFILE, so on Aurora the title stayed on "deleted" for ever. */
s32 port_CARDClose(CARDFileInfo* fileInfo)
{
    s32 res = CARDClose(fileInfo);

    if (res == CARD_RESULT_NOFILE) {
        res = CARD_RESULT_READY;
    }
    return res;
}
