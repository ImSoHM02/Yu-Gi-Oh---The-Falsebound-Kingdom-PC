/*
 * The original game's developer debug menu (scene -1) on PC. See port_debug_menu.h and docs/debug-menu.md.
 *
 * Everything here goes through the game's own scene functions (scene_switch, scene_request_push/_pop/_replace); the menu
 * itself is the decompiled scene_neg_update / dbg_menu_draw, unchanged.
 */
#include "port_debug_menu.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <game/game.h>
#include <game/pad.h>
#include <game/event.h>
#include <game/unit_8009C110.h>
#include <game/fade.h>
#include <sysdolphin/baselib/controller.h>

#include "port_dol_data.h"
#include "port_mission_select.h"
#include "port_settings.h"
#include "port_versus.h"

int sys_disc_error_get(void);
const u8* DVDGetDOLLocation(s32* out_size); /* Aurora: the disc's main.dol */

static const PortSettingDef k_debug_menu_settings[] = {
    { "dev.debug_menu_boot", PORT_SETTING_BOOL, "Developer", "Start in the original debug menu", 0, 0.0f, NULL, 0, 1, 0.0f, 0.0f, NULL,
      "The game starts in its developer debug menu (scene -1) instead of the title, like the developer build. "
      "--debug-menu, PORT_DEBUG_MENU=1.",
      PORT_SETTING_RESTART },
};

static PortDebugMenuRequest g_pending;
static int g_boot_active;

void port_debug_menu_define_settings(void)
{
    port_settings_define(&k_debug_menu_settings[0]);
}

/* 1 when the disc's main.dol carries the console boot patch (docs/debug-menu.md): the word at 0x8008F6FC is li r3, -1. The
 * port runs its own compiled code, so it honours the patch by looking for it. */
static int disc_has_boot_patch(void)
{
    s32 size = 0;
    const uint8_t* dol;
    const uint8_t* w;

    dol = DVDGetDOLLocation(&size);
    if (dol == NULL || size <= 0) {
        return 0;
    }
    w = port_dol_at(dol, (size_t)size, 0x8008F6FCu, 4);
    return w != NULL && w[0] == 0x38 && w[1] == 0x60 && w[2] == 0xFF && w[3] == 0xFF;
}

void port_boot_scene_switch(int scene, int op)
{
    if (scene == SCENE_TITLE && op == 0) {
        if (port_vs_boot_pending()) {
            /* --versus / --versus-online: the rounds are pushed from the debug-menu root, behind the versus backdrop (port_versus.c) */
            printf("[port] versus: starting in scene -1, the rounds are pushed from there\n");
            g_boot_active = 1;
            scene = SCENE_DEBUG_MENU;
        } else if (port_ms_battle_pending()) {
            /* --start-battle: the debug menu's BATTLE row is the original's way into a battle on a chosen arena, and a battle entered
             * from the title is the title's demo (battle.c tests the previous scene), so the run starts in the menu and the request
             * pushes the battle from there (port_mission_select.c) */
            printf("[port] --start-battle: starting in scene -1, the battle is pushed from there\n");
            g_boot_active = 1;
            scene = SCENE_DEBUG_MENU;
        } else if (port_settings_get_int("dev.debug_menu_boot") != 0) {
            printf("[port] debug menu: starting in scene -1 instead of the title (dev.debug_menu_boot)\n");
            g_boot_active = 1;
            scene = SCENE_DEBUG_MENU;
        } else if (disc_has_boot_patch()) {
            printf("[port] debug menu: the disc's main.dol has the debug-menu boot patch (li r3, -1 at 0x8008F6FC): starting in scene -1\n");
            g_boot_active = 1;
            scene = SCENE_DEBUG_MENU;
        }
    }
    scene_switch(scene, op);
}

/* No scene switch, fade, memory card screen, pause, disc error or cut-scene in progress. */
static int quiet(void)
{
    const GameSysState* s = &g_sys;

    if (s->fade_state != 0 || s->cur_scene < SCENE_DEBUG_MENU || s->cur_scene != s->scene_stack[s->stack_depth]) {
        return 0;
    }
    if (fade_is_active(1) != 0 || sys_save_busy() != 0 || sys_paused_get() != 0 || sys_disc_error_get() != 0) {
        return 0;
    }
    return evt_is_running() == 0;
}

int port_debug_menu_scene(void)
{
    return g_sys.scene_stack[g_sys.stack_depth];
}

/* Scenes the menu may be pushed on. Not the battle (3): it is entered again from the debug values on the way back, not resumed,
 * so a mission would lose its battle. Not scene 0 and not the menu itself. */
