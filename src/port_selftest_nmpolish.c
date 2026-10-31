/*
 * Self test of the new-mission polish (lane NMPOLISH, port/docs/new-missions.md and new-maps.md): mission keys and their entries, the
 * save's mission record and the keyed clamp (in-mission saves, finished stories, saves without a record), the per-mod renumbering of the
 * mods' own lines 0x4000..0x7FFF and the ids rewritten in their scripts (new missions and whole-file y05.lsc), the new missions' own hub
 * icons, the base names of new stages and their defaults, and Apply now's check. Synthetic files only (no game data); everything is put
 * back. Called from port_selftest.c (--selftest).
 */
#include "port_loop.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <dolphin/dvd.h>
#include <game/card_data.h>
#include <game/game.h>
#include <game/marshal.h>
#include <game/save.h>

#include "file_convert.h"
#include "port_data_tables.h"
#include "port_mission_select.h"
#include "port_missions.h"
#include "port_mods.h"
#include "port_mods_fs.h"
#include "port_stages.h"
#include "port_text.h"

int port_save_image_in(SaveCtx* ctx, u8* header, u8* data); /* port_monsters.c */
void port_save_image_out(u8* data, u32 size);

static int failures;
static char g_tmp[560];

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

static void put_raw(const char* rel, const void* data, size_t n)
{
    char path[900];
    char* p;
    SDL_IOStream* io;

    snprintf(path, sizeof(path), "%s/%s", g_tmp, rel);
    for (p = path + strlen(g_tmp) + 1; *p != '\0'; p++) {
        if (*p == '/') {
            *p = '\0';
            SDL_CreateDirectory(path);
            *p = '/';
        }
    }
    io = SDL_IOFromFile(path, "wb");
    if (io != NULL) {
        SDL_WriteIO(io, data, n);
        SDL_CloseIO(io);
    }
}

static void put_text(const char* rel, const char* text)
{
    put_raw(rel, text, strlen(text));
}

static int text_is(int msg, const char* want)
{
    char text[400];
    int plain = 0;

    return port_text_decode(msg, text, sizeof(text), &plain) >= 0 && strcmp(text, want) == 0;
}

static int has_conflict(const PortModIndex* idx, const char* needle)
{
    char line[400];
    int i;

    for (i = 0; port_mods_index_conflict(idx, i, line, sizeof(line)); i++) {
        if (strstr(line, needle) != NULL) {
            return 1;
        }
    }
    return 0;
}

static void be16(u8* p, int v)
{
    p[0] = (u8)(v >> 8);
    p[1] = (u8)v;
}

static int rd16(const u8* p)
{
    return (p[0] << 8) | p[1];
}

/* A minimal script (as port_selftest_newmission.c's): `tag` in header byte 1, victory message `win`, a second victory message 0x100
 * (a retail id), defeat messages none, and in mode 2 one dialogue (opcode 22) with message `say` and one with `say2`. */
static void make_script(u8* out, int tag, int win, int say, int say2)
{
    static const int kind[12] = { 0x4C, 0xFF, 0x4C, 0xFF, 0x4C, 0, 0, 0xFF, 0x4C, 0, 0x4C, 0xFF };
    static const int mode[12] = { 0, 0, 1, 0, 2, 0, 0, 0, 3, 0, 4, 0 };
    int i;

    memset(out, 0, PORT_LSC_SIZE);
    out[0] = 1;
    out[1] = (u8)tag;
    for (i = 0; i < 8; i++) {
        memset(out + 0x11 + i * 0x11, 0xFF, 3);
    }
    memset(out + 0x9C, 0xFF, 12);
    be16(out + 0x9C, win);
    be16(out + 0x9E, 0x100);
    be16(out + 0x128, 0x130 + 7 * 16);
    be16(out + 0x12A, 0x130 + 10 * 16);
    for (i = 0; i < 12; i++) {
        u8* c = out + 0x130 + i * 16;

        c[0] = (u8)kind[i];
        if (kind[i] == 0x4C) {
            c[1] = 0x6B;
            c[3] = (u8)mode[i];
        } else if (kind[i] == 0xFF) {
            memset(c, 0xFF, 5);
        } else if (i == 5 || i == 6) {
            c[1] = 22; /* dialogue */
            be16(c + 2, i == 5 ? say : say2);
            c[4] = 0;
        } else {
            c[1] = 27; /* goto the main loop */
            be16(c + 2, 0x130 + 10 * 16);
        }
    }
}

