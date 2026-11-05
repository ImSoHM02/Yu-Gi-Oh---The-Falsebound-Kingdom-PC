/*
 * The free camera of a versus battle (lane VSCAM; port_vs_cam.h, docs/versus-online.md "The free camera"). Presentation only: the
 * game's camera is read, never written; the orbit reaches the screen through the GX wrappers' copies (port_vs_view.c).
 */
#include "port_vs_cam.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/pad.h>
#include <sysdolphin/baselib/cobj.h>
#include <sysdolphin/baselib/wobj.h>
#include <game/battle_types.h>
#include <game/camera.h>
#include <game/card_data.h>
#include <game/game.h>

#include "port_settings.h"
#include "port_versus.h"
#include "port_vs_replay.h"

extern BattleState g_battle; /* battle.c */

#define CAM_PI 3.14159265358979f
#define CAM_DEG (CAM_PI / 180.0f)

/* the rates for a full stick or trigger, per tick (30 a second): 120 degrees a second round, 60 up and down, zoom 1.6 times a second */
#define YAW_RATE (4.0f * CAM_DEG)
#define PITCH_RATE (2.0f * CAM_DEG)
#define ZOOM_RATE 0.016f
#define EASE 0.72f         /* what is left of the orbit after a tick of easing back (about a quarter of a second to nothing) */
#define TAP_TICKS 9        /* Z held no longer than this, nothing moved: a tap (the reset) */
#define ELEV_MIN (5.0f * CAM_DEG)
#define ELEV_MAX (80.0f * CAM_DEG)
#define ZOOM_MIN (-1.0498221f) /* ln 0.35 */
#define ZOOM_MAX (0.6931472f)  /* ln 2 */
#define CUT_ANGLE_COS 0.866f   /* the game turned its camera by more than 30 degrees in one tick: a cut */

enum { TEST_NONE, TEST_SWEEP, TEST_HOLD };

static struct {
    int test_read, test;
    /* the last pad read's camera input */
    int z, l, r;
    float cx, cy, tl, tr;
    /* this tick */
    int enabled, in_battle, stays;
    int held, hold_ticks, hold_moved, easing;
    float yaw, pitch, zoom;
    float d;            /* the game camera's distance to its interest (the pivot) */
    float center[3];    /* the arena's camera region (world): BattleState.cam_center, radius ArenaDef.cam_max */
    float rad;
    unsigned gen;
    float last_eye[3], last_fwd[3];
    int have_last;
    int battle_ticks, test_ticks;
    /* for the log */
    unsigned moved_ticks, cuts, resets, masked, model_cam_ticks;
    float max_yaw, max_pitch, min_zoom, max_zoom;
} C;

static void test_read(void)
{
    const char* v;

    if (C.test_read) {
        return;
    }
    C.test_read = 1;
    v = getenv("PORT_VS_CAM_TEST");
    if (v != NULL && strcmp(v, "sweep") == 0) {
        C.test = TEST_SWEEP;
    } else if (v != NULL && strcmp(v, "hold") == 0) {
        C.test = TEST_HOLD;
    }
    if (C.test != TEST_NONE) {
        printf("[vscam] test hooks: %s\n", C.test == TEST_SWEEP ? "Z held and the C-stick moved in a pattern in every versus battle"
                                                                 : "the same, the orbit kept when Z is let go");
    }
}

/* ---- the math ---------------------------------------------------------------------------------------------------------------- */

void port_vs_cam_rigid_inverse(const float in[3][4], float out[3][4])
{
    int r, k;

    for (r = 0; r < 3; r++) {
        for (k = 0; k < 3; k++) {
            out[r][k] = in[k][r];
        }
    }
    for (r = 0; r < 3; r++) {
        out[r][3] = -(out[r][0] * in[0][3] + out[r][1] * in[1][3] + out[r][2] * in[2][3]);
    }
}

static void rot_axis(const float a[3], float angle, float m[3][3])
{
    float c = cosf(angle), s = sinf(angle), t = 1.0f - c;

    m[0][0] = t * a[0] * a[0] + c;
    m[0][1] = t * a[0] * a[1] - s * a[2];
    m[0][2] = t * a[0] * a[2] + s * a[1];
    m[1][0] = t * a[0] * a[1] + s * a[2];
    m[1][1] = t * a[1] * a[1] + c;
    m[1][2] = t * a[1] * a[2] - s * a[0];
    m[2][0] = t * a[0] * a[2] - s * a[1];
    m[2][1] = t * a[1] * a[2] + s * a[0];
    m[2][2] = t * a[2] * a[2] + c;
}

