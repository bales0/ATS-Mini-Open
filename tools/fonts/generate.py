#!/usr/bin/env python3
"""Extend the three LovyanGFX UI bitmap fonts. Run from the repository root."""

import argparse
from itertools import groupby
import re
import unicodedata as ud
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
SOURCE = Path(__file__).with_name("xorg-6x13.txt")
OUTPUT = ROOT / "ats-mini/RadioFontGlyphs.inc"
ROLES = ((8, 7), (16, 13), (26, 19))
MARKS = {
    0x300: ("#..", ".#."), 0x301: ("..#", ".#."),
    0x302: (".#.", "#.#"), 0x303: (".##", "##."),
    0x304: ("###",), 0x306: ("#.#", ".#."), 0x307: ("#",),
    0x308: ("#.#",), 0x30a: (".#.", "#.#", ".#."),
    0x30b: (".#.#", "#.#."), 0x30c: ("#.#", ".#."),
    0x326: (".#", "#."), 0x327: ("#.", ".#", "#."),
    0x328: (".#", "#.", ".#"),
}
LOOKALIKES = dict(zip("ΑΒΕΖΗΙΚΜΝΟΡΤΥΧАВЕКМНОРСТУХаеорсух",
                     "ABEZHIKMNOPTYXABEKMHOPCTY Xaeopcyx".replace(" ", ""), strict=True))
SMALL_PUNCTUATION = {
    0x00b7: (".....", ".....", ".....", "..#..", ".....", ".....", ".....", "....."),
    0x2013: (".....", ".....", ".....", ".###.", ".....", ".....", ".....", "....."),
    0x2014: (".....", ".....", ".....", "#####", ".....", ".....", ".....", "....."),
    0x2018: ("..#..", ".#...", ".#...", ".....", ".....", ".....", ".....", "....."),
    0x2019: (".#...", ".#...", "#....", ".....", ".....", ".....", ".....", "....."),
    0x201a: (".....", ".....", ".....", ".....", ".....", ".#...", ".#...", "#...."),
    0x201c: (".#.#.", "#.#..", "#.#..", ".....", ".....", ".....", ".....", "....."),
    0x201d: (".#.#.", ".#.#.", "#.#..", ".....", ".....", ".....", ".....", "....."),
    0x201e: (".....", ".....", ".....", ".....", ".....", ".#.#.", ".#.#.", "#.#.."),
    0x2026: (".....", ".....", ".....", ".....", ".....", ".....", "#.#.#", "....."),
    0x20ac: ("..##.", ".#..#", "####.", ".#...", "####.", ".#..#", "..##.", "....."),
}


def coverage():
    ebu = (ROOT / "ats-mini/RdsText.h").read_text(encoding="utf-8").split("EbuLatin[256]", 1)[1].split("};", 1)[0]
    required = {int(code, 16) for code in re.findall(r"0x([0-9a-f]{4})\b", ebu, re.I)}
    for byte in range(0x80, 0x100):
        decoded = bytes([byte]).decode("cp1252", errors="ignore")
        if decoded:
            required.add(ord(decoded))
    return {code for code in required if code >= 0x80} | set(range(0xa0, 0x180))


def read_bdf(path):
    with path.open(encoding="ascii") as source:
        for line in source:
            if line.startswith("ENCODING "):
                code = int(line.split()[1])
            if line.strip() == "BITMAP":
                rows = []
                for row in source:
                    if row.strip() == "ENDCHAR":
                        break
                    rows.append(int(row, 16))
                if len(rows) == 13:
                    yield code, bytes(rows)


def export_source(path):
    required = coverage()
    rows = ["# X.Org font-misc-misc 1.1.3, 6x13.bdf. Public domain; see NOTICE.md.",
            "# Unicode scalar followed by 13 MSB-first raster rows."]
    for code, bitmap in read_bdf(path):
        if code in required or 0x370 <= code < 0x530 or 0x1f00 <= code < 0x2000:
            rows.append(f"{code:04X} {bitmap.hex()}")
    SOURCE.write_text("\n".join(rows) + "\n", encoding="ascii", newline="\n")


def native_source(path):
    # These pinned source files only use defined conditional symbols.
    text = re.sub(r"/\*.*?\*/|//[^\n]*", "", path.read_text(encoding="utf-8-sig"), flags=re.S)
    active, symbols, result = [True], set(), []
    for line in text.splitlines():
        fields = line.strip().split()
        if not fields:
            continue
        command = fields[0]
        if command in ("#ifdef", "#ifndef"):
            active.append(active[-1] and ((fields[1] in symbols) == (command == "#ifdef")))
        elif command == "#else":
            active[-1] = active[-2] and not active[-1]
        elif command == "#endif":
            active.pop()
        elif active[-1] and command == "#define":
            symbols.add(fields[1])
        elif active[-1]:
            result.append(line)
    return "\n".join(result)


