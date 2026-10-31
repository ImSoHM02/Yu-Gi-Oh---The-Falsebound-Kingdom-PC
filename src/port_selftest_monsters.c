/*
 * Self test of new monsters (mods stage 3, port_monsters.c): the id tests the game code goes through (card.h MON_*), the PC tables and
 * the game's own getters for retail and new ids, `[new_monster.<key>]` entries (checks and refusals), the id plan of a set of mods
 * (fixed ids, load order, missing donors), the copy of the donor and the mod's changes, the texts after the bank, the art donor, the
 * own model and picture records, and the save hooks of save.c (version 2 key table, a monster that moved or whose mod is gone, a
 * version 1 file of an earlier PC build). Synthetic mods in a scratch folder only; everything is put back to the originals.
 * Called from port_selftest.c (--selftest).
 */
#include "port_loop.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <game/card.h>
#include <game/save.h>

#include "port_data_tables.h"
#include "port_mods.h"
#include "port_mods_data.h"
#include "port_mods_fs.h"
#include "port_monsters.h"
#include "port_text.h"
#include "tpl_convert.h"

#include <game/asset_path.h>
void port_asset_picture_stats(unsigned* registered, int* live); /* asset_host.c */

/* the writable tables (port_data_tables.c) */
extern MonsterDef monster_defs[MONSTER_CAP];
extern u16 monster_card_numbers[MONSTER_CAP + 1];

/* the game's getters and accessors (card_data.c), and save.c's checksum */
int monster_card_number(int id);
int monster_from_card_number(int card);
int monster_slot_mask_bit(int id, int bit);
int monster_get_size(int id, float* out);
const MonsterDef* monster_def_get(int id);
MonsterRoster* roster_get(int side, int id);
int save_checksum(SaveCtx* ctx);
void port_save_image_out(u8* data, u32 size);
int port_save_image_in(SaveCtx* ctx, u8* header, u8* data);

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
        if (n > 0) {
            SDL_WriteIO(io, data, n);
        }
        SDL_CloseIO(io);
    }
}

static void put_text(const char* rel, const char* text)
{
    put_raw(rel, text, strlen(text));
}

static int find_mod(const PortModScan* scan, const char* name)
{
    int i, n = port_mods_scan_count(scan);
    PortModUi ui;

    for (i = 0; i < n; i++) {
        if (port_mods_scan_get(scan, i, &ui) && strcmp(ui.name, name) == 0) {
            return i;
        }
    }
    return -1;
}

