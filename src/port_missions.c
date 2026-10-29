/*
 * New missions of mods (port_missions.h, port/docs/new-missions.md).
 */
#include "port_missions.h"

#include <stdio.h>
#include <string.h>

#include <dolphin/types.h>
#include <game/card_data.h>
#include <game/game.h>
#include <game/marshal.h>
#include <game/save.h>

extern u8 mission_counts[3]; /* port_data_tables.c (the game's mission counts) */
void port_menu_toast(const char* text); /* port_menu.h (C++): a message at the bottom of the screen */

#define ICONS (PORT_HUB_ICON_LAST - PORT_HUB_ICON_FIRST + 1)
#define KEY_TEXT 112

typedef struct OwnIcon {
    int x, y, image; /* image 0 = none */
} OwnIcon;

static const int k_retail[PORT_STORIES] = { 22, 21, 10 };
static const char k_letter[PORT_STORIES] = { 'y', 's', 'j' };
static const char* const k_story_name[PORT_STORIES] = { "Yugi's", "Kaiba's", "Joey's" };
static int g_new[PORT_STORIES];
static uint64_t g_hash[PORT_STORIES][PORT_NEW_MISSION_MAX];
static char g_key[PORT_STORIES][PORT_NEW_MISSION_MAX][KEY_TEXT];
static OwnIcon g_icon[PORT_STORIES][PORT_NEW_MISSION_MAX][ICONS];

int port_missions_retail_count(int story)
{
    return story >= 0 && story < PORT_STORIES ? k_retail[story] : 0;
}

int port_mission_title_msg_id(int story, int mission)
{
    int k = mission - port_missions_retail_count(story);

    if (story < 0 || story >= PORT_STORIES || k < 0 || k >= PORT_NEW_MISSION_MAX) {
        return -1;
    }
    return PORT_MSG_MISSION_TITLE_FIRST + story * PORT_NEW_MISSION_MAX + k;
}

void port_missions_reset(void)
{
    int s;

    for (s = 0; s < PORT_STORIES; s++) {
        g_new[s] = 0;
    }
    memset(g_hash, 0, sizeof(g_hash));
    memset(g_key, 0, sizeof(g_key));
    memset(g_icon, 0, sizeof(g_icon));
}

void port_missions_set_new(int story, int n)
{
    if (story < 0 || story >= PORT_STORIES) {
        return;
    }
    if (n < 0) {
        n = 0;
    }
    if (n > PORT_NEW_MISSION_MAX) {
        n = PORT_NEW_MISSION_MAX;
    }
    g_new[story] = n;
    mission_counts[story] = (u8)(k_retail[story] + n);
}

int port_missions_new_count(int story)
{
    return story >= 0 && story < PORT_STORIES ? g_new[story] : 0;
}

static int is_new(int story, int mission)
{
    return story >= 0 && story < PORT_STORIES && mission >= k_retail[story] && mission < k_retail[story] + g_new[story];
}

void port_mission_new_script_path(int story, int mission, char* out, size_t size)
{
    if (size == 0) {
        return;
    }
    out[0] = '\0';
    if (story >= 0 && story < PORT_STORIES && mission >= k_retail[story] && mission < k_retail[story] + PORT_NEW_MISSION_MAX) {
        snprintf(out, size, "newmission/%c%02d.lsc", k_letter[story], mission + 1);
    }
}

int port_mission_is_ending(int story, int mission)
{
    return story >= 0 && story < PORT_STORIES && mission == (int)mission_counts[story];
}

void port_mission_script_name(int story, int mission, char* name, size_t size)
{
    if (story < 0 || story >= PORT_STORIES || size == 0) {
        return;
    }
    if (is_new(story, mission)) {
        port_mission_new_script_path(story, mission, name, size);
    } else if (g_new[story] > 0 && mission == (int)mission_counts[story]) {
        /* the ending: the retail script one past the last retail mission (y23, s22, j11) */
        snprintf(name, size, "%c%02d.lsc", k_letter[story], k_retail[story] + 1);
    }
}

int port_mission_title_msg(int story, int mission, int retail_msg)
{
    return is_new(story, mission) ? port_mission_title_msg_id(story, mission) : retail_msg;
}

/* ---- icons -------------------------------------------------------------------------------------------------------------- */

void port_missions_set_icon(int story, int k, int icon, int x, int y, int image)
{
    OwnIcon* o;

    if (story < 0 || story >= PORT_STORIES || k < 0 || k >= PORT_NEW_MISSION_MAX || icon < PORT_HUB_ICON_FIRST || icon > PORT_HUB_ICON_LAST) {
        return;
    }
    o = &g_icon[story][k][icon - PORT_HUB_ICON_FIRST];
    o->x = x;
    o->y = y;
    o->image = image >= 1 && image <= PORT_HUB_ICON_IMAGE_LAST ? image : 0;
}

