/*
 * Diagnostic switches of the PC port. See port_debug.h.
 */
#include "port_debug.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int g_port_debug_values[PORT_DBG_COUNT];
int g_port_debug_ready;

static const PortDebugSwitch k_switches[PORT_DBG_COUNT] = {
    [PORT_DBG_TRACE_DVD] = { "PORT_TRACE_DVD", "DVD lookups and TPL conversions", "file names that are not on the disc, TPL texture conversions", 0, 1 },
    [PORT_DBG_TRACE_MODEL] = { "PORT_TRACE_MODEL", "Model archive conversions", "each HSD model archive converted to host layout", 0, 1 },
    [PORT_DBG_TRACE_PRIM] = { "PORT_TRACE_PRIM", "2D prims (very noisy)", "every 2D prim before it goes to Aurora; for attributing a malformed command stream", 0, 1 },
    [PORT_DBG_TRACE_DISPLAY] = { "PORT_TRACE_DISPLAY", "Display changes", "window and framebuffer sizes, widescreen on and off, sub-viewports", 0, 1 },
    [PORT_DBG_TRACE_HUD_FLUSH] = { "PORT_TRACE_HUD_FLUSH", "HUD batches", "each deferred HUD batch and what flushed it (widescreen)", 0, 1 },
    [PORT_DBG_TRACE_BIGPRIMS] = { "PORT_TRACE_BIGPRIMS", "Screen-sized prims", "each distinct screen-sized or very wide prim, once", 0, 1 },
    [PORT_DBG_DEFER_HUD] = { "PORT_DEFER_HUD", "Defer the HUD pass in every mode", "a test of the deferral: the HUD is batched even without widescreen", 0, 1 },
    [PORT_DBG_GX_SYNC] = { "PORT_GX_SYNC", "Drain the GX stream after each phase", "names the phase that wrote a malformed command stream; slows the game", 0, 1 },
    [PORT_DBG_TRACE_EVT] = { "PORT_TRACE_EVT", "Event and mission scripts", "script positions and window texts whenever they change", 0, 1 },
    [PORT_DBG_TRACE_UI] = { "PORT_TRACE_UI", "Map menu state", "one line whenever the map menu state changes", 0, 1 },
    [PORT_DBG_TRACE_BATTLE] = { "PORT_TRACE_BATTLE", "Battle state", "one line whenever the battle state machine or a monster's HP changes", 0, 1 },
    [PORT_DBG_TRACE_MAP] = { "PORT_TRACE_MAP", "Map units, every N frames", "the units on the map every N game frames (0 = off)", 1, 600 },
    [PORT_DBG_TRACE_SND] = { "PORT_TRACE_SND", "Sound driver", "1: voice starts, reads and transfers; 2: also a state dump every 100 AX frames", 1, 2 },
    [PORT_DBG_TRACE_MODS] = { "PORT_TRACE_MODS", "Mod file hits", "every read served from a mod: whole-file opens and record overlaps", 0, 1 },
    [PORT_DBG_TRACE_EFFECTS] = { "PORT_TRACE_EFFECTS", "Effect modules", "1: module loads and unloads, effect starts and ends (kind, id, module name, C or stub, result); 2: also every tick", 1, 2 },
    [PORT_DBG_TRACE_HUD_ANCHOR] = { "PORT_TRACE_HUD_ANCHOR", "HUD anchor changes", "each HUD group whose anchor (left, centre, right) changed from one frame to the next, with its box and members (widescreen)", 0, 1 },
    [PORT_DBG_TRACE_MOUSE] = { "PORT_TRACE_MOUSE", "Mouse", "mouse buttons and the wheel, the pad values they become each tick, and the map pointer and menu items the pointer selects", 0, 1 },
};

static const PortDebugRestartSwitch k_restart[] = {
    { "PORT_TURBO", "run unpaced (no device audio): read when the sound and the clock start" },
    { "PORT_AUDIO", "0: no audio device (same as --mute)" },
    { "PORT_AUDIO_WAV", "write the mixed sound to a WAV file" },
    { "PORT_AUDIO_RATE_CONTROL", "0: leave the output's frequency ratio at 1 (diagnostic)" },
    { "PORT_GX3D_NOLIGHT", "light experiments (see lighting.md)" },
    { "PORT_GX3D_NOFOG", "1: no fog (every GXSetFog becomes GX_FOG_NONE; see lighting.md, night fog)" },
    { "PORT_SKIP_DEPTH_COPY", "1: drop depth-format EFB copies with MSAA off too (see effects.md, MSAA)" },
    { "PORT_SEED", "fixed random state for the battle demo (with PORT_SEED_FRAME)" },
    { "PORT_TRACE_FRAME", "announce the phases of the first frame" },
    { "PORT_WINDOW_POS", "X,Y of the window at start" },
    { "PORT_WINDOW_MINIMIZED", "1: start minimized without taking the focus (--minimized); offscreen: beyond the desktop (--offscreen)" },
};

int port_debug_slow(PortDebugSwitchId id)
{
    int i;

    if (!g_port_debug_ready) {
        for (i = 0; i < PORT_DBG_COUNT; i++) {
            const char* v = getenv(k_switches[i].env);

            if (v == NULL || v[0] == '\0' || (v[0] == '0' && v[1] == '\0')) {
                g_port_debug_values[i] = 0;
            } else if (k_switches[i].is_int) {
                g_port_debug_values[i] = atoi(v);
            } else {
                g_port_debug_values[i] = 1;
            }
        }
        g_port_debug_ready = 1;
    }
    return g_port_debug_values[id];
}

const PortDebugSwitch* port_debug_switch(int id)
{
    return id >= 0 && id < PORT_DBG_COUNT ? &k_switches[id] : NULL;
}

void port_debug_set(int id, int value)
{
    if (id >= 0 && id < PORT_DBG_COUNT) {
        port_debug_slow((PortDebugSwitchId)id); /* the environment first, so that a later read does not undo this */
        g_port_debug_values[id] = value < 0 ? 0 : value;
    }
}

int port_debug_restart_count(void)
{
    return (int)(sizeof(k_restart) / sizeof(k_restart[0]));
}

const PortDebugRestartSwitch* port_debug_restart_switch(int index)
{
    return index >= 0 && index < port_debug_restart_count() ? &k_restart[index] : NULL;
}

/* ---- developer mode (--developer) ------------------------------------------------------------------------------------------------ */

static int g_developer;

int port_developer_mode(void)
{
    return g_developer;
}

void port_developer_set_mode(int on)
{
    g_developer = on != 0;
}
