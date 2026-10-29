#!/usr/bin/env python3
"""Writes a mod that adds a new mission to a story (port/docs/new-missions.md), built from a blank skeleton.

Nothing here comes from the disc: the mission script is assembled from the commands below (the format is handbook 3.3 of
docs/game-engine.md), its lines of text are written here, and the mission table entry names retail ids and numbers only
(a stage, marshals, monsters). The output is a mod folder for the PC build's mods/ folder:

    <out>/<name>/mod.ini
    <out>/<name>/data/mission.toml           the [mission.<story>.<n>] entry: script, key, title, its own hub icon, stage, the enemy army
    <out>/<name>/data/text.toml              the mission's own lines (message ids 0x4000 and up: the mod's own, renumbered per mod at load)
    <out>/<name>/missions/<y|s|j><NN>.lsc    the mission script (0x4130 bytes, big-endian as on the disc)

  make_mission_mod.py --out <mods dir>                         the demo: Yugi's story gets mission 23 (y23) after his last one
  make_mission_mod.py --out <mods dir> --skeleton              the bare skeleton: a base each, no dialogue (the "New mission" start)
  make_mission_mod.py --out <mods dir> --count 2               two new missions (the second one a copy of the first)
  make_mission_mod.py --out <mods dir> --story seto            the same for another story (yugi, seto, joey)
  make_mission_mod.py --out <mods dir> --name B --first 23 --text-prefix "B: "
                                                               a second mod with Yugi's mission 24, after the first mod's 23; its
                                                               lines also start at 0x4000 (each mod's own lines get their own range)

The demo, "The Western Fort" (stage 0, a retail map): the player's army starts in base 1, the enemy holds base 0 with one team and sends
a second one out; bases 2 and 3 are villages. Taking base 0 wins; the hero's team beaten, base 1 lost or the time limit loses. Taking
village 2 first plays a short line (a side event). The mission has a key (`<name>-<y|s|j><NN>`, what a save remembers it by) and a hub
location icon of its own (icon 20, shown by the hub part with opcode 37).
"""
import argparse
import os
import struct
import sys
from pathlib import Path

LSC_SIZE = 0x4130
CMD_BASE = 0x130
CMD_SLOTS = 0x400
STORY = {"yugi": 0, "seto": 1, "kaiba": 1, "joey": 2}
RETAIL = [22, 21, 10]
HERO = [55, 27, 1]                  # the heroes' marshal ids (Yugi, Kaiba, Joey): their team down loses every retail mission too
MSG = 0x4000                        # the first message id a mod may use for its own lines


