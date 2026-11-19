/*
 * Menus that follow the mouse: the item layouts of the game's screens, the button prompts, and what a click on each of them means.
 * See docs/mouse.md ("Stage 2").
 *
 * The game moves a menu's cursor with the D-pad and confirms with a button. The mouse does the same through the game's own state:
 *   - the item under the pointer is selected by writing the selection index the D-pad changes (checked, per screen, to be all a D-pad
 *     step does besides the cursor sound, which is played too), when the pointer moved or was clicked since the last tick (a resting
 *     pointer never takes the selection back from the keyboard or the pad);
 *   - a left click is a pad press at the PAD source (port_mouse_begin_frame): A on an item, the button a prompt shows when the pointer is on
 *     one of the menu's button prompts ("A: Decide", "Y: Info" ...), nothing on a screen that has a layout when the pointer is on
 *     neither (an accidental click must not confirm what happens to be selected); right click is B everywhere;
 *   - the wheel scrolls lists and grids.
 *
 * Layouts are tables of rectangles in the game's 640x480 screen units (y down), taken from the draw code of each screen. In widescreen a
 * window may be anchored left, centre or right by the HUD rule (display.md); port_display_hud_anchor_at says where the last frame put
 * the window that covers a rectangle, and the pointer is placed in the screen units of that window (pointer_screen).
 *
 * Everything runs in port_mouse_game_begin_tick, before the game reads the pad and long before the scene's update.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <dolphin/types.h>
#include <game/battle_types.h>
#include <game/card_data.h>
#include <game/battle.h>
#include <game/game.h>
#include <game/marshal.h>
#include <game/sound_if.h>
#include <game/hud_fx.h>
#include <game/map_types.h>
#include <game/save.h>
#include <game/sys_init.h>
#include <game/text.h>
#include <game/hud.h>
#include <game/map.h>
#include <game/ui.h>
#include <game/hub.h>
#include <game/scene.h>
#include <game/card_menu.h>

#include "port_debug.h"
#include "port_display_gx.h"
#include "port_hud_barrier.h"
#include "port_mouse.h"
#include "port_mouse_game.h"

/* PADButton bits */
#define PAD_DOWN 0x0004
#define PAD_UP 0x0008
#define PAD_Z 0x0010
#define PAD_R 0x0020
#define PAD_L 0x0040
#define PAD_A 0x0100
#define PAD_B 0x0200
#define PAD_X 0x0400
#define PAD_Y 0x0800
#define PAD_START 0x1000

extern BattleState g_battle; /* battle.c */
extern HudPanel map_menu_panels[2]; /* map.c: the map's two button panels */
extern u32 map_menu_panel_cur;        /* the one that is shown */

static int trace(void)
{
    return port_debug(PORT_DBG_TRACE_MOUSE);
}

/* ---- geometry ---------------------------------------------------------------------------------------------------------------- */

typedef struct Rect {
    float x, y, w, h; /* screen units: 640x480, y down */
} Rect;

static int rect_has(const Rect* r, float px, float py)
{
    return px >= r->x && px < r->x + r->w && py >= r->y && py < r->y + r->h;
}

/* The HUD anchor of the window that covers a rectangle of screen units. (Prims are placed relative to the screen's centre with y down:
 * a screen unit (sx, sy) is the prim coordinate (sx - 320, sy - 240).) */
static PortAnchor rect_anchor(const Rect* r)
{
    return port_display_hud_anchor_at(r->x - 320.0f, r->y - 240.0f, r->x + r->w - 320.0f, r->y + r->h - 240.0f);
}

/* How far an anchored window is moved sideways in the view space (x -320/a..320/a): 0 in the middle, to the left or right edge. */
float port_ui_anchor_shift(int anchor, float picture_share)
{
    const float extra = picture_share > 0.01f ? 320.0f / picture_share - 320.0f : 0.0f;

    return anchor == (int)PORT_ANCHOR_LEFT ? -extra : (anchor == (int)PORT_ANCHOR_RIGHT ? extra : 0.0f);
}

/* The pointer in the screen units of a window drawn at `anchor`. */
static void pointer_screen(const PortMouseView* v, PortAnchor anchor, float* sx, float* sy)
{
    *sx = 320.0f + v->x - port_ui_anchor_shift(anchor, v->a);
    *sy = 240.0f - v->y;
}

/* Is the pointer inside the rectangle, as drawn where the HUD put it? */
static int pointer_in(const PortMouseView* v, const Rect* r)
{
    float sx, sy;

    pointer_screen(v, rect_anchor(r), &sx, &sy);
    return rect_has(r, sx, sy);
}

/* ---- button prompts ---------------------------------------------------------------------------------------------------------- */

/* The rows of the dialog text blocks (ui_text_block_draw, src/game/ui.c, under TARGET_PC): each row is a button icon and its label.
 * The draw code reports every row it lays out; the rows noted while a frame was drawn are the ones the next tick can click. */
typedef struct Prompt {
    Rect r;
    int style; /* the icon: 0 A, 1 B, 2 X, 3 Y, 4 Z, 5 L, 6 R, 10 START */
    int lit;
    int alpha;
} Prompt;

#define MAX_PROMPTS 32
static Prompt g_np_now[MAX_PROMPTS], g_np[MAX_PROMPTS];
static int g_np_now_n, g_np_n;

void port_text_prompt_note(const TextBlock* block, int page_k, int slot, int x, int y, int w, int style, int lit, int alpha)
{
    Prompt* p;

    (void)block;
    (void)page_k;
    (void)slot;
    if (g_np_now_n >= MAX_PROMPTS) {
        return;
    }
    p = &g_np_now[g_np_now_n++];
    p->r.x = (float)x;
    p->r.y = (float)y;
    p->r.w = (float)w;
    p->r.h = 32.0f;
    p->style = style;
    p->lit = lit;
    p->alpha = alpha;
}

static unsigned prompt_button(int style)
{
    switch (style) {
    case 0: return PAD_A;
    case 1: return PAD_B;
    case 2: return PAD_X;
    case 3: return PAD_Y;
    case 4: return PAD_Z;
    case 5: return PAD_L;
    case 6: return PAD_R;
    case 10: return PAD_START;
    default: return 0;
    }
}

/* The prompt under the pointer (the most visible one where two pages cross-fade), or NULL. */
static const Prompt* prompt_at(const PortMouseView* v)
{
    const Prompt* best = NULL;
    int i;

    for (i = 0; i < g_np_n; i++) {
        const Prompt* p = &g_np[i];

        if (p->alpha >= 0x60 && prompt_button(p->style) != 0 && pointer_in(v, &p->r) && (best == NULL || p->alpha > best->alpha)) {
            best = p;
        }
    }
    return best;
}

/* ---- the selection ----------------------------------------------------------------------------------------------------------- */

static int g_frame;

