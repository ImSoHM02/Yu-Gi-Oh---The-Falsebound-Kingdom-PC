#!/usr/bin/env python3
"""Generate PC-compilable copies of the few decomp units that use CodeWarrior
PowerPC inline assembly or MSL internals.

The decomp sources are never edited. Each rule below is an exact text anchor
plus the replacement; a rule whose anchor is missing is an error, so a change
in the decomp that moves the code is noticed instead of silently ignored.

The same rules, read as diffs, are the small `#ifdef TARGET_PC` guards that a
decomp-side fix would need (see docs/spike-report.md).

Usage: gen_pc_sources.py <out_dir>
Writes <out_dir>/src/game/math.c, <out_dir>/src/game/battle.c, <out_dir>/src/game/map.c,
<out_dir>/src/game/card_data.c, <out_dir>/src/game/hub.c, <out_dir>/src/game/model.c, <out_dir>/src/game/sound_if.c,
<out_dir>/src/sysdolphin/baselib/debug.c and
<out_dir>/include/sound/driver_state.h.
"""
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from port_paths import DECOMP_ROOT, PORT_ROOT  # noqa: E402
REPO = DECOMP_ROOT


class Rule:
    """An anchor and its replacement. `count` is the number of places the anchor must be found (all of them are replaced)."""

    def __init__(self, pattern, repl, flags=re.S, count=1):
        self.pattern = re.compile(pattern, flags)
        self.repl = repl
        self.count = count


# ---------------------------------------------------------------------------
# src/game/math.c: math_prim_to_view transforms a vertex stream with paired-single
# asm blocks. The first block preloads the view matrix into f4..f9, the second
# does one vertex: out = view * (x, y, z, 1) with ps_madd/ps_sum0.
# ---------------------------------------------------------------------------
MATH_RULES = [
    Rule(
        r"    asm \{\n        psq_l f4, 0\(view\), 0, 0\n.*?psq_l f9, 40\(view\), 0, 0\n    \}\n",
        "    /* TARGET_PC: view matrix is read directly below (was psq_l f4..f9). */\n",
    ),
    Rule(
        r"            asm \{\n                psq_l f10, 0\(src\), 0, 0\n.*?psq_st f13, 8\(out\), 1, 0\n            \}\n",
        """            {
                /* TARGET_PC replacement of the paired-single block: out = view * (x, y, z, 1). */
                f32 vx = src->x;
                f32 vy = src->y;
                f32 vz = src->z;
                src += 1;
                out[0] = view[0][0] * vx + view[0][1] * vy + view[0][2] * vz + view[0][3];
                out[1] = view[1][0] * vx + view[1][1] * vy + view[1][2] * vz + view[1][3];
                out[2] = view[2][0] * vx + view[2][1] * vy + view[2][2] * vz + view[2][3];
            }
""",
    ),
    # `extern inline float sqrtf` only exists to reproduce two .rodata doubles
    # (see the comment above it); on the host the C library's sqrtf is used.
    Rule(r"extern inline float sqrtf\(float x\)", "static inline float port_unused_sqrtf(float x)"),
    # `double __frsqrte(double x);` is a CodeWarrior intrinsic declared by hand
    # here; src/compat.c provides a real function instead.
]

# ---------------------------------------------------------------------------
# src/sysdolphin/baselib/debug.c: HSD_DebugSaveContext is hand-written PPC asm
# (saves SPRs into a debug OSContext); HSD_LogInit hooks the MSL FILE struct of
# stdout (write_proc), which does not exist in a host C library. Both are
# debugging aids: no-ops on PC.
# ---------------------------------------------------------------------------
DEBUG_RULES = [
    Rule(r"static __io_proc logFunc;\n", "/* TARGET_PC: MSL stdout hook removed */\n"),
    Rule(
        r"asm void HSD_DebugSaveContext\(void\)\n\{.*?\n    // clang-format on\n\}\n",
        "void HSD_DebugSaveContext(void)\n{\n    /* TARGET_PC: PPC SPR save has no host equivalent */\n}\n",
    ),
    Rule(
        r"static int report_func\(__file_handle arg0, unsigned char\* arg1, size_t\* arg2,\n\s+__idle_proc arg3\)\n\{.*?\n\}\n",
        "",
    ),
    Rule(
        r"void HSD_LogInit\(void\)\n\{.*?\n\}\n",
        "void HSD_LogInit(void)\n{\n    /* TARGET_PC: stdout->write_proc redirection removed */\n}\n",
    ),
]

