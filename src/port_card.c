/*
 * Memory card location of the PC port. See port_card.h.
 */
#include "port_card.h"

#include <stdio.h>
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
