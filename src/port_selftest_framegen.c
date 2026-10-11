/*
 * Self test of the frame generation layer (--selftest, called from port_selftest.c): the interpolation math, the walk over a GX
 * command stream, and the pairing of matrix writes between two ticks. The pieces are pure (bytes in, numbers out), so no frame
 * is drawn. The end-to-end checks (a replayed frame against the live one, the pacing) are runs of the game; see
 * port/docs/frame-rate.md.
 */
#include "port_loop.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "port_flight.h"
#include "port_framegen.h"
#include "port_framegen_inst.h"

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

/* ---- matrices ----------------------------------------------------------------------------------------------------- */

static void rot_axis(double ax, double ay, double az, double angle, double r[3][3])
{
    double n = sqrt(ax * ax + ay * ay + az * az), c = cos(angle), s = sin(angle), t = 1 - c;

    ax /= n, ay /= n, az /= n;
    r[0][0] = t * ax * ax + c, r[0][1] = t * ax * ay - s * az, r[0][2] = t * ax * az + s * ay;
    r[1][0] = t * ax * ay + s * az, r[1][1] = t * ay * ay + c, r[1][2] = t * ay * az - s * ax;
    r[2][0] = t * ax * az - s * ay, r[2][1] = t * ay * az + s * ax, r[2][2] = t * az * az + c;
}

/* 3x4 = R * diag(s) | t */
static void make_mtx(float m[12], double ax, double ay, double az, double angle, double sx, double sy, double sz, double tx, double ty, double tz)
{
    double r[3][3];
    int i;

    rot_axis(ax, ay, az, angle, r);
    for (i = 0; i < 3; i++) {
        m[i * 4 + 0] = (float)(r[i][0] * sx);
        m[i * 4 + 1] = (float)(r[i][1] * sy);
        m[i * 4 + 2] = (float)(r[i][2] * sz);
    }
    m[3] = (float)tx, m[7] = (float)ty, m[11] = (float)tz;
}

static double max_diff(const float* a, const float* b, int n)
{
    double d = 0;
    int i;

    for (i = 0; i < n; i++) {
        double e = fabs((double)a[i] - b[i]);

        d = e > d ? e : d;
    }
    return d;
}

static void test_math(void)
{
    float a[12], b[12], out[12], expect[12];
    float na[9], nb[9], nout[9];
    int i, ok;
    double worst_end = 0;
    unsigned seed = 12345;

    /* end points: alpha 0 and 1 reproduce the two matrices, for rotation, scale, mirroring, shear */
    for (i = 0; i < 200; i++) {
        double ang0, ang1;
        float sa[12], sb[12];

        seed = seed * 1103515245u + 12345u;
        ang0 = ((seed >> 8) % 6283) / 1000.0;
        seed = seed * 1103515245u + 12345u;
        ang1 = ang0 + (((seed >> 8) % 1500) - 750) / 1000.0; /* within about 43 degrees */
        make_mtx(sa, 0.3, 1.0, -0.2, ang0, 1.0 + (i % 5) * 0.5, 1.0 + (i % 3) * 0.25, 2.0, 10.0 * i, -3.0, 40.0 + i);
        make_mtx(sb, 0.3, 1.0, -0.2, ang1, 1.0 + (i % 5) * 0.5, 1.0 + (i % 3) * 0.25, 2.0, 10.0 * i + 4.0, -3.5, 41.0 + i);
        if (i % 7 == 3) { /* mirrored */
            sa[0] = -sa[0], sa[4] = -sa[4], sa[8] = -sa[8];
            sb[0] = -sb[0], sb[4] = -sb[4], sb[8] = -sb[8];
        }
        if (i % 11 == 5) { /* shear */
            sa[1] += 0.3f, sb[1] += 0.4f;
        }
        ok = port_framegen_test_interpolate(sa, sb, 12, 0.0f, out);
        worst_end = fmax(worst_end, max_diff(out, sa, 12) / (1.0 + fabs(sa[3])));
        ok &= port_framegen_test_interpolate(sa, sb, 12, 1.0f, out);
        worst_end = fmax(worst_end, max_diff(out, sb, 12) / (1.0 + fabs(sb[3])));
        if (!ok) {
            worst_end = 1e9;
        }
    }
    check(worst_end < 2e-5, "interpolation reproduces both end points (200 random matrices with scale, mirroring and shear)");

    /* a pure translation moves linearly */
    make_mtx(a, 0, 1, 0, 0, 1, 1, 1, 0, 0, 100);
    make_mtx(b, 0, 1, 0, 0, 1, 1, 1, 10, 20, 110);
    ok = port_framegen_test_interpolate(a, b, 12, 0.25f, out);
    check(ok && fabs(out[3] - 2.5) < 1e-4 && fabs(out[7] - 5.0) < 1e-4 && fabs(out[11] - 102.5) < 1e-4, "translation is linear");
    check(fabs(out[0] - 1) < 1e-5 && fabs(out[5] - 1) < 1e-5 && fabs(out[10] - 1) < 1e-5, "...and the rotation stays the identity");

    /* a rotation passes through the half angle with its scale intact */
    make_mtx(a, 0, 1, 0, 0.0, 2, 2, 2, 0, 0, 50);
    make_mtx(b, 0, 1, 0, 1.0, 2, 2, 2, 0, 0, 50);
    make_mtx(expect, 0, 1, 0, 0.5, 2, 2, 2, 0, 0, 50);
    ok = port_framegen_test_interpolate(a, b, 12, 0.5f, out);
    check(ok && max_diff(out, expect, 12) < 1e-4, "a rotation about y interpolates through the half angle (scale 2 kept, a plain lerp would shrink it)");
    {
        float lerp_mid = (a[0] + b[0]) * 0.5f; /* what componentwise interpolation would give: cos(0.5) is not (1 + cos 1) / 2 */
        check(fabsf(out[0] - 2.0f * cosf(0.5f)) < 1e-4 && fabsf(lerp_mid - out[0]) > 1e-3, "...unlike a componentwise lerp");
    }

    /* normal matrices (3x3) */
    for (i = 0; i < 9; i++) {
        na[i] = nb[i] = 0;
    }
    na[0] = na[4] = na[8] = 1;
    {
        double r[3][3];

        rot_axis(1, 0, 0, 0.6, r);
        for (i = 0; i < 9; i++) {
            nb[i] = (float)r[i / 3][i % 3];
        }
        ok = port_framegen_test_interpolate(na, nb, 9, 0.5f, nout);
        rot_axis(1, 0, 0, 0.3, r);
        for (i = 0; i < 9; i++) {
            expect[i] = (float)r[i / 3][i % 3];
        }
        check(ok && max_diff(nout, expect, 9) < 1e-4, "a normal matrix interpolates as a rotation");
    }

    /* jumps are refused */
    make_mtx(a, 0, 1, 0, 0, 1, 1, 1, 0, 0, 100);
    make_mtx(b, 0, 1, 0, 0, 1, 1, 1, 400, 0, 100);
    check(!port_framegen_test_interpolate(a, b, 12, 0.5f, out), "a teleport (4 times the distance in one tick) is refused");
    make_mtx(b, 0, 1, 0, 3.0, 1, 1, 1, 0, 0, 100);
    check(!port_framegen_test_interpolate(a, b, 12, 0.5f, out), "a turn of 170 degrees in one tick is refused");
    make_mtx(b, 0, 1, 0, 0, 1, 1, 1, 0, 0, 100);
    b[0] = b[5] = b[10] = 9.0f;
    check(!port_framegen_test_interpolate(a, b, 12, 0.5f, out), "a ninefold change of scale is refused");

    /* degenerate: an object scaled to nothing moves linearly */
    make_mtx(a, 0, 1, 0, 0, 0, 0, 0, 0, 0, 100);
    make_mtx(b, 0, 1, 0, 0, 1, 1, 1, 0, 0, 101);
    ok = port_framegen_test_interpolate(a, b, 12, 0.5f, out);
    check(ok && fabs(out[0] - 0.5) < 1e-5 && fabs(out[11] - 100.5) < 1e-4, "a matrix scaled to nothing falls back to a linear blend");
    /* equal matrices are untouched (bit for bit) */
    make_mtx(a, 0.2, 1, 0.1, 0.7, 1.5, 1.5, 1.5, 3, 4, 5);
    memcpy(b, a, sizeof(a));
    ok = port_framegen_test_interpolate(a, b, 12, 0.37f, out);
    check(ok && memcmp(out, a, sizeof(a)) == 0, "equal matrices come out bit for bit");
}

