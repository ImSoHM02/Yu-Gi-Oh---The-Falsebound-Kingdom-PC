/*
 * The mod loader's tables about the game's files. See port_mods_layouts.h and port/docs/mods.md.
 *
 * Every row says where in the decomp the layout is fixed. The offset tables of the archives are the game's own
 * (extern, defined in asset_path.c, model.c and event.c): they are read here, never copied.
 */
#include "port_mods_layouts.h"

#include "file_convert.h"
#include "port_arenas.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The game's offset tables (defined in the decomp units that read them). */
extern uint32_t asset_system_offsets[8];   /* asset_path.c: members of Texture/SYSTEM.MRG */
extern uint32_t asset_event_offsets[10];  /* asset_path.c: members of Texture/EVENT.MRG */
extern uint32_t asset_effect_offsets[2];   /* asset_path.c: members of Texture/EFFECT.MRG */
extern uint32_t evt_scene_mrg_offsets[25];  /* event.c: members of Model/SCENE.MRG */
extern uint32_t* g_arena_scene_offsets[20]; /* model.c: per arena, the 21 offsets of Model/BATTLEnn.MRG */
extern uint32_t* g_stage_scene_offsets[30]; /* model.c: per stage, the 21 offsets of Model/LOCALnn.MRG */

#define MAX_LAYOUTS 128
#define MAX_TEST_LAYOUTS 8

static PortArchiveLayout g_layouts[MAX_LAYOUTS];
static char g_battle_names[PORT_ARENA_IDS][24];
static char g_local_names[30][24];
static int g_layout_count;
static int g_base_count; /* rows before the test rows */
static char g_test_names[MAX_TEST_LAYOUTS][64];
static int g_ready;

static void add_layout(const char* path, uint32_t stride, const uint32_t* offsets, uint32_t count, uint32_t max_count,
                       PortRecordKind kind, const char* what, const char* source)
{
    PortArchiveLayout* l;

    if (g_layout_count >= MAX_LAYOUTS - MAX_TEST_LAYOUTS) {
        return;
    }
    l = &g_layouts[g_layout_count++];
    l->path = path;
    l->stride = stride;
    l->offsets = offsets;
    l->count = count;
    l->max_count = max_count;
    l->kind = kind;
    l->what = what;
    l->source = source;
}

