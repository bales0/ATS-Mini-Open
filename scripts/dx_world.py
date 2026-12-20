#!/usr/bin/env python3
"""Convert Natural Earth land GeoJSON to ATS Mini coastline points."""

import argparse
import json
import math
from pathlib import Path


def simplify(points, tolerance):
    keep = {0, len(points) - 1}
    pending = [(0, len(points) - 1)]
    while pending:
        start, end = pending.pop()
        x, y = points[start]
        dx, dy = points[end][0] - x, points[end][1] - y
        length = dx * dx + dy * dy
        best, index = tolerance, start
        for i in range(start + 1, end):
            px, py = points[i][0] - x, points[i][1] - y
            fraction = min(1, max(0, (px * dx + py * dy) / length)) if length else 0
            distance = math.hypot(px - dx * fraction, py - dy * fraction)
            if distance > best:
                best, index = distance, i
        if index != start:
            keep.add(index)
            pending.extend(((start, index), (index, end)))
    return [points[i] for i in sorted(keep)]


def coastlines(source, tolerance):
    for feature in source["features"]:
        geometry = feature["geometry"]
        polygons = geometry["coordinates"]
        if geometry["type"] == "Polygon":
            polygons = [polygons]
        elif geometry["type"] != "MultiPolygon":
            continue
        for polygon in polygons:
            ring = polygon[0]
            start = 0
            for i in range(1, len(ring) + 1):
                if i < len(ring) and abs(ring[i][0] - ring[i - 1][0]) <= 180:
                    continue
                points = simplify(ring[start:i], tolerance)
                start = i
                if len(points) < 2:
                    continue
                quantized = [(round(lon * 100), round(lat * 100)) for lon, lat in points]
                if len(set(quantized)) >= 2:
                    yield quantized


def boundary_lines(path, tolerance, europe=False):
    with path.open(encoding="utf-8") as file:
        source = json.load(file)
    for feature in source["features"]:
        geometry = feature["geometry"]
        if not geometry:
            continue
        lines = geometry["coordinates"]
        if geometry["type"] == "LineString":
            lines = [lines]
        elif geometry["type"] != "MultiLineString":
            continue
        for line in lines:
            part = []
            for a, b in zip(line, line[1:]):
                visible = abs(a[0] - b[0]) <= 180 and (
                    not europe or (min(a[0], b[0]) <= 70 and max(a[0], b[0]) >= -35 and
                                   min(a[1], b[1]) <= 77 and max(a[1], b[1]) >= 26))
                if visible:
                    if not part:
                        part.append(a)
                    part.append(b)
                elif part:
                    yield [(round(x * 100), round(y * 100)) for x, y in simplify(part, tolerance)]
                    part = []
            if part:
                yield [(round(x * 100), round(y * 100)) for x, y in simplify(part, tolerance)]


def write_lines(out, name, lines):
    out.write(f"constexpr CoastPoint {name}[] = {{\n")
    for points in lines:
        points = [*points, (32767, 0)]
        for i in range(0, len(points), 8):
            out.write("  " + ", ".join(f"{{{lon}, {lat}}}" for lon, lat in points[i:i + 8]) + ",\n")
    out.write("};\n")


