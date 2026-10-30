/*
 * When to show "Preparing shaders N / M" (port/docs/pipeline-seed.md, "The shader message").
 *
 * Aurora compiles render pipelines on a worker thread: at start the whole known set in the background (the warm-up of the pipeline
 * cache and the starter cache), later any new one a frame needs, and it skips a draw until that draw's pipeline is ready. Its counters
 * (AuroraStats, Aurora patch 0003): queuedPipelines (waiting or compiling now), finishedPipelines and skippedDraws (both since start).
 *
 * A burst starts when the queue stops being empty. Its numbers: done = finished - finished when the queue was last empty, total =
 * done + queued. The message shows once the burst has lasted SHOW_AFTER and either a draw was skipped in it (the player sees missing
 * things) or, for a background warm-up that skips nothing, the rest is far from done (at the rate so far, more than SHOW_MIN_LEFT
 * left). A warm cache never shows it: D3D12 and D3D11 have all 749 pipelines ready in 0.17-0.3 s from Dawn's cache; Vulkan takes 2.7
 * to 3.9 s even then, but fast (about 240 done at 0.5 s, 1.1 s left), so the SHOW_MIN_LEFT rule leaves it out; a cold warm-up has
 * 15 to 50 s left at 0.5 s. After the queue empties it stays full for HOLD, then fades over FADE. A burst that starts again while it
 * is still up carries on with the same count.
 */
#include "port_shadermsg.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <aurora/gfx.h>

#include "port_settings.h"
#include "port_time.h"

#define MS 1000000ull
#define SHOW_AFTER (500 * MS)
#define SHOW_MIN_LEFT (2000 * MS)
#define HOLD (800 * MS)
#define FADE (400 * MS)

typedef struct State {
    int bursting;           /* the queue is not empty */
    int shown;              /* the message is up (also during the hold and the fade) */
    uint64_t start_ns;      /* start of the burst the count began with */
    uint64_t empty_ns;      /* when the queue emptied (hold and fade) */
    uint32_t base_finished; /* finished pipelines when the queue was last empty */
    uint32_t base_skipped;  /* skipped draws at the start of the burst */
    uint32_t total;         /* the largest total seen in this count */
} State;

typedef struct Sample {
    uint32_t queued, finished, skipped;
} Sample;

static State g_state;
static int g_automated;
static int g_force = -1; /* PORT_SHADER_MSG: -1 none, 0 off, 1 on, 2 demo */

static const PortSettingDef k_settings[] = {
    { "graphics.shader_message", PORT_SETTING_BOOL, "Graphics", "Show shader preparation", 1, 0, NULL, 0, 0, 0, 0, NULL,
      "a small message with a progress bar in the bottom right corner while shaders are being prepared (the first start, a new "
      "graphics driver or API); only when it takes longer than half a second" },
};

void port_shadermsg_define_settings(void)
{
    const char* env = getenv("PORT_SHADER_MSG");

    port_settings_define(&k_settings[0]);
    if (env != NULL && env[0] != '\0') {
        g_force = strcmp(env, "demo") == 0 ? 2 : (strcmp(env, "0") == 0 ? 0 : 1);
    }
}

void port_shadermsg_set_automated(int automated)
{
    g_automated = automated != 0;
}