static int openable_scene(int scene)
{
    return scene > 0 && scene != SCENE_BATTLE;
}

int port_debug_menu_can_open(void)
{
    return quiet() && openable_scene(g_sys.cur_scene) && g_sys.stack_depth + 1 < SCENE_STACK_MAX;
}

int port_debug_menu_can_leave(void)
{
    return quiet() && (g_sys.cur_scene == SCENE_DEBUG_MENU || g_sys.cur_scene == SCENE_BATTLE_DEBUG);
}

int port_debug_menu_pending(void)
{
    return g_pending;
}

int port_debug_menu_boot_active(void)
{
    return g_boot_active;
}

void port_debug_menu_request(PortDebugMenuRequest req)
{
    g_pending = req;
}

static void leave(int frame)
{
    if (g_sys.stack_depth > 0) {
        printf("[port] debug menu: frame %d, leaving scene %d (pop to %d)\n", frame, g_sys.cur_scene, g_sys.scene_stack[g_sys.stack_depth - 1]);
        scene_request_pop();
    } else {
        printf("[port] debug menu: frame %d, leaving scene %d for the title (bottom of the stack)\n", frame, g_sys.cur_scene);
        scene_request_replace(SCENE_TITLE, 0);
    }
}

/*
 * The console cheats of docs/debug-menu.md, byte for byte, so that a PC run checks what they do (debugmenu=raw|rawleave in
 * --menu-script). Each cheat is: a button condition (left out here), conditions on cur_scene and on fade slot 0, then
 *   fade slot 0 = colour 000000FF, mode 1, speed 0, cur 0, max 0x3C, flags 0 (what fade_start(0, 1, 0, 0, 0x3C, NULL) leaves:
 *                 scene_neg_update hands over only once that slot has run out),
 *   cur_scene = -2, next_scene = target, next_op = 0 (replace the scene shown; the stack does not grow).
 * Returns 1 when the writes were made.
 */
static int console_cheat(int target)
{
    int cur = g_sys.cur_scene;

    if (target == SCENE_DEBUG_MENU ? (cur == SCENE_DEBUG_MENU || cur == SCENE_TRANSITION) : (cur != SCENE_DEBUG_MENU && cur != SCENE_BATTLE_DEBUG)) {
        return 0;
    }
    if (!g_fade[0].idle) {
        return 0;
    }
    g_fade[0].color.r = g_fade[0].color.g = g_fade[0].color.b = 0;
    g_fade[0].color.a = 0xFF;
    g_fade[0].mode = 1;
    g_fade[0].speed = 0;
    g_fade[0].cur = 0;
    g_fade[0].max = 0x3C;
    g_fade[0].idle = 0;
    g_fade[0].auto_idle = 0;
    g_fade[0].paused = 0;
    g_sys.cur_scene = SCENE_TRANSITION;
    g_sys.next_scene = (s8)target;
    g_sys.next_op = 0;
    return 1;
}

void port_debug_menu_tick(int frame)
{
    switch (g_pending) {
    case PORT_DBGMENU_NONE:
        break;
    case PORT_DBGMENU_OPEN:
        if (port_debug_menu_can_open()) {
            printf("[port] debug menu: frame %d, opening on top of scene %d (depth %d)\n", frame, g_sys.cur_scene, g_sys.stack_depth);
            scene_request_push(SCENE_DEBUG_MENU, 0);
            g_pending = PORT_DBGMENU_NONE;
        } else if (g_sys.cur_scene == SCENE_DEBUG_MENU) {
            g_pending = PORT_DBGMENU_NONE; /* already there */
        }
        return;
    case PORT_DBGMENU_LEAVE:
        if (port_debug_menu_can_leave()) {
            leave(frame);
            g_pending = PORT_DBGMENU_NONE;
        } else if (quiet()) {
            g_pending = PORT_DBGMENU_NONE; /* not in the menu: nothing to leave */
        }
        return;
    case PORT_DBGMENU_OPEN_RAW:
    case PORT_DBGMENU_LEAVE_RAW: {
        int target = g_pending == PORT_DBGMENU_OPEN_RAW ? SCENE_DEBUG_MENU : SCENE_TITLE;
        int from = g_sys.cur_scene;

        if (console_cheat(target)) {
            printf("[port] debug menu: frame %d, console cheat: scene %d replaced by %d (depth %d)\n", frame, from, target, g_sys.stack_depth);
            g_pending = PORT_DBGMENU_NONE;
        }
        return;
    }
    }
    if (port_debug_menu_can_leave() && game_pad_query(0, PAD_Q_TRIGGER, HSD_PAD_START) != 0) {
        leave(frame);
    }
}