static void layouts_init(void)
{
    int i;

    if (g_ready) {
        return;
    }
    g_ready = 1;

    add_layout("Model/MONSTER.MRG", 0x80000, NULL, 187, 187, PORT_REC_HSD,
               "monster model; index = monster id (the position of its card number in the card number table monster_card_numbers, "
               "the first match of monster_from_card_number): 0..0xB0 roster monsters, 0xB1..0xBA model-only entries",
               "src/game/model.c model_load: offset index << 19, 0x80000 bytes into the slot's buffer; index >= 0xBB releases the slot");

    for (i = 0; i < 20; i++) {
        snprintf(g_battle_names[i], sizeof(g_battle_names[i]), "Model/BATTLE%02d.MRG", i);
        add_layout(g_battle_names[i], 0, g_arena_scene_offsets[i], 20, 20, PORT_REC_HSD,
                   "scenery model i of a battle arena; index = position i in the arena's 20 placements (scene_def.h "
                   "ArenaDef.place), loaded into model slot 0x14 + i",
                   "src/game/model.c model_load_scene / model_scene_load_done and the offset table g_arena_scene_offsets[arena]: the whole file is read, "
                   "member i = [t[i], t[i + 1])");
    }
    for (i = 20; i < PORT_ARENA_IDS; i++) {
        snprintf(g_battle_names[i], sizeof(g_battle_names[i]), "Model/BATTLE%02d.MRG", i);
        add_layout(g_battle_names[i], 0, port_arena_scene_offsets(i), 20, 20, PORT_REC_HSD,
                   "scenery model i of a new battle arena of a mod ([new_arena.<id>], port/docs/new-arenas.md); not on the disc: the mod loader "
                   "serves the file while a mod defines the arena",
                   "src/game/model.c model_scene_load_done (generated copy: port_arena_scene_offsets(arena), port/src/port_arenas.c)");
    }
    for (i = 0; i < 30; i++) {
        snprintf(g_local_names[i], sizeof(g_local_names[i]), "Model/LOCAL%02d.MRG", i);
        add_layout(g_local_names[i], 0, g_stage_scene_offsets[i], 20, 20, PORT_REC_HSD,
                   "scenery model i of a map stage; index = position i in the stage's 20 placements (scene_def.h "
                   "StageDef.place), loaded into model slot 0x14 + i",
                   "src/game/model.c model_load_scene / model_scene_load_done and the offset table g_stage_scene_offsets[stage]: the whole file is read, "
                   "member i = [t[i], t[i + 1])");
    }
    add_layout("Model/SCENE.MRG", 0, evt_scene_mrg_offsets, 24, 24, PORT_REC_HSD,
               "model of an event script scene (kind 0 'model' command, slots >= 0x14); index = the script's model id (< 0x18)",
               "src/game/event.c:255 (evt_cmd_load, the event script model command): start = evt_scene_mrg_offsets[id], size = evt_scene_mrg_offsets[id + 1] - start");

    add_layout("Texture/SYSTEM.MRG", 0, asset_system_offsets, 7, 7, PORT_REC_TPL,
               "system texture file; index = the sub id of asset kind 0: 0 icon, 1 loc_eff, 2 worldmap, 3 build, 4 loading, 5 title, 6 demo",
               "src/game/asset_path.c asset_load case 0: asset_system_offsets[sub] .. asset_system_offsets[sub + 1]");
    add_layout("Texture/PICTURE.MRG", 0x1240, NULL, 188, 188, PORT_REC_TPL,
               "monster picture (96x96 CMPR); index = monster id, as for MONSTER.MRG (monster_from_card_number of the card number); "
               "index 0xBB is the blank picture, 0..0xB1 are registered by the card menu's preload",
               "src/game/asset_path.c asset_load case 1: offset index * 0x1240, size 0x1240; index > 0xBB returns 0");
    add_layout("Texture/MINIMAP.MRG", 0x1240, NULL, 23, 29, PORT_REC_TPL,
               "minimap picture (90x90 CMPR, one pixel per terrain cell); index = the stage id: 0..22 on the disc, 23..28 appended for new "
               "stages (port/docs/new-maps.md)",
               "src/game/asset_path.c asset_load case 2: offset id * 0x1240, size 0x1240 (ids below 0x17; the port's asset_load in asset_host.c "
               "reads 23..28 when a mod gives the record)");
    add_layout("Texture/EVENT.MRG", 0, asset_event_offsets, 9, 9, PORT_REC_TPL,
               "event picture; index = position in the table: ids 0x17, 0x19, 0x65, 0xCA, 0xCB, 0xCC, 0xCD, 0xCE, 0x190 -> 0..8",
               "src/game/asset_path.c asset_load case 3 (asset_event_offsets) and event.c (evt_texture_mrg_offsets, the same offsets)");
    add_layout("Texture/EFFECT.MRG", 0, asset_effect_offsets, 1, 1, PORT_REC_TPL,
               "battle effect texture; the only member (index 0)",
               "src/game/asset_path.c asset_load case 4: asset_effect_offsets[sub]");
    add_layout("Texture/GENERAL.MRG", 0x1840, NULL, 57, 57, PORT_REC_TPL,
               "general texture; index = the id of asset kind 5 (< 0x39)",
               "src/game/asset_path.c asset_load case 5: offset id * 0x1840, size 0x1840");
    add_layout("Texture/BASE.MRG", 0x1840, NULL, 18, 18, PORT_REC_TPL,
               "base texture; index 0..9 = ids 0..9 of kind 6 subs below 10, index 10..17 = ids 0..7 of the subs from 10 (id + 10)",
               "src/game/asset_path.c asset_load case 6");

    add_layout("sd_intr/SECTL.MRG", 0x100, NULL, 248, 256, PORT_REC_RAW,
               "sound cue slot (64 cues of 4 bytes); index = the slot of snd_get_cues: monster id 0..0xBA, items from 0xBB",
               "src/game/sound_if.c:240 (snd_load_cues): offset slot << 8, 0x100 bytes; sound_if.h: 256 slots (monsters 0..0xBA, items from 0xBB, etc from 0xF8; the disc file has 248)");

    g_base_count = g_layout_count;
}

int port_layouts_count(void)
{
    layouts_init();
    return g_layout_count;
}

const PortArchiveLayout* port_layouts_at(int index)
{
    layouts_init();
    return index >= 0 && index < g_layout_count ? &g_layouts[index] : NULL;
}

