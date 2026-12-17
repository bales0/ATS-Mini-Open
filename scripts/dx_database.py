#!/usr/bin/env python3
"""Convert an authorized station CSV into an indexed ATS Mini DX database."""

import argparse
import csv
import datetime
import math
import pathlib
import struct
import zlib

HEADER = struct.Struct("<4sBBH6I32s")
FM = struct.Struct("<IiiIHH5I")
SW = struct.Struct("<IiiHHB3x6I")
UNKNOWN_COORDINATE = -(2**31)
DAY_NAMES = ("Mo", "Tu", "We", "Th", "Fr", "Sa", "Su")


def date_number(value):
    date = datetime.date.fromisoformat(value)
    if date.year < 1900:
        raise ValueError("date must be from 1900 or later")
    return date.year * 10000 + date.month * 100 + date.day


def minute(value, *, end=False):
    hour, minutes = map(int, value.split(":"))
    if end and (hour, minutes) == (24, 0):
        return 1440
    if not 0 <= hour < 24 or not 0 <= minutes < 60:
        raise ValueError(f"invalid UTC time {value!r}")
    return hour * 60 + minutes


def coordinates(row):
    lat, lon = row.get("lat", "").strip(), row.get("lon", "").strip()
    if not lat and not lon:
        return UNKNOWN_COORDINATE, UNKNOWN_COORDINATE
    lat, lon = float(lat), float(lon)
    if not math.isfinite(lat) or not math.isfinite(lon) or abs(lat) > 90 or abs(lon) > 180:
        raise ValueError("invalid latitude or longitude")
    return round(lat * 1_000_000), round(lon * 1_000_000)


def coverage_bytes(coverage):
    value = coverage.encode("utf-8")
    if not value or len(value) > 31 or not coverage.isprintable():
        raise ValueError("coverage must be 1–31 printable UTF-8 bytes")
    return value


def build(kind, rows, source_date, coverage, valid_from=0, valid_until=0):
    strings = bytearray(b"\0")
    indices = {"": 0}
    records = []
    layout = FM if kind == "fm" else SW

    def offset(value):
        value = value.strip()
        if value not in indices:
            encoded = value.encode("utf-8")
            if len(encoded) > 95 or not value.isprintable():
                raise ValueError("station fields must be printable and at most 95 UTF-8 bytes")
            indices[value] = len(strings)
            strings.extend(encoded + b"\0")
        return indices[value]

    if not source_date or (valid_from and valid_until and valid_from > valid_until):
        raise ValueError("invalid source or validity date")
    for line, row in enumerate(rows, 2):
        try:
            hz = int(row["hz"])
            lat, lon = coordinates(row)
            name, station_id = offset(row["name"]), offset(row["id"])
            site, country = offset(row.get("site", "")), offset(row.get("country", ""))
            if not name or not station_id:
                raise ValueError("name and id are required")
            if kind == "fm":
                if not 60_000_000 <= hz <= 110_000_000:
                    raise ValueError("frequency outside supported FM range")
                pi = int(row.get("pi", "").strip() or "0", 16)
                erp = int(row.get("erp_w", "").strip() or str(0xFFFFFFFF))
                if not 0 <= erp <= 0xFFFFFFFF:
                    raise ValueError("invalid ERP")
                record = layout.pack(hz, lat, lon, erp, pi, 0, name, site, country, station_id,
                                     offset(row.get("polarization", "")))
            else:
                if not 100_000 <= hz < 60_000_000:
                    raise ValueError("frequency outside supported AM/SW range")
                start = minute(row["start_utc"])
                end = minute(row["end_utc"], end=True)
                days = row.get("days", "").split()
                mask = sum(1 << DAY_NAMES.index(day) for day in set(days)) if days else 0x7F
                record = layout.pack(hz, lat, lon, start, end, mask, name, site, country, station_id,
                                     offset(row.get("language", "")), offset(row.get("target", "")))
            records.append((hz, record))
        except (AttributeError, KeyError, TypeError, ValueError, struct.error) as error:
            raise ValueError(f"CSV line {line}: {error}") from error

    if not records:
        raise ValueError("empty database")
    records.sort()
    record_data = b"".join(record for _, record in records)
    header = HEADER.pack(b"ATDX", 1, 1 if kind == "fm" else 2, layout.size, len(records),
                         HEADER.size + len(record_data), 0, source_date, valid_from,
                         valid_until, coverage_bytes(coverage))
    payload = record_data + strings
    checksum = zlib.crc32(payload, zlib.crc32(header))
    return header[:16] + struct.pack("<I", checksum) + header[20:] + payload


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kind", choices=("fm", "sw"))
    parser.add_argument("csv_file", type=pathlib.Path)
    parser.add_argument("output", type=pathlib.Path)
    parser.add_argument("--source-date", type=date_number, required=True)
    parser.add_argument("--coverage", required=True)
    parser.add_argument("--valid-from", type=date_number, default=0)
    parser.add_argument("--valid-until", type=date_number, default=0)
    args = parser.parse_args()
    try:
        with args.csv_file.open(encoding="utf-8-sig", newline="") as source:
            data = build(args.kind, csv.DictReader(source), args.source_date, args.coverage,
                         args.valid_from, args.valid_until)
        with args.output.open("xb") as output:
            output.write(data)
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")
    print(f"{len(data)} bytes written to {args.output}")


if __name__ == "__main__":
    main()
