/*
 * Cheats (port/docs/cheats.md): gold, monster and marshal levels, and a battle that cannot be lost or needs one hit. Everything is
 * off until the user turns the master switch on in the menu's Cheats tab, and nothing here is kept in the settings file: the
 * switches are for this run only. What the gold and level actions change is the game's own data (GameData), so it is saved with
 * the game like anything else the player earns.
 *
 * Gold and levels go through the game's own functions (fn_800A702C, fn_800A63AC, fn_800A5A08, fn_800A69F4), at a point where no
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
 * level-up routine (fn_800A63AC for monsters, fn_800A5A08 for marshals) gives the stat growth of every level gained, so hit points,
 * attack, defence and energy come out as if the levels had been earned. A monster already at or above the level is left alone (a
 * level is never lowered). The runtime unit records (ArmySlot) are then rebuilt by the game's own fn_800A69F4 so that the map and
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

/* ---- the battle hook (called from effect.c as generated for the PC build, port/tools/gen_pc_sources.py) ------------------------ */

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

/* ---- test hooks (port_selftest_cheats.c) ---------------------------------------------------------------------------------- */
int port_selftest_cheats(void);

#ifdef __cplusplus
}
#endif

#endif
