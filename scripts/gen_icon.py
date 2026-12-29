#!/usr/bin/env python3
"""Generate a classic Windows 2000-compatible multi-size DIB .ico (32x32 + 16x16)."""

from __future__ import annotations

import os
import struct

# Classic Win2K 8bpp palette indices (B, G, R, A=0)
PALETTE = [
    (0, 0, 0),        # 0: transparent placeholder (AND mask=1)
    (212, 208, 200),  # 1: Win2K 3DFACE (#D4D0C8) -> BGR
    (255, 255, 255),  # 2: pure white highlight
    (128, 128, 128),  # 3: gray shadow
    (64, 64, 64),     # 4: dark dkshadow
    (106, 36, 10),    # 5: Win2K navy titlebar (#0A246A) -> BGR
    (184, 120, 48),   # 6: Win2K titlebar gradient light (#3078B8) -> BGR
    (40, 24, 0),      # 7: deep terminal background (#001828) -> BGR
    (255, 229, 0),    # 8: bright cyan (#00E5FF) -> BGR
    (80, 224, 0),     # 9: phosphor green (#00E050) -> BGR
    (240, 240, 240),  # 10: crisp off-white glyph
    (20, 20, 20),     # 11: near-black outline
]

# Pad palette to 256 entries
while len(PALETTE) < 256:
    PALETTE.append((0, 0, 0))


def make_grid(w: int, h: int) -> list[list[int]]:
    return [[0 for _ in range(w)] for _ in range(h)]


def draw_rect(g: list[list[int]], x0: int, y0: int, x1: int, y1: int, c: int) -> None:
    for y in range(y0, y1 + 1):
        for x in range(x0, x1 + 1):
            g[y][x] = c


def draw_pixel(g: list[list[int]], x: int, y: int, c: int) -> None:
    if 0 <= y < len(g) and 0 <= x < len(g[0]):
        g[y][x] = c


def build_icon_32() -> list[list[int]]:
    g = make_grid(32, 32)
    # Outer dark border with rounded 1px transparent corners
    draw_rect(g, 2, 3, 29, 28, 1)
    # Top/left crisp bevel
    for x in range(2, 29):
        g[2][x] = 11
        g[3][x] = 2
    for y in range(3, 28):
        g[y][1] = 11
        g[y][2] = 2
    # Bottom/right 3D shadow bevel
    for x in range(2, 30):
        g[28][x] = 3
        g[29][x] = 4
    for y in range(3, 29):
        g[y][29] = 3
        g[y][30] = 4
    # Classic navy titlebar with subtle gradient toward right
    for y in range(4, 9):
        for x in range(3, 29):
            g[y][x] = 5 if x < 20 else 6
    # Tiny window caption buttons on titlebar
    draw_rect(g, 25, 5, 27, 7, 1)
    g[5][27] = 2
    g[7][25] = 4
    draw_rect(g, 21, 5, 23, 7, 1)
    g[7][22] = 11

    # Sunken dark terminal interior
    draw_rect(g, 3, 10, 28, 27, 7)
    for x in range(3, 29):
        g[10][x] = 4
        g[27][x] = 2
    for y in range(10, 28):
        g[y][3] = 4
        g[y][28] = 2

    # Subtle 1px cyan top accent inside titlebar text area
    for x in range(5, 11):
        g[6][x] = 2

    # Crisp pixel-art "N" (cyan) at x=6..12, y=13..20
    for y in range(13, 21):
        draw_pixel(g, 6, y, 8)
        draw_pixel(g, 7, y, 8)
        draw_pixel(g, 11, y, 8)
        draw_pixel(g, 12, y, 8)
    draw_pixel(g, 8, 14, 8)
    draw_pixel(g, 8, 15, 8)
    draw_pixel(g, 9, 16, 8)
    draw_pixel(g, 9, 17, 8)
    draw_pixel(g, 10, 18, 8)
    draw_pixel(g, 10, 19, 8)

    # Crisp pixel-art "T" (white) at x=15..21, y=13..20
    for x in range(15, 22):
        draw_pixel(g, x, 13, 10)
        draw_pixel(g, x, 14, 10)
    for y in range(15, 21):
        draw_pixel(g, 18, y, 10)
        draw_pixel(g, 19, y, 10)

    # Phosphor green ">_" prompt at y=22..25
    draw_pixel(g, 6, 22, 9)
    draw_pixel(g, 7, 23, 9)
    draw_pixel(g, 6, 24, 9)
    draw_pixel(g, 8, 23, 9)
    for x in range(10, 16):
        draw_pixel(g, x, 24, 9)
        draw_pixel(g, x, 25, 9)

    # Little subtle green status LED in bottom-right of terminal
    draw_pixel(g, 25, 24, 9)
    draw_pixel(g, 26, 24, 9)
    return g


