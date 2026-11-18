/*
 * The versus manifest (docs/multiplayer-plan.md, section 4, "Manifest"): what both players of an online versus game must have the
 * same, as lines of a name and a value, hashed with SHA-256 (port_sha256.h).
 *
 *   program   the version string and the build id (the SHA-256 of the executable, computed once)
 *   platform  windows / linux (cross-play is not in version 1)
 *   disc      the SHA-256 of the whole decoded image and its size, and whether it is the retail disc (its SHA-1 is redump.org's). Cached in
 *             the user folder by path, size and modification time: only the first time reads the image (a few seconds). A toolkit-edited
 *             disc is fine: both players need the same image, not a retail one.
 *   table     one per table of the disc's main.dol (port_dol_data.h): the SHA-256 of its bytes and whether they are the retail game's.
 *             Covered by the disc line; they name what differs when the discs do.
 *   mod       one per enabled mod in load order: folder name, title, version, the SHA-256 over its files (every file under its folder,
 *             sorted relative paths) and the file count. Each file's hash is cached the same way.
 *   file      (only in the detailed form) one per file of the mod before it: its SHA-256, size and relative path
 *   setting   each setting that changes the game's logic: effects.mode, the effect modules forced to the stub, mods on or off, the
 *             cheats; the session's own rules are added by the session layer (port_manifest_set_setting).
 *
 * The message (port_manifest_serialize) is UTF-8 text, one line per entry, fields separated by tabs, the last line the SHA-256 of
 * everything before it. Compact form (no file lines): about 2 KB plus 200 bytes per mod.
 *
 * Threads: the local manifest is built on a thread of its own (port_manifest_local_begin / _poll); the setting lines are read on the
 * main thread. port_manifest_build and the compare functions are pure (no globals) apart from the cache file.
 *
 * Plain C, no game types: the menu (C++) includes it.
 */
#ifndef PORT_MANIFEST_H
#define PORT_MANIFEST_H

#include <stddef.h>
#include <stdint.h>

#include "port_mods.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PORT_MANIFEST_FORMAT 1
#define PORT_MANIFEST_MAX_MODS 128     /* the mod loader's own limit */
#define PORT_MANIFEST_MAX_TABLES 24
#define PORT_MANIFEST_MAX_SETTINGS 32
#define PORT_MANIFEST_MAX_MESSAGE (4u << 20) /* a received message longer than this is refused */
#define PORT_MANIFEST_CACHE_NAME "hash_cache.txt"

typedef struct PortManifestFile {
    char rel[260];   /* below the mod's folder, '/' separators */
    uint64_t size;
    char sha256[65];
} PortManifestFile;

typedef struct PortManifestMod {
    char name[96];    /* folder name: what the two sides are matched by */
    char title[96];
    char version[32];
    char sha256[65];  /* over its files, see port_manifest.c (mod_digest) */
    int files;
    uint64_t bytes;
    PortManifestFile* file; /* `files` entries when known (built here, or a detailed message), else NULL */
} PortManifestMod;

typedef struct PortManifestTable {
    char name[24];   /* "monster", "text", ... */
    char sha256[65];
    int changed;     /* differs from the retail game's */
} PortManifestTable;

typedef struct PortManifestSetting {
    char key[40];    /* "effects.mode" */
    char label[64];  /* "Battle effects" */
    char value[96];  /* "c" */
} PortManifestSetting;

typedef struct PortManifest {
    int format;
    char program_version[64];
    char program_sha256[65];  /* the executable ("" when it could not be read) */
    char platform[16];
    char disc_sha256[65];     /* "" when the disc was not hashed */
    uint64_t disc_size;       /* decoded bytes */
    int disc_retail;          /* 1 retail, 0 another image */
    int n_tables;
    PortManifestTable table[PORT_MANIFEST_MAX_TABLES];
    int mods_on;              /* the mod loader is on (mods.enabled and not --no-mods) */
    int n_mods;
    PortManifestMod mod[PORT_MANIFEST_MAX_MODS];
    int n_settings;
    PortManifestSetting setting[PORT_MANIFEST_MAX_SETTINGS];
} PortManifest;

/* ---- building -------------------------------------------------------------------------------------------------------- */

typedef struct PortManifestInputs {
    const char* program_version;     /* NULL: this build's (PORT_VERSION_STRING) */
    const char* exe_path;            /* NULL: the running executable; "" leaves the build id out */
    const char* disc_path;           /* NULL or "": no disc line */
    const uint8_t* dol;              /* the disc's main.dol for the table lines, or NULL */
    size_t dol_size;
    const PortModLive* mods;         /* the enabled mods in load order */
    int n_mods;
    int mods_on;
    const char* cache_path;          /* the hash cache file, NULL: none (every file is read) */
} PortManifestInputs;

typedef struct PortManifestStats {
    int files_hashed;      /* mod files (and the executable) read and hashed */
    int files_cached;      /* taken from the cache */
    uint64_t bytes_hashed;
    int disc_cached;       /* the disc line came from the cache */
    double disc_seconds;   /* time spent on the disc line */
    double seconds;        /* the whole build */
    char error[256];       /* the first problem ("" when none): the build still fills what it could */
} PortManifestStats;

