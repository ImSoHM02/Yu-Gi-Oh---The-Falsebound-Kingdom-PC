/*
 * New missions of mods (port_missions.h, port/docs/new-missions.md).
 */
#include "port_missions.h"

#include <stdio.h>
#include <string.h>

#include <dolphin/types.h>
#include <game/marshal.h>
#include <game/save.h>

extern u8 mission_counts[3]; /* port_data_tables.c (the game's mission counts) */

static const int k_retail[PORT_STORIES] = { 22, 21, 10 };
static const char k_letter[PORT_STORIES] = { 'y', 's', 'j' };
static int g_new[PORT_STORIES];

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
