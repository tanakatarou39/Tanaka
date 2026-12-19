#!/usr/bin/env python3
"""Write a synthetic FIFO log (.dff) that draws one Gouraud-shaded triangle with GX.

No game content: every register value is set here by hand. Dolphin's FIFO Player
replays it and presents each frame through its EFB -> XFB copy, so any video backend
can render it and the results can be compared image to image.

Usage: make_gx_triangle.py out.dff [--frames 3] [--draws 1] [--pipelines 1]
Picture: 640x480, dark grey background (0x1A1A1A), red vertex at the top,
green at bottom left, blue at bottom right (same layout as tests/triangle).

--draws N (N > 1) draws N small copies in a grid, each with its own position matrix
(an XF matrix load before every draw), which is how games draw objects: one draw call
per object. --pipelines K cycles K blend settings so the backend also switches pipelines.
That turns the file into a CPU-bound benchmark of the video backend.
"""
import argparse, struct

W, H = 640, 480
XFB_ADDR = 0x00200000
FIFO_START, FIFO_SIZE = 0x00400000, 0x00010000

def bp(reg, val):  return struct.pack(">BI", 0x61, ((reg & 0xFF) << 24) | (val & 0xFFFFFF))
def cp(reg, val):  return struct.pack(">BBI", 0x08, reg, val)
def xf(addr, words):
    out = struct.pack(">BI", 0x10, ((len(words) - 1) << 16) | addr)
    for w in words:
        out += struct.pack(">f", w) if isinstance(w, float) else struct.pack(">I", w)
    return out

