/*
 * Memory card location of the PC port. See port_card.h.
 */
#include "port_card.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_filesystem.h>
#include <aurora/card.h>

#include "port_settings.h"

static const PortSettingDef k_card_settings[] = {
    { "card.dir", PORT_SETTING_STRING, "Memory card", "Memory card folder", 0, 0, "", 0, 0, 0, 0, NULL,
      "empty = Aurora's default location under your user data folder; a folder here (created if missing) holds the memory "
      "card of both slots and Aurora's other per-user files instead. Test runs use this so that they never touch a real "
      "save. Read when the game starts" },
};

void port_card_define_settings(void)
{
    port_settings_define(&k_card_settings[0]);
}

const char* port_card_directory(void)
{
    return port_settings_get_string("card.dir");
}

void port_card_configure_aurora(AuroraConfig* config)
{
    const char* dir = port_card_directory();
    /* Test hook: PORT_CACHE_DIR moves Aurora's shader and pipeline caches (dawn_cache.db, pipeline_cache.db) out of the per-user
     * folder, so a run can start from an empty cache without touching the player's own (link-bringup.md, "Making a release"). */
    const char* cache = getenv("PORT_CACHE_DIR");

    if (cache != NULL && cache[0] != '\0') {
        if (!SDL_CreateDirectory(cache)) {
            fprintf(stderr, "[card] cannot create %s: %s\n", cache, SDL_GetError());
        }
        config->cachePath = cache; /* the environment block outlives the call; Aurora copies it */
        printf("[card] cache folder (PORT_CACHE_DIR): %s\n", cache);
    }
    if (dir == NULL || dir[0] == '\0') {
        return;
    }
    if (!SDL_CreateDirectory(dir)) {
        fprintf(stderr, "[card] cannot create %s: %s\n", dir, SDL_GetError());
    }
    config->userPath = dir; /* the settings store keeps the string alive; Aurora copies it */
    printf("[card] user folder (memory card, controller mappings): %s\n", dir);
}

int port_card_slot_a_path(char* buf, int size)
{
    if (size <= 0) {
        return 0;
    }
    buf[0] = '\0';
    if (aurora_card_get_path("GYFE", AURORA_CARD_GCI_DIRECTORY, 0, buf, (size_t)size) == 0) {
        return 0;
    }
    return buf[0] != '\0';
}

int port_card_ensure_slot_a(void)
{
    char path[512];
    SDL_PathInfo info;

    if (!port_card_slot_a_path(path, (int)sizeof(path))) {
        return 0;
    }
    if (SDL_GetPathInfo(path, &info) && info.type == SDL_PATHTYPE_DIRECTORY) {
        return 1;
    }
    /* Aurora creates slot A's folder only when neither slot has one; with a card in slot B alone the game would say "NO MEMORY CARD IN
     * SLOT A." (0x639) on every save and load, since it uses slot A only (SaveCtx.chan is always 0). A PC always has a card in slot A:
     * an empty one, as Aurora gives a first start. */
    if (!SDL_CreateDirectory(path)) {
        fprintf(stderr, "[card] cannot create slot A's folder %s: %s\n", path, SDL_GetError());
        return 0;
    }
    if (!aurora_card_remount(0)) {
        fprintf(stderr, "[card] slot A's folder %s was created but could not be opened\n", path);
        return 0;
    }
    printf("[card] slot A had no folder (a card in slot B only?): an empty card was made at %s; the game saves to and loads from slot A only\n",
           path);
    return 1;
}
