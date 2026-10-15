/*
 * Model import: a glTF 2.0 file (as fk_modelview exports it, edited in Blender or by a script) onto a donor model archive.
 *
 * The donor keeps its joint tree, inverse bind matrices, attach points, animation sets, camera and lights. Every visible mesh of
 * the donor's model set is removed and the glTF's meshes become envelope PObjs on the donor's skeleton root (one DObj per
 * material), the way the game's own skinned monsters are built: vertices with one joint at weight 1 are stored in that joint's
 * space, weighted ones in bind space; at most ten envelopes per PObj (GX has ten position matrices). Materials named "mat_N" reuse
 * the donor's material N (its TEV setup, render mode and textures); a changed texture or colour clones that material with the new
 * image encoded to a GameCube format; other materials are cloned from a donor template. The result is written with the archive
 * writer (mv_hsdarc.c) after dropping what only the old meshes used. See port/modelview/IMPORT.md.
 */
#include "mv_import.h"

#include "mv_arcwalk.h"
#include "mv_hsdarc.h"
#include "mv_json.h"
#include "mv_model_priv.h"
#include "mv_texenc.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define J_SKEL_ROOT (1u << 1)
#define J_ENVELOPE_MODEL (1u << 2)
#define J_PTCL (1u << 5)
#define J_SPLINE (1u << 14)
#define J_BILLBOARDS (0xE00u | 0x2000u)
#define J_DRAW_BITS ((1u << 7) | (1u << 8) | (1u << 16) | (7u << 18)) /* lighting, texgen, specular, opa/xlu/texedge */
#define POBJ_ENV 0x2000
#define POBJ_CULLBACK_F 0x8000
#define MAX_ENV_PER_POBJ 10
#define WEIGHT_STEPS 20 /* envelope weights are quantised to 1/20: every distinct weighting costs a matrix slot */

/* ---- small helpers ------------------------------------------------------------------------------------------------------ */

static void logf_(MvImportReport* r, const char* fmt, ...)
{
    va_list ap;
    size_t n = strlen(r->log);

    if (n + 2 >= sizeof(r->log)) {
        return;
    }
    va_start(ap, fmt);
    vsnprintf(r->log + n, sizeof(r->log) - n - 1, fmt, ap);
    va_end(ap);
    n = strlen(r->log);
    if (n + 1 < sizeof(r->log)) {
        r->log[n] = '\n';
        r->log[n + 1] = '\0';
    }
}

static void mul44(const float* a, const float* b, float* r) /* column-major r = a * b */
{
    float t[16];
    int i, j, k;

    for (j = 0; j < 4; j++) {
        for (i = 0; i < 4; i++) {
            float s = 0;

            for (k = 0; k < 4; k++) {
                s += a[k * 4 + i] * b[j * 4 + k];
            }
            t[j * 4 + i] = s;
        }
    }
    memcpy(r, t, sizeof(t));
}

static void inv44(const float* m, float* r) /* affine */
{
    float a = m[0], b = m[4], c = m[8], d = m[1], e = m[5], f = m[9], g = m[2], h = m[6], i = m[10];
    float det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    float id = fabsf(det) > 1e-30f ? 1.0f / det : 0.0f;
    float t[3] = { m[12], m[13], m[14] };

    r[0] = (e * i - f * h) * id;
    r[4] = (c * h - b * i) * id;
    r[8] = (b * f - c * e) * id;
    r[1] = (f * g - d * i) * id;
    r[5] = (a * i - c * g) * id;
    r[9] = (c * d - a * f) * id;
    r[2] = (d * h - e * g) * id;
    r[6] = (b * g - a * h) * id;
    r[10] = (a * e - b * d) * id;
    r[3] = r[7] = r[11] = 0.0f;
    r[12] = -(r[0] * t[0] + r[4] * t[1] + r[8] * t[2]);
    r[13] = -(r[1] * t[0] + r[5] * t[1] + r[9] * t[2]);
    r[14] = -(r[2] * t[0] + r[6] * t[1] + r[10] * t[2]);
    r[15] = 1.0f;
}

static void xform_p(const float* m, const float* p, float* o)
{
    float x = p[0], y = p[1], z = p[2];

    o[0] = m[0] * x + m[4] * y + m[8] * z + m[12];
    o[1] = m[1] * x + m[5] * y + m[9] * z + m[13];
    o[2] = m[2] * x + m[6] * y + m[10] * z + m[14];
}

static void xform_n(const float* m, const float* p, float* o)
{
    float x = p[0], y = p[1], z = p[2], l;

    o[0] = m[0] * x + m[4] * y + m[8] * z;
    o[1] = m[1] * x + m[5] * y + m[9] * z;
    o[2] = m[2] * x + m[6] * y + m[10] * z;
    l = sqrtf(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]);
    if (l > 1e-12f) {
        o[0] /= l;
        o[1] /= l;
        o[2] /= l;
    }
}

static void ident(float* m)
{
    memset(m, 0, 16 * sizeof(float));
    m[0] = m[5] = m[10] = m[15] = 1.0f;
}

