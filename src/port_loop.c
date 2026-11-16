/*
 * The port's main loop.
 *
 * This is src/game/main.c's main() with the port's host services wrapped around it. The game's own
 * per-frame calls run in the original order; what the port adds is only
 *   - Aurora's event pump before each frame and aurora_begin_frame/aurora_end_frame around the rendering
 *     (the end-of-frame call presents; it sits right after the XFB copy, where the console would hand the
 *     XFB to the VI),
 *   - the DVD loader step (port_dvd_pump) where the original resumed the loader thread,
 *   - the host clock behind VIWaitForRetrace (sdk_vi.c): a game frame is still 2 virtual retraces of 1/60 s,
 *     so logic and rendering stay at 30 Hz. At 30 Hz each game frame is presented once, live, as it always was. With a
 *     frame rate above 30 the tick's GX commands are held back and the frame generation layer presents them more
 *     than once, with interpolated matrices, in the time the original spent waiting for the retraces
 *     (port_framegen.c, docs/frame-rate.md); the game's own code runs once per tick, in the same order.
 *
 * The body below must follow main.c if that file changes; it is a deliberate copy because the original
 * loop has no hook points and may not be edited.
 */
#include "port_props.h"
#include "port_loop.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <aurora/aurora.h>
#include <aurora/event.h>
#include <aurora/gfx.h>

#include <dolphin/dvd.h>
#include <dolphin/gx.h>
#include <dolphin/os.h>
#include <dolphin/vi.h>
#include <game/battle_types.h>
#include <game/camera.h>
#include <game/card_data.h>
#include <game/dvd_file.h>
#include <game/game.h>
#include <game/gxstate.h>
#include <game/light.h>
#include <game/pad.h>
#include <game/save.h>
#include <game/sound_if.h>
#include <game/sys_init.h>
#include <game/fade.h>
#include <game/scene.h>
#include <game/map.h>
#include <game/hub.h>
#include <game/event.h>

#include "crash_handler.h"
#include "port_audio.h"
#include "port_autoplay.h"
#include "port_debug_menu.h"
#include "port_cheats.h"
#include "port_data_tables.h"
#include "port_debug.h"
#include "port_display.h"
#include "port_fastfwd.h"
#include "port_versus.h"
#include "port_display_gx.h"
#include "port_flight.h"
#include "port_framegen.h"
#include "port_input.h"
#include "port_menu.h"
#include "port_menu_sound.h"
#include "port_cardjump.h"
#include "port_mouse.h"
#include "port_mouse_game.h"
#include "port_mission_select.h"
#include "port_net.h"
#include "port_net_game.h"
#include "port_vs_online.h"
#include "port_vs_replay.h"
#include "port_screenshot.h"
#include "port_screenshot.h"
#include "port_time.h"
#include "port_vi.h"

/* PORT_TRACE_FRAME=1: announce the phases of the first frame (a crash in Aurora's worker threads has no stack). */
#define TRACE0(msg)                               \
    do {                                          \
        if (game_frame == 0 && getenv("PORT_TRACE_FRAME")) { \
            puts("[trace] " msg);                 \
        }                                         \
    } while (0)

/* PORT_FRAME_TIMES=<file>: one line per live frame with the time from aurora_begin_frame to the end of aurora_end_frame, the time since
 * the previous frame's end, and Aurora's pipeline counters (pipelines still compiling, pipelines made so far). Aurora compiles pipelines
 * on a worker thread and skips a draw whose pipeline is not ready, so a cold shader cache shows as queued pipelines (late draws) more
 * than as long frames. The last columns are the bytes Aurora's per-frame buffers took (a frame or two behind: the render thread
 * fills them in) and its draw calls. Used to compare the shader compilers (link-bringup.md, "Making a release"). */
static void frame_times_note(int frame, uint64_t work_ns)
{
    static FILE* f;
    static int tried;
    static uint64_t last;
    const AuroraStats* as;
    uint64_t now = port_clock_ns();

    if (!tried) {
        const char* path = getenv("PORT_FRAME_TIMES");

        tried = 1;
        if (path != NULL && path[0] != '\0') {
            f = fopen(path, "w");
            if (f != NULL) {
                fprintf(f, "frame work_ms interval_ms queued_pipelines created_pipelines finished_pipelines skipped_draws vertex_bytes "
                           "index_bytes storage_bytes uniform_bytes draw_calls\n");
            }
        }
    }
    if (f == NULL) {
        return;
    }
    as = aurora_get_stats();
    fprintf(f, "%d %.3f %.3f %u %u %u %u %u %u %u %u %u\n", frame, (double)work_ns * 1e-6,
            last != 0 ? (double)(now - last) * 1e-6 : 0.0, as != NULL ? as->queuedPipelines : 0u,
            as != NULL ? as->createdPipelines : 0u, as != NULL ? as->finishedPipelines : 0u, as != NULL ? as->skippedDraws : 0u,
            as != NULL ? as->lastVertSize : 0u, as != NULL ? as->lastIndexSize : 0u, as != NULL ? as->lastStorageSize : 0u,
            as != NULL ? as->lastUniformSize : 0u, as != NULL ? as->drawCallCount : 0u);
    if (frame % 60 == 0) {
        fflush(f);
    }
    last = now;
}

/* PORT_TRACE_EVT=1: the event script player's position and window texts whenever they change (a bad message id
 * or a script that goes wrong shows up as the last line before a crash). */
extern u8 port_evt_code[]; /* the event script commands the player reads (port_events.c) */

static int trace_evt(void)
{
    return port_debug(PORT_DBG_TRACE_EVT);
}

