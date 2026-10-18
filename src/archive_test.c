/*
 * Host test: load HSD model archives from the user's extracted disc on a PC.
 *
 *   archive_test --files <orig/GYFEA4/files> [--record N] [--all] [--scan-models] [--no-stock] [--no-load]
 *                [--check-extents] [--tpl] [--full-scene]
 *
 * Part A runs the decomp's own HSD_ArchiveParse on a raw record (what the game
 * does) and shows how it fails on a little-endian host and, on a 64-bit build,
 * even when the byte order is repaired. Part B converts the archive with the
 * type-description loader (dat_convert) and reports coverage. Part C hands the
 * converted scene_data to the decomp's own HSD loaders (HSD_JObjLoadJoint, the
 * animation code) to show that unmodified decomp code consumes it. Never copies
 * or writes game data.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <game/model.h>
#include <sysdolphin/baselib/archive.h>
#include <sysdolphin/baselib/dobj.h>
#include <sysdolphin/baselib/jobj.h>
#include <sysdolphin/baselib/pobj.h>
#include <game/asset_path.h>

#include "dat_convert.h"
#include "dat_gen_support.h"
#include "dat_types_gen.h"

/* archive.c reports through OSReport. */
void OSReport(const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    printf("    [OSReport] ");
    vprintf(fmt, ap);
    va_end(ap);
}

static int g_cur = -1;   /* record being processed, for the crash report */
static const char* g_cur_file = "";
static size_t g_cur_off;

#ifdef _WIN32
#include <windows.h>
/* Crash report: faulting address and return addresses relative to the image base (feed them to llvm-symbolizer). */
static LONG WINAPI crash_filter(EXCEPTION_POINTERS* ep)
{
    void* frames[24];
    USHORT n, i;
    uintptr_t base = (uintptr_t)GetModuleHandleA(NULL);
    printf("  CRASH while processing %s record %d (offset 0x%zX): exception 0x%08lX at +0x%llX", g_cur_file, g_cur, g_cur_off, ep->ExceptionRecord->ExceptionCode,
           (unsigned long long)((uintptr_t)ep->ExceptionRecord->ExceptionAddress - base));
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2)
        printf(" (%s address %p)", ep->ExceptionRecord->ExceptionInformation[0] ? "write to" : "read of", (void*)ep->ExceptionRecord->ExceptionInformation[1]);
#if defined(_M_X64)
    {
        /* poor man's walk: words on the faulting stack that point into the image are probably return addresses */
        uintptr_t* sp = (uintptr_t*)ep->ContextRecord->Rsp;
        uintptr_t size = ((PIMAGE_NT_HEADERS)(base + ((PIMAGE_DOS_HEADER)base)->e_lfanew))->OptionalHeader.SizeOfImage;
        int found = 0, k;
        printf("\n  rip=+0x%llX; image addresses on the stack:", (unsigned long long)(ep->ContextRecord->Rip - base));
        for (k = 0; k < 4096 && found < 14; k++) {
            if (sp[k] > base && sp[k] < base + size) { printf(" +0x%llX", (unsigned long long)(sp[k] - base)); found++; }
        }
    }
#else
    n = CaptureStackBackTrace(0, 24, frames, NULL);
    for (i = 0; i < n; i++) printf(" +0x%llX", (unsigned long long)((uintptr_t)frames[i] - base));
#endif
    printf("\n");
    return EXCEPTION_EXECUTE_HANDLER;
}
#endif

/* ---- minimal OS services for the HSD object code -------------------------------- */
void* OSAllocFromHeap(int heap, unsigned int size) { (void)heap; return calloc(1, size ? size : 1); }
void OSFreeToHeap(int heap, void* p) { (void)heap; free(p); }
void OSPanic(const char* file, int line, const char* msg, ...)
{
    va_list ap;
    va_start(ap, msg);
    printf("    [OSPanic] %s:%d: ", file, line);
    vprintf(msg, ap);
    printf("\n");
    va_end(ap);
    fflush(stdout);
    exit(3);
}

extern void HSD_ListInitAllocData(void);
extern void HSD_AObjInitAllocData(void);
extern void HSD_FObjInitAllocData(void);
extern void HSD_IDInitAllocData(void);
extern void HSD_VecInitAllocData(void);
extern void HSD_MtxInitAllocData(void);
extern void HSD_RObjInitAllocData(void);
extern void HSD_IDSetup(void);
extern void HSD_SetHeap(int handle);

#define RECORD_SIZE 0x80000u

static uint32_t rd_be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void wr_be32_swap(uint8_t* p) { uint32_t v = rd_be32(p); memcpy(p, &v, 4); }   /* BE bytes -> host-order word */

