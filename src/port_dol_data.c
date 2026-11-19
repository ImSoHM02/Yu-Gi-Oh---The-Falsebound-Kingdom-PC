/*
 * The game's data tables and text from the disc image's own main.dol (port_dol_data.h, docs/dol-data.md).
 *
 * Every table is read at its GameCube address through the DOL's section table and turned into the game's host type member by member
 * (bit-fields from the top of a big-endian byte or halfword, as the console reads them). The executable has no copy of any of them
 * (release blocker R1): the self test checks the decode of the retail main.dol against the SHA-1 of its member values, and the readout
 * tells a changed table from the retail one by the SHA-1 of its bytes in main.dol (k_tab below; hashes, not data). The checks mirror the
 * ranges the toolkit's Text & Data tab accepts for each member (its own descriptors, toolkit/data), so an image the toolkit wrote
 * always passes; a value outside them can only come from another editor or a damaged file, and then the game does not start
 * (port_doldata_start_check) with the table and the reason in the message.
 */
#include "port_dol_data.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <game/card.h>
#include <game/card_data.h>
#include <game/marshal.h>
#include <game/scene_def.h>

#include "port_events.h"
#include "port_sha256.h"
#include "tpl_convert.h"

/* Aurora: the main.dol of the opened disc image (NULL before aurora_dvd_open). */
const u8* DVDGetDOLLocation(s32* out_size);

#define TEXT_INDEX_ADDR 0x800ECAA0u
#define TEXT_INDEX_COUNT (0x4ADC / 4) /* 4,791 messages */
#define TEXT_BLOB_ADDR 0x800F157Cu
#define TEXT_BLOB_UNITS (0x57940 / 2) /* 179,360 glyph codes: the region up to the font */
#define FONT_ADDR 0x80148EBCu
#define FONT_SIZE 0x10084u
#define MISSION_TOTAL (22 + 21 + 10)

/* ---- SHA-1 --------------------------------------------------------------------------------------------------------------------- */

static uint32_t rol(uint32_t v, int n)
{
    return (v << n) | (v >> (32 - n));
}