static uint8_t* read_file(const char* path, size_t* n)
{
    FILE* f = fopen(path, "rb");
    long len;
    uint8_t* d;

    if (f == NULL) {
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    len = ftell(f);
    fseek(f, 0, SEEK_SET);
    d = (uint8_t*)malloc((size_t)len + 1);
    if (len < 0 || fread(d, 1, (size_t)len, f) != (size_t)len) {
        fclose(f);
        free(d);
        return NULL;
    }
    fclose(f);
    d[len] = 0;
    *n = (size_t)len;
    return d;
}

static uint32_t le32(const uint8_t* p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void be32w(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void bef32w(uint8_t* p, float f)
{
    uint32_t u;

    memcpy(&u, &f, 4);
    be32w(p, u);
}

/* ---- glTF ------------------------------------------------------------------------------------------------------------- */

typedef struct Gltf {
    MjVal* j;
    char dir[600];
    uint8_t** buf;
    size_t* buf_n;
    int n_buf;
    uint8_t* glb_bin; /* the GLB's binary chunk (buffer 0) */
    size_t glb_bin_n;
    uint8_t* file;
    float* world; /* per node, column-major */
    int* parent;
    int n_nodes;
} Gltf;

static int b64v(int c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}

static uint8_t* b64dec(const char* s, size_t* n)
{
    size_t len = strlen(s), i, k = 0;
    uint8_t* o = (uint8_t*)malloc(len * 3 / 4 + 4);
    uint32_t acc = 0;
    int bits = 0;

    for (i = 0; i < len; i++) {
        int v = b64v((unsigned char)s[i]);

        if (v < 0) {
            continue;
        }
        acc = acc << 6 | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            o[k++] = (uint8_t)(acc >> bits);
        }
    }
    *n = k;
    return o;
}

static uint8_t* load_uri(const Gltf* g, const char* uri, size_t* n)
{
    char path[1200];

    if (strncmp(uri, "data:", 5) == 0) {
        const char* c = strstr(uri, ";base64,");

        return c != NULL ? b64dec(c + 8, n) : NULL;
    }
    snprintf(path, sizeof(path), "%s%s", g->dir, uri);
    {
        /* undo %20-style escapes */
        char* p = path;
        char* q = path;

        while (*p) {
            if (p[0] == '%' && p[1] && p[2]) {
                char hx[3] = { p[1], p[2], 0 };

                *q++ = (char)strtol(hx, NULL, 16);
                p += 3;
            } else {
                *q++ = *p++;
            }
        }
        *q = 0;
    }
    return read_file(path, n);
}

static void gltf_free(Gltf* g)
{
    int i;

    for (i = 0; i < g->n_buf; i++) {
        if (g->buf[i] != g->glb_bin) {
            free(g->buf[i]);
        }
    }
    free(g->buf);
    free(g->buf_n);
    free(g->file);
    free(g->world);
    free(g->parent);
    mj_free(g->j);
}

static void node_local(const MjVal* nd, float* m)
{
    const MjVal* mat = mj_get(nd, "matrix");
    int i;

    if (mj_len(mat) == 16) {
        for (i = 0; i < 16; i++) {
            m[i] = (float)mj_num(mj_at(mat, i), 0);
        }
        return;
    }
    {
        float t[3] = { 0, 0, 0 }, q[4] = { 0, 0, 0, 1 }, s[3] = { 1, 1, 1 };
        const MjVal* tv = mj_get(nd, "translation");
        const MjVal* rv = mj_get(nd, "rotation");
        const MjVal* sv = mj_get(nd, "scale");
        float x, y, z, w;

        for (i = 0; i < 3 && i < mj_len(tv); i++) t[i] = (float)mj_num(mj_at(tv, i), 0);
        for (i = 0; i < 4 && i < mj_len(rv); i++) q[i] = (float)mj_num(mj_at(rv, i), 0);
        for (i = 0; i < 3 && i < mj_len(sv); i++) s[i] = (float)mj_num(mj_at(sv, i), 1);
        x = q[0]; y = q[1]; z = q[2]; w = q[3];
        m[0] = (1 - 2 * (y * y + z * z)) * s[0];
        m[1] = (2 * (x * y + z * w)) * s[0];
        m[2] = (2 * (x * z - y * w)) * s[0];
        m[3] = 0;
        m[4] = (2 * (x * y - z * w)) * s[1];
        m[5] = (1 - 2 * (x * x + z * z)) * s[1];
        m[6] = (2 * (y * z + x * w)) * s[1];
        m[7] = 0;
        m[8] = (2 * (x * z + y * w)) * s[2];
        m[9] = (2 * (y * z - x * w)) * s[2];
        m[10] = (1 - 2 * (x * x + y * y)) * s[2];
        m[11] = 0;
        m[12] = t[0];
        m[13] = t[1];
        m[14] = t[2];
        m[15] = 1;
    }
}

static int gltf_open(Gltf* g, const char* path, char* err, int err_size)
{
    size_t n = 0, json_n;
    const char* json;
    const char* slash;
    const MjVal* bufs;
    const MjVal* nodes;
    int i;

    memset(g, 0, sizeof(*g));
    g->file = read_file(path, &n);
    if (g->file == NULL) {
        snprintf(err, (size_t)err_size, "cannot read %s", path);
        return 0;
    }
    slash = strrchr(path, '/');
    {
        const char* bs = strrchr(path, '\\');

        if (bs != NULL && (slash == NULL || bs > slash)) {
            slash = bs;
        }
    }
    if (slash != NULL) {
        snprintf(g->dir, sizeof(g->dir), "%.*s", (int)(slash - path + 1), path);
    }
    json = (const char*)g->file;
    json_n = n;
    if (n >= 20 && memcmp(g->file, "glTF", 4) == 0) { /* GLB: header, JSON chunk, BIN chunk */
        size_t pos = 12;

        json = NULL;
        while (pos + 8 <= n) {
            uint32_t clen = le32(g->file + pos), ctype = le32(g->file + pos + 4);

            if (pos + 8 + clen > n) {
                break;
            }
            if (ctype == 0x4E4F534A) {
                json = (const char*)g->file + pos + 8;
                json_n = clen;
            } else if (ctype == 0x004E4942) {
                g->glb_bin = g->file + pos + 8;
                g->glb_bin_n = clen;
            }
            pos += 8 + ((clen + 3) & ~3u);
        }
        if (json == NULL) {
            snprintf(err, (size_t)err_size, "GLB without a JSON chunk");
            return 0;
        }
    }
    g->j = mj_parse(json, json_n, err, err_size);
    if (g->j == NULL) {
        return 0;
    }
    bufs = mj_get(g->j, "buffers");
    g->n_buf = mj_len(bufs);
    g->buf = (uint8_t**)calloc((size_t)g->n_buf + 1, sizeof(uint8_t*));
    g->buf_n = (size_t*)calloc((size_t)g->n_buf + 1, sizeof(size_t));
    for (i = 0; i < g->n_buf; i++) {
        const char* uri = mj_str(mj_get(mj_at(bufs, i), "uri"), NULL);

        if (uri == NULL) {
            g->buf[i] = g->glb_bin;
            g->buf_n[i] = g->glb_bin_n;
        } else {
            g->buf[i] = load_uri(g, uri, &g->buf_n[i]);
        }
        if (g->buf[i] == NULL) {
            snprintf(err, (size_t)err_size, "buffer %d (%s) cannot be read", i, uri != NULL ? uri : "GLB chunk");
            return 0;
        }
    }
    /* node world matrices of the default scene's pose */
    nodes = mj_get(g->j, "nodes");
    g->n_nodes = mj_len(nodes);
    g->world = (float*)malloc(((size_t)g->n_nodes + 1) * 16 * sizeof(float));
    g->parent = (int*)malloc(((size_t)g->n_nodes + 1) * sizeof(int));
    for (i = 0; i < g->n_nodes; i++) {
        g->parent[i] = -1;
    }
    for (i = 0; i < g->n_nodes; i++) {
        const MjVal* ch = mj_get(mj_at(nodes, i), "children");
        int c;

        for (c = 0; c < mj_len(ch); c++) {
            int k = mj_int(mj_at(ch, c), -1);

            if (k >= 0 && k < g->n_nodes) {
                g->parent[k] = i;
            }
        }
    }
    for (i = 0; i < g->n_nodes; i++) {
        float m[16], l[16];
        int k = i, depth = 0;

        ident(m);
        while (k >= 0 && depth++ < 1000) {
            node_local(mj_at(nodes, k), l);
            mul44(l, m, m);
            k = g->parent[k];
        }
        memcpy(g->world + (size_t)i * 16, m, sizeof(m));
    }
    {
        const MjVal* req = mj_get(g->j, "extensionsRequired");

        if (mj_len(req) > 0) {
            snprintf(err, (size_t)err_size, "the file requires glTF extension %s (not supported; export without compression/extensions)",
                     mj_str(mj_at(req, 0), "?"));
            return 0;
        }
    }
    return 1;
}

static int comp_bytes(int ct)
{
    return ct == 5120 || ct == 5121 ? 1 : (ct == 5122 || ct == 5123 ? 2 : 4);
}

static int type_n(const char* t)
{
    if (strcmp(t, "SCALAR") == 0) return 1;
    if (strcmp(t, "VEC2") == 0) return 2;
    if (strcmp(t, "VEC3") == 0) return 3;
    if (strcmp(t, "VEC4") == 0) return 4;
    if (strcmp(t, "MAT4") == 0) return 16;
    return 0;
}

/* Reads accessor `ai` as floats (normalised integers scaled to 0..1 / -1..1, others as their value). Returns the element
 * count, *ncomp the components; NULL on error. */
static float* read_acc(const Gltf* g, int ai, int* count, int* ncomp, char* err, int err_size)
{
    const MjVal* acc = mj_at(mj_get(g->j, "accessors"), ai);
    const MjVal* bv;
    int ct, n, nc, norm, stride, i, k;
    size_t off;
    const uint8_t* base;
    float* out;
    int bvi;

    if (acc == NULL) {
        snprintf(err, (size_t)err_size, "accessor %d missing", ai);
        return NULL;
    }
    if (mj_get(acc, "sparse") != NULL) {
        snprintf(err, (size_t)err_size, "sparse accessors are not supported (accessor %d)", ai);
        return NULL;
    }
    ct = mj_int(mj_get(acc, "componentType"), 0);
    n = mj_int(mj_get(acc, "count"), 0);
    nc = type_n(mj_str(mj_get(acc, "type"), ""));
    norm = mj_int(mj_get(acc, "normalized"), 0);
    bvi = mj_int(mj_get(acc, "bufferView"), -1);
    if (nc == 0 || n < 0) {
        snprintf(err, (size_t)err_size, "accessor %d has an unknown type", ai);
        return NULL;
    }
    out = (float*)calloc((size_t)n * (size_t)nc + 1, sizeof(float));
    *count = n;
    *ncomp = nc;
    if (bvi < 0) {
        return out; /* all zeros */
    }
    bv = mj_at(mj_get(g->j, "bufferViews"), bvi);
    {
        int b = mj_int(mj_get(bv, "buffer"), 0);

        if (b < 0 || b >= g->n_buf) {
            snprintf(err, (size_t)err_size, "buffer view %d names a missing buffer", bvi);
            free(out);
            return NULL;
        }
        off = (size_t)mj_num(mj_get(bv, "byteOffset"), 0) + (size_t)mj_num(mj_get(acc, "byteOffset"), 0);
        stride = mj_int(mj_get(bv, "byteStride"), 0);
        if (stride == 0) {
            stride = comp_bytes(ct) * nc;
        }
        if (n > 0 && off + (size_t)(n - 1) * (size_t)stride + (size_t)(comp_bytes(ct) * nc) > g->buf_n[b]) {
            snprintf(err, (size_t)err_size, "accessor %d reads past its buffer", ai);
            free(out);
            return NULL;
        }
        base = g->buf[b] + off;
    }
    for (i = 0; i < n; i++) {
        const uint8_t* e = base + (size_t)i * (size_t)stride;

        for (k = 0; k < nc; k++) {
            const uint8_t* c = e + k * comp_bytes(ct);
            float v;

            switch (ct) {
            case 5120: v = (float)(int8_t)c[0]; if (norm) v = v / 127.0f < -1 ? -1 : v / 127.0f; break;
            case 5121: v = (float)c[0]; if (norm) v /= 255.0f; break;
            case 5122: v = (float)(int16_t)(c[0] | c[1] << 8); if (norm) v = v / 32767.0f < -1 ? -1 : v / 32767.0f; break;
            case 5123: v = (float)(uint16_t)(c[0] | c[1] << 8); if (norm) v /= 65535.0f; break;
            case 5125: v = (float)le32(c); break;
            default: memcpy(&v, c, 4); break;
            }
            out[(size_t)i * (size_t)nc + (size_t)k] = v;
        }
    }
    return out;
}

/* donor joint number from a node name "joint_N", -1 otherwise */
static int joint_of_name(const char* name)
{
    int v;
    char tail;

    if (name == NULL || sscanf(name, "joint_%d%c", &v, &tail) != 1) {
        return -1;
    }
    return v;
}

/* ---- output model ------------------------------------------------------------------------------------------------------- */

typedef struct Env {
    int n;
    int node[4];
    int w[4]; /* in 1/WEIGHT_STEPS */
    AwRef desc; /* the EnvelopeDesc array block, once written */
} Env;

typedef struct Corner {
    int env;
    float q[3], n[3], uv0[2], uv1[2];
    uint8_t c[4];
} Corner;

typedef struct OutMat {
    int donor;         /* donor material index the look comes from */
    int new_mobj_b;    /* the MObj block to use (donor's or a clone) */
    int cull_back;
    AwRef tmpl_pobj;   /* a donor PObj that used this material: its vertex attribute list is the template */
    uint32_t joint_flags; /* draw flags of the joint that held it */
    Corner* c;
    int n_c, cap_c;
    char name[64];
} OutMat;

typedef struct Pool {
    uint8_t* d;
    int n, cap, rec; /* records of `rec` bytes */
    uint32_t* hash;
    int hcap;
} Pool;

static uint32_t fnv(const uint8_t* p, int n)
{
    uint32_t h = 2166136261u;
    int i;

    for (i = 0; i < n; i++) {
        h = (h ^ p[i]) * 16777619u;
    }
    return h;
}

static void pool_init(Pool* p, int rec)
{
    memset(p, 0, sizeof(*p));
    p->rec = rec;
    p->hcap = 1024;
    p->hash = (uint32_t*)calloc((size_t)p->hcap, sizeof(uint32_t));
}

static void pool_free(Pool* p)
{
    free(p->d);
    free(p->hash);
}

static int pool_add(Pool* p, const uint8_t* rec)
{
    uint32_t h;

    if ((p->n + 1) * 2 >= p->hcap) {
        int i;

        p->hcap *= 2;
        free(p->hash);
        p->hash = (uint32_t*)calloc((size_t)p->hcap, sizeof(uint32_t));
        for (i = 0; i < p->n; i++) {
            h = fnv(p->d + (size_t)i * (size_t)p->rec, p->rec) & (uint32_t)(p->hcap - 1);
            while (p->hash[h] != 0) {
                h = (h + 1) & (uint32_t)(p->hcap - 1);
            }
            p->hash[h] = (uint32_t)i + 1;
        }
    }
    h = fnv(rec, p->rec) & (uint32_t)(p->hcap - 1);
    while (p->hash[h] != 0) {
        uint32_t c = p->hash[h] - 1;

        if (memcmp(p->d + (size_t)c * (size_t)p->rec, rec, (size_t)p->rec) == 0) {
            return (int)c;
        }
        h = (h + 1) & (uint32_t)(p->hcap - 1);
    }
    if (p->n == p->cap) {
        p->cap = p->cap * 2 + 256;
        p->d = (uint8_t*)realloc(p->d, (size_t)p->cap * (size_t)p->rec);
    }
    memcpy(p->d + (size_t)p->n * (size_t)p->rec, rec, (size_t)p->rec);
    p->hash[h] = (uint32_t)p->n + 1;
    return p->n++;
}

typedef struct Imp {
    MvModel* donor;
    HaArc* a;
    AwModel w;
    Gltf g;
    MvImportReport* rep;
    const MvImportOptions* opt;
    Env* env;
    int n_env, cap_env;
    OutMat* om;
    int n_om, cap_om;
    int* gmat_om;      /* glTF material -> OutMat */
    int owner;         /* node that gets the DObjs */
    int rigid;         /* the donor has no skeleton root: every triangle hangs off one joint as a rigid PObj */
    int owner_set;
    float (*bind)[16]; /* per donor node: the HSD bind world (inverse of the file's inverse bind matrix, else the rest world) */
    int* img_block;    /* glTF image -> ImageDesc block made for it (-1) */
    Pool pool[5];      /* the vertex arrays being filled (positions, normals, uv0, uv1, colours) */
    int group_blk[5];
    int group_open;
    struct {
        MvImage im;
        int block;
    } cache[64];       /* images encoded so far, by pixels */
    int n_cache;
    char* err;
    int err_size;
} Imp;

static int find_env(Imp* m, const int* node, const int* w, int n)
{
    int i, k;

    for (i = 0; i < m->n_env; i++) {
        const Env* e = &m->env[i];

        if (e->n != n) {
            continue;
        }
        for (k = 0; k < n && e->node[k] == node[k] && e->w[k] == w[k]; k++) {
        }
        if (k == n) {
            return i;
        }
    }
    if (m->n_env == m->cap_env) {
        m->cap_env = m->cap_env * 2 + 64;
        m->env = (Env*)realloc(m->env, (size_t)m->cap_env * sizeof(Env));
    }
    m->env[m->n_env].n = n;
    for (k = 0; k < n; k++) {
        m->env[m->n_env].node[k] = node[k];
        m->env[m->n_env].w[k] = w[k];
    }
    m->env[m->n_env].desc.b = -1;
    return m->n_env++;
}

/* quantises up to four influences to multiples of 1/WEIGHT_STEPS (largest remainder), sorted heaviest first */
static int quantise(Imp* m, const int* node_in, const float* w_in, int n_in, int* node, int* w)
{
    float tot = 0, rem[4], lost = 0;
    int i, j, n = 0, sum = 0;
    int nd[4];
    float wt[4];

    for (i = 0; i < n_in; i++) { /* merge repeats, drop zeros */
        if (w_in[i] <= 0) {
            continue;
        }
        for (j = 0; j < n; j++) {
            if (nd[j] == node_in[i]) {
                break;
            }
        }
        if (j == n) {
            nd[n] = node_in[i];
            wt[n] = 0;
            n++;
        }
        wt[j] += w_in[i];
    }
    for (i = 0; i < n; i++) {
        tot += wt[i];
    }
    if (n == 0 || tot <= 0) {
        return 0;
    }
    for (i = 0; i < n; i++) { /* sort heaviest first */
        for (j = i + 1; j < n; j++) {
            if (wt[j] > wt[i]) {
                float t = wt[i];
                int tn = nd[i];

                wt[i] = wt[j];
                wt[j] = t;
                nd[i] = nd[j];
                nd[j] = tn;
            }
        }
    }
    for (i = 0; i < n; i++) {
        float x = wt[i] / tot * WEIGHT_STEPS;

        w[i] = (int)x;
        rem[i] = x - (float)w[i];
        sum += w[i];
    }
    while (sum < WEIGHT_STEPS) {
        int best = 0;

        for (i = 1; i < n; i++) {
            if (rem[i] > rem[best]) {
                best = i;
            }
        }
        w[best]++;
        rem[best] = -1;
        sum++;
    }
    j = 0;
    for (i = 0; i < n; i++) {
        float d = fabsf((float)w[i] / WEIGHT_STEPS - wt[i] / tot);

        if (d > lost) {
            lost = d;
        }
        if (w[i] > 0) {
            node[j] = nd[i];
            w[j] = w[i];
            j++;
        }
    }
    if (lost > m->rep->max_weight_drop) {
        m->rep->max_weight_drop = lost;
    }
    return j;
}

static OutMat* add_om(Imp* m)
{
    OutMat* o;

    if (m->n_om == m->cap_om) {
        m->cap_om = m->cap_om * 2 + 8;
        m->om = (OutMat*)realloc(m->om, (size_t)m->cap_om * sizeof(OutMat));
    }
    o = &m->om[m->n_om++];
    memset(o, 0, sizeof(*o));
    o->tmpl_pobj.b = -1;
    return o;
}

static void push_corner(OutMat* o, const Corner* c)
{
    if (o->n_c == o->cap_c) {
        o->cap_c = o->cap_c * 2 + 256;
        o->c = (Corner*)realloc(o->c, (size_t)o->cap_c * sizeof(Corner));
    }
    o->c[o->n_c++] = *c;
}

static int fail(Imp* m, const char* fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(m->err, (size_t)m->err_size, fmt, ap);
    va_end(ap);
    return 0;
}

/* the first PObj of the donor that used material `mi`, and the flags of its joint */
static void find_template(Imp* m, int mi, AwRef* pobj, uint32_t* jflags)
{
    HaArc* a = m->a;
    const AwMat* mt = &m->w.mats[mi];
    int ni;

    pobj->b = -1;
    *jflags = 0;
    for (ni = 0; ni < m->w.n_nodes; ni++) {
        const AwNode* n = &m->w.nodes[ni];
        AwRef d;

        if (n->dup || n->instance || (n->flags & (J_PTCL | J_SPLINE))) {
            continue;
        }
        for (d = aw_ptr(a, aw_add(n->joint, JD_DOBJ)); !aw_null(d); d = aw_ptr(a, aw_add(d, DD_NEXT))) {
            AwRef mo = aw_ptr(a, aw_add(d, DD_MOBJ));
            AwRef po;

            if (mo.b != mt->mobj.b || mo.o != mt->mobj.o) {
                continue;
            }
            for (po = aw_ptr(a, aw_add(d, DD_POBJ)); !aw_null(po); po = aw_ptr(a, aw_add(po, PD_NEXT))) {
                int same_cull = ((ha_u16(a, po.b, po.o + PD_FLAGS) & POBJ_CULLBACK_F) != 0) == mt->cull_back;

                if (same_cull || aw_null(*pobj)) { /* prefer a PObj with the material's culling */
                    *pobj = po;
                    *jflags = n->flags;
                    if (same_cull) {
                        return;
                    }
                }
            }
        }
    }
}

/* the donor texture behind material `mi` decoded (for "has the image changed?") */
static int donor_tex_equal(Imp* m, int mi, const MvImage* im)
{
    const MvScene* sc = m->donor->sc;
    MvImage d;
    int t, same;

    if (mi < 0 || mi >= sc->n_mats) {
        return 0;
    }
    t = sc->mats[mi].tex;
    if (t < 0) {
        return im == NULL;
    }
    if (im == NULL) {
        return 0;
    }
    memset(&d, 0, sizeof(d));
    if (!mv_scene_texture(sc, t, &d)) {
        return 0;
    }
    same = d.w == im->w && d.h == im->h && memcmp(d.rgba, im->rgba, (size_t)d.w * (size_t)d.h * 4) == 0;
    mv_image_free(&d);
    return same;
}

static int load_image(Imp* m, int img, MvImage* out)
{
    const MjVal* im = mj_at(mj_get(m->g.j, "images"), img);
    const char* uri = mj_str(mj_get(im, "uri"), NULL);
    char err[300];
    uint8_t* d = NULL;
    size_t n = 0;
    int ok;

    if (im == NULL) {
        return fail(m, "image %d missing", img);
    }
    if (uri != NULL) {
        d = load_uri(&m->g, uri, &n);
        if (d == NULL) {
            return fail(m, "texture image %s cannot be read", uri);
        }
    } else {
        int bvi = mj_int(mj_get(im, "bufferView"), -1);
        const MjVal* bv = mj_at(mj_get(m->g.j, "bufferViews"), bvi);
        int b = mj_int(mj_get(bv, "buffer"), -1);
        size_t off = (size_t)mj_num(mj_get(bv, "byteOffset"), 0), len = (size_t)mj_num(mj_get(bv, "byteLength"), 0);

        if (bv == NULL || b < 0 || b >= m->g.n_buf || off + len > m->g.buf_n[b]) {
            return fail(m, "image %d has no data", img);
        }
        d = (uint8_t*)malloc(len + 1);
        memcpy(d, m->g.buf[b] + off, len);
        n = len;
    }
    ok = mv_png_read_mem(d, n, out, err, sizeof(err));
    free(d);
    if (!ok) {
        return fail(m, "image %d (%s): %s", img, uri != NULL ? uri : "embedded", err);
    }
    return 1;
}

static int is_pow2(int v)
{
    return v > 0 && (v & (v - 1)) == 0;
}

/* builds ImageDesc + texels for glTF image `img` in the style of the donor's ImageDesc `tmpl` (format family, mip levels) */
static int make_image(Imp* m, int img, AwRef tmpl, AwRef tobj, const MvImage* im)
{
    HaArc* a = m->a;
    int fmt, levels = 1, alpha = mv_image_alpha_kind(im), dfmt = (int)aw_u32(a, aw_add(tmpl, ID_FMT));
    int maxl = 1, b_img, b_data;
    size_t n;
    uint8_t* tex;
    int clamp_s = aw_u32(a, aw_add(tobj, 0x34)) == 0, clamp_t = aw_u32(a, aw_add(tobj, 0x38)) == 0; /* GX_CLAMP */

    if (m->img_block[img] >= 0) {
        return m->img_block[img];
    }
    {
        /* the same pixels under another image index (exports repeat an image the archive shares between descriptors) */
        int k;

        for (k = 0; k < m->n_cache; k++) {
            const MvImage* c = &m->cache[k].im;

            if (c->w == im->w && c->h == im->h && memcmp(c->rgba, im->rgba, (size_t)im->w * (size_t)im->h * 4) == 0) {
                m->img_block[img] = m->cache[k].block;
                return m->cache[k].block;
            }
        }
    }
    /* GX samples any size up to 1024 with clamping; repeat and mirror (and mipmaps) need powers of two */
    if (im->w > 1024 || im->h > 1024 || (!is_pow2(im->w) && !clamp_s) || (!is_pow2(im->h) && !clamp_t)) {
        return fail(m, "texture image %d is %dx%d: the material repeats it, so the GameCube needs power-of-two sizes up to 1024 (resize it)", img, im->w,
                    im->h), -1;
    }
    if (m->opt != NULL && m->opt->tex_format >= 0) {
        fmt = m->opt->tex_format;
    } else if (dfmt == MV_TF_RGBA8 || dfmt == MV_TF_RGB5A3) {
        fmt = dfmt;
    } else {
        fmt = alpha == 2 ? MV_TF_RGB5A3 : MV_TF_CMPR;
    }
    if (fmt == MV_TF_CMPR && alpha == 2) {
        fmt = MV_TF_RGB5A3;
        logf_(m->rep, "image %d has partial alpha: RGB5A3 instead of CMPR", img);
    }
    if (aw_u32(a, aw_add(tmpl, ID_MIPMAP)) != 0) {
        levels = (int)ha_f32(a, tmpl.b, tmpl.o + ID_MAXLOD) + 1;
    }
    {
        int s = im->w < im->h ? im->w : im->h;

        while ((1 << maxl) <= s) {
            maxl++;
        }
    }
    if (levels > maxl) {
        levels = maxl;
    }
    if (!is_pow2(im->w) || !is_pow2(im->h)) {
        levels = 1;
    }
    if (levels < 1) {
        levels = 1;
    }
    tex = mv_gx_encode(im, fmt, levels, &n);
    b_data = ha_new_block(a, tex, (uint32_t)n, 32);
    free(tex);
    b_img = ha_clone_block(a, tmpl.b); /* width, height, format, mipmap, LOD range */
    if (tmpl.o != 0) {
        return fail(m, "image descriptor not at a block start"), -1;
    }
    ha_set_ptr(a, b_img, ID_IMAGE, b_data, 0);
    ha_put_u16(a, b_img, ID_W, (uint16_t)im->w);
    ha_put_u16(a, b_img, ID_H, (uint16_t)im->h);
    ha_put_u32(a, b_img, ID_FMT, (uint32_t)fmt);
    ha_put_u32(a, b_img, ID_MIPMAP, levels > 1 ? 1u : 0u);
    ha_put_f32(a, b_img, ID_MAXLOD, (float)(levels - 1));
    if (levels == 1) {
        ha_put_f32(a, b_img, ID_MINLOD, 0.0f);
    }
    m->img_block[img] = b_img;
    if (m->n_cache < 64) {
        MvImage* c = &m->cache[m->n_cache].im;

        *c = *im;
        c->rgba = (uint8_t*)malloc((size_t)im->w * (size_t)im->h * 4);
        memcpy(c->rgba, im->rgba, (size_t)im->w * (size_t)im->h * 4);
        m->cache[m->n_cache++].block = b_img;
    }
    m->rep->textures_new++;
    logf_(m->rep, "image %d: %dx%d encoded as %s, %d level(s), %u bytes", img, im->w, im->h, fmt == MV_TF_CMPR ? "CMPR" : (fmt == MV_TF_RGB5A3 ? "RGB5A3" : "RGBA8"),
          levels, (unsigned)n);
    return b_img;
}

/* The material of an OutMat: the donor's MObj when nothing changed, else a clone with the new colour or image. */
static int resolve_material(Imp* m, OutMat* o, int gmat)
{
    HaArc* a = m->a;
    const MjVal* mat = mj_at(mj_get(m->g.j, "materials"), gmat);
    const MjVal* pbr = mj_get(mat, "pbrMetallicRoughness");
    const MjVal* bcf = mj_get(pbr, "baseColorFactor");
    const MjVal* bct = mj_get(pbr, "baseColorTexture");
    const MvMaterial* dm = &m->donor->sc->mats[o->donor];
    float col[4] = { 1, 1, 1, 1 };
    int img = -1, i, tex_changed = 0, col_changed = 0;
    MvImage im;
    AwRef mobj = m->w.mats[o->donor].mobj;

    memset(&im, 0, sizeof(im));
    for (i = 0; i < 4 && i < mj_len(bcf); i++) {
        col[i] = (float)mj_num(mj_at(bcf, i), 1);
    }
    if (bct != NULL) {
        int ti = mj_int(mj_get(bct, "index"), -1);

        img = mj_int(mj_get(mj_at(mj_get(m->g.j, "textures"), ti), "source"), -1);
        if (img < 0) {
            return fail(m, "material %d: texture %d has no PNG source", gmat, ti);
        }
        if (mj_int(mj_get(bct, "texCoord"), 0) != 0) {
            logf_(m->rep, "material %d: base colour texture uses TEXCOORD_%d; the game reads the first UV set", gmat, mj_int(mj_get(bct, "texCoord"), 0));
        }
        if (!load_image(m, img, &im)) {
            return 0;
        }
    }
    if (mat != NULL) {
        for (i = 0; i < 3; i++) {
            if (fabsf(col[i] - dm->base[i]) > 1.0f / 255.0f) {
                col_changed = 1;
            }
        }
        if (dm->blend && fabsf(col[3] - dm->base[3]) > 1.0f / 255.0f) {
            col_changed = 1;
        }
    }
    if (img >= 0 && !donor_tex_equal(m, o->donor, &im)) {
        tex_changed = 1;
    }
    if (img < 0 && dm->tex >= 0) {
        logf_(m->rep, "material %d (%s) has no texture: the donor material's textures are kept", gmat, o->name);
    }
    if (!tex_changed && !col_changed) {
        o->new_mobj_b = mobj.b;
        m->rep->materials_reused++;
        if (img >= 0) {
            m->rep->textures_reused++;
        }
        mv_image_free(&im);
        return mobj.o == 0 ? 1 : fail(m, "material descriptor not at a block start");
    }
    /* clone the MObj (and what changes under it) */
    {
        int b_mobj = ha_clone_block(a, mobj.b);

        if (col_changed) {
            AwRef matr = aw_ptr(a, aw_add(mobj, MD_MAT));

            if (!aw_null(matr) && matr.o == 0) {
                int b_mat = ha_clone_block(a, matr.b);
                uint8_t* d = a->b[b_mat].data;

                d[MAT_DIFFUSE] = (uint8_t)(col[0] * 255.0f + 0.5f);
                d[MAT_DIFFUSE + 1] = (uint8_t)(col[1] * 255.0f + 0.5f);
                d[MAT_DIFFUSE + 2] = (uint8_t)(col[2] * 255.0f + 0.5f);
                if (dm->blend) {
                    ha_put_f32(a, b_mat, MAT_ALPHA, col[3]);
                }
                ha_set_ptr(a, b_mobj, MD_MAT, b_mat, 0);
            } else {
                logf_(m->rep, "material %d: the donor material has no colour block; colour change ignored", gmat);
            }
        }
        if (tex_changed) {
            /* clone the TObj chain; the layer the exporter took as base colour gets the new image */
            AwRef t = aw_ptr(a, aw_add(mobj, MD_TEXDESC));
            int prev = -1, done = 0;
            uint32_t prev_at = MD_TEXDESC;

            prev = b_mobj;
            for (; !aw_null(t); t = aw_ptr(a, aw_add(t, TD_NEXT))) {
                int b_t = ha_clone_block(a, t.b);
                uint32_t blend = aw_u32(a, aw_add(t, TD_BLEND));
                AwRef idesc = aw_ptr(a, aw_add(t, TD_IMAGE));

                ha_set_ptr(a, prev, prev_at, b_t, 0);
                if (!done && (blend & 0xF) == 0 && (blend & (0xFu << 16)) != 0 && !aw_null(idesc)) {
                    int b_img = make_image(m, img, idesc, t, &im);

                    if (b_img < 0) {
                        mv_image_free(&im);
                        return 0;
                    }
                    ha_set_ptr(a, b_t, TD_IMAGE, b_img, 0);
                    ha_set_ptr(a, b_t, TD_TLUT, -1, 0);
                    done = 1;
                }
                prev = b_t;
                prev_at = TD_NEXT;
            }
            if (!done) {
                logf_(m->rep, "material %d: the donor material has no UV colour layer; the new image is not used", gmat);
            }
        }
        o->new_mobj_b = b_mobj;
        m->rep->materials_new++;
    }
    mv_image_free(&im);
    return 1;
}

/* ---- geometry ----------------------------------------------------------------------------------------------------------- */

typedef struct Attrs {
    float *pos, *nrm, *uv0, *uv1, *col, *jnt, *wgt;
    int n, ncol, njw;
} Attrs;

static void free_attrs(Attrs* t)
{
    free(t->pos);
    free(t->nrm);
    free(t->uv0);
    free(t->uv1);
    free(t->col);
    free(t->jnt);
    free(t->wgt);
}

static int read_attr(Imp* m, const MjVal* attrs, const char* name, float** out, int want, int* nc_out, int nv)
{
    int ai = mj_int(mj_get(attrs, name), -1), n = 0, nc = 0;

    *out = NULL;
    if (ai < 0) {
        return 1;
    }
    *out = read_acc(&m->g, ai, &n, &nc, m->err, m->err_size);
    if (*out == NULL) {
        return 0;
    }
    if (n != nv || (want > 0 && nc != want)) {
        return fail(m, "attribute %s has %d x %d values (expected %d x %d)", name, n, nc, nv, want);
    }
    if (nc_out != NULL) {
        *nc_out = nc;
    }
    return 1;
}

/* one glTF mesh node: every triangle becomes three corners of its OutMat */
static int import_node(Imp* m, int gi)
{
    const MjVal* nd = mj_at(mj_get(m->g.j, "nodes"), gi);
    const MjVal* mesh = mj_at(mj_get(m->g.j, "meshes"), mj_int(mj_get(nd, "mesh"), -1));
    const MjVal* prims = mj_get(mesh, "primitives");
    int skin_i = mj_int(mj_get(nd, "skin"), -1);
    const MvScene* sc = m->donor->sc;
    int* skin_node = NULL;
    int n_skin = 0, anc = -1, anc_node = -1, p;
    float rigid[16];

    if (skin_i >= 0) {
        const MjVal* skin = mj_at(mj_get(m->g.j, "skins"), skin_i);
        const MjVal* js = mj_get(skin, "joints");
        int k;

        n_skin = mj_len(js);
        skin_node = (int*)malloc(((size_t)n_skin + 1) * sizeof(int));
        for (k = 0; k < n_skin; k++) {
            int gn = mj_int(mj_at(js, k), -1);
            const char* nm = mj_str(mj_get(mj_at(mj_get(m->g.j, "nodes"), gn), "name"), "");

            skin_node[k] = joint_of_name(nm);
            if (skin_node[k] >= m->w.n_nodes) {
                skin_node[k] = -2;
            }
            if (skin_node[k] < 0) {
                skin_node[k] = skin_node[k] == -1 ? -1 : -2;
            }
        }
    } else {
        /* a rigid mesh: it follows the nearest joint above it (or itself) */
        int k = gi;
        float inv[16];

        while (k >= 0) {
            int jn = joint_of_name(mj_str(mj_get(mj_at(mj_get(m->g.j, "nodes"), k), "name"), ""));

            if (jn >= 0 && jn < m->w.n_nodes) {
                anc = k;
                anc_node = jn;
                break;
            }
            k = m->g.parent[k];
        }
        if (anc_node < 0) {
            anc_node = m->owner;
            logf_(m->rep, "mesh node %d (%s) is under no joint_N node: it follows joint_%d", gi, mj_str(mj_get(nd, "name"), "?"), anc_node);
            /* world position -> the joint's rest space */
            inv44(sc->nodes[anc_node].world, inv);
            mul44(inv, m->g.world + (size_t)gi * 16, rigid);
        } else {
            /* the mesh relative to its joint in the file (L = inverse(W_joint) * W_mesh), then the file's joint frame mapped onto the
             * donor's through the bind pose both describe: local = inverse(B_donor) * B_file * L, B_file = inverse(the file's inverse bind
             * matrix of that joint) when a skin lists it, else the donor's frame is assumed (B_file = B_donor) */
            float ibm_g[16], bf[16], cm[16], ib[16];
            int have = 0, s;
            const MjVal* skins = mj_get(m->g.j, "skins");

            inv44(m->g.world + (size_t)anc * 16, inv);
            mul44(inv, m->g.world + (size_t)gi * 16, rigid);
            for (s = 0; s < mj_len(skins) && !have; s++) {
                const MjVal* js = mj_get(mj_at(skins, s), "joints");
                int q;

                for (q = 0; q < mj_len(js); q++) {
                    if (mj_int(mj_at(js, q), -1) == anc) {
                        int ai = mj_int(mj_get(mj_at(skins, s), "inverseBindMatrices"), -1), cnt = 0, nc = 0;
                        float* ibms = ai >= 0 ? read_acc(&m->g, ai, &cnt, &nc, m->err, m->err_size) : NULL;

                        if (ibms != NULL && nc == 16 && q < cnt) {
                            memcpy(ibm_g, ibms + (size_t)q * 16, sizeof(ibm_g));
                            have = 1;
                        }
                        free(ibms);
                        break;
                    }
                }
            }
            if (have) {
                inv44(ibm_g, bf);
                inv44(m->bind[anc_node], ib);
                mul44(ib, bf, cm);
                mul44(cm, rigid, rigid);
            }
        }
        if (m->w.nodes[anc_node].flags & J_BILLBOARDS) {
            logf_(m->rep, "mesh on joint_%d: that joint is a billboard in the donor; the imported mesh does not turn to the camera", anc_node);
        }
    }

    for (p = 0; p < mj_len(prims); p++) {
        const MjVal* pr = mj_at(prims, p);
        const MjVal* at = mj_get(pr, "attributes");
        int mode = mj_int(mj_get(pr, "mode"), 4), nv = 0, nc = 0, ncol = 0, njw = 0, i, k;
        int gm = mj_int(mj_get(pr, "material"), -1);
        Attrs t;
        float* idxf = NULL;
        uint32_t* idx;
        int ni = 0;
        OutMat* o;
        int* vtx_env;

        memset(&t, 0, sizeof(t));
        if (mode != 4 && mode != 5 && mode != 6) {
            free(skin_node);
            return fail(m, "mesh node %d primitive %d: mode %d (points or lines) cannot be imported", gi, p, mode);
        }
        {
            int ai = mj_int(mj_get(at, "POSITION"), -1);

            if (ai < 0) {
                free(skin_node);
                return fail(m, "mesh node %d primitive %d has no POSITION", gi, p);
            }
            t.pos = read_acc(&m->g, ai, &nv, &nc, m->err, m->err_size);
            if (t.pos == NULL || nc != 3) {
                free(skin_node);
                free_attrs(&t);
                return t.pos == NULL ? 0 : fail(m, "POSITION is not VEC3");
            }
        }
        if (mj_get(pr, "targets") != NULL) {
            logf_(m->rep, "mesh node %d primitive %d: morph targets ignored", gi, p);
        }
        if (!read_attr(m, at, "NORMAL", &t.nrm, 3, NULL, nv) || !read_attr(m, at, "TEXCOORD_0", &t.uv0, 2, NULL, nv) ||
            !read_attr(m, at, "TEXCOORD_1", &t.uv1, 2, NULL, nv) || !read_attr(m, at, "COLOR_0", &t.col, 0, &ncol, nv) ||
            !read_attr(m, at, "JOINTS_0", &t.jnt, 4, &njw, nv) || !read_attr(m, at, "WEIGHTS_0", &t.wgt, 4, NULL, nv)) {
            free(skin_node);
            free_attrs(&t);
            return 0;
        }
        if (mj_get(at, "JOINTS_1") != NULL) {
            free(skin_node);
            free_attrs(&t);
            return fail(m, "mesh node %d primitive %d has more than four weights per vertex (JOINTS_1): limit them to 4 in Blender (Limit Total)", gi, p);
        }
        if (skin_i >= 0 && (t.jnt == NULL || t.wgt == NULL)) {
            free(skin_node);
            free_attrs(&t);
            return fail(m, "mesh node %d is skinned but primitive %d has no JOINTS_0/WEIGHTS_0", gi, p);
        }
        /* indices */
        {
            int ii = mj_int(mj_get(pr, "indices"), -1);

            if (ii >= 0) {
                int nci;

                idxf = read_acc(&m->g, ii, &ni, &nci, m->err, m->err_size);
                if (idxf == NULL) {
                    free(skin_node);
                    free_attrs(&t);
                    return 0;
                }
            } else {
                ni = nv;
            }
        }
        idx = (uint32_t*)malloc(((size_t)ni * 3 + 3) * sizeof(uint32_t));
        {
            int nt = 0;
            uint32_t* src = (uint32_t*)malloc(((size_t)ni + 1) * sizeof(uint32_t));

            for (i = 0; i < ni; i++) {
                src[i] = idxf != NULL ? (uint32_t)idxf[i] : (uint32_t)i;
                if (src[i] >= (uint32_t)nv) {
                    free(src);
                    free(idx);
                    free(idxf);
                    free(skin_node);
                    free_attrs(&t);
                    return fail(m, "mesh node %d primitive %d: index %u past %d vertices", gi, p, src[i], nv);
                }
            }
            if (mode == 4) {
                for (i = 0; i + 2 < ni; i += 3) {
                    idx[nt * 3] = src[i];
                    idx[nt * 3 + 1] = src[i + 1];
                    idx[nt * 3 + 2] = src[i + 2];
                    nt++;
                }
            } else if (mode == 5) {
                for (i = 0; i + 2 < ni; i++) {
                    idx[nt * 3] = src[i + (i & 1)];
                    idx[nt * 3 + 1] = src[i + 1 - (i & 1)];
                    idx[nt * 3 + 2] = src[i + 2];
                    nt++;
                }
            } else {
                for (i = 1; i + 1 < ni; i++) {
                    idx[nt * 3] = src[0];
                    idx[nt * 3 + 1] = src[i];
                    idx[nt * 3 + 2] = src[i + 1];
                    nt++;
                }
            }
            free(src);
            ni = nt * 3;
        }
        free(idxf);
        /* the OutMat of the primitive's material */
        if (gm < 0) {
            free(idx);
            free(skin_node);
            free_attrs(&t);
            return fail(m, "mesh node %d primitive %d has no material (give it one, e.g. a mat_N of the export)", gi, p);
        }
        o = &m->om[m->gmat_om[gm]];
        /* per vertex: envelope and stored position */
        vtx_env = (int*)malloc(((size_t)nv + 1) * sizeof(int));
        for (i = 0; i < nv; i++) {
            int nodes4[4], w4[4], n_in = 0, nq;
            float wi[4];

            if (skin_i >= 0) {
                for (k = 0; k < 4; k++) {
                    int ji = (int)t.jnt[(size_t)i * 4 + (size_t)k];

                    if (t.wgt[(size_t)i * 4 + (size_t)k] <= 0) {
                        continue;
                    }
                    if (ji < 0 || ji >= n_skin) {
                        free(vtx_env);
                        free(idx);
                        free(skin_node);
                        free_attrs(&t);
                        return fail(m, "mesh node %d: a vertex names joint %d of a skin with %d joints", gi, ji, n_skin);
                    }
                    if (skin_node[ji] < 0) {
                        const MjVal* js = mj_get(mj_at(mj_get(m->g.j, "skins"), skin_i), "joints");
                        int gn = mj_int(mj_at(js, ji), -1);

                        free(vtx_env);
                        free(idx);
                        free(skin_node);
                        free_attrs(&t);
                        return fail(m, "bone '%s' is not a joint of the donor (names must stay joint_N as exported)",
                                    mj_str(mj_get(mj_at(mj_get(m->g.j, "nodes"), gn), "name"), "?"));
                    }
                    nodes4[n_in] = skin_node[ji];
                    wi[n_in] = t.wgt[(size_t)i * 4 + (size_t)k];
                    n_in++;
                }
            } else {
                nodes4[0] = anc_node;
                wi[0] = 1.0f;
                n_in = 1;
            }
            {
                int qn[4];

                nq = quantise(m, nodes4, wi, n_in, qn, w4);
                if (nq == 0) {
                    qn[0] = skin_i >= 0 ? m->owner : anc_node;
                    w4[0] = WEIGHT_STEPS;
                    nq = 1;
                }
                for (k = 0; k < nq; k++) {
                    const AwNode* an = &m->w.nodes[qn[k]];

                    if (an->dup) {
                        free(vtx_env);
                        free(idx);
                        free(skin_node);
                        free_attrs(&t);
                        return fail(m, "joint_%d is a copy shown by an instance joint: weight the original joint instead", qn[k]);
                    }
                    if (an->set != m->owner_set) {
                        free(vtx_env);
                        free(idx);
                        free(skin_node);
                        free_attrs(&t);
                        return fail(m, "joint_%d belongs to model set %d; only set %d (the skinned one) can be imported", qn[k], an->set, m->owner_set);
                    }
                    if (an->flags & (J_PTCL | J_SPLINE)) {
                        free(vtx_env);
                        free(idx);
                        free(skin_node);
                        free_attrs(&t);
                        return fail(m, "joint_%d is a particle or spline joint", qn[k]);
                    }
                    if (nq > 1 && !sc->nodes[qn[k]].has_ibm) {
                        free(vtx_env);
                        free(idx);
                        free(skin_node);
                        free_attrs(&t);
                        return fail(m, "joint_%d has no inverse bind matrix in the donor: vertices can only be bound to it with weight 1", qn[k]);
                    }
                }
                vtx_env[i] = find_env(m, qn, w4, nq);
            }
        }
        /* triangles -> corners */
        for (i = 0; i < ni; i++) {
            uint32_t v = idx[i];
            Corner c;
            const Env* e = &m->env[vtx_env[v]];
            float p3[3] = { t.pos[(size_t)v * 3], t.pos[(size_t)v * 3 + 1], t.pos[(size_t)v * 3 + 2] };
            float n3[3] = { 0, 1, 0 };

            memset(&c, 0, sizeof(c));
            c.env = vtx_env[v];
            if (t.nrm != NULL) {
                memcpy(n3, t.nrm + (size_t)v * 3, sizeof(n3));
            }
            if (skin_i >= 0) {
                /* p is in bind space; one joint at weight 1: the joint's own space */
                if (e->n == 1) {
                    float inv[16];

                    inv44(m->bind[e->node[0]], inv);
                    xform_p(inv, p3, c.q);
                    xform_n(inv, n3, c.n);
                } else {
                    float id[16];

                    ident(id);
                    memcpy(c.q, p3, sizeof(p3));
                    xform_n(id, n3, c.n);
                }
            } else {
                xform_p(rigid, p3, c.q);
                xform_n(rigid, n3, c.n);
            }
            if (t.uv0 != NULL) {
                c.uv0[0] = t.uv0[(size_t)v * 2];
                c.uv0[1] = t.uv0[(size_t)v * 2 + 1];
            }
            if (t.uv1 != NULL) {
                c.uv1[0] = t.uv1[(size_t)v * 2];
                c.uv1[1] = t.uv1[(size_t)v * 2 + 1];
            } else {
                c.uv1[0] = c.uv0[0];
                c.uv1[1] = c.uv0[1];
            }
            c.c[0] = c.c[1] = c.c[2] = c.c[3] = 255;
            if (t.col != NULL) {
                for (k = 0; k < ncol && k < 4; k++) {
                    float x = t.col[(size_t)v * (size_t)ncol + (size_t)k];

                    c.c[k] = (uint8_t)(x <= 0 ? 0 : (x >= 1 ? 255 : x * 255.0f + 0.5f));
                }
            }
            push_corner(o, &c);
        }
        m->rep->prims++;
        m->rep->verts += nv;
        m->rep->tris += ni / 3;
        if (skin_i >= 0) {
            m->rep->skinned_prims++;
        } else {
            m->rep->rigid_prims++;
        }
        free(vtx_env);
        free(idx);
        free_attrs(&t);
    }
    free(skin_node);
    m->rep->meshes++;
    return 1;
}

/* ---- writing DObjs ------------------------------------------------------------------------------------------------------ */

typedef struct VAttr {
    uint32_t attr, type; /* GXAttr, GXAttrType */
} VAttr;

/* the attribute list of the template PObj (GX order), with every array attribute indexed by 16 bits */
static int template_attrs(Imp* m, AwRef tmpl, VAttr* out)
{
    HaArc* a = m->a;
    AwRef vd = aw_ptr(a, aw_add(tmpl, PD_VERTS));
    int n = 0, has_pos = 0;

    for (; !aw_null(vd) && aw_u32(a, vd) != 0xFF && n < 24; vd = aw_add(vd, VD_SIZE)) {
        uint32_t at = aw_u32(a, aw_add(vd, VD_ATTR)), ty = aw_u32(a, aw_add(vd, VD_ATTRTYPE));

        if (at == 25) { /* NBT: the import has normals only */
            at = 10;
        }
        if (at > 20 || ty == 0) {
            continue;
        }
        if (at >= 9) {
            ty = 3; /* GX_INDEX16 */
        } else {
            ty = 1; /* matrix indices: GX_DIRECT */
        }
        out[n].attr = at;
        out[n].type = ty;
        has_pos |= at == 9;
        n++;
    }
    if (!has_pos) {
        out[n].attr = 9;
        out[n].type = 3;
        n++;
    }
    {
        int i, j;

        for (i = 0; i < n; i++) { /* GX order = attribute number order; drop duplicates */
            for (j = i + 1; j < n; j++) {
                if (out[j].attr < out[i].attr) {
                    VAttr t = out[i];

                    out[i] = out[j];
                    out[j] = t;
                }
            }
        }
        for (i = 1, j = 1; i < n; i++) {
            if (out[i].attr != out[j - 1].attr) {
                out[j++] = out[i];
            }
        }
        n = n > 0 ? j : 0;
    }
    if (m->rigid) { /* rigid PObjs: the joint's matrix only, no matrix indices */
        int i, j;

        for (i = 0, j = 0; i < n; i++) {
            if (out[i].attr >= 9) {
                out[j++] = out[i];
            }
        }
        return j;
    }
    if (out[0].attr != 0) { /* envelope PObjs need PNMTXIDX */
        memmove(out + 1, out, (size_t)n * sizeof(VAttr));
        out[0].attr = 0;
        out[0].type = 1;
        n++;
    }
    return n;
}

static int envelope_block(Imp* m, int ei)
{
    Env* e = &m->env[ei];
    HaArc* a = m->a;
    int k, b;

    if (e->desc.b >= 0) {
        return e->desc.b;
    }
    b = ha_new_block(a, NULL, (uint32_t)(e->n + 1) * 8, 4);
    for (k = 0; k < e->n; k++) {
        const AwRef j = m->w.nodes[e->node[k]].joint;

        ha_set_ptr(a, b, (uint32_t)k * 8, j.b, j.o);
        ha_put_f32(a, b, (uint32_t)k * 8 + 4, (float)e->w[k] / WEIGHT_STEPS);
    }
    e->desc.b = b;
    e->desc.o = 0;
    m->rep->envelopes++;
    return b;
}

/* The vertex arrays are shared by every DObj (as the game's models do) until one passes 65535 entries; then a new group starts. */
enum { P_POS, P_NRM, P_UV0, P_UV1, P_COL, N_POOLS };

static void group_end(Imp* m)
{
    int k;

    if (!m->group_open) {
        return;
    }
    for (k = 0; k < N_POOLS; k++) {
        HaBlock* b = &m->a->b[m->group_blk[k]];
        size_t n = (size_t)m->pool[k].n * (size_t)m->pool[k].rec;

        free(b->data);
        b->data = (uint8_t*)malloc(n + 1);
        if (n > 0) {
            memcpy(b->data, m->pool[k].d, n);
        }
        b->size = (uint32_t)n;
        pool_free(&m->pool[k]);
    }
    m->group_open = 0;
}

static void group_begin(Imp* m)
{
    static const int rec[N_POOLS] = { 12, 12, 8, 8, 4 };
    int k;

    group_end(m);
    for (k = 0; k < N_POOLS; k++) {
        pool_init(&m->pool[k], rec[k]);
        m->group_blk[k] = ha_new_block(m->a, NULL, 0, 32);
    }
    m->group_open = 1;
}

static int group_full(const Imp* m)
{
    int k;

    for (k = 0; k < N_POOLS; k++) {
        if (m->pool[k].n > 65000) {
            return 1;
        }
    }
    return 0;
}

/* ---- triangle strips ---------------------------------------------------------------------------------------------------- */

typedef struct EdgeEnt {
    uint32_t u, v;
    int tri;
} EdgeEnt;

typedef struct Strips {
    int* out;  /* vertex ids; strips separated by -1; then a final -2 and the leftover single triangles (3 ids each) */
    int n, cap;
} Strips;

static void st_push(Strips* s, int v)
{
    if (s->n == s->cap) {
        s->cap = s->cap * 2 + 256;
        s->out = (int*)realloc(s->out, (size_t)s->cap * sizeof(int));
    }
    s->out[s->n++] = v;
}

/* the unused triangle that has the directed edge u -> v, or -1; its third vertex in *w */
static int edge_find(const EdgeEnt* tab, int cap, const uint8_t* used, const int* tri, uint32_t u, uint32_t v, int* w)
{
    uint32_t h = ((u * 2654435761u) ^ (v * 40503u)) & (uint32_t)(cap - 1);

    while (tab[h].tri >= 0) {
        if (tab[h].u == u && tab[h].v == v && !used[tab[h].tri]) {
            const int* t = tri + (size_t)tab[h].tri * 3;
            int k;

            for (k = 0; k < 3; k++) {
                if ((uint32_t)t[k] == u) {
                    *w = t[(k + 2) % 3];
                    return tab[h].tri;
                }
            }
        }
        h = (h + 1) & (uint32_t)(cap - 1);
    }
    return -1;
}

/* Greedy strips over triangles given as vertex ids (winding kept: GX strips flip every second triangle). */
static void make_strips(const int* tri, int nt, Strips* s)
{
    int cap = 16, i, k;
    EdgeEnt* tab;
    uint8_t* used = (uint8_t*)calloc((size_t)nt + 1, 1);
    int* singles = (int*)malloc(((size_t)nt * 3 + 3) * sizeof(int));
    int n_single = 0;

    while (cap < nt * 6) {
        cap <<= 1;
    }
    tab = (EdgeEnt*)malloc((size_t)cap * sizeof(EdgeEnt));
    for (i = 0; i < cap; i++) {
        tab[i].tri = -1;
    }
    for (i = 0; i < nt; i++) {
        for (k = 0; k < 3; k++) {
            uint32_t u = (uint32_t)tri[i * 3 + k], v = (uint32_t)tri[i * 3 + (k + 1) % 3];
            uint32_t h = ((u * 2654435761u) ^ (v * 40503u)) & (uint32_t)(cap - 1);

            while (tab[h].tri >= 0) {
                h = (h + 1) & (uint32_t)(cap - 1);
            }
            tab[h].u = u;
            tab[h].v = v;
            tab[h].tri = i;
        }
    }
    for (i = 0; i < nt; i++) {
        int best_rot = 0, best_len = -1, r;

        if (used[i]) {
            continue;
        }
        /* try the three starting rotations, keep the longest (a dry run marks nothing) */
        for (r = 0; r < 3; r++) {
            int a0 = tri[i * 3 + r], b0 = tri[i * 3 + (r + 1) % 3], c0 = tri[i * 3 + (r + 2) % 3];
            int p = b0, q = c0, len = 0, par = 1, guard = 0;
            int* mark = NULL;
            int n_mark = 0, cap_mark = 0;

            (void)a0;
            used[i] = 1;
            while (guard++ < nt) {
                int w, t = par ? edge_find(tab, cap, used, tri, (uint32_t)q, (uint32_t)p, &w) : edge_find(tab, cap, used, tri, (uint32_t)p, (uint32_t)q, &w);

                if (t < 0) {
                    break;
                }
                used[t] = 1;
                if (n_mark == cap_mark) {
                    cap_mark = cap_mark * 2 + 16;
                    mark = (int*)realloc(mark, (size_t)cap_mark * sizeof(int));
                }
                mark[n_mark++] = t;
                p = q;
                q = w;
                par ^= 1;
                len++;
            }
            for (k = 0; k < n_mark; k++) {
                used[mark[k]] = 0;
            }
            used[i] = 0;
            free(mark);
            if (len > best_len) {
                best_len = len;
                best_rot = r;
            }
        }
        if (best_len == 0) {
            used[i] = 1;
            singles[n_single * 3] = tri[i * 3];
            singles[n_single * 3 + 1] = tri[i * 3 + 1];
            singles[n_single * 3 + 2] = tri[i * 3 + 2];
            n_single++;
            continue;
        }
        {
            int a0 = tri[i * 3 + best_rot], b0 = tri[i * 3 + (best_rot + 1) % 3], c0 = tri[i * 3 + (best_rot + 2) % 3];
            int p = b0, q = c0, par = 1, guard = 0;

            used[i] = 1;
            st_push(s, a0);
            st_push(s, b0);
            st_push(s, c0);
            while (guard++ < nt) {
                int w, t = par ? edge_find(tab, cap, used, tri, (uint32_t)q, (uint32_t)p, &w) : edge_find(tab, cap, used, tri, (uint32_t)p, (uint32_t)q, &w);

                if (t < 0) {
                    break;
                }
                used[t] = 1;
                st_push(s, w);
                p = q;
                q = w;
                par ^= 1;
            }
            st_push(s, -1);
        }
    }
    st_push(s, -2);
    for (i = 0; i < n_single * 3; i++) {
        st_push(s, singles[i]);
    }
    free(singles);
    free(tab);
    free(used);
}

/* ---- DObjs and PObjs --------------------------------------------------------------------------------------------------- */

typedef struct DlBuf {
    uint8_t* d;
    size_t n, cap;
} DlBuf;

static void dl_need(DlBuf* b, size_t more)
{
    if (b->n + more > b->cap) {
        b->cap = (b->n + more) * 2 + 256;
        b->d = (uint8_t*)realloc(b->d, b->cap);
    }
}

/* Writes the DObjs of one OutMat; returns the first DObj block and sets *last to the last (chained through DD_NEXT). */
static int write_outmat(Imp* m, OutMat* o, int* last)
{
    HaArc* a = m->a;
    VAttr va[26];
    int nva = template_attrs(m, o->tmpl_pobj, va);
    int first = -1, prev = -1, start = 0, k;
    int pobj_flags = (m->rigid ? 0 : POBJ_ENV) | (o->cull_back ? (POBJ_CULLBACK_F | 2) : 0);
    int rec = 0, use[N_POOLS] = { 0 };

    for (k = 0; k < nva; k++) {
        uint32_t at = va[k].attr;

        rec += at <= 8 ? 1 : 2;
        use[P_POS] |= at == 9;
        use[P_NRM] |= at == 10;
        use[P_COL] |= at == 11 || at == 12;
        use[P_UV0] |= at == 13;
        use[P_UV1] |= at > 13;
    }
    if (!m->group_open) {
        group_begin(m);
    }
    while (start < o->n_c) {
        int end = start, b_vd, pobj_prev = -1, ps;
        int* ix = (int*)malloc(((size_t)(o->n_c - start) + 3) * 5 * sizeof(int));

        if (group_full(m)) {
            group_begin(m);
        }
        while (end + 3 <= o->n_c && !group_full(m)) {
            for (k = 0; k < 3; k++) {
                const Corner* c = &o->c[end + k];
                uint8_t r[12];
                int* x = ix + (size_t)(end - start + k) * 5;
                int q;

                memset(x, 0, 5 * sizeof(int));
                if (use[P_POS]) {
                    for (q = 0; q < 3; q++) bef32w(r + q * 4, c->q[q]);
                    x[0] = pool_add(&m->pool[P_POS], r);
                }
                if (use[P_NRM]) {
                    for (q = 0; q < 3; q++) bef32w(r + q * 4, c->n[q]);
                    x[1] = pool_add(&m->pool[P_NRM], r);
                }
                if (use[P_UV0]) {
                    bef32w(r, c->uv0[0]);
                    bef32w(r + 4, c->uv0[1]);
                    x[2] = pool_add(&m->pool[P_UV0], r);
                }
                if (use[P_UV1]) {
                    bef32w(r, c->uv1[0]);
                    bef32w(r + 4, c->uv1[1]);
                    x[3] = pool_add(&m->pool[P_UV1], r);
                }
                if (use[P_COL]) {
                    x[4] = pool_add(&m->pool[P_COL], c->c);
                }
            }
            end += 3;
        }
        /* the vertex descriptor list of this DObj (its PObjs share it) */
        b_vd = ha_new_block(a, NULL, (uint32_t)(nva + 1) * VD_SIZE, 4);
        for (k = 0; k < nva; k++) {
            uint32_t at = va[k].attr, off = (uint32_t)k * VD_SIZE;
            uint32_t cnt = 1, comp = 4, stride = 0;
            int arr = -1;

            if (at == 9) { cnt = 1; comp = 4; stride = 12; arr = m->group_blk[P_POS]; }
            else if (at == 10) { cnt = 0; comp = 4; stride = 12; arr = m->group_blk[P_NRM]; }
            else if (at == 11 || at == 12) { cnt = 1; comp = 5; stride = 4; arr = m->group_blk[P_COL]; }
            else if (at >= 13) { cnt = 1; comp = 4; stride = 8; arr = at == 13 ? m->group_blk[P_UV0] : m->group_blk[P_UV1]; }
            else { cnt = 0; comp = 4; }
            ha_put_u32(a, b_vd, off + VD_ATTR, at);
            ha_put_u32(a, b_vd, off + VD_ATTRTYPE, va[k].type);
            ha_put_u32(a, b_vd, off + VD_COMPCNT, cnt);
            ha_put_u32(a, b_vd, off + VD_COMPTYPE, comp);
            ha_put_u16(a, b_vd, off + VD_STRIDE, (uint16_t)stride);
            if (arr >= 0) {
                ha_set_ptr(a, b_vd, off + VD_VERTEX, arr, 0);
            }
        }
        ha_put_u32(a, b_vd, (uint32_t)nva * VD_SIZE + VD_ATTR, 0xFF);
        /* PObjs: triangles in order, a new PObj when the envelopes would pass ten */
        ps = start;
        while (ps < end) {
            int envs[MAX_ENV_PER_POBJ], n_envs = 0, pe = ps, nt, t;
            DlBuf dl = { 0 };
            int b_pobj, b_dl, b_list;
            Pool vid;      /* vertex ids: the whole record of a corner (slot + indices) */
            int* tri;
            Strips st = { 0 };

            while (pe < end) {
                int add[3], n_add = 0, q, z;

                for (q = 0; q < 3; q++) {
                    int e = o->c[pe + q].env, found = 0;

                    for (z = 0; z < n_envs; z++) found |= envs[z] == e;
                    for (z = 0; z < n_add; z++) found |= add[z] == e;
                    if (!found) add[n_add++] = e;
                }
                if (n_envs + n_add > MAX_ENV_PER_POBJ) {
                    break;
                }
                for (q = 0; q < n_add; q++) envs[n_envs++] = add[q];
                pe += 3;
            }
            nt = (pe - ps) / 3;
            pool_init(&vid, rec);
            tri = (int*)malloc(((size_t)nt * 3 + 3) * sizeof(int));
            for (t = ps; t < pe; t++) {
                const int* x = ix + (size_t)(t - start) * 5;
                uint8_t r[64];
                int slot = 0, z, w = 0;

                for (z = 0; z < n_envs; z++) {
                    if (envs[z] == o->c[t].env) {
                        slot = z;
                    }
                }
                for (k = 0; k < nva; k++) {
                    uint32_t at = va[k].attr;
                    int id;

                    if (at == 0) {
                        r[w++] = (uint8_t)(slot * 3);
                        continue;
                    }
                    if (at <= 8) {
                        r[w++] = (uint8_t)(30 + slot * 3); /* GX_TEXMTX0 + 3 * slot (HSD_Index2TexMtx) */
                        continue;
                    }
                    id = at == 9 ? x[0] : at == 10 ? x[1] : (at == 11 || at == 12) ? x[4] : at == 13 ? x[2] : x[3];
                    r[w++] = (uint8_t)(id >> 8);
                    r[w++] = (uint8_t)id;
                }
                tri[t - ps] = pool_add(&vid, r);
            }
            make_strips(tri, nt, &st);
            /* display list: one GX_TRIANGLESTRIP per strip, the leftover triangles in GX_TRIANGLES commands */
            {
                int i = 0;

                while (i < st.n && st.out[i] != -2) {
                    int j = i;

                    while (st.out[j] != -1) {
                        j++;
                    }
                    dl_need(&dl, 3 + (size_t)(j - i) * (size_t)rec);
                    dl.d[dl.n++] = 0x98;
                    dl.d[dl.n++] = (uint8_t)((j - i) >> 8);
                    dl.d[dl.n++] = (uint8_t)(j - i);
                    for (; i < j; i++) {
                        memcpy(dl.d + dl.n, vid.d + (size_t)st.out[i] * (size_t)rec, (size_t)rec);
                        dl.n += (size_t)rec;
                    }
                    i = j + 1;
                }
                i++; /* past -2 */
                while (i < st.n) {
                    int cnt = st.n - i < 21840 * 3 ? st.n - i : 21840 * 3, v;

                    dl_need(&dl, 3 + (size_t)cnt * (size_t)rec);
                    dl.d[dl.n++] = 0x90;
                    dl.d[dl.n++] = (uint8_t)(cnt >> 8);
                    dl.d[dl.n++] = (uint8_t)cnt;
                    for (v = 0; v < cnt; v++, i++) {
                        memcpy(dl.d + dl.n, vid.d + (size_t)st.out[i] * (size_t)rec, (size_t)rec);
                        dl.n += (size_t)rec;
                    }
                }
                dl_need(&dl, 32);
                while (dl.n % 32 != 0) {
                    dl.d[dl.n++] = 0;
                }
            }
            free(st.out);
            free(tri);
            pool_free(&vid);
            if (dl.n / 32 > 0xFFFF) {
                free(dl.d);
                free(ix);
                return fail(m, "a display list is too long"), -1;
            }
            b_dl = ha_new_block(a, dl.d, (uint32_t)dl.n, 32);
            free(dl.d);
            b_list = -1;
            if (!m->rigid) {
                b_list = ha_new_block(a, NULL, (uint32_t)(n_envs + 1) * 4, 4);
                for (k = 0; k < n_envs; k++) {
                    ha_set_ptr(a, b_list, (uint32_t)k * 4, envelope_block(m, envs[k]), 0);
                }
            }
            b_pobj = ha_new_block(a, NULL, PD_SIZE, 4);
            ha_set_ptr(a, b_pobj, PD_VERTS, b_vd, 0);
            ha_put_u16(a, b_pobj, PD_FLAGS, (uint16_t)pobj_flags);
            ha_put_u16(a, b_pobj, PD_NDISPLAY, (uint16_t)(dl.n / 32));
            ha_set_ptr(a, b_pobj, PD_DISPLAY, b_dl, 0);
            if (b_list >= 0) {
                ha_set_ptr(a, b_pobj, PD_U, b_list, 0);
            }
            if (pobj_prev < 0) {
                int b_dobj = ha_new_block(a, NULL, DD_SIZE, 4);

                ha_set_ptr(a, b_dobj, DD_MOBJ, o->new_mobj_b, 0);
                ha_set_ptr(a, b_dobj, DD_POBJ, b_pobj, 0);
                if (prev >= 0) {
                    ha_set_ptr(a, prev, DD_NEXT, b_dobj, 0);
                } else {
                    first = b_dobj;
                }
                prev = b_dobj;
                m->rep->dobjs++;
            } else {
                ha_set_ptr(a, pobj_prev, PD_NEXT, b_pobj, 0);
            }
            pobj_prev = b_pobj;
            m->rep->pobjs++;
            ps = pe;
        }
        free(ix);
        if (end == start) {
            break;
        }
        start = end;
    }
    *last = prev;
    return first;
}

/* sets the draw-pass bits a joint with DObjs needs, and the matching ROOT_* bits on it and its parents */
static void flag_joint(Imp* m, int node, uint32_t add_flags)
{
    AwRef oj = m->w.nodes[node].joint;
    int p;

    ha_put_u32(m->a, oj.b, oj.o + JD_FLAGS, aw_u32(m->a, aw_add(oj, JD_FLAGS)) | add_flags | ((add_flags >> 18) & 7u) << 28);
    for (p = m->w.nodes[node].parent; p >= 0; p = m->w.nodes[p].parent) {
        AwRef pj = m->w.nodes[p].joint;

        ha_put_u32(m->a, pj.b, pj.o + JD_FLAGS, aw_u32(m->a, aw_add(pj, JD_FLAGS)) | ((add_flags >> 18) & 7u) << 28);
    }
}

/* A donor that is not skinned: the triangles of each joint become rigid PObjs in DObjs on that joint. */
static int write_rigid(Imp* m, uint32_t* add_flags)
{
    int* last = (int*)malloc(((size_t)m->w.n_nodes + 1) * sizeof(int));
    uint32_t* jf = (uint32_t*)calloc((size_t)m->w.n_nodes + 1, sizeof(uint32_t));
    int i, t, ok = 1;

    for (i = 0; i < m->w.n_nodes; i++) {
        last[i] = -1;
    }
    for (i = 0; i < m->n_om && ok; i++) {
        OutMat* o = &m->om[i];
        int* tri_node = (int*)malloc(((size_t)o->n_c / 3 + 1) * sizeof(int));
        int j;

        for (t = 0; t + 2 < o->n_c; t += 3) {
            const Env* e0 = &m->env[o->c[t].env];
            const Env* e1 = &m->env[o->c[t + 1].env];
            const Env* e2 = &m->env[o->c[t + 2].env];

            if (e0->n != 1 || e1->n != 1 || e2->n != 1 || e0->node[0] != e1->node[0] || e0->node[0] != e2->node[0]) {
                ok = fail(m, "the donor is not skinned, so a triangle cannot bend between joints (joint_%d, joint_%d, joint_%d, material %s): bind each "
                             "part to one bone at weight 1 or pick a skinned donor",
                          e0->node[0], e1->node[0], e2->node[0], o->name);
                break;
            }
            tri_node[t / 3] = e0->node[0];
        }
        for (j = 0; j < m->w.n_nodes && ok; j++) {
            OutMat sub = *o;
            int f, l = -1;

            sub.c = (Corner*)malloc(((size_t)o->n_c + 1) * sizeof(Corner));
            sub.n_c = 0;
            for (t = 0; t + 2 < o->n_c; t += 3) {
                if (tri_node[t / 3] == j) {
                    memcpy(sub.c + sub.n_c, o->c + t, 3 * sizeof(Corner));
                    sub.n_c += 3;
                }
            }
            if (sub.n_c > 0) {
                f = write_outmat(m, &sub, &l);
                if (f < 0) {
                    ok = 0;
                } else {
                    if (last[j] < 0) {
                        ha_set_ptr(m->a, m->w.nodes[j].joint.b, m->w.nodes[j].joint.o + JD_DOBJ, f, 0);
                    } else {
                        ha_set_ptr(m->a, last[j], DD_NEXT, f, 0);
                    }
                    last[j] = l;
                    jf[j] |= o->joint_flags & J_DRAW_BITS;
                }
            }
            free(sub.c);
        }
        free(tri_node);
    }
    for (i = 0; i < m->w.n_nodes && ok; i++) {
        if (last[i] >= 0) {
            flag_joint(m, i, jf[i]);
            *add_flags |= jf[i];
        }
    }
    free(last);
    free(jf);
    return ok;
}

/* ---- material animations of replaced joints --------------------------------------------------------------------------- */

static void clear_anim_tree(Imp* m, AwRef j, AwRef t, uint32_t anim_off, int* cleared)
{
    HaArc* a = m->a;

    while (!aw_null(j) && !aw_null(t)) {
        AwRef an = aw_ptr(a, aw_add(t, anim_off));

        if (!aw_null(an)) {
            uint32_t jf = aw_u32(a, aw_add(j, JD_FLAGS));

            if (!(jf & (1u << 4))) { /* hidden joints keep their meshes and their animations */
                ha_set_ptr(a, t.b, t.o + anim_off, -1, 0);
                (*cleared)++;
            }
        }
        clear_anim_tree(m, aw_ptr(a, aw_add(j, JD_CHILD)), aw_ptr(a, aw_add(t, MAJ_CHILD)), anim_off, cleared);
        j = aw_ptr(a, aw_add(j, JD_NEXT));
        t = aw_ptr(a, aw_add(t, MAJ_NEXT));
    }
}

/* ---- the import --------------------------------------------------------------------------------------------------------- */

uint8_t* mv_import_gltf(MvModel* donor, const char* gltf_path, const MvImportOptions* opt, size_t* out_size, MvImportReport* rep, char* err, int err_size)
{
    Imp m;
    MvImportReport rdummy;
    size_t raw_n = 0;
    const uint8_t* raw = mv_model_raw(donor, &raw_n);
    uint8_t* before = NULL;
    int nb_before, i, ok = 0;
    uint8_t* out = NULL;
    const MvScene* sc = donor->sc;
    MvImportOptions defopt;

    memset(&defopt, 0, sizeof(defopt));
    defopt.tex_format = -1;
    defopt.pos_s16 = -1;
    defopt.size_cap = 0x80000;
    if (opt == NULL) {
        opt = &defopt;
    }
    if (rep == NULL) {
        rep = &rdummy;
    }
    memset(rep, 0, sizeof(*rep));
    memset(&m, 0, sizeof(m));
    m.donor = donor;
    m.rep = rep;
    m.opt = opt;
    m.err = err;
    m.err_size = err_size;
    m.owner = -1;
    rep->old_size = (uint32_t)raw_n;
    err[0] = '\0';

    m.a = ha_parse(raw, raw_n, err, err_size);
    if (m.a == NULL) {
        return NULL;
    }
    if (!aw_walk(m.a, &m.w, err, err_size)) {
        goto done;
    }
    if (m.w.n_nodes != sc->n_nodes || m.w.n_mats != sc->n_mats) {
        fail(&m, "internal: the archive walk (%d joints, %d materials) and the viewer's scene (%d, %d) disagree", m.w.n_nodes, m.w.n_mats, sc->n_nodes,
             sc->n_mats);
        goto done;
    }
    nb_before = m.a->nb;
    before = (uint8_t*)malloc((size_t)nb_before + 1);
    ha_reach(m.a, before);

    /* the skin owner: the donor's skeleton root (where the game's skinned DObjs sit) */
    for (i = 0; i < m.w.n_nodes; i++) {
        if (!m.w.nodes[i].dup && (m.w.nodes[i].flags & J_SKEL_ROOT)) {
            m.owner = i;
            break;
        }
    }
    if (m.owner < 0) {
        /* not a skinned model: every triangle is drawn rigidly by one joint (the game's own pieces-on-joints models) */
        m.rigid = 1;
        m.owner = 0;
        logf_(rep, "the donor is not skinned (no skeleton root): each triangle must follow a single joint at weight 1");
    }
    m.owner_set = m.w.nodes[m.owner].set;
    /* bind world of every joint: inverse of the file's inverse bind matrix, else the rest world */
    m.bind = (float(*)[16])malloc(((size_t)m.w.n_nodes + 1) * sizeof(float[16]));
    for (i = 0; i < m.w.n_nodes; i++) {
        if (sc->nodes[i].has_ibm) {
            inv44(sc->nodes[i].ibm4, m.bind[i]);
        } else {
            memcpy(m.bind[i], sc->nodes[i].world, sizeof(m.bind[i]));
        }
    }

    if (!gltf_open(&m.g, gltf_path, err, err_size)) {
        goto done;
    }
    /* materials: glTF material -> OutMat */
    {
        const MjVal* mats = mj_get(m.g.j, "materials");
        int n = mj_len(mats), first_tex = -1, first_plain = -1;

        for (i = 0; i < sc->n_mats; i++) {
            if (sc->mats[i].tex >= 0 && first_tex < 0) first_tex = i;
            if (sc->mats[i].tex < 0 && first_plain < 0) first_plain = i;
        }
        m.gmat_om = (int*)malloc(((size_t)n + 1) * sizeof(int));
        m.img_block = (int*)malloc(((size_t)mj_len(mj_get(m.g.j, "images")) + 1) * sizeof(int));
        for (i = 0; i < mj_len(mj_get(m.g.j, "images")); i++) {
            m.img_block[i] = -1;
        }
        for (i = 0; i < n; i++) {
            const MjVal* mt = mj_at(mats, i);
            const char* name = mj_str(mj_get(mt, "name"), "");
            int dm = -1, dbl = mj_int(mj_get(mt, "doubleSided"), 0);
            char tail;
            OutMat* o;

            if (sscanf(name, "mat_%d%c", &dm, &tail) != 1 || dm < 0 || dm >= sc->n_mats) {
                int has_tex = mj_get(mj_get(mt, "pbrMetallicRoughness"), "baseColorTexture") != NULL;

                dm = has_tex ? (first_tex >= 0 ? first_tex : 0) : (first_plain >= 0 ? first_plain : 0);
                logf_(rep, "material '%s' is new: built from the donor's mat_%d", name, dm);
            }
            o = add_om(&m);
            snprintf(o->name, sizeof(o->name), "%s", name);
            o->donor = dm;
            o->cull_back = !dbl;
            find_template(&m, dm, &o->tmpl_pobj, &o->joint_flags);
            if (aw_null(o->tmpl_pobj)) {
                fail(&m, "material %s: no donor PObj uses it (internal)", name);
                goto done;
            }
            m.gmat_om[i] = m.n_om - 1;
            if (!resolve_material(&m, o, i)) {
                goto done;
            }
        }
    }
    /* meshes */
    {
        const MjVal* nodes = mj_get(m.g.j, "nodes");

        for (i = 0; i < mj_len(nodes); i++) {
            if (mj_get(mj_at(nodes, i), "mesh") != NULL && !import_node(&m, i)) {
                goto done;
            }
        }
    }
    if (rep->tris == 0) {
        fail(&m, "the file has no triangles to import");
        goto done;
    }
    /* cut every visible mesh of the owner's model set, then hang the new DObjs on the owner */
    {
        int cut = 0;
        uint32_t add_flags = J_ENVELOPE_MODEL;
        int first = -1, last = -1;

        for (i = 0; i < m.w.n_nodes; i++) {
            const AwNode* n = &m.w.nodes[i];

            if (n->dup || n->instance || n->hidden || n->set != m.owner_set || (n->flags & (J_PTCL | J_SPLINE))) {
                continue;
            }
            if (!aw_null(aw_ptr(m.a, aw_add(n->joint, JD_DOBJ)))) {
                ha_set_ptr(m.a, n->joint.b, n->joint.o + JD_DOBJ, -1, 0);
                cut++;
            }
        }
        if (m.rigid) {
            if (!write_rigid(&m, &add_flags)) {
                goto done;
            }
            group_end(&m);
            logf_(rep, "removed the meshes of %d joints; %d DObjs, %d PObjs as rigid pieces on their joints", cut, rep->dobjs, rep->pobjs);
            goto anims;
        }
        for (i = 0; i < m.n_om; i++) {
            OutMat* o = &m.om[i];
            int l = -1, f;

            if (o->n_c == 0) {
                continue;
            }
            f = write_outmat(&m, o, &l);
            if (f < 0) {
                goto done;
            }
            if (first < 0) {
                first = f;
            } else {
                ha_set_ptr(m.a, last, DD_NEXT, f, 0);
            }
            last = l;
            add_flags |= o->joint_flags & J_DRAW_BITS;
        }
        group_end(&m);
        if (first < 0) {
            fail(&m, "no geometry left after the import");
            goto done;
        }
        ha_set_ptr(m.a, m.w.nodes[m.owner].joint.b, m.w.nodes[m.owner].joint.o + JD_DOBJ, first, 0);
        {
            AwRef oj = m.w.nodes[m.owner].joint;
            uint32_t f = aw_u32(m.a, aw_add(oj, JD_FLAGS)) | add_flags | ((add_flags >> 18) & 7u) << 28;
            int p;

            ha_put_u32(m.a, oj.b, oj.o + JD_FLAGS, f);
            for (p = m.w.nodes[m.owner].parent; p >= 0; p = m.w.nodes[p].parent) { /* the passes reach the owner through its parents */
                AwRef pj = m.w.nodes[p].joint;

                ha_put_u32(m.a, pj.b, pj.o + JD_FLAGS, aw_u32(m.a, aw_add(pj, JD_FLAGS)) | ((add_flags >> 18) & 7u) << 28);
            }
        }
        logf_(rep, "removed the meshes of %d joints; %d DObjs, %d PObjs, %d envelopes on joint_%d", cut, rep->dobjs, rep->pobjs, rep->envelopes, m.owner);
    }
anims:
    /* material and shape animations of the replaced joints apply by DObj order: detach them */
    if (!opt->keep_matanim) {
        AwRef set = m.w.sets[m.owner_set];
        AwRef top = aw_ptr(m.a, aw_add(set, MS_JOINT));
        int which;

        for (which = 0; which < 2; which++) {
            AwRef list = aw_ptr(m.a, aw_add(set, which == 0 ? MS_MATANIM : MS_SHAPEANIM));
            int k;

            for (k = 0; !aw_null(list) && k < 64; k++) {
                AwRef root = aw_ptr(m.a, aw_add(list, (uint32_t)k * 4));

                if (aw_null(root)) {
                    break;
                }
                clear_anim_tree(&m, top, root, MAJ_ANIM, &rep->matanim_dropped);
            }
        }
        if (rep->matanim_dropped > 0) {
            logf_(rep, "detached %d material/shape animation entries of replaced joints (--keep-matanim keeps them)", rep->matanim_dropped);
        }
    }
    rep->dropped_blocks = ha_drop_unreached(m.a, before, nb_before);
    out = ha_write(m.a, HA_LAYOUT_ORIGINAL, out_size);
    {
        char e2[200];

        if (!ha_check_written(m.a, out, *out_size, e2, sizeof(e2))) {
            fail(&m, "internal: written archive fails its check: %s", e2);
            free(out);
            out = NULL;
            goto done;
        }
    }
    rep->new_size = (uint32_t)*out_size;
    if (opt->size_cap != 0 && *out_size > opt->size_cap) {
        fail(&m, "the archive is %zu bytes, over the record size 0x%X (%u): use fewer vertices or smaller textures", *out_size, (unsigned)opt->size_cap,
             (unsigned)opt->size_cap);
        free(out);
        out = NULL;
        goto done;
    }
    if (rep->max_weight_drop > 0.05f) {
        logf_(rep, "weights were rounded to steps of 1/%d (largest change %.3f)", WEIGHT_STEPS, rep->max_weight_drop);
    }
    ok = 1;
done:
    if (!ok && out != NULL) {
        free(out);
        out = NULL;
    }
    for (i = 0; i < m.n_om; i++) {
        free(m.om[i].c);
    }
    free(m.om);
    for (i = 0; i < m.n_cache; i++) {
        mv_image_free(&m.cache[i].im);
    }
    free(m.env);
    free(m.gmat_om);
    free(m.img_block);
    free((void*)m.bind);
    free(before);
    gltf_free(&m.g);
    aw_free(&m.w);
    ha_free(m.a);
    return out;
}
