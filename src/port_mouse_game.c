/*
 * The game side of the mouse (port/docs/mouse.md): the map scene's pointer, the tick context, and the box the pointer lives in.
 *
 * The map scene has a pointer on the ground that the main stick moves (map_pointer_update): its screen position is kept in view-space units
 * (MapCursor.screen_x/y: x right, y up, 640x480 at focal length 633), a ray through that point finds the ground under it, and the
 * unit under the ground point is the "hover" that A selects. This file does not move anything itself. Under TARGET_PC map_pointer_update
 * (src/game/unit_800060C8.c) calls two functions of this file: port_map_pointer_begin at its start (which box the pointer may live in
 * this tick) and port_map_mouse_pointer after the stick's movement (the mouse's position, when the mouse is the one moving it). The
 * game's own clamp, camera scroll (map_cam_update reads the overshoot) and hover code do the rest.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <dolphin/mtx.h>
#include <dolphin/types.h>
#include <game/battle.h>
#include <game/card_data.h>
#include <game/game.h>
#include <game/math.h>
#include <game/sound_if.h>
#include <game/sys_init.h>
#include <game/unit_800060C8.h>
#include <game/unit_800C204C.h>
#include <game/unit_800CCF1C.h>

#include "port_debug.h"
#include "port_display_gx.h"
#include "port_mouse.h"
#include "port_mouse_game.h"

/* The box of the pointer as map_pointer_update reads it (MAP_PTR_X_MAX and friends in unit_800060C8.c under TARGET_PC). */
f32 g_port_map_x_max = 230.0f;
f32 g_port_map_x_min = -230.0f;
f32 g_port_map_y_max = 50.0f;
f32 g_port_map_y_min = -150.0f;

static int g_owns;          /* the mouse placed the pointer last and no stick push has taken it back */
static int g_gate_ticks;    /* consecutive ticks the press gate has held a click back */
static int g_ui_hold_ticks; /* the same for a menu that is busy (a page sliding, the cursor moving) */
static int g_ui_hold_after;  /* ticks a press still waits after the menu was busy (the anchors of the frame before are stale) */
static unsigned g_latch_presses; /* a click means what it meant when the button went down (below) */
static unsigned g_latch_bits;
static int g_latch_suppress;
static unsigned g_latch_right_presses;
static unsigned g_latch_right_bits;
static int g_latch_open;       /* a press is waiting for the game (held back): its meaning is taken again until the game sees it */
static int g_latch_right_open;
static int g_frame;
static float g_test_horizon = -1.0e9f; /* the self test has no map camera: it names the horizon */

static int trace(void)
{
    return port_debug(PORT_DBG_TRACE_MOUSE);
}

/* The map scene moves its pointer this tick: the situations in which map_input reads the main stick (the free cursor, and the
 * choice of a destination in the base menu, phase 0xB), unless a window or an event owns the scene (map_pointer_update is not called).
 * The mouse moves the pointer in exactly these, and in no menu where the pointer stands still. */
static int pointer_ctx(void)
{
    const MapScene* g = &g_map;

    return g_sys.cur_scene == SCENE_MAP && !TestBit(g->flags, 0) && ((g->mode == 0 && g->phase < 0xA) || (g->mode == 2 && g->phase == 0xB));
}

/* The title is showing its logo, the PUSH START prompt or the opening movie: they wait for START and nothing else, so a click is START there. */
extern TitleState title_state; /* unit_800CCF1C.c: not static under TARGET_PC */

static int title_prompt_ctx(void)
{
    const TitleState* s = &title_state;

    return g_sys.cur_scene == SCENE_TITLE && (s->state <= 3 || s->movie_fullscreen || s->movie_playing);
}

/* The mouse places the pointer only while the pointer moves at all (the self test, which has no map scene, names the horizon and
 * with it forces this). */
static int map_pointer_active(void)
{
    return g_test_horizon > -1.0e8f || pointer_ctx();
}