class Script:
    """A mission script: header, eight node records, sixteen placements, the two entry points and up to 0x400 commands."""

    def __init__(self):
        self.day_sounds = 1
        self.number = 0
        self.start = (1, 9, 0)      # day, hour, minute
        self.end = (2, 21, 0)       # the time limit
        self.h08 = 3                # header byte 8 (not understood; 3 in most retail scripts)
        self.prices = [500, 500, 300, 400, 200, 200, 300]   # the seven facilities, gold (stored / 10)
        self.nodes = [dict(owner=0xFF, attitude=0xFF, kind=0xFF, value=0) for _ in range(8)]
        self.reward_gold = 0
        self.reward_cards = [0xFF, 0xFF, 0xFF]
        self.win_msg = [0xFFFF] * 3
        self.lose_msg = [0xFFFF] * 3
        self.place = [dict(mode=0, base=0, x=0, z=0) for _ in range(16)]
        self.cmds = []              # (label or None, bytes(16) or a function of the label table)
        self.labels = {}
        self.hub_entry = None
        self.map_entry = None

    # ---- commands ---------------------------------------------------------------------------------------------------
    def label(self, name):
        self.labels[name] = len(self.cmds)

    def raw(self, b):
        b = bytes(b) + bytes(16 - len(b))
        self.cmds.append(lambda L, b=b: b)

    def op(self, opcode, fields):
        """fields: (offset, size, value or label name); offsets are command bytes 2..15, values big-endian."""
        def build(L, opcode=opcode, fields=fields):
            b = bytearray(16)
            b[1] = opcode
            for off, size, v in fields:
                if isinstance(v, str):
                    v = 0 if v == "next" else 0xFFFF if v == "return" else CMD_BASE + 16 * L[v]
                b[off:off + size] = v.to_bytes(size, "big")
            return bytes(b)
        self.cmds.append(build)

    def marker(self, mode):
        self.raw([0x4C, 0x6B, mode >> 8, mode & 0xFF])

    def skip(self):
        self.raw([0xFF] * 5)

    def fade(self, fade_in, frames=30):              # 13: fade with black
        self.op(13, [(2, 1, 1 if fade_in else 0), (3, 1, frames)])

    def dialogue(self, msg, face=0xFF, window=0, kind=0):   # 22: msg 0xFFFF = none, window 3 = clear all
        self.op(22, [(2, 2, msg), (4, 1, window), (5, 1, kind), (6, 2, face)])

    def clear(self):
        self.dialogue(0xFFFF, 0xFF, 3)

    def camera_base(self, base, frames):              # 23
        self.op(23, [(8, 1, base), (9, 1, frames)])

    def wait(self, frames):                           # 25: 0 = until pictures are loaded
        self.op(25, [(2, 2, frames)])

    def briefing(self):                               # 26: the conditions window
        self.op(26, [(2, 2, 0)])

    def goto(self, target):                           # 27
        self.op(27, [(2, 2, target)])

    def set_flag(self, flag, value):                  # 28
        self.op(28, [(2, 1, flag), (3, 1, value)])

    def ret(self):                                    # 30
        self.op(30, [])

    def icon_show(self, icon):                        # 37 (the hub picture's location icons: 0..19 retail, 20..31 the mission's own)
        self.op(37, [(2, 1, icon)])

    def end_mission(self, won):                       # 39
        self.op(39, [(2, 1, 1 if won else 0)])

    def scene(self, on):                              # 40: on = close the play windows and start the dialogue host
        self.op(40, [(2, 1, 1 if on else 0)])

    def load_portrait(self, marshal):                 # 43, kind 0
        self.op(43, [(2, 2, marshal), (4, 1, 0)])

    def enemy_ai(self, unit, kind, state, target):    # 47
        self.op(47, [(2, 1, unit), (3, 1, kind), (4, 1, state), (5, 1, target)])

    def if_time_up(self, yes, no="next"):             # 49
        self.op(49, [(2, 2, yes), (4, 2, no)])

    def if_base_owner(self, base, side, yes, no="next"):   # 50: side 0 player, 1 enemy, 2 third party
        self.op(50, [(2, 1, base), (3, 1, side), (4, 2, yes), (6, 2, no)])

    def if_flag(self, flag, value, yes, no="next"):   # 52
        self.op(52, [(2, 1, flag), (3, 1, value), (4, 2, yes), (6, 2, no)])

    def if_marshal_down(self, marshal, yes, no="next"):    # 60, side 0: a player unit led by this marshal is beaten
        self.op(60, [(2, 1, 0), (3, 1, marshal), (4, 2, yes), (6, 2, no)])

    # ---- the file -----------------------------------------------------------------------------------------------------
    def build(self):
        if len(self.cmds) > CMD_SLOTS:
            raise SystemExit("too many commands: %d (0x400 at most)" % len(self.cmds))
        out = bytearray(LSC_SIZE)
        out[0] = self.day_sounds
        out[1] = self.number
        out[2:5] = bytes(self.start)
        out[5:8] = bytes(self.end)
        out[8] = self.h08
        out[9:0x10] = bytes(p // 10 for p in self.prices)
        for i, n in enumerate(self.nodes):
            o = 0x11 + i * 0x11
            rec = bytearray(0x11)
            rec[0] = n["owner"]
            rec[1] = n["attitude"]
            rec[2] = n["kind"]
            rec[3] = n.get("facility_a", 0xFF)
            rec[4] = n.get("facility_b", 0xFF)
            rec[5] = n["value"] // 10
            rec[6] = n.get("card", 0xFF)
            rec[7] = n.get("chance", 0)
            rec[8:11] = bytes(n.get("shop", [0xFF, 0xFF, 0xFF]))
            out[o:o + 0x11] = rec
        out[0x98] = self.reward_gold // 10          # node 7's last byte: the prize
        out[0x99:0x9C] = bytes(self.reward_cards)
        out[0x9C:0xA2] = struct.pack(">3H", *self.win_msg)
        out[0xA2:0xA8] = struct.pack(">3H", *self.lose_msg)
        for i, p in enumerate(self.place):
            o = 0xA8 + i * 8
            out[o:o + 8] = struct.pack(">BBBBhh", i // 8, i, p["mode"], p["base"], p["x"], p["z"])
        L = self.labels
        out[0x128:0x12A] = struct.pack(">H", CMD_BASE + 16 * L[self.hub_entry] if self.hub_entry else 0xFFF0)
        out[0x12A:0x12C] = struct.pack(">H", CMD_BASE + 16 * L[self.map_entry] if self.map_entry else 0)
        for i, c in enumerate(self.cmds):
            out[CMD_BASE + 16 * i:CMD_BASE + 16 * i + 16] = c(L)
        return bytes(out)


def skeleton(story, hero, player_base=1, enemy_base=0):
    """The blank start of a new mission: the player in `player_base`, the enemy in `enemy_base`, one win (take the enemy's base) and
    three losses (the hero's team beaten, the player's base lost, the time limit). Every section the interpreters expect is there:
    modes 0 and 1 empty, mode 2 the hub part (it must fade in: the hub starts black), mode 3 the map set-up ending in a goto to the
    mode 4 main loop, and the blocks it calls."""
    s = Script()
    s.nodes[player_base] = dict(owner=0, attitude=0, kind=1, value=500)
    s.nodes[enemy_base] = dict(owner=1, attitude=2, kind=1, value=700)
    for i in range(8):
        s.place[i] = dict(mode=0, base=player_base, x=0, z=0)
        s.place[8 + i] = dict(mode=0, base=enemy_base, x=0, z=0)
    s.marker(0); s.skip()
    s.marker(1); s.skip()
    s.marker(2)
    s.hub = []                                  # filled by the caller before finish()
    s.story, s.hero, s.player_base, s.enemy_base = story, hero, player_base, enemy_base
    return s


def finish(s, hub=(), setup=(), loop=(), blocks=(), win=(), lose=()):
    """The rest of the skeleton around the caller's pieces (each a function of the script)."""
    s.scene(True)
    s.load_portrait(s.hero)
    s.wait(0)
    s.fade(True)
    for f in hub:
        f(s)
    s.clear()
    s.scene(False)
    s.label("hub")
    s.skip()                                    # the hub waits here for START (and opens Team Make Up once)
    s.marker(3)
    for f in setup:
        f(s)
    s.goto("loop")
    s.label("loop")
    s.marker(4)
    s.if_marshal_down(s.hero, "lose")
    s.if_time_up("lose")
    s.if_base_owner(s.player_base, 1, "lose")
    s.if_base_owner(s.enemy_base, 0, "win")
    for f in loop:
        f(s)
    s.skip()
    mode = 5
    for name, body in blocks:
        s.label(name)
        s.marker(mode)
        mode += 1
        for f in body:
            f(s)
        s.ret()
    s.label("win")
    s.marker(mode)
    s.scene(True)
    for f in win:
        f(s)
    s.clear()
    s.fade(False)
    s.scene(False)
    s.end_mission(True)
    s.label("lose")
    s.marker(mode + 1)
    s.scene(True)
    for f in lose:
        f(s)
    s.clear()
    s.fade(False)
    s.scene(False)
    s.end_mission(False)
    s.hub_entry, s.map_entry = "hub", "loop"
    return s


def say(msg, face=None, window=0):
    return lambda s: s.dialogue(msg, s.hero if face is None else face, window)


def demo(story, number, bare=False):
    """The demo mission. Messages: MSG+0 the victory condition, +1 and +2 the defeat conditions, +3.. the lines."""
    hero = HERO[story]
    s = skeleton(story, hero)
    s.number = number
    s.nodes[2] = dict(owner=2, attitude=1, kind=0, value=400, shop=[0x11, 0x12, 0xFF])
    s.nodes[3] = dict(owner=2, attitude=1, kind=0, value=300)
    s.place[9] = dict(mode=0, base=0, x=0, z=0)
    s.win_msg = [MSG + 0, 0xFFFF, 0xFFFF]
    s.lose_msg = [MSG + 1, MSG + 2, 0xFFFF]
    s.reward_gold = 2000
    s.reward_cards = [0x1B, 0x11, 0xFF]
    ai = [lambda s: s.enemy_ai(0, 0, 1, 0),        # enemy 0 stays in its base
          lambda s: s.enemy_ai(1, 1, 0, 0)]        # enemy 1 attacks the nearest player base or unit
    if bare:
        return finish(s, setup=ai + [lambda s: s.fade(True), lambda s: s.scene(True), lambda s: s.briefing(), lambda s: s.scene(False)])
    hub = [lambda s: s.icon_show(1), lambda s: s.icon_show(OWN_ICON), say(MSG + 3), say(MSG + 4)]
    setup = ai + [lambda s: s.scene(True), lambda s: s.load_portrait(hero), lambda s: s.wait(0), lambda s: s.camera_base(0, 1),
                  lambda s: s.fade(True), say(MSG + 5), lambda s: s.camera_base(1, 30), say(MSG + 6), lambda s: s.clear(),
                  lambda s: s.briefing(), lambda s: s.scene(False)]
    loop = [lambda s: s.if_base_owner(2, 0, "village")]
    village = [lambda s: s.if_flag(0, 1, "return"), lambda s: s.set_flag(0, 1), lambda s: s.scene(True), say(MSG + 7),
               lambda s: s.clear(), lambda s: s.scene(False)]
    return finish(s, hub=hub, setup=setup, loop=loop, blocks=[("village", village)], win=[say(MSG + 8)], lose=[say(MSG + 9)])


TEXTS = [
    "Take the fort in the west.",
    "The hero's team is beaten.",
    "Our camp falls to the enemy.",
    "One fort in the west still holds out.\nWe finish this today.",
    "Get the teams ready. We march at dawn!",
    "There it is: the western fort.",
    "Hold the camp and strike the fort!",
    "The village is with us now. Onward!",
    "The fort is ours. The land is free!",
    "We have to fall back... for now.",
]


OWN_ICON = 20                       # the mission's own hub icon (icon.20.* in its entry): at (400, 300) with the picture of retail icon 5
OWN_ICON_AT = (400, 300, 12)


def toml_str(t):
    return '"' + t.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'


def write_mod(out: Path, name: str, story: int, count: int, bare: bool, first=None, prefix=""):
    root = out / name
    (root / "data").mkdir(parents=True, exist_ok=True)
    (root / "missions").mkdir(parents=True, exist_ok=True)
    (root / "mod.ini").write_text("name = %s\nauthor = port test\nversion = 1\ndescription = %d new mission(s) after the last one of "
                                  "story %d (port/docs/new-missions.md)\n" % (name, count, story), encoding="utf-8")
    lines = ["# New missions after the last retail one (port/docs/new-missions.md)."]
    first = RETAIL[story] if first is None else first
    for k in range(count):
        n = first + k
        fname = "%s%02d.lsc" % ("ysj"[story], n + 1)
        (root / "missions" / fname).write_bytes(demo(story, n + 1, bare).build())
        lines += ["", "[mission.%s.%d]" % (["yugi", "seto", "joey"][story], n),
                  'script = "missions/%s"' % fname,
                  'key = "%s-%s"' % (name, fname[:3]),
                  "title = %s" % toml_str(prefix + "The Western Fort" + (" %d" % (k + 1) if count > 1 else "")),
                  "icon.%d.x = %d" % (OWN_ICON, OWN_ICON_AT[0]), "icon.%d.y = %d" % (OWN_ICON, OWN_ICON_AT[1]),
                  "icon.%d.image = %d" % (OWN_ICON, OWN_ICON_AT[2]),
                  "stage = 0", "deploy_max = 8", "allowed = 0xFFFF", "required = 0x0001",
                  "enemy.0.marshal = 20", "enemy.0.marshal_level = 55",
                  "enemy.0.monster.0.id = 27", "enemy.0.monster.0.level = 55",
                  "enemy.0.monster.1.id = 133", "enemy.0.monster.1.level = 52",
                  "enemy.0.monster.2.id = 6", "enemy.0.monster.2.level = 52",
                  "enemy.1.marshal = 53", "enemy.1.marshal_level = 50",
                  "enemy.1.monster.0.id = 70", "enemy.1.monster.0.level = 50",
                  "enemy.1.monster.1.id = 71", "enemy.1.monster.1.level = 48"]
    (root / "data" / "mission.toml").write_text("\n".join(lines) + "\n", encoding="utf-8")
    text = ["# The mission's own lines: message ids 0x4000 and up are the mod's own (each mod's get their own range at load).", "[text]"]
    for i, t in enumerate(TEXTS):
        text.append("0x%04X = %s" % (MSG + i, toml_str(prefix + t)))
    (root / "data" / "text.toml").write_text("\n".join(text) + "\n", encoding="utf-8")
    print("wrote %s (%d mission(s))" % (root, count))
    return root


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", required=True, help="the mods folder to write the mod into")
    ap.add_argument("--name", default="NewMissionDemo")
    ap.add_argument("--story", default="yugi", choices=sorted(STORY))
    ap.add_argument("--count", type=int, default=1)
    ap.add_argument("--skeleton", action="store_true", help="the bare skeleton: no dialogue")
    ap.add_argument("--first", type=int, default=None, help="the first new mission's index (default: the story's retail count)")
    ap.add_argument("--text-prefix", default="", help="put this before every line and the title (to tell two mods apart)")
    a = ap.parse_args()
    if a.first is not None and a.first < RETAIL[STORY[a.story]]:
        raise SystemExit("--first: the story's retail missions are 0..%d; a new mission is %d or later" % (RETAIL[STORY[a.story]] - 1,
                                                                                                         RETAIL[STORY[a.story]]))
    write_mod(Path(a.out), a.name, STORY[a.story], max(1, a.count), a.skeleton, a.first, a.text_prefix)
    return 0


if __name__ == "__main__":
    sys.exit(main())
