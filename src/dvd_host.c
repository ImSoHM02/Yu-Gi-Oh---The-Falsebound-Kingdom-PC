/*
 * Host replacement of the game's asynchronous file loader (src/game/dvd_file.c).
 *
 * The original queues requests and wakes a loader thread (priority 8, entry fn_8009230C); that thread
 * starts one DVDReadAsyncPrio at a time and the SDK's DVD interrupt then runs the completion callback
 * (fn_80091EF8 -> fn_80091F50: the request's own callback, close, group callback, unlink). The port has
 * no threads that run (sdk_os.c) and Aurora's async reads complete on Aurora's own worker thread, where
 * game code must never run. So:
 *
 *   - the request queue, the groups, the id and category rules and the completion path are the game's
 *     own code: the decomp file is compiled as part of this unit (included below), not copied;
 *   - the one SDK call that makes a read asynchronous, DVDReadAsyncPrio, is redirected to a synchronous
 *     read through Aurora (DVDReadPrio) that then runs the callback in place. Nothing else changes in
 *     the file: fn_8009209C starts the request and the callback finishes it before it returns;
 *   - a request is still only started from a loader step. The loader steps run (a) once per frame from
 *     the main loop through port_dvd_pump() (the original's fn_800923C0 resumed the thread there) and
 *     (b) from model.c, which drains the queue with fn_80092264 while the loader is paused. So a
 *     callback never runs inside the call that queued the request, as on the console.
 *
 * Requests complete in the order the loader would have picked them (highest priority value first,
 * submission order among equals); the console's seek and transfer time is not modelled.
 *
 * TODO(port-runtime): reads block the main thread for as long as Aurora's disc layer (nod) takes. Large
 * streaming reads (the movie, category 5) would want a real worker that hands completions back to the
 * main loop through a queue; that needs the THP thread story first.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/dvd.h>
#include <game/sound_if.h>

#include "file_convert.h"

/* The original reads whole 32-byte units even when the file ends earlier (it reads the next file's first
 * bytes). Aurora's disc layer rejects reads past the end of the file, so the part beyond it is zeroed. */
BOOL port_DVDReadAsyncPrio(DVDFileInfo* fileInfo, void* addr, s32 length, s32 offset, DVDCallback callback, s32 prio);
#define DVDReadAsyncPrio port_DVDReadAsyncPrio
/* Same idea for the lookup: PORT_TRACE_DVD=1 prints every request and every path the disc does not have. */
s32 port_DVDConvertPathToEntrynum(const char* path);
#define DVDConvertPathToEntrynum port_DVDConvertPathToEntrynum

/* The game's own loader, unchanged (src/game/dvd_file.c). */
#include "../../src/game/dvd_file.c"

#undef DVDReadAsyncPrio
#undef DVDConvertPathToEntrynum

static int trace_dvd = -1;

static int dvd_trace_enabled(void)
{
    if (trace_dvd < 0) {
        const char* v = getenv("PORT_TRACE_DVD");

        trace_dvd = v != NULL && v[0] != '\0' && v[0] != '0';
    }
    return trace_dvd;
}

s32 port_DVDConvertPathToEntrynum(const char* path)
{
    s32 entry = DVDConvertPathToEntrynum(path);

    if (entry < 0 && dvd_trace_enabled()) {
        printf("[dvd] not on the disc: \"%s\"\n", path);
    }
    return entry;
}

/*
 * Sound cue tables. sd_intr/SECTL.MRG (or the loose m%03d.bin / item%03d.bin / etc%03d.bin files) is read straight
 * into the interface layer's cue array (SndIfState::cues, sound_if.c): 4-byte cues of two big-endian u16 words, the
 * first a bit-field word (trigger type in the top 4 bits, mode in the next 2, animation in the low 10) and then the
 * sound id. SndCue declares the bit-fields in that order; clang-cl allocates bit-fields from the low end, so a plain
 * byte swap would put the fields in the wrong places. The cues are rebuilt through the struct's own fields.
 * (PC port rule 3: a file image with bit-fields and 16-bit fields, converted once at load.)
 */
