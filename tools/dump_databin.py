"""Dump entry names stored inside resource/data.bin (XOR+reverse packed)."""
import sys

KEY = b"LwAex3wck1"


def xor(data: bytes) -> bytes:
    return bytes(b ^ KEY[i % len(KEY)] for i, b in enumerate(data))


def decode(data: bytes) -> bytes:
    """decodeData(): reverse the byte order, then XOR with the key."""
    return xor(data[::-1])


def main(path: str) -> None:
    raw = open(path, "rb").read()
    pos = 0
    # header: 32-bit size, 32-bit name length (the packer is a Win32 build)
    while pos + 8 <= len(raw):
        size = int.from_bytes(raw[pos:pos + 4], "little")
        name_len = int.from_bytes(raw[pos + 4:pos + 8], "little")
        pos += 8
        if name_len == 0 or name_len > 512 or pos + name_len > len(raw):
            break
        name = decode(raw[pos:pos + name_len]).decode("utf-8", "replace")
        pos += name_len
        if pos + size > len(raw):
            print(f"[truncated] {name} size={size}")
            break
        pos += size
        print(f"{name:40s} {size:8d} bytes")


if __name__ == "__main__":
    main(sys.argv[1])