static void cursor_sound(void)
{
    snd_play(SE_CURSOR); /* the sound of a D-pad step */
}

/* Sets a one-byte selection index; the D-pad's sound when it changed. */
static int select_u8(u8* sel, int item, const char* what)
{
    if (*sel == (u8)item) {
        return 0;
    }
    *sel = (u8)item;
    cursor_sound();
    if (trace()) {
        printf("[mouse] frame %d: %s item %d under the pointer\n", g_frame, what, item);
    }
    return 1;
}

/* Which of n rectangles (laid out by `rect_of`) the pointer is on, or -1. */
typedef Rect (*RectOf)(int index);

static int hit_index(const PortMouseView* v, int n, RectOf rect_of)
{
    int i;

    for (i = 0; i < n; i++) {
        Rect r = rect_of(i);

        if (pointer_in(v, &r)) {
            return i;
        }
    }
    return -1;
}

/* ---- the card menu: Marshal Select, Team Make Up (scenes 1 and 2) ----------------------------------------------------------- */

/*
 * One object of state (CardMenu, card_menu.h) and a mode per page:
 *   0  the ten marshals, two columns of five (cur): A opens the formation, Start is the challenge
 *   1  unit view of the marshal (sel 0..2, three tiles of the unit)        2  a monster's abilities and items (skill_slot 0..2)
 *   3  the formation (sel 0..2): A picks a monster for the slot             4  the monster grid: 3 by 4 of 56 rows (grid_col, grid_row, scroll grid_top)
 *   5  info of the monster under the grid cursor (skill_slot)               6  the skills of the slot's monster (skill_slot)
 *   7  the skill card list, 15 rows (skill_row, scroll skill_top)           8..12 the challenge's results and the ranking
 * The D-pad handlers (cmenu_update) change only these indices and play 0x9006 (0x9004 for L/R and page steps). The cursor is drawn by the
 * HUD from the same indices (rect[] in CardMenu, ui_box_queue_now), and its move takes 5 frames during which the game ignores input.
 */
static Rect card_marshal_tile(int i)
{
    Rect r = { (float)((i / 5) * 0x48 + 0x130), (float)((i % 5) * 0x38 + 0xB8), 72.0f, 56.0f };

    return r;
}

static Rect card_slot_tile(int i)
{
    Rect r = { (float)(i * 0x57 + 0x1D), (float)0x15A, 80.0f, 80.0f };

    return r;
}

static Rect card_trait_row(int i)
{
    Rect r = { (float)0x16, (float)(i * 0x1C + 0xFE), (float)0x10C, 32.0f };

    return r;
}

static Rect card_skill_slot(int i)
{
    Rect r = { (float)0x13D, (float)(i * 0x1B + 0x8D), (float)0xFE, 27.0f };

    return r;
}

static Rect card_skill_row(int i)
{
    Rect r = { (float)0x1D, (float)(i * 0x1B + 0x1D), (float)0xFE, 27.0f };

    return r;
}

static Rect card_grid_cell(int i)
{
    Rect r = { (float)((i % 3) * 0x57 + 0x1D), (float)((i / 3) * 0x50 + 0x78), 80.0f, 80.0f };

    return r;
}

/*
 * The shoulder buttons L and R (the card menu reads them as "rep & 0x60"): in the monster grid they step the sort key (sort_key[0], nine of them:
 * cmenu_cmp_keys sorts the list by it) and the header row draws them as icons, L at (42, 68) and R at (270, 68), 32 by 32, with the nine keys' icons
 * between them (centres 72 + 21 i, 68, 21 by 21; cmenu_update's draw code, card_menu.c): a click on L or R presses it, a click on a key icon
 * selects that key at once (what L and R reach in steps). In the unit and formation views (modes 1, 2, 3 and 5) they turn the detail window's
 * page (detail_page, three pages), marked by two small orange arrows at the ends of the row of monster tiles (x 15 to 25 on the left, y about 385).
 */
static const Rect k_card_icon_l = { 26.0f, 52.0f, 32.0f, 32.0f };
static const Rect k_card_icon_r = { 254.0f, 52.0f, 32.0f, 32.0f };
static const Rect k_card_arrow_l = { 4.0f, 370.0f, 26.0f, 28.0f };
static const Rect k_card_arrow_r = { 282.0f, 370.0f, 26.0f, 28.0f };

static Rect card_sort_icon(int i)
{
    const Rect r = { 61.5f + 21.0f * (float)i, 57.5f, 21.0f, 21.0f };

    return r;
}

/* The scroll bar under the grid and the skill list: x from 29 to 283 (the thumb is 24 wide), y about 440. */
static const Rect k_card_scrollbar = { 25.0f, 432.0f, 262.0f, 28.0f };
static int g_scroll_drag;

static int card_marshal_valid(int i)
{
    const CardMenu* m = &g_cmenu;
    const Formation* f;

    if (marshal_is_unlocked(m->side, i) == 0) {
        return 0;
    }
    f = formation_get(m->side, i);
    return f != NULL && f->marshal < MARSHAL_COUNT;
}

static int card_max_scroll_skill(void)
{
    const int n = skill_card_count() - 15;

    return n > 0 ? n : 0;
}

