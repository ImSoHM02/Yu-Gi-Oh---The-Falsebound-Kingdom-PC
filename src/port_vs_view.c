/*
 * How a versus match looks to each player (lane OV6): the win screen's state, the guest's mirrored view and pad swap, the view
 * settings. docs/versus-online.md "The view". Presentation only: nothing here writes game state; the matrices and lights are changed
 * on their way to GX (copies), the pad before it is sent (so both PCs run the same, swapped, input).
 */
#include "port_vs_view.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/pad.h>
#include <sysdolphin/baselib/cobj.h>
#include <game/battle.h>
#include <game/battle_types.h>
#include <game/camera.h>
#include <game/game.h>
#include <game/model.h>

#include "port_menu.h"
#include "port_screenshot.h"
#include "port_settings.h"
#include "port_time.h"
#include "port_vs_cam.h"
#include "port_vs_online.h"

extern BattleState g_battle; /* battle.c */

int port_vs_mirror_on;

static const char* const k_mirror_names[] = { "off", "on", NULL };

static const PortSettingDef k_settings[] = {
    { "versus.bottom_side", PORT_SETTING_BOOL, "Versus", "Show my side at the bottom", 1, 0, NULL, 0, 0, 0, 0, NULL,
      "online, as the guest: your own plates at the bottom of the battle screen, where the host sees its own (presentation only)" },
    { "versus.mirror", PORT_SETTING_ENUM, "Versus", "Turn the arena for the guest", 1, 0, NULL, 0, 0, 0, 0, k_mirror_names,
      "online, as the guest: the battle drawn from your own end of the arena, left and right swapped to match (presentation only; "
      "docs/versus-online.md \"The view\")" },
    { "versus.free_camera", PORT_SETTING_BOOL, "Versus", "Free camera", 1, 0, NULL, 0, 0, 0, 0, NULL,
      "in a versus battle or a replay: hold Z (Tab) and move the C-stick (I J K L) to look around, L and R (Q and E) to zoom; the "
      "view eases back when Z is let go, a tap of Z resets it. Your own screen only (docs/versus-online.md \"The free camera\")" },
};

void port_vs_view_define_settings(void)
{
    size_t i;

    for (i = 0; i < sizeof(k_settings) / sizeof(k_settings[0]); i++) {
        port_settings_define(&k_settings[i]);
    }
}

/* ---- test hooks -------------------------------------------------------------------------------------------------------------- */

enum { TEST_NONE, TEST_MIRROR, TEST_ALTERNATE };

static struct {
    int read;
    int mode;           /* PORT_VS_VIEW_TEST */
    char shots[400];    /* PORT_VS_VIEW_SHOTS */
    int shot_n;
    int shot_at;        /* PORT_VS_VIEW_SHOT_AT=<tick>: one more shot at that tick of every battle (VSCAM: a culling case both ways) */
} T;

static void test_read(void)
{
    const char* v;

    if (T.read) {
        return;
    }
    T.read = 1;
    v = getenv("PORT_VS_VIEW_TEST");
    if (v != NULL && strcmp(v, "mirror") == 0) {
        T.mode = TEST_MIRROR;
    } else if (v != NULL && strcmp(v, "alternate") == 0) {
        T.mode = TEST_ALTERNATE;
    }
    v = getenv("PORT_VS_VIEW_SHOTS");
    if (v != NULL) {
        snprintf(T.shots, sizeof(T.shots), "%s", v);
    }
    v = getenv("PORT_VS_VIEW_SHOT_AT");
    T.shot_at = v != NULL ? atoi(v) : 0;
    if (T.mode != TEST_NONE || T.shots[0] != '\0') {
        printf("[vsview] test hooks: %s%s%s\n", T.mode == TEST_MIRROR ? "the mirror forced" : T.mode == TEST_ALTERNATE ? "the mirror every other 10 ticks" : "",
               T.shots[0] != '\0' ? ", screenshots in " : "", T.shots);
    }
}

static const char* role_name(void)
{
    int side = port_vso_my_side();

    return side == 0 ? "host" : side == 1 ? "guest" : "local";
}

static void shot(const char* tag)
{
    char path[600];

    if (T.shots[0] == '\0') {
        return;
    }
    snprintf(path, sizeof(path), "%s/%s_view_%02d_%s.png", T.shots, role_name(), ++T.shot_n, tag);
    printf("[vsview] screenshot %s: %s\n", path, port_screenshot_png(path) ? "ok" : "failed");
}

/* ---- the mirror ---------------------------------------------------------------------------------------------------------------- */

