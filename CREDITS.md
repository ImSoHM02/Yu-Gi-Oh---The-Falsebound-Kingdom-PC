# Credits

## The decompilation

The game code this port compiles comes from the decompilation in `decomp/` (its own repository). The work that decompilation adapts
(the Super Smash Bros. Melee decompilation's SDK, HSD, MSL, MetroTRK and runtime source; fdlibm 5.3) and the community research it
checked against (the Falsebound Kingdom research sheets by Tom and ZZNap1) are credited in `decomp/CREDITS.md`.

## Libraries

- [Aurora](https://github.com/encounter/aurora) by encounter: the GameCube SDK reimplementation the port runs on, with the libraries
  it brings (Dawn, SDL3, Dear ImGui, nod, abseil, zlib-ng, libpng and others).
- [ENet](https://github.com/lsalzman/enet) by Lee Salzman (the UDP connection of online versus),
  [Monocypher](https://monocypher.org) by Loup Vaillant and contributors (its key exchange and encryption), and
  [miniupnpc](https://miniupnp.tuxfamily.org/) by Thomas Bernard (the automatic port mapping on the host's router).
- The licence texts of everything a release links and ships are in `dist/THIRD_PARTY_NOTICES.txt` (written by `tools/gen_notices.py`
  from the build's fetched sources; `tools/package.py` checks that every shipped library has an entry).

## Tools

- Dolphin, the reference emulator for behaviour checks.