static void ui_card_menu(const PortMouseView* v, int apply, int pressed, int wheel, PortUiResult* r)
{
    CardMenu* m = &g_cmenu;
    const int mode = m->mode[0];
    const Prompt* pr;
    int i;

    r->known = 1;
    if (m->rank_mode && m->setup_pending) {
        r->known = 0; /* the menu was entered without its state (the ranking only): nothing to point at */
        return;
    }
    if (mode >= 8) {
        r->known = 0; /* the challenge's results and the ranking: A and B turn the pages */
        return;
    }
    if (m->page_fade < 0x80 || ui_box_moving(-1) != 0) {
        r->hold = 1; /* a page is sliding in or the cursor is moving: the game ignores the pad until it stops, a click waits */
    }
    if ((pr = prompt_at(v)) != NULL) {
        r->click_bits = prompt_button(pr->style);
        r->prompt = 1;
        return;
    }
    if (!v->on_picture) {
        r->suppress = 1;
        return;
    }
    if (mode == 4) {
        if (wheel != 0 && apply) {
            int row = (int)m->grid_top - wheel;

            row = row < 0 ? 0 : (row > CARD_GRID_LAST ? CARD_GRID_LAST : row); /* the grid's last first row (card_menu.h) */
            if (row != m->grid_top) {
                m->grid_top = (u16)row; /* u16 on the PC: thousands of rows with many new monsters */
                cursor_sound();
            }
            wheel = 0; /* taken */
        }
        if (pointer_in(v, &k_card_icon_l) || pointer_in(v, &k_card_icon_r)) {
            r->click_bits = pointer_in(v, &k_card_icon_l) ? PAD_L : PAD_R;
            r->prompt = 1;
            return;
        }
        i = hit_index(v, 9, card_sort_icon);
        if (i >= 0) {
            if (pressed && !r->hold && m->sort_key[0] != (u8)i) {
                m->sort_key[0] = (u8)i;
                cmenu_sort_list();
                cursor_sound();
                if (trace()) {
                    printf("[mouse] frame %d: monster list sorted by key %d\n", g_frame, i);
                }
            }
            r->suppress = 1;
            return;
        }
    } else if (mode == 1 || mode == 2 || mode == 3 || mode == 5) {
        if (pointer_in(v, &k_card_arrow_l) || pointer_in(v, &k_card_arrow_r)) {
            r->click_bits = pointer_in(v, &k_card_arrow_l) ? PAD_L : PAD_R;
            r->prompt = 1;
            return;
        }
    }
    switch (mode) {
    case 0:
        i = hit_index(v, 10, card_marshal_tile);
        if (i >= 0 && card_marshal_valid(i)) {
            if (apply) {
                select_u8(&m->cur, i, "marshal");
            }
            return;
        }
        break;
    case 1:
    case 3:
        i = hit_index(v, 3, card_slot_tile);
        if (i >= 0) {
            if (apply) {
                select_u8(&m->sel, i, "formation slot");
            }
            return;
        }
        break;
    case 2:
    case 5:
        i = hit_index(v, 3, card_trait_row);
        if (i >= 0) {
            if (apply) {
                select_u8(&m->skill_slot, i, "ability row");
            }
            return;
        }
        break;
    case 6:
        i = hit_index(v, 3, card_skill_slot);
        if (i >= 0) {
            if (apply) {
                select_u8(&m->skill_slot, i, "skill slot");
            }
            return;
        }
        break;
    case 4: {
        float sx, sy;
        int scroll = -1;

        if (wheel != 0 && apply) {
            int row = (int)m->grid_top - wheel;

            row = row < 0 ? 0 : (row > CARD_GRID_LAST ? CARD_GRID_LAST : row); /* the grid's last first row (card_menu.h) */
            if (row != m->grid_top) {
                m->grid_top = (u16)row; /* u16 on the PC: thousands of rows with many new monsters */
                cursor_sound();
            }
        }
        pointer_screen(v, PORT_ANCHOR_CENTER, &sx, &sy);
        if (rect_has(&k_card_scrollbar, sx, sy) && (pressed || v->left)) {
            g_scroll_drag = 1;
        }
        if (!v->left) {
            g_scroll_drag = 0;
        }
        if (g_scroll_drag || rect_has(&k_card_scrollbar, sx, sy)) {
            if (g_scroll_drag) {
                float f = (sx - 45.0f) / 222.0f;

                f = f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
                scroll = (int)(f * (float)CARD_GRID_LAST + 0.5f);
                if (scroll != m->grid_top) {
                    m->grid_top = (u16)scroll;
                }
            }
            r->suppress = 1;
            return;
        }
        i = hit_index(v, 12, card_grid_cell);
        if (i >= 0) {
            if (apply) {
                select_u8(&m->grid_col, i % 3, "grid column");
                select_u8(&m->grid_row, i / 3, "grid row");
            }
            return;
        }
        break;
    }
    case 7: {
        float sx, sy;
        const int max = card_max_scroll_skill();

        if (wheel != 0 && apply) {
            int off = (int)m->skill_top - wheel;

            off = off < 0 ? 0 : (off > max ? max : off);
            if (off != m->skill_top) {
                m->skill_top = (u16)off;
                cursor_sound();
            }
        }
        pointer_screen(v, PORT_ANCHOR_CENTER, &sx, &sy);
        if (rect_has(&k_card_scrollbar, sx, sy) && (pressed || v->left)) {
            g_scroll_drag = 1;
        }
        if (!v->left) {
            g_scroll_drag = 0;
        }
        if (g_scroll_drag || rect_has(&k_card_scrollbar, sx, sy)) {
            if (g_scroll_drag && max > 0) {
                float f = (sx - 45.0f) / 222.0f;

                f = f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
                m->skill_top = (u16)(f * (float)max + 0.5f);
            }
            r->suppress = 1;
            return;
        }
        i = hit_index(v, 15, card_skill_row);
        if (i >= 0) {
            if (apply) {
                select_u8(&m->skill_row, i, "skill list row");
            }
            return;
        }
        break;
    }
    default:
        break;
    }
    r->suppress = 1; /* on none of the screen's items: a click does nothing */
}

/* ---- the battle ------------------------------------------------------------------------------------------------------------- */

/*
 * The battle has no cursor to move: the command menu is a column of button prompts (phase 5; the skill list is another, phase 8) and
 * a target is picked by the button of its slot, A, Y or X for monster 0, 1, 2 (phases 0x15 and 0x16; the D-pad turns the camera). So the
 * mouse needs no selection index here: a click on a prompt presses its button, a click on a monster's target marker (battle_draw_portrait_cell, drawn
 * on every monster that can be picked) presses the button of its slot, and a click on nothing does nothing while the game waits for a
 * choice. The markers are noted by battle_draw_hud (src/game/battle.c, under TARGET_PC) when it draws them.
 */
typedef struct Marker {
    int side, mon;
    float cx, cy; /* the marker's centre in screen units */
} Marker;

#define MAX_MARKERS 8
static Marker g_mk_now[MAX_MARKERS], g_mk[MAX_MARKERS];
static int g_mk_now_n, g_mk_n;

void port_battle_marker_note(s32 side, s32 mon, s32 x, s32 y)
{
    Marker* m;

    /* The marker battle_draw_portrait_cell just drew (64 by 64 around the point the game projected with focal length 633: the centre mapping of
     * the widened 3D view) follows its monster instead of taking a HUD anchor; the pointer maps it the same way (marker_anchor). */
    port_hud_track_last_prim((float)(x - 0x20), (float)(y - 0x20), (float)(x + 0x20), (float)(y + 0x20));
    if (g_mk_now_n >= MAX_MARKERS) {
        return;
    }
    m = &g_mk_now[g_mk_now_n++];
    m->side = side;
    m->mon = mon;
    m->cx = 320.0f + (float)x;
    m->cy = 240.0f + (float)y;
}

/* A click on a monster picks the target slot by the button the game reads: A, Y, X. */
static unsigned target_button(int mon)
{
    return mon == 0 ? PAD_A : (mon == 1 ? PAD_Y : (mon == 2 ? PAD_X : 0));
}

/*
 * The battle's INFO (Y in the command menu): the monster detail window of Team Make Up (hud_draw_unit_panel, on the left) over the battle. Phase 0x7D shows
 * the three monsters of a side in the tiles at the bottom (A CHECK, Y FLIP the side, B RETURN; left and right pick the tile, phase_arg) and phase 0x7E
 * the window's rows (up and down pick one, info_row; B goes back). Shoulder buttons turn the window's page (phase_mode), marked by the small orange arrows
 * at the ends of the row of tiles (as in the card menu). The tiles and rows are the card menu's (card_slot_tile, card_trait_row).
 */