/* Builds a manifest from `in` (the setting lines are left empty: port_manifest_fill_settings). Blocking. `progress` (may be NULL) is
 * set to 0..1 as the disc is read. Returns 1 when every line could be made, else 0 and stats->error. */
int port_manifest_build(const PortManifestInputs* in, PortManifest* out, PortManifestStats* stats, volatile float* progress);
/* The setting lines of this PC (main thread: reads the settings and the cheats). Replaces earlier setting lines with the same keys. */
void port_manifest_fill_settings(PortManifest* m);
/* Adds or replaces one setting line (the session layer's rules: port_manifest_set_setting(m, "versus.rounds", "Rounds", "3")). */
void port_manifest_set_setting(PortManifest* m, const char* key, const char* label, const char* value);
/* Frees the file lists (the manifest itself is the caller's). */
void port_manifest_free(PortManifest* m);
void port_manifest_copy(PortManifest* dst, const PortManifest* src); /* deep copy (free dst first if it held lists) */

/* The disc line alone, through the cache: 1 and the SHA-256, the decoded size and the retail flag; 0 and a message. `from_cache` (may be
 * NULL) says whether the image was read. Blocking (a few seconds the first time). */
int port_manifest_disc_hash(const char* disc_path, const char* cache_path, char sha256[65], uint64_t* size, int* retail, int* from_cache,
                            volatile float* progress, char* msg, size_t msg_size);
/* Stores a finished whole-disc check in the cache (--verify-disc fills it, so the first versus game need not read the disc again). */
void port_manifest_disc_cache_store(const char* disc_path, const char* cache_path, const char* sha256, const char* sha1, uint64_t size,
                                    int retail);
/* The cache file in the cache folder (port_paths_own_cache_dir() + PORT_MANIFEST_CACHE_NAME: cache/ in the game's folder, not moved by --cache-dir). */
const char* port_manifest_cache_path(void);

/* ---- this PC's manifest, built in the background ---------------------------------------------------------------------- */

/* Starts building this PC's manifest (the live mods, the open disc; main thread). Nothing when one is being built; a finished one
 * is built again (a mod may have changed). */
void port_manifest_local_begin(void);
/* 0 while building (progress 0..1), 1 when ready (*out points at it, the setting lines just refreshed; valid until the next
 * begin), -1 when it failed (msg). Main thread. */
int port_manifest_local_poll(const PortManifest** out, float* progress, char* msg, size_t msg_size);
/* At exit: waits for a running build. */
void port_manifest_shutdown(void);

/* ---- the message ----------------------------------------------------------------------------------------------------- */

/* Writes the message into a malloc'd, NUL-terminated buffer (*size without the NUL). `with_files`: also every mod file (the detailed
 * form, for a mismatch report that names the files). Returns NULL when out of memory. */
char* port_manifest_serialize(const PortManifest* m, int with_files, size_t* size);
/* Reads a message (from the other player: untrusted). Returns 1, or 0 and why (wrong format, damaged, too long). `out` is freed and
 * overwritten. */
int port_manifest_parse(const char* data, size_t size, PortManifest* out, char* why, size_t why_size);

/* ---- comparing ------------------------------------------------------------------------------------------------------- */

#define PORT_MANIFEST_MAX_DIFFS 48

typedef enum PortManifestArea {
    PORT_MANIFEST_AREA_FORMAT,
    PORT_MANIFEST_AREA_PROGRAM,
    PORT_MANIFEST_AREA_PLATFORM,
    PORT_MANIFEST_AREA_DISC,
    PORT_MANIFEST_AREA_MODS,
    PORT_MANIFEST_AREA_SETTINGS,
} PortManifestArea;

typedef struct PortManifestDiffLine {
    PortManifestArea area;
    char text[400];  /* one sentence for the player */
} PortManifestDiffLine;

typedef struct PortManifestDiff {
    int same;        /* 1: nothing differs, the game can start */
    int n;
    PortManifestDiffLine line[PORT_MANIFEST_MAX_DIFFS];
    int more;        /* lines left out past PORT_MANIFEST_MAX_DIFFS */
} PortManifestDiff;

/* Compares this PC's manifest with the other player's. `other_name` names the other side in the text ("the other player" when NULL). */
void port_manifest_compare(const PortManifest* mine, const PortManifest* theirs, const char* other_name, PortManifestDiff* out);
/* The comparison and both manifests as plain text for "Copy details" (malloc'd). */
char* port_manifest_report(const PortManifest* mine, const PortManifest* theirs, const PortManifestDiff* diff);
/* Short display names. */
const char* port_manifest_area_name(PortManifestArea area);

/* ---- the self test --------------------------------------------------------------------------------------------------- */
int port_selftest_manifest(void);

#ifdef __cplusplus
}
#endif

#endif