def bytes_in(text, name):
    pattern = r"\b" + name + r"\[[^]]*\](?:\s*PROGMEM)?\s*=\s*\{([^}]+)\}"
    body = re.search(pattern, text, re.I).group(1)
    return [int(word, 0) for word in body.replace(",", " ").split()]


def native_fonts(path):
    table = native_source(path / "glcdfont.h")
    columns = bytes_in(table, "font")
    small = {}
    for code in range(32, 127):
        small[code] = [[(columns[code * 5 + x] >> y) & 1 for x in range(5)] + [0] for y in range(8)]
    yield small
    for name, suffix, h in (("Font16.h", "f16", 16), ("Font32rle.h", "f32", 26)):
        file = native_source(path / name)
        widths = bytes_in(file, f"widtbl_{suffix}")
        role = {}
        for code in range(32, 127):
            w = widths[code - 32]
            data = bytes_in(file, f"chr_{suffix}_{code:02X}".lower())
            if h == 16:
                pitch = (w + 6) // 8
                role[code] = [[(data[y * pitch + x // 8] >> (7 - x % 8)) & 1
                               for x in range(w - 1)] + [0] for y in range(h)]
            else:
                flat = [byte >> 7 for byte in data for _ in range((byte & 127) + 1)]
                assert len(flat) == w * h
                role[code] = [flat[y * w:(y + 1) * w] for y in range(h)]
        yield role


def resized(points, w, h):
    return [[points[y * len(points) // h][x * len(points[0]) // w] for x in range(w)] for y in range(h)]


def accent(body, marks, role, base):
    h, baseline = ROLES[role]
    w = len(body[0])
    rows = [y for y, row in enumerate(body) if any(row)]
    if not rows:
        return None
    # Replace the ordinary i/j dot with the new top mark.
    if base in "ij" and any(mark < 0x326 for mark in marks):
        for y in rows:
            if y + 1 not in rows:
                rows = [r for r in rows if r > y]
                break
    if not rows:
        return None
    top, bottom = [], []
    for mark in marks:
        if mark not in MARKS:
            return None
        pattern = [[int(pixel == "#") for pixel in row] for row in MARKS[mark]]
        size = 1 if role < 2 else 2
        pattern = resized(pattern, min(w - 1, len(pattern[0]) * size), len(pattern) * size)
        (bottom if mark >= 0x326 else top).extend(pattern)
    raster = [[0] * w for _ in range(h)]
    gap = int(bool(top) and (role > 0 or len(top) == 1))
    first = max(rows[0], len(top) + gap)
    end = min(rows[-1] + 1, h - len(bottom))
    if first >= end:
        return None
    raster[first:end] = resized(body[rows[0]:rows[-1] + 1], w, end - first)
    for y, pattern in list(enumerate(top, first - gap - len(top))) + list(enumerate(bottom, end)):
        x = max(0, (w - len(pattern) - 1) // 2)
        if marks[-1] == 0x328 and y >= end:
            x = max(0, w - len(pattern) - 1)
        raster[y][x:x + len(pattern)] = pattern
    return raster


def xorg(bitmap, role):
    h, baseline = ROLES[role]
    full = [[(row >> (7 - x)) & 1 for x in range(6)] for row in bitmap]
    used = [x for x in range(6) if any(row[x] for row in full)]
    if not used:
        return [[0] * (6, 6, 5)[role] for _ in range(h)]
    source = [row[used[0]:used[-1] + 1] for row in full]
    width = max(1, round(len(source[0]) * (1, 1.25, 2.0)[role]))
    result = []
    for y in range(h):
        bdf_y = round(10 + (y - baseline + 1) / (.63, 1.15, 1.8)[role])
        row = resized([source[bdf_y]], width, 1)[0] if 0 <= bdf_y < len(source) else [0] * width
        result.append((row + [0] * 6)[:6] if role == 0 else row + [0])
    if not any(map(any, result)):
        y = max(range(len(source)), key=lambda index: sum(source[index]))
        target = min(h - 1, max(0, round(baseline - 1 + (y - 10) * (.63, 1.15, 1.8)[role])))
        result[target][:width] = resized([source[y]], width, 1)[0]
    return result


def pack(raster):
    for value, pixels in groupby(pixel for row in raster for pixel in row):
        count = sum(1 for _ in pixels)
        while count:
            chunk = min(count, 128)
            yield (value << 7) | (chunk - 1)
            count -= chunk


def atlas(path, glyphs, role):
    h, _ = ROLES[role]
    cell_w = max(len(rows[0]) for rows in glyphs.values()) + 2
    columns = 24
    grid = [[245] * (columns * cell_w) for _ in range(((len(glyphs) + columns - 1) // columns) * (h + 2))]
    for i, rows in enumerate(glyphs.values()):
        x, y = (i % columns) * cell_w + 1, (i // columns) * (h + 2) + 1
        for j, row in enumerate(rows):
            grid[y + j][x:x + len(row)] = [25 if bit else 255 for bit in row]
    path.write_bytes(f"P5\n{len(grid[0])} {len(grid)}\n255\n".encode() + b"".join(bytes(row) for row in grid))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--lovyangfx", type=Path, required=True, help="directory containing the pinned library")
    parser.add_argument("--extract-xorg-bdf", type=Path, help="update the pinned public-domain subset")
    parser.add_argument("--atlas", type=Path, help="optional directory for host raster atlases")
    args = parser.parse_args()
    if args.extract_xorg_bdf:
        export_source(args.extract_xorg_bdf)
    extra = {}
    for line in SOURCE.read_text(encoding="ascii").splitlines():
        if line.startswith("#"):
            continue
        scalar, bits = line.split()
        extra[int(scalar, 16)] = bytes.fromhex(bits)
    codes = sorted(set(extra) | coverage())
    ascii_fonts = list(native_fonts(args.lovyangfx / "src/lgfx/Fonts"))
    roles = []
    for role, original in enumerate(ascii_fonts):
        rasters = dict(original)
        for code in codes:
            char = chr(code)
            nfd = ud.normalize("NFD", char)
            lookalike = LOOKALIKES.get(char)
            if role == 0 and code in SMALL_PUNCTUATION:
                rows = [[int(bit == "#") for bit in row] + [0] for row in SMALL_PUNCTUATION[code]]
            elif lookalike:
                rows = original[ord(lookalike)]
            elif len(nfd) > 1 and ord(nfd[0]) in original:
                rows = accent(original[ord(nfd[0])], [ord(x) for x in nfd[1:]], role, nfd[0])
            else:
                rows = None
            if rows is None:
                if code not in extra:
                    raise ValueError(f"No raster for U+{code:04X}")
                rows = xorg(extra[code], role)
            rasters[code] = rows
        roles.append(rasters)
        if args.atlas:
            args.atlas.mkdir(parents=True, exist_ok=True)
            atlas(args.atlas / f"font-{role}.pgm", rasters, role)

    tables, records = [bytearray() for _ in roles], []
    shared = [{} for _ in roles]
    for code in codes:
        widths, offsets = [], []
        for role, raster in enumerate(roles):
            rows = raster[code]
            data = bytes(pack(rows))
            widths.append(len(rows[0]))
            if data not in shared[role]:
                shared[role][data] = len(tables[role])
                tables[role].extend(data)
            offsets.append(shared[role][data])
        records.append(f"  {{0x{code:04x}, {{{', '.join(map(str, offsets))}}}, {{{', '.join(map(str, widths))}}}}},")
    assert all(len(table) <= 65536 for table in tables)
    text = ["// Generated by tools/fonts/generate.py. See tools/fonts/NOTICE.md."]
    for role, table in enumerate(tables):
        text.append(f"constexpr uint8_t bitmap{role}[] = {{")
        for at in range(0, len(table), 20):
            text.append("  " + ", ".join(f"0x{x:02x}" for x in table[at:at + 20]) + ",")
        text.append("};")
    text.extend(("constexpr const uint8_t *bitmaps[] = {bitmap0, bitmap1, bitmap2};",
                 "constexpr Glyph glyphs[] = {", *records, "};", "constexpr Composition compositions[] = {"))
    pairs = []
    for code in codes:
        decomposition = ud.decomposition(chr(code))
        if decomposition.startswith("<") or len(decomposition.split()) != 2:
            continue
        base, mark = [int(x, 16) for x in decomposition.split()]
        if 0x300 <= mark <= 0x36f:
            pairs.append(((base << 16) | mark, code))
    text.extend(f"  {{0x{pair:08x}, 0x{code:04x}}}," for pair, code in sorted(pairs))
    text.append("};")
    OUTPUT.write_text("\n".join(text) + "\n", encoding="ascii", newline="\n")
    print(f"{len(codes)} Unicode glyphs, bitmap bytes {[len(t) for t in tables]}")


if __name__ == "__main__":
    main()