static uint8_t* read_record(const char* mrg, int idx, size_t* out_size)
{
    FILE* f = fopen(mrg, "rb");
    uint8_t* buf;
    if (!f) return NULL;
    buf = (uint8_t*)calloc(1, RECORD_SIZE + 64);
    if (fseek(f, (long)idx * (long)RECORD_SIZE, SEEK_SET) != 0 || fread(buf, 1, RECORD_SIZE, f) < 0x20) { fclose(f); free(buf); return NULL; }
    fclose(f);
    *out_size = RECORD_SIZE;
    return buf;
}

/* ---- Part A: the decomp's own loader on the host ------------------------------ */
static void part_a(const uint8_t* raw)
{
    uint32_t fs = rd_be32(raw), ds = rd_be32(raw + 4), nr = rd_be32(raw + 8);
    uint32_t first_slot_off, first_slot_val;
    HSD_Archive arc;
    uint8_t* copy = (uint8_t*)malloc(RECORD_SIZE + 64);
    int rc;
    uint32_t i;

    printf("Part A: the decomp's HSD_ArchiveParse on a raw record (%d-bit host, little-endian)\n", (int)(sizeof(void*) * 8));
    printf("  file header as stored (big-endian): file_size=%u data_size=%u nb_reloc=%u\n", fs, ds, nr);
    first_slot_off = rd_be32(raw + 0x20 + ds);
    first_slot_val = rd_be32(raw + 0x20 + first_slot_off);

    /* A1: exactly what model_parse_archive does: size = min(request size, *(u32*)file), then parse. */
    memcpy(copy, raw, RECORD_SIZE);
    {
        uint32_t word0_le = *(uint32_t*)copy;   /* the game's `*file` */
        size_t size = RECORD_SIZE;
        if (size > word0_le) size = word0_le;
        printf("  A1 unmodified: *(u32*)file reads 0x%08X on this host (true size 0x%X); parse size = %zu\n", word0_le, fs, size);
        rc = HSD_ArchiveParse(&arc, copy, size);
        printf("  A1 result: %d (-1 = refused, nothing relocated)\n", rc);
    }

    /* A2: repair only what a naive port would: the header and the relocation table. */
    memcpy(copy, raw, RECORD_SIZE);
    for (i = 0; i < 5; i++) wr_be32_swap(copy + i * 4);
    for (i = 0; i < nr; i++) wr_be32_swap(copy + 0x20 + ds + i * 4);
    rc = HSD_ArchiveParse(&arc, copy, fs);
    {
        uint32_t stored_after = *(uint32_t*)(copy + 0x20 + first_slot_off);
        uintptr_t expect = (uintptr_t)(copy + 0x20) + first_slot_val;
        printf("  A2 header+reloc table swapped, then HSD_ArchiveParse: result %d\n", rc);
        printf("     first relocation slot at data+0x%X holds offset 0x%X (big-endian on disc)\n", first_slot_off, first_slot_val);
        printf("     correct host pointer would be %p; the slot now holds 0x%08X (%s)\n", (void*)expect, stored_after,
               stored_after == (uint32_t)expect ? "low 32 bits of it: fine only if the process lives below 4 GB"
                                                  : "garbage: the slot was added to in its big-endian form");
        printf("     slot width is %zu bytes, pointer width %zu bytes: %s\n", sizeof(uint32_t), sizeof(void*),
               sizeof(void*) == 4 ? "pointers fit in place" : "pointers do NOT fit in the slot");
        printf("     public symbol lookup through the swapped table: scene_data at %p\n",
               HSD_ArchiveGetPublicAddress(&arc, "scene_data"));
    }
    free(copy);
}

/* ---- Part C: the decomp's own HSD code on the converted data ------------------------ */
typedef struct JTally { int jobjs, dobjs, pobjs, mobjs, tobjs; double pose_sum; } JTally;

static void tally_tree(HSD_JObj* j, JTally* t)
{
    for (; j; j = j->next) {
        t->jobjs++;
        t->pose_sum += j->rotate.x + j->rotate.y + j->rotate.z + j->translate.x + j->translate.y + j->translate.z;
        if (!(j->flags & (JOBJ_PTCL | JOBJ_SPLINE))) {
            HSD_DObj* d;
            for (d = j->u.dobj; d; d = d->next) {
                HSD_PObj* po;
                t->dobjs++;
                if (d->mobj) { t->mobjs++; if (d->mobj->tobj) t->tobjs++; }
                for (po = d->pobj; po; po = po->next) t->pobjs++;
            }
        }
        if (!(j->flags & JOBJ_INSTANCE)) tally_tree(j->child, t);   /* an instance's child is another joint tree (shared), not its own */
    }
}

/* the same allocator setup HSD_InitComponent -> HSD_ObjInit performs, without the SDK init around it */
static void hsd_init_once(void)
{
    static int inited;
    if (inited) return;
    HSD_SetHeap(1);
    HSD_ListInitAllocData();
    HSD_AObjInitAllocData();
    HSD_FObjInitAllocData();
    HSD_IDInitAllocData();
    HSD_VecInitAllocData();
    HSD_MtxInitAllocData();
    HSD_RObjInitAllocData();
    HSD_IDSetup();
    inited = 1;
}