/* ---- command streams ------------------------------------------------------------------------------------------------ */

typedef struct Buf {
    uint8_t d[8192];
    uint32_t n;
} Buf;

static void put8(Buf* b, uint32_t v)
{
    b->d[b->n++] = (uint8_t)v;
}

static void put16(Buf* b, uint32_t v)
{
    put8(b, v >> 8), put8(b, v);
}

static void put32(Buf* b, uint32_t v)
{
    put16(b, v >> 16), put16(b, v & 0xFFFF);
}

static void putf(Buf* b, float f)
{
    uint32_t u;

    memcpy(&u, &f, 4);
    put32(b, u);
}

static void cp_reg(Buf* b, uint32_t reg, uint32_t value)
{
    put8(b, 0x08), put8(b, reg), put32(b, value);
}

/* position INDEX16 only, vertex format 0 */
static void setup_vertex_format(Buf* b)
{
    cp_reg(b, 0x50, 3u << 9);                                  /* VCD low: POS index16 */
    cp_reg(b, 0x60, 0);
    cp_reg(b, 0x70, (1u << 0) | (4u << 1));                    /* VAT A: POS XYZ F32 */
}

static void pos_mtx(Buf* b, int slot, const float m[12])
{
    int i;

    put8(b, 0x10), put32(b, (uint32_t)(slot * 12) | (11u << 16));
    for (i = 0; i < 12; i++) {
        putf(b, m[i]);
    }
}

static void nrm_mtx(Buf* b, int slot, const float m[9])
{
    int i;

    put8(b, 0x10), put32(b, (uint32_t)(0x400 + slot * 9) | (8u << 16));
    for (i = 0; i < 9; i++) {
        putf(b, m[i]);
    }
}

static void projection(Buf* b, const float p[6], int perspective)
{
    int i;

    put8(b, 0x10), put32(b, 0x1020u | (6u << 16));
    for (i = 0; i < 6; i++) {
        putf(b, p[i]);
    }
    put32(b, perspective ? 0 : 1);
}

static void viewport(Buf* b)
{
    static const float v[6] = { 320, -240, 1.6e7f, 660, 580, 1.6e7f };
    int i;

    put8(b, 0x10), put32(b, 0x101Au | (5u << 16));
    for (i = 0; i < 6; i++) {
        putf(b, v[i]);
    }
}

/* a draw of `count` indexed vertices (2 bytes each) whose first index is `tag` */
static void draw(Buf* b, int tag, int count)
{
    int i;

    put8(b, 0x98), put16(b, (uint32_t)count);
    for (i = 0; i < count; i++) {
        put16(b, (uint32_t)(tag + i));
    }
}

static void drawdone(Buf* b)
{
    put8(b, 0x61), put32(b, 0x45000002u);
}

static void test_walk(void)
{
    Buf b = { { 0 }, 0 };
    float m[12], n[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 }, p[6] = { 1.2f, 0, 1.6f, 0, -1.0f, -2.0f };
    int mats = -1, dd = -1, ok, i;

    make_mtx(m, 0, 1, 0, 0.1, 1, 1, 1, 1, 2, 30);
    setup_vertex_format(&b);
    put8(&b, 0x00);
    viewport(&b);
    projection(&b, p, 1);
    pos_mtx(&b, 0, m);
    nrm_mtx(&b, 0, n);
    draw(&b, 100, 5);
    pos_mtx(&b, 1, m);
    draw(&b, 200, 7);
    put8(&b, 0x20), put16(&b, 3), put16(&b, 0xB000); /* an indexed XF load */
    put8(&b, 0x48);                                   /* invalidate vertex cache */
    put8(&b, 0x50), put16(&b, 0x0010), put32(&b, 0), put32(&b, 0), put32(&b, 0), put8(&b, 0); /* GX_AURORA array base (13 bytes) */
    put8(&b, 0x50), put16(&b, 0x0021);                /* debug group pop */
    drawdone(&b);
    ok = port_framegen_test_walk(b.d, b.n, &mats, &dd);
    check(ok && mats == 4 && dd == 1, "walk: finds a projection, two position matrices and a normal matrix, and the DRAWDONE, in a stream of every command kind");

    /* every truncation of the stream is detected or lands exactly on a command boundary */
    {
        int clean = 0, bad = 0;

        for (i = 1; i < (int)b.n; i++) {
            int m2, d2;

            if (port_framegen_test_walk(b.d, (uint32_t)i, &m2, &d2)) {
                clean++;
            } else {
                bad++;
            }
        }
        check(bad > clean, "walk: a stream cut in the middle of a command is refused (most of the cut points)");
    }
    /* an unknown opcode is refused */
    {
        Buf c = b;

        c.d[c.n++] = 0x77;
        ok = port_framegen_test_walk(c.d, c.n, &mats, &dd);
        check(!ok, "walk: an unknown opcode is refused");
    }
    /* draws are sized by the vertex format: a different format shifts what follows */
    {
        Buf c = { { 0 }, 0 };

        cp_reg(&c, 0x50, 3u << 9); /* POS index16 */
        cp_reg(&c, 0x60, 0);
        cp_reg(&c, 0x70, 1u | (4u << 1));
        put8(&c, 0x98), put16(&c, 3), put16(&c, 1), put16(&c, 2), put16(&c, 3);
        cp_reg(&c, 0x50, (1u << 9) | 1u); /* POS direct (XYZ F32 = 12 bytes) + a matrix index byte */
        put8(&c, 0x99), put16(&c, 2);     /* format 1 is unset: VAT 1 is zero = XY U8, direct = 2 bytes + 1 */
        put8(&c, 0), put8(&c, 1), put8(&c, 2), put8(&c, 3), put8(&c, 4), put8(&c, 5);
        ok = port_framegen_test_walk(c.d, c.n, &mats, &dd);
        check(ok, "walk: vertex sizes follow the VCD and VAT registers (index16, then a direct format)");
    }
}

/* ---- pairing --------------------------------------------------------------------------------------------------------- */

static void tick_stream(Buf* b, double shift, int skip_second, int swap)
{
    float m1[12], m2[12], p[6] = { 1.2f, 0, 1.6f, 0, -1.0f, -2.0f };
    float n[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };

    b->n = 0;
    make_mtx(m1, 0, 1, 0, 0.1 + shift * 0.05, 1, 1, 1, 1 + shift, 2, 300);
    make_mtx(m2, 0, 1, 0, 0.7, 1, 1, 1, -20, 5 + shift, 250);
    setup_vertex_format(b);
    viewport(b);
    p[1] = (float)(0.01 * shift);
    projection(b, p, 1);
    if (!swap) {
        pos_mtx(b, 0, m1), nrm_mtx(b, 0, n), draw(b, 100, 6);
        if (!skip_second) {
            pos_mtx(b, 0, m2), draw(b, 500, 6);
        }
    } else {
        pos_mtx(b, 0, m2), draw(b, 500, 6);
        pos_mtx(b, 0, m1), nrm_mtx(b, 0, n), draw(b, 100, 6);
    }
    /* the same mesh twice: told apart by their order */
    pos_mtx(b, 1, m1), draw(b, 900, 4);
    m1[3] += 7;
    pos_mtx(b, 1, m1), draw(b, 900, 4);
    drawdone(b);
}