static struct {
    int battle_ticks;    /* ticks the battle scene has been up (0 outside it) */
    int on;              /* the setting or the test asks for the turned view in this battle */
    int pad_swap;        /* this tick: the local pad's left and right are swapped */
    int arena;
    uint8_t billboard[10]; /* per matrix slot (GX_PNMTX0..9): the last position matrix loaded there kept its turn */
    uint64_t pos_loads, pos_mirrored, pos_billboards, pos_screen;
    uint32_t swapped; /* pad reads whose left or right this view swapped */
    int result_ticks; /* ticks of the battle's result phases 0x81-0x83 */
    int view_side;    /* D7: the side drawn at the bottom this tick (1: the guest with versus.bottom_side) */
    int turned;       /* this tick: the arena is turned (port_vs_mirror_on is also set by the free camera) */
    int logged;
    /* the culling's evidence (docs/versus-online.md "The free camera"): ticks drawn with another view, and model slots the game's
     * own view culls though they are inside the drawn one (missing from the picture) or keeps though outside it (only overdraw) */
    unsigned drawn_ticks, cull_missed, cull_extra;
    int cull_shot; /* 1: the first culled-but-visible tick of the battle wants a shot (PORT_VS_VIEW_SHOTS), 2: taken */
} M;

/* Once per tick drawn with another view: model_is_in_view (a pure test of a slot's sphere against a view) with the game's view and
 * with the drawn one. With the proposed model_view_hook in place both answer for the drawn view and the counts stay 0. */
static void view_transform(const float view[3][4], float w[3][4], float inv[3][4]);
static void mul34(const float a[3][4], const float b[3][4], float out[3][4]);
static void cull_count(void)
{
    HSD_CObj* cam = cam_get_cobj(0);
    float(*v)[4];
    float w[3][4], d[3][4];
    int slot;

    if (cam == NULL) {
        return;
    }
    v = (float(*)[4])HSD_CObjGetViewingMtxPtrDirect(cam);
    view_transform((const float(*)[4])v, w, NULL);
    mul34((const float(*)[4])w, (const float(*)[4])v, d);
    M.drawn_ticks++;
    for (slot = 0; slot < MODEL_SLOT_COUNT; slot++) {
        int a = model_is_in_view(slot, NULL, v, 0.0f) != 0;
        int b = model_is_in_view(slot, NULL, d, 0.0f) != 0;

        if (!a && b) {
            if (M.cull_missed == 0) {
                printf("[vsview] culling: battle tick %d, model slot %d is inside the drawn view but culled by the game's\n",
                       M.battle_ticks, slot);
            }
            M.cull_missed++;
            M.cull_shot = M.cull_shot == 0 ? 1 : M.cull_shot;
        }
        M.cull_extra += (unsigned)(a && !b);
    }
}

