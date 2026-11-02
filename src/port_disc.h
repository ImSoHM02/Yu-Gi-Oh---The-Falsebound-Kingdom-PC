/*
 * The game disc: which image the port opens, the check of its header, and the optional whole-image check (release blockers R2 and R3,
 * docs/release-checklist.md; docs/disc.md).
 *
 * Order: --disc > YUGIOH_DISC > the setting disc.path > a file dialog (SDL_ShowOpenFileDialog).
 *   - An explicit --disc or YUGIOH_DISC that fails: the message and exit status 1 (scripts rely on it); no dialog.
 *   - disc.path that no longer opens or no longer passes: the message, then the dialog.
 *   - In the dialog, a pick that fails shows its reason and opens the dialog again; Cancel ends the program (status 0). A pick that
 *     passes is written to disc.path.
 * Every image is checked the same way: it must open as a disc image (nod: ISO/GCM, RVZ, WIA, WBFS, CISO, GCZ, NFS, TGC), its header must
 * say GYFE (game) and A4 (maker), and its main.dol must pass the game data checks (port_doldata_start_check). A non-retail main.dol
 * whose tables pass runs (toolkit-edited discs).
 *
 * The whole-image check is a warning, never a refusal: the SHA-1 of the decoded disc against the retail dump's (redump.org), in a
 * background thread for the Help tab, or synchronously for --verify-disc.
 *
 * Test hooks: PORT_DISC_DIALOG="<path>|<path>|cancel" answers the dialogs in turn without opening one (after the list: cancel);
 * PORT_NO_DIALOG=1 never opens one (a failure then ends the program as for --disc); PORT_NO_MESSAGE_BOX=1 sends the start-up message
 * boxes' text to stderr only. Message boxes are never shown while PORT_DISC_DIALOG answers.
 *
 * Plain C.
 */
#ifndef PORT_DISC_H
#define PORT_DISC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PORT_DISC_GAME_ID "GYFEA4"
/* The retail disc, USA (redump.org disc 7562, "Yu-Gi-Oh! The Falsebound Kingdom", DL-DOL-GYFE-USA): size and SHA-1 of the whole disc. */
#define PORT_DISC_RETAIL_SIZE 1459978240ull
#define PORT_DISC_RETAIL_SHA1 "809a89a8484e898f999e26d3927b5ad816b98cbb"

typedef enum PortDiscSource {
    PORT_DISC_FROM_NONE,
    PORT_DISC_FROM_CLI,     /* --disc */
    PORT_DISC_FROM_ENV,     /* YUGIOH_DISC */
    PORT_DISC_FROM_SETTING, /* disc.path */
    PORT_DISC_FROM_DIALOG,  /* picked in the file dialog at this start (and written to disc.path) */
} PortDiscSource;

typedef enum PortDiscStart {
    PORT_DISC_START_FAILED = 0,    /* exit status 1 */
    PORT_DISC_START_OK = 1,
    PORT_DISC_START_CANCELLED = 2, /* the player cancelled the dialog: exit status 0 */
} PortDiscStart;

/* Registers disc.path. Call with the other define functions, before the settings file is read. */
void port_disc_define_settings(void);

/* The first source that names an image (pure; empty strings count as missing). *path gets it, or NULL. */
PortDiscSource port_disc_choose(const char* cli, const char* env, const char* setting, const char** path);
const char* port_disc_source_name(PortDiscSource source); /* "the command line (--disc)", ... */

/* The header check (pure): `id` is the six bytes of the game id and maker at the start of the disc, `title` the 64 bytes of the
 * game title after them (may be NULL). Returns 1 for GYFEA4; else 0 and a message that names what was found. */
int port_disc_check_id(const char id[6], const char* title, char* msg, size_t msg_size);

/* Reads the header of an image (nod). Returns 1 and the six id bytes (and the title, NUL-terminated, 65 bytes) or 0 and a message. */
int port_disc_read_id(const char* path, char id[6], char title[65], char* msg, size_t msg_size);

/* Opens an image for the game: header check, Aurora's DVD layer, the game data checks. Returns 1, or 0 with the message (the image is
 * closed again). Can be called again after a refusal. */
int port_disc_open(const char* path, char* msg, size_t msg_size);

/* The start-up: chooses, opens and checks the disc in the order above. `allow_dialog`: a real dialog may be shown (not in a scripted
 * run); `window` is the SDL_Window the dialog and boxes belong to (may be NULL). */
PortDiscStart port_disc_startup(const char* cli, const char* env, int allow_dialog, void* window);

/* The same order for a tool run (--dump-data, --verify-disc): no dialog, nothing opened. Returns the path or NULL. */
const char* port_disc_tool_path(const char* cli, const char* env, PortDiscSource* source);

/* The disc in use (after port_disc_startup). */
const char* port_disc_path(void);
PortDiscSource port_disc_source(void);

/* ---- Help tab: "Change disc..." --------------------------------------------------------------------------------------------- */

/* Opens the file dialog (or answers it from PORT_DISC_DIALOG) without blocking. */
void port_disc_change_begin(void* window);
/* Polled every frame: 0 while nothing happened, 1 when a pick was written to disc.path (applies at the next start), -1 when it was
 * cancelled or refused; `msg` says what happened. */
int port_disc_change_poll(char* msg, size_t msg_size);
int port_disc_change_pending(void);

/* ---- the whole-image check ---------------------------------------------------------------------------------------------------- */

typedef enum PortDiscVerifyState {
    PORT_DISC_VERIFY_IDLE,
    PORT_DISC_VERIFY_RUNNING,
    PORT_DISC_VERIFY_MATCH,    /* the retail dump's SHA-1 */
    PORT_DISC_VERIFY_DIFFERS,  /* readable, another SHA-1 (a warning: the game still runs) */
    PORT_DISC_VERIFY_ERROR,    /* could not be read to the end */
} PortDiscVerifyState;

typedef struct PortDiscVerify {
    PortDiscVerifyState state;
    uint64_t done, total; /* bytes */
    char sha1[41];
    char sha256[65]; /* SHA-256 of the same bytes, in the same pass (the versus manifest's disc line, port_manifest.h) */
    char msg[400];
} PortDiscVerify;

/* Starts the check of `path` in a background thread (nothing when one is running). */
void port_disc_verify_begin(const char* path);
void port_disc_verify_status(PortDiscVerify* out);
/* The same, synchronously, printing progress to stdout (--verify-disc). Returns the final state. */
PortDiscVerifyState port_disc_verify_run(const char* path, PortDiscVerify* out);
/* The same without the progress lines (the versus manifest, its self test). */
PortDiscVerifyState port_disc_verify_run_quiet(const char* path, PortDiscVerify* out);
/* The verdict text for a finished check (pure, for the self test). */
void port_disc_verify_verdict(PortDiscVerifyState state, const char* sha1, uint64_t size, char* msg, size_t msg_size);
/* At exit: stops and joins a running check. */
void port_disc_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif
