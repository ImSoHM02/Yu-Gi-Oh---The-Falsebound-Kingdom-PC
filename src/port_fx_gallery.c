/*
 * Effect gallery (developer tool, port/docs/effects.md): runs the decompiled effect modules one after the other inside a
 * battle and takes screenshots, so every module can be looked at and a crash names the module.
 *
 *   PORT_FX_GALLERY=<dir>        turn it on; screenshots go to <dir>/<module>_<n>.png (Windows only)
 *   PORT_FX_GALLERY_MODS=b012,z310   only these modules (default: every module in the table)
 *   PORT_FX_GALLERY_FIRST=<n>    start at the n-th module of the list (resume after a crash)
 *   PORT_FX_GALLERY_ARGS=<b>,<c> the two target masks passed as arg_b and arg_c (hex; bit side * 8 + monster; default 100,1)
 *   PORT_FX_GALLERY_ARG=<n>      the creation argument (the effect variant, default 0)
 *   PORT_FX_GALLERY_MAX=<n>      most game frames one module may run (default 400)
 *   PORT_FX_GALLERY_AFTER=<n>    game frames the battle scene must have run before the first start (default 240; 66 starts at the
 *                                same battle tick as the console comparison's code cave, `--effect-after 60`)
 *   PORT_FX_GALLERY_SHOTS=12,30,60,90  frames after the start at which shots are taken (default 12,30,60; at most 16)
 *   PORT_FX_GALLERY_WARM=0       do not wait for Aurora's pipeline queue before the first module (below; the first start is then
 *                                exactly PORT_FX_GALLERY_AFTER frames into the battle, as before 2026-10-30)
 *   PORT_FX_GALLERY_HUDCAM=1     start the module with the HUD camera selected, as the gallery did until 2026-10-14 (shows the
 *                                camera-shake modules' "camera below the ground": a harness mistake, effects.md "Camera shake modules")
 *
 * It waits for a battle (scene 3) that has run for a while, runs each module when no effect is running, takes shots 12, 30 and
 * 60 frames after the start (or at PORT_FX_GALLERY_SHOTS) and prints one line per module: how it started, how many entry calls it took to finish and why.
 * Use it with the battle demo (PORT_SEED=<n>, PORT_TURBO=1, --frames). The module's start goes through the game's own
 * loader calls (effect_module_load, effect_start_simple), the same as the battle's.
 *
 * Shader cache: Aurora compiles a new pipeline in the background and skips the draws that need it until it is ready. A module's
 * first run with a cold cache (a new build, another graphics API, PORT_CACHE_DIR empty) therefore loses whole draws for some
 * frames, and in turbo that is many game frames: the ground drawn black, a missing beam or HUD (effects.md, "Effect look suspects").
 * The gallery prints each shot taken while pipelines were still compiling and the count of such frames per module; run it
 * a second time for pictures to judge. With the starter pipeline cache (port/docs/pipeline-seed.md) Aurora compiles some 750
 * pipelines in the background after start (8 to 130 s on a cold cache, by graphics API), which would count as "compiling" too:
 * the first module waits until Aurora's queue is empty (at most 300 s), so the count means pipelines the modules asked for.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h> /* <aurora/gfx.h> uses bool */
#include <string.h>

#include <aurora/gfx.h>
#include <SDL3/SDL_timer.h>

#include <game/camera.h>
#include <game/effect_module.h>
#include <game/sys_init.h>

#include "effect_modules.h"
#include "port_loop.h"
#include "port_screenshot.h"

#define SHOT_MAX 16
static int shot_count = 3;
static int shot_after[SHOT_MAX] = { 12, 30, 60 };

static int gallery_ready;
static const char* gallery_dir;
static int next_module; /* index into the list */
static int list_count;
static const PortEffectModule* list[256];
static int arg_b = 0x100, arg_c = 0x1, arg_create, max_frames = 400, start_after = 240;
static int scene3_since = -1;

static int running_slot = -1;
static int running_index = -1;
static int start_frame;
static unsigned pending_shots;
static int compiling_frames; /* frames of the running module with pipelines still compiling */

static unsigned pipelines_queued(void)
{
    const AuroraStats* as = aurora_get_stats();

    return as != NULL ? as->queuedPipelines : 0u;
}

/* Before the first module: true while Aurora still compiles queued pipelines (the starter cache's warm-up, see the top). */
static bool warm_wait(void)
{
    static Uint64 since;
    const char* env = getenv("PORT_FX_GALLERY_WARM");

    if (env != NULL && strcmp(env, "0") == 0) {
        return false;
    }
    if (since == 0) {
        since = SDL_GetTicks();
        printf("[fxgallery] waiting for Aurora's pipeline queue to empty before the first module (%u queued)\n", pipelines_queued());
    }
    if (SDL_GetTicks() - since > 300000) {
        printf("[fxgallery] still %u pipelines queued after 300 s: starting anyway\n", pipelines_queued());
        return false;
    }
    return true;
}

static void print_compiling(void)
{
    if (compiling_frames > 0) {
        printf("[fxgallery] %s: pipelines were compiling in %d of its frames (draws skipped; rerun with a warm shader cache)\n",
               list[running_index]->name, compiling_frames);
    }
}

