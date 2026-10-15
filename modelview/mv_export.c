/*
 * Model viewer and extractor: glTF 2.0 export (.gltf + .bin + PNG textures) of a model archive.
 *
 * What is written (docs: port/docs/modelview.md): the joint tree as nodes with the rest pose of the file (translation, rotation
 * from the joint's XYZ Euler angles, scale), every DObj/PObj as a mesh primitive (positions, normals, TEXCOORD_0, COLOR_0 where
 * the material uses vertex colours), materials with the first UV texture layer as base colour, envelope (weighted) PObjs as
 * skinned meshes with JOINTS_0/WEIGHTS_0 and the inverse bind matrices of the file, optionally the animation sets baked at a
 * fixed sample rate. Not written: shape animations (morph targets), texture transforms (kept as extras), TEV layers beyond
 * the first (kept as extras), particle and spline joints, lights, fog, cameras.
 */
#include "mv_model_priv.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#endif

int mv_mkdir(const char* dir)
{
    char tmp[512];
    size_t i, n;

    snprintf(tmp, sizeof(tmp), "%s", dir);
    n = strlen(tmp);
    for (i = 1; i <= n; i++) {
        if (tmp[i] == '/' || tmp[i] == '\\' || tmp[i] == '\0') {
            char c = tmp[i];

            tmp[i] = '\0';
#ifdef _WIN32
            if (!(i == 2 && tmp[1] == ':')) {
                _mkdir(tmp);
            }
#else
            mkdir(tmp, 0777);
#endif
            tmp[i] = c;
        }
    }
    return 0;
}

/* ---- string and binary buffers -------------------------------------------------------------------------------------- */

typedef struct Str {
    char* d;
    size_t n, cap;
} Str;

static void str_add(Str* s, const char* fmt, ...)
{
    va_list ap;
    int need;

    va_start(ap, fmt);
    need = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (s->n + (size_t)need + 1 > s->cap) {
        s->cap = (s->n + (size_t)need + 1) * 2;
        s->d = (char*)realloc(s->d, s->cap);
    }
    va_start(ap, fmt);
    vsnprintf(s->d + s->n, s->cap - s->n, fmt, ap);
    va_end(ap);
    s->n += (size_t)need;
}

typedef struct Bin {
    uint8_t* d;
    size_t n, cap;
} Bin;

static size_t bin_add(Bin* b, const void* data, size_t n)
{
    size_t off;

    while (b->n % 4 != 0) {
        if (b->n + 1 > b->cap) {
            b->cap = b->cap * 2 + 4096;
            b->d = (uint8_t*)realloc(b->d, b->cap);
        }
        b->d[b->n++] = 0;
    }
    off = b->n;
    if (b->n + n > b->cap) {
        b->cap = (b->n + n) * 2 + 4096;
        b->d = (uint8_t*)realloc(b->d, b->cap);
    }
    memcpy(b->d + b->n, data, n);
    b->n += n;
    return off;
}

typedef struct Doc {
    Str views;   /* bufferViews array body */
    Str accs;    /* accessors array body */
    int n_views, n_accs;
    Bin bin;
} Doc;

enum { CT_UBYTE = 5121, CT_USHORT = 5123, CT_UINT = 5125, CT_FLOAT = 5126 };

static int add_view(Doc* d, const void* data, size_t n, int target)
{
    size_t off = bin_add(&d->bin, data, n);

    str_add(&d->views, "%s{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu", d->n_views ? "," : "", off, n);
    if (target != 0) {
        str_add(&d->views, ",\"target\":%d", target);
    }
    str_add(&d->views, "}");
    return d->n_views++;
}

