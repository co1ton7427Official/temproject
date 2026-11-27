"""Cross-check the hardcoded CPhysical flag offsets in GodMode.cpp.

GodMode writes the proof bits with raw byte arithmetic instead of the SDK's
bitfield members, because bitfield layout depends on the compiler matching the
game exactly. That only works if the hardcoded offsets are right, so verify them
against the SDK header:
  * the flag word starts right after m_nLastCollisionTime (0x3C + 4 = 0x40)
  * the flags in declaration order produce the expected byte/bit for each proof
  * the movement-critical flags sit in a DIFFERENT byte than the proof flags
"""
import os
import re
import sys

SDK = r"F:\samp project\_deps\plugin-sdk\plugin_sa\game_sa\CPhysical.h"
GODMODE = r"F:\samp project\src\Cheats\Player\GodMode.cpp"

FLAG_WORD_START = 0x40

# Proof flags GodMode manages, plus the movement flags that must stay untouched.
PROOF = ["bBulletProof", "bFireProof", "bExplosionProof"]
MOVEMENT = ["bCollidable", "bDisableMoveForce", "bDisableTurnForce"]
FORBIDDEN = ["bCollisionProof", "bMeleeProof"]


def parse_bitfields(path):
    """Return the ordered list of 'bool name : 1;' declarations."""
    text = open(path, encoding="utf-8", errors="replace").read()
    return re.findall(r"bool\s+(\w+)\s*:\s*1\s*;", text)


def main():
    flags = parse_bitfields(SDK)
    if not flags:
        print("[FAIL] no bitfields parsed from CPhysical.h")
        return 1

    print(f"parsed {len(flags)} bitfield flags from CPhysical.h\n")

    pos = {}
    for i, name in enumerate(flags):
        byte_off = FLAG_WORD_START + i // 8
        bit = i % 8
        pos[name] = (byte_off, bit, 1 << bit)

    failures = 0

    print("proof flags (managed by GodMode):")
    for name in PROOF:
        if name not in pos:
            print(f"  [FAIL] {name} not found in SDK")
            failures += 1
            continue
        byte_off, bit, mask = pos[name]
        print(f"  {name:20s} byte=0x{byte_off:02X} bit={bit} mask=0x{mask:02X}")

    print("\nmovement flags (must NOT be touched):")
    for name in MOVEMENT:
        if name not in pos:
            print(f"  [FAIL] {name} not found in SDK")
            failures += 1
            continue
        byte_off, bit, mask = pos[name]
        print(f"  {name:20s} byte=0x{byte_off:02X} bit={bit} mask=0x{mask:02X}")

    # All proof flags must live in one byte, separate from movement flags.
    proof_bytes = {pos[n][0] for n in PROOF if n in pos}
    move_bytes = {pos[n][0] for n in MOVEMENT if n in pos}

    print()
    if len(proof_bytes) != 1:
        print(f"[FAIL] proof flags span multiple bytes: {[hex(b) for b in proof_bytes]}")
        failures += 1
    else:
        pb = proof_bytes.pop()
        print(f"[ OK ] all proof flags in byte 0x{pb:02X}")

        expected = FLAG_WORD_START + 2
        if pb != expected:
            print(f"[WARN] expected proof byte 0x{expected:02X}, SDK says 0x{pb:02X}")
            print("       update kProofByte in GodMode.cpp")
            failures += 1

        if proof_bytes & move_bytes:
            print("[FAIL] proof and movement flags share a byte")
            failures += 1
        else:
            print(f"[ OK ] movement flags live elsewhere ({[hex(b) for b in sorted(move_bytes)]})")

    # Forbidden flags must not be written by GodMode.
    src = open(GODMODE, encoding="utf-8", errors="replace").read()
    body = re.sub(r"//.*", "", src)  # strip comments before scanning
    for name in FORBIDDEN:
        if re.search(rf"\b{name}\b", body):
            print(f"[FAIL] GodMode.cpp still references {name}")
            failures += 1
        else:
            print(f"[ OK ] GodMode.cpp does not touch {name}")

    # The masks in GodMode must match the computed ones.
    for name in PROOF:
        byte_off, bit, mask = pos[name]
        if f"0x{mask:02X}" not in src:
            print(f"[WARN] mask 0x{mask:02X} for {name} not literal in GodMode.cpp")
            failures += 1
        else:
            print(f"[ OK ] GodMode.cpp uses mask 0x{mask:02X} for {name}")

    print("\nresult:", "all checks passed" if failures == 0 else f"{failures} problem(s)")
    return 0 if failures == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
