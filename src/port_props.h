/*
 * Props (port/docs/props.md): a mod's list of disc assets (or its own HSD archives) placed by hand on an arena or a map stage, with a
 * position, a turn and a scale per axis. The props of a group are built into one combined model (port_props_build.h) that fills one of
 * the place's 20 scenery placements, so the game loads, draws and animates it as any scenery piece.
 *
 *   [props.arena.<0-49>] / [props.stage.<0-28>]
 *   group.<g>.place = n            the placement the group fills (default: the first free one)
 *   group.<g>.replace = true       the group may take a placement that holds a piece (the piece is left out)
 *   group.<g>.show = [d, e, n]     shown by day, in the evening, at night (default all)
 *   group.<g>.fog / .shadow        the placement's fog and shadow-pass flags (default fog on, shadow off)
 *   prop.<n>.asset = "battle:6:2"  battle:<a>:<p>, local:<s>:<p>, scene:<n>, monster:<id>, or a file of the mod
 *   prop.<n>.part = 12             one mesh (DObj) of the asset
 *   prop.<n>.pos / .rot / .scale   [x, y, z]: world units, degrees, factors (scale may be one number)
 *   prop.<n>.group = g             default 0
 *
 * The pipeline: the scan resolves and checks each entry (port_props_resolve, port_props_check_asset), the resolve plans the set
 * (port_props_plan: groups per place and mod, their archives built once to check parts and measure them) and lays each place out
 * (port_props_layout: free placements, the budget), the mod loader serves the groups as records of the place's scene archive
 * (port_props_record_read), and the install writes the placements and offset tables (port_props_install). On a map stage the groups'
 * times of day are applied by port_props_tick (the map reads only the day bits).
 */
#ifndef PORT_PROPS_H
#define PORT_PROPS_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "port_toml.h"

