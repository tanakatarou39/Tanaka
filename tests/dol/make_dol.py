#!/usr/bin/env python3
"""Wrap a raw big-endian PowerPC binary into a GameCube .dol (one text section).

Usage: make_dol.py code.bin out.dol [--addr 0x80003100]
The entry point is the first instruction of the section.
"""
import argparse, struct

ap = argparse.ArgumentParser()
ap.add_argument("code"); ap.add_argument("out")
ap.add_argument("--addr", type=lambda s: int(s, 0), default=0x80003100)
a = ap.parse_args()
code = open(a.code, "rb").read()
code += b"\0" * (-len(code) % 32)
hdr = bytearray(0x100)
struct.pack_into(">I", hdr, 0x00, 0x100)        # text0 file offset
struct.pack_into(">I", hdr, 0x48, a.addr)       # text0 load address
struct.pack_into(">I", hdr, 0x90, len(code))    # text0 size
struct.pack_into(">I", hdr, 0xE0, a.addr)       # entry point
open(a.out, "wb").write(bytes(hdr) + code)
print(f"{a.out}: {len(code)} bytes of code at {a.addr:#x}")