# ---------------------------------------------------------------------------
# include/sound/driver_state.h: the sound driver's state object is laid out for 32-bit pointers and the
# driver's matched code addresses it two ways, by member name and by raw stride/offset (the SND_VIEW and
# SND_HI_VIEW stride views, and `(char*)g_sd + i * 0x40` in sd_voice_alloc). On x64 a pointer member makes the two
# disagree: `AXVPB* vpb` grows SndVoice from 0x40 to 0x48 bytes, so the stride-0x40 loops and the
# `g_sd->voice[i]` loops would see different records. Two changes keep the object GameCube-exact where the
# raw views reach it:
#   * SndVoice::vpb becomes a 32-bit handle (include/port_snd_vpb.h; the AX voice pool of
#     src/snd_ax.cpp is what it indexes), so SndVoice stays 0x40 bytes and the voice table keeps its
#     0x30640 offset and 0x40 stride;
#   * the stride views' padding comes from offsetof(SndState, member) instead of the GameCube constants.
#     Members behind the DVDFileInfo / ARQRequest / AXFX_REVERBSTD members (which hold pointers and so
#     grow on the host) move; offsetof gives the host value, and on the GameCube the two are equal.
# src/snd_host.cpp checks the resulting sizes and offsets at compile time.
# ---------------------------------------------------------------------------
SOUND_STATE_ROWS = [
    # (view type, GameCube pad size, host expression)
    ("SndVoiceView", "0x30640", "offsetof(SndState, voice)"),
    ("SndStreamView", "0x31680", "offsetof(SndState, stream)"),
    ("SndReqView", "0x32064", "offsetof(SndState, req)"),
    ("SndEventView", "0x32184", "offsetof(SndState, event)"),
    ("SndVoiceHiView", "0x640", "offsetof(SndState, voice) - 0x30000"),
    ("SndBankView", "0x540", "offsetof(SndState, group_bank)"),
    ("SndSeqView", "0x32A08", "offsetof(SndState, seq_slot)"),
    ("SndSeqHiView", "0x2A08", "offsetof(SndState, seq_slot) - 0x30000"),
    ("SndStreamHiView", "0x1680", "offsetof(SndState, stream) - 0x30000"),
    ("SndGroupHiView", "0x1C08", "offsetof(SndState, group) - 0x30000"),
    ("SndGreqHiView", "0x244C", "offsetof(SndState, greq) - 0x30000"),
]

SOUND_STATE_RULES = [
    Rule(
        r"#include <dolphin/types.h>\n",
        lambda m: m.group(0) + "#include <port_snd_vpb.h> /* TARGET_PC: SndVpbRef */\n",
    ),
    Rule(
        r"/\* 0x00 \*/ AXVPB\* vpb;",
        lambda m: "/* 0x00 */ SndVpbRef vpb; /* TARGET_PC: 32-bit handle, was AXVPB* */",
    ),
]
for _name, _gc, _host in SOUND_STATE_ROWS:
    SOUND_STATE_RULES.append(
        Rule(
            r"(typedef struct %s \{ u8 pad\[)%s(\];)" % (_name, re.escape(_gc)),
            lambda m, _host=_host: m.group(1) + _host + m.group(2),
        )
    )

