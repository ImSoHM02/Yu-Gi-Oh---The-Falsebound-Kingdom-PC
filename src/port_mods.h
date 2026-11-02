/*
 * The mod loader of the PC port, stage 1: loose files that replace the disc's files, and loose files that replace single
 * records inside the big .MRG archives. See docs/mods.md for the folder layout, the record numbering and the limits.
 *
 *   mods/<ModName>/mod.ini            optional: name, author, version, description
 *   mods/<ModName>/files/<disc path>  replaces that file of the disc (any size the game's buffer allows)
 *   mods/<ModName>/files/<archive path>/<record index>.<ext>   replaces one record of an archive (Model/MONSTER.MRG/042.dat)
 *
 * Mods are data only: nothing from a mod is ever executed, and a path that leaves the mod's folder is refused.
 *
 * How it plugs in (no decomp edit):
 *   - whole files go through Aurora's DVD overlay, so every reader of the disc sees them (the game's loader, the sound
 *     driver) with the right length and no change to any of them;
 *   - records are patched into the buffer of a read by the host loader (dvd_host.c), right after the disc read and before
 *     the load-time conversion, so the bytes of a mod take the same conversion path as the disc's bytes.
 *
 * Plain C, no game types: the settings menu (C++) uses the second half of this header.
 */
#ifndef PORT_MODS_H
#define PORT_MODS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- start-up ------------------------------------------------------------------------------------------------------ */

/* Registers mods.enabled, mods.dir, mods.order and mods.disabled. Call with the other define functions. */
void port_mods_define_settings(void);

/* After aurora_dvd_open: registers the overlay callbacks, scans the mods folder and installs what it finds. `selftest` leaves
 * the user's mods out (the self test installs its own synthetic ones). */
void port_mods_init(int selftest);
void port_mods_shutdown(void);

/* ---- the loader's hooks (dvd_host.c) -------------------------------------------------------------------------------- */

/* Anything installed (a whole-file override or a record override). The hooks below return at once when not. */
int port_mods_active(void);

/* The length the game sees for the file `game_path` (a request path of the loader): the real length, or more when a mod
 * appends records past the end of the archive. */
int32_t port_mods_virtual_length(const char* game_path, int32_t real_length);

/* Copies the records of mods that overlap the bytes [offset, offset + length) of the file into `buf` (the bytes just read).
 * Returns how many records it touched. */
int port_mods_patch_read(const char* game_path, int32_t offset, void* buf, int32_t length);

/* Counters since start (the self test and the trace use them). */
typedef struct PortModsStats {
    uint32_t whole_opens;      /* overlay files opened by a reader */
    uint32_t record_patches;   /* record overlaps copied into a read */
    uint32_t record_bytes;     /* bytes those copies wrote */
    uint32_t extended_opens;   /* files opened with a length longer than the disc's */
} PortModsStats;
void port_mods_stats(PortModsStats* out);

/* ---- scan, resolve, install (the menu and the self test use these; the game uses them through port_mods_init) ------------ */

typedef struct PortModScan PortModScan;
typedef struct PortModIndex PortModIndex;

/* What the menu and the self test see of one mod. */
typedef struct PortModUi {
    char name[96];          /* the folder name: what the settings store */
    char title[96];         /* mod.ini name, or the folder name */
    char author[64];
    char version[32];
    char description[256];
    char path[320];         /* the mod's folder */
    int enabled;
    int whole_files;        /* files the mod provides (accepted) */
    int records;            /* records the mod provides (accepted) */
    int data_edits;         /* data edits (members of the game's tables) the mod provides (accepted, stage 2) */
    int text_edits;         /* text messages the mod provides (accepted) */
    int refused;            /* files refused */
    int warnings;
    int winning;            /* entries (files and records) of this mod that win over other mods */
    int messages;           /* refusals and warnings, see port_mods_ui_message */
    char requires_line[256]; /* mod.ini's requires line as the scan found it ("ArenaPack, Other (not installed)"), "" for none */
} PortModUi;

/* The mods of a scan, alphabetically (the load order is the index's); `winning` and `enabled` are only filled by the menu's view. */
int port_mods_scan_count(const PortModScan* scan);
int port_mods_scan_get(const PortModScan* scan, int position, PortModUi* out);
/* Notes, warnings and refusals of one mod, in the order found: level 2 = refused, 1 = warning, 0 = note. 0 when out of range. */
int port_mods_scan_message(const PortModScan* scan, int position, int message, int* level, char* out, size_t size);

/* Reads the folder `dir`: every sub folder is a mod. Never NULL. A folder that is missing is an empty scan. */
PortModScan* port_mods_scan(const char* dir);
void port_mods_scan_free(PortModScan* scan);

/* Orders the mods (`order`: folder names separated by '|', mods it does not name follow in alphabetical order; `disabled`
 * the same form) and decides, for every file and record, which mod wins (the later one in the order). `enabled` 0 yields an
 * index with nothing in it. The index owns copies of everything it needs; it does not depend on the scan. */
PortModIndex* port_mods_resolve(const PortModScan* scan, const char* order, const char* disabled, int enabled);
void port_mods_index_free(PortModIndex* index);

