/*
 * Memory card location of the PC port (setting card.dir, flag --card-dir, variable PORT_CARD_DIR).
 *
 * Aurora keeps the GameCube memory card as a folder of GCI files ("<user path>/USA/Card A") under its user directory
 * (%APPDATA%\<app name> on Windows) unless told otherwise. A test run that saves would write the player's own save, so
 * every run can point the user directory somewhere else: card.dir becomes AuroraConfig.userPath. Aurora keeps its other
 * per-user files there too (controller mappings, imgui.ini), which a test run should not touch either.
 *
 * Aurora's CARDSetBasePath would be the card-only call, but it builds its path from a 4-byte game id that Aurora stores
 * without a terminator (aurora::g_gameName, read with strlen), and on this build it silently falls back to the default
 * location. userPath is the dependable switch. The setting is empty by default (Aurora's own location).
 */
#ifndef PORT_CARD_H
#define PORT_CARD_H

#include <aurora/aurora.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Registers card.dir in the settings store. Call with the other define functions, before the file is read. */
void port_card_define_settings(void);

/* Before aurora_initialize: creates card.dir when it is set and makes it Aurora's user path. */
void port_card_configure_aurora(AuroraConfig* config);

/* The directory in force: card.dir, or "" for Aurora's default location. */
const char* port_card_directory(void);

/* After CARDInit: writes the path of slot A (the folder of GCI files) into buf; returns 1, or 0 when no card is available. */
int port_card_slot_a_path(char* buf, int size);

/* After CARDInit: makes sure slot A holds a card (its folder exists and is open), since the game uses slot A only; Aurora creates the folder
 * only when no slot has one. Returns 1 when slot A is usable. */
int port_card_ensure_slot_a(void);

#ifdef __cplusplus
}
#endif

#endif
