/*
 * Entry point of the PC port: initialises Aurora, opens the user's disc image and runs the game
 * through the port's own main loop (port_loop.c). The original main() (src/game/main.c, compiled here
 * as game_main_original) is not called.
 *
 * Command line (debug and bring-up options; none is needed for a normal run):
 *   --disc <path>        GameCube disc image of the USA version (GYFEA4; iso, gcm, rvz, wia, wbfs, ciso, gcz, nfs, tgc). The order is
 *                        --disc, then $YUGIOH_DISC, then the setting disc.path, then a file dialog whose pick is saved as disc.path
 *                        (docs/disc.md). A --disc or YUGIOH_DISC image that does not open or fails the checks (header GYFEA4, the
 *                        game data of its main.dol) ends the run with status 1; a bad disc.path or dialog pick opens the dialog
 *                        (again); Cancel ends the run with status 0. Scripted runs (--selftest, --frames, --seconds, --input-script,
 *                        --autoplay, PORT_NO_DIALOG=1) never open the dialog. Test hook: PORT_DISC_DIALOG="<path>|...|cancel".
 *   --verify-disc        hash the whole decoded disc image (the order above, no dialog), compare it with the retail disc's SHA-1,
 *                        print the result and exit: status 0 when it matches, 3 when it differs (a warning only), 1 when it cannot
 *                        be read. No window.
 *   --developer          show the settings menu's Developer tab and menu and enable the developer hotkeys (the flight recorder's
 *                        save key). Without it they are hidden; dev.* values in the settings file still apply.
 *   --frames <n>         stop after n game frames (30 per second).
 *   --seconds <s>        stop after s seconds in the frame loop.
 *   --log-every <n>      print a status line every n game frames (default 60, 0 = never).
 *   --shot-dir <dir>     directory for screenshots (Windows only).
 *   --shot <f[,f...]>    game frames to capture into --shot-dir.
 *   --debug-clear        diagnostic: clear the screen to blue instead of black.
 *   --selftest           after game_init, check the DVD loader and the effect stub (port_selftest.c) and exit.
 *   --input-script <s>   scripted pad input, injected below PADRead: "FRAME:INPUTS[/HOLD],..." (see port_input.h).
 *   --scripted-clamp sdk|aurora  the stick clamp of injected input (scripts, autoplay): the SDK's exact clamp (default) or
 *                        Aurora's rescaling one (glitch bot tapes recorded before 2026-10-31; input.md "The stick clamp").
 *   --skip-prim-flush    diagnostic: draw no prims at all.
 *   --debug-prims        diagnostic: draw test rectangles through the game's own prim functions (direct and queued).
 *   --debug-models       diagnostic: cycle every model of MONSTER.MRG through model slot 0x10 (port_debug_models.c).
 *   --skip-text          diagnostic: skip the fade text ("now loading").
 *   --window WxH         size of the window's drawing area when not fullscreen (display.width, display.height).
 *   --fullscreen, --windowed   borderless fullscreen on the display the window is on / a normal window.
 *   --aspect <a>         4:3 (pillarbox, default), wide (Hor+ 3D, anchored HUD) or stretch (display.aspect).
 *   --hud-anchor <a>     edges (default) or center: the HUD in widescreen (display.hud_anchor).
 *   --gpu-backend <b>    auto (default), d3d12, vulkan or d3d11: the graphics API Aurora tries first (graphics.backend,
 *                        PORT_GRAPHICS_BACKEND); one that does not start falls back to Aurora's order (D3D12, Vulkan, D3D11).
 *   --set key=value      any setting of the store (port_settings.h). Flags and PORT_* variables override the settings
 *                        file for the run without being written to it.
 *   --settings-script S  test hook: "FRAME:key=value,..." sets settings at game frames (as a menu would), for example
 *                        "60:display.aspect=wide,120:display.fullscreen=true".
 *   --menu-script S      test hook: "FRAME:op[=arg],..." drives the settings menu (open, close, tab=graphics, key=NAME,
 *                        capture=SLOT:kb|pad, ...; see port_menu.h and docs/settings-menu.md).
 *   --card-dir <dir>    memory card folder for both slots instead of user/ in the game's folder (card.dir, PORT_CARD_DIR). Test
 *                        runs use it so that they never touch a real save. Created if missing.
 *   --settings <path>    settings file (default yugioh_fk.ini next to the executable, or in the --data-dir folder, or in the per-user
 *                        folder when the executable's folder cannot be written and holds no yugioh_fk.ini; or $PORT_SETTINGS; port_paths.h).
 *   --data-dir <dir>     keep every file the game writes in this folder, in the layout of the portable mode (PORT_DATA_DIR; created if
 *                        missing; port_paths.h). --settings, --mods-dir, --card-dir and --cache-dir still win for their part.
 *   --cache-dir <dir>    the shader and pipeline caches' folder (PORT_CACHE_DIR; default cache/ in the game's folder).
 *   --print-paths        print the mode and every folder and file the game would use, then exit (status 0) without creating anything.
 *   --mute               no audio output (same as PORT_AUDIO=0). The mixer still runs when a dump is requested.
 *   --effects c|stub     run the decompiled effect modules (default) or stub every effect (effects.mode, PORT_EFFECTS;
 *                        PORT_EFFECT_STUB=b032,z061 stubs single modules; docs/effects.md).
 *   --mods-dir <dir>     folder of mods instead of 'mods' next to the settings file's default place (mods.dir, PORT_MODS_DIR;
 *                        docs/mods.md).
 *   --dump-data <dir>    write the game's data tables and text bank of the disc image (--disc, YUGIOH_DISC or disc.path; never a
 *                        dialog) as TOML files in the
 *                        format of a data mod (docs/mods.md, "Stage 2"), and the tables in the program's own layout as
 *                        <dir>/host/<table>.bin (for tools/content_scan.py), then exit. No window. Every table comes from the
 *                        image's main.dol (docs/dol-data.md); the program has no game data of its own.
 *   --no-mods            run the game exactly as on the disc, whatever mods are installed (mods.enabled=false, PORT_MODS=0).
 *   --start-mission <m>  test hook (docs/mission-select.md): build the state the earlier missions of a story leave and start
 *                        mission <m> from the title: y05, s12, j03 or STORY:N (STORY 1..3), options ",levels=auto|keep|N,rewards=0|1,
 *                        cleared=0..7,map=0|1" (PORT_START_MISSION). Replaces whatever game is in progress; no cheats switch needed.
 *                        map=1 goes from the briefing straight to the mission's map (the first Team Make Up skipped).
 *   --start-battle <a>   test hook (docs/mission-select.md): a battle on arena <a> (0..49, one the installed mods leave usable)
 *                        from the title, options ",time=day|evening|night,mission=<m>,levels=auto|keep|N,enemy=0..7"
 *                        (PORT_START_BATTLE). The battle's end goes back to the title.
 *   --mouse, --no-mouse  the experimental mouse on / off for the run (mouse.enabled, off by default; PORT_MOUSE=1 / 0;
 *                        docs/mouse.md).
 *   --debug-menu         start in the original game's developer debug menu (scene -1) instead of the title (dev.debug_menu_boot,
 *                        PORT_DEBUG_MENU=1; docs/debug-menu.md).
 *   --versus <file>      a local versus series from a session file (docs/versus-core.md): human or computer per side, the rounds
 *                        run from the debug-menu root behind the versus backdrop, no title, no save loaded.
 *   --versus-online <f>  the same boot for online versus' session process: each round waits for port_vs_request_round (the lobby).
 *   --versus-lobby       the online versus session process (docs/versus-online.md): the boot of --versus-online, the Versus tab's
 *                        Host / Join panel first; the Versus tab's Start online versus restarts the program with it.
 *   --vs-auto <file>     test hook: a scripted online versus player (role, rules, team, ...; tools/vs_online_test.py).
 *   --selftest-versus    the versus determinism soak (port_selftest_versus.c): an AI-against-AI best of 3, unpaced and muted;
 *                        the exit status says whether it passed.
 *   --help, --version    print the options (or the version) and exit before anything else: no settings, no disc, no dialog, no window.
 *   --audio-wav <path>   write the mixed sound of the sound driver to a WAV file (same as PORT_AUDIO_WAV=<path>; 32 kHz
 *                        stereo, 16 bit; valid at any point of the run, also with PORT_TURBO=1 and --mute).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <aurora/aurora.h>
#include <aurora/dvd.h>
#include <aurora/main.h> /* `#define main aurora_main`: Aurora's own main() calls this one after SDL setup */
#include <dolphin/os.h>
#include <SDL3/SDL_messagebox.h>