static int dvd_read(const char* path, u8* buf)
{
    DVDFileInfo fi;
    int ok;

    if (!DVDOpen(path, &fi)) {
        return 0;
    }
    ok = DVDReadPrio(&fi, buf, (s32)PORT_LSC_SIZE, 0, 2) == (s32)PORT_LSC_SIZE;
    DVDClose(&fi);
    return ok;
}

static PortModIndex* install(PortModScan** scan, const char* dir, const char* order)
{
    char path[700];

    snprintf(path, sizeof(path), "%s/%s", g_tmp, dir);
    *scan = port_mods_scan(path);
    return port_mods_resolve(*scan, order, "", 1);
}

/* ---- the entries ------------------------------------------------------------------------------------------------------------- */

static void test_entries(void)
{
    PortDataEditList l = { 0 };
    PortTomlValue v;
    char err[400];

    memset(&v, 0, sizeof(v));
    v.kind = PTOML_STR;
    v.s = (char*)"MyMod-tower";
    check(port_data_resolve("mission.yugi.22", "key", &v, &l, err, sizeof(err)) && l.n == 1 && l.v[0].kind == PORT_EDIT_MISSION &&
              l.v[0].mission_attr == PORT_MISSION_ATTR_KEY && strcmp(l.v[0].text, "MyMod-tower") == 0,
          "entries: [mission.yugi.22] key = \"MyMod-tower\" is a new mission's key");
    port_data_edits_free(&l);
    v.s = (char*)"my mod/tower";
    check(!port_data_resolve("mission.yugi.22", "key", &v, &l, err, sizeof(err)) && strstr(err, "letters, digits") != NULL,
          "entries: a key with a space or '/' is refused");
    v.s = (char*)"0123456789012345678901234567890123456789012345678";
    check(!port_data_resolve("mission.yugi.22", "key", &v, &l, err, sizeof(err)) && strstr(err, "1 to 47") != NULL, "entries: a key of 49 characters is refused");
    v.s = (char*)"Retail";
    check(!port_data_resolve("mission.yugi.5", "key", &v, &l, err, sizeof(err)) && strstr(err, "only a new mission") != NULL,
          "entries: a retail mission has no key (refused)");
    v.kind = PTOML_INT;
    v.i = 300;
    check(port_data_resolve("mission.0.22", "icon.20.x", &v, &l, err, sizeof(err)) && l.n == 1 && l.v[0].mission_attr == PORT_MISSION_ATTR_ICON_X &&
              l.v[0].mission_icon == 20 && l.v[0].mission_value == 300,
          "entries: icon.20.x = 300 is a member of the new mission's own icon 20");
    port_data_edits_free(&l);
    check(!port_data_resolve("mission.0.22", "icon.19.x", &v, &l, err, sizeof(err)) && strstr(err, "20 to 31") != NULL &&
              !port_data_resolve("mission.0.22", "icon.32.x", &v, &l, err, sizeof(err)),
          "entries: icons 19 (a retail one) and 32 are refused");
    v.i = 640;
    check(!port_data_resolve("mission.0.22", "icon.20.x", &v, &l, err, sizeof(err)) && strstr(err, "0 to 639") != NULL, "entries: icon x 640 is refused");
    v.i = 0;
    check(!port_data_resolve("mission.0.22", "icon.20.image", &v, &l, err, sizeof(err)) && strstr(err, "1 to 19") != NULL, "entries: icon image 0 is refused");
    v.i = 20;
    check(!port_data_resolve("mission.0.22", "icon.20.image", &v, &l, err, sizeof(err)), "entries: icon image 20 is refused");
    v.i = 5;
    check(!port_data_resolve("mission.0.22", "icon.20.z", &v, &l, err, sizeof(err)) && !port_data_resolve("mission.0.22", "icon.20", &v, &l, err, sizeof(err)) &&
              !port_data_resolve("mission.0.3", "icon.20.image", &v, &l, err, sizeof(err)),
          "entries: an icon member that is not x, y or image, an icon without a member, and an icon of a retail mission are refused");
    v.kind = PTOML_STR;
    v.s = (char*)"Iron Keep";
    check(port_data_resolve("new_stage.27", "base.2.name", &v, &l, err, sizeof(err)) && l.n == 1 && l.v[0].kind == PORT_EDIT_TEXT &&
              l.v[0].ivalue == port_stage_base_msg_id(27, 2, 0) && l.v[0].stage_id == 27,
          "entries: [new_stage.27] base.2.name is the text of the stage's own base-name message");
    port_data_edits_free(&l);
    check(port_data_resolve("new_stage.23", "base.7.desc", &v, &l, err, sizeof(err)) && l.n == 1 && l.v[0].ivalue == port_stage_base_msg_id(23, 7, 1),
          "entries: base.7.desc of stage 23");
    port_data_edits_free(&l);
    check(!port_data_resolve("new_stage.27", "base.8.name", &v, &l, err, sizeof(err)), "entries: base 8 has no name (bases 0 to 7)");
}