void port_vs_mirror_matrix(const float v[3][4], float out[3][4])
{
    /* R is the half turn about the world's y axis through the origin (the sides are placed mirrored through it: x and z negated,
     * battle_mon_place); in view space W = V R V^-1 is the half turn about the axis through V's origin image (the translation column)
     * along the world's up (V's y column): W(x) = Rw (x - c) + c, Rw = 2 u u^T - I. */
    float u[3] = { v[0][1], v[1][1], v[2][1] };
    float c[3] = { v[0][3], v[1][3], v[2][3] };
    float len = sqrtf(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
    int r, k;

    if (len > 0.0f) {
        u[0] /= len;
        u[1] /= len;
        u[2] /= len;
    }
    for (r = 0; r < 3; r++) {
        float t = c[r];

        for (k = 0; k < 3; k++) {
            out[r][k] = 2.0f * u[r] * u[k] - (r == k ? 1.0f : 0.0f);
            t -= out[r][k] * c[k];
        }
        out[r][3] = t;
    }
}

static void mul34(const float a[3][4], const float b[3][4], float out[3][4])
{
    int r, k;

    for (r = 0; r < 3; r++) {
        for (k = 0; k < 4; k++) {
            out[r][k] = a[r][0] * b[0][k] + a[r][1] * b[1][k] + a[r][2] * b[2][k] + (k == 3 ? a[r][3] : 0.0f);
        }
    }
}

/* The view-space transform from the game's picture to the one drawn on this PC, for the game's view `view`: the guest's half turn W
 * (when turned), then the free camera's orbit O about the result (port_vs_cam.c): O W. Rigid; `inv` (may be NULL) gets its inverse.
 * Kept for the last view: the matrix loads of a frame all ask with the same one. */
static void view_transform(const float view[3][4], float w[3][4], float inv[3][4])
{
    static struct {
        int valid, turned;
        unsigned gen;
        float view[3][4], w[3][4], inv[3][4];
    } cache;

    if (!cache.valid || cache.turned != M.turned || cache.gen != port_vs_cam_generation() ||
        memcmp(cache.view, view, sizeof(cache.view)) != 0) {
        float t[3][4], base[3][4], o[3][4];

        if (M.turned) {
            port_vs_mirror_matrix(view, t);
        } else {
            memset(t, 0, sizeof(t));
            t[0][0] = t[1][1] = t[2][2] = 1.0f;
        }
        if (port_vs_cam_active()) {
            mul34((const float(*)[4])t, view, base);
            port_vs_cam_offset((const float(*)[4])base, view, o);
            mul34((const float(*)[4])o, (const float(*)[4])t, cache.w);
        } else {
            memcpy(cache.w, t, sizeof(t));
        }
        port_vs_cam_rigid_inverse((const float(*)[4])cache.w, cache.inv);
        memcpy(cache.view, view, sizeof(cache.view));
        cache.turned = M.turned;
        cache.gen = port_vs_cam_generation();
        cache.valid = 1;
    }
    memcpy(w, cache.w, sizeof(cache.w));
    if (inv != NULL) {
        memcpy(inv, cache.inv, sizeof(cache.inv));
    }
}

static int current_w_inv(float w[3][4], float inv[3][4])
{
    HSD_CObj* cur = HSD_CObjGetCurrent();
    HSD_CObj* cam = cam_get_cobj(0);
    MtxPtr view;

    if (cur == NULL || cur != cam) {
        return 0; /* the shadow map's camera, the HUD's, a model or event camera: drawn as it is */
    }
    view = HSD_CObjGetViewingMtxPtrDirect(cur);
    if (view == NULL) {
        return 0;
    }
    view_transform((const float(*)[4])view, w, inv);
    return 1;
}

static int current_w(float w[3][4])
{
    return current_w_inv(w, NULL);
}

int port_vs_mirror_screen_mtx(const float in[3][4])
{
    /* gfx_begin_frame's prim slot 2 (y and z flipped, no translation): the screen-space prims (gfx_draw_screen_copy,
     * gfx_draw_main_tex_fullscreen, gfx_fill_backdrop, the full-screen layers of the HUD and the effects) sit on the screen, not in the
     * arena. Turned, they left the screen: a monster's entry copies the picture to a texture, clears it and draws the copy back with this
     * matrix, so the guest saw a black arena for most of a battle's first three seconds (lane FLASH144). A model-view matrix of the
     * battle camera is never exactly this one. */
    return in[0][0] == 1.0f && in[1][1] == -1.0f && in[2][2] == -1.0f && in[0][1] == 0.0f && in[0][2] == 0.0f && in[0][3] == 0.0f &&
           in[1][0] == 0.0f && in[1][2] == 0.0f && in[1][3] == 0.0f && in[2][0] == 0.0f && in[2][1] == 0.0f && in[2][3] == 0.0f;
}

int port_vs_mirror_pos_mtx(const float in[3][4], float out[3][4], uint32_t id)
{
    float w[3][4];
    float zl;
    unsigned slot = id / 3u;
    int identity;

    if (!current_w(w)) {
        return 0;
    }
    M.pos_loads++;
    if (port_vs_mirror_screen_mtx(in)) {
        if (slot < 10u) {
            M.billboard[slot] = 1; /* its normal matrix is left alone too */
        }
        M.pos_screen++;
        return 0;
    }
    zl =sqrtf(in[0][2] * in[0][2] + in[1][2] * in[1][2] + in[2][2] * in[2][2]);
    identity = in[0][0] == 1.0f && in[1][1] == 1.0f && in[2][2] == 1.0f && in[0][1] == 0.0f && in[0][2] == 0.0f && in[1][0] == 0.0f &&
               in[1][2] == 0.0f && in[2][0] == 0.0f && in[2][1] == 0.0f && in[0][3] == 0.0f && in[1][3] == 0.0f && in[2][3] == 0.0f;
    if (!identity && zl > 0.0f && fabsf(in[0][2]) < 1e-3f * zl && fabsf(in[1][2]) < 1e-3f * zl && in[2][2] > 0.0f) {
        /* a billboard (its z axis is the view's): it faces the camera wherever it is drawn, so it keeps its turn and only moves */
        int r;

        memcpy(out, in, sizeof(float) * 12);
        for (r = 0; r < 3; r++) {
            out[r][3] = w[r][0] * in[0][3] + w[r][1] * in[1][3] + w[r][2] * in[2][3] + w[r][3];
        }
        if (slot < 10u) {
            M.billboard[slot] = 1;
        }
        M.pos_billboards++;
        return 1;
    }
    mul34(w, in, out);
    if (slot < 10u) {
        M.billboard[slot] = 0;
    }
    M.pos_mirrored++;
    return 1;
}

float (*port_vs_view_screen_view(float (*view)[4]))[4]
{
    /* D9 (decomp d724e027): the view battle_popups_draw and battle_draw_hud's target markers project with. On the turned guest, V R = W V
     * (W from this same view), a copy: the game's matrix is never written. Draw only. */
    static float turned[3][4];
    float w[3][4];

    if (!port_vs_mirror_on || view == NULL) {
        return view;
    }
    view_transform((const float(*)[4])view, w, NULL); /* the turn and the free camera (VSCAM): the popups and markers follow both */
    mul34(w, (const float(*)[4])view, turned);
    return turned;
}

float (*port_vs_view_cull_view(float (*view)[4]))[4]
{
    /* VSCAM, the answer for the decomp hook model_view_hook (proposed, not in the pinned decomp yet: docs/versus-online.md "The free
     * camera"): model_is_in_view and math_view_depth cull and depth-sort the model slots with the battle camera's view; while this PC
     * draws another one (the turn, the free camera) they get that one, W V (a copy), so a monster inside the drawn view is not left out
     * and translucent models sort for the camera that is drawn. Any other view (the shadow camera's, a model camera's) as it is. */
    static float drawn[3][4];
    HSD_CObj* cam;
    float w[3][4];

    if (!port_vs_mirror_on || view == NULL) {
        return view;
    }
    cam = cam_get_cobj(0);
    if (cam == NULL || memcmp(view, HSD_CObjGetViewingMtxPtrDirect(cam), sizeof(drawn)) != 0) {
        return view;
    }
    view_transform((const float(*)[4])view, w, NULL);
    mul34(w, (const float(*)[4])view, drawn);
    return drawn;
}

int port_vs_mirror_inv_view(const float inv[3][4], float out[3][4])
{
    float w[3][4], winv[3][4];

    if (!current_w_inv(w, winv)) {
        return 0;
    }
    /* the shadow receivers' matrix is tobj->mtx * V^-1 applied to view-space positions; those are W's now (the turn and the free
     * camera), so V^-1 W^-1 reads the shadow map where the game's view did (the turn alone is its own inverse) */
    mul34(inv, (const float(*)[4])winv, out);
    return 1;
}

int port_vs_mirror_nrm_mtx(const float in[3][4], float out[3][4], uint32_t id)
{
    float w[3][4];
    unsigned slot = id / 3u;
    int r, k;

    if (!current_w(w) || (slot < 10u && M.billboard[slot])) {
        return 0;
    }
    for (r = 0; r < 3; r++) {
        for (k = 0; k < 3; k++) {
            out[r][k] = w[r][0] * in[0][k] + w[r][1] * in[1][k] + w[r][2] * in[2][k];
        }
        out[r][3] = in[r][3];
    }
    return 1;
}

void port_vs_mirror_light_pos(float* x, float* y, float* z)
{
    float w[3][4];
    float p[3];
    int r;

    if (!current_w(w)) {
        return;
    }
    p[0] = *x;
    p[1] = *y;
    p[2] = *z;
    for (r = 0; r < 3; r++) {
        float v = w[r][0] * p[0] + w[r][1] * p[1] + w[r][2] * p[2] + w[r][3];

        *(r == 0 ? x : r == 1 ? y : z) = v;
    }
}

void port_vs_mirror_light_dir(float* x, float* y, float* z)
{
    float w[3][4];
    float p[3];
    int r;

    if (!current_w(w)) {
        return;
    }
    p[0] = *x;
    p[1] = *y;
    p[2] = *z;
    for (r = 0; r < 3; r++) {
        float v = w[r][0] * p[0] + w[r][1] * p[1] + w[r][2] * p[2];

        *(r == 0 ? x : r == 1 ? y : z) = v;
    }
}

/* The battle phases whose left and right move something in the arena (handbook 3.6): the command menu and the card list step the camera
 * grid's columns (4, 5, 8), the target choice steps through the pickable monsters (0x13-0x16). The information window's tiles (9,
 * 0x7D, 0x7E) are a flat row on the screen and stay as they are. */
int port_vs_view_lr_in_arena(int phase)
{
    return phase == 4 || phase == 5 || phase == 8 || (phase >= 0x13 && phase <= 0x16);
}

int port_vs_view_mirrored(void)
{
    return M.turned;
}

int port_vs_view_side(void)
{
    return M.view_side; /* the D7 hook asks this many times per draw: set once per tick */
}

void port_vs_view_tick(int frame)
{
    int in_battle;
    int want;

    (void)frame;
    test_read();
    in_battle = port_vs_active() && g_sys.cur_scene == SCENE_BATTLE;
    port_vs_cam_tick(in_battle); /* VSCAM: the free camera's orbit for this tick */
    if (!in_battle) {
        if (M.battle_ticks != 0 && M.result_ticks != 0) {
            /* the evidence for the win screen's time: how long the game's own result sequence (the exp windows, the jingle, the
             * wait before the pop) kept the battle on the screen */
            printf("[vsview] the battle's result phases (0x81-0x83) lasted %d ticks\n", M.result_ticks);
        }
        M.result_ticks = 0;
        if (M.battle_ticks != 0 && M.on) {
            printf("[vsview] battle over: %llu model-view loads under the 3D camera, %llu turned, %llu billboards moved, %llu screen-space "
                   "left as they are; left and right swapped on %u ticks' pad reads\n",
                   (unsigned long long)M.pos_loads, (unsigned long long)M.pos_mirrored, (unsigned long long)M.pos_billboards,
                   (unsigned long long)M.pos_screen, (unsigned)M.swapped);
        }
        if (M.battle_ticks != 0 && M.drawn_ticks != 0) {
            printf("[vsview] culling: on %u ticks drawn turned or moved, %u model-slot ticks culled by the game's view though inside the "
                   "drawn one, %u drawn though outside it\n",
                   M.drawn_ticks, M.cull_missed, M.cull_extra);
        }
        M.drawn_ticks = M.cull_missed = M.cull_extra = 0;
        M.cull_shot = 0;
        M.battle_ticks = 0;
        M.on = 0;
        M.turned = 0;
        port_vs_mirror_on = 0;
        M.pad_swap = 0;
        M.view_side = 0;
        return;
    }
    if (M.battle_ticks == 0) {
        M.arena = g_battle.arena;
        M.on = T.mode != TEST_NONE || (port_vso_my_side() == 1 && port_settings_get_int("versus.mirror") != 0);
        M.pos_loads = M.pos_mirrored = M.pos_billboards = M.pos_screen = 0;
        M.swapped = 0;
        memset(M.billboard, 0, sizeof(M.billboard));
        if (M.on) {
            printf("[vsview] arena %d: the guest's view is turned (%s)\n", M.arena,
                   T.mode == TEST_ALTERNATE ? "every other 10 ticks" : T.mode == TEST_MIRROR ? "forced by the test" : "versus.mirror");
        }
    }
    M.battle_ticks++;
    if (g_battle.phase >= 0x81 && g_battle.phase <= 0x83) {
        M.result_ticks++;
    }
    want = M.on;
    if (T.mode == TEST_ALTERNATE) {
        want = ((M.battle_ticks / 10) & 1) != 0;
    }
    M.turned = want;
    port_vs_mirror_on = want || port_vs_cam_active(); /* the wrappers' switch: the turn, the free camera or both */
    M.pad_swap = want && T.mode == TEST_NONE && port_vs_view_lr_in_arena(g_battle.phase);
    M.view_side = port_vso_my_side() == 1 && port_settings_get_int("versus.bottom_side") ? 1 : 0;
    if (port_vs_mirror_on) {
        cull_count();
    }
}

int port_vs_view_swap_lr(struct PADStatus* s)
{
    u16 b = s->button;
    int changed = (b & (PAD_BUTTON_LEFT | PAD_BUTTON_RIGHT)) != 0 || s->stickX != 0;

    s->button = (u16)((b & ~(PAD_BUTTON_LEFT | PAD_BUTTON_RIGHT)) | ((b & PAD_BUTTON_LEFT) ? PAD_BUTTON_RIGHT : 0) |
                      ((b & PAD_BUTTON_RIGHT) ? PAD_BUTTON_LEFT : 0));
    s->stickX = (s8)(s->stickX == -128 ? 127 : -s->stickX); /* the main stick's left and right are the game's stick-as-D-pad bits too */
    return changed;
}

void port_vs_view_pad_local(struct PADStatus* s)
{
    port_vs_cam_pad_local(s); /* VSCAM: the free camera's input (while Z is held: Z, the C-stick and L / R taken off the pad) */
    if (!M.pad_swap || s == NULL || s->err != PAD_ERR_NONE) {
        return;
    }
    M.swapped += (uint32_t)port_vs_view_swap_lr(s);
}

/* ---- the win screen ------------------------------------------------------------------------------------------------------------ */

static struct {
    int up;
    uint64_t since_ns;
    int shown;          /* series.played of the last round shown (a new series starts it again) */
    const PortVsSeries* series_ptr;
    PortVsWinView v;
    int shot_battle, shot_root;
} W;

static void win_names(PortVsWinView* v, const PortVsSession* s)
{
    int p;

    for (p = 0; p < 2; p++) {
        snprintf(v->name[p], sizeof(v->name[p]), "%s", s != NULL && s->player[p].name[0] != '\0' ? s->player[p].name : p == 0 ? "Player 1" : "Player 2");
    }
}

static void win_start(int round, const PortVsRoundResult* r, const PortVsSeries* after, const PortVsSession* s, int in_battle)
{
    memset(&W.v, 0, sizeof(W.v));
    W.v.round = round;
    win_names(&W.v, s);
    W.v.result = *r;
    W.v.series = *after;
    if (s != NULL) {
        W.v.rules = s->rules;
    }
    W.v.my_side = port_vso_my_side();
    W.v.total = PORT_VS_WIN_SHOW_MS / 1000.0f;
    W.v.in_battle = in_battle;
    W.up = 1;
    W.since_ns = port_clock_ns();
    W.shown = after->played;
    W.shot_battle = W.shot_root = 0;
    printf("[vsview] win screen for round %d (%s): %s %u - %u %s, series %d-%d\n", round, in_battle ? "over the result phases" : "at the root",
           W.v.name[0], (unsigned)r->score[0], (unsigned)r->score[1], W.v.name[1], after->wins[0], after->wins[1]);
}

static void win_end(const char* why)
{
    if (!W.up) {
        return;
    }
    W.up = 0;
    printf("[vsview] win screen for round %d gone after %.1f s (%s)\n", W.v.round, (double)((port_clock_ns() - W.since_ns) / 1e9), why);
    if (port_vso_active()) {
        int ph = port_vso_phase();

        if (ph != PORT_VSO_BATTLE && ph != PORT_VSO_STARTING && ph != PORT_VSO_OFF) {
            port_menu_open_tab("versus"); /* the lobby's screen, held back while the win screen was up */
        }
    }
}

static void battle_shots(void);

void port_vs_view_frame(void)
{
    static PortVsSeries after; /* 2.6 KB: not on the stack every frame */
    PortVsStatus st;
    PortVsRoundResult res;

    test_read();
    if (!port_vs_active()) {
        win_end("the session ended");
        W.shown = 0;
        return;
    }
    battle_shots();
    port_vs_status(&st);
    if (st.series == NULL || st.session == NULL) {
        return;
    }
    if (st.phase != PORT_VS_BATTLE && st.series->played < W.shown) {
        W.shown = 0; /* a new series (a rematch, new rules; at the root: during the result phases the shown round is not recorded yet) */
    }
    if (!W.up && st.phase == PORT_VS_BATTLE && port_vs_round_preview(&res, &after) && after.played > W.shown) {
        win_start(st.round, &res, &after, st.session, 1);
    } else if (!W.up && (st.phase == PORT_VS_READY || st.phase == PORT_VS_OVER) && st.series->played > W.shown &&
               st.series->result_count > 0) {
        /* the round ended without the result phases being seen (the game went straight to the pop): show it at the root */
        win_start(st.round - 1, &st.series->result[st.series->result_count - 1], st.series, st.session, 0);
    }
    if (!W.up) {
        return;
    }
    W.v.elapsed = (float)((port_clock_ns() - W.since_ns) / 1e9);
    if (W.v.in_battle && g_sys.cur_scene != SCENE_BATTLE) {
        W.v.in_battle = 0; /* back at the root: the recorded result replaces the preview (they are the same) */
        if (st.series->result_count > 0 && st.series->played == W.shown) {
            W.v.result = st.series->result[st.series->result_count - 1];
            W.v.series = *st.series;
        }
    }
    /* a skip only at the root, where the versus core blocks the pads: over a battle a press is the player's pad and goes to the game */
    W.v.can_skip = !W.v.in_battle && g_sys.cur_scene != SCENE_BATTLE && W.v.elapsed * 1000.0f >= (float)PORT_VS_WIN_SKIP_MS;
    if (T.shots[0] != '\0') {
        if (!W.shot_battle && W.v.in_battle && W.v.elapsed > 1.2f) {
            W.shot_battle = 1;
            shot("win_over_battle");
        }
        if (!W.shot_root && !W.v.in_battle && g_sys.cur_scene != SCENE_BATTLE && W.v.elapsed > 3.5f) {
            W.shot_root = 1;
            shot("win_root");
        }
    }
    if (W.v.elapsed >= W.v.total) {
        win_end("time");
    } else if (st.phase == PORT_VS_BATTLE && !W.v.in_battle && g_sys.cur_scene == SCENE_BATTLE && g_battle.phase >= 2 &&
               g_battle.phase < 0x7F) {
        win_end("the next round's battle began"); /* it stays over the next round's loading and intro (phases 0 and 1) */
    }
}

/* a shot's view in its name: turned or plain, and _free while the free camera has moved it (VSCAM) */
static const char* view_tag(void)
{
    return M.turned ? (port_vs_cam_active() ? "turned_free" : "turned") : (port_vs_cam_active() ? "plain_free" : "plain");
}

/* the view's screenshots of a battle (PORT_VS_VIEW_SHOTS): the intro with the plates and names, and two moments of the fight; with
 * PORT_VS_VIEW_TEST=alternate each moment both ways (the ticks before a block's end show that block's view) */
static void battle_shots(void)
{
    /* mid-block ticks, so the picture is of that block whichever tick's frame the capture holds */
    static const struct { int tick; const char* moment; int turned; } k[] = {
        { 25, "intro", 0 }, { 35, "intro", 1 }, { 185, "fight", 0 }, { 195, "fight", 1 }, { 405, "later", 0 }, { 415, "later", 1 },
    };
    static int last_tick;
    size_t i;

    static int target_ticks, target_shot, popup_shots, popup_ticks, popup_last;

    if (T.shots[0] == '\0' || M.battle_ticks == 0 || M.battle_ticks == last_tick) {
        if (M.battle_ticks == 0) {
            target_ticks = target_shot = popup_shots = popup_ticks = popup_last = 0;
        }
        return;
    }
    last_tick = M.battle_ticks;
    /* the effect modules' pictures during an attack (phase 0x1A): with the alternation a shot in the middle of every 10-tick block, so
     * consecutive shots show the same attack plain and turned */
    {
        static int attack_shots;

        if (M.battle_ticks == 1) {
            attack_shots = 0;
        }
        if (g_battle.phase == 0x1A && T.mode == TEST_ALTERNATE && (M.battle_ticks % 10) == 5 && attack_shots < 8) {
            char tag[64];

            attack_shots++;
            snprintf(tag, sizeof(tag), "arena%02d_attack_%s", M.arena, view_tag());
            shot(tag);
        }
    }
    /* the pictures the game places in 2D from the camera (D9): a target choice's markers, and the damage numbers and popups */
    target_ticks = g_battle.phase == 0x15 || g_battle.phase == 0x16 ? target_ticks + 1 : 0;
    if (target_ticks == 12 && target_shot < 2) {
        char tag[64];

        target_shot++;
        snprintf(tag, sizeof(tag), "arena%02d_target_%s", M.arena, view_tag());
        shot(tag);
    }
    {
        int any = 0;

        for (i = 0; i < BATTLE_POPUPS; i++) {
            any |= g_battle.popup[i].kind != BATTLE_POPUP_FREE;
        }
        popup_ticks = any ? popup_ticks + 1 : 0;
        if (popup_ticks == 8 && popup_shots < 3 && (popup_last == 0 || M.battle_ticks - popup_last > 200) &&
            (T.mode != TEST_ALTERNATE || (M.battle_ticks % 10) >= 3)) {
            char tag[64];

            popup_shots++;
            popup_last = M.battle_ticks;
            snprintf(tag, sizeof(tag), "arena%02d_popup_%s", M.arena, view_tag());
            shot(tag);
        }
    }
    if (M.cull_shot == 1 || (T.shot_at > 0 && M.battle_ticks == T.shot_at)) {
        /* VSCAM: the first tick a model the drawn view shows was culled by the game's view, or the asked tick */
        char tag[64];

        snprintf(tag, sizeof(tag), "arena%02d_%s_t%d_%s", M.arena, M.cull_shot == 1 ? "culled" : "at", M.battle_ticks, view_tag());
        if (M.cull_shot == 1) {
            M.cull_shot = 2;
        }
        shot(tag);
    }
    {
        /* VSCAM: the free camera moved (40 ticks into a hold) and back at the game's view (6 ticks after it came to rest) */
        static int held_n, rest_n, was_moved, moved_shots, back_shots;
        PortVsCamState cs;
        char tag[64];

        port_vs_cam_state(&cs);
        if (M.battle_ticks == 1) {
            held_n = rest_n = was_moved = moved_shots = back_shots = 0;
        }
        held_n = cs.moved && cs.held ? held_n + 1 : 0;
        if (held_n == 40 && moved_shots < 4) {
            moved_shots++;
            snprintf(tag, sizeof(tag), "arena%02d_free_moved_%s", M.arena, view_tag());
            shot(tag);
        }
        rest_n = was_moved && !cs.moved ? 1 : rest_n > 0 && !cs.moved ? rest_n + 1 : 0;
        was_moved = cs.moved;
        if (rest_n == 6 && back_shots < 2) {
            back_shots++;
            snprintf(tag, sizeof(tag), "arena%02d_free_back_%s", M.arena, view_tag());
            shot(tag);
        }
    }
    for (i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        char tag[64];

        if (M.battle_ticks != k[i].tick || (T.mode != TEST_ALTERNATE && k[i].turned)) {
            continue; /* without the alternation one shot per moment */
        }
        snprintf(tag, sizeof(tag), "arena%02d_%s_%s%s", M.arena, k[i].moment,
                 (T.mode == TEST_ALTERNATE ? k[i].turned : M.on) ? "turned" : "plain", port_vs_cam_active() ? "_free" : "");
        shot(tag);
    }
}

int port_vs_view_win(PortVsWinView* out)
{
    if (W.up && out != NULL) {
        *out = W.v;
    }
    return W.up;
}

int port_vs_view_win_up(void)
{
    return W.up;
}

static uint64_t g_win_skipped_ns; /* port_vs_view_skip_guard */

void port_vs_view_win_skip(void)
{
    if (W.up && W.v.can_skip) {
        win_end("skipped on this PC");
        g_win_skipped_ns = port_clock_ns();
    }
}

int port_vs_view_skip_guard(void)
{
    return g_win_skipped_ns != 0 && port_clock_ns() - g_win_skipped_ns < (uint64_t)PORT_VS_WIN_GUARD_MS * 1000000ull;
}

void port_vs_view_win_lines(const PortVsWinView* v, char* title, int title_size, char* how, int how_size, char* series, int series_size)
{
    const PortVsRoundResult* r = &v->result;
    const PortVsSeries* s = &v->series;
    int w = r->winner;
    int l = w == 0 ? 1 : 0;

    if (w == 2) {
        snprintf(title, (size_t)title_size, "Round %d: a draw%s", v->round, r->counted ? " (it counts for nobody)" : ", played again");
    } else {
        snprintf(title, (size_t)title_size, "Round %d: %s wins", v->round, v->name[w]);
    }
    switch (r->how) {
    case PORT_VS_HOW_WIPEOUT:
        snprintf(how, (size_t)how_size, "%s's monsters are all down", v->name[w == 2 ? 0 : l]);
        break;
    case PORT_VS_HOW_FLED:
        snprintf(how, (size_t)how_size, "%s fled", v->name[r->fled[0] ? 0 : 1]);
        break;
    case PORT_VS_HOW_CAP:
        snprintf(how, (size_t)how_size, "Time: the limit of %d rounds of turns was reached, so the higher score wins", (int)v->rules.stalemate_cap);
        break;
    case PORT_VS_HOW_ALL_DOWN:
        snprintf(how, (size_t)how_size, "Every monster is down on both sides, so the higher score wins");
        break;
    default:
        snprintf(how, (size_t)how_size, "No monster can act any more, so the higher score wins");
        break;
    }
    if (s->outcome == PORT_VS_WON) {
        snprintf(series, (size_t)series_size, "%s wins the series %d-%d", v->name[s->winner], s->wins[s->winner], s->wins[s->winner ^ 1]);
    } else if (s->outcome == PORT_VS_DRAWN) {
        snprintf(series, (size_t)series_size, "The series is drawn %d-%d", s->wins[0], s->wins[1]);
    } else if (v->rules.format == PORT_VS_SINGLE) {
        snprintf(series, (size_t)series_size, "Single round");
    } else {
        snprintf(series, (size_t)series_size, "%s %d - %d %s, %s %d", v->name[0], s->wins[0], s->wins[1], v->name[1],
                 v->rules.format == PORT_VS_BEST_OF ? "best of" : "first to", (int)v->rules.count);
    }
}