static void ui_battle_info(BattleState* b, const PortMouseView* v, int apply, PortUiResult* r)
{
    int i;

    r->known = 1;
    if (ui_box_moving(-1) != 0) {
        r->hold = 1; /* the selection frame is sliding: the handler ignores the pad until it stops */
    }
    if (!v->on_picture) {
        r->suppress = 1;
        return;
    }
    if (pointer_in(v, &k_card_arrow_l) || pointer_in(v, &k_card_arrow_r)) {
        r->click_bits = pointer_in(v, &k_card_arrow_l) ? PAD_L : PAD_R;
        r->prompt = 1;
        return;
    }
    if (b->phase == 0x7D) {
        i = hit_index(v, 3, card_slot_tile);
        if (i >= 0) {
            if (apply && !r->hold && b->phase_arg != i) {
                b->phase_arg = i;
                cursor_sound();
                if (trace()) {
                    printf("[mouse] frame %d: battle info monster %d under the pointer\n", g_frame, i);
                }
            }
            return; /* a click on a tile is A: CHECK */
        }
    } else {
        i = hit_index(v, 3, card_trait_row);
        if (i >= 0 && apply && !r->hold) {
            select_u8(&b->info_row, i, "battle info row");
        }
    }
    r->suppress = 1;
}

/* The HUD anchors of the info window's first tile, first row, left arrow and right arrow in the last frame drawn (the autoplay state line). */
void port_mouse_ui_debug_battle_info(int* tile, int* row, int* arrow_l, int* arrow_r)
{
    const Rect t = card_slot_tile(0);
    const Rect rw = card_trait_row(0);

    *tile = (int)rect_anchor(&t);
    *row = (int)rect_anchor(&rw);
    *arrow_l = (int)rect_anchor(&k_card_arrow_l);
    *arrow_r = (int)rect_anchor(&k_card_arrow_r);
}

static void ui_battle(const PortMouseView* v, int apply, PortUiResult* r)
{
    BattleState* b = &g_battle;
    const int phase = b->phase;
    const Prompt* pr = prompt_at(v);
    const int choosing = phase == 5 || phase == 8 || (phase >= 0x13 && phase <= 0x16);

    r->known = choosing;
    if (pr != NULL) {
        r->known = 1;
        r->click_bits = prompt_button(pr->style);
        r->prompt = 1;
        return;
    }
    if (phase == 0x7D || phase == 0x7E) {
        ui_battle_info(b, v, apply, r);
        return;
    }
    if (phase >= 0x13 && phase <= 0x16 && v->on_picture) {
        float best = 1.0e9f;
        int i, pick = -1;

        for (i = 0; i < g_mk_n; i++) {
            const Marker* m = &g_mk[i];
            float sx, sy, d;

            pointer_screen(v, PORT_ANCHOR_TRACK, &sx, &sy); /* markers follow the 3D view (port_battle_marker_note) */
            d = fmaxf(fabsf(sx - m->cx), fabsf(sy - m->cy));
            if (d <= 56.0f && d < best) {
                best = d;
                pick = i;
            }
        }
        if (pick >= 0 && target_button(g_mk[pick].mon) != 0) {
            r->click_bits = target_button(g_mk[pick].mon);
            r->prompt = 1;
            return;
        }
    }
    if (choosing) {
        r->suppress = 1;
    }
}

/* ---- the map scene's menus ---------------------------------------------------------------------------------------------------- */

/*
 * The base menu (map mode 2) and the unit info window (mode 0, phases 0xB..0x16) move a HudFrame cursor to the selected item. A D-pad
 * step (map_input) changes the selection index, plays 0x9006, jumps the frame's "from" box to where it was (FRAME_SNAP) and raises the
 * input guard MapScene.input_guard, which the HUD lowers when the cursor has arrived: the handler does nothing while it is not 0. The mouse does
 * the same steps for the item under the pointer. Item rectangles are the cursor's own target boxes (map_draw_base_menu and the info window's draw
 * code set cursor.jx..jh per phase from the windows' rectangles: win_* the command window, list_* the garrison list, info_* the unit info).
 *   mode 2  phase 0    the five commands (menu_kind) at win_x + 8, win_y + 8 + 28 k          0xA 0x1E 0x32  the garrison, 4 by 2 (menu_slot)
 *           0x14       the two choices (menu_item) under the list                              0x1F 0x33      the unit's three monsters (menu_mon)
 *           0x20       the three rows of the list (menu_item)                                  0x28           the shop's three rows (menu_item)
 *   mode 0  phase 0xB  the three monsters (tip_mon)  0xC 0x15 0x16  the three skill rows (tip_skill)  0xD  the three monsters (info_mon)
 */
static void select_frame(u8* idx, int item, HudFrame* cur, const char* what)
{
    MapScene* g = &g_map;

    if (*idx == (u8)item) {
        return;
    }
    cursor_sound();
    cur->flags |= 2; /* FRAME_SNAP: the cursor travels from where it was */
    cur->ix = cur->jx;
    cur->iy = cur->jy;
    cur->iw = cur->jw;
    cur->ih = cur->jh;
    g->input_guard++;
    *idx = (u8)item;
    if (trace()) {
        printf("[mouse] frame %d: map %s item %d under the pointer\n", g_frame, what, item);
    }
}

/*
 * The map's button plates (A ATTACK, B RETURN ...) are the rows of a HudPanel (hud_panel_set_row / map_draw_menu_panels, the same layout as the text
 * block's rows: x, y + 32 row, 12 units a glyph + 56 wide, the icon is the button). A click on one presses its button. Where the mouse is the
 * map's pointer (the free cursor and the choice of a destination) the A and Y plates are not clicks: A and Y act at the pointer, which would
 * be on the plate; the others (Z ICON MODE, B) work.
 */
/* The alpha a row of the visible panel is drawn with: a row that both panels agree on (flag i + 20) stays solid while the panel itself fades in
 * (map_menu_panel_set_row, map_draw_menu_panels). */
static int map_panel_row_alpha(const HudPanel* p, int i)
{
    return TestBit(p->flags, i + 0x14) ? 0x80 : (int)p->alpha;
}