static void test_pairing(void)
{
    Buf a = { { 0 }, 0 }, b = { { 0 }, 0 };
    int pairs, moving, jumps;

    tick_stream(&a, 0, 0, 0);
    tick_stream(&b, 1, 0, 0);
    check(port_framegen_test_pair(a.d, a.n, b.d, b.n, &pairs, &moving, &jumps) && pairs == 6 && moving >= 5 && jumps == 0,
          "pairing: the same stream one tick later pairs every matrix write (projection, four positions, a normal matrix: by draw and order)");
    tick_stream(&b, 1, 1, 0);
    check(port_framegen_test_pair(a.d, a.n, b.d, b.n, &pairs, &moving, &jumps) && pairs == 5,
          "pairing: an object that is gone loses only its own pair");
    tick_stream(&b, 1, 0, 1);
    check(port_framegen_test_pair(a.d, a.n, b.d, b.n, &pairs, &moving, &jumps) && pairs == 6,
          "pairing: drawing the objects in another order does not matter (the draw is the identity, not the position)");
    /* a cut: the first mesh teleports (a camera cut moves everything, here three of four objects) */
    tick_stream(&b, 400, 0, 0);
    check(port_framegen_test_pair(a.d, a.n, b.d, b.n, &pairs, &moving, &jumps) && jumps >= 1,
          "pairing: a teleport is refused as a jump");
}

static void put64(Buf* b, uint64_t v)
{
    put32(b, (uint32_t)(v >> 32)), put32(b, (uint32_t)v);
}

static void aurora_cmd(Buf* b, uint32_t sub)
{
    put8(b, 0x50), put16(b, sub);
}

static void texobj(Buf* b, uint64_t data, uint32_t version)
{
    aurora_cmd(b, 0x0030);
    put8(b, 0);        /* map */
    put64(b, data);
    put32(b, 64), put32(b, 64), put32(b, 4), put32(b, 0); /* width, height, format, tlut */
    put8(b, 0);        /* flags */
    put32(b, 77);      /* texObjId */
    put32(b, version);
}

static void test_copy_refs(void)
{
    Buf b = { { 0 }, 0 };
    uint64_t p[8];
    uint32_t v[8];
    int kind[8], after[8];
    int n;
    const uint64_t D = 0x0000123456780000ull, S = 0x0000ABCDEF000000ull;

    aurora_cmd(&b, 0x0036), put32(&b, 64), put32(&b, 64), put32(&b, 4), put8(&b, 0); /* GX_AURORA_LOAD_COPY_DST */
    texobj(&b, D, 500);                                                               /* the previous frame's copy, drawn first */
    aurora_cmd(&b, 0x0037), put64(&b, D);                                             /* this frame's copy */
    texobj(&b, D, 501);                                                               /* drawn after the copy (a shadow map) */
    aurora_cmd(&b, 0x0034), put64(&b, D);                                             /* destroy */
    texobj(&b, S, 600);                                                               /* an ordinary texture */

    n = port_framegen_test_copy_refs(b.d, b.n, 3, 0, 1, p, v, kind, after, 8);
    check(n == 5 && kind[0] == 0 && kind[1] == 1 && kind[2] == 0 && kind[3] == 2 && kind[4] == 0 && after[0] == 0 && after[2] == 1,
          "copy images: the references of a stream (read, copy, read after the copy, destroy, an ordinary texture) are found and classified");
    check(n == 5 && p[0] == D && p[1] == D && p[2] == D && p[3] == D && p[4] == S && v[0] == 500 && v[2] == 501,
          "copy images: replay 0 is the game's own buffer, untouched (one replay is the live frame)");
    n = port_framegen_test_copy_refs(b.d, b.n, 3, 1, 1, p, v, kind, after, 8);
    check(n == 5 && p[1] != D && p[1] != 0 && p[2] == p[1] && p[3] == p[1] && p[4] == S && v[4] == 600,
          "copy images: replay 1 copies into its own version, draws it after the copy, destroys it, and leaves other textures alone");
    check(n == 5 && p[0] == p[1] && p[0] != D, "copy images: replay 1 reads what replay 1 of the previous tick wrote (version 1), and then writes it");
    check(n == 5 && v[0] != 500 && v[2] != 501, "copy images: the texture's data version changes with the pointer, so that Aurora rebinds");
    n = port_framegen_test_copy_refs(b.d, b.n, 3, 3, 1, p, v, kind, after, 8);
    check(n == 5 && p[0] != p[1] && p[1] != D && p[0] != D, "copy images: with fewer versions written than replays, the read takes the last written one");
    /* not interpolated (the pause screen): replay 1 reads version 2 (the last one written) although it writes version 1; replay 2
     * reads version 2 as well, and now it is the version it writes */
    n = port_framegen_test_copy_refs(b.d, b.n, 3, 1, 0, p, v, kind, after, 8);
    check(n == 5 && p[0] != p[1] && p[0] != D && p[1] != D, "copy images: a tick that is not interpolated reads the last version written, not its own replay's");
    n = port_framegen_test_copy_refs(b.d, b.n, 3, 2, 0, p, v, kind, after, 8);
    check(n == 5 && p[0] == p[1] && p[0] != D, "copy images: ...in every replay (replay 2 reads version 2, which it also writes)");
}

/* ---- the camera's motion ------------------------------------------------------------------------------------------------ */

#define CAM_STATIC 14

/* View = R_y(-yaw) * (p - c) for a thing of the world at p (own rotation about y): 3x4. */
static void view_of(float m[12], double yaw, double cx, double cz, double px, double py, double pz, double own_yaw)
{
    double r[3][3], d[3] = { px - cx, py, pz - cz }, o[3][3];
    int i, j;

    rot_axis(0, 1, 0, -yaw, r);
    rot_axis(0, 1, 0, own_yaw, o);
    for (i = 0; i < 3; i++) {
        for (j = 0; j < 3; j++) {
            m[i * 4 + j] = (float)(r[i][0] * o[0][j] + r[i][1] * o[1][j] + r[i][2] * o[2][j]);
        }
        m[i * 4 + 3] = (float)(r[i][0] * d[0] + r[i][1] * d[1] + r[i][2] * d[2]);
    }
}

static void static_pos(int i, double* x, double* z)
{
    double a = 6.283185307179586 * i / CAM_STATIC;

    *x = 25.0 * cos(a), *z = -40.0 + 25.0 * sin(a);
}

/* A scene seen by a camera at yaw `yaw`, position (cx, cz): 14 pieces of scenery in a ring, a monster walking along x, and a sky dome that
 * turns with the world and is centred on the camera (no translation). */
static void cam_scene(Buf* b, double yaw, double cx, double cz, double monster_x)
{
    float m[12];
    int i;
    double x, z;

    b->n = 0;
    setup_vertex_format(b);
    for (i = 0; i < CAM_STATIC; i++) {
        static_pos(i, &x, &z);
        view_of(m, yaw, cx, cz, x, 0.0, z, 0.1 * i);
        pos_mtx(b, i % 8, m);
        draw(b, 100 * (i + 1), 3);
    }
    view_of(m, yaw, cx, cz, monster_x, 0.0, -40.0, 0.3);
    pos_mtx(b, 2, m);
    draw(b, 5000, 3);
    view_of(m, yaw, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0); /* the sky: rotation only */
    pos_mtx(b, 3, m);
    draw(b, 6000, 3);
    drawdone(b);
}

