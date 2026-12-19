#!/usr/bin/env python3
"""Builds src/vga_font.hex (256 characters x 16 lines) for vga_board.v.

  0x00-0x7F : the ASCII glyphs already in src/vga_font.hex (font8x8_basic by
              Daniel Hepper, public domain, each row doubled), kept as they are
  0xA1-0xDF : half-width katakana (JIS X 0201) from the Shinonome 8x16 font
              shnm8x16r (public domain), taken from a BDF file
  the rest  : blank

Each line is one byte, bit 0 = the leftmost pixel (BDF has bit 7 leftmost).

The BDF comes from Debian / Ubuntu's xfonts-shinonome package:
    apt-get install xfonts-shinonome pcf2bdf
    zcat /usr/share/fonts/X11/misc/shnm8x16r.pcf.gz > shnm8x16r.pcf
    pcf2bdf -o shnm8x16r.bdf shnm8x16r.pcf
    python tools/gen_vga_font.py shnm8x16r.bdf
"""
import sys

FONT_HEX = "src/vga_font.hex"
LINES = 16
KANA_FIRST, KANA_LAST = 0xA1, 0xDF


def read_bdf(path):
    """{encoding: [16 row bytes, bit 7 leftmost]} for an 8x16 BDF font."""
    glyphs = {}
    ascent = None
    enc = None
    bbx = None
    rows = None
    with open(path, encoding="latin-1") as f:
        for raw in f:
            words = raw.split()
            if not words:
                continue
            key = words[0]
            if key == "FONT_ASCENT":
                ascent = int(words[1])
            elif key == "ENCODING":
                enc = int(words[1])
            elif key == "BBX":
                bbx = [int(w) for w in words[1:5]]
            elif key == "BITMAP":
                rows = []
            elif key == "ENDCHAR":
                w, h, xoff, yoff = bbx
                cell = [0] * LINES
                top = ascent - (h + yoff)        # first cell line of the bitmap
                for i, r in enumerate(rows):
                    y = top + i
                    if 0 <= y < LINES:
                        cell[y] = (r >> xoff) & 0xFF
                glyphs[enc] = cell
                rows = None
            elif rows is not None:
                # A row is as many hex bytes as the width needs; keep the first
                rows.append(int(key[:2], 16))
    if ascent is None:
        sys.exit("no FONT_ASCENT in " + path)
    return glyphs


def reverse_bits(b):
    return int(f"{b:08b}"[::-1], 2)


def main():
    if len(sys.argv) != 2:
        sys.exit("usage: gen_vga_font.py shnm8x16r.bdf")
    with open(FONT_HEX) as f:
        old = [l.strip() for l in f if l.strip()]
    if len(old) < 128 * LINES:
        sys.exit(FONT_HEX + " has fewer than 128 characters")
    glyphs = read_bdf(sys.argv[1])

    out = old[:128 * LINES]
    for code in range(128, 256):
        cell = [0] * LINES
        if KANA_FIRST <= code <= KANA_LAST:
            if code not in glyphs:
                sys.exit(f"no glyph 0x{code:02X} in the BDF")
            cell = [reverse_bits(b) for b in glyphs[code]]
        out += [f"{b:02X}" for b in cell]

    with open(FONT_HEX, "w", newline="\n") as f:
        f.write("\n".join(out) + "\n")
    print(f"{FONT_HEX}: {len(out) // LINES} characters")


if __name__ == "__main__":
    main()