/* One step of the rules: the state, the time, the counters and whether the message may show at all. */
static void step(State* s, uint64_t now, Sample c, int enabled, PortShaderMsg* out)
{
    memset(out, 0, sizeof(*out));
    if (c.queued > 0) {
        if (!s->bursting && !s->shown) {
            s->start_ns = now;
            s->base_skipped = c.skipped;
            s->total = 0;
        }
        s->bursting = 1;
        s->empty_ns = 0;
    } else {
        if (s->bursting) {
            s->empty_ns = now;
        }
        s->bursting = 0;
        if (!s->shown) {
            s->base_finished = c.finished;
        }
    }

    {
        uint32_t done = c.finished - s->base_finished;
        uint32_t total = done + c.queued;

        if (total < s->total && c.queued > 0) {
            total = s->total; /* a counter read between the two of another thread's update: never let the total go back */
        }
        if (done > total) {
            done = total;
        }
        s->total = total;
        out->done = done;
        out->total = total;

        if (!s->shown && s->bursting && enabled && now - s->start_ns >= SHOW_AFTER) {
            uint64_t elapsed = now - s->start_ns;
            /* the time the rest takes at the rate so far (no pipeline finished yet: a long time) */
            double left_ns = done > 0 ? (double)elapsed * (double)c.queued / (double)done : 1e18;

            if (c.skipped != s->base_skipped || left_ns >= (double)SHOW_MIN_LEFT) {
                s->shown = 1;
            }
        }
    }

    if (!s->shown) {
        return;
    }
    if (!s->bursting) {
        uint64_t since = now - s->empty_ns;

        if (since >= HOLD + FADE) {
            s->shown = 0;
            s->base_finished = c.finished;
            return;
        }
        out->alpha = since <= HOLD ? 1.0f : 1.0f - (float)(since - HOLD) / (float)FADE;
        out->done = out->total;
    } else {
        out->alpha = 1.0f;
    }
    out->visible = enabled;
}

static Sample read_counters(void)
{
    const AuroraStats* as = aurora_get_stats();
    Sample c = { 0, 0, 0 };

    if (as != NULL) {
        /* finished first: a pipeline finishing between the two reads then counts as still queued, never twice */
        c.finished = *(volatile const uint32_t*)&as->finishedPipelines;
        c.skipped = *(volatile const uint32_t*)&as->skippedDraws;
        c.queued = *(volatile const uint32_t*)&as->queuedPipelines;
    }
    return c;
}

void port_shadermsg_frame(PortShaderMsg* out)
{
    int enabled;

    if (g_force == 2) {
        memset(out, 0, sizeof(*out));
        out->visible = 1;
        out->alpha = 1.0f;
        out->done = 312;
        out->total = 749;
        return;
    }
    if (g_force >= 0) {
        enabled = g_force == 1 && port_settings_get_int("graphics.shader_message") != 0;
    } else {
        enabled = !g_automated && port_settings_get_int("graphics.shader_message") != 0;
    }
    {
        static int was_shown;
        static uint64_t shown_ns;
        uint64_t now = port_clock_ns();
        Sample c = read_counters();

        step(&g_state, now, c, enabled, out);
        /* one line when it appears and one when it is gone (a player's log says what the start-up cost) */
        if (out->visible && !was_shown) {
            shown_ns = now;
            printf("[port] shader message: shown after %.1f s of compiling, %u / %u pipelines, %u draws skipped so far\n",
                   (double)(now - g_state.start_ns) * 1e-9, out->done, out->total, c.skipped - g_state.base_skipped);
        } else if (!out->visible && was_shown) {
            printf("[port] shader message: gone, %u pipelines in %.1f s from the burst's start (shown for %.1f s), %u draws skipped\n",
                   g_state.total, (double)(now - g_state.start_ns) * 1e-9, (double)(now - shown_ns) * 1e-9,
                   c.skipped - g_state.base_skipped);
        }
        was_shown = out->visible;
    }
}

uint32_t port_shadermsg_skipped_draws(void)
{
    const AuroraStats* as = aurora_get_stats();

    return as != NULL ? as->skippedDraws : 0u;
}

uint32_t port_shadermsg_finished_pipelines(void)
{
    const AuroraStats* as = aurora_get_stats();

    return as != NULL ? as->finishedPipelines : 0u;
}

/* ---- self test ---------------------------------------------------------------------------------------------------- */

static int st_failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: shader message: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        st_failures++;
    }
}

/* Runs a burst at 60 frames per second: `count` pipelines from `from` finished ones, `per_frame` finishing each frame, `skips`
 * draws skipped on its first frame. Returns the frame (from 0) the message first showed, -1 if never; *last_visible gets the last
 * frame it was up, counting on after the queue emptied. */