static int add_acc(Doc* d, int view, int ctype, int count, const char* type, int normalized, const float* mn, const float* mx, int ncomp)
{
    int i;

    str_add(&d->accs, "%s{\"bufferView\":%d,\"componentType\":%d,\"count\":%d,\"type\":\"%s\"", d->n_accs ? "," : "", view, ctype, count, type);
    if (normalized) {
        str_add(&d->accs, ",\"normalized\":true");
    }
    if (mn != NULL && mx != NULL) {
        str_add(&d->accs, ",\"min\":[");
        for (i = 0; i < ncomp; i++) {
            str_add(&d->accs, "%s%.9g", i ? "," : "", (double)mn[i]);
        }
        str_add(&d->accs, "],\"max\":[");
        for (i = 0; i < ncomp; i++) {
            str_add(&d->accs, "%s%.9g", i ? "," : "", (double)mx[i]);
        }
        str_add(&d->accs, "]");
    }
    str_add(&d->accs, "}");
    return d->n_accs++;
}

/* ---- matrices ------------------------------------------------------------------------------------------------------- */

static void invert_affine(const float* m, float* r) /* column-major 4x4, affine */
{
    float a = m[0], b = m[4], c = m[8], d = m[1], e = m[5], f = m[9], g = m[2], h = m[6], i = m[10];
    float det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    float id = fabsf(det) > 1e-20f ? 1.0f / det : 0.0f;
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

static void mul44(const float* a, const float* b, float* r)
{
    int i, j, k;
    float t[16];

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

static void ibm_of(const MvNode* n, float* out)
{
    int r, c;

    if (n->has_ibm) {
        for (c = 0; c < 4; c++) {
            for (r = 0; r < 3; r++) {
                out[c * 4 + r] = n->ibm[r * 4 + c];
            }
            out[c * 4 + 3] = c == 3 ? 1.0f : 0.0f;
        }
    } else {
        invert_affine(n->world, out);
    }
}

/* ---- textures ------------------------------------------------------------------------------------------------------- */

static int write_texture(const MvScene* sc, int i, const char* dir, const char* base)
{
    MvImage im;
    char path[600];
    int ok;

    if (!mv_scene_texture(sc, i, &im)) {
        return 0;
    }
    snprintf(path, sizeof(path), "%s/%s_tex%d.png", dir, base, i);
    ok = mv_png_write(path, im.rgba, im.w, im.h);
    mv_image_free(&im);
    return ok;
}

int mv_export_textures(MvModel* m, const char* dir, const char* base)
{
    int i, n = 0;

    mv_mkdir(dir);
    for (i = 0; i < m->sc->n_texs; i++) {
        n += write_texture(m->sc, i, dir, base);
    }
    return n;
}

/* ---- the document ------------------------------------------------------------------------------------------------------ */

static int wrap_code(int w)
{
    return w == 0 ? 33071 : (w == 2 ? 33648 : 10497);
}

int mv_export_gltf(MvModel* m, const char* dir, const char* base, const MvExportOptions* opt, MvExportStats* st, char* err, int err_size)
{
    const MvScene* sc = m->sc;
    Doc d;
    Str js = { 0 };
    char path[600];
    int i, k, n = sc->n_nodes;
    int* tex_ok = (int*)calloc((size_t)(sc->n_texs > 0 ? sc->n_texs : 1), sizeof(int));
    int skin_node = -1;
    int* mesh_of_node = (int*)malloc((size_t)(n > 0 ? n : 1) * sizeof(int));
    int n_meshes = 0, skin_mesh = -1;
    Str meshes = { 0 };
    int first_mesh = 1;
    int bytes_written = 0;
    MvExportStats stat;
    FILE* f;

    memset(&d, 0, sizeof(d));
    memset(&stat, 0, sizeof(stat));
    for (i = 0; i < n; i++) {
        mesh_of_node[i] = -1;
    }
    mv_mkdir(dir);
    for (i = 0; i < sc->n_texs; i++) {
        tex_ok[i] = write_texture(sc, i, dir, base);
    }

    /* per primitive: accessors */
    {
        int* prim_acc = (int*)calloc((size_t)(sc->n_prims > 0 ? sc->n_prims : 1), 8 * sizeof(int)); /* pos nrm uv col joints weights idx */
        Str skin_prims = { 0 };
        int n_skin_prims = 0;

        for (i = 0; i < sc->n_prims; i++) {
            const MvPrim* p = &sc->prims[i];
            int* a = prim_acc + (size_t)i * 8;
            float mn[3] = { 1e30f, 1e30f, 1e30f }, mx[3] = { -1e30f, -1e30f, -1e30f };
            uint32_t v;
            int view;

            for (v = 0; v < p->nv; v++) {
                for (k = 0; k < 3; k++) {
                    float x = p->pos[v * 3 + k];

                    if (x < mn[k]) mn[k] = x;
                    if (x > mx[k]) mx[k] = x;
                }
            }
            view = add_view(&d, p->pos, (size_t)p->nv * 12, 34962);
            a[0] = add_acc(&d, view, CT_FLOAT, (int)p->nv, "VEC3", 0, mn, mx, 3);
            a[1] = a[2] = a[3] = a[4] = a[5] = -1;
            if (p->nrm != NULL) {
                a[1] = add_acc(&d, add_view(&d, p->nrm, (size_t)p->nv * 12, 34962), CT_FLOAT, (int)p->nv, "VEC3", 0, NULL, NULL, 0);
            }
            if (p->uv != NULL) {
                a[2] = add_acc(&d, add_view(&d, p->uv, (size_t)p->nv * 8, 34962), CT_FLOAT, (int)p->nv, "VEC2", 0, NULL, NULL, 0);
            }
            if (p->col != NULL && sc->mats[p->material].vertex_color) {
                a[3] = add_acc(&d, add_view(&d, p->col, (size_t)p->nv * 4, 34962), CT_UBYTE, (int)p->nv, "VEC4", 1, NULL, NULL, 0);
            }
            if (p->skinned) {
                a[4] = add_acc(&d, add_view(&d, p->joints, (size_t)p->nv * 8, 34962), CT_USHORT, (int)p->nv, "VEC4", 0, NULL, NULL, 0);
                a[5] = add_acc(&d, add_view(&d, p->weights, (size_t)p->nv * 16, 34962), CT_FLOAT, (int)p->nv, "VEC4", 0, NULL, NULL, 0);
            }
            if (p->nv <= 65535) {
                uint16_t* idx16 = (uint16_t*)malloc((size_t)p->ni * 2);
                uint32_t q;

                for (q = 0; q < p->ni; q++) {
                    idx16[q] = (uint16_t)p->idx[q];
                }
                a[6] = add_acc(&d, add_view(&d, idx16, (size_t)p->ni * 2, 34963), CT_USHORT, (int)p->ni, "SCALAR", 0, NULL, NULL, 0);
                free(idx16);
            } else {
                a[6] = add_acc(&d, add_view(&d, p->idx, (size_t)p->ni * 4, 34963), CT_UINT, (int)p->ni, "SCALAR", 0, NULL, NULL, 0);
            }
            stat.prims++;
            stat.verts += (int)p->nv;
            stat.tris += (int)(p->ni / 3);
            if (p->skinned) {
                stat.skinned_prims++;
            }
        }

        /* meshes: one per node for its rigid primitives, one shared (skinned) for the envelope primitives */
        str_add(&meshes, "");
        for (i = 0; i < n; i++) {
            int any = 0;
            Str one = { 0 };

            for (k = 0; k < sc->n_prims; k++) {
                const MvPrim* p = &sc->prims[k];
                int* a = prim_acc + (size_t)k * 8;

                if (p->node != i || p->skinned) {
                    continue;
                }
                str_add(&one, "%s{\"attributes\":{\"POSITION\":%d", any ? "," : "", a[0]);
                if (a[1] >= 0) str_add(&one, ",\"NORMAL\":%d", a[1]);
                if (a[2] >= 0) str_add(&one, ",\"TEXCOORD_0\":%d", a[2]);
                if (a[3] >= 0) str_add(&one, ",\"COLOR_0\":%d", a[3]);
                str_add(&one, "},\"indices\":%d,\"material\":%d,\"mode\":4}", a[6], p->material);
                any = 1;
            }
            if (any) {
                str_add(&meshes, "%s{\"name\":\"mesh_%d\",\"primitives\":[%s]}", first_mesh ? "" : ",", i, one.d);
                first_mesh = 0;
                mesh_of_node[i] = n_meshes++;
            }
            free(one.d);
        }
        for (k = 0; k < sc->n_prims; k++) {
            const MvPrim* p = &sc->prims[k];
            int* a = prim_acc + (size_t)k * 8;

            if (!p->skinned) {
                continue;
            }
            str_add(&skin_prims, "%s{\"attributes\":{\"POSITION\":%d", n_skin_prims ? "," : "", a[0]);
            if (a[1] >= 0) str_add(&skin_prims, ",\"NORMAL\":%d", a[1]);
            if (a[2] >= 0) str_add(&skin_prims, ",\"TEXCOORD_0\":%d", a[2]);
            if (a[3] >= 0) str_add(&skin_prims, ",\"COLOR_0\":%d", a[3]);
            str_add(&skin_prims, ",\"JOINTS_0\":%d,\"WEIGHTS_0\":%d},\"indices\":%d,\"material\":%d,\"mode\":4}", a[4], a[5], a[6], p->material);
            n_skin_prims++;
        }
        if (n_skin_prims > 0) {
            str_add(&meshes, "%s{\"name\":\"skinned\",\"primitives\":[%s]}", first_mesh ? "" : ",", skin_prims.d);
            first_mesh = 0;
            skin_mesh = n_meshes++;
            skin_node = n;
        }
        free(skin_prims.d);
        free(prim_acc);
    }
    stat.meshes = n_meshes;

    /* skin check: in the rest pose a joint's world matrix times its inverse bind matrix should be the identity for the joints that
     * vertices use */
    if (skin_node >= 0) {
        int* used = (int*)calloc((size_t)n, sizeof(int));
        float worst = 0;

        for (i = 0; i < sc->n_prims; i++) {
            const MvPrim* p = &sc->prims[i];
            uint32_t v;
            int prim_bad = 0;

            if (!p->skinned) {
                continue;
            }
            for (v = 0; v < p->nv; v++) {
                for (k = 0; k < 4; k++) {
                    if (p->weights[v * 4 + k] > 0) {
                        used[p->joints[v * 4 + k]] = 1;
                    }
                }
            }
            (void)prim_bad;
        }
        for (i = 0; i < n; i++) {
            float ib[16], prod[16];
            int r;

            if (!used[i]) {
                continue;
            }
            ibm_of(&sc->nodes[i], ib);
            mul44(sc->nodes[i].world, ib, prod);
            for (r = 0; r < 16; r++) {
                float e = fabsf(prod[r] - ((r % 5 == 0) ? 1.0f : 0.0f));

                if (e > worst) {
                    worst = e;
                }
            }
        }
        stat.skin_bind_error = worst;
        free(used);
    }

    /* nodes */
    str_add(&js, "{\"asset\":{\"version\":\"2.0\",\"generator\":\"fk_modelview (Yu-Gi-Oh! The Falsebound Kingdom model extractor)\"");
    str_add(&js, ",\"extras\":{\"source\":\"%s\",\"entry\":\"%s\"}}", m->entry.path, m->entry.label);
    str_add(&js, ",\"scene\":0,\"scenes\":[{\"nodes\":[");
    {
        int first = 1;

        for (i = 0; i < n; i++) {
            if (sc->nodes[i].parent < 0) {
                str_add(&js, "%s%d", first ? "" : ",", i);
                first = 0;
            }
        }
        if (skin_node >= 0) {
            str_add(&js, "%s%d", first ? "" : ",", skin_node);
        }
    }
    str_add(&js, "]}],\"nodes\":[");
    for (i = 0; i < n; i++) {
        const MvNode* nd = &sc->nodes[i];
        int c, first = 1;

        str_add(&js, "%s{\"name\":\"joint_%d\"", i ? "," : "", i);
        str_add(&js, ",\"translation\":[%.9g,%.9g,%.9g],\"rotation\":[%.9g,%.9g,%.9g,%.9g],\"scale\":[%.9g,%.9g,%.9g]", (double)nd->t[0],
                (double)nd->t[1], (double)nd->t[2], (double)nd->q[0], (double)nd->q[1], (double)nd->q[2], (double)nd->q[3], (double)nd->s[0],
                (double)nd->s[1], (double)nd->s[2]);
        for (c = 0; c < n; c++) {
            if (sc->nodes[c].parent == i) {
                str_add(&js, "%s%d", first ? ",\"children\":[" : ",", c);
                first = 0;
            }
        }
        if (!first) {
            str_add(&js, "]");
        }
        if (mesh_of_node[i] >= 0) {
            str_add(&js, ",\"mesh\":%d", mesh_of_node[i]);
        }
        str_add(&js, ",\"extras\":{\"hsd_flags\":%u%s}}", (unsigned)nd->flags, nd->hidden ? ",\"hidden\":true" : "");
    }
    if (skin_node >= 0) {
        str_add(&js, ",{\"name\":\"skinned_meshes\",\"mesh\":%d,\"skin\":0}", skin_mesh);
    }
    str_add(&js, "]");
    if (n_meshes > 0) {
        str_add(&js, ",\"meshes\":[%s]", meshes.d);
    }
    if (skin_node >= 0) {
        float* ibms = (float*)malloc((size_t)n * 16 * sizeof(float));
        int view, acc;

        for (i = 0; i < n; i++) {
            ibm_of(&sc->nodes[i], ibms + (size_t)i * 16);
        }
        view = add_view(&d, ibms, (size_t)n * 64, 0);
        acc = add_acc(&d, view, CT_FLOAT, n, "MAT4", 0, NULL, NULL, 0);
        free(ibms);
        str_add(&js, ",\"skins\":[{\"inverseBindMatrices\":%d,\"joints\":[", acc);
        for (i = 0; i < n; i++) {
            str_add(&js, "%s%d", i ? "," : "", i);
        }
        str_add(&js, "]}]");
        stat.skins = 1;
    }

    /* materials, textures, images, samplers */
    {
        int* tex_of_mat = (int*)malloc((size_t)(sc->n_mats > 0 ? sc->n_mats : 1) * sizeof(int));
        int n_gtex = 0;
        Str texs = { 0 }, samplers = { 0 };
        int n_samp = 0;
        int sampler_key[64][2];

        for (i = 0; i < sc->n_mats; i++) {
            const MvMaterial* mt = &sc->mats[i];
            int s;

            tex_of_mat[i] = -1;
            if (mt->tex < 0 || !tex_ok[mt->tex]) {
                continue;
            }
            for (s = 0; s < n_samp; s++) {
                if (sampler_key[s][0] == mt->wrap_s && sampler_key[s][1] == mt->wrap_t) {
                    break;
                }
            }
            if (s == n_samp && n_samp < 64) {
                sampler_key[n_samp][0] = mt->wrap_s;
                sampler_key[n_samp][1] = mt->wrap_t;
                str_add(&samplers, "%s{\"magFilter\":9729,\"minFilter\":9987,\"wrapS\":%d,\"wrapT\":%d}", n_samp ? "," : "", wrap_code(mt->wrap_s),
                        wrap_code(mt->wrap_t));
                n_samp++;
            }
            for (k = 0; k < i; k++) {
                if (tex_of_mat[k] >= 0 && sc->mats[k].tex == mt->tex && sc->mats[k].wrap_s == mt->wrap_s && sc->mats[k].wrap_t == mt->wrap_t) {
                    tex_of_mat[i] = tex_of_mat[k];
                    break;
                }
            }
            if (tex_of_mat[i] < 0) {
                str_add(&texs, "%s{\"source\":%d,\"sampler\":%d}", n_gtex ? "," : "", mt->tex, s < 64 ? s : 0);
                tex_of_mat[i] = n_gtex++;
            }
        }
        str_add(&js, ",\"materials\":[");
        for (i = 0; i < sc->n_mats; i++) {
            const MvMaterial* mt = &sc->mats[i];
            int l;
            const char* mode = "OPAQUE";

            if (mt->blend) {
                mode = "BLEND";
            } else if (mt->texedge && mt->tex >= 0 && sc->texs[mt->tex].has_alpha) {
                mode = "MASK";
            }
            str_add(&js, "%s{\"name\":\"mat_%d\",\"pbrMetallicRoughness\":{\"baseColorFactor\":[%.5g,%.5g,%.5g,%.5g],\"metallicFactor\":0,\"roughnessFactor\":1",
                    i ? "," : "", i, (double)mt->base[0], (double)mt->base[1], (double)mt->base[2], (double)(mt->blend ? mt->base[3] : 1.0f));
            if (tex_of_mat[i] >= 0) {
                str_add(&js, ",\"baseColorTexture\":{\"index\":%d,\"texCoord\":0}", tex_of_mat[i]);
            }
            str_add(&js, "},\"alphaMode\":\"%s\",\"doubleSided\":%s", mode, mt->double_sided ? "true" : "false");
            str_add(&js, ",\"extras\":{\"hsd_rendermode\":%u,\"layers\":[", (unsigned)mt->rendermode);
            for (l = 0; l < mt->n_layers; l++) {
                str_add(&js, "%s{\"texture\":%d,\"coord\":%d,\"colormap\":%d,\"lightmap\":%d,\"scale\":[%.5g,%.5g,%.5g],\"translate\":[%.5g,%.5g,%.5g]}", l ? "," : "",
                        mt->layer[l].tex, mt->layer[l].coord, mt->layer[l].colormap, mt->layer[l].lightmap, (double)mt->layer[l].scale[0],
                        (double)mt->layer[l].scale[1], (double)mt->layer[l].scale[2], (double)mt->layer[l].trans[0], (double)mt->layer[l].trans[1],
                        (double)mt->layer[l].trans[2]);
            }
            str_add(&js, "]}}");
        }
        str_add(&js, "]");
        if (n_gtex > 0) {
            str_add(&js, ",\"textures\":[%s],\"samplers\":[%s],\"images\":[", texs.d, samplers.d);
            for (i = 0; i < sc->n_texs; i++) {
                str_add(&js, "%s{\"uri\":\"%s_tex%d.png\"}", i ? "," : "", base, i);
            }
            str_add(&js, "]");
        }
        stat.materials = sc->n_mats;
        for (i = 0; i < sc->n_texs; i++) {
            stat.textures += tex_ok[i];
        }
        free(texs.d);
        free(samplers.d);
        free(tex_of_mat);
    }

    /* baked animations */
    if (opt != NULL && opt->animations && n > 0) {
        int n_clips = 0;
        MvAnimClip* clips = mv_model_bake(m, opt->bake_fps > 0 ? opt->bake_fps : 30, &n_clips);

        if (clips != NULL && n_clips > 0) {
            Str anims = { 0 };
            int c;

            for (c = 0; c < n_clips; c++) {
                const MvAnimClip* cl = &clips[c];
                Str samplers = { 0 }, channels = { 0 };
                int n_s = 0, node;
                float* times = (float*)malloc((size_t)cl->n_frames * sizeof(float));
                int time_acc;
                float tmin = 0, tmax = (float)(cl->n_frames - 1) / cl->fps;

                for (i = 0; i < cl->n_frames; i++) {
                    times[i] = (float)i / cl->fps;
                }
                time_acc = add_acc(&d, add_view(&d, times, (size_t)cl->n_frames * 4, 0), CT_FLOAT, cl->n_frames, "SCALAR", 0, &tmin, &tmax, 1);
                free(times);
                for (node = 0; node < n; node++) {
                    static const int comps[3] = { 3, 4, 3 };
                    static const char* paths[3] = { "translation", "rotation", "scale" };
                    static const char* types[3] = { "VEC3", "VEC4", "VEC3" };
                    int ch;

                    for (ch = 0; ch < 3; ch++) {
                        float* vals = (float*)malloc((size_t)cl->n_frames * (size_t)comps[ch] * sizeof(float));
                        int off = ch == 0 ? 0 : (ch == 1 ? 3 : 7), changed = 0, acc;

                        for (i = 0; i < cl->n_frames; i++) {
                            const float* s = cl->trs + ((size_t)i * (size_t)n + (size_t)node) * 10 + off;

                            for (k = 0; k < comps[ch]; k++) {
                                vals[i * comps[ch] + k] = s[k];
                                if (fabsf(s[k] - cl->trs[(size_t)node * 10 + (size_t)off + (size_t)k]) > 1e-6f) {
                                    changed = 1;
                                }
                            }
                        }
                        if (changed) {
                            acc = add_acc(&d, add_view(&d, vals, (size_t)cl->n_frames * (size_t)comps[ch] * 4, 0), CT_FLOAT, cl->n_frames, types[ch], 0, NULL, NULL, 0);
                            str_add(&samplers, "%s{\"input\":%d,\"output\":%d,\"interpolation\":\"LINEAR\"}", n_s ? "," : "", time_acc, acc);
                            str_add(&channels, "%s{\"sampler\":%d,\"target\":{\"node\":%d,\"path\":\"%s\"}}", n_s ? "," : "", n_s, node, paths[ch]);
                            n_s++;
                        }
                        free(vals);
                    }
                }
                if (n_s > 0) {
                    str_add(&anims, "%s{\"name\":\"set_%d\",\"samplers\":[%s],\"channels\":[%s],\"extras\":{\"game_frames\":%d}}", stat.anim_clips ? "," : "", cl->set,
                            samplers.d, channels.d, m->anim_len[cl->set]);
                    stat.anim_clips++;
                }
                free(samplers.d);
                free(channels.d);
            }
            if (stat.anim_clips > 0) {
                str_add(&js, ",\"animations\":[%s]", anims.d);
            }
            free(anims.d);
        }
        mv_anim_clips_free(clips, n_clips);
    }

    str_add(&js, ",\"accessors\":[%s],\"bufferViews\":[%s],\"buffers\":[{\"uri\":\"%s.bin\",\"byteLength\":%zu}]}", d.accs.d != NULL ? d.accs.d : "",
            d.views.d != NULL ? d.views.d : "", base, d.bin.n);

    snprintf(path, sizeof(path), "%s/%s.bin", dir, base);
    f = fopen(path, "wb");
    if (f == NULL) {
        if (err != NULL) {
            snprintf(err, (size_t)err_size, "cannot write %s", path);
        }
        bytes_written = -1;
    } else {
        fwrite(d.bin.d != NULL ? d.bin.d : (const uint8_t*)"", 1, d.bin.n, f);
        fclose(f);
    }
    if (bytes_written == 0) {
        snprintf(path, sizeof(path), "%s/%s.gltf", dir, base);
        f = fopen(path, "wb");
        if (f == NULL) {
            if (err != NULL) {
                snprintf(err, (size_t)err_size, "cannot write %s", path);
            }
            bytes_written = -1;
        } else {
            fwrite(js.d, 1, js.n, f);
            fclose(f);
        }
    }
    stat.nodes = n;
    stat.dropped_weights = sc->dropped_weights;
    stat.shape_prims_skipped = sc->n_shape_pobjs;
    stat.unsupported_prims = sc->n_unsupported;
    stat.right_matrix_prims = sc->right_matrix_prims;
    if (st != NULL) {
        *st = stat;
    }
    free(js.d);
    free(meshes.d);
    free(d.views.d);
    free(d.accs.d);
    free(d.bin.d);
    free(tex_ok);
    free(mesh_of_node);
    return bytes_written == 0 ? 0 : -1;
}