# ---------------------------------------------------------------------------
# src/game/battle.c: the cheats' battle switches (src/port_cheats.c, docs/cheats.md). Every place where the battle code
# lowers a monster's hit points asks port_battle_hp_hook what to store. The hook returns its last argument unless a cheat is on:
#   * five hits (battle_fx_attack_basic, battle_fx_counter, battle_fx_special_attack_weaken, battle_fx_special_attack, battle_fx_damage): `ts->stats.hp = EFFECT_MAX0(x);` (or `ts->hp`
#     where `ts` is the target's MonsterStats*) with the
#     BattleMonster `tm` of the target in scope; kind 0;
#   * the damage over time of a status (battle_status_tick): `as->stats.hp = EFFECT_MAX0(base);` (or `as->hp`), the BattleMonster is `m`;
#     kind 1;
#   * the hit points a skill takes from the user's other monsters (battle_fx_buff, sub effect 5): kind 2.
# The hook sees the old and the new value, so the defeat logic that follows each store (`if (ts->stats.hp == 0)`) runs on whatever
# the hook decided. Heals (stores that raise the points) and the forced defeat of a side (battle_exp_catch_up) are not hooked. A rule counts
# its places, so a change in battle.c that moves one is noticed.
# ---------------------------------------------------------------------------
EFFECT_RULES = [
    Rule(
        r"(#include <sysdolphin/baselib/random\.h>\n)",
        lambda m: m.group(1)
        + "\n/* TARGET_PC (tools/gen_pc_sources.py): the cheats' battle switches, src/port_cheats.c. */\n"
        + "int port_battle_hp_hook(const BattleMonster* target, int kind, int old_hp, int new_hp);\n"
        + "int port_battle_energy_hook(const BattleMonster* m, int old_energy, int new_energy);\n"
        + "int port_battle_exp_hook(int side, int marshal, int amount);\n",
    ),
    Rule(
        r"ts->(stats\.)?hp = (EFFECT_MAX0\(\w+\));",
        r"ts->\g<1>hp = port_battle_hp_hook(tm, 0, ts->\g<1>hp, \g<2>);",
        count=5,
    ),
    Rule(
        r"as->(stats\.)?hp = (EFFECT_MAX0\(base\));",
        r"as->\g<1>hp = port_battle_hp_hook(m, 1, as->\g<1>hp, \g<2>);",
    ),
    Rule(
        r"o->(stats\.)?hp = (val & \(\(-val & ~val\) >> 31\));",
        r"o->\g<1>hp = port_battle_hp_hook(&sd->monster[x], 2, o->\g<1>hp, \g<2>);",
    ),
    # Cheats v2, infinite energy: every store of a BattleMonster's energy (the acting monster's cost of an attack, a special attack, a
    # skill or a flee, its linked allies' cost, and what a hit, a special attack or a skill takes from or gives to a target) asks
    # port_battle_energy_hook, which keeps the player's side at the old value when the store would lower it. 26 places: 20 of the
    # acting monster `bm` (19 costs and the flee's `= 0`), 2 of its linked allies, 4 of a target `tm`.
    Rule(
        r"bm->energy = (EFFECT_MAX0\(val\)|0);",
        r"bm->energy = port_battle_energy_hook(bm, bm->energy, \g<1>);",
        count=20,
    ),
    Rule(
        r"bs->monster\[ally\]\.energy = (EFFECT_MAX0\(val\));",
        r"bs->monster[ally].energy = port_battle_energy_hook(&bs->monster[ally], bs->monster[ally].energy, \g<1>);",
        count=2,
    ),
    Rule(
        r"tm->energy = (EFFECT_MAX0\(\w+\)|val & \(\(-val & ~val\) >> 31\));",
        r"tm->energy = port_battle_energy_hook(tm, tm->energy, \g<1>);",
        count=4,
    ),
    # Cheats v2, experience multiplier: the two places where the battle adds earned experience to the copies that the result windows
    # level up from (battle_add_exp: a monster's, battle_add_marshal_exp: the marshal's) scale the amount first (port_battle_exp_hook).
    Rule(
        r"sum = sl->stats\.exp \+ bonus;",
        r"sum = sl->stats.exp + port_battle_exp_hook(side, 0, bonus);",
    ),
    Rule(
        r"sum = as->marshal\.exp \+ add;",
        r"sum = as->marshal.exp + port_battle_exp_hook(side, 1, add);",
    ),
    # New arenas of mods (src/port_arenas.c, docs/new-arenas.md): every place that tests the arena number (battle_enter's
    # trait terrain switch, battle_build_arena's God-summon tint, battle_cam_setup's God-summon camera, the arena-2 sound cues) sees the
    # retail arena a new arena behaves like (`like`); a retail arena is its own.
    Rule(
        r"(#include <sysdolphin/baselib/random\.h>\n)",
        lambda m: m.group(1) + "/* TARGET_PC (tools/gen_pc_sources.py): new arenas of mods, src/port_arenas.c. */\nint port_arena_like(int id);\n",
    ),
    Rule(r"switch \(arena\) \{", "switch (port_arena_like(arena)) {"),
    Rule(r"switch \(b->arena\) \{", "switch (port_arena_like(b->arena)) {"),
    Rule(r"\barena_id == (ARENA_\w+)", r"port_arena_like(arena_id) == \g<1>", count=4),
    Rule(r"b->arena (==|!=) (ARENA_\w+)",r"port_arena_like(b->arena) \g<1> \g<2>", count=5),
    # An arena with no ArenaDef (arena_def_get NULL: the wall id 0x63 from a map, any id past the table, an undefined new arena) never
    # reaches battle_build_arena: battle_enter takes arena 0 instead, with a log line (src/port_engage.c, lane WALLFIGHT).
    Rule(
        r"(#include <sysdolphin/baselib/random\.h>\n)",
        lambda m: m.group(1) + "/* TARGET_PC (tools/gen_pc_sources.py): an arena no battle can use, src/port_engage.c. */\nint port_battle_arena_guard(int arena);\n",
    ),
    Rule(r"\n    b->arena = arena;\n", "\n    arena = port_battle_arena_guard(arena);\n    b->arena = arena;\n"),
]