/* `*fading` is set when the pointer is on a plate that is still fading in (a hover change rebuilds the panel): the click waits for it. */
static const HudPanel* map_panel_prompt(const PortMouseView* v, int mouse_is_pointer, unsigned* button, int* fading)
{
    const HudPanel* p = &map_menu_panels[map_menu_panel_cur & 1];
    float sx, sy;
    int i;

    *fading = 0;
    if (!TestBit(p->flags, 0) || !v->on_picture) {
        return NULL;
    }
    for (i = 0; i < 6; i++) {
        Rect pr;

        if (p->len[i] == 0 || prompt_button(p->icon[i]) == 0 || (mouse_is_pointer && (prompt_button(p->icon[i]) == PAD_A || prompt_button(p->icon[i]) == PAD_Y))) {
            continue;
        }
        pr = (Rect){ (float)p->x, (float)(p->y + i * 0x20), (float)(p->len[i] * 12 + 0x38), 32.0f };
        pointer_screen(v, rect_anchor(&pr), &sx, &sy);
        if (rect_has(&pr, sx, sy)) {
            if (map_panel_row_alpha(p, i) < 0x70) {
                *fading = 1;
                return NULL;
            }
            *button = prompt_button(p->icon[i]);
            return p;
        }
    }
    return NULL;
}

void port_mouse_ui_debug_map_anchors(int* win, int* list, int* info, int* arrow_up, int* arrow_down, int* tile0)
{
    const MapScene* g = &g_map;
    const Rect t0 = { (float)(g->list_x + 0xF), (float)(g->list_y + 0x62), 60.0f, 44.0f };
    const Rect w = { (float)g->win_x, (float)g->win_y, (float)g->win_w, (float)g->win_h };
    const Rect l = { (float)g->list_x, (float)g->list_y, (float)g->list_w, (float)g->list_h };
    const Rect i = { (float)g->info_x, (float)g->info_y, (float)g->info_w, (float)g->info_h };
    const Rect up = { (float)(g->win_x + 40), (float)(g->win_y + 33), 32.0f, 16.0f };
    const Rect down = { (float)(g->win_x + 40), (float)(g->win_y + 143), 32.0f, 16.0f };

    *win = (int)rect_anchor(&w);
    *list = (int)rect_anchor(&l);
    *info = (int)rect_anchor(&i);
    *arrow_up = (int)rect_anchor(&up);
    *arrow_down = (int)rect_anchor(&down);
    *tile0 = (int)rect_anchor(&t0);
}

int port_mouse_ui_debug_map_panel(int row, int* icon, float* x, float* y, float* w, int* anchor, int* alpha)
{
    const HudPanel* p = &map_menu_panels[map_menu_panel_cur & 1];

    if (row < 0 || row >= 6 || !TestBit(p->flags, 0) || p->len[row] == 0) {
        return 0;
    }
    *alpha = map_panel_row_alpha(p, row);
    *icon = p->icon[row];
    *x = (float)p->x;
    *y = (float)(p->y + row * 0x20);
    *w = (float)(p->len[row] * 12 + 0x38);
    {
        const Rect r = { *x, *y, *w, 32.0f };

        *anchor = (int)rect_anchor(&r);
    }
    return 1;
}

/*
 * The unit list (Z, "ICON MODE": map mode 1, map_draw_sel_panel draws it). Three tabs (P: the player's units, E: the enemy's, C: the bases) in a row at
 * the top and one icon for each unit of the tab below them, 48 units apart (sel_step, which grows from 0 when the list slides in):
 *   tabs   (0x17A + 48 i, 72) 48 by 48         left and right set sel_side (and sel_unit = 0), sound 0x9006
 *   rows   (302, 80 + 48 i) 64 by 48            up and down set sel_unit, sound 0x9006
 * Phases: 0 and 1 the list (1: units are queued with X), 2 choosing the destination of the queue (A sends it), 0xA the status window of the
 * selected unit or base (the list stays usable), 0xB the three monsters of the unit (left and right set stat_mon, no sound change other
 * than 0x9006; the list is frozen). A means something in phases 0, 1 and 2 only, so a click on a row is A there and a selection elsewhere;
 * a click on a tab only selects it (A on the player's units would start a move). The D-pad handlers do nothing while MapScene.input_guard != 0.
 */
static Rect unit_tab(int i)
{
    const Rect r = { (float)(0x17A + i * g_map.sel_step), 72.0f, 48.0f, 48.0f };

    return r;
}

static Rect unit_row(int i)
{
    const Rect r = { 302.0f, (float)(0x50 + i * g_map.sel_step), 64.0f, 48.0f };

    return r;
}

static Rect unit_stat_tile(int i)
{
    const Rect r = { (float)(g_map.stat_x + i * 0x57 + 0xF), (float)(g_map.stat_y + g_map.stat_prog - 0x74), 76.0f, 76.0f };

    return r;
}

static void ui_map_list(const PortMouseView* v, int apply, PortUiResult* r)
{
    MapScene* g = &g_map;
    const int phase = g->phase;
    const int rows = g->sel_side == 0 ? g->player_units : (g->sel_side == 1 ? g->enemy_units : g->node_count);
    int i;

    r->known = 1;
    if (g->input_guard != 0 || g->sel_step != 0x30) {
        r->hold = 1; /* the list is sliding in or the cursor is travelling: the handlers ignore the pad until it stops */
    }
    if (!v->on_picture || g->input_guard != 0 || g->sel_step != 0x30) {
        r->suppress = 1;
        return;
    }
    if (phase == 0xB) {
        i = hit_index(v, 3, unit_stat_tile);
        if (i >= 0 && apply) {
            select_u8(&g->stat_mon, i, "unit list monster");
        }
        r->suppress = 1;
        return;
    }
    if (phase != 0 && phase != 1 && phase != 2 && phase != 0xA) {
        r->suppress = 1;
        return;
    }
    i = hit_index(v, 3, unit_tab);
    if (i >= 0) {
        if (apply && g->sel_side != i) {
            g->sel_unit = 0;
            g->sel_side = (u8)i;
            cursor_sound();
            if (trace()) {
                printf("[mouse] frame %d: unit list tab %d under the pointer\n", g_frame, i);
            }
        }
        r->suppress = 1; /* a click on a tab selects it and presses nothing */
        return;
    }
    i = hit_index(v, rows < 8 ? rows : 8, unit_row);
    if (i >= 0) {
        if (apply) {
            select_u8(&g->sel_unit, i, "unit list row");
        }
        if (phase == 0xA) {
            r->suppress = 1; /* the status window is open: A does nothing there */
        }
        return;
    }
    r->suppress = 1;
}

void port_mouse_ui_debug_unit_list(int* sel_step, int* rows, int* tab_anchor, int* row_anchor, int* stat_anchor)
{
    const MapScene* g = &g_map;
    const Rect tab = { (float)0x17A, 72.0f, 144.0f, 48.0f };
    const Rect row = { 302.0f, 80.0f, 64.0f, 48.0f };
    const Rect stat = { (float)g->stat_x, (float)g->stat_y, (float)g->stat_w, (float)g->stat_prog };

    *sel_step = g->sel_step;
    *rows = g->sel_side == 0 ? g->player_units : (g->sel_side == 1 ? g->enemy_units : g->node_count);
    *tab_anchor = (int)rect_anchor(&tab);
    *row_anchor = (int)rect_anchor(&row);
    *stat_anchor = (int)rect_anchor(&stat);
}

