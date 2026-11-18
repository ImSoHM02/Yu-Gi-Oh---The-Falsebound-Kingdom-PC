/*
 * Memory card location of the PC port. See port_card.h.
 */
#include "port_card.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_filesystem.h>
#include <aurora/card.h>

#include "port_paths.h"
#include "port_settings.h"

static const PortSettingDef k_card_settings[] = {
    { "card.dir", PORT_SETTING_STRING, "Memory card", "Memory card folder", 0, 0, "", 0, 0, 0, 0, NULL,
      "empty = the user folder next to the game (or your per-user folder when the game's folder cannot be written); a folder here "
      "(created if missing) holds the memory card of both slots and Aurora's other per-user files instead. Test runs use this so that "
      "they never touch a real save. Read when the game starts" },
};

void port_card_define_settings(void)
{
    port_settings_define(&k_card_settings[0]);
}

const char* port_card_directory(void)
{
    return port_settings_get_string("card.dir");
}

const char* port_card_user_folder(void)
{
    const char* dir = port_card_directory();

    if (dir != NULL && dir[0] != '\0') {
        return dir;
    }
    return port_paths_aurora_user_dir()[0] != '\0' ? port_paths_aurora_user_dir() : port_paths_user_dir();
}

void port_card_configure_aurora(AuroraConfig* config)
{
    const char* dir = port_card_directory();
    const char* cache = port_paths_cache_dir();

    /* The shader and pipeline caches (dawn_cache.db, pipeline_cache.db): cache/ in the game's folder, --cache-dir or PORT_CACHE_DIR (a
     * run that starts from an empty cache without touching the player's own, link-bringup.md "Making a release"); Aurora's default (the
     * per-user folder) when the game's files are there. */
    if (port_paths_cache_dir_overridden() || port_paths_aurora_user_dir()[0] != '\0') {
        if (!SDL_CreateDirectory(cache)) {
            fprintf(stderr, "[card] cannot create %s: %s\n", cache, SDL_GetError());
        }
        config->cachePath = cache; /* port_paths keeps the string; Aurora copies it */
        printf("[card] cache folder: %s\n", cache);
    }
    /* The memory card and Aurora's other user files (controller mappings): card.dir, else user/ in the game's folder, else Aurora's
     * default (the per-user folder). */
    if (dir == NULL || dir[0] == '\0') {
        dir = port_paths_aurora_user_dir();
    }
    if (dir[0] == '\0') {
        return;
    }
    if (!SDL_CreateDirectory(dir)) {
        fprintf(stderr, "[card] cannot create %s: %s\n", dir, SDL_GetError());
    }
    config->userPath = dir; /* the settings store or port_paths keeps the string alive; Aurora copies it */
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
