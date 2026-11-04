/*
 * Display of the PC port: window, resolution, aspect ratio, widescreen projection and HUD anchoring.
 * See port_display.h and docs/display.md.
 */
#include "port_display.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <aurora/event.h>
#include <aurora/gfx.h>
#include <dolphin/gx.h>
#include <dolphin/vi.h>

#include "port_debug.h"
#include "port_display_gx.h"
#include "port_framegen.h"
#include "port_settings.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h> /* ShowWindow for --minimized */
#endif

/* ---- settings ---------------------------------------------------------------------------------------- */

static const char* const aspect_names[] = { "4:3", "wide", "stretch", NULL };
static const char* const anchor_names[] = { "edges", "center", NULL };
static const char* const resolution_names[] = { "window", "1x", "2x", "3x", "4x", NULL };
static const char* const filter_names[] = { "bilinear", "area", NULL };
static const char* const msaa_names[] = { "off", "2x", "4x", "8x", NULL };
static const char* const backend_names[] = { "auto", "d3d12", "vulkan", "d3d11", NULL };

static const PortSettingDef k_display_settings[] = {
    { "graphics.resolution", PORT_SETTING_ENUM, "Graphics", "Internal resolution", 0, 0, NULL, 0, 0, 0, 0, resolution_names,
      "window: the game renders at the size of the window (the default); 1x..4x: a fixed multiple of the game's 640x480 picture, "
      "scaled to the window (a pixelated or softer look, and less work for a slow GPU)" },
    { "graphics.filter", PORT_SETTING_ENUM, "Graphics", "Scaling filter", 0, 0, NULL, 0, 0, 0, 0, filter_names,
      "how a fixed internal resolution is scaled to the window; no effect with resolution = window" },
    { "graphics.vsync", PORT_SETTING_BOOL, "Graphics", "VSync", 0, 0, NULL, 0, 0, 0, 0, NULL,
      "wait for the display's refresh before presenting a frame (the game logic runs at 30 Hz either way); always on in fullscreen and when the frame rate is set to display" },
    { "graphics.msaa", PORT_SETTING_ENUM, "Graphics", "Anti-aliasing (MSAA)", 0, 0, NULL, 0, 0, 0, 0, msaa_names,
      "multisampling of the game's 3D and 2D drawing; read once when the game starts", PORT_SETTING_RESTART },
    { "graphics.backend", PORT_SETTING_ENUM, "Graphics", "Graphics API", 0, 0, NULL, 0, 0, 0, 0, backend_names,
      "auto: Direct3D 12 first, then Vulkan, then Direct3D 11, whichever starts; a fixed choice is tried first and falls back "
      "in that order if it does not start; read once when the game starts", PORT_SETTING_RESTART },
    { "display.aspect", PORT_SETTING_ENUM, "Display", "Aspect ratio", PORT_ASPECT_43, 0, NULL, 0, 0, 0, 0, aspect_names,
      "4:3 keeps the game's picture and centres it with black bars; wide shows more to the sides (3D widened, HUD "
      "anchored); stretch fills the window with the 4:3 picture" },
    { "display.hud_anchor", PORT_SETTING_ENUM, "Display", "HUD in widescreen", PORT_HUD_EDGES, 0, NULL, 0, 0, 0, 0,
      anchor_names, "edges: HUD elements stick to the screen edges; center: the HUD stays in the middle 4:3 area" },
    { "display.fullscreen", PORT_SETTING_BOOL, "Display", "Fullscreen (borderless)", 0, 0, NULL, 0, 0, 0, 0, NULL,
      "Alt+Enter or F11 toggles it while playing" },
    { "display.width", PORT_SETTING_INT, "Display", "Window width", 1280, 0, NULL, 640, 16384, 0, 0, NULL,
      "size of the window's drawing area when not fullscreen" },
    { "display.height", PORT_SETTING_INT, "Display", "Window height", 960, 0, NULL, 480, 16384, 0, 0, NULL, NULL },
    { "display.remember_window", PORT_SETTING_BOOL, "Display", "Remember window size and position", 1, 0, NULL, 0, 0, 0,
      0, NULL, "store the window's size and position when the game exits (unless a flag overrode them)" },
    { "window.x", PORT_SETTING_INT, "Display", "Window X", -1, 0, NULL, -32768, 32767, 0, 0, NULL,
      "-1 lets the system place the window" },
    { "window.y", PORT_SETTING_INT, "Display", "Window Y", -1, 0, NULL, -32768, 32767, 0, 0, NULL, NULL },
};