static int run_burst(State* s, uint64_t* now, uint32_t from, uint32_t count, double per_frame, uint32_t skips, int enabled,
                     int* last_visible, PortShaderMsg* at_show, PortShaderMsg* at_empty)
{
    const uint64_t frame = 16666667ull;
    int first = -1;
    int f;
    double done = 0.0;

    *last_visible = -1;
    for (f = 0; f < 60 * 60 * 10; f++) {
        Sample c;
        PortShaderMsg m;

        done = per_frame * f;
        if (done > count) {
            done = count;
        }
        c.finished = from + (uint32_t)done;
        c.queued = count - (uint32_t)done;
        c.skipped = 1000 + (f > 0 ? skips : 0);
        step(s, *now, c, enabled, &m);
        if (m.visible) {
            if (first < 0) {
                first = f;
                if (at_show != NULL) {
                    *at_show = m;
                }
            }
            *last_visible = f;
        }
        if (c.queued == 0 && at_empty != NULL && (uint32_t)done == count && f > 0 && at_empty->total == 0) {
            *at_empty = m;
        }
        *now += frame;
        if (c.queued == 0 && !m.visible && f > 0) {
            break;
        }
    }
    return first;
}

int port_selftest_shadermsg(void)
{
    State s;
    uint64_t now = 1000000000ull;
    int first, last;
    PortShaderMsg shown, empty;

    st_failures = 0;
    memset(&s, 0, sizeof(s));

    /* a warm D3D12 cache: 749 pipelines from Dawn's cache in about 0.3 s (18 frames; 0.35 s measured 2026-10-30) */
    first = run_burst(&s, &now, 0, 749, 749.0 / 21.0, 0, 1, &last, NULL, NULL);
    check(first < 0, "a warm cache (749 pipelines in 0.35 s) never shows it");

    /* the cold warm-up: about 8 pipelines a second */
    memset(&shown, 0, sizeof(shown));
    memset(&empty, 0, sizeof(empty));
    first = run_burst(&s, &now, 749, 749, 8.0 / 60.0, 0, 1, &last, &shown, &empty);
    check(first == 30, "a slow warm-up shows after half a second");
    check(shown.total == 749 && shown.done <= 5 && shown.alpha == 1.0f, "with the burst's own count (done of 749)");
    check(empty.done == 749 && empty.total == 749 && empty.alpha == 1.0f, "the count reaches 749 / 749 when the queue empties");
    {
        int empty_frame = (int)(749.0 / (8.0 / 60.0)) + 1;
        int after = last - empty_frame;

        check(after >= 66 && after <= 74, "and it stays about 0.8 s, fades for 0.4 s and is gone");
    }

    /* a short burst that skips draws, but is over in 0.4 s: never shows */
    first = run_burst(&s, &now, 1498, 12, 12.0 / 24.0, 5, 1, &last, NULL, NULL);
    check(first < 0, "a burst over in 0.4 s does not show, even with skipped draws");

    /* a burst that skips draws and would end soon at its rate, but lasts 0.6 s: shows (the player sees missing draws) */
    first = run_burst(&s, &now, 1510, 36, 1.0, 4, 1, &last, &shown, NULL);
    check(first == 30, "a burst with skipped draws that lasts over half a second shows");
    check(shown.total == 36, "with only its own pipelines in the count");

    /* the same burst without skipped draws: at its rate only 0.1 s are left at 0.5 s, so it does not show */
    first = run_burst(&s, &now, 1546, 36, 1.0, 0, 1, &last, NULL, NULL);
    check(first < 0, "a background burst about to finish does not show");

    /* Vulkan's warm start: 749 pipelines, about 240 of them done at 0.5 s (1.1 s left at that rate), no skipped draws */
    first = run_burst(&s, &now, 1582, 749, 240.0 / 30.0, 0, 1, &last, NULL, NULL);
    check(first < 0, "a warm Vulkan start (about 240 of 749 done at 0.5 s) does not show");

    /* the setting off */
    first = run_burst(&s, &now, 2331, 749, 8.0 / 60.0, 0, 0, &last, NULL, NULL);
    check(first < 0, "graphics.shader_message off: never shown");

    check(port_settings_find("graphics.shader_message") != NULL &&
              port_settings_find("graphics.shader_message")->def_int == 1,
          "the setting graphics.shader_message exists, on by default");
    {
        const AuroraStats* as = aurora_get_stats();

        check(as != NULL && as->finishedPipelines <= as->createdPipelines,
              "Aurora's finished pipelines (patch 0003) never exceed the pipelines it created");
    }
    return st_failures;
}
