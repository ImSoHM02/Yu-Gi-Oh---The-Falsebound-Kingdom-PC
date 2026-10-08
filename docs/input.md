# Input: keyboard layout and scripted input

State (2026-10-08): the game reads pad port 0 from Aurora's PAD layer. A default keyboard layout is bound at start-up,
and `--input-script` injects timed events at the PAD source for runs without a human. Both sit below `PADRead`; no
game state is touched above it. A full mouse and keyboard feature (rebinding UI, mouse pointer) is later work.

## How the game reads the pad

`fn_80092FC0` (once per frame, `main.c` and `port_loop.c`) calls `HSD_PadRenewStatus`, which calls `PADRead(stat)`
(`controller.c`), queues the four `PADStatus` and derives button, trigger, release and repeat edges
(`HSD_PadCopyStatus`). The game's accessors (`fn_80092C84(0, PAD_Q_TRIGGER, HSD_PAD_START)` and friends in `pad.c`)
read those. Aurora's `PADRead` turns SDL gamepad and keyboard state into the `PADStatus` of each port and reports
`PAD_ERR_NO_CONTROLLER` for a port with neither a gamepad nor a keyboard bound nor a virtual status. Aurora's keyboard
source has no default bindings (every key is `PAD_KEY_INVALID`).

## Default keyboard layout (port 0)

`port_input_init()` (`port/src/port_input.c`, called from `pc_main.c` right after `aurora_initialize`) calls `PADInit()`
(the game's own `HSD_PadInit` calls it again later: a no-op) and binds, unless the user's saved bindings
(`keyboard_bindings.dat` in Aurora's user path) already define a keyboard for port 0:

| GameCube | Key |
|---|---|
| A | Space |
| B | Left Shift |
| X | F |
| Y | R |
| Z | Tab |
| L | Q |
| R | E |
| START | Enter |
| D-pad up, down, left, right | Up, Down, Left, Right arrow |
| Main stick up, left, down, right | W, A, S, D (full deflection) |
| C-stick up, left, down, right | I, J, K, L (full deflection) |

L and R are digital on the keyboard: Aurora reads a pressed L or R button as a full analog press (180), which is what the
game's analog reads see. Opposite keys on one axis cancel. A connected gamepad (SDL) still works: Aurora gives it its own
default mapping and the keyboard is an additional source for port 0. The layout follows the one in Aurora's own pad
adapter test (A on Space, START on Enter, Tab for Z, Q and E for L and R, arrows, WASD, IJKL), with Left Shift for B and
F, R for X and Y (the test uses the mouse for B).

## Alt+Enter and a scripted pad (2026-10-09, `display.md`)

Enter is START and Alt+Enter toggles borderless fullscreen (F11 too). HSD's pad read goes through `port_PADRead`
(`controller.c` is compiled with `PADRead` redirected, `port/CMakeLists.txt`), which withholds START while Alt is held, so the
toggle does not also press START. A scripted run (`--input-script`) owns the pad: between its events a neutral virtual status
stays installed, so a real keyboard or controller cannot change what the script does.

## Scripted input

`--input-script "<script>"` (`port_input_set_script`, `port_input_begin_frame`):

```
script = item { "," item }
item   = FRAME ":" input { "+" input } [ "/" HOLD ]
input  = A | B | X | Y | Z | L | R | START | UP | DOWN | LEFT | RIGHT       (buttons)
       | LX=n | LY=n | CX=n | CY=n                                          (sticks, -127 to 127)
       | TL=n | TR=n                                                        (triggers, 0 to 255)
```

`FRAME` is the game frame (the number of completed frames, as in `--shot`); the inputs are down for `HOLD` frames
(default 4). Examples: `"400:START"`, `"120:START,180:A/10"`, `"300:UP+A"`, `"500:LY=100/30"`. Overlapping events are
OR-ed for buttons; a later non-zero stick or trigger value wins. A script has at most 1024 events (it was 256 until the
story-mode runs of `file-conversion.md`, which press A every 30 frames for 10,000 frames). A malformed script makes the
program exit with status 2 and a message.

At the start of each game frame, before the game reads the pads, `port_loop.c` calls `port_input_begin_frame(frame)`, which
installs the combined status with `PADSetVirtualStatus(0, ...)` (Aurora's own hook for injecting a status below `PADRead`;
the real keyboard and gamepad keep working in parallel) or removes it with `PADClearVirtualStatus(0)` when no event is
active. HSD then derives its edges from successive reads exactly as with a human.

## Verification

* `--selftest` (`port_selftest_input.c`, 40 checks): the parser (good scripts, four kinds of malformed ones); a script read
  through `PADRead` frame by frame (START, two buttons, a hold, stick values, a digital L with a trigger value, nothing
  left behind); every key of the layout through real SDL key events (`SDL_PushEvent`, then `aurora_update()`, then
  `PADRead`): 12 buttons, 4 main stick directions, 4 C-stick directions, the analog L from the digital Q, and release.
* A run: `yugioh_fk.exe --disc <image> --input-script "400:START" --shot-dir <dir> --shot 395,500` shows "PUSH START" at frame
  395 and the NEW GAME / LOAD GAME menu at frame 500 (`boot-bringup.md`).

## Not verified

* Real key presses and a real gamepad by a human (the key path is verified with synthesised SDL key events; the
  gamepad path is Aurora's).
* The keyboard layout on a non-US keyboard: bindings are by scancode (physical key position), as Aurora's adapter does.
* Ports 1 to 3 and rumble (`PADControlMotor` is Aurora's).
