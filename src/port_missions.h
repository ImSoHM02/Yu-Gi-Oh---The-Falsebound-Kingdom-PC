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

/* The location icons of a new mission's own (`icon.<n>.*`, n = 20..31: the bits of HubScene.icon_mask past the 20 retail icons). The
 * generated hub.c draws icon `icon` of the current mission when this returns 1. */
#define PORT_HUB_ICON_FIRST 20
#define PORT_HUB_ICON_LAST 31
#define PORT_HUB_ICON_IMAGE_LAST 19 /* the retail icons' pictures in Texture/SYSTEM.MRG record 2 (image 0 is the picture behind them) */
void port_missions_set_icon(int story, int k, int icon, int x, int y, int image); /* image 0 = none */
int port_mission_hub_icon(int story, int mission, int icon, int* x, int* y, int* image);

/* ---- keys ---------------------------------------------------------------------------------------------------------------- */

/* A new mission's key (port/docs/new-missions.md, "Mission keys"): its `key = "..."` (1 to 47 letters, digits, '_' and '-'), or
 * "<mod folder>/<script path>" in lower case. Saves store its 64-bit hash. */
#define PORT_MISSION_KEY_MAX 48
int port_missions_key_ok(const char* key, char* why, size_t why_size);
uint64_t port_missions_key_hash(const char* key);
void port_missions_set_key(int story, int k, const char* key); /* new mission k (0-based) of `story` */
const char* port_missions_key(int story, int k);               /* "" when none */
uint64_t port_missions_key_hash_at(int story, int k);           /* 0 when none */

/* ---- saves -------------------------------------------------------------------------------------------------------------- */

/*
 * The mission record of a PC save: written into the unused rest of the file's header block (after the 16-bit checksum and the version,
 * file offset 0x4204; the game reads only the first 4 bytes of the 0x200), so the payload and the save version stay as they are.
 * Magic "FKMK", record version 1, the story, the mission, n = the story's new missions when it was saved, n key hashes (u64,
 * little-endian), and an FNV-1a (u32) of the bytes before it.
 */
#define PORT_MISSION_REC_OFFSET 4
#define PORT_MISSION_REC_SIZE (8 + 8 * PORT_NEW_MISSION_MAX + 4)
void port_missions_record_write(uint8_t* header_block, const uint8_t* data);

/* A loaded save (the payload, PC layout) whose story position the installed missions do not have is brought back to one they have
 * (port/docs/new-missions.md, "Saves"): with the record of `header_block` (NULL, or a block without a valid record: by index, as before
 * the keys) the save's new mission must have the key it was saved with, else the last earlier one that still has its key, else the
 * story's last retail mission; a finished story continues at its first new mission it has not played, or stays finished. Prints a
 * [save] line and shows a message when it changes something. Returns 1 when it changed the data (the checksum was checked before). */
int port_missions_clamp_save_record(uint8_t* data, const uint8_t* header_block);
int port_missions_clamp_save(uint8_t* data); /* the same without a record */

/* ---- the Mods tab's Apply now -------------------------------------------------------------------------------------------- */

/* Whether a set of mods with `new_n[s]` new missions and `new_keys[s][k]` key hashes may be installed now: refused (0, and the reason)
 * while a game is in progress in a mission index of its story that the set would give another mission (another key, none, or the ending
 * moved onto or off it). Returns 1 when it may. */
int port_missions_apply_ok(const int new_n[PORT_STORIES], const uint64_t new_keys[PORT_STORIES][PORT_NEW_MISSION_MAX], char* why, size_t why_size);

#ifdef __cplusplus
}
#endif

#endif
