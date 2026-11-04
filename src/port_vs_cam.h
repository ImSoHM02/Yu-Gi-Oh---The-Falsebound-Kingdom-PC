/*
 * The free camera of a versus battle (lane VSCAM, docs/versus-online.md "The free camera"): each player may look around the battle on
 * their own screen. Presentation only, like the guest's turned view (port_vs_view.c): an orbit and zoom about the game camera's
 * interest point, applied to copies of the matrices on their way to GX (the same wrappers as the turn, include/port_gx3d.h). The
 * game's camera is never written; nothing of it is in the state hash or the replay, so both PCs run the same game whatever each
 * player does with it.
 *
 * Controls (versus.free_camera, on by default): hold Z (keyboard Tab) and move the C-stick (I J K L) to orbit and tilt, L and R
 * (Q and E) to zoom; the view eases back to the game's camera when Z is let go (in a replay's playback it stays until Z is tapped).
 * The battle never reads Z, so while it is held this PC's pad goes out with Z, the C-stick and the triggers taken off: the game sees
 * no camera input, and the C-stick's HP-plate toggle and L/R keep working whenever Z is not held.
 *
 * Plain C.
 */
#ifndef PORT_VS_CAM_H
#define PORT_VS_CAM_H

#ifdef __cplusplus
extern "C" {
#endif

/* Once per game tick from port_vs_view_tick: `in_battle` = a versus battle is on the screen. Reads the pad's camera input of the
 * last read, steps the orbit, eases or snaps it back (a cut of the game's camera, a model camera), and keeps it inside the arena. */
void port_vs_cam_tick(int in_battle);

/* port_vs_view_pad_local, before the guest's swap and before the pad is sent: notes Z, the C-stick and the triggers, and takes
 * them off the pad while Z is held in a versus battle with the free camera on. */
struct PADStatus;
void port_vs_cam_pad_local(struct PADStatus* s);

/* 1 while the drawn view differs from the game's own (the orbit is not at rest): the GX wrappers then apply port_vs_cam_offset. */
int port_vs_cam_active(void);
/* A counter that changes whenever the orbit changes (for the wrappers' cache). */
unsigned port_vs_cam_generation(void);

/* The orbit for one view: `base` is the view drawn without it (the game's view V, or the guest's turned W V), `view` the game's
 * own view V. `out` (view space to view space, rigid) takes base's picture to the free camera's: draw with out * base. 0 when the
 * orbit is at rest (out is the identity then). */
int port_vs_cam_offset(const float base[3][4], const float view[3][4], float out[3][4]);

/* The orbit's math, for the self test and the wrappers: in `base`'s view space the camera orbits the pivot (0, 0, -d) about the world's
 * up (base's y column) by `yaw` and tilts about its own x axis by `pitch` (radians, positive raises the camera), at the distance
 * d * exp(zoom). The elevation above the pivot stays within 5 to 80 degrees (or the game's own, when that is outside), the distance
 * within 0.35 d .. 2 d and inside the sphere of radius `rad` about `center` (base's view space: the arena's camera region; the
 * radius grows to the game camera's own distance from it, so the game's view is always allowed). `pitch_eff` and `r_eff` (may be
 * NULL) get the values used. */
void port_vs_cam_orbit(const float base[3][4], float d, const float center[3], float rad, float yaw, float pitch, float zoom,
                       float out[3][4], float* pitch_eff, float* r_eff);

/* The rigid inverse of a view-space transform (rotation and translation). */
void port_vs_cam_rigid_inverse(const float in[3][4], float out[3][4]);

/* The state, for the overlay's hint and the logs. */
typedef struct PortVsCamState {
    int enabled;  /* versus.free_camera and a versus battle on the screen */
    int held;     /* Z is held */
    int moved;    /* the orbit is not at rest */
    int stays;    /* a replay's playback: the orbit stays when Z is let go */
    int battle_ticks;
    float yaw, pitch, zoom;
} PortVsCamState;
void port_vs_cam_state(PortVsCamState* out);

/* The overlay's hint (port_vs_cam_ui.cpp, from port_menu_frame_draw after the win screen): a line at the bottom of the battle
 * for the first seconds of a player's first versus battle, and "tap Z to reset" while the view stays moved in a replay. */
void port_vs_cam_draw_hint(void);

/* Test only (docs/versus-online.md "Test hooks"): PORT_VS_CAM_TEST=sweep holds Z and moves the C-stick and the triggers in a fixed
 * pattern through every versus battle (on this PC's pad, before it is sent, so the masking is what the game sees), with a tap of Z
 * in it; =hold the same with the orbit kept (a playback's rule). */

#ifdef __cplusplus
}
#endif

#endif