def frame_fifo(draws=1, pipelines=1):
    f = b""
    # --- CP: vertex = position (3 x f32, direct) + color0 (RGBA8, direct), VAT 0
    f += cp(0x30, 0)                              # MATINDEX_A: position matrix 0
    f += cp(0x40, 0)
    f += cp(0x50, (1 << 9) | (1 << 13))           # VCD_LO: Position direct, Color0 direct
    f += cp(0x60, 0)                              # VCD_HI
    f += cp(0x70, 1 | (4 << 1) | (1 << 13) | (5 << 14) | (1 << 30))  # VAT_A
    f += cp(0x80, 0x80000000)                     # VAT_B (VCacheEnhance, as games set it)
    f += cp(0x90, 0)
    # --- XF
    f += xf(0x1008, [1])                          # VTXSPECS: 1 color, no normals/texcoords
    f += xf(0x1009, [1])                          # numchans = 1
    f += xf(0x103F, [0])                          # numtexgens = 0
    f += xf(0x100E, [1, 0, 1, 0])                 # chan0 color/alpha from vertex, no lighting
    f += xf(0x1018, [0, 0])                       # matrix index A/B
    f += xf(0x0000, [1.0, 0.0, 0.0, 0.0,          # position matrix 0 = identity (3x4)
                     0.0, 1.0, 0.0, 0.0,
                     0.0, 0.0, 1.0, 0.0])
    f += xf(0x1020, [1.0, 0.0, 1.0, 0.0, 1.0, 0.0, 1])  # orthographic identity
    f += xf(0x101A, [W / 2, -H / 2, 16777215.0, 342.0 + W / 2, 342.0 + H / 2, 16777215.0])
    # --- BP
    f += bp(0x00, (1 << 4))                       # GENMODE: 1 color chan, 1 TEV stage, no cull
    f += bp(0x20, (342 << 12) | 342)              # SCISSORTL (x<<12 | y)
    f += bp(0x21, ((342 + W - 1) << 12) | (342 + H - 1))
    f += bp(0x59, (171 << 10) | 171)              # SCISSOROFFSET (/2)
    f += bp(0x28, 7 | (0 << 7) | (7 << 12) | (7 << 19))  # TREF0: no texture, color0
    f += bp(0xC0, 0xA | (0xF << 4) | (0xF << 8) | (0xF << 12) | (1 << 19))  # out = RASC
    f += bp(0xC1, (5 << 4) | (7 << 7) | (7 << 10) | (7 << 13) | (1 << 19))  # out = RASA
    f += bp(0xF6, 0 | (1 << 2))                   # swap table 0: R G
    f += bp(0xF7, 2 | (3 << 2))                   #               B A
    f += bp(0xF3, (7 << 16) | (7 << 19))          # alpha test: always
    f += bp(0x40, 0)                              # Z off
    f += bp(0x41, (1 << 3) | (1 << 4))            # blend off, color+alpha update
    f += bp(0x43, 0)                              # PE control: RGB8_Z24
    f += bp(0x4F, (0xFF << 8) | 0x1A)             # clear A,R
    f += bp(0x50, (0x1A << 8) | 0x1A)             # clear G,B
    f += bp(0x51, 0xFFFFFF)                       # clear Z
    # --- draw: 0x90 = triangles, VAT 0
    tri = [(0.0, 0.8, 0xFF0000FF), (-0.8, -0.8, 0x00FF00FF), (0.8, -0.8, 0x0000FFFF)]
    if draws <= 1:
        f += struct.pack(">BH", 0x90, 3)
        for (x, y, rgba) in tri:
            f += struct.pack(">fffI", x, y, -0.5, rgba)
    else:
        cols = 1
        while cols * cols < draws:
            cols += 1
        s = 1.0 / cols
        for i in range(draws):
            cx = -1.0 + s * (2 * (i % cols) + 1)
            cy = 1.0 - s * (2 * (i // cols) + 1)
            f += xf(0x0000, [s, 0.0, 0.0, cx,
                             0.0, s, 0.0, cy,
                             0.0, 0.0, 1.0, 0.0])
            if pipelines > 1:
                k = i % pipelines
                # blend on/off and a few factor pairs -> distinct pipeline states
                mode = (1 << 3) | (1 << 4)
                if k:
                    mode |= 1 | ((k % 8) << 5) | (((k + 3) % 8) << 8)
                f += bp(0x41, mode)
            f += struct.pack(">BH", 0x90, 3)
            for (x, y, rgba) in tri:
                f += struct.pack(">fffI", x, y, -0.5, rgba)
    # --- EFB -> XFB copy (also clears the EFB for the next frame)
    f += bp(0x49, 0)                              # source top-left
    f += bp(0x4A, ((H - 1) << 10) | (W - 1))      # source size - 1
    f += bp(0x4B, XFB_ADDR >> 5)                  # destination
    f += bp(0x4D, (W * 2) >> 5)                   # stride in 32-byte units
    f += bp(0x4E, 0x100)                          # y scale 1.0
    f += bp(0x53, (21 << 12) | (22 << 18))        # vertical filter 0,0,21,22
    f += bp(0x54, 21)                             #                 21,0,0
    f += bp(0x52, 3 | (1 << 11) | (1 << 14))      # clamp, clear, copy to XFB, progressive
    # The frame must end with the EFB copy (FifoPlayer checks this), so no padding.
    return f

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out"); ap.add_argument("--frames", type=int, default=3)
    ap.add_argument("--draws", type=int, default=1)
    ap.add_argument("--pipelines", type=int, default=1)
    a = ap.parse_args()
    fifo = frame_fifo(a.draws, a.pipelines)
    n = a.frames
    hdr_size, finfo_size = 128, 64
    bp_mem, cp_mem, xf_mem, xf_regs = 256 * 4, 256 * 4, 4096 * 4, 88 * 4
    off = hdr_size + n * finfo_size
    bp_off = off; off += bp_mem
    cp_off = off; off += cp_mem
    xf_off = off; off += xf_mem
    xr_off = off; off += xf_regs
    tex_mem = 1024 * 1024                         # Dolphin reads the full TMEM block
    tex_off = off; off += tex_mem
    data_off = off
    hdr = struct.pack("<IIIQIQIQIQIQIIQIII8s24x",
                      0x0D01F1F0, 6, 1,
                      bp_off, 256, cp_off, 256, xf_off, 4096, xr_off, 88,
                      hdr_size, n, 0,         # frame list, count, flags (GameCube)
                      tex_off, tex_mem,       # texture memory (all zero)
                      0x01800000, 0x04000000, b"00000000")
    assert len(hdr) == 128
    frames = b""
    for i in range(n):
        frames += struct.pack("<QIIIQI32x", data_off + i * len(fifo), len(fifo),
                              FIFO_START, FIFO_START + FIFO_SIZE, 0, 0)
    body = hdr + frames + b"\0" * (bp_mem + cp_mem + xf_mem + xf_regs + tex_mem) + fifo * n
    open(a.out, "wb").write(body)
    print(f"{a.out}: {n} frames, {len(fifo)} bytes of FIFO data each")

main()
