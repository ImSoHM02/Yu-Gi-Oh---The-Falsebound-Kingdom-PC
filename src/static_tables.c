/*
 * Host-layout copies of the two static tables the decomp keeps as plain u32 words (src/game/card_tables.c):
 * the arena records (ArenaDef[20], .rodata 0x8015B230, 0x990 bytes each) and the stage records
 * (StageDef[30], .rodata 0x80167170, 0x7A0 bytes each). port/docs/lighting.md has the story.
 *
 * Their layout was never recovered, so card_tables.c defines them as `const u32 name[]` holding the console's
 * big-endian words as numbers (0x2BC0 for the bytes 00 00 2B C0). The game reads them through the overlay structs
 * of include/game/model.h (ModelPlacement, ArenaEnv in effect.c, StageRec in unit_800060C8.c, ArenaDef): u8, u16,
 * s16, u32 and f32 members at their byte offsets. On a little-endian host the byte order inside every word is
 * reversed, so a placement's visibility flags, a light's type, colour and position, the fog and the camera
 * paths all came out wrong: the arena and the map ground were never drawn and the lights were garbage.
 *
 * Per the user's decision of 2026-10-07 (typed fields are byte-swapped once at load, no accessors in game code)
 * the image is rebuilt in host layout once before the game starts: the big-endian bytes are restored from the
 * words and every multi-byte member is swapped in place, field by field (offsets from model.h and the readers of
 * ArenaEnv/ArenaLight). Single bytes (flags, colours, padding) stay where they are. card_data_host.c redirects
 * the two table names of card_data.c's accessors (fn_800A5900, fn_800A592C) to these arrays.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <dolphin/types.h>

#define ARENA_COUNT 20
#define ARENA_SIZE 0x990
#define STAGE_COUNT 30
#define STAGE_SIZE 0x7A0
#define STAGE_VALID 27 /* records that are stages */

/* The decomp's definitions (src/game/card_tables.c): the console's big-endian words as numbers. */
extern const u32 lbl_8015B230[ARENA_COUNT * ARENA_SIZE / 4];
extern const u32 lbl_80167170[14580];

/* The host-layout copies. Defined without const here and declared `const u32[]` by the decomp's header. The stage table
 * is 14580 words in the DOL: 27 stage records and 5616 bytes of something else before the monster table; fn_800A5900
 * accepts ids up to 29, so the array is padded to 30 records (zero after the 27th). */
uint32_t port_arena_words[ARENA_COUNT * ARENA_SIZE / 4];
uint32_t port_stage_words[STAGE_COUNT * STAGE_SIZE / 4];

static int s_done;

static void sw16(uint8_t* p)
{
    uint8_t t = p[0];

    p[0] = p[1];
    p[1] = t;
}

static void sw32(uint8_t* p)
{
    uint8_t t;

    t = p[0];
    p[0] = p[3];
    p[3] = t;
    t = p[1];
    p[1] = p[2];
    p[2] = t;
}

static void sw32n(uint8_t* p, int n)
{
    int i;

    for (i = 0; i < n; i++) {
        sw32(p + 4 * i);
    }
}

/* Restores the console's byte image (the words are big-endian numbers) into `dst`. */
static void restore_bytes(uint8_t* dst, const u32* words, size_t count)
{
    size_t i;

    for (i = 0; i < count; i++) {
        u32 v = words[i];

        dst[4 * i + 0] = (uint8_t)(v >> 24);
        dst[4 * i + 1] = (uint8_t)(v >> 16);
        dst[4 * i + 2] = (uint8_t)(v >> 8);
        dst[4 * i + 3] = (uint8_t)v;
    }
}

/* ModelPlacement, 0x1C bytes: u16 model_id, s16 pos[3], s16 rot_deg[3], u8 flags_e, u8 flags_f, then three u32 joint masks
 * (one per story; the third and second are what model.h calls unk14, effect.c reads them as ((u32*)&joint_mask)[story]). */
static void conv_placement(uint8_t* p)
{
    int i;

    for (i = 0; i < 7; i++) {
        sw16(p + 2 * i);
    }
    sw32n(p + 0x10, 3);
}

/* One story of an environment, 0x1D0 bytes: u8 fog_type, GXColor, pad[3], f32 fog_start, fog_end, then eight lights of 0x38
 * bytes (u8 flags, GXColor, pad[3], then 12 four-byte values: pos, interest, and the description in 24 bytes whose members
 * are f32 or u32 for every light type). */
static void conv_env(uint8_t* e)
{
    int l;

    sw32n(e + 8, 2);
    for (l = 0; l < 8; l++) {
        sw32n(e + 0x10 + l * 0x38 + 8, 12);
    }
}

/* ModelPlacement[20] and the three environment stories: the common start of StageDef and ArenaDef (0x230 + 0x570 bytes). */
static void conv_scenery(uint8_t* r)
{
    int i;

    for (i = 0; i < 20; i++) {
        conv_placement(r + i * 0x1C);
    }
    for (i = 0; i < 3; i++) {
        conv_env(r + 0x230 + i * 0x1D0);
    }
}

static void conv_arena(uint8_t* r)
{
    conv_scenery(r);
    sw32n(r + 0x7A0, 120); /* cam_pos_a[10][3], cam_pos_b[5], cam_pos_c[5]: Vec, 0x7A0..0x980 */
    sw16(r + 0x980);       /* cursor_mask[3], cursor_mask_b, cursor_mask_c, pad98A */
    sw16(r + 0x982);
    sw16(r + 0x984);
    sw16(r + 0x986);
    sw16(r + 0x988);
    sw16(r + 0x98A);
    sw32(r + 0x98C);       /* cam_max */
}

static void conv_stage(uint8_t* r)
{
    conv_scenery(r);
}

void port_static_tables_init(void)
{
    uint8_t* a = (uint8_t*)port_arena_words;
    uint8_t* s = (uint8_t*)port_stage_words;
    int i;

    if (s_done) {
        return;
    }
    s_done = 1;
    restore_bytes(a, lbl_8015B230, sizeof(port_arena_words) / 4);
    for (i = 0; i < ARENA_COUNT; i++) {
        conv_arena(a + i * ARENA_SIZE);
    }
    /* The first 27 records are stages (ids 0 to 26: the 26 maps of the disc and one more); what follows up to the monster table
     * (the rest of the 14580 words) is some other data, and fn_800A5900's bound of 30 is just loose, so the records after the
     * 27th stay zero (never read by the game; the selftest shows records 27 and 28 of the raw table are not scenery). */
    restore_bytes(s, lbl_80167170, STAGE_VALID * STAGE_SIZE / 4);
    for (i = 0; i < STAGE_VALID; i++) {
        conv_stage(s + i * STAGE_SIZE);
    }
}