static void test_camera(void)
{
    Buf a = { { 0 }, 0 }, b = { { 0 }, 0 };
    PortFramegenCamTest t, off;
    float expect[12];
    double x, z, worst = 0.0;
    int i, found, off_refused = 0;

    /* the camera dollies 14 units forward and turns 3.4 degrees in one tick; the scenery is 25 to 65 units away */
    cam_scene(&a, 0.0, 0.0, 0.0, -6.0);
    cam_scene(&b, 0.06, 2.0, -14.0, -4.0);
    found = port_framegen_test_camera(a.d, a.n, b.d, b.n, 1, 0.5, 0, &t);
    check(found && t.cam_ok && fabs(t.rot_deg - 0.06 * 180.0 / 3.14159265358979) < 0.05 && t.inliers >= CAM_STATIC - 1,
          "camera: a dolly and a turn of the camera are found from the paired matrices (turn 3.4 degrees, the scenery agrees)");
    check(found && t.cut == 0 && t.jumps <= 1, "camera: ...and nothing but the sky (attached to the view) is refused");
    found = port_framegen_test_camera(a.d, a.n, b.d, b.n, 0, 0.5, 0, &off);
    check(found && off.jumps >= 3, "camera: without the estimate the same tick refuses the near objects (each judged by its own distance)");
    for (i = 0; i < CAM_STATIC; i++) {
        int ok = port_framegen_test_camera(a.d, a.n, b.d, b.n, 1, 0.5, i, &t);

        static_pos(i, &x, &z);
        view_of(expect, 0.03, 1.0, -7.0, x, 0.0, z, 0.1 * i); /* the world seen from the camera half way */
        worst = fmax(worst, max_diff(t.out, expect, 12));
        if (!ok || t.rec_refused) {
            worst = 1e9;
        }
        ok = port_framegen_test_camera(a.d, a.n, b.d, b.n, 0, 0.5, i, &off);
        off_refused += off.rec_refused;
    }
    check(worst < 0.5, "camera: every piece of scenery is half way at alpha 0.5 (within 0.5 units of the camera's half-way view, at 25 to 65 units)");
    check(off_refused >= 1, "camera: ...which the judgement without the estimate did not give (some of them were refused and stepped)");
    /* the monster walks 2 units along x while the camera moves */
    found = port_framegen_test_camera(a.d, a.n, b.d, b.n, 1, 0.5, CAM_STATIC, &t);
    view_of(expect, 0.03, 1.0, -7.0, -5.0, 0.0, -40.0, 0.3);
    check(found && !t.rec_refused && max_diff(t.out, expect, 12) < 0.5, "camera: a monster walking while the camera moves is half way in the world (its own motion plus the camera's)");
    /* the sky is attached to the view: it must not drift by the camera's translation */
    found = port_framegen_test_camera(a.d, a.n, b.d, b.n, 1, 0.5, CAM_STATIC + 1, &t);
    check(found && !t.rec_refused && fabs(t.out[3]) < 1e-3 && fabs(t.out[7]) < 1e-3 && fabs(t.out[11]) < 1e-3,
          "camera: a thing attached to the view (a sky dome, no translation) stays where it is while the camera moves");
    /* alpha 1 is the tick itself */
    found = port_framegen_test_camera(a.d, a.n, b.d, b.n, 1, 1.0, 5, &t);
    {
        float want[12];

        static_pos(5, &x, &z);
        view_of(want, 0.06, 2.0, -14.0, x, 0.0, z, 0.5);
        check(found && max_diff(t.out, want, 12) < 1e-3, "camera: at alpha 1 the scenery is where the tick has it (to the rounding of the camera's own estimate)");
    }
    /* a camera that stands still is not a motion */
    cam_scene(&b, 0.0, 0.0, 0.0, -4.0);
    found = port_framegen_test_camera(a.d, a.n, b.d, b.n, 1, 0.5, 0, &t);
    check(found && !t.cam_ok && !t.cut, "camera: a camera that stood still is no motion (only the monster moved)");
    /* a cut: the camera is somewhere else, looking elsewhere */
    cam_scene(&b, 1.3, 30.0, -90.0, -4.0);
    found = port_framegen_test_camera(a.d, a.n, b.d, b.n, 1, 0.5, 0, &t);
    check(found && t.cut == 1, "camera: a camera that turned 75 degrees in one tick has cut: nothing is interpolated");
    cam_scene(&b, 0.02, 60.0, -90.0, -4.0);
    found = port_framegen_test_camera(a.d, a.n, b.d, b.n, 1, 0.5, 0, &t);
    check(found && t.cut == 1, "camera: ...and so has one that jumped more than half the distance of the scene");
}

/* ---- identical models ------------------------------------------------------------------------------------------------------ */

#define IM_MAX 100
#define IM_WRITES 2048

/* Models drawn from the same data: `nm` models of `nparts` meshes each, drawn in `order`. Mesh p of model m sits at pos[m] + (0.5 p, 0, 0) and is turned
 * by 0.2 p + `turn` about y; mesh `zero_part` has no translation at all (it does not tell the models apart by anything). `tag` makes the meshes of
 * different sets of models different draws. */
static void im_begin(Buf* b)
{
    b->n = 0;
    setup_vertex_format(b);
}

static void im_add(Buf* b, int tag, int nm, int nparts, const double (*pos)[3], const int* order, int zero_part, double turn)
{
    int oi, p;

    for (oi = 0; oi < nm; oi++) {
        int m = order[oi];

        for (p = 0; p < nparts; p++) {
            float mt[12];

            if (p == zero_part) {
                make_mtx(mt, 0, 1, 0, 0.3, 1, 1, 1, 0, 0, 0);
            } else {
                make_mtx(mt, 0, 1, 0, 0.2 * p + turn, 1, 1, 1, pos[m][0] + 0.5 * p, pos[m][1], pos[m][2]);
            }
            pos_mtx(b, p % 8, mt);
            draw(b, tag + 10 * p, 4);
        }
    }
}

typedef struct ImResult {
    int n;                /* position writes of the second tick */
    int correct, wrong, unpaired;
    int how_motion, how_ambiguous, how_same, how_new, how_window;
    int status_ambiguous;
} ImResult;

/* Judges the writes [base1, base1 + nm1 * nparts) of the second tick against the first tick's model order: write (oi, p) must be paired with the same mesh of the same model. */
static void im_judge(int n, const int* pair, const int* status, const int* how, int nparts, int nm0, const int* ord0, int base0, int nm1, const int* ord1, int base1, ImResult* r)
{
    int inv0[IM_MAX], i, k;

    for (i = 0; i < IM_MAX; i++) {
        inv0[i] = -1;
    }
    for (i = 0; i < nm0; i++) {
        inv0[ord0[i]] = i;
    }
    for (k = base1; k < base1 + nm1 * nparts && k < n; k++) {
        int oi = (k - base1) / nparts, p = (k - base1) % nparts, model = ord1[oi];
        int expect = inv0[model] >= 0 ? base0 + inv0[model] * nparts + p : -1;

        if (pair[k] < 0) {
            r->unpaired++;
        } else if (pair[k] == expect) {
            r->correct++;
        } else {
            r->wrong++;
        }
        r->how_motion += how[k] == PORT_FLIGHT_HOW_MOTION;
        r->how_ambiguous += how[k] == PORT_FLIGHT_HOW_AMBIGUOUS;
        r->how_same += how[k] == PORT_FLIGHT_HOW_SAME;
        r->how_new += how[k] == PORT_FLIGHT_HOW_NEW;
        r->how_window += how[k] == PORT_FLIGHT_HOW_WINDOW;
        r->status_ambiguous += status[k] == PORT_FLIGHT_ST_AMBIGUOUS;
    }
    r->n = n;
}

static void im_pair(const Buf* a, const Buf* b, int inst, int nparts, int nm0, const int* ord0, int nm1, const int* ord1, ImResult* r)
{
    static int pair[IM_WRITES], status[IM_WRITES], how[IM_WRITES];
    int n = port_framegen_test_instances(a->d, a->n, b->d, b->n, inst, pair, status, how, IM_WRITES);

    memset(r, 0, sizeof(*r));
    im_judge(n, pair, status, how, nparts, nm0, ord0, 0, nm1, ord1, 0, r);
}

static unsigned im_rand(unsigned* s)
{
    *s = *s * 1103515245u + 12345u;
    return (*s >> 8) & 0xFFFFu;
}

static void im_shuffle(int* a, int n, unsigned* s)
{
    int i;

    for (i = n - 1; i > 0; i--) {
        int j = (int)(im_rand(s) % (unsigned)(i + 1)), t = a[i];

        a[i] = a[j], a[j] = t;
    }
}

