#!/usr/bin/env python3
"""Pack the independently MIT-licensed JSC map for native random access."""

import argparse
import ast
from collections import Counter, defaultdict
import heapq
import itertools
from pathlib import Path
import re


STRIDE = 32
ENTRIES = 262144
CHUNK = 4096


def lengths(counts):
    serial = itertools.count()
    queue = [(weight, next(serial), (symbol,)) for symbol, weight in counts.items()]
    heapq.heapify(queue)
    depth = Counter()
    while len(queue) > 1:
        left, _, a = heapq.heappop(queue)
        right, _, b = heapq.heappop(queue)
        depth.update(a + b)
        heapq.heappush(queue, (left + right, next(serial), a + b))
    return {symbol: max(1, depth[symbol]) for symbol in counts}


def pairs(word):
    before = previous = 0
    for symbol in word + b"\0":
        yield (before, previous), symbol
        before, previous = previous, symbol


def write_rows(output, values, width):
    for start in range(0, len(values), width):
        output.write("    " + ", ".join(str(item) for item in values[start:start + width]) + ",\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("map", type=Path, help="jsc_map.cpp from pinned js8call/jsc")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    source = args.map.read_text(encoding="utf-8")
    if "SPDX-License-Identifier: MIT" not in source:
        raise SystemExit("Use the MIT-licensed js8call/jsc map")
    entries = re.findall(r'\{("(?:[^"\\]|\\.)*")(?:\s*/\*[^*]*\*/)?\s*,\s*\d+,\s*(\d+)\s*\}', source)
    if len(entries) != ENTRIES:
        raise SystemExit(f"Unexpected JSC map size: {len(entries)}")
    words = []
    for index, (spelling, numbered) in enumerate(entries):
        word = ast.literal_eval(spelling).encode("latin1")
        if int(numbered) != index or not word or b"\0" in word or len(word) > 32:
            raise SystemExit(f"Invalid JSC entry at index {index}")
        words.append(word)

    frequencies = defaultdict(Counter)
    for word in words:
        for pair, symbol in pairs(word):
            frequencies[pair][symbol] += 1
    models, select = defaultdict(Counter), {}
    for pair, counts in sorted(frequencies.items()):
        key = pair if sum(counts.values()) >= 800 else (256, pair[1])
        models[key].update(counts)
        select[pair] = key

    codes, shapes, symbols = {}, [], []
    overrides, fallback = [], [65535] * 256
    for key, counts in sorted(models.items()):
        model = len(shapes)
        if key[0] == 256:
            fallback[key[1]] = model
        else:
            overrides.append((key[0] * 256 + key[1], model))
        sizes = lengths(counts)
        if max(sizes.values()) > 16:
            raise SystemExit("Codebook exceeds 16 bits")
        histogram = [0] * 16
        code = last = 0
        lookup = {}
        offset = len(symbols)
        for symbol, size in sorted(sizes.items(), key=lambda item: (item[1], item[0])):
            code <<= size - last
            lookup[symbol] = code, size
            histogram[size - 1] += 1
            symbols.append(symbol)
            code += 1
            last = size
        shapes.append((offset, histogram))
        codes[key] = lookup

    packed = bytearray()
    offsets = []
    tail = width = 0
    for index, word in enumerate(words):
        if index % STRIDE == 0:
            offsets.append(8 * len(packed) + width)
        for pair, symbol in pairs(word):
            code, size = codes[select[pair]][symbol]
            tail = (tail << size) | code
            width += size
            while width >= 8:
                width -= 8
                packed.append(tail >> width)
                tail &= (1 << width) - 1
    if width:
        packed.append(tail << (8 - width))

    with args.output.open("w", encoding="ascii", newline="\n") as output:
        output.write("// Derived from the MIT-licensed js8call/jsc map. See third_party/jsc/LICENSE.\n")
        output.write(f"constexpr unsigned dictionaryStride = {STRIDE};\n")
        output.write("constexpr std::uint32_t wordOffsets[] = {\n")
        write_rows(output, offsets, 12)
        output.write("};\nconstexpr std::uint16_t fallbackModels[] = {\n")
        write_rows(output, fallback, 16)
        output.write("};\nconstexpr Context overrides[] = {\n")
        for pair, model in overrides:
            output.write(f"    {{{pair}, {model}}},\n")
        output.write("};\nconstexpr Model models[] = {\n")
        for offset, histogram in shapes:
            output.write(f"    {{{offset}, {{{', '.join(map(str, histogram))}}}}},\n")
        output.write("};\nconstexpr std::uint8_t alphabet[] = {\n")
        write_rows(output, symbols, 20)
        output.write(f"}};\nconstexpr unsigned dictionaryBytes = {len(packed)};\n")
        output.write(f"constexpr unsigned dictionaryChunk = {CHUNK};\n")
        output.write("constexpr char dictionary[][dictionaryChunk + 1] = {\n")
        for offset in range(0, len(packed), CHUNK):
            part = packed[offset:offset + CHUNK]
            for start in range(0, len(part), 48):
                output.write('    "' + "".join(f"\\x{byte:02x}" for byte in part[start:start + 48]) + '"\n')
            output.write("    ,\n")
        output.write("};\n")
    print(f"{len(words)} entries, {len(packed)} bytes of Huffman data, {len(shapes)} models")


if __name__ == "__main__":
    main()