/* ---- base names ------------------------------------------------------------------------------------------------------------- */

static void test_base_names(void)
{
    PortModScan* scan;
    PortModIndex* idx;
    int ok = 1, st, n;

    check(port_stage_base_msg(4, 3, 0) == 0x856 + 8 * 4 + 3 && port_stage_base_msg(22, 7, 1) == 0x90E + 8 * 22 + 7,
          "base names: the retail stages keep the game's own formula (0x856 / 0x90E + 8 * stage + node)");
    for (st = PORT_STAGE_NEW_FIRST; st <= PORT_STAGE_NEW_LAST; st++) {
        for (n = 0; n < 8; n++) {
            char want[16];

            snprintf(want, sizeof(want), "Base %d", n + 1);
            ok = ok && port_stage_base_msg(st, n, 0) >= PORT_MSG_STAGE_BASE_FIRST && text_is(port_stage_base_msg(st, n, 0), want) &&
                 text_is(port_stage_base_msg(st, n, 1), " ");
        }
    }
    check(ok, "base names: without a mod every base of stages 23-28 is named \"Base 1\" ... \"Base 8\" with an empty description (no other stage's text)");
    check(port_stage_base_msg(27, 8, 0) == 1 && port_stage_base_msg(27, -1, 1) == 1, "base names: a node past 7 of a new stage reads the space message");

    put_text("bn/stage/data/stage.toml", "[new_stage.27]\ndonor = 0\nbase.0.name = \"Iron Keep\"\nbase.0.desc = \"The enemy's last stronghold.\"\n"
                                         "base.3.name = \"Mill\"\n");
    idx = install(&scan, "bn", "stage");
    port_mods_install(idx);
    check(text_is(port_stage_base_msg(27, 0, 0), "Iron Keep") && text_is(port_stage_base_msg(27, 0, 1), "The enemy's last stronghold.") &&
              text_is(port_stage_base_msg(27, 3, 0), "Mill") && text_is(port_stage_base_msg(27, 1, 0), "Base 2") && text_is(port_stage_base_msg(27, 3, 1), " ") &&
              port_stage_defined(27),
          "base names: the stage's entry names bases 0 and 3 and describes base 0; the others keep the defaults");
    check(text_is(port_stage_base_msg(28, 0, 0), "Base 1"),
          "base names: stage 28 keeps its defaults");
    port_mods_install(NULL);
    check(text_is(port_stage_base_msg(27, 0, 0), "Base 1"), "base names: uninstalled, stage 27's base 0 is \"Base 1\" again");
    port_mods_scan_free(scan);
}

/* ---- text renumbering, keys, icons ------------------------------------------------------------------------------------------ */