/* The cheapest way to give each of the smaller side's items a distinct partner on the other side, by trying every way. */
static double brute_assign(const double* C, int nc, int np)
{
    long total = 1, code;
    double best = 1e300;
    int m = nc < np ? nc : np, k;

    for (k = 0; k < nc; k++) {
        total *= (np + 1);
    }
    for (code = 0; code < total; code++) {
        long c = code;
        int cnt = 0, ok = 1;
        unsigned char used[8] = { 0 };
        double sum = 0.0;

        for (k = 0; k < nc && ok; k++) {
            int v = (int)(c % (np + 1));

            c /= (np + 1);
            if (v == 0) {
                continue;
            }
            if (used[v - 1]) {
                ok = 0;
                break;
            }
            used[v - 1] = 1, cnt++;
            sum += C[k * np + (v - 1)];
        }
        if (ok && cnt == m && sum < best) {
            best = sum;
        }
    }
    return best;
}

static void test_assign(void)
{
    unsigned seed = 777;
    int trial, bad = 0, i;

    for (trial = 0; trial < 400; trial++) {
        int nc = 1 + (int)(im_rand(&seed) % 5), np = 1 + (int)(im_rand(&seed) % 5), partner[8], m = nc < np ? nc : np, cnt = 0;
        double C[25], got;
        unsigned char used[8] = { 0 };

        for (i = 0; i < nc * np; i++) {
            C[i] = (double)(im_rand(&seed) % 1000) / 10.0;
        }
        got = fg_assign(C, nc, np, partner);
        for (i = 0; i < nc; i++) {
            if (partner[i] >= 0) {
                cnt++;
                bad += used[partner[i]];
                used[partner[i]] = 1;
            }
        }
        bad += cnt != m;
        bad += fabs(got - brute_assign(C, nc, np)) > 1e-9;
    }
    check(bad == 0, "instances: the assignment is the minimum-cost one (400 random matrices up to 5 x 5, rectangular too, against trying every way)");
}