# ---------------------------------------------------------------------------
# src/game/map.c (the map scene): the cheats' map switches (src/port_cheats_world.c, docs/cheats.md).
#   * the clock tick map_clock_tick asks port_map_clock_frozen() before it advances the clock and the time limit;
#   * the movement step map_units_move multiplies the speed of a unit's class by port_map_move_scale(side) where it sets the unit's
#     velocity (x and z), so a faster team still takes the game's own steps, collision and terrain tests included.
# ---------------------------------------------------------------------------
MAP_RULES = [
    Rule(
        r"(#include <game/event\.h>\n)",
        lambda m: m.group(1)
        + "\n/* TARGET_PC (tools/gen_pc_sources.py): the cheats' map switches, src/port_cheats_world.c. */\n"
        + "int port_map_clock_frozen(void);\n"
        + "float port_map_move_scale(int side);\n",
    ),
    Rule(
        r"if \(TestBit\(g->flags, MAPBIT_ACTIVE\) == 0\) \{\n        g->second \+= MAP_CLOCK_SECONDS_PER_UPDATE;",
        "if (TestBit(g->flags, MAPBIT_ACTIVE) == 0 && !port_map_clock_frozen()) {\n        g->second += MAP_CLOCK_SECONDS_PER_UPDATE;",
    ),
    Rule(
        r"speed\[g_map_units\[s\]\[i\]\.speed_class\];",
        "speed[g_map_units[s][i].speed_class] * port_map_move_scale(s);",
        count=2,
    ),
    # New missions of mods (src/port_missions.c, docs/new-missions.md): the map scene reloads the mission script after a
    # battle by the name "y%02d.lsc" of mission + 1; a new mission's script lives at its own path.
    Rule(
        r"(#include <game/event\.h>\n)",
        lambda m: m.group(1)
        + "/* TARGET_PC (tools/gen_pc_sources.py): new missions of mods, src/port_missions.c. */\n"
        + "void port_mission_script_name(int story, int mission, char* name, size_t size);\n",
    ),
    Rule(
        r"(                sprintf\(buf, \"j%02d\.lsc\", g->mission \+ 1\);\n            \}\n)",
        lambda m: m.group(1) + "            port_mission_script_name(g->story, g->mission, buf, sizeof(buf));\n",
    ),
    # New stages of mods (src/port_stages.c, docs/new-maps.md): a base's name is message 0x856 + 8 * stage + node and its
    # description 0x90E + 8 * stage + node (seven places), which only covers the retail stages 0-22; port_stage_base_msg keeps that formula
    # for them and gives stages 23-28 messages of their own.
    Rule(
        r"(#include <game/event\.h>\n)",
        lambda m: m.group(1)
        + "/* TARGET_PC (tools/gen_pc_sources.py): base names of new stages, src/port_stages.c. */\n"
        + "int port_stage_base_msg(int stage, int node, int desc);\n",
    ),
    Rule(
        r"g->stage \* 8 \+ (0x856|0x90E) \+ (g->[A-Za-z_0-9\[\]\.]+)",
        lambda m: "port_stage_base_msg(g->stage, %s, %d)" % (m.group(2), 1 if m.group(1) == "0x90E" else 0),
        count=7,
    ),
    # New arenas of mods (src/port_arenas.c, docs/new-arenas.md): a terrain cell's id is the arena of a battle fought on it, and
    # the map tests it in three places: the spark emitter under a unit (map_fx_update: 5, 2 and 3, 1), the rings held at height 0 over
    # water (id 2: unit_rings_draw, pointer_ring_draw, map_draw_range_ring) and the trait terrain of the status windows
    # (map_status_update, map_draw_unit_info hand the raw id to game_set_terrain). A new arena's cell behaves there like its `like`.
    Rule(
        r"(#include <game/event\.h>\n)",
        lambda m: m.group(1) + "/* TARGET_PC (tools/gen_pc_sources.py): new arenas of mods, src/port_arenas.c. */\nint port_arena_like(int id);\n",
    ),
    Rule(r"u->terrain == (\d)", r"port_arena_like(u->terrain) == \g<1>", count=4),
    Rule(r"map_terrain_at\(&(\w+)\) == 2", r"port_arena_like(map_terrain_at(&\g<1>)) == 2", count=3),
    Rule(r"game_set_terrain\((g_map_units\[[^\]]+\]\[[^\]]+\]\.terrain)\)", r"game_set_terrain(port_arena_like(\g<1>))", count=2),
    # Walls and the battle's arena (src/port_engage.c, lane WALLFIGHT): two moving units that touch fight at the midpoint between
    # them (map_unit_check_contact); when that point is on a cell no battle can use (the wall 0x63 across a corridor corner or a thick
    # wall), the battle takes the nearest usable cell on the line between the units. The camera focus (battle_pos) stays the midpoint.
    Rule(
        r"(#include <game/event\.h>\n)",
        lambda m: m.group(1) + "/* TARGET_PC (tools/gen_pc_sources.py): the arena of a battle point on a wall, src/port_engage.c. */\nint port_engage_arena(int arena, const float* a, const float* b);\n",
    ),
    Rule(
        r"(vec_midpoint\(\(Vec\*\) &g_map_units\[MAP_SIDE_PLAYER\]\[unit\]\.x, \(Vec\*\) &g_map_units\[MAP_SIDE_ENEMY\]\[i\]\.x, \(Vec\*\) g->battle_pos\);\n\s*)"
        r"g->battle_arena = map_terrain_at\(\(Vec\*\) g->battle_pos\);",
        r"\g<1>g->battle_arena = port_engage_arena(map_terrain_at((Vec*) g->battle_pos), &g_map_units[MAP_SIDE_PLAYER][unit].x, &g_map_units[MAP_SIDE_ENEMY][i].x);",
    ),
    # Enemy routes of mods (src/port_enemy_routes.c, docs/enemy-routes.md): a fresh map_enter chooses the routes of the mission's
    # enemy units, every map frame notes the enemy unit of an engagement, and map_enemy_ai asks the route layer first: at the top of its
    # loop (beaten, back, new orders from the script), in its on-map branch (a unit on a route walks to its next point instead of being
    # retargeted) and when it sends a unit out of a base (toward the route's point). Without a route every hook leaves the game as it is.
    Rule(
        r"(#include <game/event\.h>\n)",
        lambda m: m.group(1)
        + "/* TARGET_PC (tools/gen_pc_sources.py): enemy routes of mods, src/port_enemy_routes.c. */\n"
        + "void port_routes_mission_start(void);\nvoid port_routes_frame(void);\nvoid port_routes_watch(int unit);\n"
        + "int port_routes_steer(int unit);\nint port_routes_leave(int side, int unit, int tkind, int tidx);\n"
        + "int port_routes_pass_base(int slot, int base);\n",
    ),
    # enter_node: a routed enemy team walks through a base of its own side that is its current "base:<n>" point (not the route's end)
    # instead of being taken in.
    Rule(
        r"(        if \(vec_circles_touch\(\(Vec\*\) &unit->x, \(Vec\*\) &g_map_units\[MAP_SIDE_BASES\]\[k\]\.x, unit->radius, g_map_units\[MAP_SIDE_BASES\]\[k\]\.radius\) != 0)\) \{\n"
        r"(            unit->flags &= ~\(1 << MAPUNIT_TARGET\);\n            unit->flags \|= 1 << MAPUNIT_AT_BASE;\n)",
        lambda m: m.group(1) + " && !port_routes_pass_base(model_slot, k)) {\n" + m.group(2),
    ),
    Rule(
        r"(    if \(resume == 0\) \{\n        g->flags = 0;\n)",
        lambda m: m.group(1) + "        port_routes_mission_start();\n",
    ),
    Rule(
        r"(\n)(        map_input\(\);\n        if \(g->mode != MAPMODE_INTRO && g->mode != MAPMODE_END && g->mode != MAPMODE_ENGAGE && g->mode != MAPMODE_DEBUG\) \{\n            map_enemy_ai\(\);)",
        lambda m: m.group(1) + "        port_routes_frame();\n" + m.group(2),
    ),
    Rule(
        r"(        u = &g_map_units\[MAP_SIDE_ENEMY\]\[i\];\n)(        if \(!TestBit\(u->flags, MAPUNIT_DEFEATED\)\) \{\n            if \(TestBit\(u->flags, MAPUNIT_ACTIVE\)\) \{\n                if \()(TestBit\(u->flags, MAPUNIT_TARGET\)\) \{)",
        lambda m: m.group(1) + "        port_routes_watch(i);\n" + m.group(2) + "!port_routes_steer(i) && " + m.group(3),
    ),
    Rule(r"map_unit_leave_base\(1, i, ", "port_routes_leave(1, i, ", count=6),
]