static void part_c(SceneData* sd)
{
    JTally t = { 0 };
    HSD_JObj* root;
    int i, sets = 0;

    hsd_init_once();
    /* what model_build_joints does with scene_data */
    root = HSD_JObjAlloc();
    for (i = 0; sd->models[i] != NULL; i++) HSD_JObjAddChild(root, HSD_JObjLoadJoint(sd->models[i]->joint));
    tally_tree(root->child, &t);
    printf("  Part C: HSD_JObjLoadJoint on the converted tree built %d JObj, %d DObj, %d MObj (%d with textures), %d PObj\n",
           t.jobjs, t.dobjs, t.mobjs, t.tobjs, t.pobjs);
    /* attach animation set 0 and step it (keyframe streams are read as raw bytes by fobj.c) */
    if (sd->models[0]->anim && sd->models[0]->anim[0]) {
        JTally t2 = { 0 };
        HSD_JObjAddAnimAll(root, sd->models[0]->anim[0], NULL, NULL);
        HSD_JObjReqAnimAll(root, 0.0f);
        for (i = 0; i < 12; i++) HSD_JObjAnimAll(root);
        tally_tree(root->child, &t2);
        for (i = 0; sd->models[0]->anim[i]; i++) sets++;
        printf("  Part C: %d animation sets; after attaching set 0 and stepping 12 frames the pose sum went %.4f -> %.4f (%s)\n",
               sets, t.pose_sum, t2.pose_sum, t2.pose_sum != t.pose_sum ? "joints moved" : "no change");
    }
}

/* Quiet version of Part C for every archive: 1 = loaded, animated and the pose changed. */
static int load_check(SceneData* sd, int* jobjs_out)
{
    JTally t = { 0 }, t2 = { 0 };
    HSD_JObj* root;
    int i;
    *jobjs_out = 0;
    if (sd->models == NULL || sd->models[0] == NULL) return 3;   /* no model sets (camera/lights only) */
    root = HSD_JObjAlloc();
    for (i = 0; sd->models[i] != NULL; i++) HSD_JObjAddChild(root, HSD_JObjLoadJoint(sd->models[i]->joint));
    tally_tree(root->child, &t);
    *jobjs_out = t.jobjs;
    if (sd->models[0]->anim && sd->models[0]->anim[0]) {
        HSD_JObjAddAnimAll(root, sd->models[0]->anim[0], NULL, NULL);
        HSD_JObjReqAnimAll(root, 0.0f);
        for (i = 0; i < 12; i++) HSD_JObjAnimAll(root);
        tally_tree(root->child, &t2);
        return t2.pose_sum != t.pose_sum;
    }
    return 2;   /* no animation set 0 */
}

/* ---- Part B: type-description conversion ------------------------------------------ */
typedef struct Totals {
    uint64_t relocs, explained, objects, host_bytes, unrel, relscalar, untyped, twice, blobs, blob_bytes, data_bytes, file_bytes;
    uint64_t digest;
    int archives, no_root, loaded, animated, no_anim, no_models, jobjs;
} Totals;

/* ---- vertex array extents (DAT_EXTENT) -------------------------------------------- */
/*
 * Aurora's GXSetArray needs the size of each vertex array and HSD does not store it: the converter records, for every
 * `vertex` pointer, the distance to the next thing the archive points at (dat_blob_extent). This checks that against what
 * the display lists actually index: for every PObj, walk its display list, find the highest index used per indexed
 * attribute and require (index + 1) * stride <= extent.
 */
typedef struct ExtStats { int pobjs, skipped, arrays, no_extent, short_extent, checked, shown; } ExtStats;
static ExtStats g_ext;
static const uint8_t* g_dbg_data;
static int g_check_extents;

static int direct_size(const HSD_VtxDescList* v)
{
    static const int comp[5] = { 1, 1, 2, 2, 4 };   /* GX_U8 GX_S8 GX_U16 GX_S16 GX_F32 */
    if (v->attr >= GX_VA_PNMTXIDX && v->attr <= GX_VA_TEX7MTXIDX) return 1;
    switch (v->attr) {
    case GX_VA_POS: return (v->comp_cnt == GX_POS_XY ? 2 : 3) * comp[v->comp_type];
    case GX_VA_NRM: return v->comp_cnt == GX_NRM_XYZ ? 3 * comp[v->comp_type] : -1;
    case GX_VA_CLR0: case GX_VA_CLR1: {
        static const int clr[6] = { 2, 3, 4, 2, 3, 4 };   /* RGB565 RGB8 RGBX8 RGBA4 RGBA6 RGBA8 */
        return v->comp_type <= GX_RGBA8 ? clr[v->comp_type] : -1;
    }
    default:
        if (v->attr >= GX_VA_TEX0 && v->attr <= GX_VA_TEX7) return (v->comp_cnt == GX_TEX_S ? 1 : 2) * comp[v->comp_type];
        return -1;
    }
}

