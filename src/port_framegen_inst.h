/*
 * Frame generation: pairing of identical models (port/docs/frame-rate.md, "Identical models").
 *
 * port_framegen.c pairs a tick's matrix writes with the previous tick's by stream identity: a write is identified by what it
 * is (position or normal matrix, slot) and the draw that follows it (a hash of the draw command and its first vertex bytes).
 * Models drawn from the same data (three Blue-Eyes White Dragons in a team) give identical streams, so the identity does not
 * tell them apart. This file does: the matrix writes before one draw form a *block*; blocks with the same identity (draw hash
 * and the layout of their writes) form a *group* (one per mesh, with as many blocks as there are models); the blocks of a group
 * of this tick are matched with those of the previous tick by how little they moved (a minimum-cost assignment), consistently
 * for all the meshes of the same models (a *family*: groups whose blocks are drawn in the same rounds), and a match that is not
 * clear (another assignment nearly as good) is not interpolated.
 *
 * Pure code: no Aurora, no game; the self test and the offline tool (port_framegen_offline.c) call it directly.
 */
#ifndef PORT_FRAMEGEN_INST_H
#define PORT_FRAMEGEN_INST_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { KIND_POS, KIND_NRM, KIND_PROJ, KIND_COUNT };

#define FG_NO_BLK 0xFFFFFFFFu

/* One matrix write of a tick's command stream. */
typedef struct MatRec {
    uint32_t off;    /* offset of the first data word in the stream */
    uint32_t ctx;    /* hash of the draw that follows the write (or of the viewport for a projection) */
    uint16_t slot;   /* position / normal matrix index */
    uint16_t occ;    /* how many writes with the same (kind, slot, ctx) came before in the tick */
    uint8_t kind;
    uint8_t nwords;  /* data words */
    int32_t pair;    /* index of the same write in the previous tick, -1 */
    int32_t cand;    /* the flight recorder's copy of `pair` as it was found, before a jump, a cut or an unclear match took it away */
    uint8_t why;     /* flight recorder: why pair was taken away: 1 the motion looked like a jump, 2 the tick was a cut, 3 the tick was not interpolated,
                        4 identical models that could not be told apart */
    uint32_t blk;    /* number of the draw this write belongs to (FG_NO_BLK for a projection) */
    int32_t bi;      /* index of its block in FgBlocks, -1 for a projection */
    float v[12];     /* the values as the game wrote them */
} MatRec;

/* How a block was matched with the previous tick's (FgBlk.how). */
enum {
    FG_HOW_NONE = 0,      /* the only block of its identity in both ticks: paired as it always was (by identity) */
    FG_HOW_SAME = 1,      /* paired with the block drawn at the same place among the identical ones; the matrices did not change at all */
    FG_HOW_ORDER = 2,     /* paired with the block drawn at the same place, which is also the best match by motion */
    FG_HOW_MOTION = 3,    /* paired by motion: the draw order of the identical models changed between the ticks */
    FG_HOW_AMBIGUOUS = 4, /* another match is nearly as good: not paired, drawn as this tick has it (no interpolation) */
    FG_HOW_NEW = 5,       /* more blocks of this identity than before: this one has no partner */
    FG_HOW_WINDOW = 6,    /* a large group (more than FG_HUNG_MAX): the draw order's partner, checked against the blocks around its place */
};

typedef struct FgBlk {
    int32_t rfirst;      /* first entry of this block in FgBlocks.rec */
    int32_t count;       /* matrix writes in it */
    uint32_t ctx, layout;/* the identity: draw hash, and a hash of the (kind, slot, words) of its writes */
    int32_t grp;         /* its group */
    int32_t occ;         /* its position among the blocks of the group, in drawing order */
    int32_t epoch;       /* round of drawing (-1 when the group has one block) */
    /* the result of the matching (fg_match) */
    int32_t partner;     /* block of the previous tick it was matched with, -1 */
    int32_t dpartner;    /* the block of the previous tick at the same position among the identical ones (the draw order's choice), -1 */
    uint8_t how;         /* FG_HOW_* */
    uint8_t handled;     /* the matching decided this block (otherwise the identity pairing stands) */
    uint16_t pn;         /* blocks of this identity in the previous tick */
    float cost;          /* motion of the chosen match, summed over the meshes of the family (view-space units) */
    float alt;           /* cost of the best different match that involves this block (-1: none) */
} FgBlk;

typedef struct FgGrp {
    uint32_t ctx, layout;
    int32_t first;       /* first entry in FgBlocks.list: its blocks in drawing order */
    int32_t n;
    uint32_t sig;        /* hash of the rounds its blocks were drawn in: groups with the same signature belong to the same models */
} FgGrp;

typedef struct FgBlocks {
    FgBlk* blk;
    int nblk, cblk;
    FgGrp* grp;
    int ngrp, cgrp;
    int32_t* list;       /* blocks by group */
    int clist;
    int32_t* rec;        /* record indices by block (projections have no block) */
    int nrec, crec;
    int32_t* ht;         /* hash table: (ctx, layout) -> group */
    int hsize;
    int handled;         /* blocks the matching decided */
} FgBlocks;

void fg_blocks_free(FgBlocks* b);
/* Builds the blocks, groups and rounds of a tick from its matrix writes (in stream order; `blk` of each write must be set). Sets mats[].bi. */
void fg_blocks_build(FgBlocks* b, MatRec* mats, int n);

typedef struct FgMatchInfo {
    int families;        /* sets of identical models that were told apart */
    int blocks;          /* blocks decided */
    int same, order, motion, ambiguous, fresh, window;
} FgMatchInfo;

/*
 * Decides, for every block whose identity occurs more than once in either tick, which block of the previous tick it is. `cvals` is
 * NULL (the values as written) or 12 floats per write of `cm` (the writes taken back into the previous tick's view space, so that
 * the camera's own motion does not count as the models'). Results go into cb->blk[].partner/how/...; apply them with fg_apply.
 */
void fg_match(FgBlocks* cb, const MatRec* cm, const float* cvals, const FgBlocks* pb, const MatRec* pm, FgMatchInfo* info);
/*
 * Writes the decisions into the writes' pair/cand/why. `final` 0 pairs an ambiguous block by draw order (the camera estimate wants
 * every plausible pair); 1 leaves it unpaired with why = 4 (cand keeps the best match). Returns nothing; recount pairs afterwards.
 */
void fg_apply(const FgBlocks* cb, MatRec* cm, const FgBlocks* pb, const MatRec* pm, int final);

/* Parameters (defaults in the .c; the environment can set them in port_framegen.c's read_params). */
void fg_set_params(double amb_rel, double amb_abs, int window);

/* The assignment itself, for the self test: rows n_c, columns n_p (C row-major, n_c x n_p), minimum total cost over min(n_c, n_p) pairs.
 * partner[k] is the column of row k or -1. Returns the total. n_c and n_p at most FG_HUNG_MAX. */
#define FG_HUNG_MAX 64
double fg_assign(const double* C, int n_c, int n_p, int* partner);

#ifdef __cplusplus
}
#endif

#endif
