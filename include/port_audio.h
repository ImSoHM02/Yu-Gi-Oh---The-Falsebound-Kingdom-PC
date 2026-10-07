/*
 * Port-side audio host (silent): the AX voice emulation and the completion queue that run the Konami sound
 * driver's own state machines on the main thread. See port/docs/sound-host.md.
 */
#ifndef PORT_AUDIO_H
#define PORT_AUDIO_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The AX frame: 160 stereo samples at 32 kHz = 5 ms, 200 frames per second (the driver counts its timers in
 * 5 ms steps: SndStream::timer -= 5). */
#define PORT_AX_FRAME_SAMPLES 160
#define PORT_AX_FRAMES_PER_SEC 200

/*
 * Time advances with the virtual retrace (sdk_vi.c calls this once per retrace, before it sleeps): every
 * retrace owes 200 / 60 AX frames, so a 30 Hz game frame (two retraces) runs 6 or 7 AX frames and three game
 * frames run exactly 20. Does nothing until the driver has called AXInit.
 */
void port_audio_retrace(void);

/*
 * One AX frame: the emulated DSP advances every running voice by 160 samples, queued DVD and ARQ completions
 * are delivered, the driver's frame callback (AXRegisterCallback) runs, then pending voice parameters are
 * synchronised (AX's __AXSyncPBs). Used by port_audio_retrace and by the self test.
 */
void port_ax_step(void);

/* The frame callback the driver registered (the self test swaps it out while it drives voices by hand). */
void (*port_ax_get_callback(void))(void);

/* Byte-order conversion of the driver's headers as they come off the disc (snd_host.cpp), exposed for the self test. */
void port_snd_swap_group_bank(void* bank);  /* a 0x6020-byte SndGroupBank */
void port_snd_swap_stream_bank(void* bank); /* a 0xE0-byte SndStreamBank */

/* Statistics for the status line and the self test. */
uint32_t port_ax_frame_count(void);   /* AX frames run since AXInit */
uint32_t port_ax_running_voices(void); /* acquired voices whose DSP state is "running" */
uint32_t port_ax_acquired_voices(void);

/*
 * Completion queue (snd_host.cpp): the driver's DVD read callbacks and ARQ callbacks are queued by the host
 * hooks and delivered at the start of the next AX frame, on the main thread, never inside the call that
 * queued them (the console runs them from the DVD / DSP DMA interrupt).
 */
void port_snd_deliver_completions(void);
uint32_t port_snd_pending_completions(void);

/* snd_host.cpp: called by AXInit, once the driver has cleared its state (see the comment there). */
void port_snd_on_ax_init(void);

/* PORT_TRACE_SND=1: print the driver's reads, ARAM transfers and voice events. */
int port_snd_trace(void);   /* 0 off, 1 events, 2 events and state dumps */
void port_snd_dump_state(void);

/* Reads of the sound driver served so far (statistics). */
uint32_t port_snd_dvd_reads(void);
double port_snd_dvd_read_ms_max(void);   /* longest single read, which blocks the main thread */
double port_snd_dvd_read_ms_total(void);

#ifdef __cplusplus
}
#endif

#endif