#include "crash_handler.h"
#include "port_audio.h"
#include "port_debug.h"
#include "port_debug_menu.h"
#include "port_autoplay.h"
#include "port_card.h"
#include "port_data_tables.h"
#include "port_disc.h"
#include "effect_modules.h"
#include "port_display.h"
#include "port_fastfwd.h"
#include "port_flight.h"
#include "port_framegen.h"
#include "port_input.h"
#include "port_loop.h"
#include "port_menu.h"
#include "port_menu_sound.h"
#include "port_mission_select.h"
#include "port_manifest.h"
#include "port_mods.h"
#include "port_mods_data.h"
#include "port_dol_data.h"
#include "port_mouse.h"
#include "port_paths.h"
#include "port_pipeline_seed.h"
#include "port_shadermsg.h"
#include "port_test_window.h"
#include "port_cardjump.h"
#include "port_net_game.h"
#include "port_settings.h"
#include "port_versus.h"
#include "port_vs_online.h"
#include "port_vs_replay.h"
#include "port_vs_view.h"
#include "port_relaunch.h"
#include "win_console.h"

#if __has_include("port_version.h")
#include "port_version.h"
#endif
#ifndef PORT_VERSION_STRING
#define PORT_VERSION_STRING "unknown"
#endif

/* Sets a setting for this run only (a command-line flag): not written to the settings file. Prints the reason and
 * returns 0 when the value is not accepted. */
static int set_cli(const char* key, const char* text)
{
    char err[200];

    if (!port_settings_set_text(key, text, PORT_SETTING_FROM_CLI, err, (int)sizeof(err))) {
        fprintf(stderr, "%s\n", err);
        return 0;
    }
    return 1;
}

static void set_cli_int(const char* key, int value)
{
    char text[32];

    snprintf(text, sizeof(text), "%d", value);
    set_cli(key, text);
}

static void port_log(AuroraLogLevel level, const char* module, const char* message, unsigned int len)
{
    static const char* const names[] = { "DEBUG", "INFO", "WARNING", "ERROR", "FATAL" };
    FILE* out = level >= LOG_ERROR ? stderr : stdout;
    char line[256];

    (void)len;
    snprintf(line, sizeof(line), "[%s: %s;%s]", names[level], module, message);
    port_crash_log_line(line); /* the crash report's recent log (crash_handler.c) */
    port_pipeline_seed_note(module, message); /* Aurora's word on the starter pipeline cache, for the self test (pipeline-seed.md) */
    fprintf(out, "[%s: %s;%s]\n", names[level], module, message);
    if (level == LOG_FATAL) {
        fflush(out);
        abort();
    }
}

static void parse_shots(PortRunOptions* opt, const char* list)
{
    const char* p = list;

    while (*p != '\0' && opt->shot_count < PORT_MAX_SHOTS) {
        char* end;
        long v = strtol(p, &end, 10);

        if (end == p) {
            break;
        }
        opt->shot_frames[opt->shot_count++] = (int)v;
        p = *end == ',' ? end + 1 : end;
    }
}