/* The map camera is read from the analog triggers and the C stick this tick (map_input, end of the function). */
static int camera_ctx(void)
{
    const MapScene* g = &g_map;

    if (g_sys.cur_scene != SCENE_MAP || TestBit(g->flags, 0)) {
        return 0;
    }
    return (g->mode == 0 && g->phase < 0xA) || (g->mode == 2 && g->phase == 0xB) || g->mode == 0x3E7;
}

/* The card menu turns the 3D preview of the selected monster with the C stick in its modes 3 to 7 (cmenu_update: unk143C yaw, unk1438 pitch), once the
 * menu has slid in. A middle drag is that stick (the middle click is Y, as on the map). */
extern CardMenu g_cmenu;

static int card_preview_ctx(void)
{
    const CardMenu* m = &g_cmenu;

    return (g_sys.cur_scene == SCENE_CARD_MENU_A || g_sys.cur_scene == SCENE_CARD_MENU_B) && m->mode[0] >= 3 && m->mode[0] < 8 && m->unk1451 >= 0x80;
}

/* The battle camera (effect.c battle_turn_step): in the command menu (phase 5) and the skill list (8) the main stick's Y moves the camera in and out
 * and the D-pad steps it to the next viewpoint of a grid; while a target is chosen (phases 0x13 to 0x16) left and right step the view. */
extern BattleState g_battle;

static void battle_camera_ctx(PortMouseTickContext* ctx)
{
    int phase;

    if (g_sys.cur_scene != SCENE_BATTLE) {
        return;
    }
    phase = g_battle.phase;
    if (phase == 5 || phase == 8) {
        ctx->battle_zoom_active = 1;
        ctx->battle_steps_h = 1;
        ctx->battle_steps_v = 1;
    } else if (phase >= 0x13 && phase <= 0x16) {
        ctx->battle_steps_h = 1;
    }
}

/*
 * The height on the view-space y axis (at focal length 633) where the ray through the camera runs level with the eye. The ground
 * is found by intersecting the line through the eye and the ray point with the ground plane, so a point above this height would
 * land behind the camera. The game's own limit (y <= 50) is the worst case of that for its lowest tilt.
 */
static float horizon_y(void)
{
    Vec r0, r1;
    float slope;

    if (g_test_horizon > -1.0e8f) {
        return g_test_horizon;
    }
    math_image_plane_to_world(&r0, 0.0f, 0.0f);
    math_image_plane_to_world(&r1, 0.0f, 100.0f);
    slope = (r1.y - r0.y) / 100.0f;
    if (slope < 1.0e-4f) {
        return 240.0f;
    }
    return (g_map_camera.eye[1] - r0.y) / slope;
}

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

/* The box of the pad: the game's own (+-230, -150..50) on a 4:3 picture, the same share of a wider screen. */
void port_map_box_pad(float a, PortMapBox* b)
{
    b->x_max = 230.0f / a;
    b->y_max = 50.0f;
    b->y_min = -150.0f;
}

/* The box of the mouse: the visible area (half width 320 / a) less the edge band that scrolls the map, and never closer to the
 * horizon than about 1.7 degrees (633 * tan(0.03) = 19 units). */
void port_map_box_mouse(float a, int edge_pan, float horizon, PortMapBox* b)
{
    const float hx = 320.0f / a;
    const float band = edge_pan ? 0.06f : 0.0f; /* of the half extents: 3 percent of the window */
    const float top = horizon - 19.0f;

    b->x_max = hx - hx * band;
    b->y_min = -240.0f + 240.0f * band;
    b->y_max = fminf(240.0f - 240.0f * band, top);
    if (!edge_pan) {
        /* No scrolling: a point on the very edge must not count as beyond the box either */
        b->x_max += 1.0f;
        b->y_min -= 1.0f;
        if (240.0f + 1.0f < top) {
            b->y_max = 241.0f;
        }
    }
}

