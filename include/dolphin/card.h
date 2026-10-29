/*
 * Port shim over Aurora's <dolphin/card.h>: Aurora's CARDInit takes the game
 * code and maker code (it names the save file folder); the SDK's takes nothing.
 * It also lacks the declaration of CARDFormatAsync (save.c calls it).
 */
#ifndef PORT_DOLPHIN_CARD_H
#define PORT_DOLPHIN_CARD_H

#include_next <dolphin/card.h>

#ifdef __cplusplus
extern "C" {
#endif
/* GYFE (game) + A4 (Konami) = disc id GYFEA4. */
void port_CARDInit(void);

s32 CARDFormatAsync(s32 chan, CARDCallback callback);

/* CARDClose with the SDK's results (compat.c): the SDK only checks the channel, Aurora also wants the file open. */
s32 port_CARDClose(CARDFileInfo* fileInfo);
#ifdef __cplusplus
}
#endif

#define CARDInit() port_CARDInit()
#define CARDClose(fileInfo) port_CARDClose(fileInfo)

#endif