static void test_two_mods(void)
{
    static u8 a[PORT_LSC_SIZE], b[PORT_LSC_SIZE], b5[PORT_LSC_SIZE], buf[PORT_LSC_SIZE];
    PortModScan* scan;
    PortModIndex* idx;
    char name[80];
    int x = 0, y = 0, image = 0;

    make_script(a, 23, 0x4000, 0x4001, 0x4009);
    make_script(b, 22, 0x4000, 0x4001, 0xFFFF);
    make_script(b5, 5, 0x4001, 0x4000, 0x100);
    put_raw("tm/ModA/missions/One.lsc", a, sizeof(a));
    put_text("tm/ModA/data/m.toml", "[mission.yugi.22]\nscript = \"missions/One.lsc\"\ntitle = \"A's mission\"\n"
                                    "icon.20.x = 300\nicon.20.y = 200\nicon.20.image = 5\nicon.21.x = 10\n"
                                    "[text]\n0x4000 = \"A wins\"\n0x4001 = \"A says hello\"\n");
    put_raw("tm/ModB/missions/b.lsc", b, sizeof(b));
    put_raw("tm/ModB/files/y05.lsc", b5, sizeof(b5));
    put_text("tm/ModB/data/m.toml", "[mission.seto.21]\nscript = \"missions/b.lsc\"\nkey = \"ModB-first\"\n"
                                    "[mission.yugi.22]\nkey = \"ModB-not-its-script\"\nicon.22.image = 3\n"
                                    "[text]\n0x4000 = \"B wins\"\n0x4001 = \"B says hello\"\n0x4002 = \"B's third\"\n");
    put_text("tm/ModC/data/t.toml", "[text]\n0x7FFF = \"too far\"\n");
    idx = install(&scan, "tm", "ModA|ModB|ModC");
    port_mods_install(idx);

    check(text_is(0x4000, "A wins") && text_is(0x4001, "A says hello") && text_is(0x4002, "B wins") && text_is(0x4003, "B says hello") &&
              text_is(0x4004, "B's third"),
          "text: two mods that both write 0x4000.. keep their own lines: ModA's are 0x4000-0x4001 (the first mod keeps its ids), ModB's "
          "0x4002-0x4004");
    check(!has_conflict(idx, "text.16384") && !has_conflict(idx, "text.16385"), "text: the two mods' 0x4000 and 0x4001 are no conflict");
    check(has_conflict(idx, "ModC") && has_conflict(idx, "do not fit"), "text: ModC's own lines up to 0x7FFF do not fit the room left: reported");
    check(dvd_read("newmission/y23.lsc", buf) && buf[1] == 23 && rd16(buf + 0x9C) == 0x4000 && rd16(buf + 0x9E) == 0x100 && rd16(buf + 0xA2) == 0xFFFF &&
              rd16(buf + 0x130 + 5 * 16 + 2) == 0x4001 && rd16(buf + 0x130 + 6 * 16 + 2) == 1,
          "text: ModA's script keeps 0x4000/0x4001 (win_msg, opcode 22), a retail id (0x100) and none (0xFFFF) stay, its unfilled 0x4009 reads "
          "the space message (1)");
    check(dvd_read("newmission/s22.lsc", buf) && buf[1] == 22 && rd16(buf + 0x9C) == 0x4002 && rd16(buf + 0x130 + 5 * 16 + 2) == 0x4003 &&
              rd16(buf + 0x130 + 6 * 16 + 2) == 0xFFFF && rd16(buf + 0xA4) == 0xFFFF,
          "text: ModB's new-mission script is rewritten: win_msg 0x4000 -> 0x4002, opcode 22's 0x4001 -> 0x4003, 0xFFFF stays");
    check(dvd_read("y05.lsc", buf) && buf[1] == 5 && rd16(buf + 0x9C) == 0x4003 && rd16(buf + 0x130 + 5 * 16 + 2) == 0x4002 &&
              rd16(buf + 0x130 + 6 * 16 + 2) == 0x100,
          "text: ModB's whole-file y05.lsc is rewritten the same way (0x4001 -> 0x4003, 0x4000 -> 0x4002), its retail id stays");
    port_ms_mission_name(1, 21, name, sizeof(name));
    check(strncmp(name, "s22 (mod): B wins", 17) == 0, "text: the mission select names ModB's mission with its own victory line");
    port_ms_mission_name(0, 22, name, sizeof(name));
    check(strncmp(name, "y23 (mod): A wins", 17) == 0, "text: and ModA's with its own");

    check(strcmp(port_missions_key(0, 0), "moda/missions/one.lsc") == 0 && strcmp(port_missions_key(1, 0), "ModB-first") == 0 &&
              port_missions_key_hash_at(0, 0) == port_missions_key_hash("moda/missions/one.lsc"),
          "keys: ModA's mission has the default key (folder/script, lower case); ModB's its own key; a key ModB gives ModA's mission is not used");
    check(port_mission_hub_icon(0, 22, 20, &x, &y, &image) && x == 300 && y == 200 && image == 5 && !port_mission_hub_icon(0, 22, 21, &x, &y, &image) &&
              !port_mission_hub_icon(0, 22, 22, &x, &y, &image) && !port_mission_hub_icon(0, 5, 20, &x, &y, &image) &&
              !port_mission_hub_icon(0, 22, 19, &x, &y, &image),
          "icons: ModA's mission has its icon 20 at (300, 200) with picture 5; icon 21 (no image) and ModB's icon 22 for it (not its script's "
          "mod) are not drawn; a retail mission and the retail icon numbers have none");

    port_mods_install(NULL);
    check(!port_mission_hub_icon(0, 22, 20, &x, &y, &image) && port_missions_key(0, 0)[0] == '\0' && dvd_read("y05.lsc", buf) && rd16(buf + 0x9C) != 0x4003,
          "uninstall: no icons, no keys, y05.lsc is the disc's again");
    port_mods_scan_free(scan);
}