static void trace_event_script(int frame)
{
    static const u8* last_pc;
    static u16 last_text[EVT_WINDOW_COUNT];
    const EvtState* g = &evt_state;
    int i;
    int changed = g->pc != last_pc;

    for (i = 0; i < EVT_WINDOW_COUNT; i++) {
        changed |= g->win[i].text != last_text[i];
    }
    if (!changed) {
        return;
    }
    last_pc = g->pc;
    printf("[evt] frame %d script %u pc %s0x%X opcode %02X  window texts:", frame, (unsigned)g->script,
           g->pc != NULL ? "+" : "", g->pc != NULL ? (unsigned)(g->pc - port_evt_code) : 0u,
           g->pc != NULL ? (unsigned)*g->pc : 0u);
    for (i = 0; i < EVT_WINDOW_COUNT; i++) {
        last_text[i] = g->win[i].text;
        if (g->win[i].text != 0xFFFF) {
            printf(" [%d]=%04X", i, (unsigned)g->win[i].text);
        }
    }
    printf("\n");
}

/* PORT_TRACE_EVT=1 also traces the mission script interpreters (the story hub, scene 5, and the map scene, scene 6): whenever
 * the command the context points at, the context's mode or the map scene's mode or phase changes, one line with the command's
 * index, kind, opcode and first three argument words (host order: the converted script, file-conversion.md). */
static void trace_mission_script(int frame)
{
    static int last_scene = -1;
    static u32 last_pc = 0xFFFFFFFFu;
    static s32 last_mode = -1;
    static s32 last_map_mode = -1;
    static s32 last_phase = -1;
    const HubScript* c = &g_hub_script;
    int scene = g_sys.cur_scene;

    if (scene != 5 && scene != 6) {
        last_scene = scene;
        return;
    }
    if (scene == last_scene && c->pc == last_pc && c->mode == last_mode && g_map.mode == last_map_mode
        && g_map.phase == last_phase) {
        return;
    }
    last_scene = scene;
    last_pc = c->pc;
    last_mode = c->mode;
    last_map_mode = g_map.mode;
    last_phase = g_map.phase;
    printf("[script] frame %d scene %d  pc %u  ctx mode %d sp %d", frame, scene, (unsigned)c->pc, (int)c->mode, (int)c->sp);
    if (c->pc < 0x400u) {
        const u8* b = (const u8*)map_script_cmd((int)c->pc);
        u16 w[3];

        memcpy(w, b + 2, sizeof(w));
        printf("  kind %02X op %u args %04X %04X %04X", (unsigned)b[0], (unsigned)b[1], (unsigned)w[0], (unsigned)w[1], (unsigned)w[2]);
    }
    if (scene == 6) {
        printf("  | map mode %d phase %d", (int)g_map.mode, (int)g_map.phase);
    }
    printf("\n");
}

/* PORT_TRACE_MAP=<n>: in the map scene, every n game frames, one line per unit that is out on the map or heading somewhere
 * (flags, base, position, target, velocity) and the node garrisons: for following a scripted order of the team. */
static void trace_map_units(int frame)
{
    int period = port_debug(PORT_DBG_TRACE_MAP);
    int side;
    int i;

    if (period <= 0 || g_sys.cur_scene != 6 || frame % period != 0) {
        return;
    }
    for (side = 0; side < 2; side++) {
        for (i = 0; i < 8; i++) {
            const MapUnit* u = &g_map_units[side][i];

            if (u->data == NULL && u->flags == 0) {
                continue;
            }
            printf("[map] frame %d  unit %d.%d flags %08X base %d pos (%.1f %.1f) target (%.1f %.1f) vel (%.3f %.3f)\n", frame, side, i,
                   (unsigned)u->flags, (int)u->base, u->x, u->z, u->target_x, u->target_z, u->vel_x, u->vel_z);
        }
    }
}

/* PORT_TRACE_UI=1: in the map scene, one line whenever the map menu state (mode, phase, hover, selection, base menu slot) or the
 * flags of a player unit change, with the pad edges of the frame: for finding which branch of the menu code an input took. */
static void trace_map_ui(int frame)
{
    static int have;
    static int last[16];
    static unsigned last_flags[8];
    int cur[16];
    unsigned fl[8];
    int changed;
    int i;
    const MapScene* g = &g_map;

    if (!port_debug(PORT_DBG_TRACE_UI) || g_sys.cur_scene != 6) {
        have = 0;
        return;
    }
    cur[0] = g->mode;
    cur[1] = g->phase;
    cur[2] = g->hover_side;
    cur[3] = g->hover_unit;
    cur[4] = g->hover_count;
    cur[5] = g->pick_side;
    cur[6] = g->pick_unit;
    cur[7] = g->menu_base;
    cur[8] = g->menu_slot;
    cur[9] = g->sel_count;
    cur[10] = g->sel_side;
    cur[11] = g->sel_unit;
    cur[12] = g->menu_kind;
    cur[13] = (int)(g->pointer.pos.x / 16.0f);
    cur[14] = (int)(g->pointer.pos.z / 16.0f);
    cur[15] = 0;
    for (i = 0; i < 8; i++) {
        fl[i] = g_map_units[0][i].flags;
    }
    changed = !have || memcmp(cur, last, sizeof(cur)) != 0 || memcmp(fl, last_flags, sizeof(fl)) != 0;
    if (changed) {
        printf("[ui] frame %d mode %d phase %d hover %d.%d x%d pick %d/%d menu base %d slot %d kind %d sel n %d side %d unit %d  ptr %d %d  unit flags:",
               frame, cur[0], cur[1], cur[2], cur[3], cur[4], cur[5], cur[6], cur[7], cur[8], cur[12], cur[9], cur[10], cur[11], (int)g->pointer.pos.x, (int)g->pointer.pos.z);
        for (i = 0; i < 8; i++) {
            if (fl[i] != 0) {
                printf(" %d=%X", i, fl[i]);
            }
        }
        printf("\n");
        memcpy(last, cur, sizeof(last));
        memcpy(last_flags, fl, sizeof(fl));
        have = 1;
    }
}

extern BattleState g_battle; /* battle.c */

/* PORT_TRACE_BATTLE=1: in the battle scene (3), one line whenever the battle state machine or a monster's hit points or energy
 * change: phase, turn queue position, the monster whose command window is open, the acting mask, the banner and per monster
 * hp/energy. For following a scripted battle. */