static void sha1_block(uint32_t h[5], const uint8_t* p)
{
    uint32_t w[80], a, b, c, d, e, t;
    int i;

    for (i = 0; i < 16; i++) {
        w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
    }
    for (i = 16; i < 80; i++) {
        w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }
    a = h[0];
    b = h[1];
    c = h[2];
    d = h[3];
    e = h[4];
    for (i = 0; i < 80; i++) {
        uint32_t f, k;

        if (i < 20) {
            f = (b & c) | (~b & d);
            k = 0x5A827999u;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1u;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDCu;
        } else {
            f = b ^ c ^ d;
            k = 0xCA62C1D6u;
        }
        t = rol(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = rol(b, 30);
        b = a;
        a = t;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
}

void port_sha1_init(PortSha1* c)
{
    static const uint32_t k_h[5] = { 0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u };

    memcpy(c->h, k_h, sizeof(k_h));
    c->total = 0;
    c->used = 0;
}

void port_sha1_update(PortSha1* c, const uint8_t* data, size_t n)
{
    c->total += n;
    if (c->used > 0) {
        size_t take = 64 - c->used < n ? 64 - c->used : n;

        memcpy(c->buf + c->used, data, take);
        c->used += take;
        data += take;
        n -= take;
        if (c->used < 64) {
            return;
        }
        sha1_block(c->h, c->buf);
        c->used = 0;
    }
    while (n >= 64) {
        sha1_block(c->h, data);
        data += 64;
        n -= 64;
    }
    memcpy(c->buf, data, n);
    c->used = n;
}

void port_sha1_final(PortSha1* c, char out[41])
{
    uint8_t tail[128];
    uint64_t bits = c->total * 8u;
    size_t tn, i;

    memset(tail, 0, sizeof(tail));
    memcpy(tail, c->buf, c->used);
    tail[c->used] = 0x80;
    tn = c->used + 1 + 8 <= 64 ? 64 : 128;
    for (i = 0; i < 8; i++) {
        tail[tn - 1 - i] = (uint8_t)(bits >> (8 * i));
    }
    for (i = 0; i < tn; i += 64) {
        sha1_block(c->h, tail + i);
    }
    for (i = 0; i < 20; i++) {
        snprintf(out + i * 2, 3, "%02x", (unsigned)(uint8_t)(c->h[i / 4] >> (24 - 8 * (i % 4))));
    }
    out[40] = '\0';
}

void port_sha1_hex(const uint8_t* data, size_t n, char out[41])
{
    PortSha1 c;

    port_sha1_init(&c);
    port_sha1_update(&c, data, n);
    port_sha1_final(&c, out);
}

/* ---- reading the DOL ----------------------------------------------------------------------------------------------------------- */

static unsigned be16(const uint8_t* p)
{
    return ((unsigned)p[0] << 8) | p[1];
}

static uint32_t be32(const uint8_t* p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

const uint8_t* port_dol_at(const uint8_t* dol, size_t size, uint32_t addr, uint32_t len)
{
    int i;

    if (dol == NULL || size < 0x100) {
        return NULL;
    }
    for (i = 0; i < 18; i++) {
        uint32_t off = be32(dol + i * 4), a = be32(dol + 0x48 + i * 4), n = be32(dol + 0x90 + i * 4);

        if (n != 0 && addr >= a && addr - a < n && len <= n - (addr - a) && (uint64_t)off + (addr - a) + len <= size) {
            return dol + off + (addr - a);
        }
    }
    return NULL;
}

static int fail(char* why, size_t n, const char* fmt, ...)
{
    va_list ap;

    if (why != NULL && n > 0 && why[0] == '\0') {
        va_start(ap, fmt);
        vsnprintf(why, n, fmt, ap);
        va_end(ap);
    }
    return 0;
}

static void swap16_at(uint8_t* p)
{
    uint16_t v = (uint16_t)be16(p);

    memcpy(p, &v, 2);
}

static void swap32_at(uint8_t* p)
{
    uint32_t v = be32(p);

    memcpy(p, &v, 4);
}

static int finite_f32(const void* p)
{
    float f;

    memcpy(&f, p, 4);
    return isfinite(f);
}

/* ---- the tables ---------------------------------------------------------------------------------------------------------------- */

/* The checks mirror the toolkit's accepted ranges (fk_data fields). */
static int lv_ok(int v) { return v <= MAX_LEVEL; }
static int fxmod_ok(unsigned v) { return v <= 310 || v == 0xFFF; }
static int unit_mon_ok(int v) { return v <= 0xB0 || v == 0xFF; }
static int unit_skill_ok(int v) { return v < SKILL_COUNT || v == 0xFF; }

static int dec_monster(const uint8_t* dol, size_t size, void* out, char* why, size_t n)
{
    const uint8_t* raw = port_dol_at(dol, size, 0x80175540u, MONSTER_COUNT * 0x3A);
    MonsterDef* t = (MonsterDef*)out;
    int i, k;

    if (raw == NULL) {
        return fail(why, n, "main.dol does not hold the monster table at 0x80175540");
    }
    memset(t, 0, sizeof(MonsterDef) * MONSTER_COUNT);
    for (i = 0; i < MONSTER_COUNT; i++) {
        const uint8_t* b = raw + i * 0x3A;
        MonsterDef* d = &t[i];

        d->class_id = b[0] >> 4;
        d->growth_class = b[0] & 0xF;
        d->slot_mask = b[1] >> 4;
        d->energy = b[1] & 0xF;
        d->move_kind = b[2] >> 4;
        d->speed = b[2] & 0xF;
        d->size_class = b[3];
        d->luck = b[4];
        d->initiative = b[5];
        d->aff[0] = b[6];
        d->aff[1] = b[7];
        d->aff[2] = b[8];
        d->unk9 = b[9];
        d->book_order = b[10];
        d->alpha_order = b[11];
        d->fxm.w.fx_module = be16(b + 0x0C) >> 4;
        d->fxm.w.unkC_lo = b[0x0D] & 0xF;
        d->base_hp = (u16)be16(b + 0x0E);
        d->base_atk = (u16)be16(b + 0x10);
        d->base_def = (u16)be16(b + 0x12);
        d->size_x = (u16)be16(b + 0x14);
        d->size_y = (u16)be16(b + 0x16);
        d->size_z = (u16)be16(b + 0x18);
        for (k = 0; k < 4; k++) {
            d->anim_win[k >> 1][k & 1] = (u16)be16(b + 0x1A + 2 * k);
        }
        d->battle_art.req_level = b[0x22];
        d->battle_art.kind = b[0x23];
        d->battle_art.value = (u16)be16(b + 0x24);
        d->special.req_level = b[0x26];
        d->special.target_kind = b[0x27];
        d->special.target_mode = b[0x28];
        d->special.eff_up = b[0x29];
        d->special.eff_val = (u16)be16(b + 0x2A);
        d->special.eff_val2 = (u16)be16(b + 0x2C);
        for (k = 0; k < 3; k++) {
            d->ability[k].req_level = b[0x2E + 4 * k];
            d->ability[k].kind = b[0x2F + 4 * k];
            d->ability[k].value = (u16)be16(b + 0x30 + 4 * k);
        }
        if (d->growth_class > 11 || d->energy > 12 || d->speed > 4) {
            return fail(why, n, "monster %d: growth class %u, energy %u or speed %u is out of range (0-11, 0-12, 0-4)", i, d->growth_class, d->energy,
                        d->speed);
        }
        if (!fxmod_ok(d->fxm.w.fx_module)) {
            return fail(why, n, "monster %d: special-attack module %u (0-310 or 4095)", i, d->fxm.w.fx_module);
        }
        if (d->base_hp > 9999 || d->base_atk > 9999 || d->base_def > 9999) {
            return fail(why, n, "monster %d: HP/ATK/DEF %u/%u/%u (at most 9999)", i, d->base_hp, d->base_atk, d->base_def);
        }
        if (!lv_ok(d->battle_art.req_level) || !lv_ok(d->special.req_level) || !lv_ok(d->ability[0].req_level) || !lv_ok(d->ability[1].req_level) ||
            !lv_ok(d->ability[2].req_level)) {
            return fail(why, n, "monster %d: a required level is above 99", i);
        }
    }
    return 1;
}

static int dec_card_number(const uint8_t* dol, size_t size, void* out, char* why, size_t n)
{
    const uint8_t* raw = port_dol_at(dol, size, 0x80179092u, 2 * 0xBC);
    u16* t = (u16*)out;
    int i;

    if (raw == NULL) {
        return fail(why, n, "main.dol does not hold the card numbers at 0x80179092");
    }
    for (i = 0; i < 0xBC; i++) {
        t[i] = (u16)be16(raw + 2 * i);
        if (i < MONSTER_COUNT && t[i] > 9999) {
            return fail(why, n, "monster %d: card number %u (at most 9999)", i, t[i]);
        }
    }
    return 1;
}

static int dec_marshal(const uint8_t* dol, size_t size, void* out, char* why, size_t n)
{
    const uint8_t* raw = port_dol_at(dol, size, 0x80177F9Eu, MARSHAL_COUNT * 0xA);
    MarshalDef* t = (MarshalDef*)out;
    int i;

    if (raw == NULL) {
        return fail(why, n, "main.dol does not hold the marshal table at 0x80177F9E");
    }
    memset(t, 0, sizeof(MarshalDef) * MARSHAL_COUNT);
    for (i = 0; i < MARSHAL_COUNT; i++) {
        const uint8_t* b = raw + i * 0xA;
        MarshalDef* d = &t[i];

        d->growth_class = b[0] >> 4;
        d->battle_power = b[0] & 0xF;
        d->life_power = b[1] >> 4;
        d->action_power = b[1] & 0xF;
        memcpy(d->aff, b + 2, 3);
        d->unk5 = b[5];
        d->ability_level = b[6];
        d->ability = b[7];
        d->unk8[0] = b[8];
        d->unk8[1] = b[9];
        if (d->growth_class > 9 || d->battle_power > 10 || d->life_power > 10 || d->action_power > 10) {
            return fail(why, n, "marshal %d: growth class %u or Battle-P, Life-P or Action-P (%u, %u, %u) is out of range (0-9, 0-10)", i, d->growth_class, d->battle_power, d->life_power,
                        d->action_power);
        }
    }
    return 1;
}

static int dec_skill(const uint8_t* dol, size_t size, void* out, char* why, size_t n)
{
    const uint8_t* raw = port_dol_at(dol, size, 0x801788BEu, SKILL_COUNT * 0xE);
    SkillDef* t = (SkillDef*)out;
    int i;

    if (raw == NULL) {
        return fail(why, n, "main.dol does not hold the skill card table at 0x801788BE");
    }
    memset(t, 0, sizeof(SkillDef) * SKILL_COUNT);
    for (i = 0; i < SKILL_COUNT; i++) {
        const uint8_t* b = raw + i * 0xE;
        SkillDef* d = &t[i];

        d->req_level = b[0];
        d->category = b[1] >> 4;
        d->target_mode = b[1] & 0xF;
        d->effect = b[2];
        d->sub_effect = b[3];
        d->value = (u16)be16(b + 4);
        d->value2 = (u16)be16(b + 6);
        d->start_stock = be16(b + 8) >> 15;
        d->price = be16(b + 8) & 0x7FFF;
        d->refill_price = be16(b + 0x0A) >> 3;
        d->max_uses = be16(b + 0x0A) & 7;
        d->fxm.w.fx_module = be16(b + 0x0C) >> 4;
        d->fxm.w.unkC_lo = b[0x0D] & 0xF;
        if (!fxmod_ok(d->fxm.w.fx_module)) {
            return fail(why, n, "skill card %d: effect module %u (0-310 or 4095)", i, d->fxm.w.fx_module);
        }
    }
    return 1;
}

/* plain tables: bytes, or big-endian u16 */
static int dec_plain(const uint8_t* dol, size_t size, uint32_t addr, uint32_t bytes, int u16s, void* out, const char* what, char* why, size_t n)
{
    const uint8_t* raw = port_dol_at(dol, size, addr, bytes);
    uint32_t i;

    if (raw == NULL) {
        return fail(why, n, "main.dol does not hold the %s at 0x%08X", what, addr);
    }
    if (!u16s) {
        memcpy(out, raw, bytes);
    } else {
        for (i = 0; i < bytes / 2; i++) {
            ((u16*)out)[i] = (u16)be16(raw + 2 * i);
        }
    }
    return 1;
}

static int dec_growth(const uint8_t* dol, size_t size, void* out, char* why, size_t n)
{
    return dec_plain(dol, size, 0x801782A0u, 5 * 240, 0, out, "monster growth table", why, n);
}

static int dec_exp(const uint8_t* dol, size_t size, void* out, char* why, size_t n)
{
    return dec_plain(dol, size, 0x801781D8u, 200, 1, out, "experience table", why, n);
}

static int dec_marshal_growth(const uint8_t* dol, size_t size, void* out, char* why, size_t n)
{
    return dec_plain(dol, size, 0x80178750u, 30, 0, out, "marshal growth table", why, n);
}

static int dec_affinity(const uint8_t* dol, size_t size, void* out, char* why, size_t n)
{
    return dec_plain(dol, size, 0x8017876Eu, 330, 1, out, "affinity bonuses", why, n);
}

static int dec_affinity_thresholds(const uint8_t* dol, size_t size, void* out, char* why, size_t n)
{
    return dec_plain(dol, size, 0x801788B8u, 5, 0, out, "affinity thresholds", why, n);
}

/* scenery: the host layouts of these pointer-free, bit-field-free structs are the console's (scene_def.h asserts the sizes and the
 * offsets), so the bytes are copied and every multi-byte member is swapped where it lies */
static void fix_placement(uint8_t* p)
{
    int k;

    for (k = 0; k < 7; k++) {
        swap16_at(p + 2 * k); /* model_id, pos[3], rot_deg[3] */
    }
    for (k = 0; k < 3; k++) {
        swap32_at(p + 0x10 + 4 * k); /* joint_mask[3] */
    }
}

static int fix_env(uint8_t* p, char* why, size_t n, const char* who, int idx, int story)
{
    int l, k;

    swap32_at(p + 0x08);
    swap32_at(p + 0x0C);
    if (p[0] > 5) {
        return fail(why, n, "%s %d, time of day %d: fog type %u (0-5)", who, idx, story, p[0]);
    }
    if (!finite_f32(p + 0x08) || !finite_f32(p + 0x0C)) {
        return fail(why, n, "%s %d, time of day %d: the fog distances are not finite numbers", who, idx, story);
    }
    for (l = 0; l < SCENE_LIGHTS; l++) {
        uint8_t* q = p + 0x10 + l * 0x38;

        for (k = 0; k < 12; k++) {
            swap32_at(q + 0x08 + 4 * k); /* pos, interest, desc[6] */
        }
        for (k = 0; k < 6; k++) {
            if (!finite_f32(q + 0x08 + 4 * k)) {
                return fail(why, n, "%s %d, time of day %d, light %d: the position or target is not a finite number", who, idx, story, l);
            }
        }
    }
    return 1;
}

static int dec_arena(const uint8_t* dol, size_t size, void* out, char* why, size_t n)
{
    const uint8_t* raw = port_dol_at(dol, size, 0x8015B230u, ARENA_DEF_COUNT * 0x990);
    int i, k;

    if (raw == NULL) {
        return fail(why, n, "main.dol does not hold the arena table at 0x8015B230");
    }
    memcpy(out, raw, ARENA_DEF_COUNT * 0x990);
    for (i = 0; i < ARENA_DEF_COUNT; i++) {
        uint8_t* a = (uint8_t*)out + i * 0x990;

        for (k = 0; k < MODEL_PLACEMENTS; k++) {
            fix_placement(a + k * 0x1C);
        }
        for (k = 0; k < SCENE_STORIES; k++) {
            if (!fix_env(a + 0x230 + k * 0x1D0, why, n, "arena", i, k)) {
                return 0;
            }
        }
        for (k = 0; k < 0x1E0 / 4; k++) { /* cam_pos_a, cam_pos_b, cam_pos_c */
            swap32_at(a + 0x7A0 + 4 * k);
            if (!finite_f32(a + 0x7A0 + 4 * k)) {
                return fail(why, n, "arena %d: a battle camera position is not a finite number", i);
            }
        }
        for (k = 0; k < 6; k++) { /* cursor_mask[3], cursor_mask_b, cursor_mask_c, pad */
            swap16_at(a + 0x980 + 2 * k);
        }
        swap32_at(a + 0x98C);
        if (!finite_f32(a + 0x98C)) {
            return fail(why, n, "arena %d: cam_max is not a finite number", i);
        }
    }
    return 1;
}

static int dec_stage(const uint8_t* dol, size_t size, void* out, char* why, size_t n)
{
    const uint8_t* raw = port_dol_at(dol, size, 0x80167170u, sizeof(StageTable));
    int i, k;

    if (raw == NULL) {
        return fail(why, n, "main.dol does not hold the stage table at 0x80167170");
    }
    memcpy(out, raw, sizeof(StageTable));
    for (i = 0; i < STAGE_DEF_COUNT; i++) {
        uint8_t* s = (uint8_t*)out + i * 0x7A0;

        for (k = 0; k < MODEL_PLACEMENTS; k++) {
            fix_placement(s + k * 0x1C);
        }
        for (k = 0; k < SCENE_STORIES; k++) {
            if (!fix_env(s + 0x230 + k * 0x1D0, why, n, "stage", i, k)) {
                return 0;
            }
        }
    }
    for (i = 0; i < BLANK_STAGE_DEF_COUNT; i++) { /* the three blank records behind the stages (not edited by the toolkit) */
        uint8_t* s = (uint8_t*)out + STAGE_DEF_COUNT * 0x7A0 + i * 0x750;

        for (k = 0; k < MODEL_PLACEMENTS; k++) {
            uint8_t* p = s + k * 0x18;

            swap16_at(p);
            swap32_at(p + 0x0C);
            swap32_at(p + 0x10);
            swap32_at(p + 0x14);
        }
        for (k = 0; k < SCENE_STORIES; k++) {
            if (!fix_env(s + 0x1E0 + k * 0x1D0, why, n, "blank stage record", i, k)) {
                return 0;
            }
        }
    }
    return 1;
}

/* A unit: the toolkit's ranges (every value of the retail tables is inside them). */
static int unit_ok(const UnitSetup* u, char* why, size_t n, const char* who)
{
    int k, s;

    if (!lv_ok(u->marshal_exp)) {
        return fail(why, n, "%s: marshal level %u (0-99)", who, u->marshal_exp);
    }
    for (k = 0; k < ARMY_MONSTERS; k++) {
        const UnitSetupMonster* m = &u->monster[k];

        if (!lv_ok(m->exp)) {
            return fail(why, n, "%s, monster %d: level %u (0-99)", who, k, m->exp);
        }
        if (!unit_mon_ok(m->id)) {
            return fail(why, n, "%s, monster %d: monster id %u (0-176 or 255)", who, k, m->id);
        }
        for (s = 0; s < 3; s++) {
            if (!unit_skill_ok(m->skill[s])) {
                return fail(why, n, "%s, monster %d: skill card %u (0-60 or 255)", who, k, m->skill[s]);
            }
        }
    }
    return 1;
}

/* A unit of the console's 0x11 bytes into the host's UnitSetup, field by field (the host layout can differ: 16-bit monster ids on PC,
 * docs/monster-limit.md 3.3). */
static void dec_unit(const uint8_t* b, UnitSetup* u)
{
    int k, s;

    u->marshal_exp = b[0];
    u->marshal = b[1];
    for (k = 0; k < ARMY_MONSTERS; k++) {
        const uint8_t* m = b + 2 + 5 * k;

        u->monster[k].exp = m[0];
        u->monster[k].id = m[1]; /* 0xFF (none) stays 0xFF: the game tests the byte-wide value */
        for (s = 0; s < 3; s++) {
            u->monster[k].skill[s] = m[2 + s];
        }
    }
}

static const int k_mission_rows[3] = { 22, 21, 10 };

static int dec_mission(const uint8_t* dol, size_t size, void* out, char* why, size_t n)
{
    /* one array per story (0x80159D4C's array of 21 is followed by two bytes of padding before 0x8015A8F4) */
    static const uint32_t addr[3] = { 0x80159118u, 0x80159D4Cu, 0x8015A8F4u };
    const uint8_t* cnt = port_dol_at(dol, size, 0x8015AFFCu, 3);
    MissionDef* t = (MissionDef*)out;
    int i, s, e, first = 0;

    if (cnt == NULL) {
        return fail(why, n, "main.dol does not hold the mission counts at 0x8015AFFC");
    }
    for (s = 0; s < 3; s++) {
        const uint8_t* raw = port_dol_at(dol, size, addr[s], (uint32_t)k_mission_rows[s] * 0x8E);

        if (cnt[s] != k_mission_rows[s]) {
            return fail(why, n, "the mission count of story %d is %u; the mission arrays have %d (22, 21, 10)", s, cnt[s], k_mission_rows[s]);
        }
        if (raw == NULL) {
            return fail(why, n, "main.dol does not hold the missions of story %d at 0x%08X", s, addr[s]);
        }
        for (i = 0; i < k_mission_rows[s]; i++) {
            const uint8_t* b = raw + (size_t)i * 0x8E;
            MissionDef* d = &t[first + i];

            memset(d, 0, sizeof(*d));
            d->stage = b[0];
            d->deploy_max = b[1];
            d->allowed = (u16)be16(b + 2);
            d->required = (u16)be16(b + 4);
            for (e = 0; e < ARMY_SLOTS; e++) {
                dec_unit(b + 6 + 0x11 * e, &d->enemy[e]);
            }
        }
        first += k_mission_rows[s];
    }
    memcpy(&t[MISSION_TOTAL], cnt, 3); /* the counts (mission_counts), after the missions */
    for (i = 0; i < MISSION_TOTAL; i++) {
        char who[64];

        if (t[i].stage >= STAGE_DEF_COUNT || t[i].deploy_max > 10) {
            return fail(why, n, "mission %d: stage %u (0-26) or unit limit %u (0-10) is out of range", i, t[i].stage, t[i].deploy_max);
        }
        for (e = 0; e < ARMY_SLOTS; e++) {
            snprintf(who, sizeof(who), "mission %d, enemy unit %d", i, e);
            if (!unit_ok(&t[i].enemy[e], why, n, who)) {
                return 0;
            }
        }
    }
    return 1;
}

static int dec_start_unit(const uint8_t* dol, size_t size, void* out, char* why, size_t n)
{
    const uint8_t* raw = port_dol_at(dol, size, 0x8015B000u, 3 * 10 * 0x11);
    const UnitSetup* t = (const UnitSetup*)out;
    int i;

    if (raw == NULL) {
        return fail(why, n, "main.dol does not hold the start units at 0x8015B000");
    }
    memset(out, 0, sizeof(UnitSetup) * 30);
    for (i = 0; i < 30; i++) {
        dec_unit(raw + (size_t)i * 0x11, (UnitSetup*)out + i);
    }
    for (i = 0; i < 30; i++) {
        char who[48];

        snprintf(who, sizeof(who), "start unit %d.%d", i / 10, i % 10);
        if (!unit_ok(&t[i], why, n, who)) {
            return 0;
        }
    }
    return 1;
}

static int dec_debug_duel(const uint8_t* dol, size_t size, void* out, char* why, size_t n)
{
    const uint8_t* raw = port_dol_at(dol, size, 0x8015AE80u, 2 * 10 * 0x13);
    const BattleSetup* t = (const BattleSetup*)out;
    int i;

    if (raw == NULL) {
        return fail(why, n, "main.dol does not hold the debug duels at 0x8015AE80");
    }
    memset(out, 0, sizeof(BattleSetup) * 20);
    for (i = 0; i < 20; i++) {
        BattleSetup* d = (BattleSetup*)out + i;

        d->scene_arg = raw[(size_t)i * 0x13];
        d->variant = raw[(size_t)i * 0x13 + 1];
        dec_unit(raw + (size_t)i * 0x13 + 2, &d->foe);
    }
    for (i = 0; i < 20; i++) {
        char who[48];

        snprintf(who, sizeof(who), "debug duel %d.%d", i / 10, i % 10);
        if (t[i].variant > 2) {
            return fail(why, n, "%s: variant %u (0-2)", who, t[i].variant);
        }
        if (!unit_ok(&t[i].foe, why, n, who)) {
            return 0;
        }
    }
    return 1;
}

/* The text bank: the message start table and the glyph codes. A message is a run of nodes ending with bit 15; a node with bit 14 quotes
 * part of another message (text.c text_expand_node). Every message is walked as the game's decoder walks it, with every read checked against
 * the region and every quoted id against the table, so no message can make the decoder read outside the bank. The layout the editor wrote
 * (in place, in order, shared, or below the cut-scene area) does not matter: only the start table says where a message is. */
typedef struct TextWalk {
    const u32* index;
    const u16* blob;
    int steps;
} TextWalk;

static int text_nodes(TextWalk* w, uint32_t pos, int left, int depth, char* why, size_t n)
{
    for (;;) {
        unsigned head;
        int used;

        if (++w->steps > 4096) {
            return fail(why, n, "a message expands to more than 4096 nodes");
        }
        if (pos >= TEXT_BLOB_UNITS) {
            return fail(why, n, "a message runs past the end of the text region (no end mark)");
        }
        head = w->blob[pos];
        if (head & 0x4000) {
            unsigned ref;
            uint32_t sub;

            if (pos + 1 >= TEXT_BLOB_UNITS) {
                return fail(why, n, "a quoting node runs past the end of the text region");
            }
            ref = w->blob[pos + 1] & 0x3FFF;
            if (ref >= TEXT_INDEX_COUNT) {
                return fail(why, n, "a message quotes message %u (there are %d)", ref, TEXT_INDEX_COUNT);
            }
            if (depth >= 4) {
                return fail(why, n, "messages quote each other more than four deep");
            }
            sub = w->index[ref] + ((head >> 6) & 0x7F);
            if ((head & 0x3F) != 0 && !text_nodes(w, sub, (int)(head & 0x3F), depth + 1, why, n)) {
                return 0;
            }
            used = 2;
        } else {
            used = 1;
        }
        if (w->blob[pos + used - 1] & 0x8000) {
            return 1;
        }
        pos += (uint32_t)used;
        if (left > 0) {
            left -= used;
            if (left <= 0) {
                return 1;
            }
        }
    }
}

static int dec_text(const uint8_t* dol, size_t size, void* out, char* why, size_t n)
{
    const uint8_t* ri = port_dol_at(dol, size, TEXT_INDEX_ADDR, TEXT_INDEX_COUNT * 4);
    const uint8_t* rb = port_dol_at(dol, size, TEXT_BLOB_ADDR, TEXT_BLOB_UNITS * 2);
    u32* index = (u32*)out;
    u16* blob = (u16*)(index + TEXT_INDEX_COUNT);
    TextWalk w;
    int i;

    if (ri == NULL || rb == NULL) {
        return fail(why, n, "main.dol does not hold the text bank at 0x800ECAA0 / 0x800F157C");
    }
    for (i = 0; i < TEXT_INDEX_COUNT; i++) {
        index[i] = be32(ri + 4 * i);
        if (index[i] >= TEXT_BLOB_UNITS) {
            return fail(why, n, "message %d starts at code %u, past the text region (%d codes)", i, index[i], TEXT_BLOB_UNITS);
        }
    }
    for (i = 0; i < TEXT_BLOB_UNITS; i++) {
        blob[i] = (u16)be16(rb + 2 * i);
    }
    w.index = index;
    w.blob = blob;
    for (i = 0; i < TEXT_INDEX_COUNT; i++) {
        char sub[160] = "";

        w.steps = 0;
        if (!text_nodes(&w, index[i], 0, 0, sub, sizeof(sub))) {
            return fail(why, n, "message %d: %s", i, sub);
        }
    }
    return 1;
}

static int dec_font(const uint8_t* dol, size_t size, void* out, char* why, size_t n)
{
    const uint8_t* raw = port_dol_at(dol, size, FONT_ADDR, FONT_SIZE);
    size_t need;
    uint8_t* copy;
    void* arena;
    int ok;

    if (raw == NULL) {
        return fail(why, n, "main.dol does not hold the font at 0x80148EBC");
    }
    memcpy(out, raw, FONT_SIZE);
    need = port_tpl_struct_bytes((const uint8_t*)out, FONT_SIZE, FONT_ADDR);
    if (need == 0) {
        return fail(why, n, "the font at 0x80148EBC is not a TPL texture");
    }
    /* a trial conversion on a copy (the converter marks the images in the bytes it is given) */
    copy = (uint8_t*)malloc(FONT_SIZE);
    arena = malloc(need);
    ok = copy != NULL && arena != NULL;
    if (ok) {
        memcpy(copy, out, FONT_SIZE);
        ok = port_tpl_convert(copy, FONT_SIZE, FONT_ADDR, arena, need) != NULL;
    }
    free(copy);
    free(arena);
    return ok ? 1 : fail(why, n, "the font at 0x80148EBC does not convert (a texture header or image outside it)");
}

/* The skill card names (skill_dev_names, unused by the game code): a table of 61 pointers to NUL-terminated names in main.dol. Read into
 * fixed fields, so the host table holds no pointers. */
static int dec_skill_names(const uint8_t* dol, size_t size, void* out, char* why, size_t n)
{
    const uint8_t* ptrs = port_dol_at(dol, size, 0x80178C14u, SKILL_COUNT * 4);
    char* t = (char*)out;
    int i;

    if (ptrs == NULL) {
        return fail(why, n, "main.dol does not hold the skill card names at 0x80178C14");
    }
    memset(out, 0, (size_t)SKILL_COUNT * PORT_SKILL_NAME_SIZE);
    for (i = 0; i < SKILL_COUNT; i++) {
        uint32_t a = be32(ptrs + 4 * i);
        const uint8_t* s = port_dol_at(dol, size, a, 1);
        int k;

        if (s == NULL) {
            return fail(why, n, "skill card %d: its name's address 0x%08X is not in main.dol", i, a);
        }
        for (k = 0; k < PORT_SKILL_NAME_SIZE; k++) {
            const uint8_t* c = port_dol_at(dol, size, a + (uint32_t)k, 1);

            if (c == NULL || *c == 0) {
                break;
            }
            t[i * PORT_SKILL_NAME_SIZE + k] = (char)*c;
        }
        if (k == PORT_SKILL_NAME_SIZE) {
            return fail(why, n, "skill card %d: its name at 0x%08X is longer than %d bytes", i, a, PORT_SKILL_NAME_SIZE - 1);
        }
    }
    return 1;
}

typedef int (*DecodeFn)(const uint8_t* dol, size_t size, void* out, char* why, size_t n);

typedef struct TableDesc {
    const char* name;
    const char* title;
    uint32_t addr, size; /* what is read (for the readout) */
    size_t host_size;
    DecodeFn dec;
    uint32_t range[2][2];     /* the bytes the decoder reads (address, size; size 0 = unused): what `changed` hashes */
    const char* retail_sha1;  /* SHA-1 of those bytes in the retail main.dol */
} TableDesc;

static const TableDesc k_tab[PDT_COUNT] = {
    [PDT_MONSTER] = { "monster", "Monsters", 0x80175540u, MONSTER_COUNT * 0x3A, sizeof(MonsterDef) * MONSTER_COUNT, dec_monster,
                      { { 0x80175540u, MONSTER_COUNT * 0x3A } }, "7b0cfbb61c8b37d165617047f136763013b3c492" },
    [PDT_CARD_NUMBER] = { "card_number", "Card numbers", 0x80179092u, 2 * 0xBC, 2 * 0xBC, dec_card_number, { { 0x80179092u, 2 * 0xBC } },
                          "16d53654a7982009e6d7ad6e76b9368845ec4328" },
    [PDT_MARSHAL] = { "marshal", "Marshals", 0x80177F9Eu, MARSHAL_COUNT * 0xA, sizeof(MarshalDef) * MARSHAL_COUNT, dec_marshal,
                      { { 0x80177F9Eu, MARSHAL_COUNT * 0xA } }, "52a28448585a1ec3b6d6180c1267d37c958b4621" },
    [PDT_SKILL] = { "skill", "Items", 0x801788BEu, SKILL_COUNT * 0xE, sizeof(SkillDef) * SKILL_COUNT, dec_skill,
                    { { 0x801788BEu, SKILL_COUNT * 0xE } }, "2105f7ddc660b5dece76618c767e63b046834606" },
    [PDT_GROWTH] = { "growth", "Monster growth", 0x801782A0u, 5 * 240, 5 * 240, dec_growth, { { 0x801782A0u, 5 * 240 } },
                     "90dc5bd04438a973747d1ebe1cfbd70e91262660" },
    [PDT_EXP] = { "exp", "Experience", 0x801781D8u, 200, 200, dec_exp, { { 0x801781D8u, 200 } }, "ef8c33694275ebb619a50af33d17d7263b1c6c46" },
    [PDT_MARSHAL_GROWTH] = { "marshal_growth", "Marshal growth", 0x80178750u, 30, 30, dec_marshal_growth, { { 0x80178750u, 30 } },
                             "5a46cecb0df4fa2cca3916b1bb45339b00c46a16" },
    [PDT_AFFINITY] = { "affinity", "Affinity bonuses", 0x8017876Eu, 330, 330, dec_affinity, { { 0x8017876Eu, 330 } },
                       "1ab345bd51512d586a30ce56935428e87b8f7545" },
    [PDT_AFFINITY_THRESHOLDS] = { "affinity_thresholds", "Affinity thresholds", 0x801788B8u, 5, 5, dec_affinity_thresholds,
                                  { { 0x801788B8u, 5 } }, "3fd26cf1eac9ccd02b13afc2c512ae8825bddb7d" },
    [PDT_ARENA] = { "arena", "Arenas", 0x8015B230u, ARENA_DEF_COUNT * 0x990, sizeof(ArenaDef) * ARENA_DEF_COUNT, dec_arena,
                    { { 0x8015B230u, ARENA_DEF_COUNT * 0x990 } }, "e8f8d2393036ddb999cda129061eebc0e46af7ab" },
    [PDT_STAGE] = { "stage", "Stages", 0x80167170u, sizeof(StageTable), sizeof(StageTable), dec_stage, { { 0x80167170u, sizeof(StageTable) } },
                    "768fcff4a85eb608c90de450e63f66884b06e838" },
    /* the three arrays with the two bytes of padding after the second one, and the counts */
    [PDT_MISSION] = { "mission", "Missions and enemy armies", 0x80159118u, MISSION_TOTAL * 0x8E, sizeof(MissionDef) * MISSION_TOTAL + 3, dec_mission,
                      { { 0x80159118u, MISSION_TOTAL * 0x8E + 2 }, { 0x8015AFFCu, 3 } }, "a5de9ace3230440ac670c3e670e5e68c84f584d2" },
    [PDT_START_UNIT] = { "start_unit", "Start units", 0x8015B000u, 30 * 0x11, sizeof(UnitSetup) * 30, dec_start_unit, { { 0x8015B000u, 30 * 0x11 } },
                         "98f09233a8cfa78602f930eadec509bc2a2c42e8" },
    [PDT_DEBUG_DUEL] = { "debug_duel", "Debug duels", 0x8015AE80u, 20 * 0x13, sizeof(BattleSetup) * 20, dec_debug_duel, { { 0x8015AE80u, 20 * 0x13 } },
                         "5e0e0b5257f156c6f3d62fd3e2d8dbfcbbf8bac7" },
    [PDT_TEXT] = { "text", "Text bank", TEXT_INDEX_ADDR, TEXT_INDEX_COUNT * 4 + TEXT_BLOB_UNITS * 2, TEXT_INDEX_COUNT * 4 + TEXT_BLOB_UNITS * 2, dec_text,
                   { { TEXT_INDEX_ADDR, TEXT_INDEX_COUNT * 4 }, { TEXT_BLOB_ADDR, TEXT_BLOB_UNITS * 2 } }, "ab3cdc37481cfbf1a78c5a9cbee7b045b847a6b0" },
    [PDT_FONT] = { "font", "Font", FONT_ADDR, FONT_SIZE, FONT_SIZE, dec_font, { { FONT_ADDR, FONT_SIZE } }, "b761ec2cf90c54571a6a1248a515c923bd6e6c59" },
    /* the pointer table and the names after it, up to the card numbers */
    [PDT_SKILL_NAMES] = { "skill_names", "Skill card names", 0x80178C14u, SKILL_COUNT * 4, (size_t)SKILL_COUNT * PORT_SKILL_NAME_SIZE, dec_skill_names,
                          { { 0x80178C14u, SKILL_COUNT * 4 }, { 0x80178D08u, 0x80179092u - 0x80178D08u } },
                          "458d2878508d0f1508876d1befcfe08c21807f5e" },
};

/* ---- state --------------------------------------------------------------------------------------------------------------------- */

static int g_ready;
static PortDolSource g_source = PORT_DOL_NO_DISC;
static char g_sha1[41];
static PortDolTableInfo g_info[PDT_COUNT];
static void* g_data[PDT_COUNT];

size_t port_doldata_table_size(int table)
{
    return table >= 0 && table < PDT_COUNT ? k_tab[table].host_size : 0;
}

int port_doldata_decode(int table, const uint8_t* dol, size_t size, void* out, char* why, size_t why_size)
{
    if (why != NULL && why_size > 0) {
        why[0] = '\0';
    }
    if (table < 0 || table >= PDT_COUNT || out == NULL) {
        return fail(why, why_size, "no such table");
    }
    return k_tab[table].dec(dol, size, out, why, why_size);
}

/* The bytes of one table as they are in a main.dol (the ranges the decoder reads), in a malloc'd buffer; NULL when they are not there. */
static uint8_t* raw_bytes(int table, const uint8_t* dol, size_t size, size_t* n_out)
{
    const TableDesc* d;
    uint8_t* buf;
    size_t n = 0;
    int r;

    if (table < 0 || table >= PDT_COUNT) {
        return NULL;
    }
    d = &k_tab[table];
    buf = (uint8_t*)malloc((size_t)d->range[0][1] + d->range[1][1] + 1);
    if (buf == NULL) {
        return NULL;
    }
    for (r = 0; r < 2; r++) {
        const uint8_t* p;

        if (d->range[r][1] == 0) {
            continue;
        }
        p = port_dol_at(dol, size, d->range[r][0], d->range[r][1]);
        if (p == NULL) {
            free(buf);
            return NULL;
        }
        memcpy(buf + n, p, d->range[r][1]);
        n += d->range[r][1];
    }
    *n_out = n;
    return buf;
}

void port_doldata_raw_sha1(int table, const uint8_t* dol, size_t size, char out[41])
{
    size_t n;
    uint8_t* buf = raw_bytes(table, dol, size, &n);

    out[0] = 0;
    if (buf != NULL) {
        port_sha1_hex(buf, n, out);
        free(buf);
    }
}

void port_doldata_raw_sha256(int table, const uint8_t* dol, size_t size, char out[65])
{
    size_t n;
    uint8_t* buf = raw_bytes(table, dol, size, &n);

    out[0] = 0;
    if (buf != NULL) {
        port_sha256_hex(buf, n, out);
        free(buf);
    }
}

const char* port_doldata_retail_sha1(int table)
{
    return table >= 0 && table < PDT_COUNT ? k_tab[table].retail_sha1 : "";
}

static void info_reset(void)
{
    int i;

    for (i = 0; i < PDT_COUNT; i++) {
        free(g_data[i]);
        g_data[i] = NULL;
        memset(&g_info[i], 0, sizeof(g_info[i]));
        g_info[i].name = k_tab[i].name;
        g_info[i].title = k_tab[i].title;
        g_info[i].addr = k_tab[i].addr;
        g_info[i].size = k_tab[i].size;
        snprintf(g_info[i].why, sizeof(g_info[i].why), "no disc image was open");
    }
}

int port_doldata_load(const uint8_t* dol, size_t size)
{
    int t, taken = 0;

    g_ready = 1;
    info_reset();
    port_sha1_hex(dol, size, g_sha1);
    g_source = strcmp(g_sha1, PORT_DOL_RETAIL_SHA1) == 0 ? PORT_DOL_RETAIL : PORT_DOL_CHANGED;
    for (t = 0; t < PDT_COUNT; t++) {
        void* buf = calloc(1, k_tab[t].host_size);
        char raw[41];

        g_info[t].why[0] = '\0';
        if (buf == NULL) {
            snprintf(g_info[t].why, sizeof(g_info[t].why), "out of memory");
            continue;
        }
        if (!port_doldata_decode(t, dol, size, buf, g_info[t].why, sizeof(g_info[t].why))) {
            free(buf);
            printf("[doldata] %s: the disc's table fails its check: %s\n", k_tab[t].title, g_info[t].why);
            continue;
        }
        g_data[t] = buf;
        g_info[t].from_disc = 1;
        port_doldata_raw_sha1(t, dol, size, raw);
        g_info[t].changed = strcmp(raw, k_tab[t].retail_sha1) != 0;
        taken++;
    }
    return taken;
}

void port_doldata_reinit(void)
{
    g_ready = 0;
    port_doldata_init();
}

void port_doldata_init(void)
{
    const u8* dol;
    s32 dsz = 0;
    int taken, changed = 0;

    if (g_ready) {
        return;
    }
    g_ready = 1;
    info_reset();
    g_source = PORT_DOL_NO_DISC;
    g_sha1[0] = '\0';
    dol = DVDGetDOLLocation(&dsz);
    if (dol == NULL || dsz <= 0) {
        return;
    }
    taken = port_doldata_load(dol, (size_t)dsz);
    port_doldata_counts(&changed);
    if (g_source == PORT_DOL_CHANGED || taken != PDT_COUNT) {
        printf("[doldata] the disc's main.dol (%s, SHA-1 %s): %d of %d tables read, %d of them changed\n",
               g_source == PORT_DOL_RETAIL ? "the retail one" : "not the retail one", g_sha1, taken, (int)PDT_COUNT, changed);
    }
}

int port_doldata_start_check(char* msg, size_t msg_size)
{
    int t, bad = 0, first = -1;
    const char* ev;

    port_doldata_init();
    port_events_init();
    if (g_source == PORT_DOL_NO_DISC) {
        snprintf(msg, msg_size, "The game data cannot be read: the disc image has no main.dol (is it a GameCube disc image?).");
        return 0;
    }
    for (t = 0; t < PDT_COUNT; t++) {
        if (!g_info[t].from_disc) {
            bad++;
            if (first < 0) {
                first = t;
            }
        }
    }
    ev = port_events_error();
    if (bad == 0 && ev == NULL) {
        return 1;
    }
    if (bad > 0) {
        char others[400] = "";

        for (t = first + 1; t < PDT_COUNT; t++) {
            if (!g_info[t].from_disc) {
                size_t o = strlen(others);

                snprintf(others + o, sizeof(others) - o, "%s%s", o == 0 ? " Other tables that fail: " : ", ", k_tab[t].title);
            }
        }
        snprintf(msg, msg_size,
                 "The game data on this disc image cannot be used: the table \"%s\" of its main.dol (0x%08X) fails its check: %s.%s%s Use an "
                 "image of your own Yu-Gi-Oh! The Falsebound Kingdom disc (USA, GYFEA4), unchanged or edited with the toolkit.",
                 k_tab[first].title, (unsigned)k_tab[first].addr, g_info[first].why, others, others[0] != '\0' ? "." : "");
    } else {
        snprintf(msg, msg_size,
                 "The game data on this disc image cannot be used: the cut-scenes of its main.dol cannot be read: %s. Use an image of your "
                 "own Yu-Gi-Oh! The Falsebound Kingdom disc (USA, GYFEA4), unchanged or edited with the toolkit.",
                 ev);
    }
    return 0;
}

PortDolSource port_doldata_source(void)
{
    return g_source;
}

const char* port_doldata_sha1(void)
{
    return g_sha1;
}

const PortDolTableInfo* port_doldata_info(int table)
{
    if (table < 0 || table >= PDT_COUNT) {
        return NULL;
    }
    if (g_info[table].name == NULL) {
        info_reset();
    }
    return &g_info[table];
}

int port_doldata_counts(int* changed)
{
    int t, n = 0, c = 0;

    for (t = 0; t < PDT_COUNT; t++) {
        n += g_info[t].from_disc;
        c += g_info[t].changed;
    }
    if (changed != NULL) {
        *changed = c;
    }
    return n;
}

const void* port_doldata_table(int table)
{
    return table >= 0 && table < PDT_COUNT ? g_data[table] : NULL;
}

int port_doldata_text(const uint32_t** index, const uint16_t** blob)
{
    const u32* p = (const u32*)g_data[PDT_TEXT];

    if (p == NULL) {
        return 0;
    }
    *index = p;
    *blob = (const u16*)(p + TEXT_INDEX_COUNT);
    return 1;
}

uint8_t* port_doldata_font(void)
{
    return (uint8_t*)g_data[PDT_FONT];
}
