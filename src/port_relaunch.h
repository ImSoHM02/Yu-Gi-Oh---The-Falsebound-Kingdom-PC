/*
 * Starting the program again with other arguments (lane OV4, docs/versus-online.md "The session process"): online versus runs in a
 * fresh process of its own (--versus-lobby), so both PCs share their whole history from the boot on (docs/multiplayer-plan.md section
 * 2, "Round start"); leaving a session from the middle of a battle starts the normal game again.
 *
 * The request is made at any time; the new process is started at the very end of main, after this one has shut everything down
 * (settings written, window closed, audio stopped), so the two never hold the window or the audio device at once.
 */
#ifndef PORT_RELAUNCH_H
#define PORT_RELAUNCH_H

#ifdef __cplusplus
extern "C" {
#endif

typedef enum PortRelaunchMode {
    PORT_RELAUNCH_NONE = 0,
    PORT_RELAUNCH_VERSUS, /* the same arguments plus --versus-lobby */
    PORT_RELAUNCH_NORMAL, /* the same arguments without --versus-lobby and --vs-auto <file> */
    PORT_RELAUNCH_REPLAY, /* OV5: the same arguments plus --replay <file> (port_relaunch_set_replay) */
} PortRelaunchMode;

/* Every mode leaves out --replay <file>, --replay-quit and --replay-shots <dir> of this run (a playback's own arguments). */
void port_relaunch_set_replay(const char* path);

/* main(): the arguments the next process starts from (kept by reference). */
void port_relaunch_init(int argc, char** argv);
void port_relaunch_request(PortRelaunchMode mode);
PortRelaunchMode port_relaunch_pending(void);
/* At the end of main: starts the requested process (Windows: CreateProcess, then this one returns; POSIX: exec). Returns 0 when one was
 * started (or none was asked for), -1 on failure (message printed). */
int port_relaunch_run(void);

#ifdef __cplusplus
}
#endif

#endif