static void trace_battle(int frame)
{
    static int have;
    static int last[40];
    int cur[40];
    int n = 0;
    int side;
    int i;
    const BattleState* b = &g_battle;

    if (!port_debug(PORT_DBG_TRACE_BATTLE) || g_sys.cur_scene != 3) {
        have = 0;
        return;
    }
    cur[n++] = b->phase;
    cur[n++] = b->order_head;
    cur[n++] = b->order_pos;
    cur[n++] = b->acting;
    cur[n++] = b->phase_scratch;
    cur[n++] = b->phase_arg;
    cur[n++] = b->banner;
    cur[n++] = b->flags;
    cur[n++] = b->skill_slot;
    cur[n++] = b->intro_frame != 0;
    for (side = 0; side < BATTLE_SIDES; side++) {
        for (i = 0; i < BATTLE_MONSTERS; i++) {
            const BattleMonster* m = &b->side[side].monster[i];

            cur[n++] = m->slot != NULL ? (int)m->slot->stats.hp : -1;
            cur[n++] = m->energy;
        }
    }
    while (n < 40) {
        cur[n++] = 0;
    }
    if (!have || memcmp(cur, last, sizeof(cur)) != 0) {
        printf("[battle] frame %d phase 0x%02X order head %d pos %d acting 0x%X cmd side %d mon %d banner 0x%02X flags 0x%02X skill %d intro %d  hp/energy:",
               frame, cur[0], cur[1], cur[2], cur[3], cur[4], cur[5], cur[6], cur[7], cur[8], cur[9]);
        for (i = 0; i < 6; i++) {
            printf(" %d/%d", cur[10 + 2 * i], cur[11 + 2 * i]);
        }
        printf("\n");
        memcpy(last, cur, sizeof(last));
        have = 1;
    }
}

/* PORT_GX_SYNC=1: drain Aurora's command stream (AuroraGXSync) after each phase of the frame and name the phase, so
 * that a malformed command stream (Aurora aborts in its worker thread, far from the code that wrote it) is
 * attributed to the phase whose sync was the last one printed. */
static int gx_sync_enabled(void)
{
    return port_debug(PORT_DBG_GX_SYNC);
}

/*
 * PORT_SEED=<n> (diagnostic, docs/lighting.md): sets HSD's random number state to n at game frame PORT_SEED_FRAME
 * (default 1300, shortly before the idle title picks its battle demo's mission and time of day), so that the demo is
 * the same on every run and different seeds show different arenas. Used to put the same arena and time of day on
 * the screen as a Dolphin run for a side by side comparison.
 */
extern u32* HSD_RandSeedPtr;

static void port_debug_seed(int frame)
{
    static int armed = -1;
    static unsigned long seed;
    static int at = 1300;

    if (armed < 0) {
        const char* v = getenv("PORT_SEED");
        const char* f = getenv("PORT_SEED_FRAME");

        armed = v != NULL && v[0] != '\0';
        if (armed) {
            seed = strtoul(v, NULL, 0);
        }
        if (f != NULL && f[0] != '\0') {
            at = atoi(f);
        }
    }
    if (armed && frame == at) {
        *HSD_RandSeedPtr = (u32)seed;
        printf("[port] HSD_Rand state set to %lu at frame %d\n", seed, frame);
    }
    if (armed && frame > at + 450 && frame % 100 == 0 && g_sys.cur_scene == 3) {
        printf("[port] demo battle at frame %d: arena %d, mission %d, time of day %d\n", frame, (int)g_battle.arena, game_get_mission(), game_get_time_of_day());
    }
    if (armed && frame == at + 450) {
        printf("[port] demo: mission %d, time of day %d, arena %d (scene %d)\n", game_get_mission(), game_get_time_of_day(),
               (int)g_battle.arena, g_sys.cur_scene);
    }
}

static void gx_sync(int frame, const char* phase)
{
    if (gx_sync_enabled() && !port_framegen_holding()) { /* a held-back tick has nothing in Aurora to drain */
        AuroraGXSync();
        printf("[sync] frame %d after %s\n", frame, phase);
    }
}

/* thp.c: [0] is set once the movie player is up (movie_init). Only read here, for the status line. */
extern s32 movie_active[2];
int movie_get_cur_frame(void); /* thp.c: number of the movie frame that is drawn, -1 unless playing */
int movie_get_frame_count(void); /* thp.c: number of frames of the open movie, -1 until the header is read */

/* Same constants as main.c (colour of the debug overlay quad, neutral colour of the snapshot quad). */
static const GXColor overlay_color = { 0x80, 0x80, 0x80, 0x00 };
static const DrawQuadTex snapshot_tex0 = { { 0x80, 0x80, 0x80, 0x80 }, 0.0f, 0.0f };
static const DrawQuadUV snapshot_uv1 = { 1.0f, 1.0f };

static GXColor overlay_color_for(int level)
{
    GXColor color = overlay_color;
    color.a = level * 8 + 0x30;
    return color;
}

/* Draws the snapshot of the last frame over the whole HUD screen (behind the pause and disc error screens). */
static void draw_snapshot_quad(void)
{
    DrawQuad q;
    q.flags = 0x807;
    q.tag = 0x48;
    q.layers = 1;
    q.extra = 0;
    q.vtx_prog_lo = 0x9D9DB;
    q.vtx_prog_hi = 0;
    q.next = 0;
    q.flags |= 0x40000;
    prim_set_main_tex((GfxPrim*)&q, 0);
    prim_set_mtx((GfxPrim*)&q, 2);
    q.tex0 = snapshot_tex0;
    q.x0 = -320.0f;
    q.y0 = -240.0f;
    q.z0 = 633.0f;
    q.uv1 = snapshot_uv1;
    q.x1 = 320.0f;
    q.y1 = 240.0f;
    q.z1 = 633.0f;
    gfx_draw_prim((GfxPrim*)&q);
}

