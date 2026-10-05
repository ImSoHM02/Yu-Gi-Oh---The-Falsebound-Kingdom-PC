/*
 * Host test: load HSD model archives from the user's extracted disc on a PC.
 *
 *   archive_test --files <orig/GYFEA4/files> [--record N] [--all] [--no-stock] [--no-load]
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

#include "dat_convert.h"
#include "dat_hsd_types.h"

#undef snprintf   /* the decomp prelude renames it (unit_8009C110.c declares its own); this file wants libc's */

/* archive.c reports through OSReport. */
void OSReport(const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    printf("    [OSReport] ");
    vprintf(fmt, ap);
    va_end(ap);
}

#ifdef _WIN32
#include <windows.h>
/* Crash report: faulting address and return addresses relative to the image base (feed them to llvm-symbolizer). */
static LONG WINAPI crash_filter(EXCEPTION_POINTERS* ep)
{
    void* frames[24];
    USHORT n, i;
    uintptr_t base = (uintptr_t)GetModuleHandleA(NULL);
    printf("  CRASH: exception 0x%08lX at +0x%llX", ep->ExceptionRecord->ExceptionCode,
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

    /* A1: exactly what fn_8009AF68 does: size = min(request size, *(u32*)file), then parse. */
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
        tally_tree(j->child, t);
    }
}

#define TRACE(x) printf("  trace: %s\n", x)
static void part_c(SceneData* sd)
{
    static int inited;
    JTally t = { 0 };
    HSD_JObj* root;
    int i, sets = 0;

    if (!inited) {
        TRACE("HSD_SetHeap(1);");
        HSD_SetHeap(1);
        TRACE("HSD_ListInitAllocData();");
        HSD_ListInitAllocData();
        TRACE("HSD_AObjInitAllocData();");
        HSD_AObjInitAllocData();
        TRACE("HSD_FObjInitAllocData();");
        HSD_FObjInitAllocData();
        TRACE("HSD_IDInitAllocData();");
        HSD_IDInitAllocData();
        TRACE("HSD_VecInitAllocData();");
        HSD_VecInitAllocData();
        TRACE("HSD_MtxInitAllocData();");
        HSD_MtxInitAllocData();
        TRACE("HSD_RObjInitAllocData();");
        HSD_RObjInitAllocData();
        TRACE("HSD_IDSetup();");
        HSD_IDSetup();
        inited = 1;
    }
    /* what fn_8009AE68 does with scene_data */
    TRACE("HSD_JObjAlloc");
    root = HSD_JObjAlloc();
    TRACE("load joints");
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

/* ---- Part B: type-description conversion ------------------------------------------ */
typedef struct Totals {
    uint64_t relocs, explained, objects, host_bytes, unrel, relscalar, untyped, twice, blobs, blob_bytes, data_bytes, file_bytes;
    int archives, no_root;
} Totals;

static void print_tally(const char* name, uint32_t count, uint32_t bytes, void* user)
{
    (void)user;
    printf("      %-22s %6u structs %8u bytes\n", name, count, bytes);
}

static int g_load = 1;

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

int main(int argc, char** argv)
{
    const char* files = NULL;
    int record = 0, all = 0, stock = 1, i;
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
    }
    if (!files) { fprintf(stderr, "usage: archive_test --files <orig/GYFEA4/files> [--record N] [--all] [--no-stock]\n"); return 2; }
    snprintf(path, sizeof(path), "%s/Model/MONSTER.MRG", files);

    printf("pointer width %zu bytes, host is little-endian\n", sizeof(void*));
    printf("selfcheck of the type descriptions against this build's struct layouts:\n");
    {
        int bad = dat_selfcheck(dat_hsd_all_types, dat_hsd_all_types_count, 0);
        printf("  %d types, %d mismatches%s\n", dat_hsd_all_types_count, bad,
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
            convert_one(raw, size, 0, &t);
            free(raw);
        }
        printf("\nAll %d records of MONSTER.MRG (%d without scene_data):\n", t.archives, t.no_root);
        printf("  relocations %llu, explained %llu (%.2f%%)\n", (unsigned long long)t.relocs, (unsigned long long)t.explained, 100.0 * t.explained / (t.relocs ? t.relocs : 1));
        printf("  converted structs %llu, host bytes %llu of %llu archive data bytes (%.1f%%)\n", (unsigned long long)t.objects,
               (unsigned long long)t.host_bytes, (unsigned long long)t.data_bytes, 100.0 * t.host_bytes / (t.data_bytes ? t.data_bytes : 1));
        printf("  blobs left in place %llu; model mismatches: unrelocated %llu, relocated-scalar %llu, untyped %llu, two-types %llu\n",
               (unsigned long long)t.blobs, (unsigned long long)t.unrel, (unsigned long long)t.relscalar, (unsigned long long)t.untyped, (unsigned long long)t.twice);
        printf("  time %.2f s\n", (double)(clock() - t0) / CLOCKS_PER_SEC);
    }
    return 0;
}
