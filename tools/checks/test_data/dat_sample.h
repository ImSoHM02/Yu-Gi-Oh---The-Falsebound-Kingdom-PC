/*
 * A small header with every kind of annotation the descriptor generator understands,
 * for tools/checks/test_gen_dat_types.py. Plain C, no SDK.
 */
#ifndef DAT_SAMPLE_H
#define DAT_SAMPLE_H

#include <dat_macros.h>

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef short s16;
typedef float f32;

typedef struct SVec { f32 x, y, z; } SVec;
typedef struct SColor { u8 r, g, b, a; } SColor;

typedef struct SLeaf {
    u32 a;
    f32 b;
} SLeaf;

typedef struct SItem {
    u32 id;
    SLeaf* leaf DAT_ID;
} SItem;

typedef SLeaf* SLeafList DAT_TERMINATED(0);

typedef struct SCommon {
    char* name;
    u16 kind;
    u16 flags;
} SCommon;

typedef struct SExtraA {
    SCommon c;
    f32 x;
    f32 y;
} SExtraA;

typedef struct SExtraB {
    SCommon c;
    f32 x;
} SExtraB;

typedef union SUnion {
    SCommon common DAT_COMMON;
    SExtraA a DAT_IF(kind == 1 || kind == 2);
    SExtraB b DAT_IF(kind == 3);
} SUnion;

typedef struct SRoot SRoot;
struct SRoot {
    u32 count;
    s16 n;
    u8 mode;
    SColor tint;
    SVec pos;
    f32 m[3][2];
    SLeaf* leaves DAT_COUNT(count);
    SLeaf* one;
    SLeafList* lists DAT_COUNT(n);
    u8* raw DAT_COUNT(count * 4);
    u16* palette DAT_BLOB DAT_COUNT(n);
    void* vertices DAT_BLOB DAT_EXTENT;
    void* unknown;
    SLeaf* key DAT_ID;
    SUnion* u;
    char* label;
    SRoot* next;
    SItem* items DAT_TERMINATED_AT(id, 0);
    SLeaf** nulled DAT_TERMINATED(0);
    f32 (*rows)[4] DAT_COUNT(3);
    union SRoot_v {
        SLeaf* p DAT_IF(mode == 1);
        f32 f DAT_IF(mode == 2);
        u32 i DAT_IF(false);
    } v;
};

#endif