static void ui_map(const PortMouseView* v, int apply, int wheel, PortUiResult* r)
{
    MapScene* g = &g_map;
    Rect rc[8];
    int n = 0, i;
    u8* idx = NULL;
    HudFrame* cur = NULL;
    const char* what = "menu";
    unsigned plate_button = 0;
    int plate_fading = 0;
    const HudPanel* plate;

    if (g->mode == 1 && (g->phase == 0 || g->phase == 1)) {
        r->right_bits = PAD_Z; /* the unit list's "back" is Z (3D MODE): B does nothing in the list, so a right click leaves it */
    }
    /* where the mouse is the map's pointer (the free cursor, the choice of a destination), A and Y act at the pointer, which would be on the plate:
     * those plates are not clicks */
    plate = map_panel_prompt(v, (g->mode == 0 && g->phase < 0xA) || (g->mode == 2 && g->phase == 0xB) || g->mode == 0x3E7, &plate_button, &plate_fading);
    if (plate == NULL && plate_fading) {
        r->known = 1;
        r->suppress = 1;
        r->hold = 1; /* the plate under the pointer is fading in: the click waits and then presses its button */
        return;
    }
    if (plate != NULL) {
        r->known = 1;
        r->prompt = 1;
        r->click_bits = plate_button;
        return;
    }

    if (g->mode == 1) {
        ui_map_list(v, apply, r);
        return;
    }
    if (g->mode == 2) {
        const MapNode* node = (const MapNode*)g_map_units[2][g->menu_base].data;

        if (node == NULL) {
            return;
        }
        cur = &g->cursor;
        switch (g->phase) {
        case 0:
            if (node->owner != 0) {
                return;
            }
            for (i = 0; i < 5; i++) {
                const Rect t = { (float)(g->win_x + 8), (float)(g->win_y + i * 0x1C + 8), (float)0x78, 28.0f };

                rc[n++] = t;
            }
            idx = &g->menu_kind;
            what = "base command";
            break;
        case 0xA:
        case 0x1E:
        case 0x32:
            for (i = 0; i < 8 && i < (int)node->garrison_count; i++) {
                const Rect t = { (float)(g->list_x + i % 4 * 0x40 + 0xF), (float)(g->list_y + i / 4 * 0x30 + 0x62), 60.0f, 44.0f };

                rc[n++] = t;
            }
            idx = &g->menu_slot;
            what = "garrison unit";
            break;
        case 0x14:
        case 0x1F:
        case 0x33:
            for (i = 0; i < (g->phase == 0x14 ? 2 : 3); i++) {
                const Rect t = { (float)(g->list_x + i * 0x57 + 0xF), (float)(g->list_y + (g->list_h - 0x74)), 76.0f, 76.0f };

                rc[n++] = t;
            }
            idx = g->phase == 0x14 ? &g->menu_item : &g->menu_mon;
            what = "list tile";
            break;
        case 0x20:
            for (i = 0; i < 3; i++) {
                const Rect t = { (float)(g->list_x + 8), (float)(g->list_y + i * 0x1C + 0xD6), (float)0x108, 28.0f };

                rc[n++] = t;
            }
            idx = &g->menu_item;
            what = "list row";
            break;
        case 0x28:
            for (i = 0; i < 3; i++) {
                Rect t = { (float)(g->win_x + 8), (float)(g->win_y + i * 0x1C + 0x45), (float)0x130, 28.0f };

                if (node->shop[i].skill == 0xFF) {
                    t.w = 0.0f; /* an empty shelf is not a target (the row numbers stay) */
                }
                rc[n++] = t;
            }
            idx = &g->menu_item;
            what = "shop row";
            break;
        default:
            return;
        }
    } else if (g->mode == 0) {
        cur = &g->info_cursor;
        switch (g->phase) {
        case 0xB:
        case 0xD:
            for (i = 0; i < 3; i++) {
                const Rect t = { (float)(g->info_x + i * 0x57 + 0xF), (float)(g->info_y + 0x14E), 76.0f, 76.0f };

                rc[n++] = t;
            }
            idx = g->phase == 0xB ? &g->tip_mon : &g->info_mon;
            what = "unit info monster";
            break;
        case 0xC:
        case 0x15:
        case 0x16:
            for (i = 0; i < 3; i++) {
                const Rect t = { (float)(g->info_x + 8), (float)(g->info_y + i * 0x1C + 0xF2), (float)0x108, 28.0f };

                rc[n++] = t;
            }
            idx = &g->tip_skill;
            what = "unit info skill";
            break;
        default:
            return;
        }
    } else {
        return;
    }
    r->known = 1;
    if (g->input_guard != 0) {
        r->hold = 1; /* the cursor is travelling: the handler ignores the pad until it arrives */
    }
    if (g->mode == 2 && g->phase == 0x14 && v->on_picture) {
        /*
         * "What do you want to build?": up and down (the D-pad) step through the seven facilities of the picture (menu_slot, wrapping), the two
         * orange arrows above and below the picture (96 by 96 at win_x + 8, win_y + 48) are those two buttons, and the wheel is a step a notch;
         * left and right pick the garrison's facility slot (the two tiles below, menu_item: the tiles are the layout above).
         */
        const Rect up = { (float)(g->win_x + 40), (float)(g->win_y + 33), 32.0f, 16.0f };
        const Rect down = { (float)(g->win_x + 40), (float)(g->win_y + 143), 32.0f, 16.0f };

        if (pointer_in(v, &up) || pointer_in(v, &down)) {
            r->click_bits = pointer_in(v, &up) ? PAD_UP : PAD_DOWN;
            r->prompt = 1;
            return;
        }
        if (wheel != 0 && apply && g->input_guard == 0) {
            int t = (((int)g->menu_slot - wheel) % 7 + 7) % 7;

            cursor_sound();
            cur->flags |= 2; /* FRAME_SNAP, as the D-pad's step does */
            cur->ix = cur->jx;
            cur->iy = cur->jy;
            cur->iw = cur->jw;
            cur->ih = cur->jh;
            g->input_guard++;
            g->menu_slot = (u8)t;
            if (trace()) {
                printf("[mouse] frame %d: facility %d under the wheel\n", g_frame, t);
            }
        }
    }
    if (v->on_picture) {
        for (i = 0; i < n; i++) {
            if (rc[i].w > 0.0f && pointer_in(v, &rc[i])) {
                if (apply && g->input_guard == 0) {
                    select_frame(idx, i, cur, what);
                }
                return;
            }
        }
    }
    if (trace() && v->left) {
        float px, py;

        pointer_screen(v, n > 0 ? rect_anchor(&rc[0]) : PORT_ANCHOR_CENTER, &px, &py);
        printf("[mouse] frame %d: no item of the map's menu (mode %d phase %x, %d items, first %.0f,%.0f %.0fx%.0f, anchor %d, pointer %.1f,%.1f, picture %d)\n", g_frame,
               (int)g->mode, (int)g->phase, n, n > 0 ? rc[0].x : 0.0f, n > 0 ? rc[0].y : 0.0f, n > 0 ? rc[0].w : 0.0f, n > 0 ? rc[0].h : 0.0f,
               n > 0 ? (int)rect_anchor(&rc[0]) : -1, px, py, v->on_picture);
    }
    r->suppress = 1;
}

