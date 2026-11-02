/*
 * The online versus game check's panel (port_manifest.h; docs/multiplayer-plan.md, section 4): what differs between the two games, in
 * the settings menu's style. The Versus tab draws it inside its own window or modal; the Developer tab has a test of it with a simulated
 * other player (--developer; --menu-script vscheck=<case>).
 */
#ifndef PORT_MENU_VERSUS_CHECK_H
#define PORT_MENU_VERSUS_CHECK_H

#include "port_manifest.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Draws the comparison inside the current ImGui window (a heading, one row per difference, what is the same, and the buttons
 * [Copy details] (both manifests as text on the clipboard) and [Back]). `diff` is port_manifest_compare(mine, theirs, ...); `theirs`
 * may be NULL (the copy text then holds this game's check only). Returns 1 on the frame Back was pressed. Main thread, inside an
 * ImGui frame. */
int port_menu_versus_check_draw(const PortManifest* mine, const PortManifest* theirs, const PortManifestDiff* diff);

#ifdef __cplusplus
}
#endif

#endif