static void check_pobj(const HSD_PObjDesc* po)
{
    const HSD_VtxDescList* by_attr[32] = { 0 };
    uint32_t max_idx[32] = { 0 };
    int seen[32] = { 0 };
    const HSD_VtxDescList* v;
    const uint8_t* d = (const uint8_t*)po->display;
    size_t pos = 0, len = (size_t)po->n_display << 5;
    int a, ai, ok = 1;

    g_ext.pobjs++;
    if (!po->verts) { g_ext.skipped++; return; }
    for (v = po->verts; v->attr != GX_VA_NULL; v++) {
        if (v->attr >= 32) { ok = 0; break; }
        by_attr[v->attr] = v;
        if (v->attr_type == GX_INDEX8 || v->attr_type == GX_INDEX16) {
            g_ext.arrays++;
            if (dat_blob_extent(v->vertex) == 0) g_ext.no_extent++;
        } else if (v->attr_type == GX_DIRECT && direct_size(v) < 0) ok = 0;
    }
    if (!ok || !d) { g_ext.skipped++; return; }
    while (pos < len) {
        uint8_t op = d[pos];
        unsigned n, i;
        if (op == 0) { pos++; continue; }
        if ((op & 0x80) == 0 || (op & 0xF8) == 0xC0 || pos + 3 > len) break;
        n = (unsigned)d[pos + 1] << 8 | d[pos + 2];
        pos += 3;
        for (i = 0; i < n; i++) {
            for (ai = 0; ai < 22; ai++) {
                /* the order a vertex is stored in: matrix indices, POS, NBT (in the place of NRM), NRM, CLR0, CLR1, TEX0-7 */
                static const int order[22] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 25, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20 };
                const HSD_VtxDescList* e = by_attr[order[ai]];
                int a = order[ai];
                uint32_t idx;
                if (!e || e->attr_type == GX_NONE) continue;
                if (e->attr_type == GX_DIRECT) { pos += (size_t)direct_size(e); continue; }
                if (e->attr_type == GX_INDEX8) { idx = d[pos]; pos += 1; }
                else { idx = (uint32_t)d[pos] << 8 | d[pos + 1]; pos += 2; }
                seen[a] = 1;
                if (idx > max_idx[a]) max_idx[a] = idx;
            }
            if (pos > len) { g_ext.skipped++; return; }
        }
    }
    for (a = 0; a < 32; a++) {
        size_t ext;
        if (!by_attr[a] || !seen[a] || by_attr[a]->stride == 0) continue;
        ext = dat_blob_extent(by_attr[a]->vertex);
        g_ext.checked++;
        if (ext && (size_t)(max_idx[a] + 1) * by_attr[a]->stride > ext) {
            g_ext.short_extent++;
            if (g_ext.shown++ < 5)
                printf("    extent too short (%s archive at 0x%zX, record %d, vertex data +0x%zX): attr %d stride %u max index %u needs %zu bytes, extent is %zu\n", g_cur_file, g_cur_off, g_cur, (size_t)((const uint8_t*)by_attr[a]->vertex - g_dbg_data),
                       a, (unsigned)by_attr[a]->stride, (unsigned)max_idx[a], (size_t)(max_idx[a] + 1) * by_attr[a]->stride, ext);
        }
    }
}

static void check_joint_tree(const HSD_Joint* j)
{
    for (; j; j = j->next) {
        if (!(j->flags & (JOBJ_PTCL | JOBJ_SPLINE))) {
            const HSD_DObjDesc* d;
            for (d = j->u.dobjdesc; d; d = d->next) {
                const HSD_PObjDesc* po;
                for (po = d->pobjdesc; po; po = po->next) check_pobj(po);
            }
        }
        if (!(j->flags & JOBJ_INSTANCE)) check_joint_tree(j->child);
    }
}

static void check_extents(const SceneData* sd)
{
    int i;
    if (!sd->models) return;
    for (i = 0; sd->models[i]; i++) check_joint_tree(sd->models[i]->joint);
}

static void print_tally(const char* name, uint32_t count, uint32_t bytes, void* user)
{
    (void)user;
    printf("      %-22s %6u structs %8u bytes\n", name, count, bytes);
}

/* aggregate of the per-type tallies over all archives */
typedef struct Agg { char name[40]; uint64_t count, bytes; int archives; } Agg;
static Agg g_agg[64];
static int g_nagg;
static void add_tally(const char* name, uint32_t count, uint32_t bytes, void* user)
{
    int i;
    (void)user;
    if (!strcmp(name, "HSD_ShapeSetDesc")) {
        printf("    [shape sets] %u in %s archive at 0x%zX (record %d)\n", count, g_cur_file, g_cur_off, g_cur);
    }
    for (i = 0; i < g_nagg; i++) if (!strcmp(g_agg[i].name, name)) break;
    if (i == g_nagg && g_nagg < 64) { snprintf(g_agg[g_nagg].name, sizeof(g_agg[0].name), "%s", name); g_nagg++; }
    if (i < 64) { g_agg[i].count += count; g_agg[i].bytes += bytes; g_agg[i].archives++; }
}