void port_display_define_settings(void)
{
    size_t i;

    for (i = 0; i < sizeof(k_display_settings) / sizeof(k_display_settings[0]); i++) {
        port_settings_define(&k_display_settings[i]);
    }
}

/* ---- state -------------------------------------------------------------------------------------------- */

typedef struct Display {
    unsigned generation;      /* settings generation the fields below were read at */
    PortAspect aspect;
    PortHudAnchor hud;
    int fullscreen;           /* the setting */
    int vsync, resolution, filter; /* graphics.* settings */
    int applied_vsync, applied_resolution, applied_filter; /* -1 until applied */
    int width, height;        /* windowed size from the setting */
    int applied_width, applied_height;
    int applied_fullscreen;
    int applied_aspect;       /* -1 until the first apply */
    int win_w, win_h;         /* last windowed client size reported by the window */
    int win_x, win_y;         /* last windowed position reported by the window */
    int have_win_pos;
} Display;

static Display g_d = { .applied_aspect = -1, .applied_vsync = -1, .applied_resolution = -1, .applied_filter = -1 };

PortAspect port_display_aspect(void)
{
    return g_d.aspect;
}

PortAspect port_display_test_set_aspect(PortAspect aspect)
{
    const PortAspect old = g_d.aspect;

    g_d.aspect = aspect;
    return old;
}

int port_display_vsync_active(void)
{
    return g_d.vsync != 0;
}

float port_display_refresh_hz(void)
{
    static int forced = -1;
    static float forced_hz;
    SDL_Window* w;
    SDL_DisplayID id;
    const SDL_DisplayMode* mode;

    if (forced < 0) {
        const char* v = getenv("PORT_DISPLAY_HZ");

        forced_hz = v != NULL ? (float)atof(v) : 0.0f;
        forced = forced_hz > 0.0f;
    }
    if (forced) {
        return forced_hz;
    }
    w = aurora_get_window();
    if (w == NULL) {
        return 0.0f;
    }
    id = SDL_GetDisplayForWindow(w);
    if (id == 0) {
        return 0.0f;
    }
    mode = SDL_GetCurrentDisplayMode(id);
    if (mode == NULL || mode->refresh_rate <= 0.0f) {
        mode = SDL_GetDesktopDisplayMode(id);
    }
    if (port_debug(PORT_DBG_TRACE_DISPLAY)) {
        static float last;

        if (mode != NULL && mode->refresh_rate != last) {
            last = mode->refresh_rate;
            printf("[display] refresh of display %u: %.3f Hz (%d/%d), mode %dx%d\n", (unsigned)id, (double)mode->refresh_rate,
                   (int)mode->refresh_rate_numerator, (int)mode->refresh_rate_denominator, mode->w, mode->h);
        }
    }
    return mode != NULL && mode->refresh_rate > 0.0f ? mode->refresh_rate : 0.0f;
}

static void read_settings(void)
{
    g_d.generation = port_settings_generation();
    g_d.aspect = (PortAspect)port_settings_get_int("display.aspect");
    g_d.hud = (PortHudAnchor)port_settings_get_int("display.hud_anchor");
    g_d.fullscreen = port_settings_get_int("display.fullscreen");
    /* The frame rate "display" is paced by VSync. A fullscreen swapchain is always presented with VSync: without it Aurora picks the
     * Mailbox mode, and in fullscreen on Windows every present of that mode waited about 25 ms for a free frame (measured on a 59 Hz
     * monitor: the game thread blocked in aurora_begin_frame, the logic fell to 26 ticks per second; with VSync a present costs
     * 0.5 ms and the ticks stay at 30.0). docs/frame-rate.md, "Fullscreen and display pacing". */
    g_d.vsync = port_settings_get_int("graphics.vsync") || port_framegen_wants_vsync() || g_d.fullscreen;
    g_d.resolution = port_settings_get_int("graphics.resolution");
    g_d.filter = port_settings_get_int("graphics.filter");
    g_d.width = port_settings_get_int("display.width");
    g_d.height = port_settings_get_int("display.height");
}