/* ---- saves ---------------------------------------------------------------------------------------------------------------- */

typedef struct Box {
    u8* mem;
    SaveCtx* ctx;
    u8* header;
    u8* data;
} Box;

static void box_init(Box* b)
{
    u8* image;
    u8* area;

    b->mem = (u8*)calloc(1, sizeof(SaveCtx) + 0x4400 + GAMEDATA_SAVE_FILE_SIZE + 0x2000);
    b->ctx = (SaveCtx*)b->mem;
    b->ctx->icon_area_size = 0x4200;
    b->ctx->data_size = GAMEDATA_SAVE_FILE_SIZE;
    image = (u8*)(((uintptr_t)(b->ctx + 1) + 0x1F) & ~(uintptr_t)0x1F);
    area = image + b->ctx->icon_area_size;
    b->header = (u8*)(((uintptr_t)area + 0x1F) & ~(uintptr_t)0x1F);
    b->data = area + 0x200;
}

static void box_save(Box* b, int story, int mission, int clear)
{
    GameData* g = (GameData*)b->data;

    memset(b->data, 0, GAMEDATA_SAVE_FILE_SIZE);
    memset(g->player.formation, 0xFF, sizeof(g->player.formation));
    g->story = (u8)story;
    g->mission = (u8)mission;
    g->story_clear = (u8)clear;
    port_save_image_out(b->data, b->ctx->data_size);
    save_checksum(b->ctx);
    ((SaveFileHeader*)b->header)->version = SAVEFILE_VERSION;
}

static int box_load(Box* b)
{
    return port_save_image_in(b->ctx, b->header, b->data) ? ((GameData*)b->data)->mission : -1;
}

static void write_mission_mod(const char* dir, const char* name, int n, const char* const* scripts)
{
    static u8 s[PORT_LSC_SIZE];
    char rel[200], toml[2000];
    size_t used = 0;
    int k;

    toml[0] = '\0';
    for (k = 0; k < n; k++) {
        make_script(s, 30 + k, 0x4000, 0xFFFF, 0xFFFF);
        snprintf(rel, sizeof(rel), "%s/%s/missions/%s", dir, name, scripts[k]);
        put_raw(rel, s, sizeof(s));
        used += (size_t)snprintf(toml + used, sizeof(toml) - used, "[mission.yugi.%d]\nscript = \"missions/%s\"\n", 22 + k, scripts[k]);
    }
    snprintf(rel, sizeof(rel), "%s/%s/data/m.toml", dir, name);
    put_text(rel, toml);
}

