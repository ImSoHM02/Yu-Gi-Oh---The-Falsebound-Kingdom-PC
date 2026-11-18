/*
 * New map stages on the PC (docs/new-maps.md): the stage table entries a data mod adds.
 *
 * The game is sized for 30 stage ids although the retail missions use 0-22: stage_def_get accepts 0-29 (27-29 land in the blank
 * records behind the 27 StageDefs), Model/LOCAL27-29.MRG exist as empty files and model.c has an offset table for every id. A stage
 * consists of its StageDef (scenery placements, lights, fog), its row of base geometry (map_stage_nodes, 30 rows on the PC), its
 * scenery archive Model/LOCALnn.MRG cut by g_stage_scene_offsets[nn], its terrain mapNNN_map_NNN.dat, its world file MAPnnnW.DAT and
 * its minimap (record nn of Texture/MINIMAP.MRG). A `[new_stage.<id>]` entry defines the first four; the terrain, the world file and
 * the minimap are ordinary mod files (files/...).
 *
 * Ids: 27 and 28 are free (no retail content; the StageDef of 29 would end 0xF0 bytes past the stage table, so 29 is not offered), and
 * 23-26 are the retail game's unused stages, which a mod may take over. Plain C.
 */
#ifndef PORT_STAGES_H
#define PORT_STAGES_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PORT_STAGE_NEW_FIRST 23 /* the ids a [new_stage.<id>] may define */
#define PORT_STAGE_NEW_LAST 28
#define PORT_STAGE_ID_LAST 28   /* the highest stage a mission may name (MissionDef.stage) */
#define PORT_STAGE_PIECES 20    /* scenery placements per stage (StageDef.place, model slots 0x14 + i) */
#define PORT_STAGE_DONOR_LAST 26 /* the retail stages a new stage may start from */
#define PORT_STAGE_SCENE_ROOM 0x2000000u /* the scene archive's buffer on the PC (port_props.h PORT_SCENE_BUFFER_SIZE; the console's: 0x1D0000 at arena + 0xB68000) */

/* A scenery piece of a new stage: a file of the mod (an HSD archive) or a piece of a disc archive named by reference. */
typedef struct PortStagePiece {
    int kind;             /* PORT_PIECE_* */
    const char* host;     /* FILE: the host path */
    char disc_path[32];   /* DISC: the disc file ("Model/LOCAL05.MRG") */
    uint32_t disc_off;    /* DISC: the piece's first byte in it */
    uint32_t size;        /* bytes of the piece */
} PortStagePiece;

enum { PORT_PIECE_NONE, PORT_PIECE_FILE, PORT_PIECE_DISC };

/* A new stage started from a retail one (docs/vanilla-ground.md, "Part 3: a new stage started from a retail stage"):
 * `vanilla = <stage>` takes the retail stage's StageDef and base row (as `donor`), every scenery piece the mod does not give (by reference), its terrain (with the
 * mod's patch on top), its world file, its minimap (while no cell changes) and its base names and descriptions (unless the mod gives
 * them). The patch: rectangles of cells set to an id, rectangles of grid points set to a height, applied in list order. */
#define PORT_STAGE_VANILLA_LAST 22  /* the retail stages with a map (23-26 have none) */
#define PORT_TERRAIN_PATCH_MAX 4096 /* entries of one list */

typedef struct PortTerrainPatch {
    uint8_t r0, c0, r1, c1; /* inclusive; cells 0..89, or grid points 0..90 */
    float value;            /* the cell id, or the height (world units, the terrain file's) */
} PortTerrainPatch;