/* --help: the options of the comment at the top of this file, short. Printed before anything else runs (no settings, no disc, no window). */
static const char k_usage[] =
    "Usage: yugioh_fk [options]\n"
    "\n"
    "Yu-Gi-Oh! The Falsebound Kingdom for the PC. It needs your own disc image of the USA version (GYFEA4).\n"
    "None of the options is needed for a normal run. Every setting of the settings file can also be given with --set.\n"
    "\n"
    "Playing:\n"
    "  --disc <path>          the disc image (else YUGIOH_DISC, the setting disc.path, then a file dialog)\n"
    "  --set key=value        any setting of yugioh_fk.ini, for this run only (not written to the file)\n"
    "  --no-mods              run without mods\n"
    "  --verify-disc          hash the disc image, compare it with the retail disc and exit (no window, no dialog)\n"
    "  --dump-data <dir>      write the disc's tables and text as mod files (and what the installed mods add) and exit\n"
    "\n"
    "Files (by default everything is in the program's folder; see --print-paths):\n"
    "  --data-dir <dir>       keep everything the game writes in this folder instead (PORT_DATA_DIR; created if missing)\n"
    "  --settings <path>      the settings file (default yugioh_fk.ini in the game's folder)\n"
    "  --mods-dir <dir>       the mods folder (default mods)\n"
    "  --card-dir <dir>       the memory card folder (default user)\n"
    "  --cache-dir <dir>      the shader cache folder (default cache; PORT_CACHE_DIR)\n"
    "  --print-paths          print the mode and every folder and file the game would use, then exit (creates nothing)\n"
    "\n"
    "Display and sound:\n"
    "  --windowed, --fullscreen   a window, or borderless fullscreen\n"
    "  --window WxH           the window's size\n"
    "  --window-pos X,Y       the window's position (PORT_WINDOW_POS)\n"
    "  --aspect 4:3|wide|stretch  pillarbox, widescreen or stretched\n"
    "  --hud-anchor edges|center  the HUD in widescreen\n"
    "  --gpu-backend auto|d3d12|vulkan|d3d11  the graphics API tried first\n"
    "  --mute                 no sound\n"
    "  --mouse, --no-mouse    the experimental mouse on or off\n"
    "\n"
    "Testing:\n"
    "  --minimized            start with the window minimized, without taking the focus (PORT_WINDOW_MINIMIZED=1)\n"
    "  --offscreen            start with the window beyond the desktop's right edge (PORT_WINDOW_MINIMIZED=offscreen)\n"
    "  --selftest             run the self test and exit\n"
    "  --selftest-versus      the versus determinism soak (an AI best of 3, unpaced) and exit\n"
    "  --frames <n>           stop after n game frames (30 a second)\n"
    "  --seconds <s>          stop after s seconds\n"
    "  --log-every <n>        a status line every n game frames (default 60, 0 = never)\n"
    "  --start-mission <m>    start mission y05, s12, j03 ... from the title (checked once the disc is read)\n"
    "  --start-battle <a>     start a battle on arena <a> from the title (checked once the disc and the mods are read)\n"
    "  --autoplay             the bot plays (pressing through menus and battles)\n"
    "  --input-script <s>     scripted pad input, FRAME:INPUTS[/HOLD],...\n"
    "  --scripted-clamp sdk|aurora  the stick clamp of scripted input\n"
    "  --settings-script <s>  settings changed at game frames, FRAME:key=value,...\n"
    "  --menu-script <s>      the settings menu driven at game frames, FRAME:op[=arg],...\n"
    "  --shot-dir <dir>       the folder of --shot's screenshots\n"
    "  --shot <f,...>         screenshots at these game frames\n"
    "  --audio-wav <path>     write the game's sound to a WAV file\n"
    "  --movie-file <path>    the cut-scene movie file to play (PORT_MOVIE_FILE)\n"
    "  --effects c|stub       the decompiled effects (default) or none\n"
    "\n"
    "Developer:\n"
    "  --developer            show the settings menu's Developer tab\n"
    "  --debug-menu           start in the game's own debug menu\n"
    "  --debug-clear          clear the screen to blue instead of black\n"
    "  --debug-prims          draw test rectangles through the game's prim functions\n"
    "  --debug-models         cycle through every monster model\n"
    "  --skip-prim-flush      draw no prims\n"
    "  --skip-text            skip the \"now loading\" text\n"
    "  --framegen-offline <args>  re-pair a flight recording (first option only; --ticks, --no-inst), no window\n"
    "\n"
    "Versus:\n"
    "  --versus <file>        a local versus series from a session file\n"
    "  --versus-online <file> the online session process with a session file\n"
    "  --versus-lobby         the online versus session process (Host / Join)\n"
    "  --vs-auto <file>       a scripted online versus player (test hook)\n"
    "  --replay <file>        play a versus replay;  --replay-quit  exit at its end;  --replay-shots <dir>  its screenshots\n"
    "  --net-host <port>, --net-join <addr:port>, --net-code <c>, --net-name <n>, --net-bind <addr>, --net-delay <1-8>,\n"
    "  --net-timeout <ms>, --net-stall-timeout <ms>, --net-sim lat=,jitter=,loss=, --net-log <f>, --net-report <f>,\n"
    "  --net-test-desync <tick>   online versus test hooks: two programs in lockstep from the first tick\n"
    "\n"
    "  --help, -h             this text\n"
    "  --version              the program's version\n";

/* --help, -h, -?, /? and --version print and exit at once: before the settings, the disc (no dialog can open) and the window. */
static int print_and_exit(int argc, char* argv[])
{
    int i;

    for (i = 1; i < argc; i++) {
        const char* a = argv[i];

        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0 || strcmp(a, "-?") == 0 || strcmp(a, "/?") == 0) {
            printf("%s", k_usage);
            return 1;
        }
        if (strcmp(a, "--version") == 0) {
            printf("yugioh_fk %s\n", PORT_VERSION_STRING);
            return 1;
        }
        if ((strcmp(a, "--disc") == 0 || strcmp(a, "--settings") == 0 || strcmp(a, "--set") == 0 || strcmp(a, "--data-dir") == 0 ||
             strcmp(a, "--cache-dir") == 0 || strcmp(a, "--card-dir") == 0 || strcmp(a, "--mods-dir") == 0) &&
            i + 1 < argc) {
            i++; /* a value, even one that reads like an option */
        }
    }
    return 0;
}

/* --data-dir and --cache-dir (read before anything else: the crash handler and the settings file's place depend on them); returns 1 when
 * --print-paths is among the options. */
static int scan_path_flags(int argc, char* argv[])
{
    int i, print = 0;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--data-dir") == 0 && i + 1 < argc) {
            port_paths_set_data_dir(argv[++i]);
        } else if (strcmp(argv[i], "--cache-dir") == 0 && i + 1 < argc) {
            port_paths_set_cache_dir(argv[++i]);
        } else if (strcmp(argv[i], "--print-paths") == 0) {
            print = 1;
        } else if ((strcmp(argv[i], "--disc") == 0 || strcmp(argv[i], "--settings") == 0 || strcmp(argv[i], "--set") == 0) && i + 1 < argc) {
            i++;
        }
    }
    return print;
}

/* Every setting of the store, in the order of the settings menu's tabs. */
static void define_all_settings(void)
{
    port_display_define_settings();
    port_shadermsg_define_settings();
    port_cardjump_define_settings();
    port_framegen_define_settings();
    port_card_define_settings();
    port_audio_define_settings();
    port_menu_sound_define_settings(); /* the settings menu's sounds (Audio) */
    port_input_define_settings();
    port_mouse_define_settings();
    port_ff_define_settings();
    port_menu_define_settings();
    port_flight_define_settings();
    port_mods_define_settings();
    port_effects_define_settings();
    port_debug_menu_define_settings();
    port_disc_define_settings();
    port_vso_define_settings(); /* online versus: the name, the port, the input delay */
    port_vs_replay_define_settings(); /* online versus replays: how many are kept */
    port_vs_view_define_settings(); /* online versus: how the battle looks (OV6) */
}

