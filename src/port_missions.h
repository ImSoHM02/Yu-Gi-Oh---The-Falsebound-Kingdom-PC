/*
 * New missions of mods (port/docs/new-missions.md): missions after the last retail one of a story.
 *
 * The retail game fixes a story's length in two places: the mission counts (`mission_counts`, 22, 21, 10), which the tables, the title and
 * the map scene read, and three constants in the story hub (hub.c: mission 22, 21, 10 is the story's ending), plus the script names
 * (`y%02d.lsc` of mission + 1) and the mission titles (message 0x658 / 0x66F / 0x685 + mission). On the PC the hub and the map scene are
 * compiled through generated copies (port/tools/gen_pc_sources.py) that ask this layer instead:
 *
 *   - the ending is mission index == mission_counts[story] (the same as the constants for the retail counts);
 *   - a new mission's script is the mod's file, served at the disc path "newmission/<y|s|j><NN>.lsc"; the ending keeps its retail script
 *     (y23.lsc, s22.lsc, j11.lsc) at its new index;
 *   - a new mission's title is a message after the retail bank (port_mission_title_msg).
 *
 * Without new missions every answer is the retail one.
 */
#ifndef PORT_MISSIONS_H
#define PORT_MISSIONS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PORT_STORIES 3
#define PORT_NEW_MISSION_MAX 16 /* new missions a story can have after its retail ones */

/* The retail missions of a story (22, 21, 10; the disc check makes sure the disc's counts are these). */
int port_missions_retail_count(int story);

/* The message ids of the new missions' titles: PORT_NEW_MISSION_MAX per story, after the new monsters' texts (text_host.c). */
#define PORT_MSG_MISSION_TITLE_FIRST (4791 + 68 * 8)
#define PORT_MSG_MISSION_TITLE_COUNT (PORT_STORIES * PORT_NEW_MISSION_MAX)
int port_mission_title_msg_id(int story, int mission);

/* Message ids a mod may fill with lines of its own ([text] 0x4000 = "..."): the retail bank has none of them (port/docs/new-missions.md). */
#define PORT_MSG_MOD_FIRST 0x4000
#define PORT_MSG_MOD_LAST 0x7FFF

/* Back to the retail stories: no new missions, the retail counts (port_data_tables_reset calls it). */
void port_missions_reset(void);

/* Installs the new missions of story `story`: `n` of them (0..PORT_NEW_MISSION_MAX) after the retail ones; mission_counts grows by n. */
void port_missions_set_new(int story, int n);
int port_missions_new_count(int story);

/* The disc path of new mission `mission` of `story` (its script, which the mod loader serves), "" for a retail mission. */
void port_mission_new_script_path(int story, int mission, char* out, size_t size);

/* ---- what the game's generated hub.c and map.c call -------------------------------------------------------------------- */

/* 1 when `mission` is `story`'s ending (index mission_counts[story]). */
int port_mission_is_ending(int story, int mission);

/* Rewrites `name` (the game's "y%02d.lsc" of mission + 1) when the mission is new or is the moved ending; leaves it otherwise. */
void port_mission_script_name(int story, int mission, char* name, size_t size);

/* The title message of a mission: `retail_msg` (the game's 0x658 + mission ...) for a retail mission, the new mission's title otherwise. */
int port_mission_title_msg(int story, int mission, int retail_msg);

/* ---- saves -------------------------------------------------------------------------------------------------------------- */

/* A loaded save (the payload, PC layout) whose story position the installed missions do not have (a save made in a mod's mission, loaded
 * without that mod) is brought back to a mission that exists: the last retail one, or the finished story when its clear bit is set.
 * Returns 1 when it changed the data (the checksum was checked before). */
int port_missions_clamp_save(uint8_t* data);

#ifdef __cplusplus
}
#endif

#endif
