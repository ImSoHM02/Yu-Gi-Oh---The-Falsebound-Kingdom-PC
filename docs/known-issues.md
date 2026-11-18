# Known issues (PC port)

Problems that are still open, and quirks of the original game a player can meet. Fixed problems are not listed (the fix and its story
are in git history and in the doc of the area).

## Open

### Draws missing while new pipelines compile on a cold shader cache (mostly Direct3D 11)

Aurora compiles a pipeline it has not seen yet in the background and skips every draw that needs it until it is ready (`effects.md`,
"Effect look suspects"). An effect's point light gives the ground and the monsters new lighting pipelines, so on a cold cache they can
vanish for as long as the compile takes. The build ships a starter pipeline cache (`initial_pipeline_cache.db`, `pipeline-seed.md`)
that Aurora compiles in the background at every start, and a frame waits up to 500 ms for the pipelines its draws asked for
("Waiting for a frame's pipelines"), so on Direct3D 12 and Vulkan a player normally sees nothing missing. While compiling lasts over half
a second the game shows "Preparing shaders N / M" in the bottom right corner (`graphics.shader_message`).

What is left: on Direct3D 11 one compile takes about 170 ms, so a player who reaches a new effect within the first two minutes of the
very first Direct3D 11 start, and unpaced test runs, can still miss draws. A mission, menu or effect variant the starter cache does not
cover is compiled on first use. Each graphics API compiles its own shaders, so the first start on another API is cold again.

### Story 1 mission 15 (Y15): the scripted player cannot hold JAKHUD

Found by `story_run.py` (`playability.md`, "Story runs"); not compared with the console. The whole army starts in base 0 at (1024, 128);
at 08:30 the script turns Yami Bakura's unit from base 2 toward JAKHUD (base 1, (-416, 192)), and he takes the empty base at 08:59:44,
which ends the mission ("JAKHUD falls to the enemy"). The fastest team (speed class 0, 0.75 units a frame) needs about 1,720 frames from
base 0 to JAKHUD's edge; Bakura needs about 950 after 08:30, and the clock runs 2 game seconds a frame, so a team would have to leave
within about 70 frames of the briefing closing (08:02); opening the base menu, choosing the team and the destination, and the departure
itself take 150 to 400. Intercepting him on his way is farther still. The story run passes the mission with `--assist 14:1` (JAKHUD's
lose condition turned off by a script mod).

On the PC the clock adds 2 seconds per frame in the HUD pass, called once per frame; unit speeds are the five-entry table
{0.75, 0.6, 0.5, 0.4, 0.25} indexed by the first monster's speed class; Bakura's unit moves 0.5 a frame; the start positions are the
script's placements. Nothing points to a port bug.

**Test on Dolphin or a console (story 1 at mission 15):** start the mission from a save at its world map menu, close the briefing, and
at once send the fastest team from the castle you start in to JAKHUD (the base west of it). Note the clock when Bakura leaves his castle
and when JAKHUD falls (08:59:44 on PC), and whether your team arrives first. If the console holds JAKHUD this way, the PC is too slow
somewhere (clock or unit speed).

### Saves are 37 blocks; an older build cannot read them

With room for 9,809 new monsters ([monster-limit.md](monster-limit.md)) the save holds a roster record and a key for every id: 37 blocks
(303,168 bytes of Aurora's 2,043-block card), save version 3. An older save (version 1 or 2) is converted when the game starts, before
the card mounts; the original is kept in `Card A/_backup/` (never overwritten) and a notice says so once. A damaged older save is left as
it is. An older build shows the game's damaged-save message (0x651) for a version 3 save and changes nothing unless the player saves over
it; the next start of a newer build converts that file again. Not verified with a real version 1 file (synthetic ones in the self test
only).

### A start-up crash with a half-updated graphics driver

Seen once with Vulkan after an AMD driver update, before a restart: Direct3D 12 found no hardware device, Aurora fell back to Vulkan and
a null function pointer was called inside Aurora's own start-up (no port code runs there); after a restart both APIs work. A player
with a broken driver for one API can pick another: `--gpu-backend vulkan|d3d12|d3d11` or the Graphics tab's "Graphics API" (restart).
`crash-reports.md`, "Vulkan start-up crash"; `display.md`, "Graphics API".

## Quirks of the original game

### The debug menu's PREVIEW (and BATTLE) of arena 19 hangs

The console hangs too. The main thread spins in `battle_cam_cursor_step` (battle.c, called from `battle_cam_setup` in `battle_enter`):
arena 19's `ArenaDef` has every camera cursor mask zero (read from the disc's `main.dol`), so the cursor search never ends unless both
random step counts are 0 (1 entry in 30). In Dolphin with the debug menu boot patch the game stops at the scene hand-over with arena 19
and runs on with arena 18 (handbook 1.5.1, "Arena 19 hangs the game"). Not changed on PC (the game's own behaviour in a developer menu).
A mod can take arena 19 over (`[new_arena.19]`, [new-arenas.md](new-arenas.md)); with such a mod installed PREVIEW and BATTLE of arena
19 work. Mods could reach the same loop, or a crash, through an arena's cursor masks, a terrain cell id of 19 or more, a script's arena
byte or a debug duel's arena; the mod loader refuses each of those where it differs from the disc's value, and the toolkit checks them
before it writes a mod ([mods.md](mods.md), "Arena values the mod loader refuses").

### A click at the loop point of streamed music

A stream restarts its ADPCM decoder at each wrap of its ARAM ring with a history built from raw bytes rather than decoded samples, so
about 6 ms after each wrap carry a small click (the title jingle's first is 20.8 s after its start). The console and Dolphin make the
same samples (`audio.md`, "What the driver does that you will hear").