static void test_instances(void)
{
    static const double base[5][3] = { { -24, 0, -100 }, { -12, 3, -102 }, { 0, -2, -98 }, { 13, 1, -101 }, { 25, 2, -99 } };
    Buf a = { { 0 }, 0 }, b = { { 0 }, 0 };
    ImResult r;
    double p0[IM_MAX][3], p1[IM_MAX][3];
    int ord0[IM_MAX], ord1[IM_MAX], i, k, perm_ok, perm_n;
    unsigned seed = 4242;

    /* two models, drawn in the other order in the second tick: the old pairing (by draw order) blends one with the other */
    for (i = 0; i < 2; i++) {
        p0[i][0] = (i == 0 ? -8.0 : 8.0), p0[i][1] = 0.0, p0[i][2] = -100.0;
        p1[i][0] = p0[i][0] + (i == 0 ? 0.6 : -0.4), p1[i][1] = 0.1, p1[i][2] = p0[i][2];
    }
    ord0[0] = 0, ord0[1] = 1;
    ord1[0] = 1, ord1[1] = 0;
    im_begin(&a), im_add(&a, 1000, 2, 3, p0, ord0, -1, 0.0), drawdone(&a);
    im_begin(&b), im_add(&b, 1000, 2, 3, p1, ord1, -1, 0.01), drawdone(&b);
    im_pair(&a, &b, 0, 3, 2, ord0, 2, ord1, &r);
    check(r.n == 6 && r.wrong == 6, "instances: without the matching, two models drawn in the other order are paired with each other (the flicker: every mesh blends with the other model's)");
    im_pair(&a, &b, 1, 3, 2, ord0, 2, ord1, &r);
    check(r.n == 6 && r.correct == 6 && r.wrong == 0 && r.how_motion == 6, "instances: two models drawn in the other order are matched by motion: every mesh with its own model (6 of 6)");
    ord1[0] = 0, ord1[1] = 1;
    im_begin(&b), im_add(&b, 1000, 2, 3, p1, ord1, -1, 0.01), drawdone(&b);
    im_pair(&a, &b, 1, 3, 2, ord0, 2, ord1, &r);
    check(r.correct == 6 && r.how_motion == 0, "instances: ...and in the same order they are paired by draw order (nothing to correct)");

    /* three models, every order of the second tick against the first */
    perm_ok = perm_n = 0;
    for (i = 0; i < 3; i++) {
        p0[i][0] = -12.0 + 12.0 * i, p0[i][1] = (double)i, p0[i][2] = -100.0 - i;
        p1[i][0] = p0[i][0] + 0.3 + 0.1 * i, p1[i][1] = p0[i][1] - 0.2, p1[i][2] = p0[i][2] + 0.1;
        ord0[i] = i;
    }
    im_begin(&a), im_add(&a, 3000, 3, 4, p0, ord0, -1, 0.0), drawdone(&a);
    for (k = 0; k < 6; k++) {
        static const int perms[6][3] = { { 0, 1, 2 }, { 0, 2, 1 }, { 1, 0, 2 }, { 1, 2, 0 }, { 2, 0, 1 }, { 2, 1, 0 } };

        memcpy(ord1, perms[k], sizeof(int) * 3);
        im_begin(&b), im_add(&b, 3000, 3, 4, p1, ord1, -1, 0.02), drawdone(&b);
        im_pair(&a, &b, 1, 4, 3, ord0, 3, ord1, &r);
        perm_n++;
        perm_ok += r.n == 12 && r.correct == 12;
    }
    check(perm_ok == perm_n, "instances: three models of four meshes, drawn in each of the 6 possible orders, every mesh is paired with its own model");

    /* five models, random orders and motions, two meshes each */
    perm_ok = perm_n = 0;
    for (k = 0; k < 40; k++) {
        for (i = 0; i < 5; i++) {
            p0[i][0] = base[i][0], p0[i][1] = base[i][1], p0[i][2] = base[i][2];
            p1[i][0] = base[i][0] + ((int)(im_rand(&seed) % 200) - 100) / 100.0;
            p1[i][1] = base[i][1] + ((int)(im_rand(&seed) % 200) - 100) / 200.0;
            p1[i][2] = base[i][2] + ((int)(im_rand(&seed) % 200) - 100) / 100.0;
            ord0[i] = i;
            ord1[i] = i;
        }
        im_shuffle(ord0, 5, &seed);
        im_shuffle(ord1, 5, &seed);
        im_begin(&a), im_add(&a, 5000, 5, 2, p0, ord0, -1, 0.0), drawdone(&a);
        im_begin(&b), im_add(&b, 5000, 5, 2, p1, ord1, -1, 0.03), drawdone(&b);
        im_pair(&a, &b, 1, 2, 5, ord0, 5, ord1, &r);
        perm_n++;
        perm_ok += r.n == 10 && r.correct == 10;
    }
    check(perm_ok == perm_n, "instances: five models of two meshes, 40 random orders (both ticks) and random motions of up to a unit: all 400 meshes paired with their own model");

    /* a mesh that carries no information (no translation, the same in every model): it follows the model the other meshes decided */
    for (i = 0; i < 3; i++) {
        ord0[i] = i;
    }
    ord1[0] = 2, ord1[1] = 0, ord1[2] = 1;
    im_begin(&a), im_add(&a, 3000, 3, 3, p0, ord0, 1, 0.0), drawdone(&a);
    im_begin(&b), im_add(&b, 3000, 3, 3, p1, ord1, 1, 0.02), drawdone(&b);
    im_pair(&a, &b, 1, 3, 3, ord0, 3, ord1, &r);
    check(r.n == 9 && r.correct == 9, "instances: a mesh with nothing to tell the models apart (no translation) is paired with the same model as the meshes that do (one decision per model)");

    /* the models are close: still told apart when the motion is small against the distance, ambiguous when it is not */
    for (i = 0; i < 2; i++) {
        p0[i][0] = (i == 0 ? -3.0 : 3.0), p0[i][1] = 0.0, p0[i][2] = -100.0;
        p1[i][0] = p0[i][0] + (i == 0 ? 0.1 : -0.1), p1[i][1] = 0.0, p1[i][2] = p0[i][2];
    }
    ord0[0] = 0, ord0[1] = 1;
    ord1[0] = 1, ord1[1] = 0;
    im_begin(&a), im_add(&a, 1000, 2, 2, p0, ord0, -1, 0.0), drawdone(&a);
    im_begin(&b), im_add(&b, 1000, 2, 2, p1, ord1, -1, 0.0), drawdone(&b);
    im_pair(&a, &b, 1, 2, 2, ord0, 2, ord1, &r);
    check(r.n == 4 && r.correct == 4 && r.how_motion == 4, "instances: two models 6 units apart that move 0.1 and are drawn in the other order are still told apart");
    for (i = 0; i < 2; i++) {
        p0[i][0] = (i == 0 ? -1.0 : 1.0);
        p1[i][0] = (i == 0 ? 0.0 : 0.0001); /* both arrive at the same place: either match costs the same */
    }
    ord1[0] = 0, ord1[1] = 1;
    im_begin(&a), im_add(&a, 1000, 2, 2, p0, ord0, -1, 0.0), drawdone(&a);
    im_begin(&b), im_add(&b, 1000, 2, 2, p1, ord1, -1, 0.0), drawdone(&b);
    im_pair(&a, &b, 1, 2, 2, ord0, 2, ord1, &r);
    check(r.n == 4 && r.wrong == 0 && r.correct == 0 && r.unpaired == 4 && r.how_ambiguous == 4 && r.status_ambiguous == 4,
          "instances: two models that meet at one place (either match equally good) are ambiguous: not paired, drawn as the tick has them");
    check(r.wrong == 0, "instances: ...and never blended with the wrong partner");

    /* nothing changed at all: settled by draw order, no cost, not ambiguous even for models at the same place */
    for (i = 0; i < 2; i++) {
        p0[i][0] = 5.0, p0[i][1] = 0.0, p0[i][2] = -100.0;
    }
    ord1[0] = 0, ord1[1] = 1;
    im_begin(&a), im_add(&a, 1000, 2, 2, p0, ord0, -1, 0.0), drawdone(&a);
    im_begin(&b), im_add(&b, 1000, 2, 2, p0, ord1, -1, 0.0), drawdone(&b);
    im_pair(&a, &b, 1, 2, 2, ord0, 2, ord1, &r);
    check(r.n == 4 && r.correct == 4 && r.how_same == 4 && r.status_ambiguous == 0, "instances: models that did not change at all (even at one place) are settled by draw order, not ambiguous");

    /* a model teleports: it is never blended with another, and the others are not affected */
    for (i = 0; i < 3; i++) {
        p0[i][0] = -30.0 + 30.0 * i, p0[i][1] = 0.0, p0[i][2] = -100.0;
        p1[i][0] = p0[i][0] + 0.5, p1[i][1] = 0.0, p1[i][2] = p0[i][2];
        ord0[i] = i;
        ord1[i] = i;
    }
    p1[2][0] = 400.0; /* the third one jumps */
    ord1[0] = 1, ord1[1] = 2, ord1[2] = 0;
    im_begin(&a), im_add(&a, 1000, 3, 2, p0, ord0, -1, 0.0), drawdone(&a);
    im_begin(&b), im_add(&b, 1000, 3, 2, p1, ord1, -1, 0.0), drawdone(&b);
    im_pair(&a, &b, 1, 2, 3, ord0, 3, ord1, &r);
    check(r.n == 6 && r.wrong == 0, "instances: a model that teleports (and a changed draw order) is never blended with another model");
    check(r.correct >= 4, "instances: ...and the models that did not teleport keep their own partners");

    /* a model appears / disappears */
    for (i = 0; i < 3; i++) {
        p0[i][0] = -20.0 + 20.0 * i, p0[i][1] = 0.0, p0[i][2] = -100.0;
        p1[i][0] = p0[i][0] + 0.4, p1[i][1] = 0.0, p1[i][2] = p0[i][2];
    }
    ord0[0] = 0, ord0[1] = 1; /* two models, 0 and 1 */
    ord1[0] = 2, ord1[1] = 0, ord1[2] = 1; /* three, the new one (2) drawn first */
    im_begin(&a), im_add(&a, 1000, 2, 2, p0, ord0, -1, 0.0), drawdone(&a);
    im_begin(&b), im_add(&b, 1000, 3, 2, p1, ord1, -1, 0.0), drawdone(&b);
    im_pair(&a, &b, 1, 2, 2, ord0, 3, ord1, &r);
    check(r.n == 6 && r.correct == 4 && r.unpaired == 2 && r.wrong == 0 && r.how_new == 2, "instances: a model that appears (drawn first) has no partner; the two that were there keep theirs");
    ord0[0] = 0, ord0[1] = 1, ord0[2] = 2; /* three before ... */
    ord1[0] = 0, ord1[1] = 2; /* ... two now, the middle one is gone */
    im_begin(&a), im_add(&a, 1000, 3, 2, p0, ord0, -1, 0.0), drawdone(&a);
    im_begin(&b), im_add(&b, 1000, 2, 2, p1, ord1, -1, 0.0), drawdone(&b);
    im_pair(&a, &b, 1, 2, 3, ord0, 2, ord1, &r);
    check(r.n == 4 && r.correct == 4, "instances: a model that goes away (the middle one) does not shift the others' partners");

    /* two sets of models, each in its own order: told apart as two families */
    {
        double q0[IM_MAX][3], q1[IM_MAX][3];
        int o0[IM_MAX], o1[IM_MAX], s0[IM_MAX], s1[IM_MAX];
        static int pair[IM_WRITES], status[IM_WRITES], how[IM_WRITES];
        ImResult ra, rb;
        int n;

        for (i = 0; i < 3; i++) {
            p0[i][0] = -20.0 + 20.0 * i, p0[i][1] = 0.0, p0[i][2] = -100.0;
            p1[i][0] = p0[i][0] + 0.5, p1[i][1] = 0.0, p1[i][2] = -100.0;
            q0[i][0] = -15.0 + 15.0 * i, q0[i][1] = 20.0, q0[i][2] = -140.0;
            q1[i][0] = q0[i][0] - 0.5, q1[i][1] = 20.0, q1[i][2] = -140.0;
            o0[i] = i, s0[i] = i;
        }
        o1[0] = 2, o1[1] = 0, o1[2] = 1;
        s1[0] = 1, s1[1] = 0, s1[2] = 2;
        im_begin(&a), im_add(&a, 1000, 3, 2, p0, o0, -1, 0.0), im_add(&a, 7000, 3, 2, q0, s0, -1, 0.0), drawdone(&a);
        im_begin(&b), im_add(&b, 1000, 3, 2, p1, o1, -1, 0.0), im_add(&b, 7000, 3, 2, q1, s1, -1, 0.0), drawdone(&b);
        n = port_framegen_test_instances(a.d, a.n, b.d, b.n, 1, pair, status, how, IM_WRITES);
        memset(&ra, 0, sizeof(ra)), memset(&rb, 0, sizeof(rb));
        im_judge(n, pair, status, how, 2, 3, o0, 0, 3, o1, 0, &ra);
        im_judge(n, pair, status, how, 2, 3, s0, 6, 3, s1, 6, &rb);
        check(n == 12 && ra.correct == 6 && rb.correct == 6, "instances: two sets of three models, each drawn in its own new order, are matched separately (12 of 12)");
    }

    /* a large group (more than the assignment handles): the draw order is kept where it is clearly right and doubted, never changed, where it is not */
    {
        int n80 = 80;
        double g0[IM_MAX][3], g1[IM_MAX][3];
        int o0[IM_MAX], o1[IM_MAX];
        int wrong_total = 0, c;

        for (i = 0; i < n80; i++) {
            g0[i][0] = 6.0 * i - 240.0, g0[i][1] = 0.0, g0[i][2] = -100.0;
            g1[i][0] = g0[i][0] + 0.2 * (1 + (i % 3)), g1[i][1] = 0.0, g1[i][2] = -100.0; /* each moves a little, not all alike */
            o0[i] = i;
            o1[i] = i;
        }
        im_begin(&a), im_add(&a, 1000, n80, 1, g0, o0, -1, 0.0), drawdone(&a);
        im_begin(&b), im_add(&b, 1000, n80, 1, g1, o1, -1, 0.0), drawdone(&b);
        im_pair(&a, &b, 1, 1, n80, o0, n80, o1, &r);
        check(r.n == n80 && r.correct == n80 && r.how_window == n80, "instances: a group of 80 identical models in the same draw order keeps its pairs (80 of 80, checked against the blocks around each)");
        for (i = 0; i < n80; i++) {
            o1[i] = (i / 4) * 4 + 3 - (i % 4); /* every four models drawn in the reverse order */
        }
        im_begin(&b), im_add(&b, 1000, n80, 1, g1, o1, -1, 0.0), drawdone(&b);
        im_pair(&a, &b, 1, 1, n80, o0, n80, o1, &r);
        check(r.n == n80 && r.wrong == 0 && r.how_ambiguous > n80 / 2, "instances: ...and when the order of the 80 changed (fours reversed) no block gets a wrong partner: the doubtful ones are left unpaired");
        for (c = 0; c < 12; c++) {
            for (i = 0; i < n80; i++) {
                o1[i] = i;
            }
            im_shuffle(o1, n80, &seed);
            im_begin(&b), im_add(&b, 1000, n80, 1, g1, o1, -1, 0.0), drawdone(&b);
            im_pair(&a, &b, 1, 1, n80, o0, n80, o1, &r);
            wrong_total += r.wrong;
        }
        check(wrong_total == 0, "instances: ...and 80 shuffled completely (12 shuffles) never get a wrong pair");
    }

    /* the property that matters, over many random scenes with models at all distances: never a wrong partner that is blended */
    {
        int bad = 0, total = 0, case_i;

        for (case_i = 0; case_i < 300; case_i++) {
            int nm = 2 + (int)(im_rand(&seed) % 5), nparts = 1 + (int)(im_rand(&seed) % 4);
            double sep = 1.0 + (double)(im_rand(&seed) % 400) / 10.0, mv = (double)(im_rand(&seed) % 100) / 50.0;
            double pp0[IM_MAX][3], pp1[IM_MAX][3];
            int oa[IM_MAX], ob[IM_MAX];

            for (i = 0; i < nm; i++) {
                pp0[i][0] = sep * i, pp0[i][1] = (double)(im_rand(&seed) % 100) / 50.0, pp0[i][2] = -100.0 + (double)(im_rand(&seed) % 100) / 10.0;
                pp1[i][0] = pp0[i][0] + mv * (((int)(im_rand(&seed) % 200) - 100) / 100.0);
                pp1[i][1] = pp0[i][1] + mv * (((int)(im_rand(&seed) % 200) - 100) / 100.0);
                pp1[i][2] = pp0[i][2] + mv * (((int)(im_rand(&seed) % 200) - 100) / 100.0);
                oa[i] = ob[i] = i;
            }
            im_shuffle(oa, nm, &seed);
            im_shuffle(ob, nm, &seed);
            im_begin(&a), im_add(&a, 1000, nm, nparts, pp0, oa, -1, 0.0), drawdone(&a);
            im_begin(&b), im_add(&b, 1000, nm, nparts, pp1, ob, -1, 0.02), drawdone(&b);
            im_pair(&a, &b, 1, nparts, nm, oa, nm, ob, &r);
            total++;
            bad += r.wrong > 0;
            if (sep > 12.0 * (mv + 0.1)) { /* clearly apart: every mesh must have found its model */
                bad += r.correct != nm * nparts;
            }
        }
        check(bad == 0, "instances: 300 random scenes (2 to 6 models of 1 to 4 meshes, spacing 1 to 41 units, motion up to 2): no wrong partner is ever blended, and models clearly apart are always right");
        (void)total;
    }
}

