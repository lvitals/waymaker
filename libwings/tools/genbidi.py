#!/usr/bin/env python3
# genbidi.py -- the bidirectional classes of Unicode (UAX #9) as a C table
#
#   python3 tools/genbidi.py > src/bidiclass.c
#
# From the Unicode Character Database of Python's unicodedata: ranges of
# code points whose class is not L (the class of everything not listed),
# sorted, for a binary search (bidi.c). Unassigned code points take the
# defaults of DerivedBidiClass.txt in the blocks of the right to left
# scripts (R, AL) and of the noncharacters (BN).
#
# SPDX-License-Identifier: GPL-3.0-or-later
import sys
import unicodedata

CLASSES = ["L", "R", "AL", "EN", "ES", "ET", "AN", "CS", "NSM", "BN", "B", "S", "WS", "ON",
           "LRE", "LRO", "RLE", "RLO", "PDF", "LRI", "RLI", "FSI", "PDI"]

# the defaults of unassigned code points (DerivedBidiClass.txt, @missing lines)
DEFAULTS = [
    (0x0590, 0x05FF, "R"), (0x0600, 0x07BF, "AL"), (0x07C0, 0x085F, "R"), (0x0860, 0x08FF, "AL"),
    (0x20A0, 0x20CF, "ET"), (0xFB1D, 0xFB4F, "R"), (0xFB50, 0xFDCF, "AL"), (0xFDF0, 0xFDFF, "AL"),
    (0xFE70, 0xFEFF, "AL"), (0x10800, 0x10CFF, "R"), (0x10D00, 0x10D3F, "AL"), (0x10D40, 0x10EBF, "R"),
    (0x10EC0, 0x10EFF, "AL"), (0x10F00, 0x10F2F, "R"), (0x10F30, 0x10F6F, "AL"), (0x10F70, 0x10FFF, "R"),
    (0x1E800, 0x1EC6F, "R"), (0x1EC70, 0x1ECBF, "AL"), (0x1ECC0, 0x1ECFF, "R"), (0x1ED00, 0x1ED4F, "AL"),
    (0x1ED50, 0x1EDFF, "R"), (0x1EE00, 0x1EEFF, "AL"), (0x1EF00, 0x1EFFF, "R"),
]


def bidi_class(cp):
    c = unicodedata.bidirectional(chr(cp))
    if c:
        return c
    if (cp & 0xFFFE) == 0xFFFE or 0xFDD0 <= cp <= 0xFDEF:
        return "BN"
    if 0xE0000 <= cp <= 0xE0FFF:
        return "BN"
    for lo, hi, d in DEFAULTS:
        if lo <= cp <= hi:
            return d
    return "L"


def main():
    ranges = []
    start, cls = 0, bidi_class(0)
    for cp in range(1, 0x110000):
        c = bidi_class(cp)
        if c != cls:
            ranges.append((start, cp - 1, cls))
            start, cls = cp, c
    ranges.append((start, 0x10FFFF, cls))
    ranges = [r for r in ranges if r[2] != "L"]
    out = sys.stdout
    out.write("/* made by tools/genbidi.py from Unicode %s: do not edit */\n" % unicodedata.unidata_version)
    out.write('#include "bidi.h"\n\n')
    out.write("const W_BidiRange W_BidiRanges[] = {\n")
    for lo, hi, c in ranges:
        out.write("\t{ 0x%04X, 0x%04X, W_BIDI_%s },\n" % (lo, hi, c))
    out.write("};\n\nconst int W_BidiRangeCount = %d;\n" % len(ranges))


if __name__ == "__main__":
    main()