int port_mission_hub_icon(int story, int mission, int icon, int* x, int* y, int* image)
{
    const OwnIcon* o;

    if (!is_new(story, mission) || icon < PORT_HUB_ICON_FIRST || icon > PORT_HUB_ICON_LAST) {
        return 0;
    }
    o = &g_icon[story][mission - k_retail[story]][icon - PORT_HUB_ICON_FIRST];
    if (o->image == 0) {
        return 0;
    }
    *x = o->x;
    *y = o->y;
    *image = o->image;
    return 1;
}

/* ---- keys -------------------------------------------------------------------------------------------------------------- */

int port_missions_key_ok(const char* key, char* why, size_t why_size)
{
    size_t i, n = strlen(key);

    if (n == 0 || n >= PORT_MISSION_KEY_MAX) {
        snprintf(why, why_size, "a mission key has 1 to %d characters", PORT_MISSION_KEY_MAX - 1);
        return 0;
    }
    for (i = 0; i < n; i++) {
        char c = key[i];

        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            snprintf(why, why_size, "a mission key is made of letters, digits, '_' and '-' (\"%s\" has '%c')", key, c);
            return 0;
        }
    }
    return 1;
}

uint64_t port_missions_key_hash(const char* key)
{
    uint64_t h = 1469598103934665603ull; /* FNV-1a, as the new monsters' keys */

    while (*key != '\0') {
        h = (h ^ (unsigned char)*key++) * 1099511628211ull;
    }
    return h != 0 ? h : 1;
}

void port_missions_set_key(int story, int k, const char* key)
{
    if (story < 0 || story >= PORT_STORIES || k < 0 || k >= PORT_NEW_MISSION_MAX) {
        return;
    }
    if (key == NULL || key[0] == '\0') {
        g_hash[story][k] = 0;
        g_key[story][k][0] = '\0';
        return;
    }
    g_hash[story][k] = port_missions_key_hash(key);
    snprintf(g_key[story][k], KEY_TEXT, "%s", key);
}

const char* port_missions_key(int story, int k)
{
    return story >= 0 && story < PORT_STORIES && k >= 0 && k < PORT_NEW_MISSION_MAX ? g_key[story][k] : "";
}

uint64_t port_missions_key_hash_at(int story, int k)
{
    return story >= 0 && story < PORT_STORIES && k >= 0 && k < PORT_NEW_MISSION_MAX ? g_hash[story][k] : 0;
}

/* ---- saves ------------------------------------------------------------------------------------------------------------- */

typedef struct Record {
    int story, mission, n;
    uint64_t keys[PORT_NEW_MISSION_MAX];
} Record;

static uint32_t fnv32(const uint8_t* p, size_t n)
{
    uint32_t h = 2166136261u;
    size_t i;

    for (i = 0; i < n; i++) {
        h = (h ^ p[i]) * 16777619u;
    }
    return h;
}

void port_missions_record_write(uint8_t* header_block, const uint8_t* data)
{
    const GameData* g = (const GameData*)data;
    uint8_t* r = header_block + PORT_MISSION_REC_OFFSET;
    int s = g->story, n, k, b;
    size_t len;
    uint32_t h;

    memset(r, 0, PORT_MISSION_REC_SIZE);
    if (s < 0 || s >= PORT_STORIES) {
        return; /* no story yet: no record (a load then works by index) */
    }
    n = g_new[s];
    memcpy(r, "FKMK", 4);
    r[4] = 1;
    r[5] = (uint8_t)s;
    r[6] = g->mission;
    r[7] = (uint8_t)n;
    for (k = 0; k < n; k++) {
        for (b = 0; b < 8; b++) {
            r[8 + k * 8 + b] = (uint8_t)(g_hash[s][k] >> (8 * b));
        }
    }
    len = 8 + (size_t)n * 8;
    h = fnv32(r, len);
    for (b = 0; b < 4; b++) {
        r[len + b] = (uint8_t)(h >> (8 * b));
    }
}

static int record_read(const uint8_t* header_block, const uint8_t* data, Record* out)
{
    const GameData* g = (const GameData*)data;
    const uint8_t* r = header_block + PORT_MISSION_REC_OFFSET;
    size_t len;
    uint32_t h = 0;
    int k, b;

    if (memcmp(r, "FKMK", 4) != 0 || r[4] != 1 || r[7] > PORT_NEW_MISSION_MAX) {
        return 0;
    }
    len = 8 + (size_t)r[7] * 8;
    for (b = 0; b < 4; b++) {
        h |= (uint32_t)r[len + b] << (8 * b);
    }
    if (h != fnv32(r, len) || r[5] != g->story || r[6] != g->mission) {
        return 0; /* damaged, or not this payload's (the payload was changed without the record) */
    }
    out->story = r[5];
    out->mission = r[6];
    out->n = r[7];
    for (k = 0; k < out->n; k++) {
        out->keys[k] = 0;
        for (b = 0; b < 8; b++) {
            out->keys[k] |= (uint64_t)r[8 + k * 8 + b] << (8 * b);
        }
    }
    return 1;
}

static void tell(const char* text)
{
    printf("[save] %s\n", text);
    port_menu_toast(text);
}