/* Makes `index` the live set (NULL: no mods): registers its whole files with Aurora's DVD overlay and starts patching its
 * records. The previous live set is retired, not freed (an open overlay file may still use it). Main thread only. */
void port_mods_install(PortModIndex* index);

/* What an index holds. */
typedef struct PortModIndexInfo {
    int mods;            /* mods found in the folder */
    int active_mods;     /* enabled mods */
    int whole_files;     /* whole-file overrides that win */
    int records;         /* record overrides that win */
    int data_edits;      /* table member edits that win */
    int text_edits;      /* text message edits that win */
    int conflicts;       /* places where two mods override the same file or record */
    int refused;         /* files refused while scanning (all mods, enabled or not) */
} PortModIndexInfo;
void port_mods_index_info(const PortModIndex* index, PortModIndexInfo* out);

/* One enabled mod of an index, as the versus manifest names it (port_manifest.h). */
typedef struct PortModLive {
    char name[96];    /* the folder name */
    char title[96];   /* mod.ini name, or the folder name */
    char version[32]; /* mod.ini version, "" when it has none */
    char path[320];   /* the mod's folder */
} PortModLive;
/* The enabled mods of `index` in load order (none when the index is off): returns how many, fills up to `max` (out may be NULL). */
int port_mods_index_enabled_list(const PortModIndex* index, PortModLive* out, int max);
/* The same for the live set (what the game runs with now; 0 when nothing is installed). Main thread. */
int port_mods_live_list(PortModLive* out, int max);
/* One conflict as a line of text; returns 0 when `i` is out of range. */
int port_mods_index_conflict(const PortModIndex* index, int i, char* out, size_t size);

/* The load-order position of the mod with this folder name, or -1. The resolve's own lines on a mod (a required mod that is disabled:
 * docs/mods.md, "Requires"), level as port_mods_scan_message; the menu shows them after the mod's scan messages. */
int port_mods_index_position(const PortModIndex* index, const char* name);
int port_mods_index_note_count(const PortModIndex* index, int position);
int port_mods_index_note(const PortModIndex* index, int position, int note, int* level, char* out, size_t size);

/* Does the live set hold the whole-file override `game_path` (and how big is it)? For the self test: returns the size or -1. */
int64_t port_mods_live_whole_size(const char* game_path);
/* Reads the live set's whole file `game_path` (a mod's file, or a new monster's own picture) into `buf`, at most `max` bytes: the bytes
 * read, or -1 when the live set has no such file. Main thread. */
int64_t port_mods_live_whole_read(const char* game_path, void* buf, size_t max);
/* The record of an archive in the live set: the mod's name for it, or NULL. */
const char* port_mods_live_record_mod(const char* game_path, uint32_t record);

/* Path rules (also checked by the self test). A relative path inside a mod's files/ folder is acceptable when it is not empty,
 * not absolute, has no drive or stream colon, no backslash, no empty, "." or ".." component, no control character and no
 * component that ends in a dot or a space. */
int port_mods_rel_path_ok(const char* rel);

/* A replacement movie (a .thp file under Movie/) at scan time: 1 when the player's buffers fit the arena and every frame and
 * its audio fit those buffers; 0 and the reason in `why` otherwise (the movie player trusts its file, see port_mods.c). */
int port_mods_check_movie(const char* path, uint64_t size, char* why, size_t why_size);

/* ---- the menu's view (port_menu_mods.cpp) -------------------------------------------------------------------------- */

/* The scan the menu shows, in load order (including disabled mods). */
int port_mods_ui_count(void);
int port_mods_ui_get(int position, PortModUi* out);
/* Refusals and warnings of the mod at `position`: level 2 = refused, 1 = warning, 0 = note. Returns 0 when out of range. */
int port_mods_ui_message(int position, int message, int* level, char* out, size_t size);

/* Changes (written to mods.order / mods.disabled; they take effect at port_mods_ui_apply or the next start). */
void port_mods_ui_set_enabled(int position, int enabled);
void port_mods_ui_move(int position, int delta);
void port_mods_ui_reset_order(void);

/* Conflicts of what the settings now say (not of what is installed). */
int port_mods_ui_conflict(int i, char* out, size_t size);

/* Whether the settings differ from the installed set, what is installed, and the actions. */
int port_mods_ui_pending(void);
int port_mods_ui_installed(PortModIndexInfo* out); /* 0 when nothing was ever installed */
/* Apply now: installs the listed mods. Refused (0, and the reason in `why`) while a game is in a mission index of its story that the
 * change would give another mission (port_missions_apply_ok, docs/new-missions.md); `why` may be NULL. */
int port_mods_ui_apply(char* why, size_t why_size);
void port_mods_ui_rescan(void);

/* mods.enabled is forced off for this run by --no-mods or PORT_MODS=0 (the menu greys its switch). */
int port_mods_ui_forced_off(void);
/* The folder in use, and a request to show it in the system's file manager (creates it when missing). */
const char* port_mods_ui_dir(void);
int port_mods_ui_open_folder(void);

#ifdef __cplusplus
}
#endif

#endif