size_t port_path_key(const char* path, char* out, size_t size)
{
    size_t n = 0;
    int last_slash = 1; /* swallows leading slashes */

    if (size == 0) {
        return 0;
    }
    out[0] = '\0';
    if (path == NULL) {
        return 0;
    }
    for (; *path != '\0'; path++) {
        char c = *path;

        if (c == '\\') {
            c = '/';
        }
        if (c == '/') {
            if (last_slash) {
                continue;
            }
            last_slash = 1;
        } else {
            last_slash = 0;
            if (c >= 'A' && c <= 'Z') {
                c = (char)(c - 'A' + 'a');
            }
        }
        if (n + 1 >= size) {
            out[0] = '\0';
            return 0;
        }
        out[n++] = c;
    }
    if (n > 0 && out[n - 1] == '/') {
        n--;
    }
    out[n] = '\0';
    return n;
}

const PortArchiveLayout* port_layout_find(const char* path)
{
    char key[160];
    char lk[160];
    int i;

    layouts_init();
    if (port_path_key(path, key, sizeof(key)) == 0) {
        return NULL;
    }
    for (i = g_layout_count - 1; i >= 0; i--) { /* test rows (the end) shadow the real ones */
        port_path_key(g_layouts[i].path, lk, sizeof(lk));
        if (strcmp(lk, key) == 0) {
            return &g_layouts[i];
        }
    }
    return NULL;
}

int port_layout_span(const PortArchiveLayout* l, uint32_t index, uint32_t* start, uint32_t* size)
{
    uint32_t s, e;

    if (l == NULL || index >= l->max_count) {
        return 0;
    }
    if (l->stride != 0) {
        s = index * l->stride;
        e = s + l->stride;
    } else {
        if (index >= l->count) {
            return 0; /* an offset table has no room past its last member */
        }
        s = l->offsets[index];
        e = l->offsets[index + 1];
        if (e <= s) {
            return 0;
        }
    }
    if (start != NULL) {
        *start = s;
    }
    if (size != NULL) {
        *size = e - s;
    }
    return 1;
}

uint32_t port_layout_original_size(const PortArchiveLayout* l)
{
    if (l == NULL) {
        return 0;
    }
    return l->stride != 0 ? l->stride * l->count : l->offsets[l->count];
}

int port_layouts_test_add(const PortArchiveLayout* layout)
{
    int slot = g_layout_count - g_base_count;
    PortArchiveLayout* l;

    layouts_init();
    if (slot < 0 || slot >= MAX_TEST_LAYOUTS || g_layout_count >= MAX_LAYOUTS) {
        return 0;
    }
    snprintf(g_test_names[slot], sizeof(g_test_names[slot]), "%s", layout->path);
    l = &g_layouts[g_layout_count++];
    *l = *layout;
    l->path = g_test_names[slot];
    return 1;
}

void port_layouts_test_clear(void)
{
    layouts_init();
    g_layout_count = g_base_count;
}

/* ---- whole-file rules --------------------------------------------------------------------------------------------- */