/* The aspect of the window's drawing area in pixels (not of the content framebuffer, which Aurora fits to 4:3 in FIT). */
static float window_aspect(void)
{
    AuroraWindowSize size = aurora_get_window_size();

    return size.native_fb_height != 0 ? (float)size.native_fb_width / (float)size.native_fb_height : 4.0f / 3.0f;
}

/*
 * The viewport policy follows the aspect setting and the shape of the window:
 *   4:3      Aurora's FIT: the content framebuffer is the largest 4:3 rectangle in the window (native resolution, the bars
 *            are cleared by the present pass).
 *   wide     STRETCH when the window is wider than 4:3, so that the content framebuffer is the whole window and the logical
 *            640x480 rectangles are scaled to it in x and y separately; port_display_gx.c then corrects every projection
 *            and anchors the HUD. A window taller than 4:3 has nothing to widen: FIT.
 *   stretch  STRETCH with no correction: the 4:3 picture filled into the window (what the game does by itself).
 */
static void apply_policy(void)
{
    int stretch = g_d.aspect == PORT_ASPECT_STRETCH || (g_d.aspect == PORT_ASPECT_WIDE && window_aspect() > 4.0f / 3.0f + 0.01f);

    if (stretch == g_d.applied_aspect) {
        return;
    }
    AuroraSetViewportPolicy(stretch ? AURORA_VIEWPORT_STRETCH : AURORA_VIEWPORT_FIT);
    g_d.applied_aspect = stretch;
}

/* ---- start-up ----------------------------------------------------------------------------------------- */

static unsigned g_msaa_samples = 1; /* what Aurora was asked for at start (the setting applies on the next start) */

unsigned port_display_msaa_samples(void)
{
    return g_msaa_samples;
}

static int g_start_mode;       /* --minimized: 1, --offscreen: 2 */
static int g_minimize_x = -1; /* the requested position, the window's restored place while it starts beyond the desktop */
static int g_minimize_y = -1;

void port_display_request_start_mode(int mode)
{
    g_start_mode = mode;
}

/* 0 a normal start, 1 minimized, 2 beyond the right edge of the desktop; the flag wins over PORT_WINDOW_MINIMIZED=1|offscreen */
static int start_mode(void)
{
    const char* env = getenv("PORT_WINDOW_MINIMIZED");

    if (g_start_mode != 0) {
        return g_start_mode;
    }
    if (env != NULL && strcmp(env, "1") == 0) {
        return 1;
    }
    if (env != NULL && strcmp(env, "offscreen") == 0) {
        return 2;
    }
    return 0;
}

