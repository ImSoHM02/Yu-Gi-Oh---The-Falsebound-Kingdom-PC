#!/usr/bin/env python3
"""Reads the PC memory card file of the game (a GCI: 0x40-byte directory header + 3 blocks) and checks it.

    python port/tools/gci_check.py "<card-dir>/USA/Card A/A4-GYFE-Yu_Gi_Oh_FK.gci" [...]

Prints the GCI header (game, maker, file name, block count, comment and icon addresses), the two comment lines, the save header
(u16 checksum, u16 version at body offset 0x4200) and recomputes the checksum over the payload (body offset 0x4400, 0x1160 bytes:
GameData[0 .. 0x1160), include/game/save.h): XOR of every halfword of the payload with 0x4C6B (save_checksum). PC saves are PC-native
(user decision 2026-10-08): the header and the payload are little-endian halfwords. The bytes past the payload (0x14 in version 1, 0x18 in version
2) are the start of the player's ArmySlot[0], whose first two fields are host pointers on x64: version 1 files hold the pointers of the
process that saved, the port writes zeros since version 2 (port/docs/playability.md, "Saving and loading", "Memory card edge cases").
Exit status 1 when a file's checksum does not match.
"""
import struct
import sys

PAYLOAD_SIZE = 0x1160
CHECK_SEED = 0x4C6B
# version 2 (x64 PC): GAMEDATA_SAVE_SIZE = offsetof(GameData, player.slot): player at 0x260, roster of 0xFF records of 0x14, marshals
# 3 x 10 x 8, formations 10 x 4, the key table (0xFF - 0xBB) x 8, then ArmySlot[0] at the next multiple of 8 (it holds pointers)
V2_SAVE_SIZE = (0x260 + 0xFF * 0x14 + 3 * 10 * 8 + 10 * 4 + (0xFF - 0xBB) * 8 + 7) & ~7
V2_FILE_SIZE = (V2_SAVE_SIZE + 0x1F) & ~0x1F


def check(path):
    d = open(path, 'rb').read()
    print(path, len(d), 'bytes (0x%X)' % len(d))
    if len(d) < 0x40 + 0x4400 + PAYLOAD_SIZE:
        print(' too short for a save (a truncated file: the game reports a card error)')
        return False
    hdr = d[:0x40]
    print(' GCI header: game', hdr[0:4], 'maker', hdr[4:6], 'file name', hdr[8:0x28].split(b'\0')[0], 'blocks',
          struct.unpack('>H', hdr[0x38:0x3A])[0], 'comment addr 0x%X icon addr 0x%X'
          % (struct.unpack('>I', hdr[0x3C:0x40])[0], struct.unpack('>I', hdr[0x2C:0x30])[0]))
    body = d[0x40:]
    print(' comment 1:', body[0:0x20].split(b'\0')[0], ' comment 2:', body[0x20:0x40].split(b'\0')[0])
    checksum, version = struct.unpack('<HH', body[0x4200:0x4204])
    # version 2 (PC saves since mods stage 3, docs/new-monsters.md 7.5) has a longer payload (the roster grows to 0xFF records and a key
    # table follows): the checksum covers data_size bytes and the rest of the area is zero, so checking to the end of the area gives the
    # same XOR
    payload = body[0x4400:0x4400 + PAYLOAD_SIZE] if version < 2 else body[0x4400:]
    x = CHECK_SEED
    for i in range(0, len(payload), 2):
        x ^= struct.unpack('<H', payload[i:i + 2])[0]
    ok = x == checksum
    print(' save header: checksum 0x%04X version %d; recomputed over the payload 0x%04X -> %s' % (checksum, version, x, 'OK' if ok else 'MISMATCH'))
    if version < 2:
        print(' last 0x14 payload bytes (ArmySlot[0] start, host pointers on x64):', payload[0x114C:0x1160].hex())
    else:
        tail = payload[V2_SAVE_SIZE:V2_FILE_SIZE]
        print(' the 0x%X bytes past the payload (0x%X..0x%X, the start of ArmySlot[0]; the port writes zeros): %s' %
              (len(tail), V2_SAVE_SIZE, V2_FILE_SIZE, 'zero' if not any(tail) else tail.hex()))
    print(' nonzero bytes in the payload: %d of %d' % (sum(1 for b in payload if b), len(payload)))
    return ok


if __name__ == '__main__':
    if len(sys.argv) < 2:
        print(__doc__)
        sys.exit(2)
    results = [check(p) for p in sys.argv[1:]]
    sys.exit(0 if all(results) else 1)