/* ---- the memory card dialogs (YES / NO) ------------------------------------------------------------------------------------- */

/*
 * The save and load dialogs of the hub and the title (save_msg_draw, src/game/save.c) are one message window with two labels under the text,
 * 252 units down (plus half of what the message is taller than 96): the left one is choice 1, the right one choice -1, and the pad's
 * left and right set SaveCtx.choice (no sound). A means the highlighted label. While SaveCtx.choice is 0 there is no choice and a click is A
 * (the messages "PRESS THE A BUTTON ..."). The labels' centres are 198 - half_w and 466 + half_w (half_w: half of what the message is wider
 * than 504); the cursor frame is the label plus 8 on both sides, so a hit area of 240 units around each centre covers it.
 */
static int ui_save_dialog(const PortMouseView* v, int apply, PortUiResult* r)
{
    SaveCtx* ctx = (SaveCtx*)save_get_ctx();
    u16 buf[0x12C];
    float tw = 0.0f, th = 0.0f, half_w = 0.0f, half_h = 0.0f;
    Rect left, right;
    int count;

    if (ctx == NULL || (ctx->choice != 1 && ctx->choice != -1) || ctx->shown_message == 0) {
        return 0;
    }
    count = text_get_message(0x12C, buf, ctx->shown_message);
    text_measure(count, buf, &tw, &th, 24.0f, 24.0f, 0.0f);
    if (th > 96.0f) {
        half_h = (th - 96.0f) / 2.0f;
    }
    if (tw > 504.0f) {
        half_w = (tw - 504.0f) / 2.0f;
    }
    left = (Rect){ 198.0f - half_w - 120.0f, 252.0f + half_h - 6.0f, 240.0f, 44.0f };
    right = (Rect){ 466.0f + half_w - 120.0f, 252.0f + half_h - 6.0f, 240.0f, 44.0f };
    r->known = 1;
    if (v->on_picture) {
        if (pointer_in(v, &left)) {
            if (apply && ctx->choice != 1) {
                ctx->choice = 1;
                cursor_sound(); /* the handler's SE_CURSOR */
            }
            return 1;
        }
        if (pointer_in(v, &right)) {
            if (apply && ctx->choice != -1) {
                ctx->choice = -1;
                cursor_sound();
            }
            return 1;
        }
    }
    r->suppress = 1;
    return 1;
}

int port_mouse_ui_debug_prompt(int i, int* style, float* x, float* y, float* w, int* alpha, int* anchor)
{
    if (i < 0 || i >= g_np_now_n) {
        return 0;
    }
    *style = g_np_now[i].style;
    *x = g_np_now[i].r.x;
    *y = g_np_now[i].r.y;
    *w = g_np_now[i].r.w;
    *alpha = g_np_now[i].alpha;
    *anchor = (int)rect_anchor(&g_np_now[i].r);
    return 1;
}

int port_mouse_ui_debug_marker(int i, int* side, int* mon, float* cx, float* cy, int* anchor)
{
    if (i < 0 || i >= g_mk_now_n) {
        return 0;
    }
    *side = g_mk_now[i].side;
    *mon = g_mk_now[i].mon;
    *cx = g_mk_now[i].cx;
    *anchor = (int)PORT_ANCHOR_TRACK; /* markers follow the 3D view (port_battle_marker_note) */
    *cy = g_mk_now[i].cy;
    return 1;
}

/* ---- the hub: the world map's menu and the options window ----------------------------------------------------------------------- */

/*
 * Scene 5 is the story's world map. Between the script's windows (a click is A there) it shows four button plates on the right, drawn at
 * fixed places by the hub's own code: A ASSEMBLE TEAM, Y CONFIG, Z SAVE, START START BATTLE. hub_update_menu reads those buttons while the
 * script's menu flag is up and no window waits (game_get_flags() & 2, not & 0x80, mode 0): a click on a plate presses its button.
 * The options window (mode 2, CONFIG) has four rows, opt_row: the sound type (STEREO / MONO, opt_stereo), the two volumes (bars, set through
 * snd_set_vol_b and snd_set_vol_a in steps of 1 of 127) and SWAP MODE (ON / OFF, opt_swap_off); the D-pad's left and right change the row's value
 * through the same calls. Here a click on a value sets it (a click on a slider's bar sets the volume where it points, and dragging goes on
 * doing so) and is not A: A closes the window and keeps the values, B closes it and puts the old ones back, and both are plates on the right.
 */
static Rect hub_plate(int i)
{
    static const Rect plates[4] = { { 424.0f, 228.0f, 204.0f, 34.0f }, { 424.0f, 258.0f, 132.0f, 34.0f }, { 424.0f, 288.0f, 112.0f, 34.0f },
                                    { 424.0f, 355.0f, 204.0f, 34.0f } };

    return plates[i];
}

static Rect hub_opt_plate(int i)
{
    static const Rect plates[2] = { { 424.0f, 260.0f, 134.0f, 34.0f }, { 424.0f, 323.0f, 134.0f, 34.0f } };

    return plates[i];
}

static int g_hub_drag; /* 0, or 1 + the row of the slider being dragged */

static void hub_set_volume(int row, float px, const Rect* bar)
{
    float f = (px - (bar->x + 4.0f)) / 242.0f;
    int v;

    f = f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
    v = (int)(f * 127.0f + 0.5f);
    if (row == 1) {
        if (snd_get_vol_b() != v) {
            snd_set_vol_b(v);
        }
    } else if (snd_get_vol_a() != v) {
        snd_set_vol_a(v);
    }
}

