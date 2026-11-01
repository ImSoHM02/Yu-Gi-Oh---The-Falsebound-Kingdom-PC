# The original debug menu (scene -1)

State (2026-10-21): the retail `main.dol` still contains the developers' debug menu and it works completely, but no retail code
ever switches to it. The PC port can start it on the original, unmodified disc; on Dolphin or a console a two-byte `main.dol`
patch (or a Gecko code) does the same. What the menu is, why retail cannot reach it and what every row does is in
[`decomp/docs/game-engine.md`](../decomp/docs/game-engine.md) section 1.5.1; this page is about getting there.

Review screenshots (game content, never committed): `<scratch>/files/debug_menu/`.

## On PC

| How | What it does |
|---|---|
| `--debug-menu`, `PORT_DEBUG_MENU=1`, or Developer tab "Start in the original debug menu" (`dev.debug_menu_boot`, next start) | the game starts in the menu instead of the title, exactly like the console patch below: `game_init`'s `scene_switch(8, 0)` becomes `scene_switch(-1, 0)`, so the menu is the root of the scene stack and every scene it starts returns to it |
| a disc whose `main.dol` carries the console boot patch | the same, found by reading the word at `0x8008F6FC` of the disc's `main.dol` |
| Developer tab, "Open the debug menu" | `scene_request_push(-1, 0)` on top of the scene you are in (title, hub, map, card menus, movie; not a battle or scene 0). The F1 menu closes so the pad reaches the game |
| Developer tab "Leave it", or START in the menu or in its PREVIEW scene | `scene_request_pop()` back to the scene underneath; at the bottom of the stack (started in the menu) `scene_request_replace(8, 0)`, the title |

A request waits until nothing is in progress (scene change, fade, cut-scene, memory card screen, pause, disc error); the tab shows a
waiting request and can cancel it. Everything goes through the game's own scene functions; the menu itself is the decompiled
`scene_neg_update` / `dbg_menu_draw`, unchanged.

Good to know:

