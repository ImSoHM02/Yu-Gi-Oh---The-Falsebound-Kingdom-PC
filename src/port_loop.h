/*
 * The port's own main loop (replaces the frame loop inside src/game/main.c, which is compiled as
 * game_main_original and never called).
 */
#ifndef PORT_LOOP_H
#define PORT_LOOP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PORT_MAX_SHOTS 32

typedef struct PortRunOptions {
    int max_frames;          /* stop after this many game frames (0 = run until the window closes) */
    double max_seconds;      /* stop after this much wall-clock time in the frame loop (0 = no limit) */
    int log_every;           /* print a status line every N frames (0 = never) */
    const char* shot_dir;    /* screenshots go here (NULL = none) */
    int shot_frames[PORT_MAX_SHOTS]; /* game frame numbers to capture, ascending */
    int shot_count;
    int debug_clear;         /* diagnostic: set the copy-clear colour to blue (shows the GX path is alive) */
    int selftest;            /* run the port self test after game_init and exit (port_selftest.c) */
    int skip_prim_flush;     /* diagnostic: draw no prims at all (see port_loop.c) */
    int skip_text;           /* diagnostic: skip the fade text ("now loading"), which needs the font texture (a TPL) */
    int debug_prims;         /* diagnostic: draw test rectangles through the game's prim functions (port_debug_prims.c) */
    int debug_models;        /* diagnostic: cycle every MONSTER.MRG model through slot 0x10 (port_debug_models.c) */
    const char* movie_file;  /* diagnostic (--movie-file, PORT_MOVIE_FILE): the disc path the title plays as its opening movie, e.g. Movie/fka_trial.thp (thp_host.c) */
} PortRunOptions;

/* Host events (Aurora's update, the display and menu hooks, window close and focus loss). Returns 0 once the window was closed.
 * The loop calls it once per game tick; the frame generation layer calls it between ticks (port_framegen.c). */
int port_loop_pump_events(void);
/* 1 while Aurora is paused (the window lost focus or is minimised): the game does not advance. */
int port_loop_suspended(void);

/* Effect gallery (port_fx_gallery.c, PORT_FX_GALLERY): called at the start of every game frame; the shot is taken after the frame. */
void port_fx_gallery_frame(int frame, int scene);
const char* port_fx_gallery_shot_due(int frame);

/* Number of the game frame being run (0 before the loop starts). Read by trace output that wants to say when. */
extern int g_port_game_frame;

/* Runs the game: game_init(), then one iteration of the original loop per displayed frame. Returns when the
 * window is closed or a limit of `opt` is reached; the process exit code (0 = ran to a limit or was closed). */
int port_run_game(const PortRunOptions* opt);

/* --debug-prims: submits test rectangles in the HUD pass, direct and queued (port_debug_prims.c). */
void port_debug_prims_hud(void);
/* --debug-models: once per game frame, before the game's own frame; loads and shows the next model (port_debug_models.c). */
void port_debug_models_frame(int frame);
/* --debug-models: update and queue the debug slot in the 3D pass (port_debug_models.c). */
void port_debug_models_3d(void);

/* Checks the host DVD loader and the effect stub against the game's own entry points; returns the failure count. */
int port_selftest(void);
/* The decompiled effect modules (port_selftest_effects.c): the module table, work sizes, a scripted effect, every module. */
int port_selftest_effects(void);
/* The TPL part of it (port_selftest_tpl.c); returns the failure count. */
int port_selftest_tpl(void);
/* The display part: the settings store and the HUD anchoring rule (port_selftest_display.c). */
int port_selftest_display(void);
/* The frame generation part: interpolation math, command stream walk and pairing (port_selftest_framegen.c). */
int port_selftest_framegen(void);
/* The flight recorder: the ring and the writer without a GPU, then real frames through the GPU capture (port_selftest_flight.c). */
int port_selftest_flight(void);
/* The crash reporter: the report writer run as the filter runs it, folders, content, log ring (port_selftest_crash.c). */
int port_selftest_crash(void);
/* The start-up: the order of the disc sources, the header check, the whole-image verdicts, the folder choice for the settings and
 * mods, the developer switch (port_selftest_startup.c). */
int port_selftest_startup(void);
int port_selftest_card(void); /* port_selftest_card.cpp */
/* The EFB copy shim: depth-format copies are dropped with MSAA on (port_selftest_gxcopy.c). */
int port_selftest_gxcopy(void);
/* The input part (port_selftest_input.c) and the host audio part (port_selftest_snd.cpp). */
int port_selftest_input(void);
int port_selftest_mouse(void); /* port_selftest_mouse.c */
int port_selftest_snd(void);