/* --print-paths: the mode and every folder and file in force (the settings file, the flags and PORT_* variables applied), then exit 0.
 * Nothing is created: no folder, no settings file, no window. For launchers and tests. */
static int print_paths_main(int argc, char* argv[])
{
    const char* user;
    const char* screens;
    int i;

    define_all_settings();
    for (i = 1; i + 1 < argc; i++) {
        if (strcmp(argv[i], "--settings") == 0) {
            port_settings_set_path(argv[i + 1]);
        }
    }
    port_settings_load();
    port_settings_apply_env();
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--card-dir") == 0 && i + 1 < argc) {
            set_cli("card.dir", argv[++i]);
        } else if (strcmp(argv[i], "--mods-dir") == 0 && i + 1 < argc) {
            set_cli("mods.dir", argv[++i]);
        } else if (strcmp(argv[i], "--set") == 0 && i + 1 < argc) {
            char kv[600];
            char* eq;

            snprintf(kv, sizeof(kv), "%s", argv[++i]);
            eq = strchr(kv, '=');
            if (eq != NULL) {
                *eq = '\0';
                set_cli(kv, eq + 1);
            }
        } else if ((strcmp(argv[i], "--disc") == 0 || strcmp(argv[i], "--settings") == 0 || strcmp(argv[i], "--data-dir") == 0 ||
                    strcmp(argv[i], "--cache-dir") == 0) &&
                   i + 1 < argc) {
            i++;
        }
    }
    user = port_card_user_folder();
    screens = port_settings_get_string("dev.screenshot_dir");

    printf("mode: %s (%s)\n", port_paths_mode_name(),
           port_paths_mode() == PORT_PATHS_PORTABLE   ? "everything in the program's folder"
           : port_paths_mode() == PORT_PATHS_DATA_DIR ? "everything in the --data-dir folder"
                                                      : "the program's folder cannot be written: the per-user folder");
    printf("program: %s\n", port_paths_exe_dir());
    printf("root: %s\n", port_paths_base());
    printf("settings: %s\n", port_settings_path());
    printf("mods: %s\n", port_mods_ui_dir());
    printf("user: %s\n", user);
    if (user[0] != '\0' && user[strlen(user) - 1] == '\\') {
        printf("saves: %sUSA\\Card A\n", user); /* Aurora's GCI folder of slot A (port_card.h) */
    } else {
        printf("saves: %s%sUSA/Card A\n", user, user[0] != '\0' && user[strlen(user) - 1] != '/' ? "/" : "");
    }
    printf("cache: %s\n", port_paths_cache_dir());
    printf("disc hash cache: %s\n", port_manifest_cache_path());
    printf("crash: %s\n", getenv("PORT_CRASH_DIR") != NULL && getenv("PORT_CRASH_DIR")[0] != '\0' ? getenv("PORT_CRASH_DIR")
                                                                                                    : port_paths_crash_dir());
    printf("replays: %s\n", port_vs_replay_dir());
    if (screens != NULL && screens[0] != '\0') {
        printf("screenshots: %s\n", screens);
        printf("flight: %s%sflight\n", screens, screens[strlen(screens) - 1] == '/' || screens[strlen(screens) - 1] == '\\' ? "" : "/");
    } else {
        printf("screenshots: %sscreenshots\n", port_paths_files_root());
        printf("flight: %sflight\n", port_paths_files_root());
    }
    return 0;
}

/* --dump-data and --verify-disc: no window, no dialog; the disc in the usual order without the dialog (port_disc.h). */
static int tool_main(int argc, char* argv[])
{
    const char* cli = NULL;
    const char* dump = NULL;
    const char* mods_dir = NULL;
    const char* image;
    PortDiscSource src;
    int verify = 0, no_mods = 0, i;
    char msg[1600];

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--disc") == 0 && i + 1 < argc) {
            cli = argv[++i];
        } else if (strcmp(argv[i], "--settings") == 0 && i + 1 < argc) {
            port_settings_set_path(argv[++i]);
        } else if (strcmp(argv[i], "--dump-data") == 0 && i + 1 < argc) {
            dump = argv[++i];
        } else if (strcmp(argv[i], "--verify-disc") == 0) {
            verify = 1;
        } else if (strcmp(argv[i], "--mods-dir") == 0 && i + 1 < argc) {
            mods_dir = argv[++i];
        } else if (strcmp(argv[i], "--no-mods") == 0) {
            no_mods = 1;
        }
    }
    port_disc_define_settings();
    port_mods_define_settings();
    port_settings_load();
    port_settings_apply_env();
    if (mods_dir != NULL && !set_cli("mods.dir", mods_dir)) {
        return 2;
    }
    if (no_mods || (getenv("PORT_MODS") != NULL && strcmp(getenv("PORT_MODS"), "0") == 0)) {
        set_cli("mods.enabled", "false");
    }
    image = port_disc_tool_path(cli, getenv("YUGIOH_DISC"), &src);
    if (image == NULL) {
        fprintf(stderr, "Cannot open the game disc image. %s needs --disc <GYFEA4 image> (or YUGIOH_DISC, or disc.path in %s): the program "
                        "has no game data of its own.\n",
                dump != NULL ? "--dump-data" : "--verify-disc", port_settings_path());
        return 1;
    }
    printf("[disc] %s (from %s)\n", image, port_disc_source_name(src));
    if (verify) {
        PortDiscVerify v;
        char id[6], title[65];

        if (!port_disc_read_id(image, id, title, msg, sizeof(msg))) {
            fprintf(stderr, "%s\n", msg);
            return 1;
        }
        printf("[disc] header: %.6s%s\n", id, port_disc_check_id(id, title, msg, sizeof(msg)) ? " (the USA version)" : "");
        if (msg[0] != '\0') {
            printf("[disc] %s\n", msg);
        }
        i = port_disc_verify_run(image, &v);
        if (i == PORT_DISC_VERIFY_MATCH || i == PORT_DISC_VERIFY_DIFFERS) {
            /* the versus manifest's disc line comes from the same pass: cached, so the first online game need not read the disc */
            printf("[disc] SHA-256 %s (%llu bytes)\n", v.sha256, (unsigned long long)v.done);
            port_manifest_disc_cache_store(image, port_manifest_cache_path(), v.sha256, v.sha1, v.done, i == PORT_DISC_VERIFY_MATCH);
        }
        switch (i) {
        case PORT_DISC_VERIFY_MATCH: printf("[disc] verify: MATCH: %s\n", v.msg); return 0;
        case PORT_DISC_VERIFY_DIFFERS: printf("[disc] verify: DIFFERS: %s\n", v.msg); return 3;
        default: fprintf(stderr, "[disc] verify: ERROR: %s\n", v.msg); return 1;
        }
    }
    /* the tables and the text bank of the image's main.dol (docs/dol-data.md) */
    if (!port_disc_open(image, msg, sizeof(msg))) {
        fprintf(stderr, "%s\n", msg);
        return 1;
    }
    i = port_moddata_dump_dir(dump); /* the disc's own tables, before any mod is installed */
    if (i > 0) {
        /* then what the installed mods add (new missions, new stages): new_content.toml (with --no-mods or none installed it says so) */
        port_mods_init(0);
        if (port_moddata_dump_new(dump) > 0) {
            i++;
        }
        port_mods_shutdown();
    }
    aurora_dvd_close();
    printf("[mods] wrote %d file(s) to %s\n", i, dump);
    return i > 0 ? 0 : 1;
}

