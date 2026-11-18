# Test runs

How automated runs of the game and the toolkit start their windows. The tests themselves are described with their features
(`--selftest` in `boot-bringup.md`, versus in `versus-online.md`, the flight recorder in `flight-recorder.md`).

## Minimized test windows

Test runs start with the window minimized, so nothing appears on screen and nothing takes the focus:

```
PORT_WINDOW_POS=2080,100 SDL_WINDOW_ACTIVATE_WHEN_SHOWN=0 SDL_WINDOW_ACTIVATE_WHEN_RAISED=0 PORT_WINDOW_MINIMIZED=1 yugioh_fk --windowed --mute ...
```

| Mode | Game, toolkit | What still works |
|---|---|---|
| minimized | `--minimized` or `PORT_WINDOW_MINIMIZED=1` | everything except window screenshots: the frames are drawn and presented at the window's size, the self tests, versus, replays and the flight recorder (its pictures come from the GPU) |
| beyond the desktop | `--offscreen` or `PORT_WINDOW_MINIMIZED=offscreen` | everything, also window screenshots (`--shot`, the script `shot` op, the versus `shots =` hook, `PORT_VS_VIEW_SHOTS`, the toolkit's `--screenshot`); the pictures are the same bytes as on screen |

- Use `--offscreen` whenever the run takes window screenshots. A minimized window has no picture to capture: the screenshots use
  `PrintWindow` and the compositor keeps nothing of a minimized window, so each one fails (`screenshot ...: failed`).
- The flag wins over the variable. The variable reaches the processes a run starts itself (the versus lobby's second process, a
  replay's playback), which keep the mode.
- Give a position (`PORT_WINDOW_POS`, `--window-pos`, `window.x`/`window.y`) and a windowed start. The window is then made beyond the
  right edge of the desktop, so the second Aurora shows it before the port can act is not seen. Without a position the minimized
  mode shows the window for that second where the system places it, and the off-screen mode does nothing. A minimized window's restored place is the requested position (restore it from the taskbar to look at it); an
  off-screen one stays out of sight (Win+Shift+Left or Right brings it onto a monitor).
- Minimizing uses `SW_SHOWMINNOACTIVE`, never `SDL_MinimizeWindow`: on Windows that sends `SW_MINIMIZE`, which activates the next
  window in the Z order (one of the user's own).
- A start state in `STARTUPINFO` (`Start-Process -WindowStyle Minimized`, `STARTF_USESHOWWINDOW` + `SW_SHOWMINNOACTIVE`) is not enough on
  its own: SDL shows the window with `SW_SHOWNA`, which Windows does not replace, so the window opened normally and was minimized
  only by a later call, seconds in, or not at all (MINWIN, 2026-11-04).
- Code: `src/port_test_window.c`, called by `port_display.c` and the toolkit's `tk_main.cpp`.

`tools/vs_online_test.py` starts both programs minimized, or beyond the desktop with `--shots`; `--window-mode
minimized|offscreen|normal` overrides it.

## Where a test run's files go

The game is portable by default (`disc.md`, "Where the port's own files go"): a run of a build folder writes `yugioh_fk.ini`, `user/`
(the memory card), `cache/`, `crash/` and `replays/` into that build folder, never into the per-user folder. To keep a run's files
apart, give it its own folder with `--data-dir <scratch>` (the whole layout there), or move single parts with `--card-dir`,
`--cache-dir` (`PORT_CACHE_DIR`), `--settings`, `--mods-dir` and `PORT_CRASH_DIR`. `--print-paths` (with the same options) shows where a
run would write, without creating anything. The test tools (`vs_online_test.py`, `vs_replay_test.py`, `framegen_stall_test.py`,
`make_pipeline_seed.py`) give each side `PORT_DATA_DIR`. Tests of the read-only fallback use `PORT_USER_DIR=<scratch>` in place of the per-user
folder, which since 2026-11-18 also takes Aurora's own files.
