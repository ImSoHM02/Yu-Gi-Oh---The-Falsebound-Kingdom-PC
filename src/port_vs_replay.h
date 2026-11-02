/*
 * Replays of online versus matches (lane OV5, docs/versus-online.md "Replays").
 *
 * Recording: every session process that ran the lockstep writes a replay as the match goes (replays/ in the user folder, named by the
 * date, the time and the two names): both pads of every tick, the session records (rules, teams, seeds) and the round starts on the
 * ticks the lobby used, the manifest, the build, the state hash every 30 ticks with its parts, each round's result, the forfeits and
 * the lockstep's end. The last `versus.replays_kept` are kept; [Save replay] moves one to replays/saved/, out of the rotation. A failed
 * hash check writes a desync report next to the replay.
 *
 * Playback (--replay <file>): no network. The run boots as the session process does, feeds the logged pads to the game below
 * port_PADRead (the lockstep's own input path, port_net_game.c), applies the session records and starts each round on its logged tick,
 * and checks every logged hash and round result as it goes: "replay OK: N rounds, M hash checks equal", or the first tick that differs.
 * A file from another build or another game (the manifest) is refused with a sentence.
 *
 * The file (little-endian): "FKREPLAY", u16 format version, u16 header size (16), u32 0; then records: u8 type, u16 length, the payload,
 * u32 CRC-32 (zlib's) of the type, length and payload. A file cut off in its last record (a crash) plays up to there; a bad CRC before
 * the end is damage. Contains no game content: inputs, seeds, hashes, names and the game check.
 */
#ifndef PORT_VS_REPLAY_H
#define PORT_VS_REPLAY_H

#include <stddef.h>
#include <stdint.h>

#include "port_manifest.h"
#include "port_net.h"
#include "port_versus.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PORT_VSR_MAGIC "FKREPLAY"
#define PORT_VSR_FORMAT 1
#define PORT_VSR_EXT ".fkreplay"
#define PORT_VSR_KEPT_DEFAULT 20

/* Record types. */
enum {
    PORT_VSR_INFO = 1,     /* u8 recorder's side, u8 input delay, u16 net protocol, u32 boot frame at tick 0, i64 start (unix s), str build, str name 0, str name 1 */
    PORT_VSR_MANIFEST = 2, /* the game check, port_manifest_serialize's compact text */
    PORT_VSR_STAGE = 3,    /* u32 tick, u16 stage, u8 new series, u32 seed, u8 may mask; new series: u16 + the session text; else per may bit: str team */
    PORT_VSR_ROUND = 4,    /* u32 tick, u16 round: port_vs_request_round on that tick */
    PORT_VSR_PADS = 5,     /* u32 first tick, u16 count, 2 x 12 bytes (the network's pad form): the same pads for count ticks */
    PORT_VSR_HASH = 6,     /* u32 tick, u64 hash, u64 logic, u32 HSD_Rand, u32 rand, i32 scene, u8 in lockstep */
    PORT_VSR_RESULT = 7,   /* u32 tick, u16 round, i8 winner, u8 how, u8 counted, u8 arena, u32 score 0, u32 score 1, u64 hash */
    PORT_VSR_FORFEIT = 8,  /* u32 tick, u8 player, u8 why (PortVsGone) */
    PORT_VSR_NETEND = 9,   /* u32 tick, u8 PortNetEnd, str text: the lockstep ended */
    PORT_VSR_DESYNC = 10,  /* u32 tick, u64 this side's hash, u64 the other's, str the report's file name */
    PORT_VSR_SERIES = 11,  /* u32 tick, u8 outcome, i8 winner, i8 forfeit, u8 wins 0, u8 wins 1, u8 why, str the line ("Alice wins 2-1") */
    PORT_VSR_END = 12,     /* u32 ticks recorded, str why the recording ended */
    PORT_VSR_HOOKS = 13,   /* u32 tick, u16 round, u8 battle_skip_results_hook's answer, u8 the hook was set: sampled on each round's first
                            * battle tick (a hook whose answer changes the battle's length and rolls; the playback answers it the same) */
};

/* ---- the file in memory (also the self test's) -------------------------------------------------------------------------------- */

typedef struct PortVsrRun {
    uint32_t first;
    uint32_t count;
    PortNetPad pad[2]; /* side order: [0] side 0 (the host), [1] side 1 */
} PortVsrRun;