static int has_message(const PortModScan* scan, int pos, int level, const char* needle)
{
    int i, lv;
    char text[500];

    for (i = 0; port_mods_scan_message(scan, pos, i, &lv, text, sizeof(text)); i++) {
        if (lv == level && strstr(text, needle) != NULL) {
            return 1;
        }
    }
    return 0;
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

static int text_is(int msg, const char* want)
{
    char text[400];
    int plain = 0;

    return port_text_decode(msg, text, sizeof(text), &plain) >= 0 && strcmp(text, want) == 0;
}

static int roster_count(void)
{
    int i, n = 0;

    MON_FOR_ROSTER(i) {
        n++;
    }
    return n;
}

/* ---- the id tests of card.h and the tables without mods -------------------------------------------------------------- */

static void test_retail(void)
{
    int i, roster_ok = 1, model_only_ok = 1, new_ok = 1;
    float size[3];

    port_mods_install(NULL);
    for (i = 0; i < 0x100; i++) {
        int is_roster = MON_IS_ROSTER(i);
        int not_def = MON_NOT_DEF(i);

        if (i < ROSTER_COUNT) {
            roster_ok &= is_roster && !not_def && !MON_NOT_ROSTER(i);
        } else if (i < MONSTER_COUNT) {
            model_only_ok &= !is_roster && !not_def && MON_NOT_ROSTER(i);
        } else {
            new_ok &= !is_roster && not_def && MON_NOT_ROSTER(i);
        }
    }
    check(MONSTER_NONE == 0xFF && MONSTER_CAP == 0xFF && ROSTER_CAP == 0xFF, "ids: on PC MONSTER_NONE is 0xFF and the id tables have room for ids up to 0xFE");
    check(roster_ok, "ids: 0..0xB0 are roster monsters with a definition");
    check(model_only_ok, "ids: 0xB1..0xBA are model-only entries with a definition (not roster monsters)");
    check(new_ok, "ids: with no mod, 0xBB..0xFF are neither (MONSTER_NONE included)");
    check(!MON_NOT_ROSTER(-1) && !MON_IS_ROSTER(-1), "ids: -1 (\"unchanged\" in formation_set) is not clamped to MONSTER_NONE, as on the console");
    check(roster_count() == ROSTER_COUNT, "ids: the roster loop (MON_FOR_ROSTER) visits the 177 retail roster ids");
    check(monster_def_get(0xBA) != NULL && monster_def_get(0xBB) == NULL && monster_def_get(MONSTER_NONE) == NULL && monster_slot_mask_bit(0xBB, 2) == -1 &&
              monster_get_size(0xBB, size) == 0,
          "getters: retail ids have definitions, new ids without a mod and MONSTER_NONE have none");
    check(monster_card_number(0xBB) == 9999 && monster_card_number(MONSTER_NONE) == 9999 && monster_card_numbers[MONSTER_NONE] == 0x378,
          "card numbers: new ids without a mod have none (9999); the blank card 0x378 sits at MONSTER_NONE");
    check(monster_from_card_number(0x378) == MONSTER_NONE && monster_from_card_number(9999) == MONSTER_NONE && monster_from_card_number(monster_card_number(6)) == 6,
          "card numbers: the blank card and unknown cards give MONSTER_NONE (the console's blank index), a retail card its id");
    check(port_mon_picture(MONSTER_NONE, MONSTER_NONE) == 0xBB && port_mon_picture(6, 6) == 6 && port_mon_picture(0xBB, 0xBB) == -1,
          "pictures: MONSTER_NONE reads the blank picture 0xBB, a retail id its own record, an undefined id none");
    check(roster_get(0, 0xB0) != NULL && roster_get(0, 0xB4) != NULL && roster_get(0, 0xB1) == NULL && roster_get(0, 0xBB) == NULL &&
              roster_get(0, MONSTER_NONE) == NULL,
          "roster: retail ids and the aliases 0xB4..0xB6 have records, 0xB1 and undefined new ids none");
    check(port_mon_msg(6, 6 + 0xB7) == 6 + 0xB7 && port_mon_art(6) == 6 && port_mon_msg(0xBB, 0xBB + 0xB7) == 0xBB + 0xB7,
          "texts and art: retail ids keep the game's formulas and their own art");
    check(GAME_OFFSETOF(PlayerData, marshals) == (uintptr_t)ROSTER_CAP * sizeof(MonsterRoster) &&
              ((uintptr_t)0xB1 * sizeof(MonsterRoster)) % 4 == 0,
          "saves: the PC roster has ROSTER_CAP records and the marshals follow it directly (the version 1 conversion moves them by 0x618 bytes)");
    check(GAMEDATA_SAVE_FILE_SIZE <= 0x1C00 && GAMEDATA_SAVE_SIZE > 0x114C,
          "saves: the version 2 payload still fits the card file's three blocks (0x4200 + 0x200 + the payload rounded to 0x200)");
}

/* ---- mods with new monsters ------------------------------------------------------------------------------------------ */

static void test_mods(void)
{
    char path[640];
    PortModScan* scan;
    PortModIndex* idx;
    PortModUi ui;
    uint8_t tpl[256], hsd[600];
    size_t tpl_n = port_selftest_synth_tpl(tpl, sizeof(tpl));
    size_t hsd_n = port_selftest_synth_hsd(hsd, sizeof(hsd));
    int a, b, c, d, id_d, id_f, id_o;

    put_text("nm/drake/data/monsters.toml",
             "[new_monster.drake]\n"
             "donor = 6\n"
             "base_hp = 4321\n"
             "trait.1.value = 77\n"
             "name = \"Test Drake\"\n"
             "trait.2.name = \"Drake Scale\"\n"
             "special2_desc = \"A long text\\nwith a line break\"\n"
             "[new_monster.fixed]\n"
             "donor = 1\n"
             "id = 0xF0\n"
             "card_number = 4444\n");
    put_text("nm/later/data/more.toml",
             "[new_monster.drake]\n"
             "base_atk = 1234\n" /* a later mod changes a member of the drake */
             "[new_monster.orphan]\n"
             "base_hp = 1\n"); /* no donor in any mod */
    put_text("nm/bad/data/bad.toml",
             "[new_monster.aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa]\ndonor = 1\n"
             "[new_monster.x1]\ndonor = 0xB1\n"
             "[new_monster.x2]\ndonor = 2\nid = 0xBA\n"
             "[new_monster.x3]\ndonor = 2\nbogus = 5\n"
             "[new_monster.x4]\ndonor = 2\nmodel = \"../escape.dat\"\n"
             "[new_monster.x5]\ndonor = 2\npicture = \"missing.tpl\"\n"
             "[new_monster.x6]\ndonor = 2\npicture = \"art/big.tpl\"\n");
    {
        uint8_t big[0x1300];

        memset(big, 0, sizeof(big));
        memcpy(big, tpl, tpl_n);
        put_raw("nm/bad/art/big.tpl", big, sizeof(big));
    }
    put_text("nm/zart/data/art.toml",
             "[new_monster.artful]\n"
             "donor = 4\n"
             "model = \"art/m.dat\"\n"
             "picture = \"art/p.tpl\"\n");
    put_raw("nm/zart/art/m.dat", hsd, hsd_n);
    put_raw("nm/zart/art/p.tpl", tpl, tpl_n);
    snprintf(path, sizeof(path), "%s/nm", g_tmp);
    scan = port_mods_scan(path);
    a = find_mod(scan, "drake");
    b = find_mod(scan, "later");
    c = find_mod(scan, "bad");
    d = find_mod(scan, "zart");
    check(a >= 0 && b >= 0 && c >= 0 && d >= 0, "scan: four synthetic mods with new monsters found");
    port_mods_scan_get(scan, c, &ui);
    check(has_message(scan, c, 2, "1 to 47 characters") && has_message(scan, c, 2, "donor needs an integer from 0 to 176") &&
              has_message(scan, c, 2, "id needs an integer from 187 to 254") && has_message(scan, c, 2, "no member \"bogus\"") &&
              has_message(scan, c, 2, "not a usable path") && has_message(scan, c, 2, "does not exist") && has_message(scan, c, 2, "1 to 4672"),
          "scan: a key that is too long, a donor that is no roster monster, an id outside 187..254, an unknown member, a path that leaves the mod, a missing "
          "file and a picture larger than its record are refused with their reasons");
    port_mods_scan_get(scan, d, &ui);
    check(ui.refused == 0, "scan: a new monster's own model (an HSD archive) and picture (a TPL) pass the record checks");

    idx = port_mods_resolve(scan, "drake|later|bad|zart", "", 1);
    check(has_conflict(idx, "new_monster.orphan") && has_conflict(idx, "no mod gives it a donor"), "plan: a key that no mod gives a donor is reported");
    port_mods_install(idx);
    id_f = port_monsters_find("fixed");
    id_d = port_monsters_find("drake");
    id_o = port_monsters_find("artful");
    check(id_f == 0xF0 && id_d == 0xBB, "plan: a fixed id is kept; the first automatic id is 0xBB (187)");
    check(port_monsters_find("x2") == 0xBC && port_monsters_find("x3") == 0xBD && port_monsters_find("x6") == 0xC0 && id_o == 0xC1 &&
              port_monsters_find("orphan") < 0 && port_monsters_find("x1") < 0,
          "plan: the other ids follow in load order (a refused entry of a key does not stop the key), a key without a donor gets none");
    check(port_monsters_count() == 8 && roster_count() == ROSTER_COUNT + 8, "plan: eight new monsters are defined and the roster loop visits them");
    check(MON_IS_ROSTER(id_d) && !MON_NOT_DEF(id_d) && !MON_IS_ROSTER(0xC2) && MON_NOT_DEF(0xEF) && MON_IS_ROSTER(0xF0) && !MON_IS_ROSTER(0xF1),
          "ids: defined new ids are roster monsters, the ids between them that nobody defined are not");
    check(monster_def_get(id_d) == &monster_defs[id_d] && monster_defs[id_d].base_hp == 4321 && monster_defs[id_d].base_atk == 1234 &&
              monster_defs[id_d].trait[1].value == 77 && monster_defs[id_d].base_def == monster_defs[6].base_def &&
              monster_defs[id_d].slot_mask == monster_defs[6].slot_mask && monster_defs[id_d].fxm.w.fx_module == monster_defs[6].fxm.w.fx_module,
          "definition: the donor's MonsterDef with the mods' changes (a later mod's member too); the rest is the donor's");
    check(monster_defs[6].base_hp != 4321, "definition: the donor itself is unchanged");
    check(monster_card_number(id_d) == monster_card_number(6) && monster_from_card_number(monster_card_number(id_d)) == 6 && monster_card_number(id_f) == 4444,
          "card numbers: a new monster borrows its donor's (so the lookup finds the donor's model), a mod can give it its own");
    check(port_mon_art(id_d) == 6 && port_mon_art(id_f) == 1, "art: sound bank, cue slot and basic-attack module are the donor's");
    {
        int name = MON_MSG(id_d, id_d + 0xB7);
        int t0 = MON_MSG(id_d, id_d * 3 + 0 + 0x321);
        int t2 = MON_MSG(id_d, 0x321 + id_d * 3 + 2);
        int s1 = MON_MSG(id_d, id_d + 0x1AB);
        int d2 = MON_MSG(id_d, id_d + 0x747);
        int fname = MON_MSG(id_f, id_f + 0xB7);

        check(name >= port_text_message_count() && name < port_text_total_count() && t2 == name + 3 && d2 == name + 7,
              "texts: a new monster's eight messages follow the retail bank, in the order name, traits 0..2, specials, descriptions");
        check(text_is(name, "Test Drake") && text_is(t2, "Drake Scale") && text_is(d2, "A long text\nwith a line break"),
              "texts: the mod's name, trait name and description are the monster's");
        check(text_is(t0, "") == 0 && port_mon_msg(id_d, id_d * 3 + 0x321) == t0 && t0 == name + 1, "texts: a trait name formula gives the trait's message");
        {
            uint16_t a1[300], a2[300];
            int n1 = port_text_codes(s1, a1, 300), n2 = port_text_codes(6 + 0x1AB, a2, 300);
            int n3 = port_text_codes(fname, a1, 300), n4 = port_text_codes(1 + 0xB7, a2, 300);

            check(n1 == n2 && n1 > 0 && n3 == n4 && n3 > 0, "texts: a text the mod does not set is the donor's (special 1 of the drake, the name of the fixed monster)");
        }
    }
    {
        int32_t real = 187 * 0x80000;
        uint8_t* buf = (uint8_t*)malloc(0x1240);
        char mpath[48], ppath[48], name[0x80];
        int64_t got;

        check(port_monsters_model_own(id_o) && port_monsters_picture_own(id_o) && monster_card_number(id_o) == 1000 &&
                  monster_from_card_number(monster_card_number(id_o)) == id_o,
              "own art: a monster with its own model gets a card number of its own (the pool's first, 1000), so the lookup finds its id");
        check(port_mon_picture(id_o, id_o) == -1 && port_mon_picture(id_d, 6) == 6,
              "own art: its picture is no record of the archive (a file of its own), a borrowed picture is the donor's record");
        check(port_mods_virtual_length("Model/MONSTER.MRG", real) == real && port_mods_virtual_length("Texture/PICTURE.MRG", 188 * 0x1240) == 188 * 0x1240,
              "own art: Model/MONSTER.MRG and Texture/PICTURE.MRG keep the disc's length");
        port_monsters_file_path(id_o, 0, mpath, sizeof(mpath));
        port_monsters_file_path(id_o, 1, ppath, sizeof(ppath));
        check(port_mods_live_whole_size(mpath) == (int64_t)hsd_n && port_mods_live_whole_size(ppath) == (int64_t)tpl_n,
              "own art: its model and picture are files of their own (Model/NEWMON/.., Texture/NEWMON/..) of the mod's sizes");
        check(port_mon_model_file(id_o, name, sizeof(name)) && strcmp(name, mpath) == 0 && !port_mon_model_file(id_d, name, sizeof(name)) &&
                  !port_mon_model_file(6, name, sizeof(name)),
              "own art: model_load reads that file for it, the console record for every other monster");
        memset(buf, 0xEE, 0x1240);
        got = port_mods_live_whole_read(ppath, buf, 0x1240);
        check(got == (int64_t)tpl_n && memcmp(buf, tpl, tpl_n) == 0, "own art: a read of its picture file gets the mod's file");
        free(buf);
    }
    /* pictures on demand (asset_host.c): the donor's picture registered as the card menu's archive does (an entry that does not own its
     * buffer), then the grid asks for the new monsters' pictures */
    if (asset_find(1, 6) == NULL) {
        uint8_t* be = (uint8_t*)malloc(tpl_n);
        size_t need;
        void* arena;
        TplPalette* pal = NULL;
        unsigned before, after;
        int live;

        memcpy(be, tpl, tpl_n);
        need = port_tpl_struct_bytes(be, tpl_n, 0);
        arena = need != 0 ? malloc(need) : NULL;
        if (arena != NULL) {
            pal = port_tpl_convert(be, tpl_n, 0, arena, need);
        }
        port_asset_picture_stats(&before, &live);
        if (pal != NULL && asset_register(1, 6, NULL, pal)) {
            TplDescriptor* dd = asset_get_image(1, (AssetSub)id_d, 0);
            TplDescriptor* od = asset_get_image(1, (AssetSub)id_o, 0);

            port_asset_picture_stats(&after, &live);
            check(dd != NULL && dd == &pal->descriptors[0] && od != NULL && od != dd && after == before + 2 && live >= 2,
                  "pictures: a borrowed picture is registered on the donor's member, an own picture from its file, the first time the game asks");
            check(asset_get_image(1, (AssetSub)id_d, 0) == dd && (port_asset_picture_stats(&after, &live), after == before + 2),
                  "pictures: the next ask finds the entry (no second registration)");
            asset_release(1, (AssetSub)id_d);
            asset_release(1, (AssetSub)id_o);
            asset_release(1, 6);
            port_asset_picture_stats(&after, &live);
            check(live == 0 && asset_get_image(1, (AssetSub)id_d, 0) == NULL,
                  "pictures: entries the game releases are gone; without the donor's member a borrowed picture is not registered");
        } else {
            check(0, "pictures: the synthetic TPL converts and registers");
        }
        free(arena);
        free(be);
    }

    /* the order decides the automatic ids */
    idx = port_mods_resolve(scan, "zart|drake|later|bad", "", 1);
    port_mods_install(idx);
    check(port_monsters_find("artful") == 0xBB && port_monsters_find("drake") == 0xBC && port_monsters_find("fixed") == 0xF0,
          "plan: with zart first its monster gets 0xBB and the drake the next id; the fixed id stays");
    {
        char mpath[48];

        port_monsters_file_path(0xBB, 0, mpath, sizeof(mpath));
        check(port_mods_live_whole_size(mpath) == (int64_t)hsd_n, "own art: the file follows the monster to its new id");
    }
    /* a disabled mod's monsters are gone, and the live formations that named them are emptied (Apply now) */
    {
        extern GameData g_game;
        Formation keep = g_game.player.formation[9];
        u8 rank_keep = g_game.ranking[4].monster[2].id;
        int drake_now = port_monsters_find("drake");

        g_game.player.formation[9].monster[0] = 7;
        g_game.player.formation[9].monster[1] = (u8)drake_now;
        g_game.player.formation[9].monster[2] = MONSTER_NONE;
        g_game.ranking[4].monster[2].id = (u8)drake_now;
        idx = port_mods_resolve(scan, "drake|later|bad|zart", "drake|bad|zart", 1);
        port_mods_install(idx);
        check(g_game.player.formation[9].monster[0] == 7 && g_game.player.formation[9].monster[1] == MONSTER_NONE &&
                  g_game.player.formation[9].monster[2] == MONSTER_NONE && g_game.ranking[4].monster[2].id == 0xFF,
              "install: a formation slot and a ranking entry of the live game that named a monster no mod defines any more are emptied");
        g_game.player.formation[9] = keep;
        g_game.ranking[4].monster[2].id = rank_keep;
    }
    check(port_monsters_count() == 0 && port_monsters_find("drake") < 0 && roster_count() == ROSTER_COUNT && monster_def_get(0xBB) == NULL &&
              monster_card_number(0xBB) == 9999,
          "install: with the defining mods disabled no new monster is left, and the tables are the retail ones again");
    port_mods_install(NULL);
    port_mods_scan_free(scan);
}

/* ---- saves -------------------------------------------------------------------------------------------------------------- */

typedef struct SaveBox {
    uint8_t* mem;
    SaveCtx* ctx;
    uint8_t* header;
    uint8_t* data;
} SaveBox;

static void box_init(SaveBox* b)
{
    uint8_t* image;
    uint8_t* area;

    b->mem = (uint8_t*)calloc(1, sizeof(SaveCtx) + 0x8000);
    b->ctx = (SaveCtx*)b->mem;
    b->ctx->icon_area_size = 0x4200;
    b->ctx->data_size = GAMEDATA_SAVE_FILE_SIZE;
    b->ctx->data_size_aligned = (b->ctx->data_size + 0x1FF) & ~0x1FF;
    image = (uint8_t*)(((uintptr_t)(b->ctx + 1) + 0x1F) & ~(uintptr_t)0x1F);
    area = image + b->ctx->icon_area_size;
    b->header = (uint8_t*)(((uintptr_t)area + 0x1F) & ~(uintptr_t)0x1F);
    b->data = area + 0x200;
}

/* As the game's write: the payload, the key table hook, the checksum, the version. */
static void box_write(SaveBox* b, int version)
{
    port_save_image_out(b->data, b->ctx->data_size);
    save_checksum(b->ctx);
    ((SaveFileHeader*)b->header)->version = (u16)version;
}

static MonsterRoster* rec(uint8_t* data, int id)
{
    return (MonsterRoster*)(data + GAME_OFFSETOF(GameData, player.roster) + (size_t)id * sizeof(MonsterRoster));
}

static uint8_t* formation(uint8_t* data, int f)
{
    return data + GAME_OFFSETOF(GameData, player.formation[f].monster);
}

static void test_saves(void)
{
    char path[640];
    PortModScan* scan;
    PortModIndex* idx;
    SaveBox b;
    int drake, i;

    put_text("sv/one/data/m.toml", "[new_monster.drake]\ndonor = 6\nbase_hp = 4321\n");
    put_text("sv/two/data/m.toml", "[new_monster.first]\ndonor = 1\n");
    snprintf(path, sizeof(path), "%s/sv", g_tmp);
    scan = port_mods_scan(path);

    /* saved with the drake at 0xBB, in formation 2 and in the ranking */
    idx = port_mods_resolve(scan, "one|two", "two", 1);
    port_mods_install(idx);
    drake = port_monsters_find("drake");
    box_init(&b);
    rec(b.data, drake)->hp = 4321;
    rec(b.data, drake)->exp = 777;
    rec(b.data, 5)->exp = 55;
    formation(b.data, 2)[0] = 5;
    formation(b.data, 2)[1] = (u8)drake;
    formation(b.data, 2)[2] = MONSTER_NONE;
    ((GameData*)b.data)->ranking[0].monster[1].id = (u8)drake;
    memset(b.data + GAMEDATA_SAVE_SIZE, 0xAB, b.ctx->data_size - GAMEDATA_SAVE_SIZE);
    box_write(&b, SAVEFILE_VERSION);
    check(drake == 0xBB && ((GameData*)b.data)->player.mon_key[0][0] != 0 && b.data[GAMEDATA_SAVE_SIZE] == 0 &&
              b.data[b.ctx->data_size - 1] == 0,
          "save: the image holds the drake's key hash at its id and zeros past the payload (no host pointers of slot 0)");
    check(port_save_image_in(b.ctx, b.header, b.data) == 1 && formation(b.data, 2)[1] == drake && rec(b.data, drake)->exp == 777,
          "load: the same mods: the checksum passes and nothing moves");

    /* loaded with another new monster in front: the drake is 0xBC now */
    box_write(&b, SAVEFILE_VERSION);
    idx = port_mods_resolve(scan, "two|one", "", 1);
    port_mods_install(idx);
    check(port_monsters_find("first") == 0xBB && port_monsters_find("drake") == 0xBC, "load: setup: a mod that loads first takes 0xBB");
    check(port_save_image_in(b.ctx, b.header, b.data) == 1 && formation(b.data, 2)[0] == 5 && formation(b.data, 2)[1] == 0xBC &&
              formation(b.data, 2)[2] == MONSTER_NONE && rec(b.data, 0xBC)->exp == 777 && rec(b.data, 0xBC)->hp == 4321 &&
              ((GameData*)b.data)->ranking[0].monster[1].id == 0xBC,
          "load: the drake's roster record, its formation slot and its ranking entry move to its new id");
    check(rec(b.data, 0xBB)->hp == monster_defs[1].base_hp && rec(b.data, 5)->exp == 55,
          "load: the monster that was not in the save gets a new record (a new game's), retail records are untouched");

    /* loaded with no mods: the drake is removed */
    for (i = 0; i < 1; i++) {
        box_write(&b, SAVEFILE_VERSION);
    }
    port_mods_install(NULL);
    check(port_save_image_in(b.ctx, b.header, b.data) == 1 && formation(b.data, 2)[0] == 5 && formation(b.data, 2)[1] == MONSTER_NONE &&
              rec(b.data, 0xBC)->exp == 0 && rec(b.data, 0xBB)->hp == 0 && ((GameData*)b.data)->ranking[0].monster[1].id == 0xFF,
          "load: a save whose mods are gone loads with their monsters out of the roster, the formations and the ranking");

    /* a damaged file is still refused */
    box_write(&b, SAVEFILE_VERSION);
    b.data[0x300] ^= 0x40;
    check(port_save_image_in(b.ctx, b.header, b.data) == 0, "load: a damaged payload still fails the checksum");
    box_write(&b, SAVEFILE_VERSION);
    ((SaveFileHeader*)b.header)->version = 3;
    check(port_save_image_in(b.ctx, b.header, b.data) == 1 && ((SaveFileHeader*)b.header)->version == 3,
          "load: an unknown version passes the checksum untouched, so the game shows its own wrong-version message");
    free(b.mem);

    /* a version 1 file of an earlier PC build: the console's roster of 0xB1 records, 0xBB in empty formation slots */
    {
        size_t roster = GAME_OFFSETOF(GameData, player.roster);
        size_t v1_marshals = roster + 0xB1 * sizeof(MonsterRoster);
        size_t tail = GAME_OFFSETOF(GameData, player.formation) + 10 * sizeof(Formation) - GAME_OFFSETOF(GameData, player.marshals);
        uint8_t* v1_tail = (uint8_t*)malloc(tail);
        uint32_t keep;
        int same = 1;

        box_init(&b);
        for (i = 0; i < 0xB1; i++) {
            rec(b.data, i)->exp = (u16)(1000 + i);
        }
        for (i = 0; i < (int)tail; i++) {
            v1_tail[i] = (uint8_t)(i * 7 + 3);
        }
        for (i = 1; i < 10; i++) { /* formations 1..9: three roster monsters each */
            uint8_t* m = v1_tail + (GAME_OFFSETOF(GameData, player.formation[i].monster) - GAME_OFFSETOF(GameData, player.marshals));

            m[0] = (uint8_t)i;
            m[1] = (uint8_t)(i + 20);
            m[2] = (uint8_t)(i + 40);
        }
        memcpy(b.data + v1_marshals, v1_tail, tail);
        /* formation 0 of the v1 image: monster 5, then two empty slots (0xBB) */
        {
            size_t f0 = v1_marshals + (GAME_OFFSETOF(GameData, player.formation[0].monster) - GAME_OFFSETOF(GameData, player.marshals));

            b.data[f0] = 5;
            b.data[f0 + 1] = 0xBB;
            b.data[f0 + 2] = 0xBB;
            memcpy(v1_tail + (f0 - v1_marshals), b.data + f0, 3);
        }
        keep = b.ctx->data_size;
        b.ctx->data_size = 0x1160;
        save_checksum(b.ctx);
        b.ctx->data_size = keep;
        ((SaveFileHeader*)b.header)->version = 1;
        idx = port_mods_resolve(scan, "one", "two", 1);
        port_mods_install(idx);
        check(port_save_image_in(b.ctx, b.header, b.data) == 1 && ((SaveFileHeader*)b.header)->version == SAVEFILE_VERSION,
              "load: a version 1 save passes its own checksum (0x1160 bytes) and becomes version 2");
        for (i = 0; i < 0xB1; i++) {
            same &= rec(b.data, i)->exp == 1000 + i;
        }
        check(same, "load: version 1: the 177 roster records stay where they were");
        v1_tail[(GAME_OFFSETOF(GameData, player.formation[0].monster) - GAME_OFFSETOF(GameData, player.marshals)) + 1] = MONSTER_NONE;
        v1_tail[(GAME_OFFSETOF(GameData, player.formation[0].monster) - GAME_OFFSETOF(GameData, player.marshals)) + 2] = MONSTER_NONE;
        check(memcmp(b.data + GAME_OFFSETOF(GameData, player.marshals), v1_tail, tail) == 0,
              "load: version 1: the marshals and formations move behind the larger roster, the empty slots 0xBB become MONSTER_NONE");
        check(rec(b.data, 0xBB)->hp == 4321 && rec(b.data, 0xC0)->hp == 0, "load: version 1: a new monster of the installed mods gets a new game's record");
        free(v1_tail);
        free(b.mem);
    }
    port_mods_install(NULL);
    port_mods_scan_free(scan);
}

int port_selftest_monsters(void)
{
    char tmp[300];

    failures = 0;
    if (!port_fs_temp_dir(tmp, sizeof(tmp))) {
        check(0, "monsters: no temp folder");
        return failures;
    }
    snprintf(g_tmp, sizeof(g_tmp), "%syugioh_fk_newmon_%u", tmp, (unsigned)(time(NULL) ^ (unsigned)clock()));
    port_fs_remove_tree(g_tmp);
    SDL_CreateDirectory(g_tmp);

    test_retail();
    test_mods();
    test_saves();
    test_retail(); /* and everything is back */

    port_mods_install(NULL);
    port_fs_remove_tree(g_tmp);
    printf("[selftest] monsters: %d failure(s)\n", failures);
    return failures;
}
