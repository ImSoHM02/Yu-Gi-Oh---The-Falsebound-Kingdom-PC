/*
 * Host-layout conversion of the raw game files that the plain loader (category 4 of src/game/dvd_file.c) reads and the
 * game then uses in place: mission scripts (.lsc), terrain files (mapNNN_map_NNN.dat) and world map files (mapNNNW.dat).
 *
 * The console reads these as big-endian integers and floats straight out of the loaded buffer. On the host every
 * multi-byte field is converted once, in place, right after the read and before the request's callback runs (the hook
 * is in dvd_host.c, next to the sound cue tables), by file name. Same principle as the archives and the TPL files
 * (user decisions 2026-10-07 and 2026-10-08): typed fields are swapped once at load, no accessors in game code, nothing
 * of the decomp is edited. The converted buffer has the same size and layout as the file image, so the game's raw
 * offsets (the arena slots, the 0x130-byte script header, the 91-float row stride) stay valid. The inventory of every
 * file kind is in port/docs/file-conversion.md.
 *
 * Fields that are one byte wide, text and data nobody reads are left alone.
 */
#ifndef PORT_FILE_CONVERT_H
#define PORT_FILE_CONVERT_H

#include <stddef.h>
#include <stdint.h>

typedef enum PortFileKind {
    PORT_FILE_OTHER = 0,       /* not a file of this layer: nothing to do */
    PORT_FILE_MISSION_SCRIPT,  /* y/s/jNN.lsc (and dbg.lsc): MissionScript, include/game/map_types.h */
    PORT_FILE_MAP_TERRAIN,     /* mapNNN_map_NNN.dat: 91 x 91 f32 heights, 90 x 90 u8 terrain ids */
    PORT_FILE_MAP_WORLD,       /* mapNNNW.dat: 103 x Vec of f32 (read by nothing in the decompiled code so far) */
} PortFileKind;

#define PORT_LSC_SIZE 0x4130u            /* sizeof(MissionScript) */
#define PORT_TERRAIN_SIZE 0xA120u        /* 0x8164 bytes of heights, 0x1FA4 bytes of ids, 24 zero bytes */
#define PORT_TERRAIN_HEIGHT_BYTES 0x8164u /* 91 * 91 * 4: the f32 grid at the start of the terrain file */
#define PORT_WORLD_SIZE 1236u            /* 103 * 12 */

/* Classifies a path (any directory part and prefix are ignored, case does not matter). */
PortFileKind port_file_classify(const char* path);

/*
 * Converts the whole file image at `data` (`size` bytes, exactly what the disc file holds) in place. Returns the kind it
 * converted, or PORT_FILE_OTHER when the name is not one of ours or the size is not the layout's (logged, the buffer is
 * then left as it was: a short read must not be half-swapped). `fields` (optional) receives how many multi-byte values
 * were converted. Calling it twice on the same buffer swaps the values back: call it once per read.
 */
PortFileKind port_file_convert(const char* path, void* data, size_t size, unsigned* fields);

/* The pieces, for the self test. `script` points to the PORT_LSC_SIZE bytes of the file image. */
unsigned port_script_convert(uint8_t* script);

#endif
