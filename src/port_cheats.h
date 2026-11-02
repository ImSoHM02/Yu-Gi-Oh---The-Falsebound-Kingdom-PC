/*
 * Cheats (docs/cheats.md): gold, monster and marshal levels, and a battle that cannot be lost or needs one hit. Everything is
 * off until the user turns the master switch on in the menu's Cheats tab, and nothing here is kept in the settings file: the
 * switches are for this run only. What the gold and level actions change is the game's own data (GameData), so it is saved with
 * the game like anything else the player earns.
 *
 * Gold and levels go through the game's own functions (game_set_gold, roster_grow, marshal_grow, army_slot_refresh), at a point where no
 * scene is half way through using the data: the actions run from the menu, which is drawn at the end of a tick. The two battle
 * switches act at the places where the battle code lowers a monster's hit points (port_battle_hp_hook below), so the game's own
 * defeat logic sees a consistent state: a protected monster just did not lose the points; a monster that falls to a hit falls
 * through the game's usual path (rewards, scores, animation).
 *
 * The header uses no game types: the menu (C++, no decomp headers) includes it.
 */
#ifndef PORT_CHEATS_H
#define PORT_CHEATS_H

#ifdef __cplusplus
extern "C" {
#endif

#define PORT_CHEATS_GOLD_MAX 9999999u

/* The master switch (this run only, off at start). Every action below refuses while it is off. */
int port_cheats_enabled(void);
void port_cheats_set_enabled(int on);

/* The versus lock (docs/multiplayer-plan.md, section 5): the session layer locks the cheats for the length of an online versus
 * session. Locking turns the master switch off (and with it every switch, as port_cheats_set_enabled(0) does); while locked,
 * port_cheats_set_enabled(1) is refused (the switch stays off, port_cheats_message() says why) and the Cheats tab is greyed out
 * with `reason`. Unlocking leaves everything off: the player turns cheats on again by hand. Calls nest (a count): each lock needs
 * its unlock. */
void port_cheats_lock(const char* reason);
void port_cheats_unlock(void);
int port_cheats_locked(void);              /* 1 while at least one lock is held */
const char* port_cheats_lock_reason(void); /* the reason of the first lock ("" when unlocked) */
/* The game's state as the Cheats tab needs it. */
typedef struct PortCheatsStatus {
    int scene;              /* GameSysState.cur_scene */
    int data_ok;            /* gold and level actions can run now (a game is in progress, not in a battle) */
    const char* why_not;    /* the reason when data_ok is 0 (static text) */
    int in_battle;
    unsigned gold;          /* what the player has (the map scene's counter while the map runs) */
    int story;              /* 0 Yugi, 1 Seto, 2 Joey */
    int owned;              /* monsters the player has */
    int in_teams;           /* of which are in one of the ten teams */
    int marshals;           /* unlocked marshals of the current story */
} PortCheatsStatus;
void port_cheats_status(PortCheatsStatus* out);

/* Gold. `set` and `add` clamp to 0 .. PORT_CHEATS_GOLD_MAX. Return 1 when done; on 0 port_cheats_message() says why. */
int port_cheats_gold_set(unsigned amount);
int port_cheats_gold_add(int amount);

/* One monster of the player's roster, as the Cheats tab lists them (owned monsters only). */
typedef struct PortCheatsMonster {
    int id;      /* roster index 0 .. 0xB0 */
    int card;    /* card number, 9999 = unknown */
    int level;
    int hp, atk, def; /* the roster's own values (the in-game screens add bonuses on top) */
    int in_team;
    char name[40];
} PortCheatsMonster;
/* Fills up to `max` entries with the owned monsters in roster order; returns how many there are (which may be more than max). */
int port_cheats_monster_list(PortCheatsMonster* out, int max);
/* The name of monster `id` as the game's text bank spells it ("" when it cannot be decoded). */
void port_cheats_monster_name(int id, char* out, int size);

/* One team slot with a marshal (the ten slots of the current story; marshals[story][slot] of the game's data). */
typedef struct PortCheatsMarshal {
    int slot;     /* 0 .. 9, the team slot the marshal leads (port_cheats_marshal_level(PORT_CHEATS_ONE, slot, ...)) */
    int marshal;  /* MarshalDef index 0 .. 0x38 */
    int level;
    int unlocked;
    char name[40];
} PortCheatsMarshal;
/* The team slots that have a marshal, locked ones too; returns how many (at most 10). */
int port_cheats_marshal_list(PortCheatsMarshal* out, int max);

typedef enum PortCheatsScope {
    PORT_CHEATS_ALL = 0,   /* every owned monster, or every unlocked marshal of the current story */
    PORT_CHEATS_TEAMS = 1, /* the monsters in the ten teams (not for marshals) */
    PORT_CHEATS_ONE = 2,   /* the monster `id`, or the marshal of team slot `id` (0 .. 9) */
} PortCheatsScope;

/*
 * Raises monsters (or marshals) to `level` (1 .. 99): the experience is set to the game's value for that level and the game's own
 * level-up routine (roster_grow for monsters, marshal_grow for marshals) gives the stat growth of every level gained, so hit points,
 * attack, defence and energy come out as if the levels had been earned. A monster already at or above the level is left alone (a
 * level is never lowered). The runtime unit records (ArmySlot) are then rebuilt by the game's own army_slot_refresh so that the map and
 * the unit screens show the new stats. Returns how many were raised, or -1 when refused (port_cheats_message() says why).
 * Not available in a battle.
 */
int port_cheats_monster_level(PortCheatsScope scope, int id, int level);
int port_cheats_marshal_level(PortCheatsScope scope, int slot, int level);

/* The battle switches (this run only). They act in a battle whatever scene started it. */
int port_cheats_invincible(void);
void port_cheats_set_invincible(int on);
int port_cheats_one_hit(void);
void port_cheats_set_one_hit(int on);

/* The last action's result in words, for the toast and the tab ("Gold set to 5000.", "Not during a battle."). */
const char* port_cheats_message(void);

typedef struct PortCheatsStats {
    unsigned long long blocked;  /* hit point losses of the player's monsters that the invincible switch undid */
    unsigned long long one_hits; /* enemy monsters that fell to the first hit */
    unsigned long long actions;  /* gold and level actions carried out */
} PortCheatsStats;
void port_cheats_stats(PortCheatsStats* out);

/* ---- the battle hook (called from battle.c as generated for the PC build, tools/gen_pc_sources.py) ------------------------ */

#define PORT_HP_HIT 0    /* a hit of an attack or skill */
#define PORT_HP_STATUS 1 /* damage over time of a status */
#define PORT_HP_DRAIN 2  /* hit points a monster pays for a skill of its own side */

struct BattleMonster;
/*
 * The battle code is about to store `new_hp` as the hit points of the monster `target`, which has `old_hp` now. Returns the value to
 * store: `new_hp` unless a cheat changes it (the invincible switch keeps the player's side at `old_hp` when the points would
 * fall; the one-hit switch makes a hit on an enemy monster leave it with 0). Side 0 of the battle is the player.
 */
int port_battle_hp_hook(const struct BattleMonster* target, int kind, int old_hp, int new_hp);

/* ==== Cheats v2 (docs/cheats.md, "Cheats v2") ============================================================================ */

/* ---- the roster: give monsters (port_cheats_world.c) ---- */

/* One roster monster as the Give list shows it (every roster id, owned or not). */
typedef struct PortCheatsRosterEntry {
    int id;      /* 0 .. 0xB0, or a new monster of a mod */
    int owned;   /* the player has it (owned flag, or in an unlocked team) */
    int card;    /* card number */
    char name[40];
} PortCheatsRosterEntry;
int port_cheats_roster_list(PortCheatsRosterEntry* out, int max);
/*
 * Adds monster `id` at `level` the way the mission script's "give monster" (opcode 35, mode 0) does: the game's roster_init_from_def builds the
 * roster record (base stats, then the level-ups of roster_grow; no skill cards, in no team) and monster_set_owned flags it owned and seen.
 * A monster the player has already is refused (the game's own gift would rebuild its record at the new level and drop its equipped
 * cards). Returns 1 when given, 0 when not (port_cheats_message() says why), -1 when refused outright (cheats off, wrong scene).
 */
int port_cheats_give_monster(int id, int level);
/* Every roster monster the player does not have, at `level`. Returns how many were given, -1 when refused. */
int port_cheats_give_all_monsters(int level);

/* ---- marshals: unlock (port_cheats_world.c) ---- */

/* One team slot of the current story's start units (the marshals the story can unlock). */
typedef struct PortCheatsStoryMarshal {
    int slot;     /* 0 .. 9 */
    int marshal;  /* MarshalDef index */
    int unlocked; /* what opcode 58 tests (marshal_is_unlocked) */
    char name[40];
} PortCheatsStoryMarshal;
int port_cheats_story_marshal_list(PortCheatsStoryMarshal* out, int max);
/*
 * Unlocks the marshal of team slot `slot` (PORT_CHEATS_ONE) or every locked one of the story (PORT_CHEATS_ALL) through the game's own
 * unlock, start_unit_give (what the scripts' "give start unit", opcode 35 mode 2, and NEW GAME call): the slot's team becomes the story's
 * start unit (marshal and three monsters, the monsters owned), the marshal unlocked and seen. A start monster that is already in another
 * team of the player stays there (the new team gets an empty place instead of a monster in two teams). Returns how many were unlocked,
 * -1 when refused.
 */
int port_cheats_unlock_marshal(PortCheatsScope scope, int slot);

/* ---- skill cards (port_cheats_world.c) ---- */

#define PORT_CHEATS_CARD_SLOTS 512 /* GameData.skill_cards: what the game's trader shows as "/512" */
int port_cheats_skill_count(void);                      /* the skill table's entries (0x3D) */
void port_cheats_skill_name(int id, char* out, int size); /* the card's name from the text bank (message 0x552 + id) */
int port_cheats_cards_held(void);                       /* cards in the stock (skill_card_count) */
/* `count` copies of card `id` into the stock, one at a time through the game's skill_card_add (the first free place, as a mission reward
 * or a purchase). Stops at the cap. Returns how many were added, -1 when refused. */
int port_cheats_give_card(int id, int count);
/* Copies of card `id` until the stock is at its cap. */
int port_cheats_fill_cards(int id);

/* ---- the map (port_cheats_world.c; the hooks are called from map.c as generated for the PC build) ---- */

int port_cheats_freeze_clock(void);
void port_cheats_set_freeze_clock(int on);
int port_cheats_move_speed(void);           /* 1, 2 or 4 */
void port_cheats_set_move_speed(int factor);
/* The map clock's tick asks this before it advances the clock and the time limit. It holds the clock while the freeze is on, except on a
 * minute that a time condition of the running mission script tests (opcodes 48, 49, 57): there it lets the clock run on, so a frozen
 * clock never sits on a minute that would make a condition fire every frame. */
int port_map_clock_frozen(void);
/* The factor of the movement step for a side's units (the player's teams only). */
float port_map_move_scale(int side);

/* Why "Win the current mission now" cannot run at this moment (static text), or NULL when it can. */
const char* port_cheats_win_unavailable(void);
/*
 * Starts the mission script's own win block: the block that a condition of the map's main loop calls and that reaches "end mission,
 * won" (opcode 39) without a battle on the way. It is called exactly as that condition would call it (map_script_call), at a moment when the
 * script stands at the main loop, so the block's dialogue, rewards, results window and the step to the next mission are the game's.
 * Returns 1 when started.
 */
int port_cheats_win_now(void);

/* ---- battle multipliers (port_cheats.c) ---- */

int port_cheats_damage_mine(void);          /* 1, 2 or 4: hit point loss of an enemy monster hit */
void port_cheats_set_damage_mine(int factor);
int port_cheats_damage_enemy(void);         /* 100, 50 or 0 (percent): hit point loss of one of the player's monsters hit */
void port_cheats_set_damage_enemy(int percent);
int port_cheats_infinite_energy(void);
void port_cheats_set_infinite_energy(int on);
int port_cheats_exp_mult(void);             /* 1, 2 or 4 */
void port_cheats_set_exp_mult(int factor);

/* Called from battle.c (generated): the store of a battle monster's energy. Returns what to store (the old value when the player's side
 * would lose energy and infinite energy is on). */
int port_battle_energy_hook(const struct BattleMonster* m, int old_energy, int new_energy);
/* Called from battle.c (generated): experience the battle adds to a monster's (marshal 0) or the marshal's (marshal 1) running copy.
 * Returns the amount to add. */
int port_battle_exp_hook(int side, int marshal, int amount);

typedef struct PortCheatsStats2 {
    unsigned long long energy_kept;   /* energy losses of the player's monsters undone */
    unsigned long long exp_scaled;    /* experience gains that were multiplied */
    unsigned long long dmg_scaled;    /* hits whose loss was multiplied (either side) */
    unsigned long long clock_held;    /* ticks the map clock was held */
    unsigned long long clock_ran_on;  /* ticks it ran on although frozen (a time condition's minute) */
    unsigned long long given;         /* monsters given, marshals unlocked, cards added */
    unsigned long long wins;          /* win blocks started */
} PortCheatsStats2;
void port_cheats_stats2(PortCheatsStats2* out);
void port_cheats_world_note(int kind, unsigned long long n); /* port_cheats_world.c -> the counters (kind: 0 given, 1 wins) */
void port_cheats_world_off(void);                           /* the master switch went off: the map switches off */
/* Shared by port_cheats.c and port_cheats_world.c: the message of the last action, and a text bank message as ASCII. */
void port_cheats_say(const char* fmt, ...);
void port_cheats_message_text(int msg, char* out, int size);

/* ---- test hooks (port_selftest_cheats.c) ---------------------------------------------------------------------------------- */
int port_selftest_cheats(void);
int port_selftest_cheats2(void);
/* The win block "Win the current mission now" would call in a loaded mission script (host layout, a MissionScript), 0 for none. */
unsigned port_cheats_win_target_of(const void* script);

#ifdef __cplusplus
}
#endif

#endif
