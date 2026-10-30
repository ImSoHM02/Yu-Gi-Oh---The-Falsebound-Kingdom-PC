/*
 * "Preparing shaders N / M": a small message with a progress bar while Aurora compiles render pipelines (port/docs/pipeline-seed.md,
 * "The shader message"). This module decides when it shows and what it says from Aurora's counters; the settings menu draws it
 * (port_menu.cpp, draw_shader_message).
 */
#ifndef PORT_SHADERMSG_H
#define PORT_SHADERMSG_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Registers graphics.shader_message (on by default). */
void port_shadermsg_define_settings(void);

/* Scripted runs (--selftest, --frames, --seconds, --input-script, --autoplay, --shot, PORT_NO_DIALOG=1) leave the message out so that
 * their screenshots do not change. PORT_SHADER_MSG=1 shows it anyway (with the setting on), 0 never, demo always (a fixed sample
 * "312 / 749" for placement screenshots). */
void port_shadermsg_set_automated(int automated);

typedef struct PortShaderMsg {
    int visible;    /* draw it this frame */
    float alpha;    /* 1 while compiling; falls to 0 in the fade after the queue emptied */
    uint32_t done;  /* pipelines of this burst compiled so far */
    uint32_t total; /* pipelines of this burst: done + still queued */
} PortShaderMsg;

/* Once per presented frame: reads Aurora's counters and says what to show. */
void port_shadermsg_frame(PortShaderMsg* out);

/* Since start: draws Aurora skipped because their pipeline was not compiled yet, and queued pipelines it finished. */
uint32_t port_shadermsg_skipped_draws(void);
uint32_t port_shadermsg_finished_pipelines(void);

/* Self test of the timing rules with made-up counters (called from port_selftest.c). Returns the number of failures. */
int port_selftest_shadermsg(void);

#ifdef __cplusplus
}
#endif

#endif