/*
 * gfx_end_frame(flush): walk the prims queued in an ordering table and draw them, then reset the pass
 * (gfx_invalidate_hsd_state). The prim buffer of gxstate.c keeps 32-bit handles in its byte stream on the host
 * (docs/prim-handles.md), so the walk is safe. Diagnostic mode --skip-prim-flush draws nothing but
 * still resets the pass, so the game logic, the loader and the pacing can be observed without a renderer.
 * --skip-text skips only the fade text (a diagnostic from the time before TPL files were converted).
 */
static int skip_prim_flush;
static int skip_text;

void gfx_invalidate_hsd_state(void);

static void flush_pass(int pass)
{
    if (skip_prim_flush) {
        gfx_invalidate_hsd_state();
        return;
    }
    gfx_end_frame(pass);
}

/* Host events. Returns 0 once the window was closed. Aurora's pause (focus loss) is tracked in g_suspended. The frame
 * generation layer pumps events too, between the game's ticks (port_framegen.c), so the state lives here and not in the loop. */
static int g_suspended;
static int g_window_closed;

int port_loop_pump_events(void)
{
    const AuroraEvent* event = aurora_update();

    for (; event != NULL && event->type != AURORA_NONE; ++event) {
        port_display_handle_event(event); /* Alt+Enter / F11, window moves and resizes */
        port_menu_handle_event(event);    /* the menu's toggle key */
        port_flight_handle_event(event);  /* the flight recorder's save key */
        port_ff_handle_event(event);      /* the fast-forward key (port_fastfwd.c) */
        port_mouse_handle_event(event);   /* the pointer leaving the window */
        port_cardjump_handle_event(event); /* the card menu's jump keys (port_cardjump.c) */
        switch (event->type) {
        case AURORA_EXIT:
            g_window_closed = 1;
            break;
        case AURORA_PAUSED:
            g_suspended = 1;
            break;
        case AURORA_UNPAUSED:
            g_suspended = 0;
            port_vi_resync();
            break;
        default:
            break;
        }
    }
    return !g_window_closed;
}

int port_loop_suspended(void)
{
    return g_suspended;
}

/* Online versus (lane OV4): while the lockstep waits for the other player past the notice time, the picture of the last tick is shown
 * again with the menu's overlay ("Waiting for <name>...") over it. Only Aurora and the menu run here: no game code, so nothing of the
 * game's state changes on this PC alone. Aurora presents what its frame buffer holds: the last tick's picture (no game draw in between). */
static uint64_t g_stall_present_ns;

static void stall_present(int game_frame)
{
    uint64_t now = port_clock_ns();
    PortNetStatus st;

    if (!port_vso_active()) {
        return;
    }
    port_net_get_status(&st);
    if (st.waiting[0] == '\0' || now - g_stall_present_ns < 33000000ull) {
        return;
    }
    if (g_stall_present_ns == 0 || now - g_stall_present_ns > 500000000ull) {
        /* the first frame of this wait: the window still shows the last tick's picture (Aurora's own frame buffer is cleared by the
         * game's copy, so an empty frame would be black): a copy of it goes behind the notice */
        int w = 0, h = 0;
        unsigned char* rgba = port_screenshot_rgba(&w, &h, 1280);

        if (rgba != NULL) {
            port_menu_versus_stall_picture(rgba, w, h);
        }
    }
    g_stall_present_ns = now;
    if (!aurora_begin_frame()) {
        return;
    }
    port_menu_frame_begin(game_frame);
    port_menu_frame_draw(game_frame);
    aurora_end_frame();
    port_menu_frame_end();
}

int g_port_game_frame; /* the game frame being run (port_loop.h), for trace lines */

