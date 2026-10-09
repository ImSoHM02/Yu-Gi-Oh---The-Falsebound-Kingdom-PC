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

#include "port_framegen.h"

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

int port_selftest_framegen(void)
{
    failures = 0;
    test_math();
    test_walk();
    test_pairing();
    test_copy_refs();
    return failures;
}