def rasterize(source, width, height):
    rows = [bytearray(width // 8) for _ in range(height)]
    for feature in source["features"]:
        geometry = feature["geometry"]
        polygons = geometry["coordinates"]
        if geometry["type"] == "Polygon":
            polygons = [polygons]
        elif geometry["type"] != "MultiPolygon":
            continue
        for polygon in polygons:
            outline = polygon[0]
            start = max(0, math.ceil((90 - max(p[1] for p in outline)) * 2 - 0.5))
            stop = min(height, math.ceil((90 - min(p[1] for p in outline)) * 2 - 0.5))
            edges = [(a, b) for ring in polygon for a, b in zip(ring, ring[1:]) if a[1] != b[1]]
            for y in range(start, stop):
                lat = 90 - (y + 0.5) / 2
                crossings = sorted(
                    a[0] + (b[0] - a[0]) * (lat - a[1]) / (b[1] - a[1])
                    for a, b in edges if (a[1] > lat) != (b[1] > lat)
                )
                for west, east in zip(crossings[::2], crossings[1::2]):
                    left = max(0, math.ceil((west + 180) * 2 - 0.5))
                    right = min(width, math.ceil((east + 180) * 2 - 0.5))
                    for x in range(left, right):
                        rows[y][x // 8] |= 0x80 >> (x % 8)
    return rows


def write_land_mask(out, source, lakes):
    width, height = 720, 360
    rows = rasterize(source, width, height)
    if lakes:
        water = rasterize(lakes, width, height)
        rows = [bytes(land & ~lake for land, lake in zip(row, wet)) for row, wet in zip(rows, water)]
    out.write("#pragma once\n\n#include <cstdint>\n\nnamespace dx {\n"
              "// Natural Earth v5.1.2, 1:50m land and lakes, public domain.\n"
              "// Generated by scripts/dx_world.py. MSB first, north to south.\n"
              "constexpr int WorldWidth = 288, WorldHeight = 112;\n"
              f"constexpr int LandWidth = {width}, LandHeight = {height};\n"
              "constexpr uint8_t WorldLand[LandHeight][LandWidth / 8] = {\n")
    for row in rows:
        out.write("  {" + ", ".join(f"0x{value:02x}" for value in row) + "},\n")
    out.write("};\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--tolerance", type=float, default=0.16, help="simplification in degrees")
    format_group = parser.add_mutually_exclusive_group()
    format_group.add_argument("--europe-borders", type=Path,
                              help="generate European linework from 1:50m coast and this land boundaries GeoJSON")
    format_group.add_argument("--world-borders", action="store_true", help="generate global land boundaries")
    format_group.add_argument("--land-mask", action="store_true", help="generate a half-degree land raster")
    parser.add_argument("--lakes", type=Path, help="subtract this lakes GeoJSON from the land mask")
    args = parser.parse_args()
    if not math.isfinite(args.tolerance) or args.tolerance < 0:
        parser.error("tolerance must be finite and nonnegative")
    if args.lakes and not args.land_mask:
        parser.error("--lakes requires --land-mask")
    with args.output.open("w", encoding="utf-8", newline="\n") as out:
        if args.land_mask:
            with args.input.open(encoding="utf-8") as file:
                land = json.load(file)
            lakes = None
            if args.lakes:
                with args.lakes.open(encoding="utf-8") as file:
                    lakes = json.load(file)
            write_land_mask(out, land, lakes)
        elif args.world_borders:
            out.write('#pragma once\n\n#include "DxWorldCoast.h"\n\nnamespace dx {\n'
                      "// Natural Earth v5.1.2, 1:50m land boundaries, public domain.\n"
                      "// Generated by scripts/dx_world.py.\n")
            write_lines(out, "WorldBorders", boundary_lines(args.input, args.tolerance))
        elif args.europe_borders:
            out.write('#pragma once\n\n#include "DxWorldCoast.h"\n\nnamespace dx {\n'
                      "// Natural Earth v5.1.2, 1:50m coastline and land boundaries, public domain.\n")
            write_lines(out, "EuropeCoast", boundary_lines(args.input, args.tolerance, europe=True))
            write_lines(out, "EuropeBorders", boundary_lines(args.europe_borders, args.tolerance, europe=True))
        else:
            with args.input.open(encoding="utf-8") as file:
                source = json.load(file)
            out.write("#pragma once\n\n#include <cstdint>\n\nnamespace dx {\n"
                      "// Natural Earth v5.1.2 land, public domain.\n"
                      "// Generated by scripts/dx_world.py. Signed centidegrees, longitude first.\n"
                      "struct CoastPoint { int16_t lon, lat; };\n")
            write_lines(out, "WorldCoast", coastlines(source, args.tolerance))
        out.write("} // namespace dx\n")


if __name__ == "__main__":
    main()