typedef struct PortVsrHash {
    uint32_t tick;
    uint64_t hash;
    uint64_t logic;
    uint32_t hsd_rand, c_rand;
    int32_t scene;
    uint8_t lockstep;
} PortVsrHash;

typedef struct PortVsrEvent {
    uint8_t type;      /* PORT_VSR_STAGE, ROUND, FORFEIT, RESULT, NETEND, DESYNC, SERIES */
    uint32_t tick;
    uint16_t stage;    /* STAGE: the stage; ROUND/RESULT: the round */
    uint8_t new_series;
    uint8_t may;       /* STAGE: bit p = player p's team changes */
    uint32_t seed;
    char* text;        /* STAGE: the session text (new series); NETEND/SERIES: the line; DESYNC: the report's name (malloc'd) */
    PortVsTeam team[2];
    uint8_t player, why;  /* FORFEIT */
    PortVsRoundResult result;
    uint64_t hash, hash2; /* RESULT: the state hash; DESYNC: this side's, the other's */
    uint8_t outcome;      /* SERIES */
    int8_t winner, forfeit;
    uint8_t wins[2];
} PortVsrEvent;

typedef struct PortVsrFile {
    int side;          /* the recorder's side (0 host, 1 guest) */
    int delay;
    int protocol;
    uint32_t boot_frame; /* the recorder's [port] frame at lockstep tick 0 */
    int64_t start_time;
    char build[64];
    char name[2][PORT_VS_NAME_MAX];
    char* manifest;    /* the compact text (malloc'd), NULL when missing */
    size_t manifest_len;
    PortVsrRun* run;
    int runs;
    PortVsrHash* hash;
    int hashes;
    PortVsrEvent* ev;
    int events;
    uint32_t ticks;    /* ticks with pads */
    int ended;         /* the END record is there */
    uint32_t end_ticks;
    char end_why[96];
    int truncated;     /* the file stops inside a record (a crash or a desync left it so): played up to the last whole one */
    char series_line[96]; /* the last SERIES line ("" none) */
    int rounds;        /* RESULT records */
} PortVsrFile;

/* Reads a replay (all of it). 1, or 0 and a sentence for the player in err. */
int port_vsr_load(const char* path, PortVsrFile* out, char* err, int errlen);
int port_vsr_parse(const uint8_t* data, size_t size, PortVsrFile* out, char* err, int errlen);
void port_vsr_free(PortVsrFile* f);
uint32_t port_vsr_crc32(uint32_t crc, const void* data, size_t n);

/* ---- recording (the session process: port_vs_online.c calls these) ---------------------------------------------------------- */

void port_vs_replay_define_settings(void);
/* The game check is the same on both sides: this side's manifest and side (0 host, 1 guest). */
void port_vs_replay_note_lobby(int my_side, const PortManifest* mine);
/* A stage was applied to the versus core: a new series (the record as applied) or the teams that change between rounds and the
 * round's seed. Before the lockstep (stage 1) it is kept until the lockstep starts. */
void port_vs_replay_note_stage(int stage, int new_series, const PortVsSession* s, const PortVsTeam team[2], const int may[2], uint32_t seed);
/* port_vs_request_round was called on the lockstep tick `tick` (port_vso_tick) for round `round`. */
void port_vs_replay_note_round(uint32_t tick, int round);
/* port_vs_forfeit_why(player, why). */
void port_vs_replay_note_forfeit(int player, int why);
/* A round's result and the state hash the lobby compares (its observer). */
void port_vs_replay_note_result(int round, const PortVsRoundResult* r, uint64_t hash);
/* The network layer's on_desync: the tick and both hashes (0, 0 when the other side found it). Writes the desync report. */
void port_vs_replay_note_desync(uint32_t tick, uint64_t mine, uint64_t theirs);
/* The session process ends (back to the game, leave, the program closes): the replay's last record. */
void port_vs_replay_stop(const char* why);

/* ---- both: the loop and the pad (port_loop.c, port_net_game.c) ---------------------------------------------------------------- */