void port_display_configure_aurora(AuroraConfig* config)
{
    int x = port_settings_get_int("window.x");
    int y = port_settings_get_int("window.y");

    read_settings();
    config->windowWidth = (uint32_t)g_d.width;
    config->windowHeight = (uint32_t)g_d.height;
    config->startFullscreen = g_d.fullscreen != 0;
    config->windowPosX = x;
    config->windowPosY = y;
#ifdef _WIN32
    if (start_mode() != 0 && x >= 0 && y >= 0 && !g_d.fullscreen) {
        /* --minimized, --offscreen: made beyond the right edge of the desktop, so the second it is shown before start_minimized is
         * not seen (--offscreen stays there) */
        g_minimize_x = x;
        g_minimize_y = y;
        config->windowPosX = GetSystemMetrics(SM_XVIRTUALSCREEN) + GetSystemMetrics(SM_CXVIRTUALSCREEN) + 64;
    }
#endif
    config->vsync = g_d.vsync != 0;
    config->msaa = 1u << port_settings_get_int("graphics.msaa"); /* off, 2x, 4x, 8x: read once, the swapchain is made with it */
    g_msaa_samples = config->msaa;
    switch (port_settings_get_int("graphics.backend")) { /* Aurora falls back to its own order when this one does not start */
    case 1: config->desiredBackend = BACKEND_D3D12; break;
    case 2: config->desiredBackend = BACKEND_VULKAN; break;
    case 3: config->desiredBackend = BACKEND_D3D11; break;
    default: config->desiredBackend = BACKEND_AUTO; break;
    }
    {
        /* test hook: PORT_GPU_BACKEND_RAW=<AuroraBackend value> asks Aurora for any backend, also one this build cannot start
         * (OpenGL ES = 6), to exercise Aurora's fallback to the next backend after a failed start (display.md, "Graphics API") */
        const char* raw = getenv("PORT_GPU_BACKEND_RAW");

        if (raw != NULL && raw[0] != '\0') {
            config->desiredBackend = (AuroraBackend)atoi(raw);
        }
    }
    {
        /* test hook: PORT_ALLOW_CPU_ADAPTER=1 lets Aurora take a CPU device (Mesa's lavapipe for Vulkan, WARP for D3D12), which it
         * otherwise skips. Headless Linux runs under Xvfb have no other device; without it Aurora goes on to OpenGL ES on llvmpipe,
         * which crashes in Mesa while building the first pipeline (linux.md, 2026-10-31). */
        const char* cpu = getenv("PORT_ALLOW_CPU_ADAPTER");

        if (cpu != NULL && cpu[0] == '1') {
            config->allowCpuAdapter = true;
        }
    }
    g_d.applied_width = g_d.width;
    g_d.applied_height = g_d.height;
    g_d.applied_fullscreen = g_d.fullscreen;
    g_d.applied_vsync = g_d.vsync;
}

/* The graphics.* settings that Aurora takes live. */
static void apply_graphics(void)
{
    if (g_d.vsync != g_d.applied_vsync) {
        aurora_enable_vsync(g_d.vsync != 0);
        g_d.applied_vsync = g_d.vsync;
    }
    if (g_d.resolution != g_d.applied_resolution) {
        VISetFrameBufferScale(g_d.resolution == 0 ? 0.0f : (float)g_d.resolution); /* 0 = the size of the window */
        g_d.applied_resolution = g_d.resolution;
    }
    if (g_d.filter != g_d.applied_filter) {
        aurora_set_resampler(g_d.filter == 1 ? SAMPLER_AREA : SAMPLER_BILINEAR);
        g_d.applied_filter = g_d.filter;
    }
}

/* Test runs (docs/testing.md, "Minimized test windows"). Aurora creates the window hidden and shows it inside aurora_initialize (with
 * SW_SHOWNA under SDL_WINDOW_ACTIVATE_WHEN_SHOWN=0) and only then sets up its renderer, so the window is shown for about a second
 * before this runs. On Windows it is therefore created beyond the right edge of the desktop (port_display_configure_aurora) and
 * minimized here with SetWindowPlacement, which also puts its restored place back at the requested position, and SW_SHOWMINNOACTIVE:
 * SDL_MinimizeWindow uses SW_MINIMIZE, which activates the next window in the Z order (one of the user's own). The window keeps its
 * size, so the frames are drawn and presented as before; only the screenshots of the window (port_screenshot.c, PrintWindow) fail,
 * since the compositor keeps no picture of a minimized window. --offscreen leaves the window shown beyond the desktop instead, where
 * nobody sees it and the screenshots work. */
