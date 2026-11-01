/*
 * Mission select and story unlocks (port/docs/mission-select.md): start any mission of any story with a state that the
 * earlier missions of that story would have left, and offer the third hero without finishing the first two.
 *
 * The state is built by the game's own routines: NEW GAME's GameData set-up (game_data_init), the further-hero set-up of a
 * loaded save (game_next_hero_setup), the story's start units (start_unit_give), and then, mission by mission, the gifts and removals
 * that the earlier missions' own scripts make (opcodes 35 and 36, through the same functions as the interpreters), found by
 * running each script on paper (port_mission_select.c). The game then starts the chosen mission's hub the way a new game
 * does, so the mission's own script runs as usual. What cannot be rebuilt (the levels and money a real run earns in its
 * battles, purchases, the bases' rating) is approximated and the result says so.
 *
 * Nothing here is a setting: the requests are for this run. The header uses no game types (the menu includes it).
 */
#ifndef PORT_MISSION_SELECT_H
#define PORT_MISSION_SELECT_H

#ifdef __cplusplus
extern "C" {
#endif

#define PORT_MS_LEVEL_AUTO (-1)  /* raise the army to the chosen mission's enemy level */
#define PORT_MS_LEVEL_KEEP 0     /* keep the levels the start units and the gifts give */
#define PORT_MS_CLEARED_AUTO (-1) /* story-clear bits: none for Yugi and Seto, Yugi + Seto for Joey (how the game reaches Joey) */

typedef struct PortMissionPlan {
    int story;   /* 0 Yugi, 1 Seto, 2 Joey */
    int mission; /* 0 .. port_ms_mission_count(story) - 1 (y01 is 0) */
    int cleared; /* GameData.story_clear to start with (bits 1 Yugi, 2 Seto, 4 Joey), or PORT_MS_CLEARED_AUTO */
    int rewards; /* 1: the skipped missions' prize money and reward skill cards are given too */
    int level;   /* PORT_MS_LEVEL_AUTO, PORT_MS_LEVEL_KEEP, or 1 .. 99 */
    int side_events; /* 1: monsters the skipped missions' side events give (an ambush beaten, a visit) are given too; 0: only the
                        monsters of the story's own path (hub, set-up, victory). Units, cards and removals always count. */
} PortMissionPlan;

/* What the builder did (for the menu, the log and the self test). */
typedef struct PortMissionReport {
    int ok;               /* 0: nothing was changed (see port_ms_message) */
    int missions_replayed; /* scripts run on paper */
    int gifts;            /* monsters, skill cards and units given by the scripts */
    int removals;         /* monsters and marshals the scripts took away */
    int loss_blocks;      /* blocks left out because they end the mission lost */
    int no_win;           /* missions where no block that ends in a victory was found (only the hub and set-up parts counted) */
    int forced_units;     /* required units of the chosen mission that neither the replay nor its own hub part unlocks (unlocked the
                             debug menu's way) */
    int skipped_side;     /* side-event monster gifts left out (side_events 0) */
    int owned;            /* monsters owned at the end */
    int marshals;         /* marshals unlocked at the end */
    int deployed;         /* units deployed for the chosen mission (its required ones) */
    unsigned gold;
    int cards;            /* skill cards held */
    int level;            /* the level the army was raised to (0 = not raised) */
    int cleared;          /* GameData.story_clear */
} PortMissionReport;

int port_ms_mission_count(int story);

/* A short description of a mission for the list: "y05: <first win condition>". Reads the script once per story (cached). */
void port_ms_mission_name(int story, int mission, char* out, int size);

/* The level PORT_MS_LEVEL_AUTO picks for that mission and story-clear bits (the average level of its enemy monsters). */
int port_ms_auto_level(int story, int mission, int cleared);

/* Why a mission cannot be started now (NULL when it can): the title or the world map menu of the hub, nothing in progress. */
const char* port_ms_unavailable(void);

/*
 * Queues the jump; it runs at the start of the next tick where port_ms_unavailable() is NULL (the command line's request waits
 * for the title). `from_cli` requests do not need the cheats' master switch. Returns 1 when queued, 0 when refused (message).
 */
int port_ms_request(const PortMissionPlan* plan, int from_cli);
int port_ms_pending(void);
void port_ms_cancel(void);

/* --start-mission <spec>: "y05", "s12", "j3", or "S:N" with S 1..3 and N 1..count; options "...,levels=auto|keep|N,rewards=0|1,
 * cleared=N". Returns 1 when the text is valid (and the request queued). */
int port_ms_request_text(const char* spec, char* err, int errlen);

/* --start-mission's option map=1 (port/docs/mission-select.md): after the mission's briefing the first Team Make Up is skipped (the
 * request deployed the mission's units) and the mission's map starts as the world map menu's START starts it. */

/* --start-battle <arena>[,time=day|evening|night|0..2][,mission=<m>][,levels=auto|keep|N][,enemy=0..7]: from the title, a battle on
 * that arena (0..49; one the installed mods leave usable, port_arena_usable) with the army of mission <m> (default y01, built as
 * --start-mission builds it) against that mission's enemy unit <enemy> (default 0), at that time of day (default day). The battle the
 * debug menu's BATTLE row starts; its end goes back to the title. Returns 1 when the text is valid (and the request queued). */
int port_ms_battle_request_text(const char* spec, char* err, int errlen);
int port_ms_battle_pending(void);

/* Builds the state of `plan` into GameData now, without changing the scene (the request calls this, then starts the hub). */
int port_ms_build(const PortMissionPlan* plan, PortMissionReport* out);

/* The last result in words. */
const char* port_ms_message(void);
const PortMissionReport* port_ms_last_report(void);

/* ---- story unlocks ---------------------------------------------------------------------------------------------------------- */

/* While on, the title's hero select offers all three heroes (it shows Joey only when Yugi's and Seto's stories are cleared). The
 * game's own flag is set while the hero select is up and put back as soon as it is left, so nothing of it is saved: NEW GAME
 * starts a first playthrough of the picked story. This run only. */
int port_story_offer_all(void);
void port_story_set_offer_all(int on);

/* GameData.story_clear, as the ending of a story sets it (game_set_story_clear): written at once, saved with the game. Only on the title,
 * the hub and the card menus. Returns 1 when written. */
int port_story_cleared(void);
int port_story_set_cleared(int bits);

/* Called at the start of every tick (port_loop.c). */
void port_ms_frame(int frame);

int port_selftest_missionsel(void);

#ifdef __cplusplus
}
#endif

#endif