static void test_saves(void)
{
    static const char* const a12[2] = { "a1.lsc", "a2.lsc" };
    static const char* const a1b2[2] = { "a1.lsc", "b2.lsc" };
    static const char* const b1[1] = { "b1.lsc" };
    PortModScan* scan;
    PortModIndex* idx;
    Box b;
    GameData* g;

    box_init(&b);
    g = (GameData*)b.data;
    write_mission_mod("sv", "A", 2, a12);
    write_mission_mod("sv2", "A", 2, a1b2); /* the same folder name, its second mission changed */
    write_mission_mod("sv3", "B", 1, b1);

    /* with A (a1, a2) */
    idx = install(&scan, "sv", "A");
    port_mods_install(idx);
    box_save(&b, 0, 23, 0);
    check(memcmp(b.header + PORT_MISSION_REC_OFFSET, "FKMK", 4) == 0 && b.header[PORT_MISSION_REC_OFFSET + 7] == 2 &&
              ((SaveFileHeader*)b.header)->version == SAVEFILE_VERSION,
          "saves: a save records its story's two new missions' keys in the header block (version 2 stays)");
    check(box_load(&b) == 23, "saves: loaded with the same mods, the save in y24 stays in y24");
    port_mods_install(NULL);
    port_mods_scan_free(scan);

    /* with A' (a1, b2): y24 changed, y23 still matches */
    idx = install(&scan, "sv2", "A");
    port_mods_install(idx);
    check(box_load(&b) == 22, "saves: with y24 replaced by another mission (another key), the save in y24 continues at y23 (the last that matches)");
    port_mods_install(NULL);
    port_mods_scan_free(scan);

    /* with B (b1): nothing matches */
    idx = install(&scan, "sv", "A");
    port_mods_install(idx);
    box_save(&b, 0, 22, 0);
    port_mods_install(NULL);
    port_mods_scan_free(scan);
    idx = install(&scan, "sv3", "B");
    port_mods_install(idx);
    check(box_load(&b) == 21, "saves: a save made in mod A's y23, loaded with mod B's y23 at that index, continues at y22 (the last retail mission)");
    check(g->mission == 21, "saves: the clamped payload is at y22");
    port_mods_install(NULL);
    port_mods_scan_free(scan);

    /* without mods: a save in A's y23 continues at y22 */
    idx = install(&scan, "sv", "A");
    port_mods_install(idx);
    box_save(&b, 0, 22, 0);
    port_mods_install(NULL);
    port_mods_scan_free(scan);
    check(box_load(&b) == 21, "saves: without the mod, the save in y23 continues at y22");

    /* finished stories */
    idx = install(&scan, "sv", "A");
    port_mods_install(idx);
    box_save(&b, 0, 24, 1); /* the ending after a1, a2: Yugi's story cleared */
    check(box_load(&b) == 24, "saves: a finished story (at its ending, cleared) loaded with the same mods stays finished");
    port_mods_install(NULL);
    port_mods_scan_free(scan);
    idx = install(&scan, "sv2", "A");
    port_mods_install(idx);
    check(box_load(&b) == 23, "saves: finished with (a1, a2), loaded with (a1, b2): it continues at the new mission b2 it has not played (y24)");
    port_mods_install(NULL);
    port_mods_scan_free(scan);
    box_save(&b, 0, 22, 1); /* a retail clear-data save: no new missions */
    idx = install(&scan, "sv", "A");
    port_mods_install(idx);
    check(box_load(&b) == 22 && port_mission_is_ending(0, 24), "saves: a retail clear-data save loaded with a mod's missions continues into them (y23)");
    box_save(&b, 0, 24, 1);
    port_mods_install(NULL);
    port_mods_scan_free(scan);
    check(box_load(&b) == 22, "saves: finished with a mod's missions, loaded without them: the finished story (mission 22)");

    /* saves without a record (an earlier build's) work by index */
    box_save(&b, 2, 5, 0);
    memset(b.header + PORT_MISSION_REC_OFFSET, 0, PORT_MISSION_REC_SIZE);
    check(box_load(&b) == 5, "saves: a save without a record in a retail mission loads as it is");
    idx = install(&scan, "sv", "A");
    port_mods_install(idx);
    box_save(&b, 0, 22, 0);
    port_mods_install(NULL);
    port_mods_scan_free(scan);
    idx = install(&scan, "sv3", "B");
    port_mods_install(idx);
    b.header[PORT_MISSION_REC_OFFSET + 9] ^= 0x55; /* a damaged record (its check fails): ignored */
    check(box_load(&b) == 22, "saves: a damaged record is ignored: by index, B's y23 is taken for the save's y23 (as before the keys)");
    port_mods_install(NULL);
    port_mods_scan_free(scan);
    free(b.mem);
}

