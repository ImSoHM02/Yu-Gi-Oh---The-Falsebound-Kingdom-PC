# Hold-to-fast-forward (2026-10-13)

Hold a key (or a gamepad button) and the game runs faster; let go and it is back at the normal speed at the next tick. The game's logic
is not changed: it still runs its own 30 Hz ticks, in the same order, with the same retrace count per tick. What changes is how many of
them the host runs in a second, and how many of them are drawn.

Code: `port/src/port_fastfwd.c/.h` (key and gamepad state, the group logic, the settings), `port_loop.c` (one decision per tick),
`port_framegen.c` (`port_framegen_set_ff`, `_tick_discard`, `_present_now`), `sdk_vi.c` (`port_vi_period_ns`), `audio_out.cpp`
(`port_audio_set_fastforward`), the menu (`port_menu_controls.cpp` the key and button rows, `port_menu.cpp` the indicator),
`port_selftest_fastfwd.c`. No Aurora patch and no decomp edit.

## Settings

| Key | Meaning | Default |
|---|---|---|
| `ff.speed` | game ticks per shown frame while held, 2 to 8 (the menu's Controls tab, "Fast forward (hold)") | 4 |
| `ff.key` | an SDL key name (`` ` ``, `F2`, `Left Ctrl`...), empty = none; click-to-capture in the Controls tab | `` ` `` (the backtick key) |
| `ff.pad` | an SDL gamepad button name (`rightstick`, `back`...), empty = none; click-to-capture | none |
| `ff.indicator` | show `>> FAST FORWARD x4` in the top left corner of the picture while it is on | on |

**The default key is the backtick, not Tab.** Tab is the Z button of the default keyboard layout (`input.md`), and Left Ctrl would meet
Windows' Ctrl+Shift keyboard-layout switch (Left Shift is B). The gamepad button is unbound by default: a click on the right stick is
easy to make by accident while pushing the C-stick, and an unwanted fast forward is worse than an unbound button. Bind one in the Controls
tab. A key or button that is also a game input does both; the Controls tab warns when the key is bound in the game.

The key is read from the event stream (`port_ff_handle_event`: key down and up, the window losing the focus, Aurora's pause), so a key
that the menu's rebinding is waiting for or a text field that is being typed in never starts it. The gamepad button is polled from SDL's
gamepad state each tick (the same way as the menu's Back-button shortcut). Both work with the menu open.

## What a tick does while it is held

`ff.speed = N`. Ticks go in groups of N:

* the first N - 1 are **silent**: the game runs them completely (scene update, its draw code, the pad read, the sound driver, the
  disc loader), but nothing is shown. Their GX commands are taken out of Aurora's FIFO at the end of the tick, the same way a held-back
  tick of the frame generation is taken (`capture_append`), and thrown away unwalked (`port_framegen_tick_discard`). No Aurora frame is
  started for them, so they cost the game's own CPU time and almost no GPU time;
* the last one is **shown**: an ordinary live tick (`aurora_begin_frame` ... `aurora_end_frame`, the menu drawn on it), exactly as at
  30 Hz.

The virtual retrace clock (`sdk_vi.c`) runs N times faster while it is on: a tick, two retraces of 1/60 s, takes 1/N of its 33.3 ms, so the
game runs N times as fast as the original and 30 pictures a second are shown. If the machine cannot keep up (the game's own work for N
ticks takes more than 33 ms), the clock falls behind and the ticks simply come as fast as they can; a stall of more than four retrace
periods is forgiven (the same rule as at normal speed).

`PORT_TURBO` runs (unpaced) still use the groups: only the sleeping is skipped.

### Why throwing the commands away is safe

A dropped tick must not leave Aurora in a state the next one depends on. What the next tick needs from the GX state is set by the tick
itself: HSD invalidates its state caches at the end of every pass and of every tick (`fn_800A1A78`, `fn_8009E100`), so the next draw sets
what it uses; textures and models are named by data pointer and version in the stream of the tick that uses them; Aurora's `GXDestroy*`
calls (the only commands with an effect on later frames besides state) are not used by the game. The frame generation layer already
relies on the same (a tick whose frame is left out when the display cannot keep up, `port_framegen_present_first` with n = 0).
The one visible difference: an effect that integrates a copy of the previous picture (the battle intro's blur, the shadow map of the
previous frame) integrates once per shown tick, not once per tick, while the key is held.

### A silent tick that is shown after all

The pause screen draws a copy of the last picture (`snapshot_valid`, `fn_8009F6DC`), which a tick asks for by setting a flag
(`fn_8009D874` / `fn_8009D834`) that is checked at the end of the normal-frame branch. If a silent tick asks, the loop does not
discard its commands: it presents the tick once as it is (`port_framegen_tick_end(0)`, `port_framegen_present_now`), which also takes
the copy, and the group ends there. The pause and disc-error screens themselves (and the tick right after the one that asked) are
never fast-forwarded.

### Where it does not act

`port_ff_tick_begin(blocked)`: `blocked` is set while the movie player runs (its sound and picture are timed by the host: `lbl_801D1078[0]`
and `fn_800CB738() >= 0`), on the pause screen (`fn_8009D7F4`) and on the disc-error screen. The key is then ignored, a group in
progress ends, and the tick is an ordinary one.

## Sound

Silence. The sound driver keeps running on the virtual retrace clock (it owes 200/60 AX frames per retrace, so it runs N times as many
AX frames per second of host time), but its mixer is bypassed: `port_audio_mixing()` answers 0, the voices advance by arithmetic only
(`snd_dsp.h advance_timing`, the path of `--mute` runs), the AX frame is silence, the AI output is dropped and nothing reaches the
device or a WAV dump. So the driver's timers, cues and stream reads stay in step with the game (music and sound cues start at the right
game time and are in the right place when the key is released) and nothing has to be played faster than the device takes it.
What is already queued at the device (about 40 ms) plays out; on release the queue is emptied of that leftover and the first output
prebuffers again as after an underrun (not counted as one in the log).

The alternative, mixing at N times the rate and resampling down, would pitch the music up and burn CPU on a mixer nobody listens to; playing
the sound at normal speed would fall behind at once. Skipping the mix is also what keeps the driver's state exact.

A WAV dump (`--audio-wav`) therefore has a gap for the fast-forwarded time: it holds only the sound of the normal ticks.

## Frame generation

Off while the key is held. With a frame rate above 30 (`graphics.fps`, `frame-rate.md`) the silent ticks are held back and discarded
as above and the shown tick of a group is a **live** tick: presented once, not interpolated, without the extra frames. At the first
normal tick after the release the frame generation layer starts again with no previous tick to interpolate from (the shown tick of
the last group cleared it), so the first held-back tick is shown as it is and interpolation resumes at the one after.

## Verification

See "Verification" at the end of this file for the numbers.
