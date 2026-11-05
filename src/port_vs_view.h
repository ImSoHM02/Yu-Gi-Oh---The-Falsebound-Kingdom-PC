/*
 * How a versus match looks to each player (lane OV6, docs/versus-online.md "The view"): presentation only. Nothing here writes game
 * state or changes a tick the game sees; the lockstep and the state hashes are the same with any of it on or off.
 *
 *   - the win screen (R9): after each round both PCs show a Player 1 / Player 2 result screen (names, the winner and how, both
 *     scores, the series standing), drawn as a port overlay (port_vs_view_ui.cpp) in place of player 1's experience windows;
 *   - the guest's mirrored view (multiplayer-plan.md section 6, item 2): the 3D pass drawn with the view turned 180 degrees about the
 *     arena centre, at draw time in the GX wrappers (include/port_gx3d.h), and the guest's left/right swapped before its pad is sent;
 *   - the view settings (versus.bottom_side, versus.mirror) and the answers for the decomp's view hooks (DVSVIEW, wired when they come).
 *
 * Plain C.
 */
#ifndef PORT_VS_VIEW_H
#define PORT_VS_VIEW_H

#include <stdint.h>

#include "port_versus.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Settings (versus.bottom_side, versus.mirror): call with the other define functions. */
void port_vs_view_define_settings(void);

/* Once per presented frame, before the overlays are drawn (port_menu.cpp): the win screen's state, the mirror's switch. */
void port_vs_view_frame(void);

/* Once per game tick, before the game's frame (port_vs_frame): whether this tick's 3D pass is mirrored and the pad swapped. */
void port_vs_view_tick(int frame);

/* ---- the win screen ---------------------------------------------------------------------------------------------------- */

#define PORT_VS_WIN_SHOW_MS 8000 /* how long it shows (docs/versus-online.md "The view": the original's result sequence is about as long) */
#define PORT_VS_WIN_SKIP_MS 1500 /* a skip is taken only after this long, and only once the battle has gone back to the root */
#define PORT_VS_WIN_GUARD_MS 500 /* after a skip, the lobby screen it uncovers takes no button press for this long (a second A) */

typedef struct PortVsWinView {
    int round;                   /* the round it shows, from 1 (replays included) */
    char name[2][PORT_VS_NAME_MAX]; /* player 1 (side 0, the host online), player 2 */
    PortVsRoundResult result;
    PortVsSeries series;         /* the series with this round in it */
    PortVsRules rules;
    int my_side;                 /* online: this PC's player (0 or 1); local: -1 */
    float elapsed;               /* seconds since it appeared */
    float total;                 /* seconds it shows */
    int can_skip;                /* a press now hides it (the battle is back at the root, past PORT_VS_WIN_SKIP_MS) */
    int in_battle;               /* still over the battle's result phases (the game's windows are under it) */
} PortVsWinView;

/* port_vs_view_ui.cpp, from port_menu_frame_draw after the versus backdrop: port_vs_view_frame, then the win screen. */
void port_vs_view_draw(void);

/* 1 while the win screen is up (and `out` filled when not NULL). */
int port_vs_view_win(PortVsWinView* out);
int port_vs_view_win_up(void);
/* A press (A, B, START, Enter, Space, Escape, a click) on the win screen: hides it on this PC only, when can_skip. */
void port_vs_view_win_skip(void);
/* 1 for PORT_VS_WIN_GUARD_MS after a skip: the end (or closed) screen's buttons ignore a press then, so a player pressing A more
 * than once to skip does not ask the rematch or leave by accident. */
int port_vs_view_skip_guard(void);

/* Its text, shared by the overlay and the self test. `how` in words: "Bob's monsters are all down", "Bob fled", "time: the stalemate
 * cap ended it", "on score: no monster can act", "every monster is down: on score". */
void port_vs_view_win_lines(const PortVsWinView* v, char* title, int title_size, char* how, int how_size, char* series, int series_size);