# ---------------------------------------------------------------------------
# src/game/sound_if.c: snd_play_in_group hands its int sound to the driver's sd_play_a, whose C prototype (sound/driver.h) takes an
# int while sd_group.cpp defines it with a u8 (the console caller passes the int untruncated; the callee keeps the low byte). The
# battle and event cues pass 0x9000 | index. Under the Windows x64 ABI the callee narrows the argument itself, as on the console;
# under the System V ABI clang's callee assumes the caller already did, so on Linux sd_play_a saw slot 0x9000 + index and no cue
# sound played (LINUXRUN, 2026-10-31). The call passes the low byte, which is what the callee keeps on the console.
# ---------------------------------------------------------------------------
SOUND_IF_RULES = [
    Rule(
        r"sd_play_a\(group, sound\);",
        "sd_play_a(group, sound & 0xFF); /* TARGET_PC: the u8 the callee keeps (gen_pc_sources.py) */",
    ),
]

# ---------------------------------------------------------------------------
# src/game/hub.c (the story hub between missions): new missions of mods (src/port_missions.c, docs/new-missions.md). The hub
# treats mission 22 / 21 / 10 (one past the last MissionDef of Yugi's, Seto's and Joey's story) as the story's ending, in two places, loads
# the script "y%02d.lsc" of mission + 1 and shows the title message 0x658 / 0x66F / 0x685 + mission. Here the ending is the mission index
# equal to the story's count (the same for the retail counts), a new mission's script and title come from port_missions.c, and the ending
# keeps its retail script at its new index.
# ---------------------------------------------------------------------------
HUB_RULES = [
    Rule(
        r"(#include <game/hub\.h>\n)",
        lambda m: m.group(1)
        + "\n/* TARGET_PC (tools/gen_pc_sources.py): new missions of mods, src/port_missions.c. */\n"
        + "int port_mission_is_ending(int story, int mission);\n"
        + "void port_mission_script_name(int story, int mission, char* name, size_t size);\n"
        + "int port_mission_title_msg(int story, int mission, int retail_msg);\n",
    ),
    Rule(
        r"if \(\(h->story == 0 && h->mission == 0x16\) \|\| \(h->story == 1 && h->mission == 0x15\)\n        \|\| \(h->story == 2 && h->mission == 0xA\)\) \{",
        "if (port_mission_is_ending(h->story, h->mission)) {",
    ),
    Rule(
        r"if \(\(story == 0 && mission == 0x16\) \|\| \(story == 1 && mission == 0x15\) \|\| \(story == 2 && mission == 0xA\)\) \{",
        "if (port_mission_is_ending(story, mission)) {",
    ),
    Rule(
        r"(    \} else if \(h->story == 2\) \{\n        sprintf\(name, \"j%02d\.lsc\", h->mission \+ 1\);\n    \}\n)",
        lambda m: m.group(1) + "    port_mission_script_name(h->story, h->mission, name, sizeof(name));\n",
    ),
    Rule(
        r"text_get_message\(0x28, buf, h->mission \+ (0x658|0x66F|0x685)\)",
        lambda m: "text_get_message(0x28, buf, port_mission_title_msg(%d, h->mission, h->mission + %s))"
        % ({"0x658": 0, "0x66F": 1, "0x685": 2}[m.group(1)], m.group(1)),
        count=3,
    ),
    # A new mission's own location icons (icon.<20..31>.* of its entry): the draw loop tests bits 0-19 of icon_mask against the fixed
    # table; here it also tests bits 20-31 and draws the current mission's own icon for each one it has (port_mission_hub_icon). Retail
    # missions have none, so the loop draws what it drew before.
    Rule(
        r"(#include <game/hub\.h>\n)",
        lambda m: m.group(1) + "int port_mission_hub_icon(int story, int mission, int icon, int* x, int* y, int* image);\n",
    ),
    Rule(
        r"    ic = g_hub_icons;\n    i = 0;\n    for \(; i < HUB_ICON_COUNT; i\+\+, ic\+\+\) \{\n        if \(TestBit\(hh->icon_mask, i\)\) \{\n",
        "    i = 0;\n"
        "    for (; i < 32; i++) {\n"
        "        HubIcon own;\n"
        "        int ox, oy, oimg;\n"
        "\n"
        "        if (i < HUB_ICON_COUNT) {\n"
        "            ic = &g_hub_icons[i];\n"
        "        } else if (port_mission_hub_icon(hh->story, hh->mission, i, &ox, &oy, &oimg)) {\n"
        "            own.x = (u16)ox;\n"
        "            own.y = (u16)oy;\n"
        "            own.image = (u8)oimg;\n"
        "            own.pad = 0;\n"
        "            ic = &own;\n"
        "        } else {\n"
        "            continue;\n"
        "        }\n"
        "        if (TestBit(hh->icon_mask, i)) {\n",
    ),
]