static int g_load = 1;
static int g_tpl;
static int g_full_scene;   /* obsolete: scene_data is always converted in full (SceneData has all four roots since 2026-10-08) */

static void convert_one(uint8_t* raw, size_t size, int verbose, Totals* t)
{
    DatCtx* ctx = dat_open(raw, size, sizeof(void*) == 4);
    uint32_t root;
    void* sd;
    const DatStats* st;

    if (!ctx) { printf("  dat_open failed\n"); return; }
    root = dat_public(ctx, "scene_data");
    if (root == 0xFFFFFFFFu) { t->no_root++; dat_close(ctx); return; }
    sd = dat_convert_root(ctx, &T_SceneData, root);
    st = dat_stats(ctx);
    t->archives++;
    t->relocs += st->reloc_total; t->explained += st->reloc_explained; t->objects += st->objects; t->host_bytes += st->host_bytes;
    t->unrel += st->unrelocated_ptr; t->relscalar += st->relocated_scalar; t->untyped += st->untyped_ptr;
    t->twice += st->reached_twice_as_different_type; t->blobs += st->blobs; t->blob_bytes += st->blob_bytes_known;
    {
        uint64_t dg = dat_digest(ctx);
        t->digest = t->digest * 1099511628211ull ^ dg;
    }
    g_dbg_data = dat_data(ctx);
    if (g_check_extents) check_extents((const SceneData*)sd);
    if (!verbose) {
        dat_type_tally(ctx, add_tally, NULL);
        if (g_load) {
            int nj = 0, r;
            hsd_init_once();
            r = load_check((SceneData*)sd, &nj);
            t->loaded++; t->jobjs += nj;
            if (r == 1) t->animated++; else if (r == 2) t->no_anim++; else if (r == 3) t->no_models++;
        }
    }
    t->data_bytes += dat_data_size(ctx); t->file_bytes += rd_be32(raw);
    if (verbose) {
        uint32_t un[2048];
        uint32_t n = dat_unexplained(ctx, un, 2048), i;
        printf("  scene_data converted at %p (root offset 0x%X)\n", sd, root);
        printf("  relocations: %u total, %u explained (%.2f%%), %u unexplained\n", st->reloc_total, st->reloc_explained,
               100.0 * st->reloc_explained / (st->reloc_total ? st->reloc_total : 1), n);
        printf("  converted structs: %u, host bytes allocated: %llu (data section %u bytes)\n", st->objects, (unsigned long long)st->host_bytes, dat_data_size(ctx));
        printf("  blobs left in place: %u (%llu bytes with known extent)\n", st->blobs, (unsigned long long)st->blob_bytes_known);
        printf("  model checks: unrelocated pointer fields %u, relocated scalar fields %u, untyped pointers %u, reached as 2 types %u\n",
               st->unrelocated_ptr, st->relocated_scalar, st->untyped_ptr, st->reached_twice_as_different_type);
        printf("  converted structs by type:\n");
        dat_type_tally(ctx, print_tally, NULL);
        {
            /* Is the unexplained part reachable from what was converted? Entry points = explained pointer
               slots whose target is an unexplained relocation slot (or inside the 12 bytes before one). */
            const uint8_t* d = dat_data(ctx);
            uint32_t k, entries = 0, nrel = dat_reloc_count(ctx);
            for (k = 0; k < nrel; k++) {
                uint32_t slot = dat_reloc_at(ctx, k), tgt, w;
                if (dat_slot_explained(ctx, slot) != 1) continue;
                tgt = rd_be32(d + slot);
                for (w = 0; w < 0x14; w += 4)
                    if (tgt + w + 4 <= dat_data_size(ctx) && dat_slot_explained(ctx, tgt + w) == 0) {
                        if (entries < 4) {
                            uint32_t st0 = 0;
                            const char* ow = dat_owner_of(ctx, slot, &st0);
                            printf("    entry: slot 0x%X (in %s at 0x%X) -> 0x%X\n", slot, ow ? ow : "?", st0, tgt);
                        }
                        entries++;
                        break;
                    }
            }
            printf("  entry points from converted structs into the unexplained slots: %u (0 = they are not reachable from scene_data)\n", entries);
        }
        {
            /* unexplained slots as runs (gap <= 0x20 bytes) with the owning converted struct, if any */
            uint32_t run_start = 0, run_n = 0, last = 0, runs = 0;
            for (i = 0; i <= n && i < 2048; i++) {
                int end = (i == n || i == 2048);
                if (!end && run_n && un[i] - last <= 0x20) { last = un[i]; run_n++; continue; }
                if (run_n && runs++ < 12) {
                    uint32_t st0 = 0;
                    const char* ow = dat_owner_of(ctx, run_start, &st0);
                    printf("    unexplained run at 0x%X: %u slots up to 0x%X, first slot %s\n", run_start, run_n, last,
                           ow ? ow : "outside every converted struct");
                }
                if (!end) { run_start = un[i]; last = un[i]; run_n = 1; }
            }
            printf("    (%u runs)\n", runs);
        }
    }
    if (verbose && g_load) part_c((SceneData*)sd);
    dat_close(ctx);
}

