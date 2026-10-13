/*
 * Scan-time validation of the model and texture records a mod provides (port/docs/mods.md, "Stage 2": what the scan checks
 * inside a record). The game's loaders trust their files; the port's converters (dat_convert.c for HSD archives, tpl_convert.c
 * for TPL textures) are the first code that reads a record's inside, so the scan runs them on the record exactly as the game's
 * read would deliver it (zero padded to the record's room) and refuses what they cannot convert or what the game could not use.
 * The conversion runs on a copy, behind a guard that turns a hardware exception inside the converter into a refusal (Windows).
 */
#ifndef PORT_MODS_VALIDATE_H
#define PORT_MODS_VALIDATE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct PortRecordCheck {
    int ok;                 /* 1 = usable (a warning may still be in `text`) */
    int warning;            /* 1 = `text` is a warning about an accepted record */
    char text[320];         /* the reason for a refusal, or the warning */
    uint32_t objects;       /* structs the conversion produced */
    uint32_t max_depth;     /* deepest nesting reached */
} PortRecordCheck;

/* An HSD model archive record: `len` bytes of the mod's file inside a record that has `room` bytes. */
void port_mods_check_hsd(const uint8_t* data, size_t len, size_t room, PortRecordCheck* out);

/* A TPL texture record. */
void port_mods_check_tpl(const uint8_t* data, size_t len, size_t room, PortRecordCheck* out);

#ifdef __cplusplus
}
#endif

#endif