/* The top of every loop pass, after port_vso_frame: the recorder's end; the playback's checks, start and session records. */
void port_vs_replay_frame(void);
/* Inside the tick, after port_vso_tick and before port_vs_frame: the playback's round starts. */
void port_vs_replay_tick(void);
/* After the tick, before port_net_game_tick_end: the pads and the hash of the tick into the file, or checked against it. */
void port_vs_replay_tick_end(void);
/* port_PADRead outside the lockstep, with this PC's own pads of ports 0 and 1 in the network's form: recording after the lockstep (a
 * forfeit's end of the battle) notes them and returns 0 (the game reads them unchanged); a playback replaces them with the logged ones and
 * returns 1. 0 when neither runs. */
int port_vs_replay_pads(PortNetPad pads[2]);
/* port_PADRead in the lockstep: the pads the tick runs with ([0] host, [1] guest). */
void port_vs_replay_note_lockstep_pads(const PortNetPad pads[2]);
/* 1 while a replay is being recorded or played (the card jumps stay off). */
int port_vs_replay_active(void);

/* ---- playback (--replay <file>) ----------------------------------------------------------------------------------------------- */

/* Command line: --replay <file>, --replay-quit (end the run when the playback ends: 0 OK, 4 differs, 2 refused or damaged), --replay-shots
 * <dir> (in-app screenshots: the start, the battle, the end). 1 consumed, 0 not one, -1 a bad value. */
int port_vs_replay_parse_arg(int argc, char** argv, int* i);
int port_vs_replay_cli_active(void);
/* pc_main, before game_init: loads the file and queues the boot (as the session process). 0 and err when the file cannot be read. */
int port_vs_replay_begin_process(char* err, int errlen);
int port_vs_replay_playing(void);
int port_vs_replay_quit_requested(void);
int port_vs_replay_exit_code(void);
/* At the end of the run (pc_main): the recorder's last record. */
void port_vs_replay_shutdown(void);

/* ---- the Versus tab --------------------------------------------------------------------------------------------------------- */

typedef enum PortVsrPhase {
    PORT_VSR_OFF,
    PORT_VSR_RECORDING, /* the session process writes a replay */
    PORT_VSR_RECORDED,  /* written and closed */
    PORT_VSR_CHECKING,  /* playback: this game's check is being made */
    PORT_VSR_WAITING,   /* playback: the boot (the root must be quiet) */
    PORT_VSR_PLAYING,
    PORT_VSR_DONE,      /* playback: played to the end (ok says how) */
    PORT_VSR_REFUSED,   /* playback: not this build or game, or damaged (text) */
} PortVsrPhase;

typedef struct PortVsrView {
    int phase;
    char path[600];         /* the replay (where it is now) */
    int saved;              /* in replays/saved/ */
    char report[600];       /* the desync report ("" none) */
    char names[2][PORT_VS_NAME_MAX];
    char date[32];          /* "2026-11-03 14:05" */
    char text[400];         /* REFUSED: why; DONE: the verdict */
    int ok;                 /* DONE: every hash and result equal */
    uint32_t tick, ticks;   /* playback: the tick, the ticks in the file */
    int hash_checks;
    int rounds_ok, rounds;  /* results equal, results in the file */
    int round;              /* the round being played (from 1) */
} PortVsrView;
void port_vs_replay_view(PortVsrView* v);
/* [Save replay]: moves the replay to replays/saved/ (a recording goes on there). 1 when it is there. */
int port_vs_replay_save(char* err, int errlen);

typedef struct PortVsrEntry {
    char path[600];
    char file[200];         /* the file name */
    int saved;
    char names[2][PORT_VS_NAME_MAX];
    char date[32];
    char result[96];        /* the last series line, or why it ended */
    char build[64];
    int same_build;
    int damaged;            /* could not be read (err in result) */
    long long bytes;
} PortVsrEntry;
/* The saved and the recent replays, newest first. Returns the count (at most max). */
int port_vs_replay_list(PortVsrEntry* out, int max);
/* Delete: the file and its desync report. 1 when gone. */
int port_vs_replay_delete(const char* path);
/* Watch: the program starts again with --replay <path> (port_relaunch). */
void port_vs_replay_watch(const char* path);
/* The playback's [Back to the game]: the program starts again without --replay. */
void port_vs_replay_back_to_game(void);
/* The folder (replays/ in the user folder). */
const char* port_vs_replay_dir(void);

int port_selftest_vs_replay(void);

#ifdef __cplusplus
}
#endif

#endif