static void port_convert_sound_cues(void* addr, s32 length)
{
    u8* base = (u8*)lbl_801C1060.cues;
    u8* limit = base + sizeof(lbl_801C1060.cues);
    u8* p = (u8*)addr;
    u8* end = p + length;

    if (p < base || p >= limit || ((p - base) & 3) != 0) {
        return;
    }
    if (end > limit) {
        end = limit;
    }
    for (; p + 4 <= end; p += 4) {
        u32 word = ((u32)p[0] << 8) | p[1];
        u32 sound = ((u32)p[2] << 8) | p[3];
        SndCue cue;

        cue.type = (word >> 12) & 0xF;
        cue.mode = (word >> 10) & 3;
        cue.anim = word & 0x3FF;
        cue.sound = (u16)sound;
        memcpy(p, &cue, sizeof(cue));
    }
}

/*
 * Raw big-endian game files read by the plain loader (category 4) and used in place: mission scripts (.lsc), terrain
 * and world map files (map*.dat). Converted to host layout right after the read of the whole file, before the
 * request's callback, by name (file_convert.h, port/docs/file-conversion.md). The request being served is the loader's
 * `current`; a partial read (offset or length not the whole file) is left alone, none of these is ever read that way.
 */
static void port_convert_game_file(const DVDFileInfo* fileInfo, void* addr, s32 want, s32 offset)
{
    const DvdRequest* r = game_dvd.current;
    unsigned fields = 0;
    PortFileKind kind;

    if (r == NULL || r->dest != addr || DVD_ID_CATEGORY(r->id) != 4 || offset != 0 || want != (s32)fileInfo->length) {
        return;
    }
    kind = port_file_convert(r->path, addr, (size_t)want, &fields);
    if (kind != PORT_FILE_OTHER && dvd_trace_enabled()) {
        printf("[file] \"%s\": %s, %u multi-byte value(s) converted to host order\n", r->path,
               kind == PORT_FILE_MISSION_SCRIPT ? "mission script" : kind == PORT_FILE_MAP_TERRAIN ? "terrain" : "world map", fields);
    }
}

BOOL port_DVDReadAsyncPrio(DVDFileInfo* fileInfo, void* addr, s32 length, s32 offset, DVDCallback callback, s32 prio)
{
    s32 avail = (s32)fileInfo->length - offset;
    s32 want = length < avail ? length : avail;
    s32 result = 0;

    if (want < 0) {
        want = 0;
    }
    if (want > 0) {
        result = DVDReadPrio(fileInfo, addr, want, offset, prio);
    }
    if (result >= 0 && want < length) {
        memset((u8*)addr + want, 0, (size_t)(length - want));
    }
    if (result > 0) {
        port_convert_sound_cues(addr, want);
        port_convert_game_file(fileInfo, addr, want, offset);
    }
    if (callback != NULL) {
        callback(result, fileInfo);
    }
    return TRUE;
}

/* Upper bound for one pump: callbacks can queue follow-up requests (the movie reader does); the rest waits
 * for the next frame instead of starving the loop. */
#define PORT_DVD_PUMP_MAX 256

/* One loader pass: serves queued requests until the queue is empty. Returns how many it served. */
int port_dvd_pump(void)
{
    int served = 0;

    while (game_dvd.running && game_dvd.head != NULL && served < PORT_DVD_PUMP_MAX) {
        if (dvd_trace_enabled()) {
            DvdRequest* r = fn_80092058();

            printf("[dvd] request id %08x prio %d size %d off %d dest %p \"%s\"\n", (unsigned)r->id, (int)r->priority,
                   (int)r->size, (int)r->offset, r->dest, r->path);
        }
        fn_80092264();
        served++;
    }
    return served;
}