/* ---- the guest's view ---------------------------------------------------------------------------------------------------- */

/* Read by the GX wrappers (port_gx3d.h) on every matrix and light load: 1 while this frame's 3D pass is drawn mirrored. */
extern int port_vs_mirror_on;

/* The GX wrappers, when port_vs_mirror_on: 1 and `out` (a copy: the game's own matrix is never written) when the current camera is the
 * battle's 3D camera (slot 0), 0 to load the game's matrix as it is. A model-view matrix whose z axis faces the camera (a billboard,
 * HSD's or cam_get_billboard_mtx's) keeps its turn and only moves; its normal matrix is then left alone too (by the slot id). The game's
 * screen-space prim matrix (port_vs_mirror_screen_mtx) is loaded as it is. */
int port_vs_mirror_pos_mtx(const float in[3][4], float out[3][4], uint32_t id);
int port_vs_mirror_nrm_mtx(const float in[3][4], float out[3][4], uint32_t id);
/* 1 for gfx_begin_frame's prim slot 2 matrix (y and z flipped, no translation): the screen-space prims, never turned (lane FLASH144). */
int port_vs_mirror_screen_mtx(const float in[3][4]);
/* tobj.c's shadow case asks for the camera's inverse view (port_shadow_gx.c): 1 and `out` = inv * W under the same condition, so a
 * shadow receiver's turned view-space position reads the shadow map where the unturned one did. */
int port_vs_mirror_inv_view(const float inv[3][4], float out[3][4]);
/* D9 (decomp battle_screen_view_hook): the view the battle projects its 2D popups and target markers with; the turned one (a copy) while
 * port_vs_mirror_on, else `view` itself. */
float (*port_vs_view_screen_view(float (*view)[4]))[4];
/* For the proposed decomp hook model_view_hook (VSCAM; not in the pinned decomp yet): the view the model slots are culled and
 * depth-sorted with. The drawn view (a copy) while this PC draws the battle camera turned or moved, else `view` itself. Draw only. */
float (*port_vs_view_cull_view(float (*view)[4]))[4];
/* A light's view-space position (GXInitLightPos) or direction (GXInitLightDir), in place under the same condition. */
void port_vs_mirror_light_pos(float* x, float* y, float* z);
void port_vs_mirror_light_dir(float* x, float* y, float* z);

/* port_net_game_pad_read, before this PC's pad is sent: the guest's left and right swapped while it sees the arena turned. */
struct PADStatus;
void port_vs_view_pad_local(struct PADStatus* s);

/* The swap itself (D-pad left and right, the main stick's x); 1 when it changed anything. And the battle phases whose left and right
 * move something in the arena, so the swap applies: 4, 5, 8 (the camera grid), 0x13-0x16 (the target choice); not 9, 0x7D, 0x7E. */
int port_vs_view_swap_lr(struct PADStatus* s);
int port_vs_view_lr_in_arena(int phase);

/* The mirror's math, for the self test: W = V R V^-1 for a view matrix V (world to view) and R the half turn about the world's
 * vertical axis through the origin. */
void port_vs_mirror_matrix(const float view[3][4], float out[3][4]);

/* 1: this PC shows the arena turned now (the guest, versus.mirror on, a versus battle on the screen). */
int port_vs_view_mirrored(void);
/* D7 (decomp DVSVIEW): the side whose plates go to the bottom on this PC: 1 for the guest with versus.bottom_side on, else 0. */
int port_vs_view_side(void);

/* Test only (PORT_VS_VIEW_TEST, docs/versus-online.md "Test hooks"): "mirror" forces the mirror in any versus battle (local sessions
 * too: the arena survey), "alternate" mirrors every other tick, and PORT_VS_VIEW_SHOTS=<dir> takes in-app screenshots of the win
 * screen and of the battle (both views). */

#ifdef __cplusplus
}
#endif

#endif