/* Archives packed in a Model/*.MRG container: found by header plausibility at 0x20 alignment (the game cuts
   them with offset tables in the DOL). */
static int scan_mrg(const char* path, Totals* t)
{
    FILE* f = fopen(path, "rb");
    uint8_t* d;
    long len;
    size_t p = 0;
    int n = 0;

    if (!f) return -1;
    fseek(f, 0, SEEK_END); len = ftell(f); fseek(f, 0, SEEK_SET);
    if (len < 0x40) { fclose(f); return 0; }
    d = (uint8_t*)malloc((size_t)len + 64);
    if (fread(d, 1, (size_t)len, f) != (size_t)len) { fclose(f); free(d); return -1; }
    fclose(f);
    while (p + 0x20 <= (size_t)len) {
        uint32_t fs = rd_be32(d + p), ds = rd_be32(d + p + 4), nr = rd_be32(d + p + 8), np = rd_be32(d + p + 12), ne = rd_be32(d + p + 16);
        int pad_zero = rd_be32(d + p + 20) == 0 && rd_be32(d + p + 24) == 0 && rd_be32(d + p + 28) == 0;
        if (fs >= 0x40 && fs <= (size_t)len - p && (uint64_t)ds + 0x20 <= fs && np >= 1 && np <= 64 && ne < 64 && pad_zero &&
            (uint64_t)nr * 4 + (uint64_t)np * 8 + ds + 0x20 <= fs) {
            g_cur = n; g_cur_file = path; g_cur_off = p;
            convert_one(d + p, fs, 0, t);
            n++;
            p += (fs + 0x1F) & ~(size_t)0x1F;
        } else {
            p += 0x20;
        }
    }
    free(d);
    return n;
}

/* ---- TPL files (Texture/*.MRG): the descriptors of TplPalette, converted in flat mode -------------------- */
typedef struct TplTotals { int files, palettes, images, cluts, bad_image, bad_clut, unpacked_set; uint64_t digest; } TplTotals;

static void tpl_one(uint8_t* buf, size_t size, TplTotals* t)
{
    DatCtx* ctx = dat_open_flat(buf, size);
    const TplPalette* pal;
    uint32_t i;

    if (!ctx) return;
    pal = (const TplPalette*)dat_convert_root(ctx, &T_TplPalette, 0);
    t->palettes++;
    for (i = 0; pal && pal->descriptors && i < pal->count; i++) {
        const TplDescriptor* d = &pal->descriptors[i];
        if (d->image) {
            const TplImage* im = d->image;
            uint32_t need = dat_GXGetTexBufferSize(im->width, im->height, im->format, im->min_lod != im->max_lod, (uint8_t)(im->max_lod + 1));
            const uint8_t* data = (const uint8_t*)im->data;
            t->images++;
            if (im->unpacked) t->unpacked_set++;
            if (!data || data < buf || data + need > buf + size) t->bad_image++;
        }
        if (d->clut) {
            const TplClut* cl = d->clut;
            const uint8_t* data = (const uint8_t*)cl->data;
            t->cluts++;
            if (!data || data < buf || data + cl->entries * 2u > buf + size) t->bad_clut++;
        }
    }
    t->digest = t->digest * 1099511628211ull ^ dat_digest(ctx);
    dat_close(ctx);
}

static void tpl_scan(const char* path, TplTotals* t)
{
    FILE* f = fopen(path, "rb");
    uint8_t* d;
    long len;
    size_t p, starts[4096], n = 0, k;

    if (!f) return;
    fseek(f, 0, SEEK_END); len = ftell(f); fseek(f, 0, SEEK_SET);
    d = (uint8_t*)malloc((size_t)len + 64);
    if (fread(d, 1, (size_t)len, f) != (size_t)len) { fclose(f); free(d); return; }
    fclose(f);
    for (p = 0; p + 12 <= (size_t)len && n < 4096; p += 0x20) {
        uint32_t count, doff;
        if (rd_be32(d + p) != TPL_MAGIC) continue;
        count = rd_be32(d + p + 4); doff = rd_be32(d + p + 8);
        if (count >= 1 && count <= 4096 && doff >= 0xC && (uint64_t)doff + (uint64_t)count * 8 <= (size_t)len - p) starts[n++] = p;
    }
    for (k = 0; k < n; k++) {
        size_t end = k + 1 < n ? starts[k + 1] : (size_t)len;
        tpl_one(d + starts[k], end - starts[k], t);
    }
    t->files++;
    free(d);
}

