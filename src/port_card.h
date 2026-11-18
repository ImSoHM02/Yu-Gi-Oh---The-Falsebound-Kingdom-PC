/*
 * Memory card location of the PC port (setting card.dir, flag --card-dir, variable PORT_CARD_DIR).
 *
 * Aurora keeps the GameCube memory card as a folder of GCI files ("<user path>/USA/Card A") under its user path. The port sets
 * that path to user/ in the game's folder (portable mode, or the --data-dir folder: port_paths.h); only when the game's folder
 * cannot be written is it Aurora's default, the per-user folder (%APPDATA%\<app name> on Windows). A test run that saves would
 * write the player's own save, so every run can point the user path somewhere else: card.dir becomes AuroraConfig.userPath.
 * Aurora keeps its other per-user files there too (controller mappings), which a test run should not touch either.
 *
 * Aurora's CARDSetBasePath would be the card-only call, but it builds its path from a 4-byte game id that Aurora stores
 * without a terminator (aurora::g_gameName, read with strlen), and on this build it silently falls back to the default
 * location. userPath is the dependable switch. The setting is empty by default (the folder above).
 */
#ifndef PORT_CARD_H
#define PORT_CARD_H

#include <aurora/aurora.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Registers card.dir in the settings store. Call with the other define functions, before the file is read. */
void port_card_define_settings(void);

/* Before aurora_initialize: Aurora's user path (card.dir, else user/ in the game's folder) and cache path (--cache-dir, PORT_CACHE_DIR, else
 * cache/ in the game's folder), each created; both stay Aurora's defaults when the game's files are in the per-user folder. */
void port_card_configure_aurora(AuroraConfig* config);

/* The setting card.dir ("" when not set). */
const char* port_card_directory(void);

/* The folder Aurora keeps the memory card in: card.dir, else user/ in the game's folder (port_paths.h), else the per-user folder. */
const char* port_card_user_folder(void);

/* After CARDInit: writes the path of slot A (the folder of GCI files) into buf; returns 1, or 0 when no card is available. */
int port_card_slot_a_path(char* buf, int size);

/* After CARDInit: makes sure slot A holds a card (its folder exists and is open), since the game uses slot A only; Aurora creates the folder
 * only when no slot has one. Returns 1 when slot A is usable. */
int port_card_ensure_slot_a(void);

/* Unreadable files on the card (port_card_check.cpp; docs/playability.md "Unreadable card files"). */
typedef struct PortCardCheck {
    int loaded;       /* files Aurora will load */
    int moved;        /* files Aurora would refuse the whole card for, moved into <folder>/_unreadable/ */
    int move_failed;  /* such files whose move failed: Aurora still refuses the card */
    int unopenable;   /* files that cannot be opened or inspected (in use?): left in place, Aurora still refuses the card */
    int too_many;     /* 1: more than 127 files would load, Aurora reports the card broken (a whole-card cause: a notice, nothing moved) */
    int folder_error; /* 1: the folder cannot be listed (a whole-card cause: a notice, nothing changed) */
} PortCardCheck;

/* Walks the GCI files of `folder` as Aurora's CardGciFolder::open does and moves every file it would refuse the whole card for into
 * <folder>/_unreadable/ (its own name, or "<name> (n).gci" when taken; nothing is overwritten, deleted or changed). Logs each file; with
 * `notify`, also tells the player (port_menu_notice) and keeps the summary for the menu. `out` may be NULL. */
void port_card_check_folder(const char* folder, int notify, PortCardCheck* out);

/* Before CARDInit (Aurora mounts slot A there): port_card_check_folder on slot A's folder, with notices. Slot B is not checked: the game
 * never reads it, so a damaged file there harms nothing. */
void port_card_check_slot_a(void);

/* The i-th notice text of the last port_card_check_folder (built also without `notify`, for the self test), or NULL past the last. */
const char* port_card_check_notice(int i);

/* After the check: the game's save in an older layout (save version 1 or 2, or 3 of another monster cap) is converted to this build's
 * (docs/monster-limit.md 6.4), the original copied to <folder>/_backup/ first. 1 converted (the backup's path in `backup_out`,
 * when given), 0 nothing to do, -1 left as it was (logged). With `notify`, a notice tells the player once. */
int port_card_migrate_save(const char* folder, int notify, char* backup_out, int backup_size);

/* "" or a line for the menu: what the start-up check set aside, and where, or why the card cannot be used (too many files, a folder that
 * cannot be listed). */
const char* port_card_set_aside_summary(void);

#ifdef __cplusplus
}
#endif

#endif