static void start_minimized(void)
{
    SDL_Window* w = aurora_get_window();
    int mode = start_mode();

    if (mode == 2) {
        printf("[display] window beyond the desktop at start (test run)\n");
        return;
    }
    if (mode != 1 || w == NULL) {
        return;
    }
#ifdef _WIN32
    {
        HWND hwnd = (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(w), SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
        WINDOWPLACEMENT wp;

        if (hwnd == NULL) {
            return;
        }
        memset(&wp, 0, sizeof(wp));
        wp.length = sizeof(wp);
        if (GetWindowPlacement(hwnd, &wp)) {
            if (g_minimize_x >= 0 && g_minimize_y >= 0) {
                LONG width = wp.rcNormalPosition.right - wp.rcNormalPosition.left;
                LONG height = wp.rcNormalPosition.bottom - wp.rcNormalPosition.top;
                POINT client = { 0, 0 };
                RECT outer;

                /* the requested position is the drawing area's corner (as SDL places it); the placement is the frame's */
                if (!ClientToScreen(hwnd, &client) || !GetWindowRect(hwnd, &outer)) {
                    client.x = outer.left = 0;
                    client.y = outer.top = 0;
                }
                wp.rcNormalPosition.left = g_minimize_x - (client.x - outer.left);
                wp.rcNormalPosition.top = g_minimize_y - (client.y - outer.top);
                wp.rcNormalPosition.right = wp.rcNormalPosition.left + width;
                wp.rcNormalPosition.bottom = wp.rcNormalPosition.top + height;
            }
            wp.flags = 0;
            wp.showCmd = SW_SHOWMINNOACTIVE;
            SetWindowPlacement(hwnd, &wp);
        } else {
            ShowWindow(hwnd, SW_SHOWMINNOACTIVE);
        }
    }
#else
    SDL_MinimizeWindow(w);
#endif
    printf("[display] window minimized at start (test run)\n");
}

void port_display_init(void)
{
    read_settings();
    apply_graphics();
    apply_policy();
    start_minimized();
}

/* ---- per frame ---------------------------------------------------------------------------------------- */

/* --settings-script "FRAME:key=value,...": a test hook that sets settings at game frames through the same setters a menu
 * uses (source USER, so the file would keep them; the test runs use a scratch file), to exercise the live paths without a
 * human: switching aspect modes, fullscreen and window sizes while the game runs. */
#define SCRIPT_MAX 64

typedef struct ScriptItem {
    int frame;
    char key[48];
    char value[48];
    int done;
} ScriptItem;

static ScriptItem g_script[SCRIPT_MAX];
static int g_script_count;

int port_display_set_script(const char* text, char* err, int errlen)
{
    const char* p = text;

    g_script_count = 0;
    while (*p != '\0') {
        char item[128];
        size_t n = strcspn(p, ",");
        char* colon;
        char* eq;
        ScriptItem* it;

        if (n >= sizeof(item) || g_script_count >= SCRIPT_MAX) {
            snprintf(err, (size_t)errlen, "settings script: item too long or too many items");
            return -1;
        }
        memcpy(item, p, n);
        item[n] = '\0';
        p += n + (p[n] == ',' ? 1 : 0);
        colon = strchr(item, ':');
        eq = colon != NULL ? strchr(colon, '=') : NULL;
        if (colon == NULL || eq == NULL || (size_t)(eq - colon) > sizeof(it->key)) {
            snprintf(err, (size_t)errlen, "settings script: '%s' is not FRAME:key=value", item);
            return -1;
        }
        it = &g_script[g_script_count++];
        it->frame = atoi(item);
        it->done = 0;
        snprintf(it->key, sizeof(it->key), "%.*s", (int)(eq - colon - 1), colon + 1);
        snprintf(it->value, sizeof(it->value), "%s", eq + 1);
    }
    return 0;
}

static void run_script(int game_frame)
{
    int i;

    for (i = 0; i < g_script_count; i++) {
        ScriptItem* it = &g_script[i];
        char err[160];

        if (!it->done && game_frame >= it->frame) {
            it->done = 1;
            if (port_settings_set_text(it->key, it->value, PORT_SETTING_FROM_USER, err, sizeof(err))) {
                printf("[display] frame %d: %s = %s\n", game_frame, it->key, it->value);
            } else {
                printf("[display] frame %d: %s\n", game_frame, err);
            }
        }
    }
}

void port_display_begin_frame(int game_frame)
{
    run_script(game_frame);
    if (port_settings_generation() != g_d.generation) {
        read_settings();
        if (g_d.fullscreen != g_d.applied_fullscreen) {
            VISetWindowFullscreen(g_d.fullscreen != 0);
            g_d.applied_fullscreen = g_d.fullscreen;
        }
        if (!g_d.fullscreen && (g_d.width != g_d.applied_width || g_d.height != g_d.applied_height)) {
            VISetWindowSize((uint32_t)g_d.width, (uint32_t)g_d.height);
            g_d.applied_width = g_d.width;
            g_d.applied_height = g_d.height;
        }
        apply_graphics();
    }
    apply_policy(); /* also when only the window changed shape */
    port_display_gx_frame(game_frame, g_d.aspect == PORT_ASPECT_WIDE, g_d.hud == PORT_HUD_EDGES);
}

void port_display_toggle_fullscreen(void)
{
    port_settings_set_int("display.fullscreen", !port_settings_get_int("display.fullscreen"));
}

void port_display_handle_event(const struct AuroraEvent* event)
{
    switch (event->type) {
    case AURORA_WINDOW_RESIZED:
        if (port_debug(PORT_DBG_TRACE_DISPLAY)) {
            SDL_Window* w = aurora_get_window();
            SDL_DisplayID id = SDL_GetDisplayForWindow(w);
            SDL_Rect bounds = { 0, 0, 0, 0 };
            int wx = 0, wy = 0;

            SDL_GetDisplayBounds(id, &bounds);
            SDL_GetWindowPosition(w, &wx, &wy);
            printf("[display] window %dx%d (framebuffer %ux%u, native %ux%u) at %d,%d, fullscreen %d, display %u bounds %d,%d %dx%d\n",
                   (int)event->windowSize.width, (int)event->windowSize.height, event->windowSize.fb_width,
                   event->windowSize.fb_height, event->windowSize.native_fb_width, event->windowSize.native_fb_height, wx, wy,
                   VIGetWindowFullscreen() ? 1 : 0, (unsigned)id, bounds.x, bounds.y, bounds.w, bounds.h);
        }
        if (!VIGetWindowFullscreen() && !g_d.fullscreen) {
            g_d.win_w = (int)event->windowSize.width;
            g_d.win_h = (int)event->windowSize.height;
        }
        break;
    case AURORA_WINDOW_MOVED:
        if (!VIGetWindowFullscreen() && !g_d.fullscreen) {
            g_d.win_x = event->windowPos.x;
            g_d.win_y = event->windowPos.y;
            g_d.have_win_pos = 1;
        }
        break;
    case AURORA_SDL_EVENT:
        if (event->sdl.type == SDL_EVENT_KEY_DOWN && !event->sdl.key.repeat) {
            SDL_Keycode key = event->sdl.key.key;

            if (key == SDLK_F11 || (key == SDLK_RETURN && (event->sdl.key.mod & SDL_KMOD_ALT) != 0)) {
                port_display_toggle_fullscreen();
            }
        }
        break;
    default:
        break;
    }
}

static int overridden(const char* key)
{
    PortSettingSource src = port_settings_source(key);

    return src == PORT_SETTING_FROM_ENV || src == PORT_SETTING_FROM_CLI;
}

int port_display_remember_window(void)
{
    int changed = 0;

    if (VIGetWindowFullscreen() || g_d.fullscreen) {
        return 0;
    }
    if (g_d.win_w >= 640 && g_d.win_h >= 480 && !overridden("display.width") && !overridden("display.height")) {
        changed |= port_settings_set_int("display.width", g_d.win_w);
        changed |= port_settings_set_int("display.height", g_d.win_h);
    }
    if (g_d.have_win_pos && !overridden("window.x") && !overridden("window.y")) {
        changed |= port_settings_set_int("window.x", g_d.win_x);
        changed |= port_settings_set_int("window.y", g_d.win_y);
    }
    return changed;
}

void port_display_shutdown(void)
{
    if (port_settings_get_int("display.remember_window")) {
        port_display_remember_window();
    }
    if (port_settings_dirty()) {
        port_settings_save(); /* what the user changed in the game (the menu, Alt+Enter) is kept */
    }
}