/* Three identical models that stand still in the world while the camera dollies and turns, drawn in another order in the second tick, among 14 pieces of scenery
 * (distinct draws) that give the camera estimate something to find. In view space every model moves by the camera's 14 units against 8 units between the models: judged
 * as they are written the match is in doubt, after the camera's motion is taken out it is clear. */
static void cam_models_scene(Buf* b, double yaw, double cx, double cz, const int* order)
{
    float m[12];
    int i, oi;
    double x, z;

    im_begin(b);
    for (i = 0; i < CAM_STATIC; i++) {
        static_pos(i, &x, &z);
        view_of(m, yaw, cx, cz, x, 0.0, z, 0.1 * i);
        pos_mtx(b, i % 8, m);
        draw(b, 100 * (i + 1), 3);
    }
    for (oi = 0; oi < 3; oi++) {
        view_of(m, yaw, cx, cz, -8.0 + 8.0 * order[oi], 0.0, -40.0, 0.3);
        pos_mtx(b, 2, m);
        draw(b, 5000, 3);
    }
    drawdone(b);
}

static void test_instances_camera(void)
{
    Buf a = { { 0 }, 0 }, b = { { 0 }, 0 };
    static int pair[IM_WRITES], status[IM_WRITES], how[IM_WRITES];
    static const int perms[3][3] = { { 2, 0, 1 }, { 1, 0, 2 }, { 2, 1, 0 } };
    int ord0[3] = { 0, 1, 2 }, k, n, ok = 1, found = 0;

    for (k = 0; k < 3; k++) {
        int oi, inv0[3] = { 0, 1, 2 };

        cam_models_scene(&a, 0.0, 0.0, 0.0, ord0);
        cam_models_scene(&b, 0.06, 2.0, -14.0, perms[k]);
        n = port_framegen_test_instances(a.d, a.n, b.d, b.n, 1, pair, status, how, IM_WRITES);
        ok &= n == CAM_STATIC + 3;
        for (oi = 0; oi < 3; oi++) {
            int mdl = perms[k][oi];

            ok &= n > CAM_STATIC + oi && pair[CAM_STATIC + oi] == CAM_STATIC + inv0[mdl];
            found += n > CAM_STATIC + oi && how[CAM_STATIC + oi] == PORT_FLIGHT_HOW_MOTION;
        }
    }
    check(ok, "instances: three identical models standing still in the world while the camera dollies 14 units and turns, drawn in each of three other orders, are matched with their own partners (the match is made again once the camera's motion is known)");
    check(found > 0, "instances: ...by motion (the draw order was not the right partner)");
}

/* ---- shadow texture matrices ------------------------------------------------------------------------------------------ */

/* a post-transform texture matrix write (XF 0x500 + word offset, 12 words) */
static void tex_mtx(Buf* b, int off, const float m[12])
{
    int i;

    put8(b, 0x10), put32(b, (uint32_t)(0x500 + off) | (11u << 16));
    for (i = 0; i < 12; i++) {
        putf(b, m[i]);
    }
}

/* A tick that draws `n` receivers (draw tags tag0, tag0 + 100, ...), each preceded by a texture matrix write: `t[i]` for receiver i (NULL: none), and a UV
 * transform write before the first draw that no one noted. */
static void shadow_stream(Buf* b, int n, const float* const* t, int tag0, int with_uv)
{
    static const float uv[12] = { 2, 0, 0, 0.25f, 0, 2, 0, 0.5f, 0, 0, 1, 0 };
    int i;

    b->n = 0;
    setup_vertex_format(b);
    viewport(b);
    for (i = 0; i < n; i++) {
        if (i == 0 && with_uv) {
            tex_mtx(b, 24, uv);
        }
        if (t[i] != NULL) {
            tex_mtx(b, 12, t[i]);
        }
        draw(b, tag0 + 100 * i, 5);
    }
    drawdone(b);
}