static void ui_hub(const PortMouseView* v, int apply, int pressed, PortUiResult* r)
{
    HubScene* h = &g_hub;
    float sx, sy;
    int i;

    pointer_screen(v, PORT_ANCHOR_CENTER, &sx, &sy);
    if (h->mode == 2) {
        static const unsigned plate_buttons[2] = { PAD_A, PAD_B };
        const Rect bars[2] = { { (float)(h->opt_x + 0x19), (float)(h->opt_y + 0x7B), 250.0f, 28.0f },
                               { (float)(h->opt_x + 0x19), (float)(h->opt_y + 0xC6), 250.0f, 28.0f } };
        static const int band_top[5] = { 0x10, 0x58, 0xA6, 0xF1, 0x13C };
        int row = -1;

        r->known = 1;
        if (!v->on_picture) {
            r->suppress = 1;
            return;
        }
        for (i = 0; i < 2; i++) {
            const Rect pl = hub_opt_plate(i);

            if (rect_has(&pl, sx, sy)) {
                r->click_bits = plate_buttons[i];
                r->prompt = 1;
                return;
            }
        }
        for (i = 0; i < 4; i++) {
            if (sx >= (float)h->opt_x && sx < (float)(h->opt_x + h->opt_w) && sy >= (float)(h->opt_y + band_top[i]) &&
                sy < (float)(h->opt_y + band_top[i + 1])) {
                row = i;
            }
        }
        if (!v->left) {
            g_hub_drag = 0;
        }
        if (row >= 0) {
            if (apply && h->opt_row != row) {
                h->opt_row = (u8)row;
                cursor_sound();
            }
            if (row == 1 || row == 2) {
                const Rect* bar = &bars[row - 1];

                if (rect_has(bar, sx, sy) && (pressed || v->left)) {
                    g_hub_drag = row + 1;
                }
            }
            if (g_hub_drag != 0) {
                hub_set_volume(g_hub_drag - 1, sx, &bars[g_hub_drag - 2]);
            } else if (pressed && v->left && (row == 0 || row == 3)) {
                const int right = sx >= (float)(h->opt_x + h->opt_w / 2);

                if (row == 0) {
                    h->opt_stereo = (u8)right;
                    snd_set_stereo(1 - h->opt_stereo);
                } else {
                    h->opt_swap_off = (u8)right;
                    game_set_swap_off(h->opt_swap_off);
                }
            }
        }
        r->suppress = 1; /* what a click does here is set a value; A and B are the plates */
        return;
    }
    if (h->mode == 0 && (game_get_flags() & 2) && !(game_get_flags() & 0x80) && !TestBit(h->info_flags, 0)) {
        static const unsigned buttons[4] = { PAD_A, PAD_Y, PAD_Z, PAD_START };

        r->known = 1;
        if (v->on_picture) {
            for (i = 0; i < 4; i++) {
                const Rect pl = hub_plate(i);

                if (rect_has(&pl, sx, sy)) {
                    r->click_bits = buttons[i];
                    r->prompt = 1;
                    return;
                }
            }
        }
        r->suppress = 1;
    }
}

/* ---- the entry point --------------------------------------------------------------------------------------------------------- */

static unsigned g_serial, g_presses;
static int g_apply_retry; /* ticks the selection is still asked for after the pointer moved (see port_mouse_ui_resolve) */
static unsigned g_retry_screen;

/* Which page of which screen is up: the retry above ends when it changes. */
static unsigned screen_key(void)
{
    switch (g_sys.cur_scene) {
    case SCENE_CARD_MENU_A:
    case SCENE_CARD_MENU_B:
        return 0x100u | g_cmenu.mode[0];
    case SCENE_MAP:
        return 0x200u | ((unsigned)g_map.mode << 12) | ((unsigned)g_map.phase & 0xFFFu);
    case SCENE_BATTLE:
        return 0x300u | ((unsigned)g_battle.phase << 12);
    case SCENE_HUB:
        return 0x400u | (unsigned)g_hub.mode;
    default:
        return (unsigned)g_sys.cur_scene;
    }
}

void port_mouse_ui_begin_tick(int game_frame)
{
    memset(g_np, 0, sizeof(g_np));
    memcpy(g_np, g_np_now, sizeof(g_np_now[0]) * (size_t)g_np_now_n);
    g_np_n = g_np_now_n;
    g_np_now_n = 0;
    memcpy(g_mk, g_mk_now, sizeof(g_mk_now[0]) * (size_t)g_mk_now_n);
    g_mk_n = g_mk_now_n;
    g_mk_now_n = 0;
    g_frame = game_frame;
}

void port_mouse_ui_resolve(const PortMouseView* v, PortUiResult* r)
{
    PortMouseOptions o;
    int pressed, apply, wheel, moved;

    memset(r, 0, sizeof(*r));
    wheel = port_mouse_take_menu_wheel();
    if (!v->enabled || !v->present) {
        return;
    }
    port_mouse_options(&o);
    pressed = v->presses != g_presses;
    g_presses = v->presses;
    /* the selection follows the pointer when it moved or a button went down (or the wheel turned); with hover off only a click selects */
    /* The anchors the hit tests use are those of the frame before: a pointer that moves while a window's cursor travels is tested against clusters
     * that may be one tick stale, so the selection is asked for again on the next three ticks (it changes only when the item differs). */
    moved = v->serial != g_serial;
    if (moved) {
        g_apply_retry = 3;
        g_retry_screen = screen_key(); /* only on the screen the pointer moved on: a page change in between is not a place to select */
    }
    if (g_apply_retry > 0 && screen_key() != g_retry_screen) {
        g_apply_retry = 0;
    }
    apply = (moved || wheel != 0 || (g_apply_retry > 0 && o.hover_select)) && (o.hover_select || pressed);
    if (!moved && g_apply_retry > 0) {
        g_apply_retry--;
    }
    g_serial = v->serial;
    if (sys_paused_get() != 0) {
        /* The pause screen (START on the map): the main loop draws "PAUSE" over a snapshot and waits for START (src/game/main.c). A click
         * anywhere is that START. */
        r->known = 1;
        r->prompt = 1;
        r->click_bits = PAD_START;
        return;
    }
    if ((g_sys.cur_scene == SCENE_HUB || g_sys.cur_scene == SCENE_TITLE) && ui_save_dialog(v, apply, r)) {
        return;
    }
    switch (g_sys.cur_scene) {
    case SCENE_CARD_MENU_A:
    case SCENE_CARD_MENU_B:
        ui_card_menu(v, apply, pressed, wheel, r);
        break;
    case SCENE_BATTLE:
        ui_battle(v, apply, r);
        break;
    case SCENE_MAP:
        ui_map(v, apply, wheel, r);
        break;
    case SCENE_HUB:
        ui_hub(v, apply, pressed, r);
        break;
    default:
        break;
    }
}

/* ---- for the self test ------------------------------------------------------------------------------------------------------- */

int port_mouse_ui_test_card_rect(int kind, int index, float* x, float* y, float* w, float* h)
{
    Rect r;

    switch (kind) {
    case 0: r = card_marshal_tile(index); break;
    case 1: r = card_slot_tile(index); break;
    case 2: r = card_trait_row(index); break;
    case 3: r = card_skill_slot(index); break;
    case 4: r = card_skill_row(index); break;
    case 5: r = card_grid_cell(index); break;
    case 6: r = k_card_icon_l; break;
    case 7: r = k_card_icon_r; break;
    case 8: r = card_sort_icon(index); break;
    case 9: r = k_card_arrow_l; break;
    case 10: r = k_card_arrow_r; break;
    default: return 0;
    }
    *x = r.x;
    *y = r.y;
    *w = r.w;
    *h = r.h;
    return 1;
}