# ---------------------------------------------------------------------------
# src/game/card_data.c: the code of the unit without its mission tables. card_data_missions.inc holds the missions, the debug
# duels, the start units and the mission counts (game content); the PC build reads them from the disc's main.dol at start
# (src/port_dol_data.c) into the tables src/port_data_tables.c defines under the same names, so the executable carries
# none of them (docs/dol-data.md, release blocker R1).
# ---------------------------------------------------------------------------
CARD_DATA_RULES = [
    Rule(
        r'#include "game/card_data_missions\.inc"\n',
        "/* TARGET_PC (tools/gen_pc_sources.py): the mission tables are read from the disc's main.dol at start and defined by\n"
        " * src/port_data_tables.c (docs/dol-data.md). */\n"
        "extern const MissionDef* mission_defs[3];\n"
        "extern u8 mission_counts[3];\n"
        "extern BattleSetup debug_duels[2][10];\n"
        "extern UnitSetup start_units[3][10];\n",
    ),
    # New arenas of mods (src/port_arenas.c, docs/new-arenas.md): arena_def_get returns NULL past 19 in the original; a new
    # arena 20..49 that a mod defines is found in the port's table.
    Rule(
        r"(const ArenaDef\* arena_def_get\(int id\)\n\{\n)",
        lambda m: m.group(1)
        + "    if (id >= 20) { /* TARGET_PC (tools/gen_pc_sources.py): the new arenas of mods, src/port_arenas.c */\n"
        + "        extern const void* port_new_arena_def(int id);\n"
        + "\n"
        + "        return (const ArenaDef*) port_new_arena_def(id);\n"
        + "    }\n",
    ),
]