/* the shadow matrix of a light at distance: scale `s` on the s and t rows, translation (tx, ty) */
static void shadow_mtx(float m[12], double s, double tx, double ty)
{
    static const float base[12] = { -0.0044f, 0.00065f, -0.00435f, 0, 0.00414f, -0.00484f, -0.00491f, 0, 0, 0, 0, 1 };
    int i;

    for (i = 0; i < 12; i++) {
        m[i] = base[i];
    }
    for (i = 0; i < 3; i++) {
        m[i] = (float)(base[i] * s);
        m[4 + i] = (float)(base[4 + i] * s);
    }
    m[3] = (float)tx;
    m[7] = (float)ty;
}

static void test_shadow(void)
{
    Buf a = { { 0 }, 0 }, b = { { 0 }, 0 };
    float t0[12], t1[12], u0[12], u1[12], big[12], nan_m[12], mid[12];
    const float* ta[3];
    const float* tb[3];
    float notes_a[24], notes_b[24];
    PortFramegenShadowTest r;
    int ok, i;
    double err;

    shadow_mtx(t0, 1.0, -0.268, -0.1866);
    shadow_mtx(t1, 1.06, -0.2685, -0.3);
    shadow_mtx(u0, 1.0, 0.1, 0.2);
    shadow_mtx(u1, 0.97, 0.12, 0.1);
    shadow_mtx(big, 1.4, -0.2685, -0.3);
    shadow_mtx(nan_m, 1.0, 0, 0);
    nan_m[3] = 1e31f;
    for (i = 0; i < 12; i++) {
        mid[i] = 0.5f * (t0[i] + t1[i]);
    }

    /* one receiver: the matrix is found, paired, moves, and is the mean at alpha 0.5 */
    ta[0] = t0, tb[0] = t1;
    shadow_stream(&a, 1, ta, 100, 1);
    shadow_stream(&b, 1, tb, 100, 1);
    memcpy(notes_a, t0, sizeof(t0)), memcpy(notes_b, t1, sizeof(t1));
    ok = port_framegen_test_shadow(a.d, a.n, notes_a, 1, b.d, b.n, notes_b, 1, 0.5, 0, &r);
    check(ok && r.writes == 1 && r.prev_writes == 1 && r.paired == 1 && r.moving == 1,
          "shadow: a noted texture matrix is found among the stream's texture matrix writes (the UV transform that no one noted is not), paired with the previous tick's, and moves");
    err = 0;
    for (i = 0; i < 12; i++) {
        err = fmax(err, fabs((double)r.at_alpha[i] - (double)mid[i]));
    }
    check(ok && err < 1e-6, "shadow: at alpha 0.5 the matrix is the mean of the two ticks' matrices");
    ok = port_framegen_test_shadow(a.d, a.n, notes_a, 1, b.d, b.n, notes_b, 1, 0.0, 0, &r);
    err = 0;
    for (i = 0; i < 12; i++) {
        err = fmax(err, fabs((double)r.at_alpha[i] - (double)t0[i]));
    }
    check(ok && err == 0.0, "shadow: at alpha 0 the matrix is the previous tick's");
    ok = port_framegen_test_shadow(a.d, a.n, notes_a, 1, b.d, b.n, notes_b, 1, 1.0, 0, &r);
    check(ok && memcmp(r.at_alpha, t1, sizeof(t1)) == 0 && r.restored, "shadow: at alpha 1 it is this tick's matrix bit for bit, and patching back restores the stream");

    /* the matrix is not noted: nothing is taken (UV transforms are never touched) */
    ok = port_framegen_test_shadow(a.d, a.n, notes_a, 0, b.d, b.n, notes_b, 0, 0.5, 0, &r);
    check(ok && r.writes == 0 && r.moving == 0, "shadow: without a note from the game no texture matrix write is taken");

    /* three receivers with the same matrix, one of them drawn in this tick only (its draw has no partner): all move, with the same value */
    {
        Buf c = { { 0 }, 0 };
        const float* tc[3] = { t1, t1, t1 };
        const float* tp[2] = { t0, t0 };

        shadow_stream(&a, 2, tp, 100, 0);
        shadow_stream(&c, 3, tc, 100, 0);
        ok = port_framegen_test_shadow(a.d, a.n, notes_a, 1, c.d, c.n, notes_b, 1, 0.5, 2, &r);
        err = 0;
        for (i = 0; i < 12; i++) {
            err = fmax(err, fabs((double)r.at_alpha[i] - (double)mid[i]));
        }
        check(ok && r.writes == 3 && r.paired == 3 && r.moving == 3 && err < 1e-6,
              "shadow: receivers that carry one matrix all move with it, also a mesh that has no partner of its own in the previous tick");
    }

    /* identical: nothing to interpolate; a jump in scale (+40 percent): refused; not finite: refused */
    shadow_stream(&b, 1, ta, 100, 0);
    ok = port_framegen_test_shadow(a.d, a.n, notes_a, 1, b.d, b.n, notes_a, 1, 0.5, 0, &r);
    check(ok && r.paired == 1 && r.moving == 0, "shadow: a matrix that did not change is paired and left alone");
    {
        const float* tj[1] = { big };

        shadow_stream(&b, 1, tj, 100, 0);
        memcpy(notes_b, big, sizeof(big));
        shadow_stream(&a, 1, ta, 100, 0);
        ok = port_framegen_test_shadow(a.d, a.n, notes_a, 1, b.d, b.n, notes_b, 1, 0.5, 0, &r);
        check(ok && r.paired == 1 && r.moving == 0, "shadow: a change of the shadow map's scale by 40 percent in one tick is a jump (the projection is refused by the same rule): not interpolated");
        tj[0] = nan_m;
        shadow_stream(&b, 1, tj, 100, 0);
        memcpy(notes_b, nan_m, sizeof(nan_m));
        ok = port_framegen_test_shadow(a.d, a.n, notes_a, 1, b.d, b.n, notes_b, 1, 0.5, 0, &r);
        check(ok && r.moving == 0, "shadow: a matrix with a value far out of range is not interpolated");
    }

    /* two shadows (two lights), each paired with its own: both move, each to its own mean */
    {
        const float* t2a[2] = { t0, u0 };
        const float* t2b[2] = { t1, u1 };
        float mid2[12];

        shadow_stream(&a, 2, t2a, 100, 0);
        shadow_stream(&b, 2, t2b, 100, 0);
        memcpy(notes_a, t0, sizeof(t0)), memcpy(notes_a + 12, u0, sizeof(u0));
        memcpy(notes_b, t1, sizeof(t1)), memcpy(notes_b + 12, u1, sizeof(u1));
        ok = port_framegen_test_shadow(a.d, a.n, notes_a, 2, b.d, b.n, notes_b, 2, 0.25, 1, &r);
        for (i = 0; i < 12; i++) {
            mid2[i] = 0.75f * u0[i] + 0.25f * u1[i];
        }
        err = 0;
        for (i = 0; i < 12; i++) {
            err = fmax(err, fabs((double)r.at_alpha[i] - (double)mid2[i]));
        }
        check(ok && r.writes == 2 && r.paired == 2 && r.moving == 2 && err < 1e-6, "shadow: two shadows each move to their own matrix (alpha 0.25 of the second one)");
    }

    /* no previous tick with shadows: nothing is paired */
    {
        Buf c = { { 0 }, 0 };

        shadow_stream(&c, 1, ta, 100, 0);
        c.n = 0;
        setup_vertex_format(&c);
        viewport(&c);
        draw(&c, 100, 5);
        drawdone(&c);
        shadow_stream(&b, 1, tb, 100, 0);
        ok = port_framegen_test_shadow(c.d, c.n, notes_a, 1, b.d, b.n, notes_b, 1, 0.5, 0, &r);
        check(ok && r.writes == 1 && r.paired == 0 && r.moving == 0, "shadow: a tick whose previous tick had no shadow matrix is left alone");
    }
}

int port_selftest_framegen(void)
{
    failures = 0;
    test_math();
    test_walk();
    test_pairing();
    test_assign();
    test_instances();
    test_instances_camera();
    test_copy_refs();
    test_camera();
    test_shadow();
    return failures;
}