int port_run_game(const PortRunOptions* opt)
{
    int snapshot_valid = 0; /* the previous frame was captured into the snapshot texture */
    int disc_error = 0;     /* the disc error screen is up (sound paused) */
    int game_frame = 0;     /* completed game frames */
    int next_shot = 0;
    uint64_t t_start;
    uint64_t t_last_log;
    uint64_t last_presents = 0;

    port_data_tables_init(); /* the writable tables and text bank the game reads (a no-op after port_mods_init); before game_init */
    skip_prim_flush = opt->skip_prim_flush;
    skip_text = opt->skip_text;
    port_thp_host_init(); /* the movie player's thread runs on the main thread (sdk_os.c) */
    printf("[port] game_init\n");
    game_init();
    printf("[port] game_init done: scene %d, entering the frame loop\n", g_sys.cur_scene);
    if (opt->movie_file != NULL && opt->movie_file[0] != '\0') {
        printf("[port] opening movie: %s (%s)\n", opt->movie_file,
               port_thp_set_opening_movie(opt->movie_file) ? "set" : "not on the disc: the game's own movie plays");
    }
    if (opt->selftest) {
        int failed = port_selftest() != 0;

        port_audio_shutdown();
        return failed;
    }
    if (opt->debug_clear) {
        /* Diagnostic: HSD's copy-clear colour through the game's own setter, so the window shows that the
         * game's GX state reaches Aurora even while no prim is drawn. */
        GXColor c = { 0x00, 0x28, 0x70, 0xFF };

        game_set_clear_color(&c);
    }
    {
        /* --net-host / --net-join (test hooks): connect before the first tick and run in lockstep from tick 0 */
        int net = port_net_game_cli_connect();

        if (net != 0) {
            port_audio_shutdown();
            return net;
        }
    }
    t_start = port_clock_ns();
    t_last_log = t_start;
    port_vi_resync();

    for (;;) {
        int disc;
        int paused;
        int held;               /* frame generation: this tick's GX commands are held back and presented by port_framegen.c */
        PortFfMode ff_mode;     /* hold-to-fast-forward: an ordinary tick, a silent one (run, not shown) or the shown one of a group */
        int ff_shown = 0;       /* a silent tick had to be shown after all */
        int snapshot_req = 0;   /* the tick asked for a snapshot of its picture (the pause and disc error screens draw it) */
        uint64_t live_t0 = 0;   /* the live path's frame started (flight recorder timing) */
        int plain_frame = 1;    /* the tick is a normal game frame (not the pause or disc error screens): interpolation is allowed */
        u32 start_retrace;
        u32 elapsed;

        if (!port_loop_pump_events()) {
            printf("[port] window closed after %d frames\n", game_frame);
            break;
        }
        port_net_poll(); /* online versus: the connection is serviced on every pass, also while minimised (no-op without a session) */
        port_vso_frame(); /* online versus' lobby: the session messages, the picks, the round starts (port_vs_online.c) */
        port_vs_replay_frame(); /* online versus replays: the recording's end; a playback's check, start and session records */
        if (port_vs_replay_quit_requested()) {
            printf("[port] the replay ended the run after %d frames\n", game_frame);
            break;
        }
        if (port_vso_quit_requested()) {
            printf("[port] the online versus session ended the run after %d frames\n", game_frame);
            break;
        }
        if (port_autoplay_quit_requested()) {
            printf("[port] the autoplay controller ended the run after %d frames\n", game_frame);
            break;
        }
        if (port_net_game_quit_requested()) {
            printf("[port] the online session ended the run after %d frames\n", game_frame);
            break;
        }
        if (opt->max_frames > 0 && game_frame >= opt->max_frames) {
            printf("[port] frame limit reached (%d frames)\n", game_frame);
            break;
        }
        if (opt->max_seconds > 0 && (double)(port_clock_ns() - t_start) * 1e-9 >= opt->max_seconds) {
            printf("[port] time limit reached (%d frames)\n", game_frame);
            break;
        }
        port_display_set_scene(g_sys.cur_scene);
        g_port_game_frame = game_frame;
        port_crash_frame_note(game_frame, g_sys.cur_scene); /* the crash report's frame and scene (crash_handler.c) */
        port_display_begin_frame(game_frame); /* settings that changed since the last frame (fullscreen, window size, aspect mode) */
        if (port_loop_suspended()) {
            /* Window minimised or Aurora paused: the game does not advance. */
            port_sleep_until_ns(port_clock_ns() + 8000000ull);
            port_vi_resync();
            continue;
        }
        if (port_vso_test_stall()) {
            /* the online test hooks' stall (stall_tick, stall_ms): the other side waits. stall_live holds the tick here and goes on
             * with the next pass (events and the connection serviced, as above for a minimised window); otherwise it slept inside. */
            port_vi_resync();
            continue;
        }
        if (port_net_game_stall()) {
            stall_present(game_frame); /* the waiting notice over the last picture (online versus) */
            /* Online versus: the other player's input for this tick is not here yet. The game does not advance (as above, the picture
             * stays); the wait is timed and reported by the network layer (docs/netcore.md). */
            continue;
        }
        port_net_game_tick_begin(game_frame);
        /* Hold-to-fast-forward (port_fastfwd.h): while the key is down, only the last tick of each group of ff.speed is shown. Not while
         * a movie plays (its sound and picture are timed by the host) or on the pause and disc error screens, nor in online versus
         * (the other PC sets the pace). */
        ff_mode = port_ff_tick_begin((movie_active[0] != 0 && movie_get_cur_frame() >= 0) || disc_error || sys_paused_get() != 0 ||
                                     port_net_lockstep_active() || port_vso_locks_pacing());
        port_framegen_set_ff((int)ff_mode);
        /* A frame rate above 30: the tick's commands are held back and presented later, in more than one frame; Aurora's frame
         * is started by the presents (port_framegen.c). At 30 Hz the tick draws live exactly as it always did. */
        held = port_framegen_tick_begin(game_frame, g_sys.cur_scene, g_sys.min_retraces);
        if (!held) {
            live_t0 = port_clock_ns();
            if (!aurora_begin_frame()) {
                /* Window minimised or Aurora paused: the game does not advance. */
                port_sleep_until_ns(port_clock_ns() + 8000000ull);
                port_vi_resync();
                continue;
            }
            port_menu_frame_begin(game_frame); /* frame timing for the Developer tab and the overlay */
        }
        /* Scripted input (--input-script) goes in below PADRead, at the PAD source, before the game reads the pads. */
        port_input_begin_frame(game_frame);
        port_autoplay_frame(game_frame); /* --autoplay: a controller process answers with the pad (dev tool, off by default) */
        port_mouse_game_begin_tick(game_frame); /* the mouse: this tick's buttons, wheel and drag (port_mouse.h), added to the pad by port_PADRead */
        if (opt->debug_models) {
            port_debug_models_frame(game_frame);
        }
        if (trace_evt()) {
            trace_event_script(game_frame);
            trace_mission_script(game_frame);
        }
        port_gx3d_begin_frame(game_frame);
        trace_map_units(game_frame);
        trace_map_ui(game_frame);
        trace_battle(game_frame);
        port_debug_seed(game_frame);
        port_fx_gallery_frame(game_frame, g_sys.cur_scene); /* PORT_FX_GALLERY: runs the effect modules one by one in a battle */
        port_ms_frame(game_frame); /* mission select and the hero select's unlock (port_mission_select.c) */
        port_vso_tick(); /* online versus: the round starts on the tick both PCs agreed on, before the round loop looks at it */
        port_vs_replay_tick(); /* a replay's playback: the round starts on their logged ticks */
        if (port_vs_frame(game_frame)) { /* versus: the round loop at the debug-menu root (port_versus.c); 1 = the session ends the run */
            printf("[port] the versus session ended the run after %d frames\n", game_frame);
            break;
        }

        TRACE0("frame begun");
        disc = disc_status_map();   /* drive state: < 0 or 1 = fine, 0 fatal, 2..6 errors */
        paused = sys_paused_get(); /* SYSFLAG_PAUSED */
        start_retrace = VIGetRetraceCount();

        /* Soft reset, unless the memory card screen is busy writing. */
        if (game_pad_update()) {
            int do_reset = 1;
            if (sys_save_busy() && save_is_busy()) {
                do_reset = 0;
            }
            if (do_reset) {
                int no_disc = DVDCheckDisk() == 0;
                game_shutdown();
                OSResetSystem(no_disc, 0, 0);
            }
        }
        dbg_nop3();
        port_dvd_pump(); /* the original's dvd_loader_tick: resume the loader thread */

    again:
        if (disc_error) {
            /* Disc error screen: no game logic, the scene is not drawn. */
            plain_frame = 0;
            frame_begin();
            if (disc < 0 || disc == 1) {
                snd_resume();
                disc_error = 0;
                goto again;
            }
            if (cam_select(1)) {
                gfx_begin_frame(0);
                port_display_set_pass(PORT_PASS_HUD);
                if (snapshot_valid && tex_slot_main_get()) {
                    draw_snapshot_quad();
                }
                disc_error_draw(disc);
                flush_pass(0);
                cam_end_current();
                port_display_set_pass(PORT_PASS_NONE);
            }
        } else if (paused) {
            /* Pause screen: START unpauses. */
            plain_frame = 0;
            frame_begin();
            if (disc >= 0 && disc != 1) {
                snd_pause();
                sys_disc_error_set(1);
                disc_error = 1;
                goto again;
            }
            if (game_pad_query(0, PAD_Q_TRIGGER, HSD_PAD_START)) {
                sys_paused_set(0);
            }
            port_menu_sound_tick(); /* the settings menu's sound (port_menu_sound.h) */
            if (cam_select(1)) {
                gfx_begin_frame(0);
                port_display_set_pass(PORT_PASS_HUD);
                if (snapshot_valid && tex_slot_main_get()) {
                    draw_snapshot_quad();
                }
                pause_overlay_draw();
                flush_pass(0);
                cam_end_current();
                port_display_set_pass(PORT_PASS_NONE);
            }
        } else {
            /* Normal frame: one logic tick, then the 3D passes, then the HUD pass. */
            if (disc >= 0 && disc != 1) {
                snd_pause();
                sys_disc_error_set(1);
                disc_error = 1;
            } else if (cam_select(0)) {
                port_mouse_game_hover(game_frame); /* menus that follow the pointer: the item under it is selected before the scene reads it */
                port_debug_menu_tick(game_frame);  /* the original debug menu (scene -1): Developer tab requests, START leaves it */
                port_cardjump_before_update(game_frame); /* the card menu's jump keys, on the game's own grid state */
                scene_update(); /* scene update */
                port_menu_sound_tick(); /* the settings menu's sound, where the game calls snd_play (port_menu_sound.h) */
                port_props_tick(); /* props: a map stage's groups shown by the clock's time of day (port_props.h) */
                port_cardjump_after_update(); /* ... and Z with the main stick, after the game used the same pad */
                gx_sync(game_frame, "scene update");
            }
            frame_begin();
            if (cam_select(0)) {
                cam_update_model_cam();
                light_begin(-1);
                gfx_begin_frame(1);
                port_display_set_pass(PORT_PASS_SCENE3D);
                scene_draw_3d(); /* scene 3D pass */
                if (opt->debug_models) {
                    port_debug_models_3d();
                }
                flush_pass(1);
                gx_sync(game_frame, "scene 3D pass");
                gfx_begin_frame(0);
                port_display_set_pass(PORT_PASS_SCENE3D_LATE);
                scene_draw_3d_hudcam();
                gx_sync(game_frame, "scene_draw_3d_hudcam");
                flush_pass(0);
                light_end(-1);
                cam_end_current();
                port_display_set_pass(PORT_PASS_NONE);
            }
            if (cam_select(1)) {
                gfx_begin_frame(0);
                port_display_set_pass(PORT_PASS_HUD);
                if (trace_evt()) {
                    trace_event_script(game_frame);
                }
                scene_draw_hud(); /* scene 2D / HUD pass */
                gx_sync(game_frame, "scene HUD pass");
                if (opt->debug_prims) {
                    port_debug_prims_hud(); /* diagnostic rectangles, before the fade overlay (direct ones end up under it) */
                }
                if (dbg_rect_enabled()) {
                    gfx_draw_screen_copy(0, 0.0f, 0.5f);
                }
                if (snapshot_valid) {
                    int level = dbg_overlay_get();
                    if (level > 0) {
                        GXColor color = overlay_color_for(level);

                        gfx_draw_main_tex_fullscreen(0, &color);
                    }
                }
                fade_draw();
                gx_sync(game_frame, "fade_draw");
                if (!skip_prim_flush && !skip_text) {
                    fade_screen_text(); /* fade text ("now loading"): needs the system font texture, which is a TPL */
                    gx_sync(game_frame, "fade text");
                }
                flush_pass(opt->debug_prims ? 1 : 0); /* --debug-prims: also walk the ordering table (queued test prims) */
                gx_sync(game_frame, "HUD flush");
                cam_end_current();
                port_display_set_pass(PORT_PASS_NONE);
            }
            /* Capture the finished frame for the pause / disc error screens. */
            /* sys_step_get (SYSFLAG_STEP) is set from boot on and keeps a snapshot of every frame; sys_disc_error_get is the request of the moment (the
             * pause screen was just opened, or a disc error): only that one needs this very tick to be shown when the tick is a silent one. */
            snapshot_req = sys_disc_error_get();
            if (sys_step_get() || snapshot_req) {
                snapshot_valid = tex_slot_main_capture(0, 1);
                sys_disc_error_set(0);
            } else {
                snapshot_valid = 0;
            }
        }

        /* End of frame: finish the XFB copy and present, then wait for the retraces. */
        frame_end_hsd();
        dbg_nop2();
        TRACE0("before XFB copy");
        frame_end_xfb();
        gx_sync(game_frame, "XFB copy");
        TRACE0("before end_frame");
        if (held && ff_mode == PORT_FF_SILENT) {
            /* Fast forward, a tick that is not shown: its commands are taken out of Aurora's buffer and dropped. A tick that asked for a
             * snapshot of its picture is shown after all (the pause screen draws that copy), which ends the group. */
            if (snapshot_req) {
                port_framegen_tick_end(0);
                port_framegen_present_now();
                ff_shown = 1;
            } else {
                port_framegen_tick_discard();
            }
        } else if (held) {
            /* Frame generation: the tick's commands are complete. Present the first frame of the tick now; the game's retrace
             * waits below present the others (their time is the time the original spent idle). */
            port_framegen_tick_end(plain_frame);
            port_framegen_present_first();
            port_framegen_wait_arm(1);
        } else {
            {
                /* The live 30 Hz path: the game's picture is complete in Aurora's frame; the flight recorder (off by default) takes its copy. */
                PortFlightPresent fp;

                memset(&fp, 0, sizeof(fp));
                fp.tick = (uint32_t)game_frame;
                fp.index_in_tick = -1;
                fp.alpha = 1.0f;
                fp.path = 0;
                fp.t_start_ns = live_t0;
                port_flight_present_stream_end(&fp);
            }
            port_menu_frame_draw(game_frame); /* the ImGui menu: drawn by Aurora on the swapchain after the game's picture, outside the GX state */
            aurora_end_frame();
            port_flight_present_end(port_clock_ns() - live_t0);
            port_menu_frame_end();
            frame_times_note(game_frame, port_clock_ns() - live_t0);
        }
        TRACE0("after end_frame");
        port_ff_tick_end(ff_mode, ff_mode == PORT_FF_SILENT ? ff_shown : 1);
        dbg_nop1();
        elapsed = vi_wait_frame(start_retrace);
        port_framegen_wait_arm(0);
        sys_frame_retraces_set(sys_lockstep_get() ? 0 : elapsed);
        sys_lockstep_set(sys_flag80_get());
        sys_frame_count_inc();
        game_frame++;
        port_vs_replay_tick_end(); /* online versus replays: the tick's pads and hash into the replay, or checked against it */
        port_net_game_tick_end(game_frame); /* online versus: the state hash check every second (docs/netcore.md) */

        if (opt->log_every > 0 && game_frame % opt->log_every == 0) {
            uint64_t now = port_clock_ns();
            char audio_line[160];

            port_audio_describe(audio_line, sizeof(audio_line));
            printf("[port] frame %d  scene %d (stack %d)  retrace %u  %.1f ms/frame  fade %d/%02X started %d  "
                   "sound a%d l%d r%d (AX frames %u, voices %u running, %u in the driver table, %u parked, %u acquired, driver reads %u, slowest %.1f ms, %s)  movie player %d frame %d  "
                   "dvd queue %s\n",
                   game_frame, g_sys.cur_scene, g_sys.stack_depth, (unsigned)VIGetRetraceCount(),
                   (double)(now - t_last_log) * 1e-6 / (double)opt->log_every, g_sys.fade_state, g_sys.fade_level,
                   g_sys.started, snd_if.active, snd_if.loaded, snd_if.ready,
                   (unsigned)port_ax_frame_count(), (unsigned)port_ax_running_voices(),
                   (unsigned)port_snd_driver_voices(), (unsigned)port_ax_parked_voices(), (unsigned)port_ax_acquired_voices(), (unsigned)port_snd_dvd_reads(), port_snd_dvd_read_ms_max(),
                   audio_line, movie_active[0], movie_active[0] != 0 ? movie_get_cur_frame() : -1,
                   game_dvd.head != NULL ? "busy" : "idle");
            {
                PortFramegenStats fs;

                port_framegen_stats(&fs);
                if (fs.ticks != 0) {
                    printf("[port]   frame generation: %llu presents for %llu ticks (%d in the last), stream %u bytes, %u matrices, %u paired, "
                           "%u moving, %u refused as jumps%s, %llu walk failures, %llu matrices written\n",
                           (unsigned long long)fs.presents, (unsigned long long)fs.ticks, fs.presents_last_tick, fs.last_stream,
                           fs.last_mats, fs.last_pairs, fs.last_moving, fs.last_jumps, fs.last_cut ? " (a cut)" : "",
                           (unsigned long long)fs.walk_fail, (unsigned long long)fs.patched);
                    printf("[port]   pacing: display %.2f Hz, target %.2f ms (%.1f fps), period in force %.2f ms, %.1f frames/s shown over these ticks, "
                           "begin_frame wait %.2f ms, %llu presents waited, %llu left out\n",
                           (double)fs.refresh_hz, fs.nominal_ms, fs.nominal_ms > 0.0 ? 1000.0 / fs.nominal_ms : 0.0, fs.slot_ms,
                           (double)(fs.presents - last_presents) * 1e9 / (double)(now - t_last_log), fs.wait_avg_ms,
                           (unsigned long long)fs.throttled, (unsigned long long)(fs.skipped + fs.first_dropped));
                    last_presents = fs.presents;
                }
            }
            t_last_log = now;
        }
        {
            const char* gallery_shot = port_fx_gallery_shot_due(game_frame);

            if (gallery_shot != NULL) {
                port_screenshot_png(gallery_shot);
            }
        }
        while (next_shot < opt->shot_count && opt->shot_frames[next_shot] <= game_frame) {
            if (opt->shot_dir != NULL && opt->shot_frames[next_shot] == game_frame) {
                char path[512];

                snprintf(path, sizeof(path), "%s/frame_%05d.png", opt->shot_dir, game_frame);
                printf("[port] screenshot %s: %s", path, port_screenshot_png(path) ? "ok" : "failed");
                if (movie_active[0] != 0 && movie_get_cur_frame() >= 0) {
                    printf(" (movie frame %d of %d)", movie_get_cur_frame(), movie_get_frame_count());
                }
                printf("\n");
            }
            next_shot++;
        }
    }
    {
        double secs = (double)(port_clock_ns() - t_start) * 1e-9;

        PortFramegenStats fs;

        printf("[port] ran %d frames in %.2f s (%.2f frames/s), final scene %d, retrace count %u\n", game_frame, secs,
               secs > 0 ? game_frame / secs : 0.0, g_sys.cur_scene, (unsigned)VIGetRetraceCount());
        {
            PortFfStats ff;

            port_ff_stats(&ff);
            if (ff.activations != 0 || ff.blocked_ticks != 0) {
                printf("[port] fast forward: %llu times, %llu ticks run silently, %llu groups shown (%llu ticks), %llu silent ticks shown after all, key held on %llu ticks the game did not allow\n",
                       (unsigned long long)ff.activations, (unsigned long long)ff.ticks_silent, (unsigned long long)ff.groups,
                       (unsigned long long)ff.ticks_presented, (unsigned long long)ff.forced_shown, (unsigned long long)ff.blocked_ticks);
            }
        }
        {
            PortCheatsStats cs;

            port_cheats_stats(&cs);
            if (cs.actions != 0 || cs.blocked != 0 || cs.one_hits != 0) {
                printf("[port] cheats: %llu gold/level actions, %llu hit point losses of the player's monsters undone, %llu enemy monsters defeated by a first hit\n",
                       cs.actions, cs.blocked, cs.one_hits);
            }
        }
        if (port_gx_copy_skipped() != 0) {
            printf("[port] depth-format EFB copies dropped: %u (MSAA on or PORT_SKIP_DEPTH_COPY; docs/effects.md)\n", port_gx_copy_skipped());
        }
        port_framegen_stats(&fs);
        if (fs.ticks != 0) {
            printf("[port] frame generation: %llu frames presented for %llu ticks (%.2f per tick), %llu matrices interpolated, %llu streams not walked\n",
                   (unsigned long long)fs.presents, (unsigned long long)fs.ticks, (double)fs.presents / (double)fs.ticks,
                   (unsigned long long)fs.patched, (unsigned long long)fs.walk_fail);
            printf("[port]   timing: a present takes %.2f ms on average (worst %.1f), the game's own tick %.2f ms (worst %.1f); %llu frames started late, %llu skipped for the retrace\n",
                   fs.present_avg_ms, fs.present_max_ms, fs.tick_avg_ms, fs.tick_max_ms, (unsigned long long)fs.late_slots,
                   (unsigned long long)fs.skipped);
            printf("[port]   spacing of the presents: %.2f ms on average, standard deviation %.2f, longest %.1f; %llu gaps over 1.5 frame periods\n",
                   fs.gap_avg_ms, fs.gap_sd_ms, fs.gap_max_ms, (unsigned long long)fs.gap_long);
            printf("[port]   preparing a tick (stream walk, pairing, interpolation set-up) takes %.2f ms on average (worst %.1f): the walk %.2f, the pairing %.2f\n", fs.prep_avg_ms,
                   fs.prep_max_ms, fs.prep_walk_ms, fs.prep_pair_ms);
            printf("[port]   pacing at the end: display %.2f Hz, target period %.2f ms, in force %.2f ms, begin_frame wait %.2f ms; %llu presents waited for a free frame, %llu first presents left out, %llu frames left out in the waits\n",
                   (double)fs.refresh_hz, fs.nominal_ms, fs.slot_ms, fs.wait_avg_ms, (unsigned long long)fs.throttled,
                   (unsigned long long)fs.first_dropped, (unsigned long long)fs.skipped);
            {
                const AuroraStats* as = aurora_get_stats();

                printf("[port]   of a present: begin_frame %.2f, patch %.2f, the stream into the FIFO %.2f, menu %.2f, end_frame (FIFO drain, submit, present) %.2f ms",
                       fs.sub_avg_ms[0], fs.sub_avg_ms[1], fs.sub_avg_ms[2], fs.sub_avg_ms[3], fs.sub_avg_ms[4]);
                if (as != NULL) {
                    printf("; Aurora's last frame: %u draw calls (%u merged), uploads: %u vertex, %u uniform, %u index, %u storage bytes",
                           as->drawCallCount, as->mergedDrawCallCount, as->lastVertSize, as->lastUniformSize, as->lastIndexSize,
                           as->lastStorageSize);
                }
                printf("\n");
            }
        }
    }
    {
        unsigned array_calls;
        unsigned array_unknown;
        int converted;
        int alive;
        int dead;
        uint64_t host_bytes;

        port_gx_array_stats(&array_calls, &array_unknown);
        port_model_archive_stats(&converted, &alive, &dead, &host_bytes);
        unsigned dl_calls;
        unsigned dl_stale;
        unsigned prims;
        unsigned prims_bad;

        port_gx_dl_stats(&dl_calls, &dl_stale);
        port_prim_stats(&prims, &prims_bad);
        printf("[port] model archives: %d converted, %d alive (%d released, not yet freed), %llu host bytes; "
               "GXSetArray: %u calls, %u without a recorded extent; GXCallDisplayList: %u calls, %u outside a loaded archive; "
               "prims: %u submitted, %u with a bad vertex program (drawn anyway)\n",
               converted, alive, dead, (unsigned long long)host_bytes, array_calls, array_unknown, dl_calls, dl_stale,
               prims, prims_bad);
    }
    {
        unsigned hud_passes, hud_groups, hud_changes, hud_holds;

        port_display_hud_stats(&hud_passes, &hud_groups, &hud_changes, &hud_holds);
        if (hud_passes != 0) {
            printf("[port] HUD anchoring: %u passes with anchored groups, %u groups, %u anchor changes from one frame to the next, %u prims held a frame\n",
                   hud_passes, hud_groups, hud_changes, hud_holds);
        }
    }
    {
        char audio_line[160];

        port_audio_describe(audio_line, sizeof(audio_line));
        printf("[port] %s\n", audio_line);
        port_audio_shutdown(); /* closes the WAV dump with its final header */
    }
    port_net_game_shutdown(); /* online versus: the goodbye to the other player and the traffic */
    if (port_vso_exit_code() != 0) {
        return port_vso_exit_code(); /* the online test hooks: the end was not the expected one */
    }
    return port_net_game_exit_code();
}