void port_map_pointer_begin(void)
{
    PortMouseView v;
    PortMouseOptions o;
    PortMapBox box;
    const MapScene* g = &g_map;
    const int stick = g_map_pad.stick_x != 0 || g_map_pad.stick_y != 0;

    port_mouse_view(&v);
    port_mouse_options(&o);
    if (stick) {
        g_owns = 0;
        port_mouse_take_moved(); /* the stick wins this tick; the mouse takes the pointer back when it moves again */
    } else if (v.enabled && v.present && v.moved && map_pointer_active()) {
        g_owns = 1;
    }
    if (g_owns && v.enabled && v.present && map_pointer_active()) {
        port_map_box_mouse(v.a, o.edge_pan, horizon_y(), &box);
        g_port_map_x_max = box.x_max;
        g_port_map_x_min = -box.x_max;
        g_port_map_y_max = box.y_max;
        g_port_map_y_min = box.y_min;
        return;
    }
    /* The pad's box: the game's own in 4:3 and the same share of the wider screen otherwise. A pointer that the mouse left outside
     * of it stays where it is (the box grows to include it) instead of snapping back when the stick is pushed. */
    port_map_box_pad(port_display_wide_factor(), &box);
    g_port_map_x_max = box.x_max;
    g_port_map_x_min = -box.x_max;
    g_port_map_y_max = box.y_max;
    g_port_map_y_min = box.y_min;
    if (stick) {
        g_port_map_x_max = fmaxf(g_port_map_x_max, g->pointer.screen_x);
        g_port_map_x_min = fminf(g_port_map_x_min, g->pointer.screen_x);
        g_port_map_y_max = fmaxf(g_port_map_y_max, g->pointer.screen_y);
        g_port_map_y_min = fminf(g_port_map_y_min, g->pointer.screen_y);
    }
}

int port_map_mouse_pointer(f32* screen_x, f32* screen_y, f32* prev_x, f32* prev_y)
{
    PortMouseView v;
    PortMouseOptions o;
    PortMapBox box;
    float tx, ty, cx, cy, k;
    int took;
    int in_band;

    if (!g_owns || !map_pointer_active()) {
        return 0;
    }
    port_mouse_view(&v);
    if (!v.enabled || !v.present) {
        return 0;
    }
    port_mouse_options(&o);
    port_map_box_mouse(v.a, o.edge_pan, horizon_y(), &box);
    tx = v.x;
    ty = v.y;
    in_band = o.edge_pan && (fabsf(tx) > box.x_max || ty < box.y_min || ty > box.y_max);
    took = port_mouse_take_moved();
    if (!took && !in_band) {
        return 0;
    }
    /* The mouse's point goes to the pointer; the game's clamp pulls it into the box. Where the point lies beyond the box is the
     * overshoot a stick push would have made: prev_* keeps it, the camera follows the ground under it (map_cam_update). */
    cx = clampf(tx, -box.x_max, box.x_max);
    cy = clampf(ty, box.y_min, box.y_max);
    k = o.edge_pan ? 2.0f * o.edge_pan_speed : 0.0f;
    *screen_x = tx;
    *screen_y = ty;
    *prev_x = cx + (tx - cx) * k;
    *prev_y = cy + (ty - cy) * k;
    if (trace()) {
        printf("[mouse] frame %d: pointer to view (%.1f, %.1f)%s%s\n", g_frame, tx, ty, in_band ? " (edge: the camera scrolls)" : "",
               took ? "" : " (held)");
    }
    return 1;
}