void port_vs_cam_orbit(const float base[3][4], float d, const float center[3], float rad, float yaw, float pitch, float zoom,
                       float out[3][4], float* pitch_eff, float* r_eff)
{
    static const float x_axis[3] = { 1.0f, 0.0f, 0.0f };
    float u[3] = { base[0][1], base[1][1], base[2][1] }; /* the world's up in view space */
    float len = sqrtf(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
    float el0, lo, hi, p, r, rmin, rmax, eye[3], dir[3], pc[3], b, c, disc, rr, cl;
    float ru[3][3], rx[3][3], q[3][3];
    int i, k;

    if (len > 0.0f) {
        u[0] /= len;
        u[1] /= len;
        u[2] /= len;
    } else {
        u[0] = 0.0f;
        u[1] = 1.0f;
        u[2] = 0.0f;
    }
    if (d < 1.0f) {
        d = 1.0f;
    }
    /* the elevation of the camera above the pivot: the camera sits on +z of it, so sin(elevation) is up's z */
    el0 = asinf(u[2] < -1.0f ? -1.0f : u[2] > 1.0f ? 1.0f : u[2]);
    lo = ELEV_MIN - el0 < 0.0f ? ELEV_MIN - el0 : 0.0f;
    hi = ELEV_MAX - el0 > 0.0f ? ELEV_MAX - el0 : 0.0f;
    p = pitch < lo ? lo : pitch > hi ? hi : pitch;
    /* the camera's frame: tilt about its own x axis (horizontal: the game's camera has no roll), then turn about the world's up */
    rot_axis(x_axis, -p, rx);
    rot_axis(u, yaw, ru);
    for (i = 0; i < 3; i++) {
        for (k = 0; k < 3; k++) {
            q[i][k] = ru[i][0] * rx[0][k] + ru[i][1] * rx[1][k] + ru[i][2] * rx[2][k];
        }
    }
    dir[0] = q[0][2];
    dir[1] = q[1][2];
    dir[2] = q[2][2];
    /* the distance: zoomed, then kept inside the camera region (a sphere the game's own framing keeps its eye in, battle_cam_frame) */
    r = d * expf(zoom);
    rmin = 0.35f * d;
    if (r < rmin) {
        r = rmin;
    }
    if (r > 2.0f * d) {
        r = 2.0f * d;
    }
    cl = sqrtf(center[0] * center[0] + center[1] * center[1] + center[2] * center[2]); /* the game camera (the origin) to the centre */
    rr = rad > cl ? rad : cl;
    pc[0] = 0.0f - center[0];
    pc[1] = 0.0f - center[1];
    pc[2] = -d - center[2];
    b = dir[0] * pc[0] + dir[1] * pc[1] + dir[2] * pc[2];
    c = pc[0] * pc[0] + pc[1] * pc[1] + pc[2] * pc[2] - rr * rr;
    disc = b * b - c;
    if (rad > 0.0f && disc >= 0.0f) {
        rmax = -b + sqrtf(disc);
        if (r > rmax) {
            r = rmax > 10.0f ? rmax : 10.0f;
        }
    }
    eye[0] = r * dir[0];
    eye[1] = r * dir[1];
    eye[2] = -d + r * dir[2];
    /* out = M^-1, M = [q | eye] the free camera's frame in base's view space */
    for (i = 0; i < 3; i++) {
        for (k = 0; k < 3; k++) {
            out[i][k] = q[k][i];
        }
        out[i][3] = -(q[0][i] * eye[0] + q[1][i] * eye[1] + q[2][i] * eye[2]);
    }
    if (pitch_eff != NULL) {
        *pitch_eff = p;
    }
    if (r_eff != NULL) {
        *r_eff = r;
    }
}

/* ---- the state --------------------------------------------------------------------------------------------------------------- */

static int at_rest(void)
{
    return C.yaw == 0.0f && C.pitch == 0.0f && C.zoom == 0.0f;
}

int port_vs_cam_active(void)
{
    return C.enabled && !at_rest();
}

unsigned port_vs_cam_generation(void)
{
    return C.gen;
}

static void mul_vec(const float m[3][4], const float v[3], float out[3])
{
    int r;

    for (r = 0; r < 3; r++) {
        out[r] = m[r][0] * v[0] + m[r][1] * v[1] + m[r][2] * v[2] + m[r][3];
    }
}

int port_vs_cam_offset(const float base[3][4], const float view[3][4], float out[3][4])
{
    float cb[3];

    if (!port_vs_cam_active()) {
        memset(out, 0, sizeof(float) * 12);
        out[0][0] = out[1][1] = out[2][2] = 1.0f;
        return 0;
    }
    /* the region's centre in base's view space: base = V for the host, W V = V R for the guest, whose camera is at R e, the far end:
     * its region is the turned one, R c, and base (R c) = V R R c = V c in both cases */
    mul_vec(view, C.center, cb);
    port_vs_cam_orbit(base, C.d, cb, C.rad, C.yaw, C.pitch, C.zoom, out, NULL, NULL);
    return 1;
}

static void zero_pose(void)
{
    if (!at_rest()) {
        C.gen++;
    }
    C.yaw = C.pitch = C.zoom = 0.0f;
    C.easing = 0;
}

static void log_battle(void)
{
    if (C.battle_ticks != 0 && C.enabled) {
        printf("[vscam] battle over: the view moved on %u ticks (yaw up to %.0f deg, tilt up to %.0f deg, zoom %.2f-%.2f), %u resets, "
               "%u cuts of the game's camera, %u ticks of a model camera, %u pad reads with the camera input taken off\n",
               C.moved_ticks, (double)(C.max_yaw / CAM_DEG), (double)(C.max_pitch / CAM_DEG), (double)expf(C.min_zoom),
               (double)expf(C.max_zoom), C.resets, C.cuts, C.model_cam_ticks, C.masked);
    }
}

/* The game camera of this moment (slot 0): its eye, forward and distance to the interest. Reads only: the interest's raw position
 * (HSD_WObjGetPosition would update a WObj whose animation moved it; slot 0's have none, so the raw value is the same). */
static int game_camera(float eye[3], float fwd[3], float* d)
{
    HSD_CObj* cam = cam_get_cobj(0);
    float(*v)[4];
    int i;

    if (cam == NULL) {
        return 0;
    }
    v = (float(*)[4])HSD_CObjGetViewingMtxPtrDirect(cam);
    for (i = 0; i < 3; i++) {
        eye[i] = -(v[0][i] * v[0][3] + v[1][i] * v[1][3] + v[2][i] * v[2][3]);
        fwd[i] = -v[2][i];
    }
    *d = 0.0f;
    if (cam->interest != NULL && (cam->interest->flags & 1) == 0) {
        float dx = cam->interest->pos.x - eye[0], dy = cam->interest->pos.y - eye[1], dz = cam->interest->pos.z - eye[2];

        *d = sqrtf(dx * dx + dy * dy + dz * dz);
    }
    if (!(*d > 1.0f && *d < 20000.0f)) {
        /* no usable interest: the depth of the region's centre along the view */
        float t = (C.center[0] - eye[0]) * fwd[0] + (C.center[1] - eye[1]) * fwd[1] + (C.center[2] - eye[2]) * fwd[2];

        *d = t > 50.0f ? t : 300.0f;
    }
    return 1;
}

static float stick(int v)
{
    /* a stick's raw value (about +-100 at full travel through Aurora) to -1 .. 1, a small dead zone */
    float f = (float)v;

    if (f > -16.0f && f < 16.0f) {
        return 0.0f;
    }
    f = (f > 0.0f ? f - 16.0f : f + 16.0f) / 80.0f;
    return f > 1.0f ? 1.0f : f < -1.0f ? -1.0f : f;
}

void port_vs_cam_pad_local(struct PADStatus* s)
{
    int z;

    test_read();
    if (s == NULL || s->err != PAD_ERR_NONE) {
        C.z = 0;
        C.cx = C.cy = C.tl = C.tr = 0.0f;
        return;
    }
    if (C.test != TEST_NONE && C.enabled && C.in_battle) {
        /* the test's player: Z held for 90 ticks out of every 150 (the C-stick round and up and down, the triggers in and out), a tap
         * of Z (4 ticks, nothing moved) at 120 of every 300 */
        int t = C.test_ticks % 300;
        int u = C.test_ticks % 150;

        if (u < 90) {
            float a = (float)C.test_ticks * 0.07f;

            s->button |= PAD_TRIGGER_Z;
            s->substickX = (s8)(90.0f * cosf(a));
            s->substickY = (s8)(70.0f * sinf(a * 0.6f));
            if (u >= 30 && u < 50) {
                s->button |= PAD_TRIGGER_L;
                s->triggerLeft = 200;
            } else if (u >= 60 && u < 75) {
                s->button |= PAD_TRIGGER_R;
                s->triggerRight = 200;
            }
        } else if (t >= 120 && t < 124) {
            s->button |= PAD_TRIGGER_Z;
        }
    }
    z = (s->button & PAD_TRIGGER_Z) != 0;
    C.z = z;
    C.cx = stick(s->substickX);
    C.cy = stick(s->substickY);
    C.tl = (s->button & PAD_TRIGGER_L) ? 1.0f : s->triggerLeft > 40 ? (float)(s->triggerLeft - 40) / 150.0f : 0.0f;
    C.tr = (s->button & PAD_TRIGGER_R) ? 1.0f : s->triggerRight > 40 ? (float)(s->triggerRight - 40) / 150.0f : 0.0f;
    if (C.tl > 1.0f) {
        C.tl = 1.0f;
    }
    if (C.tr > 1.0f) {
        C.tr = 1.0f;
    }
    if (z && C.enabled && C.in_battle) {
        /* the camera's input does not reach the game (nor the other PC, nor the replay): the battle never reads Z, and the C-stick and
         * L / R act only while Z is not held */
        s->button &= (u16) ~(PAD_TRIGGER_Z | PAD_TRIGGER_L | PAD_TRIGGER_R);
        s->substickX = 0;
        s->substickY = 0;
        s->triggerLeft = 0;
        s->triggerRight = 0;
        C.masked++;
    }
}

void port_vs_cam_tick(int in_battle)
{
    float eye[3], fwd[3], d;
    int was_held = C.held;
    int moving;

    test_read();
    C.in_battle = in_battle;
    if (!in_battle) {
        log_battle();
        zero_pose();
        C.enabled = 0;
        C.held = C.hold_ticks = C.hold_moved = 0;
        C.have_last = 0;
        C.battle_ticks = 0;
        C.moved_ticks = C.cuts = C.resets = C.masked = C.model_cam_ticks = 0;
        C.max_yaw = C.max_pitch = C.min_zoom = C.max_zoom = 0.0f;
        return;
    }
    if (C.battle_ticks == 0) {
        C.enabled = port_settings_get_int("versus.free_camera") != 0;
        C.stays = port_vs_replay_cli_active() || C.test == TEST_HOLD;
        if (C.enabled) {
            printf("[vscam] arena %d: the free camera is on (%s)\n", (int)g_battle.arena,
                   C.stays ? "the view stays where it is put" : "the view eases back when Z is let go");
        }
    }
    C.battle_ticks++;
    C.test_ticks++;
    if (!C.enabled) {
        return;
    }
    {
        const ArenaDef* a = arena_def_get(g_battle.arena);

        C.center[0] = g_battle.cam_center.x;
        C.center[1] = g_battle.cam_center.y;
        C.center[2] = g_battle.cam_center.z;
        C.rad = a != NULL ? a->cam_max : 0.0f;
    }
    if (cam_is_model_cam_playing()) {
        /* a cut-in or an attack's own camera (a model camera: another CObj, which the wrappers leave alone): the orbit ends */
        if (!at_rest()) {
            printf("[vscam] a model camera started: the view back to the game's\n");
        }
        zero_pose();
        C.model_cam_ticks++;
        C.have_last = 0;
        C.held = C.z;
        return;
    }
    if (!game_camera(eye, fwd, &d)) {
        return;
    }
    C.d = d;
    if (C.have_last && !at_rest()) {
        float dx = eye[0] - C.last_eye[0], dy = eye[1] - C.last_eye[1], dz = eye[2] - C.last_eye[2];
        float jump = sqrtf(dx * dx + dy * dy + dz * dz);
        float turn = fwd[0] * C.last_fwd[0] + fwd[1] * C.last_fwd[1] + fwd[2] * C.last_fwd[2];

        if (jump > (0.25f * d > 40.0f ? 0.25f * d : 40.0f) || turn < CUT_ANGLE_COS) {
            /* the game cut to another shot (cam_set_eye_interest, a new viewpoint): the orbit snaps back with it */
            printf("[vscam] the game's camera cut (moved %.0f, turned %.0f deg): the view back to the game's\n", (double)jump,
                   (double)(acosf(turn > 1.0f ? 1.0f : turn < -1.0f ? -1.0f : turn) / CAM_DEG));
            zero_pose();
            C.cuts++;
        }
    }
    memcpy(C.last_eye, eye, sizeof(eye));
    memcpy(C.last_fwd, fwd, sizeof(fwd));
    C.have_last = 1;

    C.held = C.z;
    if (C.held) {
        C.hold_ticks++;
    }
    moving = C.held && (C.cx != 0.0f || C.cy != 0.0f || C.tl != 0.0f || C.tr != 0.0f);
    if (moving) {
        C.hold_moved = 1;
        C.easing = 0;
        C.yaw += C.cx * YAW_RATE;
        C.pitch += C.cy * PITCH_RATE;
        C.zoom += (C.tl - C.tr) * ZOOM_RATE * 3.0f; /* L out, R in */
        if (C.yaw > CAM_PI) {
            C.yaw -= 2.0f * CAM_PI;
        } else if (C.yaw < -CAM_PI) {
            C.yaw += 2.0f * CAM_PI;
        }
        C.zoom = C.zoom < ZOOM_MIN ? ZOOM_MIN : C.zoom > ZOOM_MAX ? ZOOM_MAX : C.zoom;
        C.gen++;
    }
    if (was_held && !C.held) {
        if (C.hold_ticks <= TAP_TICKS && !C.hold_moved) {
            if (!at_rest()) {
                C.resets++;
                printf("[vscam] Z tapped: the view eases back to the game's\n");
            }
            C.easing = 1; /* the reset, also where the view stays */
        } else if (!C.stays) {
            C.easing = 1;
        }
        C.hold_ticks = 0;
        C.hold_moved = 0;
    }
    if (C.easing && !C.held && !at_rest()) {
        /* the shorter way round */
        C.yaw *= EASE;
        C.pitch *= EASE;
        C.zoom *= EASE;
        if (fabsf(C.yaw) < 0.2f * CAM_DEG && fabsf(C.pitch) < 0.2f * CAM_DEG && fabsf(C.zoom) < 0.002f) {
            C.yaw = C.pitch = C.zoom = 0.0f;
            C.easing = 0;
        }
        C.gen++;
    }
    if (!at_rest()) {
        /* keep the stored orbit inside the limits of this moment (the elevation and the region), so a stick held at a limit does not
         * wind it up past it */
        HSD_CObj* cam = cam_get_cobj(0);
        float o[3][4], cb[3], p, r;
        float(*v)[4] = (float(*)[4])HSD_CObjGetViewingMtxPtrDirect(cam);

        mul_vec((const float(*)[4])v, C.center, cb);
        port_vs_cam_orbit((const float(*)[4])v, C.d, cb, C.rad, C.yaw, C.pitch, C.zoom, o, &p, &r);
        C.pitch = p;
        if (r > 0.0f && C.d > 0.0f) {
            float z = logf(r / C.d);

            if (z < C.zoom) {
                C.zoom = z;
            }
        }
        C.moved_ticks++;
        if (fabsf(C.yaw) > C.max_yaw) {
            C.max_yaw = fabsf(C.yaw);
        }
        if (fabsf(C.pitch) > C.max_pitch) {
            C.max_pitch = fabsf(C.pitch);
        }
        if (C.zoom < C.min_zoom) {
            C.min_zoom = C.zoom;
        }
        if (C.zoom > C.max_zoom) {
            C.max_zoom = C.zoom;
        }
    }
}

void port_vs_cam_state(PortVsCamState* out)
{
    out->enabled = C.enabled && C.in_battle;
    out->held = C.held;
    out->moved = !at_rest();
    out->stays = C.stays;
    out->battle_ticks = C.battle_ticks;
    out->yaw = C.yaw;
    out->pitch = C.pitch;
    out->zoom = C.zoom;
}