/* What a set of mods defines for one new stage (port_dataset_plan_stages). */
typedef struct PortNewStagePlan {
    int id;
    int donor;                              /* -1: an empty stage */
    int mod_pos;                            /* the mod that gave the last attribute (for the record layer) */
    char mod_name[96];
    PortStagePiece piece[PORT_STAGE_PIECES];
    int piece_mod[PORT_STAGE_PIECES];       /* the mod that gave each piece */
    uint32_t offsets[PORT_STAGE_PIECES + 1]; /* the stage's offset table: piece i is [offsets[i], offsets[i + 1]) of Model/LOCALnn.MRG */
    int vanilla;                            /* -1, or the retail stage it starts as (`vanilla`) */
    const PortTerrainPatch* cells;          /* the terrain patch (the set's edits own the memory) */
    int n_cells;
    const PortTerrainPatch* heights;
    int n_heights;
    int patch_mod;                          /* the mod that gave the patch */
} PortNewStagePlan;

/* The disc's terrain file (PORT_TERRAIN_SIZE bytes) and world file of retail stage 0..PORT_STAGE_VANILLA_LAST, read once before any mod's
 * file can stand in for them (port_stages_snapshot_disc, called with the arena check's snapshot); NULL when the disc has none. */
void port_stages_snapshot_disc(void);
const uint8_t* port_stages_disc_terrain(int stage);
const uint8_t* port_stages_disc_world(int stage, uint32_t* size);

/* Applies a plan's patch to a terrain file's bytes (big-endian heights, the id grid). Returns the cells and grid points written. */
int port_stages_patch_terrain(uint8_t* terrain, const PortNewStagePlan* p);

/*
 * A scenery reference: "local:<stage>:<piece>" (piece of Model/LOCALnn.MRG, stage 0-26) or "battle:<arena>:<piece>" (Model/BATTLEnn.MRG,
 * arena 0-18). Gives the disc file and the piece's bytes in it, from the game's own offset tables as compiled (the disc's layout, also
 * for a stage a mod has taken over). 1, or 0 and the reason (an empty piece, a bad form).
 */
int port_stages_parse_ref(const char* text, char* path, size_t path_size, uint32_t* off, uint32_t* size, char* why, size_t why_size);

/* Back to the disc's state: the rows of map_stage_nodes for stages 23-29 and the offset tables of stages 23-29 as compiled (rows 25-29
 * hold no base). Called by port_data_tables_reset, before any mod is installed. */
void port_stages_reset(void);

/* Defines stage `p->id`: a copy of the donor's StageDef and base row (or an empty stage), placements with their own model ids for the
 * pieces it has, and the offset table of p->offsets. The mod's member edits are applied after it. */
void port_stages_define(const PortNewStagePlan* p);

/* The memory a new stage's member edits write (the field tables of port_data_tables.c): its StageDef and its base row. NULL when
 * `id` is not a new stage id. */
void* port_stage_def(int id);
void* port_stage_nodes(int id);

/* Is stage `id` defined by the installed mods (for the log and the self test)? */
int port_stage_defined(int id);

/* After a set is installed: a line in the log for every mission whose stage is a new stage id (27, 28) that no installed mod defines. */
void port_stages_check_missions(void);

/*
 * Base names and descriptions (docs/new-maps.md). The map draws a base's name as message 0x856 + 8 * stage + node and its description
 * as 0x90E + 8 * stage + node (seven places in map.c), which covers the retail stages 0-22 only: stage 23 and up would read other
 * stages' texts. The generated map.c asks port_stage_base_msg instead: the retail formula for stages 0-22, and for stages 23-28 messages
 * of their own after the new missions' titles, filled by `base.<n>.name` / `base.<n>.desc` of a [new_stage.<id>] entry. Without an entry
 * a name reads "Base <n + 1>" and a description is the space message (text_host.c sets them at every reset).
 */
#define PORT_MSG_STAGE_BASE_FIRST (4791 + 68 * 8 + 3 * 16) /* after the new missions' titles (port_missions.h) */
#define PORT_MSG_STAGE_BASE_COUNT ((PORT_STAGE_NEW_LAST - PORT_STAGE_NEW_FIRST + 1) * 16)
int port_stage_base_msg_id(int stage, int node, int desc); /* the message of a new stage's base, -1 for a retail stage or a bad node */
int port_stage_base_msg(int stage, int node, int desc);    /* what the generated map.c draws */

#ifdef __cplusplus
}
#endif

#endif