void port_mouse_game_begin_tick(int game_frame)
{
    PortMouseTickContext ctx;
    PortMouseView v;
    PortUiResult ui;

    g_frame = game_frame;
    memset(&ctx, 0, sizeof(ctx));
    port_mouse_ui_begin_tick(game_frame);
    port_mouse_view(&v);
    port_mouse_ui_resolve(&v, &ui);
    /* A click right after the pointer moved: map_pointer_update places the pointer at the end of the tick and the hover (map_hover_update) follows
     * in the same tick, but A is read at the start of the next one. So a press waits for the tick after the placement (at most two
     * ticks: the pointer function does not always run). */
    if (v.enabled && v.present && v.moved && pointer_ctx() && g_gate_ticks < 2) {
        ctx.hold_press = 1;
        g_gate_ticks++;
    } else {
        g_gate_ticks = 0;
    }
    /* Menus with a layout (port_mouse_ui.c): a click is the button of the prompt under the pointer, nothing when it is on no item, and it
     * waits while the game is busy (it would be dropped). */
    if (ui.hold && g_ui_hold_ticks < 30) {
        ctx.hold_press = 1;
        g_ui_hold_ticks++;
        g_ui_hold_after = 2;
    } else if (g_ui_hold_after > 0 && g_ui_hold_ticks < 30) {
        /* The HUD's anchors come from the frame before (display.md): a window whose cursor was travelling is still described by the clusters of
         * that frame for a tick or two after the game says it has arrived, and a click on it would find "no item". */
        ctx.hold_press = 1;
        g_ui_hold_ticks++;
        g_ui_hold_after--;
    } else {
        g_ui_hold_ticks = 0;
        g_ui_hold_after = 0;
    }
    /* A click is what the pointer was on when the button went down: the screen under a held button may change (a click on CONFIG opens a window
     * whose A plate is in the same place), and the second tick of the click must not become another button. */
    if (v.presses != g_latch_presses) {
        g_latch_presses = v.presses;
        g_latch_open = 1;
    }
    if (g_latch_open) {
        /* The press that waits for the game (a page sliding, a plate fading in) takes the meaning it has when the game finally sees it: the item
         * under the pointer is the selected one by then. */
        g_latch_bits = ui.click_bits;
        g_latch_suppress = ui.known && ui.suppress && ui.click_bits == 0;
        g_latch_open = ctx.hold_press;
        if (trace() && !g_latch_open) {
            printf("[mouse] frame %d: a click on %s (screen %.0f, %.0f) ", game_frame, ui.known ? "a screen with a layout" : "a screen without one",
                   320.0f + v.x, 240.0f - v.y);
            if (ui.click_bits != 0) {
                printf("presses the buttons %04X\n", ui.click_bits);
            } else {
                printf("%s\n", g_latch_suppress ? "is on no item: it presses nothing" : "is A");
            }
        }
    }
    ctx.click_bits = g_latch_bits;
    ctx.suppress_left = g_latch_suppress;
    /* The same for the right button: what a right click means is decided when the game sees it. */
    if (v.right_presses != g_latch_right_presses) {
        g_latch_right_presses = v.right_presses;
        g_latch_right_open = 1;
    }
    if (g_latch_right_open) {
        g_latch_right_bits = ui.right_bits;
        g_latch_right_open = ctx.hold_press;
    }
    ctx.right_bits = g_latch_right_bits;
    ctx.zoom_active = camera_ctx();
    ctx.rotate_active = camera_ctx() || card_preview_ctx();
    ctx.click_start = title_prompt_ctx();
    battle_camera_ctx(&ctx);
    port_mouse_begin_frame(game_frame, &ctx);
}

/* ---- menus that follow the pointer ---------------------------------------------------------------------------------------------- */

/*
 * A menu with a selection index and an item layout the port knows: the pointer over an item selects it, through the same index the
 * D-pad changes (and with the same cursor sound), before the scene reads the pad in the same tick, so a click confirms the item that is
 * under the pointer. Only when the mouse moved or was clicked since the last tick, so the keyboard and the pad keep working: a
 * resting pointer never takes the selection back.
 *
 * What has hover (each is a table below):
 *   the title: NEW GAME / LOAD GAME, STORY / CHALLENGE (and its other form), the five-item list, the hero select
 * Everything else takes a click (A) and a right click (B) only: the world map menu of the hub, Team Make Up, the map's base and
 * command menus, the battle's command menu, dialogue windows.
 */
static unsigned g_hover_serial;

typedef struct MenuLayout {
    int n;
    float x[5], y[5];  /* the centre of each item's plate, 640x480 screen units (y down) */
    float hw, hh;      /* half size of the area that selects it */
} MenuLayout;