# ---------------------------------------------------------------------------
# src/game/model.c (compiled inside src/model_host.c): model_scene_load_done cuts a scene archive with the offset table of its
# index, g_arena_scene_offsets[20] for arenas; a new arena 20..49 of a mod (src/port_arenas.c, docs/new-arenas.md) has its
# table in the port.
# ---------------------------------------------------------------------------
MODEL_RULES = [
    Rule(
        r"(extern u32\* g_stage_scene_offsets\[30\];[^\n]*\n)",
        lambda m: m.group(1) + "u32* port_arena_scene_offsets(int index); /* TARGET_PC (tools/gen_pc_sources.py): src/port_arenas.c */\n",
    ),
    Rule(r"offsets = g_arena_scene_offsets\[index\];", "offsets = port_arena_scene_offsets(index);"),
    # Props (docs/props.md): the scene archive is read into a host buffer of its own (port_scene_buffer, src/port_props.c,
    # PORT_SCENE_BUFFER_SIZE bytes) instead of the 0x1D0000 bytes at arena + 0xB68000 that the card menu's PICTURE.MRG and the
    # cut-scenes' models also use; nothing else addresses the scenery by its place in the arena.
    Rule(
        r"(extern u32\* g_stage_scene_offsets\[30\];[^\n]*\n)",
        lambda m: m.group(1)
        + "u8* port_scene_buffer(void); /* TARGET_PC (tools/gen_pc_sources.py): src/port_props.c */\n"
        + "int port_model_scene_is_props(const void* scene_data); /* TARGET_PC: src/model_host.c */\n",
    ),
    Rule(r"game_arena_base \+ 0xB70000 - 0x8000, -1, 0, model_scene_load_done", "port_scene_buffer(), -1, 0, model_scene_load_done", count=2),
    # A prop group's combined model has one model set per prop (so each copy's references resolve within the copy); model_attach_anim
    # steps from one model set's joint tree to the next with `child`, which only holds for the first (every retail archive has one
    # model set). For a props archive the trees are siblings under the root, as model_build_joints adds them: step with `next`.
    Rule(
        r"            cur = cur != NULL \? cur->child : NULL;\n        \}\n        if \(found\) \{",
        "            cur = cur != NULL ? (port_model_scene_is_props(scene_data) ? cur->next : cur->child) : NULL; /* TARGET_PC: props */\n"
        "        }\n        if (found) {",
    ),
]