int main(int argc, char** argv)
{
    const char* files = NULL;
    int record = 0, all = 0, stock = 1, scan_models = 0, i;
    const char* one_file = NULL;
    size_t one_off = 0;
    char path[1024];
    size_t size;
    uint8_t* raw;

    setvbuf(stdout, NULL, _IONBF, 0);   /* keep output ordered when a later step crashes */
#ifdef _WIN32
    SetUnhandledExceptionFilter(crash_filter);
#endif
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--files") && i + 1 < argc) files = argv[++i];
        else if (!strcmp(argv[i], "--record") && i + 1 < argc) record = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--all")) all = 1;
        else if (!strcmp(argv[i], "--no-stock")) stock = 0;
        else if (!strcmp(argv[i], "--no-load")) g_load = 0;
        else if (!strcmp(argv[i], "--check-extents")) g_check_extents = 1;
        else if (!strcmp(argv[i], "--tpl")) g_tpl = 1;
        else if (!strcmp(argv[i], "--full-scene")) g_full_scene = 1;
        else if (!strcmp(argv[i], "--scan-models")) scan_models = 1;
        else if (!strcmp(argv[i], "--one") && i + 2 < argc) { one_file = argv[++i]; one_off = (size_t)strtoul(argv[++i], NULL, 16); }
    }
    if (!files) { fprintf(stderr, "usage: archive_test --files <orig/GYFEA4/files> [--record N] [--all] [--no-stock]\n"); return 2; }
    snprintf(path, sizeof(path), "%s/Model/MONSTER.MRG", files);

    if (one_file) {
        /* one archive of a container, verbose (for debugging a single failure) */
        FILE* f = fopen(one_file, "rb");
        uint8_t* d;
        long len;
        if (!f) return 1;
        fseek(f, 0, SEEK_END); len = ftell(f); fseek(f, 0, SEEK_SET);
        d = (uint8_t*)malloc((size_t)len + 64);
        if (fread(d, 1, (size_t)len, f) != (size_t)len) return 1;
        fclose(f);
        g_cur_file = one_file; g_cur_off = one_off;
        printf("pointer width %zu bytes\n", sizeof(void*));
        convert_one(d + one_off, rd_be32(d + one_off), 1, &(Totals){ 0 });
        return 0;
    }

    printf("pointer width %zu bytes, host is little-endian\n", sizeof(void*));
    printf("selfcheck of the type descriptions against this build's struct layouts:\n");
    {
        int bad = dat_selfcheck(dat_all_types, dat_all_types_count, 0);
        printf("  %d types, %d mismatches%s\n", dat_all_types_count, bad,
               sizeof(void*) == 4 ? " (4-byte pointers: file offsets must equal offsetof)" : " (8-byte pointers: layouts legitimately differ, not checked)");
    }

    raw = read_record(path, record, &size);
    if (!raw) { fprintf(stderr, "cannot read %s\n", path); return 1; }
    if (stock) { part_a(raw); printf("\n"); }

    printf("Part B: type-description conversion of MONSTER.MRG record %d\n", record);
    convert_one(raw, size, 1, &(Totals){ 0 });
    free(raw);

    if (all) {
        Totals t;
        clock_t t0 = clock();
        memset(&t, 0, sizeof(t));
        for (i = 0; i < 187; i++) {
            raw = read_record(path, i, &size);
            if (!raw) break;
            g_cur = i;
            convert_one(raw, size, 0, &t);
            free(raw);
        }
        printf("\nAll %d records of MONSTER.MRG (%d without scene_data):\n", t.archives, t.no_root);
        printf("  relocations %llu, explained %llu (%.2f%%)\n", (unsigned long long)t.relocs, (unsigned long long)t.explained, 100.0 * t.explained / (t.relocs ? t.relocs : 1));
        printf("  converted structs %llu, host bytes %llu of %llu archive data bytes (%.1f%%)\n", (unsigned long long)t.objects,
               (unsigned long long)t.host_bytes, (unsigned long long)t.data_bytes, 100.0 * t.host_bytes / (t.data_bytes ? t.data_bytes : 1));
        printf("  blobs left in place %llu; model mismatches: unrelocated %llu, relocated-scalar %llu, untyped %llu, two-types %llu\n",
               (unsigned long long)t.blobs, (unsigned long long)t.unrel, (unsigned long long)t.relscalar, (unsigned long long)t.untyped, (unsigned long long)t.twice);
        printf("  digest of the converted structs (%s) 0x%016llX\n", sizeof(void*) == 4 ? "in place" : "host layout", (unsigned long long)t.digest);
        printf("  time %.2f s (conversion of all records, plus the HSD loads below)\n", (double)(clock() - t0) / CLOCKS_PER_SEC);
        if (g_load)
            printf("  HSD_JObjLoadJoint on the converted data: %d of %d archives loaded (%d JObjs), %d animated with set 0 (pose changed), %d without a set 0\n",
                   t.loaded, t.archives, t.jobjs, t.animated, t.no_anim);
        printf("  structs converted, by type, over all archives:\n");
        for (i = 0; i < g_nagg; i++)
            printf("      %-22s %8llu structs in %3d archives\n", g_agg[i].name, (unsigned long long)g_agg[i].count, g_agg[i].archives);
    }

    if (scan_models) {
        static const char* groups[] = { "SCENE.MRG", NULL };
        Totals t;
        char name[64];
        int files_done = 0, total_found = 0, k, n;
        clock_t t0 = clock();
        memset(&t, 0, sizeof(t));
        g_nagg = 0;
        memset(g_agg, 0, sizeof(g_agg));
        for (k = 0; groups[k]; k++) {
            snprintf(path, sizeof(path), "%s/Model/%s", files, groups[k]);
            n = scan_mrg(path, &t);
            if (n > 0) { total_found += n; files_done++; printf("  %-14s %3d archives\n", groups[k], n); }
        }
        for (k = 0; k < 20; k++) {
            snprintf(name, sizeof(name), "BATTLE%02d.MRG", k);
            snprintf(path, sizeof(path), "%s/Model/%s", files, name);
            n = scan_mrg(path, &t);
            if (n > 0) { total_found += n; files_done++; printf("  %-14s %3d archives\n", name, n); }
        }
        for (k = 0; k < 30; k++) {
            snprintf(name, sizeof(name), "LOCAL%02d.MRG", k);
            snprintf(path, sizeof(path), "%s/Model/%s", files, name);
            n = scan_mrg(path, &t);
            if (n > 0) { total_found += n; files_done++; printf("  %-14s %3d archives\n", name, n); }
        }
        printf("\nStage and scene containers (SCENE, BATTLE00-19, LOCAL00-29): %d files, %d archives found, %d converted\n",
               files_done, total_found, t.archives);
        printf("  relocations %llu, explained %llu (%.2f%%)\n", (unsigned long long)t.relocs, (unsigned long long)t.explained,
               100.0 * t.explained / (t.relocs ? t.relocs : 1));
        printf("  model mismatches: unrelocated %llu, relocated-scalar %llu, untyped %llu, two-types %llu\n",
               (unsigned long long)t.unrel, (unsigned long long)t.relscalar, (unsigned long long)t.untyped, (unsigned long long)t.twice);
        if (g_load)
            printf("  HSD_JObjLoadJoint: %d loaded (%d JObjs), %d animated with set 0, %d no set 0, %d without model sets\n",
                   t.loaded, t.jobjs, t.animated, t.no_anim, t.no_models);
        printf("  digest of the converted structs (%s) 0x%016llX\n", sizeof(void*) == 4 ? "in place" : "host layout", (unsigned long long)t.digest);
        printf("  time %.2f s\n", (double)(clock() - t0) / CLOCKS_PER_SEC);
        printf("  structs converted, by type:\n");
        for (i = 0; i < g_nagg; i++)
            printf("      %-22s %8llu structs in %3d archives\n", g_agg[i].name, (unsigned long long)g_agg[i].count, g_agg[i].archives);
    }

    if (g_check_extents)
        printf("\nVertex array extents over every PObj converted above: %d PObjs (%d skipped: direct data this check cannot size), %d indexed arrays, %d without a recorded extent,\n"
               "  %d attribute arrays checked against their display lists, %d too short\n",
               g_ext.pobjs, g_ext.skipped, g_ext.arrays, g_ext.no_extent, g_ext.checked, g_ext.short_extent);

    if (g_tpl) {
        static const char* names[] = { "SYSTEM", "PICTURE", "MINIMAP", "EVENT", "EFFECT", "GENERAL", "BASE", NULL };
        TplTotals tt;
        int k;
        memset(&tt, 0, sizeof(tt));
        for (k = 0; names[k]; k++) {
            snprintf(path, sizeof(path), "%s/Texture/%s.MRG", files, names[k]);
            tpl_scan(path, &tt);
        }
        printf("\nTPL files in Texture/*.MRG (flat mode, TplPalette descriptors): %d containers, %d palettes, %d images, %d with a palette (CLUT)\n", tt.files, tt.palettes, tt.images, tt.cluts);
        printf("  image data outside its TPL or past its end: %d, CLUT data: %d; images with `unpacked` already set on disc: %d\n", tt.bad_image, tt.bad_clut, tt.unpacked_set);
        printf("  digest of the converted structs (%s) 0x%016llX\n", sizeof(void*) == 4 ? "in place" : "host layout", (unsigned long long)tt.digest);
    }
    return 0;
}