/* The model archive part (port_selftest_model.c); returns the failure count. */
int port_selftest_model(void);
int port_selftest_ik(void);    /* port_selftest_ik.c: the game's own IK on PC (Dark Magician), PORT_DUMP_JOINTS */
/* The raw game file part: mission scripts, terrain and world map files (port_selftest_files.c); returns the failure count. */
int port_selftest_files(void);
/* The typed arena and stage tables of src/game/card_tables.c (port_selftest_tables.c); returns the failure count. */
int port_selftest_tables(void);
/* The camera stack's light save and restore (port_selftest_lights.c); returns the failure count. */
int port_selftest_lights(void);
/* The guarded integer divisions (GAME_DIV / FX_DIV against divw's results for a zero divisor; port_selftest_div.c); returns the failure count. */
int port_selftest_div(void);
int port_selftest_battle_bits(void); /* port_selftest_battle_bits.c */
/* The mod loader: rules, synthetic mods, load order, record patches and the game's loader against the disc (port_selftest_mods.c). */
int port_selftest_mods(void);
/* Data mods (stage 2): the TOML reader, the table field engine, text overrides, scan, merge and the dump round trip (port_selftest_moddata.c). */
int port_selftest_moddata(void);
/* The game data read from the disc's main.dol: SHA-1, retail detection, decoders, layouts, fallback, order (port_selftest_doldata.c). */
int port_selftest_doldata(void);
/* New monsters (mods stage 3): ids, tables, the plan of a set of mods, texts, art, own records and the save hooks (port_selftest_monsters.c). */
int port_selftest_monsters(void);
/* New missions of mods: the retail answers, the entries, a set of mods with new missions, their scripts and titles, saves (port_selftest_newmission.c). */
int port_selftest_newmission(void);
/* Mission keys and the save clamp, per-mod text renumbering, new missions' hub icons, new stages' base names, Apply now (port_selftest_nmpolish.c). */
int port_selftest_nmpolish(void);
/* New map stages: [new_stage.<id>] entries, references, a synthetic stage through the mod loader and the game's scene loader (port_selftest_stages.c). */
int port_selftest_stages(void);
/* Arena values that hang or crash a battle: the rule, the disc's grids and scripts, the mod loader's refusals (port_selftest_arena.c). */
int port_selftest_arena(void);
/* New battle arenas: [new_arena.<id>] entries, the mod's own view of the arena table, arena 19 through the mod loader and the scene loader (port_selftest_newarena.c). */
int port_selftest_newarena(void);
/* Props: [props.*] entries, the combined models (shared assets, single meshes, model sets per prop), free placements, the budget (port_selftest_props.c). */
int port_selftest_props(void);
/* Texture references and stages started from a retail stage (port_selftest_vground.c, port/docs/vanilla-ground.md). */
int port_selftest_vground(void);
/* The arena of a battle point on a cell that has none (a wall) and battle_enter's guard (port_selftest_engage.c). */
int port_selftest_engage(void);
/* Enemy routes of mods: the format, the plan's refusals, the weighted choice, the step (port_selftest_routes.c). */
int port_selftest_routes(void);
/* Effect skins and the basic-attack module choice (mods stage 3b): pictures, the format, install, keying, remap and tint (port_selftest_fxskin.c). */
int port_selftest_fxskin(void);
/* Valid synthetic records for the mod tests: a 96-byte TPL texture (one 8x8 I4 image) and a 360-byte HSD model archive (a joint tree with no
 * children). Each writes into `out` (at least 128 and 512 bytes) and returns its length. */
size_t port_selftest_synth_tpl(uint8_t* out, size_t cap);
size_t port_selftest_synth_hsd(uint8_t* out, size_t cap);
/* Reads bytes of a file of the real disc through the game's loader (port_selftest_mods.c); 1 on success. */
int port_selftest_disc_read(const char* path, uint32_t offset, void* dest, uint32_t size);

/* Loader step for queued DVD requests (port/src/dvd_host.c); the original resumed the loader thread here. It also runs the
 * movie player's thread when a callback resumed it (sdk_os.c). */
int port_dvd_pump(void);

/* The movie player (thp.c): registers its thread with the port's thread scheduler (thp_host.c); call before game_init. */
void port_thp_host_init(void);
/* Dev only (--movie-file): makes the title's opening movie another THP file of the disc (the game has one table entry, fka_opmv).
 * Returns 0 and leaves the game's own file when the path is not on the disc. */
int port_thp_set_opening_movie(const char* path);
/* The THP part of the self test (port_selftest_thp.c); returns the failure count. */
int port_selftest_thp(void);

/* Model archives converted to host layout (port/src/model_host.c): how many were converted, how many sets are alive,
 * how many of those the game released but that are not freed yet, and the host bytes the sets hold. */
void port_model_archive_stats(int* converted, int* alive, int* dead, uint64_t* host_bytes);
/* GXSetArray calls so far and how many of them had no recorded extent (port/src/compat.c). */
void port_gx_array_stats(unsigned* calls, unsigned* unknown);
/* GXCallDisplayList calls so far and how many handed over a list outside the data of a loaded archive (compat.c). */
void port_gx_dl_stats(unsigned* calls, unsigned* stale);
/* Prims submitted to the 2D layer so far and how many of them had a vertex program that does not emit their vertices
 * (counted and logged, not skipped; gxstate_host.c). */
void port_prim_stats(unsigned* checked, unsigned* bad);

#ifdef __cplusplus
}
#endif

#endif
