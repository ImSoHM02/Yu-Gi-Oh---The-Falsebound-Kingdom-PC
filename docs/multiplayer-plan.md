# Online 1v1 versus: plan (not started)

Idea from 2026-10-23, parked by the user. Nothing here is built yet. The local versus study (2026-11-02), which prepares this plan: [versus-mode.md](versus-mode.md).

## The mode

Two players, one hosting and one connecting, each bring three monsters to one battle. The original game has no
multiplayer: every battle is the player against the computer, and almost all input reads controller port 0 only.

## Why it fits the game

- A battle (scene 3, `battle.c`, `BattleState`) is already three monsters per side taking turns from a queue
  (`battle_queue_build`, `order[6]` = `side * 3 + monster`).
- Challenge mode and the debug duels (`BattleSetup[2][10]` at `0x8015AE80`, entry kind 0x11) already start a battle
  straight from two chosen teams, without a map. A versus match starts the same way, with the guest's team in the
  enemy army slot of `GameData`.
- The enemy side's decisions come from the computer player (`battle_ai_choose`, battle phases 0x10-0x12): command (attack,
  special, skill card, guard, flee, wait), target and card. In versus that decision comes from the guest instead, and
  the guest's PC opens the normal command menu for its monster.

## Sync model

Send decisions, one per monster turn, not per-tick pad input. Both PCs run the same battle from the same start state
and wait for the other player's decision when that side acts. Turn-based play tolerates latency; no rollback needed.

Risks and how to handle them:

- **Shared RNG:** game logic and effect visuals draw from the same `rand()`. Anything that changes how many ticks or
  effect calls run (effects mode `stub`, cheats, mods, skipped animations) shifts the stream. The host sends its RNG
  state with every turn, and both sides exchange a hash of the battle state (desync check, like the save CRC check).
  Both players must run the same build and settings, with no cheats or mods.
- **Guest view:** the HUD and camera assume side 0 is "you". First version: the guest plays side 1 as is. Later:
  mirror the presentation so each player sees their own side on the left (the simulation stays side 0 = host).
- **Connection:** direct host IP:port (port forwarding on the host's router, or both on a VPN such as Tailscale). A
  relay server would avoid both but is something the user would run.
- **Lobby:** host/join screen, team pick (three monsters, maybe skill cards), arena agreement, disconnect handling. In
  the settings menu (ImGui) first.

## Rules to decide (user)

Which monsters are allowed (whole roster or the player's save), levels, skill cards, how the arena is chosen.

## Order of work

1. Study (read-only): the decision point in the battle, how teams enter `GameData`, and a determinism test (two runs
   fed the same decisions, battle-state hash compared every tick).
2. Local versus: controller 2 plays side 1 on one PC (proves the decision hook and the side-1 command menu).
3. Online: host/join, decision exchange, RNG state sync, desync hash, disconnects.
4. Lobby and team select.

Rough size: four to six port lanes, depending on the lobby's polish and the mirrored guest view.