#ifdef __cplusplus
extern "C" {
#endif

struct PortDataEditList;
struct PortDataEdit;
struct PortDataSet;
struct PortStagePiece;

/* The scene archive's buffer on the PC (port_scene_buffer, model_load_scene): the console's was 0x1D0000 bytes at arena + 0xB68000. */
#define PORT_SCENE_BUFFER_SIZE 0x2000000u

#define PORT_PROPS_GROUPS 20         /* group indices 0..19 (one placement each) */
#define PORT_PROPS_PER_PLACE 512     /* props per place, all mods together */
#define PORT_PROPS_INDEX_MAX 4095    /* prop.<n>: n up to this */
#define PORT_PROPS_MONSTERS_PER_PLACE 16 /* monster:<id> props per place (each animates its own skeleton every tick) */
#define PORT_PROPS_MESHES_PER_PLACE 2048 /* meshes (DObjs) of all props of a place: each is drawn every frame (about 4 us each, props.md) */
#define PORT_PROPS_JOINTS_PER_PLACE 8192 /* joints of all props of a place: each copy builds its own (the HSD heap) */
#define PORT_PROPS_DL_BYTES_PER_PLACE (8u << 20) /* display-list bytes of all props of a place (a part: its mesh's), drawn every
                                                  * frame: about 0.8 ms of frame time per MB, and they fill Aurora's per-frame
                                                  * vertex and index buffers (which grow to 64 and 32 MiB, Aurora patch 0004;
                                                  * props.md "The budget") */
#define PORT_PROPS_MODEL_ID_FIRST 10001  /* model ids of the combined models: above the scenery's (0..8000), MODEL_ID_NONE (9999) and
                                          * 10000 (0x2710: the 3D pass draws arena 10's screens instead of a slot holding that id) */
#define PORT_PROPS_MODEL_ID_LAST 65000

/* Placement attributes (PortDataEdit.props_attr). */
enum {
    PORT_PROPS_ATTR_ASSET,
    PORT_PROPS_ATTR_PART,
    PORT_PROPS_ATTR_POS,
    PORT_PROPS_ATTR_ROT,
    PORT_PROPS_ATTR_SCALE,
    PORT_PROPS_ATTR_GROUP,
    PORT_PROPS_ATTR_G_PLACE,
    PORT_PROPS_ATTR_G_REPLACE,
    PORT_PROPS_ATTR_G_SHOW,
    PORT_PROPS_ATTR_G_FOG,
    PORT_PROPS_ATTR_G_SHADOW,
};

/* Resolves `props.<arena|stage>.<id>.<member>` (seg[0] == "props"). 1 = an edit was added; 0 with err. */
int port_props_resolve(char** seg, int nseg, const PortTomlValue* value, struct PortDataEditList* out, char* err, size_t err_size);

/* The scan's check of an asset entry: a reference must name a piece the disc has, a file must be an HSD archive inside the mod's folder
 * (the entry's text becomes its canonical host path). 1 = usable; 0 with why. */
int port_props_check_asset(const char* mod_canon, const char* mod_dir, struct PortDataEdit* e, char* why, size_t why_size);

/* Messages of the plan: `pos` the load-order position of the mod a line belongs to (-1: a conflict between mods), level 1 warning,
 * 2 something left out. */
typedef void (*PortPropsNoteFn)(void* user, int pos, int level, const char* line);

#ifndef PORT_PROPS_PLAN_DEFINED
#define PORT_PROPS_PLAN_DEFINED
typedef struct PortPropsPlan PortPropsPlan;
#endif

/* Plans the set's props: the groups of every place and mod, each group's archive built once (parts checked, size measured). */
PortPropsPlan* port_props_plan(const struct PortDataSet* s, PortPropsNoteFn note, void* user);
void port_props_plan_free(PortPropsPlan* p);

/* The places the plan has props for: battle (1 arena, 0 stage) and id. */
int port_props_place_count(const PortPropsPlan* p);
void port_props_place_at(const PortPropsPlan* p, int i, int* battle, int* id);

/* Piece kinds of a laid-out place: the base kinds of port_stages.h (PORT_PIECE_NONE / FILE / DISC) plus a group's combined model. */
#define PORT_PIECE_PROPS 100

typedef struct PortPropsPiece {
    int kind;             /* PORT_PIECE_* */
    const char* host;     /* FILE: the host path */
    char disc_path[32];   /* DISC */
    uint32_t disc_off;
    uint32_t size;
    int mod;              /* the load-order position that gave it, -1 the disc */
    int model_id;         /* PROPS: the combined model's id */
} PortPropsPiece;

/* Lays out place i of the plan: `base` holds the place's pieces before props (the disc's, a new arena's or stage's, records of mods),
 * free placements are taken by the groups (the place's fixed jobs respected), the budget applied. Writes the place's pieces and offset
 * table. `like`: the arena the place behaves like (14, 17 and 18 tint placements 0 and 1). 1 = the place has at least one group. */
int port_props_layout(PortPropsPlan* p, int i, int like, const PortPropsPiece base[20], PortPropsPiece out[20], uint32_t offsets[21],
                      PortPropsNoteFn note, void* user);

/* The bytes [rel, rel + n) of the combined model `model_id` of the live plan (built on demand, kept for the next read). Returns the bytes
 * written (zeros fill the rest). */
uint64_t port_props_record_read(int model_id, uint64_t rel, uint8_t* dst, uint64_t n);

/* The retail places' offset tables back to the disc's, no live plan (port_dataset_install, before the new places are defined). */
void port_props_reset(void);

/* Makes `p` the live plan (NULL: none): the places' placements and offset tables as laid out. After the data tables are installed. */
void port_props_install(PortPropsPlan* p);

/* Every scene archive's offset table as on the disc (snapshot taken the first time any of them is changed). */
const uint32_t* port_props_disc_offsets(int battle, int id);

/* Per game tick, after the scene update: the map's time of day for the groups of the stage (show / hide). */
void port_props_tick(void);

/* --dump-data: the live groups as `[props.*]` entries with comments (assets, bytes). */
void port_props_dump(FILE* f);

/* For the self test: the live plan's group with this model id (props, shared assets, archive bytes); 0 when none. */
int port_props_group_stats(int model_id, int* props, int* assets, uint32_t* bytes);

/* For the self test: a smaller budget than the scene buffer (0 = the buffer's size again). */
void port_props_test_budget(uint32_t bytes);

/* The scene buffer (model.c's model_load_scene reads the place's archive into it). */
uint8_t* port_scene_buffer(void);

#ifdef __cplusplus
}
#endif

#endif