int main(int argc, char* argv[])
{
    AuroraConfig config = { 0 };
    PortRunOptions opt = { 0 };
    const char* disc_cli = NULL;
    const char* disc_env = getenv("YUGIOH_DISC");
    const char* start_mission_env = NULL;
    const char* start_mission_cli = NULL;
    const char* start_battle_env = NULL;
    const char* start_battle_cli = NULL;
    const char* versus_file = NULL; /* --versus / --versus-online */
    int relaunch_status;
    int versus_online = 0;
    int versus_soak = 0;            /* --selftest-versus */
    const char* window_pos = getenv("PORT_WINDOW_POS");
    const char* input_script = NULL;
    const char* audio_wav = NULL;
    int mute = 0;
    int i, code;

    port_attach_console();
    setvbuf(stdout, NULL, _IONBF, 0);
    if (print_and_exit(argc, argv)) {
        return 0;
    }
    if (argc >= 2 && strcmp(argv[1], "--framegen-offline") == 0) {
        return port_framegen_offline_main(argc - 2, argv + 2); /* re-pairs a flight recording, no window, no disc (docs/frame-rate.md) */
    }
    if (scan_path_flags(argc, argv)) {
        return print_paths_main(argc, argv);
    }
    {
        char err[1300];

        if (!port_paths_prepare(err, (int)sizeof(err))) { /* the --data-dir folder (or the per-user folder) is made here */
            const char* nobox = getenv("PORT_NO_MESSAGE_BOX");

            fprintf(stderr, "%s\n", err);
            if (!(nobox != NULL && strcmp(nobox, "0") != 0)) {
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, PORT_APP_NAME, err, NULL);
            }
            return 1;
        }
    }
    for (i = 1; i < argc; i++) {
        if ((strcmp(argv[i], "--dump-data") == 0 && i + 1 < argc) || strcmp(argv[i], "--verify-disc") == 0) {
            return tool_main(argc, argv);
        }
    }
    port_install_crash_handler();
    port_crash_set_version(PORT_VERSION_STRING); /* here, not only in the menu: a report from Aurora's start-up names the build too */
    port_crash_set_phase("reading the settings and the command line");
    opt.log_every = 60;

    /* Settings: defaults, then the file, then PORT_* variables, then the flags below (each overrides the one before). */
    define_all_settings();
    port_relaunch_init(argc, argv);
    for (i = 1; i + 1 < argc; i++) {
        if (strcmp(argv[i], "--settings") == 0) {
            port_settings_set_path(argv[i + 1]);
        }
    }
    port_settings_load();
    port_settings_apply_env();
    printf("[paths] %s: folder %s, settings %s, cache %s, crash reports %s\n",
           port_paths_mode() == PORT_PATHS_PORTABLE   ? "portable (the executable's folder)"
           : port_paths_mode() == PORT_PATHS_DATA_DIR ? "data folder (--data-dir)"
                                                      : "the executable's folder cannot be written: per-user folder",
           port_paths_base(), port_settings_path(), port_paths_cache_dir(), port_crash_report_dir());
    {
        const char* start_env = getenv("PORT_START_MISSION"); /* the same as --start-mission; checked once the disc's tables are read */

        if (start_env != NULL && start_env[0] != '\0') {
            start_mission_env = start_env;
        }
        start_env = getenv("PORT_START_BATTLE"); /* the same as --start-battle */
        if (start_env != NULL && start_env[0] != '\0') {
            start_battle_env = start_env;
        }
    }
    {
        const char* mods_env = getenv("PORT_MODS"); /* PORT_MODS=0: no mods for this run (the key's own variable is PORT_MODS_ENABLED) */

        if (mods_env != NULL && strcmp(mods_env, "0") == 0) {
            char err[200];

            port_settings_set_text("mods.enabled", "false", PORT_SETTING_FROM_ENV, err, (int)sizeof(err));
        }
    }
    {
        const char* mouse_env = getenv("PORT_MOUSE"); /* PORT_MOUSE=0 / 1: no mouse / the (experimental) mouse for this run (the key's own variable is PORT_MOUSE_ENABLED) */

        if (mouse_env != NULL && (strcmp(mouse_env, "0") == 0 || strcmp(mouse_env, "1") == 0)) {
            char err[200];

            port_settings_set_text("mouse.enabled", mouse_env[0] == '1' ? "true" : "false", PORT_SETTING_FROM_ENV, err, (int)sizeof(err));
        }
    }
    {
        const char* dm_env = getenv("PORT_DEBUG_MENU"); /* PORT_DEBUG_MENU=1 / 0 (the key's own variable is PORT_DEV_DEBUG_MENU_BOOT) */

        if (dm_env != NULL && (strcmp(dm_env, "0") == 0 || strcmp(dm_env, "1") == 0)) {
            char err[200];

            port_settings_set_text("dev.debug_menu_boot", dm_env[0] == '1' ? "true" : "false", PORT_SETTING_FROM_ENV, err, (int)sizeof(err));
        }
    }
    {
        const char* fx_env = getenv("PORT_EFFECTS"); /* PORT_EFFECTS=c|stub (the key's own variable is PORT_EFFECTS_MODE) */

        if (fx_env != NULL && fx_env[0] != '\0') {
            char err[200];

            if (!port_settings_set_text("effects.mode", fx_env, PORT_SETTING_FROM_ENV, err, (int)sizeof(err))) {
                fprintf(stderr, "%s\n", err);
            }
        }
    }

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--disc") == 0 && i + 1 < argc) {
            disc_cli = argv[++i];
        } else if (strcmp(argv[i], "--developer") == 0) {
            port_developer_set_mode(1);
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            opt.max_frames = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--seconds") == 0 && i + 1 < argc) {
            opt.max_seconds = atof(argv[++i]);
        } else if (strcmp(argv[i], "--log-every") == 0 && i + 1 < argc) {
            opt.log_every = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--shot-dir") == 0 && i + 1 < argc) {
            opt.shot_dir = argv[++i];
        } else if (strcmp(argv[i], "--debug-clear") == 0) {
            opt.debug_clear = 1;
        } else if (strcmp(argv[i], "--selftest") == 0) {
            opt.selftest = 1;
            port_developer_set_mode(1); /* the self test checks the Developer tab too (port_selftest_menu.c, port_selftest_startup.c) */
        } else if (strcmp(argv[i], "--input-script") == 0 && i + 1 < argc) {
            input_script = argv[++i];
        } else if (strcmp(argv[i], "--scripted-clamp") == 0 && i + 1 < argc) {
            const char* v = argv[++i];

            if (strcmp(v, "sdk") != 0 && strcmp(v, "aurora") != 0) {
                fprintf(stderr, "--scripted-clamp: expected sdk or aurora, got \"%s\"\n", v);
                return 2;
            }
            port_input_set_scripted_clamp(strcmp(v, "sdk") == 0);
        } else if (strcmp(argv[i], "--skip-prim-flush") == 0) {
            opt.skip_prim_flush = 1;
        } else if (strcmp(argv[i], "--debug-prims") == 0) {
            opt.debug_prims = 1;
        } else if (strcmp(argv[i], "--debug-models") == 0) {
            opt.debug_models = 1;
        } else if (strcmp(argv[i], "--skip-text") == 0) {
            opt.skip_text = 1;
        } else if (strcmp(argv[i], "--autoplay") == 0) {
            port_autoplay_enable();
        } else if (strcmp(argv[i], "--movie-file") == 0 && i + 1 < argc) {
            opt.movie_file = argv[++i];
        } else if (strcmp(argv[i], "--mute") == 0) {
            mute = 1;
        } else if (strcmp(argv[i], "--audio-wav") == 0 && i + 1 < argc) {
            audio_wav = argv[++i];
        } else if (strcmp(argv[i], "--shot") == 0 && i + 1 < argc) {
            parse_shots(&opt, argv[++i]);
        } else if (strcmp(argv[i], "--window-pos") == 0 && i + 1 < argc) {
            window_pos = argv[++i];
        } else if (strcmp(argv[i], "--minimized") == 0) {
            port_test_window_set_mode(PORT_TEST_WINDOW_MINIMIZED);
        } else if (strcmp(argv[i], "--offscreen") == 0) {
            port_test_window_set_mode(PORT_TEST_WINDOW_OFFSCREEN);
        } else if (strcmp(argv[i], "--window") == 0 && i + 1 < argc) {
            int w, h;

            if (sscanf(argv[++i], "%dx%d", &w, &h) != 2 || w < 640 || h < 480) {
                fprintf(stderr, "bad window size '%s' (expected WxH, at least 640x480)\n", argv[i]);
                return 2;
            }
            set_cli_int("display.width", w);
            set_cli_int("display.height", h);
        } else if (strcmp(argv[i], "--fullscreen") == 0) {
            set_cli("display.fullscreen", "true");
        } else if (strcmp(argv[i], "--windowed") == 0) {
            set_cli("display.fullscreen", "false");
        } else if (strcmp(argv[i], "--aspect") == 0 && i + 1 < argc) {
            if (!set_cli("display.aspect", argv[++i])) {
                return 2;
            }
        } else if (strcmp(argv[i], "--card-dir") == 0 && i + 1 < argc) {
            if (!set_cli("card.dir", argv[++i])) {
                return 2;
            }
        } else if (strcmp(argv[i], "--start-mission") == 0 && i + 1 < argc) {
            start_mission_cli = argv[++i]; /* checked once the disc's tables are read (the mission counts come from the disc) */
        } else if ((strcmp(argv[i], "--versus") == 0 || strcmp(argv[i], "--versus-online") == 0) && i + 1 < argc) {
            versus_online = argv[i][8] == '-';
            versus_file = argv[++i]; /* read once the disc's tables and the mods are in (the validator needs them) */
        } else if (strcmp(argv[i], "--selftest-versus") == 0) {
            versus_soak = 1;
            mute = 1;
#ifdef _WIN32
            _putenv_s("PORT_TURBO", "1"); /* unpaced: the soak's ticks are the same as paced ones (sdk_vi.c) */
#else
            setenv("PORT_TURBO", "1", 1);
#endif
        } else if (strcmp(argv[i], "--start-battle") == 0 && i + 1 < argc) {
            start_battle_cli = argv[++i]; /* checked once the mods are installed (an arena from 19 up exists only through a mod) */
        } else if (strcmp(argv[i], "--no-mods") == 0) {
            set_cli("mods.enabled", "false");
        } else if (strcmp(argv[i], "--no-mouse") == 0) {
            set_cli("mouse.enabled", "false");
        } else if (strcmp(argv[i], "--debug-menu") == 0) {
            set_cli("dev.debug_menu_boot", "true");
        } else if (strcmp(argv[i], "--mouse") == 0) {
            set_cli("mouse.enabled", "true");
        } else if (strcmp(argv[i], "--mods-dir") == 0 && i + 1 < argc) {
            if (!set_cli("mods.dir", argv[++i])) {
                return 2;
            }
        } else if (strcmp(argv[i], "--effects") == 0 && i + 1 < argc) {
            if (!set_cli("effects.mode", argv[++i])) {
                return 2;
            }
        } else if (strcmp(argv[i], "--gpu-backend") == 0 && i + 1 < argc) {
            if (!set_cli("graphics.backend", argv[++i])) {
                return 2;
            }
        } else if (strcmp(argv[i], "--hud-anchor") == 0 && i + 1 < argc) {
            if (!set_cli("display.hud_anchor", argv[++i])) {
                return 2;
            }
        } else if (strcmp(argv[i], "--set") == 0 && i + 1 < argc) {
            char* kv = argv[++i];
            char* eq = strchr(kv, '=');

            if (eq == NULL) {
                fprintf(stderr, "--set expects key=value\n");
                return 2;
            }
            *eq = '\0';
            if (!set_cli(kv, eq + 1)) {
                return 2;
            }
        } else if (strcmp(argv[i], "--settings-script") == 0 && i + 1 < argc) {
            char err[200];

            if (port_display_set_script(argv[++i], err, (int)sizeof(err)) != 0) {
                fprintf(stderr, "%s\n", err);
                return 2;
            }
        } else if (strcmp(argv[i], "--menu-script") == 0 && i + 1 < argc) {
            char err[200];

            if (port_menu_set_script(argv[++i], err, (int)sizeof(err)) != 0) {
                fprintf(stderr, "%s\n", err);
                return 2;
            }
        } else if ((strcmp(argv[i], "--settings") == 0 || strcmp(argv[i], "--data-dir") == 0 || strcmp(argv[i], "--cache-dir") == 0) &&
                   i + 1 < argc) {
            i++; /* read before the settings file was loaded */
        } else if (strncmp(argv[i], "--net-", 6) == 0) {
            if (port_net_game_parse_arg(argc, argv, &i) < 0) { /* online versus test hooks (port_net_game.c) */
                return 2;
            }
        } else if (strcmp(argv[i], "--versus-lobby") == 0 || strcmp(argv[i], "--vs-auto") == 0) {
            if (port_vso_parse_arg(argc, argv, &i) < 0) { /* the online versus session process (port_vs_online.c) */
                return 2;
            }
        } else if (strncmp(argv[i], "--replay", 8) == 0) {
            if (port_vs_replay_parse_arg(argc, argv, &i) < 0) { /* a replay's playback (port_vs_replay.c) */
                return 2;
            }
        }
    }
    port_net_game_set_build(PORT_VERSION_STRING); /* the handshake compares it */

    /* The self test runs unpaced and plays random data through the mixer: it never goes to the device (a dump still works). */
    if (opt.movie_file == NULL) {
        opt.movie_file = getenv("PORT_MOVIE_FILE");
    }
    port_audio_configure(mute || opt.selftest, audio_wav);

    config.appName = PORT_APP_NAME; /* names Aurora's per-user folder, which port_paths.c uses too */
    config.logCallback = port_log;
    config.logLevel = LOG_INFO;
    /* MEM1: 64 MB instead of the console's 24 MB. The game reserves its 0xD38000-byte arena at the bottom and HSD takes the rest as its
     * heap (HSD_OSInit), so the heap grows from about 8 MB to about 48 MB: room for the joint trees of props (docs/props.md: a base
     * building costs about 14 KB of heap per copy). Nothing addresses MEM1 by its size (boot-bringup.md). */
    config.mem1Size = 64u * 1024u * 1024u;
    config.mem2Size = ARAM_DEFAULT_SIZE; /* ARAM: the sound driver streams banks into it through ARQ */
    /* Window position in desktop coordinates ("X,Y"; a second monitor to the right of a 1920-wide primary starts
     * at X = 1920). --window-pos and PORT_WINDOW_POS override window.x / window.y of the settings. Without one, or
     * with a negative value, the system places the window. */
    if (window_pos != NULL) {
        int x, y;

        if (sscanf(window_pos, "%d,%d", &x, &y) == 2) {
            set_cli_int("window.x", x);
            set_cli_int("window.y", y);
        } else {
            fprintf(stderr, "bad window position '%s' (expected X,Y)\n", window_pos);
        }
    }
    port_display_configure_aurora(&config); /* window size, position and fullscreen from the settings */
    port_card_configure_aurora(&config);    /* card.dir: Aurora's user path, so that a test run never touches the real card */
    port_menu_configure_aurora(&config);    /* the ImGui init callback: font, theme and input flags of the settings menu */
    port_pipeline_seed_configure(&config);  /* PORT_PIPELINE_SEED=0: no starter pipeline cache (a test hook, pipeline-seed.md) */

    if (input_script != NULL) {
        char err[160];

        if (port_input_set_script(input_script, err, (int)sizeof(err)) != 0) {
            fprintf(stderr, "%s\n", err);
            return 2;
        }
        printf("[port] input script: %d events\n", port_input_script_events());
    }

    port_crash_set_phase("starting Aurora: window, graphics device and swapchain (Aurora, Dawn and the GPU driver; the only port "
                         "code here is the log callback and, at the end, the settings menu's ImGui setup)");
    aurora_initialize(argc, argv, &config);
    port_pipeline_wait_configure(); /* a frame waits for the pipelines its draws need (pipeline-seed.md) */
    port_crash_set_phase("starting the port's layers: display, input, mouse, settings menu, flight recorder");
    port_display_init();
    port_input_init(); /* PAD layer up, the bindings of the settings (default layout in input.md) on port 0 */
    port_mouse_init(); /* the mouse layer, just below the PAD layer (mouse.md) */
    port_mouse_set_hermetic(input_script != NULL || port_autoplay_active()); /* a scripted run takes only injected mouse events */
    port_menu_init();
    port_flight_init(); /* the flight recorder's GPU task (it records only when dev.flight_enabled is on) */

    /* The disc (docs/disc.md): --disc, YUGIOH_DISC, disc.path, then a file dialog. Each image is opened and checked: its header
     * (GYFEA4) and its game data (every table, the text bank, the font and the cut-scenes come from the disc's main.dol: the program has
     * none of its own, docs/dol-data.md). */
    port_crash_set_phase("opening the disc image and reading the game data from its main.dol");
    {
        const char* no_dialog = getenv("PORT_NO_DIALOG");
        int scripted = opt.selftest || versus_soak || input_script != NULL || port_autoplay_active() || opt.max_frames > 0 || opt.max_seconds > 0 ||
                       (no_dialog != NULL && strcmp(no_dialog, "0") != 0);
        PortDiscStart st;

        /* scripted runs and screenshot runs leave the shader message out (their pictures must not depend on the shader cache) */
        port_shadermsg_set_automated(scripted || opt.shot_count > 0 || getenv("PORT_FX_GALLERY") != NULL);
        st = port_disc_startup(disc_cli, disc_env, !scripted, aurora_get_window());

        if (st != PORT_DISC_START_OK) {
            /* the same teardown as a normal exit for what is already running: the flight recorder's collector thread must be
             * joined before the process exits (docs/crash-reports.md, "Exit paths") */
            port_crash_set_phase(st == PORT_DISC_START_CANCELLED ? "shutting down: no disc image was chosen"
                                                                 : "shutting down after the disc image could not be used");
            aurora_dvd_close();
            port_flight_shutdown();
            port_mouse_shutdown();
            port_menu_shutdown();
            aurora_shutdown();
            return st == PORT_DISC_START_CANCELLED ? 0 : 1;
        }
    }
    port_crash_set_phase("running the game: mods, OSInit, game_init, then the frame loop (the game frame says how far it got)");
    port_mods_init(opt.selftest); /* the overlay callbacks, and the mods folder unless this is the self test */
    /* --start-mission / PORT_START_MISSION: the mission counts are the disc's (R1, docs/dol-data.md), so the request is checked only
     * now that the accepted disc's tables are in the game's tables (port_mods_init -> port_data_tables_init), whichever source named the
     * disc and after any refused image. The environment's first, then the flag's (the flag wins), as before; the same messages and status 2. */
    {
        const char* specs[4] = { start_mission_env, start_mission_cli, start_battle_env, start_battle_cli };
        static const char* const env_names[4] = { "PORT_START_MISSION: ", "", "PORT_START_BATTLE: ", "" };
        int k;

        port_data_tables_init(); /* a no-op after port_mods_init */
        for (k = 0; k < 4; k++) {
            char err[300];
            int ok = 1;

            if (specs[k] != NULL) {
                ok = k < 2 ? port_ms_request_text(specs[k], err, sizeof(err)) : port_ms_battle_request_text(specs[k], err, sizeof(err));
            }
            if (!ok) {
                fprintf(stderr, "%s%s\n", env_names[k], err);
                port_crash_set_phase("shutting down after a --start-mission or --start-battle request that cannot be started");
                port_mods_shutdown();
                aurora_dvd_close();
                port_flight_shutdown();
                port_mouse_shutdown();
                port_menu_shutdown();
                aurora_shutdown();
                return 2;
            }
        }
    }
    /* --versus, --versus-online, --selftest-versus: the session is queued now that the tables and the mods are in, and the boot then
     * starts in the debug-menu root (port_debug_menu.c) */
    if (versus_file != NULL || versus_soak) {
        char err[300];
        int ok;

        if (versus_soak) {
            ok = port_selftest_versus_soak_begin();
            snprintf(err, sizeof(err), "--selftest-versus: the soak's session does not validate on this disc");
        } else {
            PortVsSession vs;

            ok = port_vs_session_load(versus_file, &vs, err, (int)sizeof(err)) && port_vs_begin(&vs, !versus_online, err, (int)sizeof(err));
        }
        if (!ok) {
            fprintf(stderr, "%s%s\n", versus_soak ? "" : "--versus: ", err);
            port_crash_set_phase("shutting down after a versus session that cannot be started");
            port_mods_shutdown();
            aurora_dvd_close();
            port_flight_shutdown();
            port_mouse_shutdown();
            port_menu_shutdown();
            aurora_shutdown();
            return 2;
        }
    }
    /* --versus-lobby: the online versus session process boots the same way, with the lobby's placeholder session */
    if (port_vso_cli_active()) {
        char err[300];

        if (versus_file != NULL || versus_soak || port_net_game_cli_active()) {
            fprintf(stderr, "--versus-lobby cannot be combined with --versus, --versus-online, --selftest-versus or --net-*\n");
            port_mods_shutdown();
            aurora_dvd_close();
            port_flight_shutdown();
            port_mouse_shutdown();
            port_menu_shutdown();
            aurora_shutdown();
            return 2;
        }
        if (!port_vso_begin_process(err, (int)sizeof(err))) {
            fprintf(stderr, "--versus-lobby: %s\n", err);
            port_crash_set_phase("shutting down after an online versus session that cannot be started");
            port_mods_shutdown();
            aurora_dvd_close();
            port_flight_shutdown();
            port_mouse_shutdown();
            port_menu_shutdown();
            aurora_shutdown();
            return 2;
        }
    }
    /* --replay <file>: a replay's playback boots as the session process does, without the network (port_vs_replay.c) */
    if (port_vs_replay_cli_active()) {
        char err[300];

        if (versus_file != NULL || versus_soak || port_net_game_cli_active() || port_vso_cli_active() ||
            !port_vs_replay_begin_process(err, (int)sizeof(err))) {
            fprintf(stderr, "--replay: %s\n",
                    port_vso_cli_active() || versus_file != NULL || versus_soak || port_net_game_cli_active()
                        ? "cannot be combined with --versus, --versus-online, --versus-lobby, --selftest-versus or --net-*"
                        : err);
            port_mods_shutdown();
            aurora_dvd_close();
            port_flight_shutdown();
            port_mouse_shutdown();
            port_menu_shutdown();
            aurora_shutdown();
            return 2;
        }
    }
    /* On the console the boot ROM has set up the arena before main(); Aurora does it in OSInit. */
    OSInit();

    code = port_run_game(&opt);
    if (code == 0) {
        code = port_vs_exit_status(); /* --selftest-versus: 1 when the soak failed */
    }
    if (code == 0) {
        code = port_vs_replay_exit_code(); /* --replay with --replay-quit: 4 when the playback differs, 2 when refused */
    }
    port_vs_replay_shutdown(); /* a recording's last record; the playback's cheat lock */
    port_crash_set_phase("shutting down after the game ended");
    port_flight_shutdown(); /* before the menu and Aurora: waits for the render thread */
    port_disc_shutdown();   /* a "Verify disc" still running */
    port_vso_shutdown();      /* online versus: the goodbye, the cheat lock */
    port_manifest_shutdown(); /* a versus game check still hashing */
    port_mouse_shutdown();
    port_menu_shutdown();
    port_mods_shutdown();
    if (!opt.selftest) {
        port_display_shutdown(); /* writes the settings file; the self test registers settings of its own and must not leave them in the player's file */
    }
    aurora_shutdown();
    /* online versus: the session process starts from here (the Versus tab's Start online versus), or the normal game again */
    relaunch_status = port_relaunch_run();
    if (code == 0 && relaunch_status != 0) {
        code = 1;
    }
    return code;
}