static void gallery_init(void)
{
    const char* v;
    const char* mods = getenv("PORT_FX_GALLERY_MODS");
    int i;

    gallery_ready = 1;
    gallery_dir = getenv("PORT_FX_GALLERY");
    if (gallery_dir == NULL || gallery_dir[0] == '\0') {
        gallery_dir = NULL;
        return;
    }
    for (i = 0; i < port_effect_module_count && list_count < 256; i++) {
        const PortEffectModule* m = &port_effect_module_table[i];

        if (mods != NULL && mods[0] != '\0') {
            const char* p = strstr(mods, m->name);

            if (p == NULL || (p != mods && p[-1] != ',')) {
                continue;
            }
        }
        list[list_count++] = m;
    }
    if ((v = getenv("PORT_FX_GALLERY_FIRST")) != NULL) {
        next_module = atoi(v);
    }
    if ((v = getenv("PORT_FX_GALLERY_ARGS")) != NULL) {
        sscanf(v, "%x,%x", (unsigned*)&arg_b, (unsigned*)&arg_c);
    }
    if ((v = getenv("PORT_FX_GALLERY_ARG")) != NULL) {
        arg_create = atoi(v);
    }
    if ((v = getenv("PORT_FX_GALLERY_MAX")) != NULL) {
        max_frames = atoi(v);
    }
    if ((v = getenv("PORT_FX_GALLERY_AFTER")) != NULL) {
        start_after = atoi(v);
    }
    if ((v = getenv("PORT_FX_GALLERY_SHOTS")) != NULL && v[0] != '\0') {
        shot_count = 0;
        while (*v != '\0' && shot_count < SHOT_MAX) {
            char* end;
            long n = strtol(v, &end, 10);

            if (end == v) {
                break;
            }
            shot_after[shot_count++] = (int)n;
            v = (*end == ',') ? end + 1 : end;
        }
    }
    printf("[fxgallery] %d modules, first %d, masks b=%X c=%X, create argument %d, into %s\n", list_count, next_module, arg_b, arg_c,
           arg_create, gallery_dir);
}

void port_fx_gallery_frame(int frame, int scene)
{
    if (!gallery_ready) {
        gallery_init();
    }
    if (gallery_dir == NULL) {
        return;
    }
    if (scene != 3) {
        scene3_since = -1;
        if (running_slot >= 0) {
            printf("[fxgallery] %s: the battle ended while it ran\n", list[running_index]->name);
            running_slot = -1;
        }
        return;
    }
    if (scene3_since < 0) {
        scene3_since = frame;
    }
    if (running_slot >= 0) {
        /* still running? the loader frees the slot when the entry returns 5 */
        if (effect_slot_age(running_slot) < 0 || effect_slot_status(running_slot) == 0) {
            printf("[fxgallery] %s: finished after %d frames\n", list[running_index]->name, frame - start_frame);
            print_compiling();
            running_slot = -1;
        } else if (frame - start_frame >= max_frames) {
            printf("[fxgallery] %s: still running after %d frames, stopped\n", list[running_index]->name, max_frames);
            print_compiling();
            effect_slot_free(running_slot);
            running_slot = -1;
        } else if (pipelines_queued() > 0) {
            compiling_frames++;
        }
        return;
    }
    if (next_module >= list_count || frame - scene3_since < start_after || effect_slots_status(-1, -1) != 0) {
        return;
    }
    if (next_module == 0 && pipelines_queued() > 0 && warm_wait()) {
        return;
    }
    {
        const PortEffectModule* m = list[next_module];
        int slot;
        int prev_cam = g_cur_cam_slot;

        running_index = next_module++;
        /*
         * A module starts inside the scene's update, where main.c has just selected the 3D camera (cam_select(0)) and the
         * game's camera helpers with slot -1 ("the camera in use") reach the battle camera. This hook runs at the top of the
         * frame, where the HUD camera (slot 1) is still selected from the last frame's 2D pass: the camera-shake modules
         * (b014, b047, b053, b070, b097, b111, b148, b160, b165, b166) read their eye and interest to restore them later
         * (cam_get_eye / cam_get_interest), would save the HUD camera's pose, and put it on the 3D camera when the shake ends
         * (the camera below the ground that the first gallery runs showed; port/docs/effects.md, "Camera shake modules").
         * PORT_FX_GALLERY_HUDCAM=1 starts them the old way, to see that failure again (the loader prints a warning).
         */
        if (getenv("PORT_FX_GALLERY_HUDCAM") == NULL) {
            cam_select(CAM_SLOT_3D);
        }
        effect_module_load(m->kind, m->id, 1, 0);
        slot = effect_start_simple(m->kind, m->id, arg_create, arg_b, arg_c);
        if (prev_cam >= 0) {
            cam_select(prev_cam);
        }
        start_frame = frame;
        pending_shots = 0;
        compiling_frames = 0;
        if (slot < 0) {
            printf("[fxgallery] %s: finished inside the start call (the create call returned 5)\n", m->name);
            return;
        }
        running_slot = slot;
        printf("[fxgallery] %s: started in slot %d at frame %d\n", m->name, slot, frame);
    }
}

const char* port_fx_gallery_shot_due(int frame)
{
    static char path[600];
    int i;

    if (gallery_dir == NULL || running_slot < 0) {
        return NULL;
    }
    for (i = 0; i < shot_count; i++) {
        if (frame - start_frame == shot_after[i] && !(pending_shots & (1u << i))) {
            unsigned queued = pipelines_queued();

            pending_shots |= 1u << i;
            snprintf(path, sizeof(path), "%s/%s_%d.png", gallery_dir, list[running_index]->name, i + 1);
            if (queued > 0) {
                printf("[fxgallery] %s_%d: taken while %u pipelines were compiling (some draws missing)\n", list[running_index]->name,
                       i + 1, queued);
            }
            return path;
        }
    }
    return NULL;
}