UNITS = {
    "src/game/math.c": MATH_RULES,
    "src/game/battle.c": EFFECT_RULES,
    "src/game/map.c": MAP_RULES,
    "src/game/card_data.c": CARD_DATA_RULES,
    "src/game/hub.c": HUB_RULES,
    "src/game/model.c": MODEL_RULES,
    "src/game/sound_if.c": SOUND_IF_RULES,
    "src/sysdolphin/baselib/debug.c": DEBUG_RULES,
    "include/sound/driver_state.h": SOUND_STATE_RULES,
}


# ---------------------------------------------------------------------------
# Shift-JIS string literals. The decomp's sources are UTF-8 and the console build hands them to the compiler as Shift-JIS
# (sjiswrap), which is what the game's text code reads (map.c's full-width HUD labels: TEAM, COMMENT, ITEM, ABILITY, the
# gold suffix and others). The PC compiler keeps the UTF-8 bytes, so those labels drew nothing. Every non-ASCII character
# inside a string or character literal of a generated unit becomes its Shift-JIS bytes as hex escapes (the console build's
# bytes); comments are left alone. An escape followed by a hex digit is closed with `" "` so the digit stays a character.
# (CONSOLE34, 2026-10-30; map.c has all 20 such literals of the PC-compiled game code.)
# ---------------------------------------------------------------------------
_LEX = re.compile(r"""/\*.*?\*/|//[^\n]*|"(?:[^"\\\n]|\\.)*"|'(?:[^'\\\n]|\\.)*'""", re.S)
_HEX = set("0123456789abcdefABCDEF")


def _sjis_literal(lit: str) -> str:
    out = []
    after_escape = False
    for ch in lit:
        if ord(ch) > 127:
            out.append("".join("\\x%02X" % b for b in ch.encode("cp932")))
            after_escape = True
            continue
        if after_escape and ch in _HEX:
            if lit[0] != '"':
                raise SystemExit(f"character literal {lit!r}: a hex digit after a Shift-JIS character")
            out.append('" "')
        after_escape = False
        out.append(ch)
    return "".join(out)


def sjis_literals(text: str) -> str:
    def one(m):
        tok = m.group(0)
        if tok[0] == "/" or tok.isascii():
            return tok
        return _sjis_literal(tok)
    return _LEX.sub(one, text)


def generate(out_dir: Path) -> list:
    written = []
    for rel, rules in UNITS.items():
        text = (REPO / rel).read_text(encoding="utf-8")
        for i, rule in enumerate(rules):
            new, n = rule.pattern.subn(rule.repl, text, count=0 if rule.count != 1 else 1)
            if n != rule.count:
                raise SystemExit(f"{rel}: rule {i} ({rule.pattern.pattern[:50]!r}) found {n} anchor(s), expected {rule.count}")
            text = new
        text = sjis_literals(text)
        dst = out_dir / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        # Keep file/line context for diagnostics.
        dst.write_text(f'#line 1 "{rel}"\n' + text, encoding="utf-8")
        written.append(dst)
    return written


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    for p in generate(Path(sys.argv[1])):
        print(p)
