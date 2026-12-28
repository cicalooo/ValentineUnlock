#!/usr/bin/env python3
"""Generated C sources: gen.py panel OUT | blob NAME BIN NM_OUTPUT OUT | elf ELF OUT"""
import math
import re
import struct
import sys
import zlib


def c_array(data):
    return ",".join(str(b) for b in data)


CYAN, SLATE = (74, 218, 245), (140, 156, 180)
MARGIN = 12  # room for the shadow around a card


def picture(w, h, layers):
    """A PNG of `layers`, each a function of the pixel's centre -> (rgb, alpha)."""
    rows = bytearray()
    for y in range(h):
        rows.append(0)
        for x in range(w):
            c, a = [0.0, 0.0, 0.0], 0.0
            for layer in layers:
                rgb, la = layer(x + 0.5, y + 0.5)
                if la > 0:
                    c = [k / 255 * la + v * (1 - la) for k, v in zip(rgb, c)]
                    a = la + a * (1 - la)
            rows += bytes(round(v / a * 255) if a else 0 for v in c) + bytes((round(a * 255),))

    def chunk(kind, body):
        return (struct.pack(">I", len(body)) + kind + body
                + struct.pack(">I", zlib.crc32(kind + body)))

    return (b"\x89PNG\r\n\x1a\n"
            + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(bytes(rows), 9)) + chunk(b"IEND", b""))


def clip(v):
    return min(max(v, 0.0), 1.0)


def rounded(x0, y0, w, h, r):
    """Signed distance to a rounded rectangle."""
    def d(px, py):
        qx = abs(px - x0 - w / 2) - w / 2 + r
        qy = abs(py - y0 - h / 2) - h / 2 + r
        return math.hypot(max(qx, 0), max(qy, 0)) + min(max(qx, qy), 0) - r
    return d


def card(w, h, lines):
    """FloridaPerf's glass card, with hairlines at (y, alpha)."""
    d = rounded(MARGIN, MARGIN, w, h, 16)

    def shadow(x, y):
        v = d(x, y)
        return (0, 0, 0), 0.34 * math.exp(-v / 3.5) * clip(1 - v / MARGIN) if v > 0 else 0

    def hairline(at, alpha):
        def layer(x, y):
            inside = MARGIN + 22 <= x <= MARGIN + w - 22
            return SLATE, alpha * clip(0.9 - abs(y - MARGIN - at)) if inside else 0
        return layer

    return picture(w + 2 * MARGIN, h + 2 * MARGIN, [
        shadow,
        lambda x, y: ((14, 18, 26), 0.80 * clip(0.5 - d(x, y))),
        lambda x, y: ((96, 112, 136), 0.45 * clip(1 - abs(d(x, y) + 0.75) / 0.85)),
        *(hairline(*line) for line in lines)])


def panel(out):
    """The menu's card, its selected row and the stats card, in 4K pixels."""
    rows = int(re.search(r"VU_MENU_ROWS (\d+)", open("src/menu_wire.h").read())[1])
    menu_h = 54 + 50 * rows + 130
    row, mark = rounded(0, 0, 688, 46, 8), rounded(2, 10, 4, 26, 2)
    pictures = {
        "Menu": (704, menu_h, card(704, menu_h, [(43, 0.28), (54 + 50 * rows + 10, 0.28)])),
        "Row": (688, 46, picture(688, 46, [
            lambda x, y: ((255, 255, 255), 0.10 * clip(0.5 - row(x, y))),
            lambda x, y: (CYAN, clip(0.5 - mark(x, y)))])),
        "Bar": (12, 56, picture(12, 56, [lambda x, y: ((86, 236, 98), 1)])),
        "Stats": (588, 228, card(588, 228, [(43, 0.28), (210, 0.22)])),
    }
    with open(out, "w") as f:
        f.write(f"static const float kMargin = {MARGIN}.0f;\n")
        for name, (w, h, png) in pictures.items():
            f.write(f"static const float k{name}W = {w}.0f, k{name}H = {h}.0f;\n"
                    f"static const unsigned char k{name}Png[] = {{{c_array(png)}}};\n")


def blob(name, binary, nm, out):
    """Code for the game: its bytes, and where each exported function starts."""
    data = open(binary, "rb").read()
    syms = {l.split()[2]: int(l.split()[0], 16) for l in open(nm) if len(l.split()) == 3}
    assert syms["ctl"] == 0 and len(data) <= (0x3000 if name == "script" else 0x400)
    with open(out, "w") as f:
        f.write(f"static const unsigned char {name.upper()}_BLOB[] = {{{c_array(data)}}};\n")
        for sym, at in syms.items():
            if sym.startswith(name + "_"):
                f.write(f"#define {sym.upper()} {at}u\n")


def elf(path, out):
    data = open(path, "rb").read()
    with open(out, "w") as f:
        f.write('#include "shellui_blob.hpp"\n'
                f"alignas(16) const std::uint8_t commonfps_shellui_elf[] = {{{c_array(data)}}};\n"
                "const std::size_t commonfps_shellui_elf_size = sizeof(commonfps_shellui_elf);\n")


{"panel": panel, "blob": blob, "elf": elf}[sys.argv[1]](*sys.argv[2:])