int port_missions_clamp_save(uint8_t* data)
{
    GameData* g = (GameData*)data;
    int s = g->story;
    int count, cleared, m, to;

    if (s < 0 || s >= PORT_STORIES) {
        return 0;
    }
    count = mission_counts[s];
    cleared = (g->story_clear >> s) & 1;
    m = g->mission;
    if (m < count || (m == count && cleared)) {
        return 0; /* a mission that exists, or the finished story (what the ending leaves) */
    }
    /* A save made in a mission that the installed mods do not have (or past an ending they moved): the last mission that exists, or the
     * finished story when the save's story was cleared (a mod's ending was reached). */
    to = cleared ? count : count - 1;
    printf("[save] the save is at mission %d of story %d, which has %d mission(s) with the installed mods: it continues at %s\n", m + 1, s,
           count, cleared ? "the end of the story (it was cleared)" : "the story's last mission");
    g->mission = (u8)to;
    return 1;
}

int port_missions_clamp_save_record(uint8_t* data, const uint8_t* header_block)
{
    GameData* g = (GameData*)data;
    Record rec;
    int s, r, count, n_c, m, cleared, to, i;
    char line[400];

    if (header_block == NULL || !record_read(header_block, data, &rec)) {
        return port_missions_clamp_save(data); /* no record (an earlier build's save): by index */
    }
    s = rec.story;
    if (s >= PORT_STORIES) {
        return 0;
    }
    r = k_retail[s];
    count = mission_counts[s];
    n_c = g_new[s];
    m = g->mission;
    cleared = (g->story_clear >> s) & 1;
    if (m < r) {
        return 0; /* a retail mission: always the same */
    }
    if (cleared && m == r + rec.n) {
        /* the finished story: it continues at the first new mission it has not played (owner's ruling 2026-10-30), else stays finished */
        int p = 0;

        while (p < rec.n && p < n_c && g_hash[s][p] == rec.keys[p]) {
            p++;
        }
        to = r + p; /* <= count */
        if (to == m) {
            return 0;
        }
        if (to < count) {
            snprintf(line, sizeof(line), "%s story was finished with other new missions than the installed mods have: it continues at mission "
                                         "%d, a new mission of the installed mods",
                     k_story_name[s], to + 1);
        } else {
            snprintf(line, sizeof(line), "%s story was finished with new missions that the installed mods do not have: it stays finished",
                     k_story_name[s]);
        }
    } else if (m < r + rec.n) {
        int j = m - r;

        if (j < n_c && g_hash[s][j] == rec.keys[j]) {
            return 0; /* the mission it was saved in */
        }
        for (i = j - 1; i >= 0; i--) {
            if (i < n_c && g_hash[s][i] == rec.keys[i]) {
                break;
            }
        }
        to = r + i; /* i = -1: the story's last retail mission */
        snprintf(line, sizeof(line), "The save is at mission %d of %s story, a new mission that the installed mods do not have or have changed: "
                                     "it continues at mission %d",
                 m + 1, k_story_name[s], to + 1);
    } else {
        return port_missions_clamp_save(data); /* past the recorded ending: by index */
    }
    tell(line);
    g->mission = (u8)to;
    return 1;
}

/* ---- Apply now ----------------------------------------------------------------------------------------------------------- */

/* What mission index m of story s is with n new missions of keys `keys`: 0 a retail mission, 1 the ending, 2 a new mission (its key in
 * *key), 3 nothing (past the ending). */
static int index_kind(int s, int m, int n, const uint64_t* keys, uint64_t* key)
{
    int r = k_retail[s];

    *key = 0;
    if (m < r) {
        return 0;
    }
    if (m < r + n) {
        *key = keys[m - r];
        return 2;
    }
    return m == r + n ? 1 : 3;
}

int port_missions_apply_ok(const int new_n[PORT_STORIES], const uint64_t new_keys[PORT_STORIES][PORT_NEW_MISSION_MAX], char* why, size_t why_size)
{
    int s, m, n, before, after;
    uint64_t kb, ka;

    switch (g_sys.cur_scene) {
    case SCENE_HUB:
    case SCENE_MAP:
    case SCENE_BATTLE:
    case SCENE_CARD_MENU_A:
    case SCENE_TRANSITION:
        break;
    default:
        return 1; /* no story in progress (the title, a movie, the debug menu): a load clamps */
    }
    s = game_get_story();
    m = game_get_mission();
    if (s < 0 || s >= PORT_STORIES) {
        return 1;
    }
    n = new_n[s] < 0 ? 0 : new_n[s] > PORT_NEW_MISSION_MAX ? PORT_NEW_MISSION_MAX : new_n[s];
    before = index_kind(s, m, g_new[s], g_hash[s], &kb);
    after = index_kind(s, m, n, new_keys[s], &ka);
    if (before == after && kb == ka) {
        return 1;
    }
    snprintf(why, why_size, "Apply refused: the game is in mission %d of %s story, which this change %s. Return to the title screen, or "
                            "restart the game.",
             m + 1, k_story_name[s], before == 1 || after == 1 ? "turns into or out of the story's ending" : "removes or replaces");
    return 0;
}