def build_icon_16() -> list[list[int]]:
    g = make_grid(16, 16)
    draw_rect(g, 1, 1, 14, 14, 1)
    # 1px outline (rounded corners transparent)
    for x in range(1, 15):
        g[0][x] = 11
        g[15][x] = 4
    for y in range(1, 15):
        g[y][0] = 11
        g[y][15] = 4
    # Navy titlebar
    draw_rect(g, 2, 2, 13, 4, 5)
    for x in range(10, 14):
        g[2][x] = 6
        g[3][x] = 6
        g[4][x] = 6
    g[3][12] = 1
    # Terminal body
    draw_rect(g, 2, 5, 13, 13, 7)
    # Mini cyan "N"
    for y in range(7, 12):
        g[y][3] = 8
        g[y][6] = 8
    g[8][4] = 8
    g[9][5] = 8
    # Mini white "T"
    for x in range(8, 13):
        g[7][x] = 10
    for y in range(8, 12):
        g[y][10] = 10
    # Mini green prompt cursor
    g[12][3] = 9
    g[12][4] = 9
    g[12][5] = 9
    return g


def encode_dib_8bpp(g: list[list[int]]) -> bytes:
    h = len(g)
    w = len(g[0])
    # BITMAPINFOHEADER (40 bytes) — biHeight = 2*h for XOR + AND masks
    hdr = struct.pack(
        "<IIIHHIIIIII",
        40,      # biSize
        w,       # biWidth
        h * 2,   # biHeight
        1,       # biPlanes
        8,       # biBitCount
        0,       # biCompression (BI_RGB)
        0,       # biSizeImage (0 ok for BI_RGB)
        0, 0,    # X/Y pels per meter
        256,     # biClrUsed
        0,       # biClrImportant
    )
    pal = b"".join(struct.pack("BBBB", b, gr, r, 0) for (b, gr, r) in PALETTE)

    # Bottom-up XOR pixel indices (width aligned to 4 bytes)
    xor_stride = (w + 3) & ~3
    xor_rows = bytearray()
    for y in range(h - 1, -1, -1):
        row = bytearray(g[y])
        row.extend(b"\x00" * (xor_stride - w))
        xor_rows.extend(row)

    # Bottom-up 1bpp AND mask (1 = transparent, 0 = opaque), stride aligned to 4 bytes
    and_stride = ((w + 31) // 32) * 4
    and_rows = bytearray()
    for y in range(h - 1, -1, -1):
        row = bytearray(and_stride)
        for x in range(w):
            if g[y][x] == 0:
                row[x // 8] |= 1 << (7 - (x % 8))
        and_rows.extend(row)

    return hdr + pal + bytes(xor_rows) + bytes(and_rows)


def write_ico(path: str, grids: list[list[int]]) -> None:
    dibs = [encode_dib_8bpp(gr) for gr in grids]
    header = struct.pack("<HHH", 0, 1, len(dibs))  # reserved=0, type=1 (ICON), count
    offset = 6 + 16 * len(dibs)
    entries = bytearray()
    for gr, dib in zip(grids, dibs):
        h = len(gr)
        w = len(gr[0])
        entries.extend(
            struct.pack(
                "<BBBBHHII",
                w if w < 256 else 0,
                h if h < 256 else 0,
                0,   # bColorCount (0 for >=8bpp)
                0,   # bReserved
                1,   # wPlanes
                8,   # wBitCount
                len(dib),
                offset,
            )
        )
        offset += len(dib)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(header)
        f.write(entries)
        for dib in dibs:
            f.write(dib)


def build_cat_providers() -> list[list[int]]:
    g = make_grid(16, 16)
    # Classic Win2K server rack / cloud node
    draw_rect(g, 2, 2, 13, 6, 1)
    draw_rect(g, 2, 9, 13, 13, 1)
    for x in range(2, 14):
        g[2][x] = 2; g[6][x] = 4
        g[9][x] = 2; g[13][x] = 4
    draw_rect(g, 3, 3, 12, 5, 5)
    draw_rect(g, 3, 10, 12, 12, 5)
    draw_pixel(g, 4, 4, 9); draw_pixel(g, 6, 4, 8)
    draw_pixel(g, 4, 11, 9); draw_pixel(g, 6, 11, 8)
    draw_pixel(g, 7, 7, 4); draw_pixel(g, 8, 7, 4)
    draw_pixel(g, 7, 8, 4); draw_pixel(g, 8, 8, 4)
    return g


def build_cat_model(accent: int) -> list[list[int]]:
    g = make_grid(16, 16)
    # Tiny chip / spark icon
    for x in (5, 7, 9, 11):
        draw_pixel(g, x, 2, 3); draw_pixel(g, x, 13, 3)
    for y in (5, 7, 9, 11):
        draw_pixel(g, 2, y, 3); draw_pixel(g, 13, y, 3)
    draw_rect(g, 3, 3, 12, 12, 11)
    draw_rect(g, 4, 4, 11, 11, 7)
    draw_rect(g, 6, 6, 9, 9, accent)
    draw_pixel(g, 6, 6, 2)
    return g


def build_cat_tools() -> list[list[int]]:
    g = make_grid(16, 16)
    # Crisp classic wrench/tool box
    draw_rect(g, 2, 5, 13, 13, 1)
    for x in range(2, 14):
        g[5][x] = 2; g[13][x] = 4
    for y in range(5, 14):
        g[y][2] = 2; g[y][13] = 4
    draw_rect(g, 5, 2, 10, 4, 11)
    draw_rect(g, 6, 3, 9, 4, 1)
    draw_rect(g, 3, 8, 12, 8, 3)
    draw_rect(g, 7, 7, 8, 9, 8)
    return g


def build_cat_mcp() -> list[list[int]]:
    g = make_grid(16, 16)
    # Globe / remote network link
    draw_rect(g, 4, 2, 11, 13, 6)
    draw_rect(g, 2, 4, 13, 11, 6)
    for x in range(4, 12):
        g[2][x] = 5; g[13][x] = 5
    for y in range(4, 12):
        g[y][2] = 5; g[y][13] = 5
    for x in range(3, 13):
        g[7][x] = 8
    for y in range(3, 13):
        g[y][7] = 8
    draw_pixel(g, 5, 4, 2); draw_pixel(g, 6, 4, 2)
    draw_pixel(g, 10, 10, 9); draw_pixel(g, 11, 10, 9)
    return g


def build_cat_skills() -> list[list[int]]:
    g = make_grid(16, 16)
    # Crisp Win2K document / playbook page
    draw_rect(g, 3, 1, 12, 14, 2)
    for x in range(3, 13):
        g[1][x] = 11; g[14][x] = 4
    for y in range(1, 15):
        g[y][3] = 11; g[y][12] = 4
    draw_rect(g, 10, 1, 12, 3, 1)
    draw_rect(g, 5, 4, 9, 4, 5)
    draw_rect(g, 5, 6, 10, 6, 3)
    draw_rect(g, 5, 8, 10, 8, 3)
    draw_rect(g, 5, 10, 8, 10, 9)
    draw_rect(g, 5, 12, 9, 12, 3)
    return g


def build_cat_item() -> list[list[int]]:
    g = make_grid(16, 16)
    draw_rect(g, 4, 4, 11, 11, 11)
    draw_rect(g, 5, 5, 10, 10, 1)
    draw_rect(g, 6, 6, 9, 9, 6)
    draw_pixel(g, 6, 6, 2)
    return g


def main() -> None:
    assets_dir = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "assets")
    out_path = os.path.join(assets_dir, "ntcode.ico")
    write_ico(out_path, [build_icon_32(), build_icon_16()])
    print(f"Wrote {out_path} ({os.path.getsize(out_path)} bytes)")

    extras = [
        ("ico_providers.ico", build_cat_providers()),
        ("ico_model.ico", build_cat_model(6)),       # neutral blue
        ("ico_model_agent.ico", build_cat_model(9)), # phosphor green (active Agent)
        ("ico_model_sub.ico", build_cat_model(8)),   # bright cyan (Sub-agent)
        ("ico_tools.ico", build_cat_tools()),
        ("ico_mcp.ico", build_cat_mcp()),
        ("ico_skills.ico", build_cat_skills()),
        ("ico_item.ico", build_cat_item()),
    ]
    for fname, grid in extras:
        p = os.path.join(assets_dir, fname)
        write_ico(p, [grid])
        print(f"Wrote {p} ({os.path.getsize(p)} bytes)")


if __name__ == "__main__":
    main()