- **The scene underneath starts again when you leave.** `scene_switch` runs a scene's exit when another is pushed on it and its
  enter on the way back (the game's own scene stack). That is why "Open" is refused in a battle: the battle would be set up again
  from the debug values, not resumed, and the mission would lose it.
- **START** is not read by the menu (in the original nothing leaves it: it was the root) and scene 0 has no update handler at all,
  so START-to-leave is the port's addition, active only in those two scenes.
- **Controls** with the default keyboard layout ([input.md](input.md)): Up/Down arrows (or W/S) choose the row, Left/Right arrows the
  digit, I/K change that digit, J/L step the value by one, Space (A) runs the row; on the BATTLE row F (X) and R (Y) set the enemy's /
  player's army slot, on SE&BGM Left Shift (B) plays cue `0x1000` and R (Y) loads sound bank `0xBC`; hold E (R) while pressing A on
  ROUTE/WORLD-MAP/LOCAL-MAP to deploy all ten marshals. The menu reads pad ports 0 and 2; no binding was missing.
- **A fresh game has empty armies.** BATTLE and PREVIEW use the current save state: right after start every army monster has 0 HP
  and the battle ends at once. Run ROUTE first (A), or LOAD a save, then BATTLE / PREVIEW / LOCAL-MAP.
- **PREVIEW and BATTLE with arena 19 hang the game**, on the PC as on the console (Dolphin, 2026-10-30): arena 19's camera cursor
  masks are all zero and `battle_cam_setup` searches them forever (handbook 1.5.1, "Arena 19 hangs the game"). Use 0 to 18, or install
  a mod that takes arena 19 over ([new-arenas.md](new-arenas.md); checked 2026-10-31: BATTLE 19 day and night play to the end).
- **LOCAL-MAP needs `dbg.lsc`.** A map started from the menu loads the developers' own mission script `dbg.lsc`, which is not on
  the disc. Without it the map runs with no mission (on x64 this crashed: see "Decomp edit" below). With a mod that adds the file
  the row becomes a mission test: any mission script works, for example mission 1:

  ```
  fk_script dump <iso> --script y01 -o y01.txt
  fk_script build y01.txt -o mods/DbgScript/files/dbg.lsc --iso <iso>
  ```

  (`mods/<Mod>/files/` mirrors the disc root, [mods.md](mods.md); a path the disc does not have adds a file.) Checked: ROUTE A,
  LOCAL-MAP 00 A shows mission 1's win and loss conditions on stage 0 and plays it.

With `--autoplay`, the state line carries `dbg=<row>,<event running>,<16 row values>` while the menu is on screen (since
2026-10-30; `make_pipeline_seed.py` drives the PREVIEW row with it, `pipeline-seed.md`). PREVIEW of arena 19 hangs on PC
(`known-issues.md`, 2026-10-30).

Test hook: `--menu-script "FRAME:debugmenu=open|leave|raw|rawleave"`. `raw` and `rawleave` make the console cheats' byte writes
below at the start of that tick (same conditions, same bytes), so a PC run checks what the Gecko codes do.

Checked on PC (2026-10-21, windowed, muted, scratch card): the start option and the patched disc both boot into the menu; every row
was run (PREVIEW with and without armies, TEAM-EDIT, CHALLENGE, BATTLE fresh and after ROUTE, ROUTE, WORLD-MAP, LOCAL-MAP with and
without `dbg.lsc`, TIME, TITLE, EVENT 02, MOVIE 0, AUTOBLUR, SOFTFOCUS, SE&BGM, LOAD on an empty card, SAVE); "Open" from the title and
from TEAM-EDIT and back with START; `raw` from the title and `rawleave` from the menu and from PREVIEW; the self test (1,480 PASS);
a normal start still goes to the title.

### Decomp edit

`decomp/src/game/hud.c` `map_script_fetch` (one `#ifdef TARGET_PC` block; the GameCube line is unchanged, `main.dol: OK`,
`233 files OK`, `equiv_check` 115 WARN as before, `behav_check` 0 HIT): the map script's command pointer is
`script + 0x130 + pc * 16` with a `u32 pc`. Without `dbg.lsc` the start callback sets `pc = (0 - 0x130) / 16 - 3`, a "negative"
index: the console's 32-bit address arithmetic wraps to `script - 0x30`, but on x64 the product is a 64-bit offset of about 64 GB
and the read crashed. On PC the offset is now taken as a signed 32-bit value, which is what the console computes.

## On Dolphin or a console

You need one of these; none was run in Dolphin for this page (the owner tests them).

### A. Patched `main.dol` (most reliable)

One instruction: `0x8008F6FC` (DOL file offset `0x8C17C`) `38 60 00 08` (`li r3, 0x8`, the title) becomes `38 60 FF FF`
(`li r3, -1`, the menu). The game then starts in the menu the way the developer build did, and every row returns to it.

- Ready-made: `<scratch>/files/debug_menu/debug_menu_boot.fkp` (108 bytes, two changed bytes; apply it in the toolkit's Patch tab or
  with `fk_isotool patch --disc <iso> --out <new.iso> --patch debug_menu_boot.fkp`) and the patched image
  `<scratch>/files/debug_menu/debug_menu_boot.iso` (game content: never share it).
- By hand: `build/cw/worker_tools/debugmenu/patchdol.py <retail main.dol> <out.dol>` (checks the retail SHA-1 and the old word),
  then `fk_isotool patch --disc <iso> --out <new.iso> --file "&&systemdata/main.dol=<out.dol>"`.

### B. Dolphin patch or Gecko code (unmodified disc)

The same word written into memory before the boot reaches it (`game_init` waits for a retrace before that instruction, so a code
applied per frame is in place in time):

- Dolphin game Properties > Patches > Add: address `0x8008F6FC`, 32-bit, value `0x3860FFFF`. Or in the game's user INI
  (`GYFEA4.ini`):

  ```
  [OnFrame]
  $Start in the debug menu
  0x8008F6FC:dword:0x3860FFFF
  [OnFrame_Enabled]
  $Start in the debug menu
  ```

- Gecko code (Dolphin: Config > General > Enable Cheats, then the game's Properties > Gecko Codes > Add New Code; Swiss and
  Nintendont take the same code):

  ```
  $Start in the debug menu
  0408F6FC 3860FFFF
  ```

### C. Gecko codes to open and leave it while playing

For a disc that boots normally. They write the bytes that `scene_request_*` would write: fade slot 0 (`g_fade`, `0x801BA990`) as
`fade_start(0, 1, 0, 0, 0x3C, NULL)` leaves it (black, 60 ticks; the hand-over in `scene_neg_update` waits for that slot to run
out), then `cur_scene = -2`, `next_scene`, `next_op = 0` (`g_sys` `0x801BBC70` + 0xB9..0xBB). Op 0 replaces the scene shown, so
the stack never grows; the scene left behind is not returned to (leave goes to the title). Conditions: the button word of pad 1
(`HSD_PadCopyStatus[0].button`, `0x801B6686`), the current scene, and fade slot 0 idle.

```
$Debug menu: open (hold L + R + Z + D-pad Up)
281B6686 FF870078
2A1BBD28 FF0000FF
2A1BBD28 FF0000FE
281BA998 7FFF8000
041BA990 000000FF
041BA994 0100003C
001BA998 00000000
001BBD29 000000FE
021BBD2A 0000FF00
E0000000 80008000

$Debug menu: back to the title (hold L + R + Z + D-pad Down, in the menu or in PREVIEW)
281B6686 FF8B0074
281BBD28 FF0000FF
281BA998 7FFF8000
041BA990 000000FF
041BA994 0100003C
001BA998 00000000
001BBD29 000000FE
021BBD2A 00000800
E0000000 80008000
281B6686 FF8B0074
281BBD28 FF000000
281BA998 7FFF8000
041BA990 000000FF
041BA994 0100003C
001BA998 00000000
001BBD29 000000FE
021BBD2A 00000800
E0000000 80008000
```

Line by line (open): if the held buttons include L, R, Z and Up (`28`: 16-bit equal under a mask); if `cur_scene` is not -1 and not
-2 (`2A`: not equal, the high byte `prev_scene` masked off); if fade slot 0 is idle (bit `0x80` of its flags byte); write the fade
slot's colour word, its mode/speed/cur/max word and its flags byte; write `cur_scene = -2`, then `next_scene = -1, next_op = 0`;
end. L and R must be pressed all the way (the digital click). The PC check of exactly these writes (`debugmenu=raw|rawleave`)
opened the menu from the title and went back to the title from the menu and from PREVIEW. What is not checked: the conditional
codetypes themselves (`28`/`2A` read as "16 bits at the address, masked bits ignored, equal / not equal", several in a row
ANDed, `E0000000 80008000` ending them) in a real code handler; if C does nothing, route A or B still works.

### Test guide for Dolphin

1. Easiest: in Dolphin open `debug_menu_boot.iso` (or your own copy patched with `debug_menu_boot.fkp`). Or keep your normal ISO and
   add the patch or the Gecko code of B (Config > General > Enable Cheats for Gecko codes; patches need no switch).
2. Start the game. After the usual black fade you should see a black screen with 16 white rows, PREVIEW at the top highlighted in
   red with `00` next to it, down to SAVE; TITLE shows `1`, SE&BGM `9000`. There is no title screen or company logo first.
3. Move with the D-pad or stick (up/down), choose a digit with D-pad left/right, change it with the C-stick (up/down: the digit,
   left/right: the value by one). A runs the row; a short sound plays.
4. Things to try:
   - TITLE, A: the normal title (value `1` as at boot, `0` straight to the title screen with its jingle); the menu is under it (quitting to the title from the game goes back to the
     title, not the menu).
   - EVENT, set `02`, A: the opening quote ("Those who claim to control the gods..."), drawn over the menu.
   - MOVIE `0`, A: the opening movie (from the company logo, looped); START comes back to the menu. `1` and `2` have no movie.
   - ROUTE (`0` Yugi, `1` Kaiba, `2` Joey), A: sets up that story's armies (nothing visible); then BATTLE `00`, A: a real battle with
     those armies; it returns to the menu when it ends. PREVIEW `06` after ROUTE: arena 6 with both armies standing in it.
   - PREVIEW never leaves by itself (no update handler, as in the original): reset (Emulation > Reset in Dolphin, the console's
     Reset button), or use the "back to the title" code of C.
   - LOCAL-MAP loads `dbg.lsc`, which the disc does not have: the map runs with no mission. On the console that reads 0x30 bytes
     before the script buffer as commands; it ran harmlessly on PC, but treat it as undefined.
   - LOAD / SAVE: the game's own memory card screens (SAVE writes a real save of the current state).
5. With the codes of C on a normally booting disc: hold L + R + Z and press D-pad Up anywhere outside a fade; the screen fades to
   black and the menu appears. L + R + Z + D-pad Down in the menu (or in PREVIEW) fades to the title.

If something else appears (a freeze on black, the title instead of the menu), note which route (A, B or C) and what you saw.
