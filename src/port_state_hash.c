/*
 * The pointer-free logic hash of the battle (port_state_hash.h). It started as the L hash of the ONLINEVS determinism probe
 * (docs/multiplayer-plan.md section 1), which copied whole structs; this one hashes field by field, so the host's struct padding (64-bit
 * pointers in BattleMonster, ArmySlotMonster and ArmySlot leave gaps) never enters it, and every pointer counts only as set or not.
 */
#include "port_state_hash.h"

#include <stddef.h>
#include <string.h>

#include <game/battle.h>
#include <game/battle_types.h>
#include <game/card_data.h>

#include "port_game_rand.h"

extern BattleState g_battle;
extern u32* HSD_RandSeedPtr; /* sysdolphin random.c: HSD_Rand's state */

/* the pointer-free records hashed whole: no padding in the host layout either */
typedef char check_roster[sizeof(MonsterRoster) == 0x14 ? 1 : -1];
typedef char check_stats[sizeof(MonsterStats) == 0x1A ? 1 : -1];
typedef char check_marshal_rec[sizeof(MarshalRec) == 8 ? 1 : -1];

#define FNV0 0xCBF29CE484222325ull

static uint64_t fnv(uint64_t h, const void* p, size_t n)
{
    const uint8_t* b = (const uint8_t*)p;
    size_t i;

    for (i = 0; i < n; i++) {
        h ^= b[i];
        h *= 0x100000001B3ull;
    }
    return h;
}

static uint64_t fnv_u32(uint64_t h, uint32_t v)
{
    uint8_t b[4];

    b[0] = (uint8_t)v;
    b[1] = (uint8_t)(v >> 8);
    b[2] = (uint8_t)(v >> 16);
    b[3] = (uint8_t)(v >> 24);
    return fnv(h, b, 4);
}

#define H(field) (h = fnv(h, &(field), sizeof(field)))
#define HV(value) (h = fnv_u32(h, (uint32_t)(value)))

/* an ArmySlotMonster without its two pointers (the definition and the roster record are fixed by the id) */
static uint64_t hash_slot_monster(uint64_t h, const ArmySlotMonster* m)
{
    HV(m->def != NULL);
    HV(m->roster != NULL);
    H(m->stats);
    HV(m->id);
    return h;
}

static uint64_t hash_monster(uint64_t h, const BattleMonster* m)
{
    HV(m->slot != NULL);
    if (m->slot != NULL) {
        h = hash_slot_monster(h, m->slot);
    }
    H(m->status_word);
    H(m->power);
    H(m->hp_shown);
    H(m->energy);
    H(m->flags29);
    H(m->status_a);
    H(m->status_b);
    H(m->flags2C);
    H(m->unk2D);
    return h;
}

static uint64_t hash_side(uint64_t h, int side)
{
    const BattleSide* s = &g_battle.side[side];
    const ArmySlot* as;
    int i;

    for (i = 0; i < BATTLE_MONSTERS; i++) {
        h = hash_monster(h, &s->monster[i]);
    }
    /* not roster_before, exp_step, marshal and exp_step_marshal: the result windows' state, written when the battle ends (phase 0x80,
     * battle_update) and read only by the exp windows, so until then they hold what the previous battle left (a round 2 would differ from
     * round 1 in them on every tick, with the same play) */
    H(s->model_slot);
    H(s->merged_mask);
    H(s->merged_into);
    H(s->unkD7);
    h = hash_slot_monster(h, &s->summon);
    H(s->score);
    H(s->score_shown); /* the shown score counts up in the HUD, but the result phases read it */
    H(s->unk10C);
    HV(s->army_slot);
    HV(s->fled);
    HV(s->marshal_active);
    HV(s->cpu);
    H(s->unk111);
    as = army_slot_get(side, battle_side_army_slot(side));
    HV(as != NULL);
    if (as != NULL) {
        HV(as->marshal_def != NULL);
        HV(as->marshal_rec != NULL);
        H(as->marshal.level);
        H(as->marshal.aff);
        H(as->marshal.exp);
        for (i = 0; i < ARMY_MONSTERS; i++) {
            h = hash_slot_monster(h, &as->monster[i]);
        }
        H(as->id);
    }
    return h;
}

uint64_t port_state_hash_logic(void)
{
    const BattleState* b = &g_battle;
    uint64_t h = FNV0;

    h = hash_side(h, 0);
    h = hash_side(h, 1);
    /* the turn queue only while it is live: battle_enter sets order_pos to 6 without clearing order[], which keeps the previous battle's
     * last queue until battle_queue_next rebuilds it (it does before reading it whenever order_pos >= 6) */
    if (b->order_pos < 6) {
        H(b->order);
    }
    H(b->unk3B2);
    H(b->acting);
    H(b->acting_latch);
    H(b->targets);
    H(b->menu_actor);
    H(b->banner_actor);
    H(b->skill_slot);
    H(b->excluded);
    H(b->roll_mask);
    H(b->fx_slot);
    H(b->phase_scratch);
    H(b->phase_arg);
    H(b->phase_mode);
    H(b->info_row);
    H(b->arena);
    H(b->story);
    H(b->order_head);
    H(b->order_pos);
    H(b->timer);
    H(b->phase);
    H(b->next_phase);
    H(b->after_phase);
    H(b->winner);
    H(b->intro_frame);
    H(b->flags);
    return h;
}

void port_state_hash_get(PortStateHash* out)
{
    out->logic = port_state_hash_logic();
    out->hsd_rand = *HSD_RandSeedPtr;
    out->c_rand = port_game_rand_state();
}

void port_state_rand_set(uint32_t hsd_rand, uint32_t c_rand)
{
    *HSD_RandSeedPtr = hsd_rand;
    port_game_rand_set_state(c_rand);
}
