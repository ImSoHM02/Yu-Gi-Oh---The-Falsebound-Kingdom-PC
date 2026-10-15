/*
 * Model viewer and extractor: the user's own disc image, read through nod (the library Aurora's DVD layer uses), and the
 * game's main.dol as the disc carries it (the offset tables of the archives and the text bank live in the DOL).
 * Nothing is copied anywhere; every function only reads. See port/docs/modelview.md.
 */
#ifndef MV_DISC_H
#define MV_DISC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MvDisc MvDisc;

/* Opens a GameCube disc image (iso, rvz, ...), checks that it is GYFEA4 and that its main.dol is the retail one (SHA-1
 * 1fad2150196a99221f9f52bf748eb25b17076825). `verify` = 0 turns the checks into warnings in `err`. Returns NULL and
 * a message in `err` on failure. */
MvDisc* mv_disc_open(const char* path, int verify, char* err, int err_size);
void mv_disc_close(MvDisc* d);

/* Size of a file of the disc ("Model/MONSTER.MRG"), or -1. */
int64_t mv_disc_file_size(MvDisc* d, const char* path);
/* Reads up to `len` bytes at `off` of a file; returns the bytes read or -1. The caller may use any thread, not two at once. */
int64_t mv_disc_read(MvDisc* d, const char* path, uint64_t off, void* dst, size_t len);

/* ---- main.dol -------------------------------------------------------------------------------------------------- */

/* A pointer to `len` bytes at GameCube address `addr` of the DOL's text and data sections, or NULL when the range is
 * not inside one section (or in the zero-filled bss, which has no bytes in the file). */
const uint8_t* mv_dol_at(const MvDisc* d, uint32_t addr, size_t len);
uint32_t mv_dol_u32(const MvDisc* d, uint32_t addr); /* big-endian word, 0 when outside */
uint16_t mv_dol_u16(const MvDisc* d, uint32_t addr);

/* ---- the game's text bank --------------------------------------------------------------------------------------- */

#define MV_TEXT_MESSAGES 4791

/* Message `id` of the game's bank as text (ASCII; a glyph that is not ASCII is written [code]). Returns 0 for a bad id. */
int mv_text_message(const MvDisc* d, int id, char* out, size_t out_size);

/* SHA-1 (for the DOL check and a few tools). */
void mv_sha1(const void* data, size_t len, uint8_t out[20]);

#ifdef __cplusplus
}
#endif

#endif