/* Where the pointer is on the title's 640x480 screen (the title is a centred 4:3 composition at every aspect). */
static void title_screen_pos(const PortMouseView* v, float* sx, float* sy)
{
    *sx = 320.0f + v->x;
    *sy = 240.0f - v->y;
}

/* The item under the point, or -1. */
static int layout_hit(const MenuLayout* m, float sx, float sy)
{
    int i;

    for (i = 0; i < m->n; i++) {
        if (fabsf(sx - m->x[i]) <= m->hw && fabsf(sy - m->y[i]) <= m->hh) {
            return i;
        }
    }
    return -1;
}

static void select_item(u8* sel, int item, const char* what)
{
    if (item >= 0 && *sel != item) {
        *sel = (u8)item;
        snd_play(0x9006); /* the cursor sound of a D-pad step */
        if (trace()) {
            printf("[mouse] frame %d: %s item %d under the pointer\n", g_frame, what, item);
        }
    }
}

static void hover_title(const PortMouseView* v)
{
    TitleState* s = &title_state;
    float sx, sy;
    MenuLayout m;
    int i;

    title_screen_pos(v, &sx, &sy);
    m.hw = 110.0f; /* the plate is 200 wide and 39 high; a little slack */
    m.hh = 24.0f;
    switch (s->state) {
    case 4: /* NEW GAME / LOAD GAME */
        if (s->alpha[0xB] == 0x80) {
            m.n = 2;
            for (i = 0; i < 2; i++) {
                m.x[i] = 320.0f;
                m.y[i] = 480.0f * (float)(i + 1) / 3.0f;
            }
            select_item(&s->sel[0], layout_hit(&m, sx, sy), "title menu");
        }
        break;
    case 5:
    case 8: /* STORY / CHALLENGE */
        if (s->alpha[0xC] == 0x80) {
            m.n = 2;
            for (i = 0; i < 2; i++) {
                m.x[i] = 320.0f;
                m.y[i] = 480.0f * (float)(2 * (i + 1)) / 6.0f;
            }
            select_item(&s->sel[1], layout_hit(&m, sx, sy), "title second menu");
        }
        break;
    case 13: /* the five-item list */
        if (s->alpha[0xE] == 0x80) {
            m.n = 5;
            for (i = 0; i < 5; i++) {
                m.x[i] = 320.0f;
                m.y[i] = 480.0f * (float)(i + 2) / 7.0f;
            }
            select_item(&s->sel[3], layout_hit(&m, sx, sy), "title list");
        }
        break;
    case 14: /* the hero select: three plates (the third only once the other stories are cleared) */
        if (s->alpha[0xD] == 0x80) {
            m.n = (game_get_story_clear() & 3) == 3 ? 3 : 2;
            m.x[0] = 495.0f;
            m.y[0] = 401.0f;
            m.x[1] = 145.0f;
            m.y[1] = 401.0f;
            m.x[2] = 320.0f;
            m.y[2] = 324.0f;
            select_item(&s->sel[2], layout_hit(&m, sx, sy), "hero select");
        }
        break;
    default:
        break;
    }
}

void port_mouse_game_hover(int game_frame)
{
    PortMouseView v;
    PortMouseOptions o;

    g_frame = game_frame;
    port_mouse_view(&v);
    if (!v.enabled || !v.present || v.serial == g_hover_serial) {
        return;
    }
    g_hover_serial = v.serial;
    port_mouse_options(&o);
    if (!o.hover_select) {
        return;
    }
    switch (g_sys.cur_scene) {
    case SCENE_TITLE:
        hover_title(&v);
        break;
    default:
        break;
    }
}

void port_mouse_game_test_reset(float horizon)
{
    g_owns = 0;
    g_gate_ticks = 0;
    g_test_horizon = horizon;
    g_port_map_x_max = 230.0f;
    g_port_map_x_min = -230.0f;
    g_port_map_y_max = 50.0f;
    g_port_map_y_min = -150.0f;
}

void port_mouse_game_test_state(int* owns, float* horizon)
{
    *owns = g_owns;
    *horizon = g_test_horizon;
}