/* ---- Apply now ------------------------------------------------------------------------------------------------------------ */

static void test_apply(void)
{
    PortModScan* scan;
    PortModIndex* idx;
    static const char* const a12[2] = { "a1.lsc", "a2.lsc" };
    int scene = g_sys.cur_scene, story = g_game.story, mission = g_game.mission;
    int n[PORT_STORIES] = { 0, 0, 0 };
    uint64_t keys[PORT_STORIES][PORT_NEW_MISSION_MAX];
    char why[300];

    memset(keys, 0, sizeof(keys));
    write_mission_mod("ap", "A", 2, a12);
    idx = install(&scan, "ap", "A");
    port_mods_install(idx);
    g_sys.cur_scene = SCENE_MAP;
    g_game.story = 0;
    g_game.mission = 22;
    n[0] = 2;
    keys[0][0] = port_missions_key_hash("a/missions/a1.lsc");
    keys[0][1] = port_missions_key_hash("a/missions/a2.lsc");
    check(port_missions_apply_ok(n, (const uint64_t(*)[PORT_NEW_MISSION_MAX])keys, why, sizeof(why)),
          "apply: in the map of y23, a set that keeps y23 as it is may be applied");
    keys[0][1] = 7;
    check(port_missions_apply_ok(n, (const uint64_t(*)[PORT_NEW_MISSION_MAX])keys, why, sizeof(why)), "apply: a change of a later mission (y24) may be applied");
    keys[0][0] = 7;
    check(!port_missions_apply_ok(n, (const uint64_t(*)[PORT_NEW_MISSION_MAX])keys, why, sizeof(why)) && strstr(why, "mission 23") != NULL,
          "apply: a set that puts another mission at y23 is refused, with the reason");
    n[0] = 0;
    check(!port_missions_apply_ok(n, (const uint64_t(*)[PORT_NEW_MISSION_MAX])keys, why, sizeof(why)) && strstr(why, "ending") != NULL,
          "apply: a set without the mod (y23 would become the ending) is refused");
    g_game.mission = 5;
    check(port_missions_apply_ok(n, (const uint64_t(*)[PORT_NEW_MISSION_MAX])keys, why, sizeof(why)), "apply: in a retail mission it may be applied");
    g_game.mission = 22;
    g_sys.cur_scene = SCENE_TITLE;
    check(port_missions_apply_ok(n, (const uint64_t(*)[PORT_NEW_MISSION_MAX])keys, why, sizeof(why)), "apply: at the title screen it is never refused");
    port_mods_install(NULL);
    g_sys.cur_scene = SCENE_HUB;
    g_game.mission = 22; /* no mods: the ending */
    n[0] = 1;
    check(!port_missions_apply_ok(n, (const uint64_t(*)[PORT_NEW_MISSION_MAX])keys, why, sizeof(why)),
          "apply: in the hub at the story's ending, a set that adds a mission there is refused");
    g_sys.cur_scene = scene;
    g_game.story = (u8)story;
    g_game.mission = (u8)mission;
    port_mods_scan_free(scan);
}

int port_selftest_nmpolish(void)
{
    char tmp[300];

    failures = 0;
    if (!port_fs_temp_dir(tmp, sizeof(tmp))) {
        check(0, "nmpolish: no temp folder");
        return failures;
    }
    snprintf(g_tmp, sizeof(g_tmp), "%syugioh_fk_nmpolish_%u", tmp, (unsigned)(time(NULL) ^ (unsigned)clock()));
    port_fs_remove_tree(g_tmp);
    SDL_CreateDirectory(g_tmp);

    test_entries();
    test_base_names();
    test_two_mods();
    test_saves();
    test_apply();

    port_mods_install(NULL);
    port_fs_remove_tree(g_tmp);
    printf("[selftest] nmpolish: %d failure(s)\n", failures);
    return failures;
}