/* First match wins. A cap is the size of the game's fixed buffer; see mods.md for the derivation of each. */
static const PortFileRule g_rules[] = {
    { "effect/*", 0, 0, 1,
      "REL code modules (effect/B_MODULE.MRG, Z_MODULE.MRG): code, and mods are data only",
      "src/game/effect_module.c" },
    { "y??.lsc", 0x4140, PORT_LSC_SIZE, 0,
      "mission script read into the script buffer (arena + 0x152720, the next buffer starts 0x4140 bytes on); the file is 0x4130 "
      "bytes (sizeof(MissionScript)) and the port swaps its 16-bit fields by that layout, so no other size is converted",
      "src/game/hud.c map_get_script / save_get_ctx; read at hub.c:156 and map.c:437; port/src/file_convert.c" },
    { "s??.lsc", 0x4140, PORT_LSC_SIZE, 0, "mission script (see y??.lsc)", "src/game/hud.c map_get_script" },
    { "j??.lsc", 0x4140, PORT_LSC_SIZE, 0, "mission script (see y??.lsc)", "src/game/hud.c map_get_script" },
    { "dbg.lsc", 0x4140, PORT_LSC_SIZE, 0, "debug mission script (see y??.lsc); not on the disc", "src/game/map.c:420" },
    { "map???_map_???.dat", 0xA120, PORT_TERRAIN_SIZE, 0,
      "terrain read into arena + 0x148000; the world map buffer starts 0xA120 bytes on; the port swaps the 8281 heights by the "
      "layout of exactly that size",
      "src/game/hud.c map_get_terrain_file / map_get_world_file; port/src/file_convert.c" },
    { "map???w.dat", 0x600, PORT_WORLD_SIZE, 0,
      "world map file read into arena + 0x152120; the script buffer starts 0x600 bytes on; the file is 1236 bytes and the port "
      "swaps its 309 floats by that layout",
      "src/game/hud.c map_get_world_file / map_get_script; port/src/file_convert.c" },
    { "icon/card_?.bin", 0x4000, 0, 0,
      "memory card banner and icons read into the save image's icon area (0x4000 bytes of banner and icons)",
      "src/game/save.c:258-262" },
    { "texture/picture.mrg", 0x1D0000, 0, 0,
      "the card menu reads the whole archive into arena + 0xB68000, 0x1D0000 bytes below the heap (arena + 0xD38000); "
      "the pictures are also read one by one at index * 0x1240",
      "src/game/card_menu.c:309, src/game/dvd_file.c:106" },
    { "model/battle??.mrg", 0x2000000, 0, 0,
      "the whole file is read into the scene buffer (on the console arena + 0xB68000, 0x1D0000 bytes below the heap; on the PC a buffer of "
      "its own, port_scene_buffer, 0x2000000 bytes) and cut by the offset table g_arena_scene_offsets; "
      "bytes past the table's last offset are never used",
      "src/game/model.c model_load_scene" },
    { "model/local??.mrg", 0x2000000, 0, 0,
      "as BATTLEnn.MRG, with the offset table g_stage_scene_offsets", "src/game/model.c model_load_scene" },
    { "sd_intr/sectl.mrg", 0x10000, 0, 0,
      "the whole file is read into the cue array (256 slots of 0x100 bytes); single slots are read by range",
      "src/game/sound_if.c:244, sound_if.h SndIfState::cues" },
    { "model/monster.mrg", 0, 0, 0,
      "read by range only (offset index << 19, 0x80000 bytes): any file size works",
      "src/game/model.c model_load" },
    { "model/scene.mrg", 0, 0, 0,
      "read by range only (the event script's own offsets, the game stops a scene that does not fit its arena)",
      "src/game/event.c" },
    { "texture/*.mrg", 0, 0, 0,
      "read by range only (one record at a time, the loader allocates the buffer from the record size)",
      "src/game/asset_path.c asset_load" },
    { "sd_intr/*", 0, 0, 0,
      "the sound driver reads headers into fixed arrays (grp.pac 0x300 bytes, str.pac 0x160) and the rest by the offsets "
      "those headers give: a replacement must be self-consistent",
      "src/sound/sd_loader.cpp" },
    { "sd_strm/*", 0, 0, 0, "the sound driver streams by the offsets the pack header gives", "src/sound/sd_loader.cpp" },
    { "movie/*.thp", 0, 0, 0,
      "THP stream: the player allocates its frame buffers from the header's max_buffer_size and reads frame by frame",
      "src/game/thp.c:418" },
};

int port_file_rules_count(void)
{
    return (int)(sizeof(g_rules) / sizeof(g_rules[0]));
}

const PortFileRule* port_file_rules_at(int index)
{
    return index >= 0 && index < port_file_rules_count() ? &g_rules[index] : NULL;
}

int port_glob_match(const char* p, const char* s)
{
    const char* star = NULL;
    const char* resume = NULL;

    while (*s != '\0') {
        if (*p == '*') {
            star = p++;
            resume = s;
        } else if (*p == '?' || *p == *s) {
            p++;
            s++;
        } else if (star != NULL) {
            p = star + 1;
            s = ++resume;
        } else {
            return 0;
        }
    }
    while (*p == '*') {
        p++;
    }
    return *p == '\0';
}

const PortFileRule* port_file_rule_find(const char* path)
{
    char key[160];
    int i;

    if (port_path_key(path, key, sizeof(key)) == 0) {
        return NULL;
    }
    for (i = 0; i < port_file_rules_count(); i++) {
        char pat[64];

        port_path_key(g_rules[i].pattern, pat, sizeof(pat));
        if (port_glob_match(pat, key)) {
            return &g_rules[i];
        }
    }
    return NULL;
}
