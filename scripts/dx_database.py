#!/usr/bin/env python3
"""Convert an authorized station CSV into an indexed ATS Mini DX database."""

import argparse
import csv
import datetime
import hashlib
import itertools
import json
import math
import pathlib
import re
import struct
import zlib
from collections import Counter
from decimal import Decimal

HEADER = struct.Struct("<4sBBH6I32s")
FM = struct.Struct("<IiiIHH5I")
SW = struct.Struct("<IiiHHB3x6I")
SW_DATED = struct.Struct("<IiiHHB3x6I2I")
CTY = struct.Struct("<IiiHHB3x6I")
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


def build(kind, rows, source_date, coverage, valid_from=0, valid_until=0, *, dated=False):
    strings = bytearray(b"\0")
    indices = {"": 0}
    records = []
    layout = {"fm": FM, "sw": SW_DATED if dated else SW, "cty": CTY}[kind]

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
            lat, lon = coordinates(row)
            name, station_id = offset(row["name"]), offset(row["id"])
            site, country = offset(row.get("site", "")), offset(row.get("country", ""))
            if not name or not station_id:
                raise ValueError("name and id are required")
            if kind == "cty":
                alias = row["alias"]
                record = layout.pack(0, lat, lon, row["cq"], row["itu"], 0, name,
                                     offset(alias), country, station_id, 0, 0)
                records.append((alias, record))
                continue
            hz = int(row["hz"])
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
                dates = (row["first"], row["last"]) if dated else ()
                record = layout.pack(hz, lat, lon, start, end, mask, name, site, country, station_id,
                                     offset(row.get("language", "")), offset(row.get("target", "")), *dates)
            records.append((hz, record))
        except (AttributeError, KeyError, TypeError, ValueError, struct.error) as error:
            raise ValueError(f"CSV line {line}: {error}") from error

    if not records:
        raise ValueError("empty database")
    records.sort()
    record_data = b"".join(record for _, record in records)
    header = HEADER.pack(b"ATDX", 2 if dated else 1, {"fm": 1, "sw": 2, "cty": 3}[kind], layout.size, len(records),
                         HEADER.size + len(record_data), 0, source_date, valid_from,
                         valid_until, coverage_bytes(coverage))
    payload = record_data + strings
    checksum = zlib.crc32(payload, zlib.crc32(header))
    return header[:16] + struct.pack("<I", checksum) + header[20:] + payload


def frequency(value, multiplier):
    hz = Decimal(value) * multiplier
    if not hz.is_finite() or hz != hz.to_integral_value():
        raise ValueError(f"invalid frequency {value}")
    return int(hz)


def transmitter_id(*fields):
    key = "\x1f".join(str(field).strip().casefold() for field in fields)
    return hashlib.sha256(key.encode()).hexdigest()[:24]


def ctu_rows(source):
    for row in csv.DictReader(source):
        if row["Typ"] != "FM Final Lic":
            continue
        hz = frequency(row["Kmitočet MHz"], 1_000_000)
        lat, lon = row["Zeměpisná šířka"], row["Zeměpisná délka"]
        site = row["Vysílač"]
        pi_codes = row["PI\xa0KÓD RDS"].split("/")
        erp = row["ERP W"].strip()
        if erp and (not Decimal(erp).is_finite() or Decimal(erp) < 0):
            raise ValueError("invalid ČTÚ ERP")
        for pi in dict.fromkeys(pi_codes):
            yield dict(hz=hz, name=row["Program"], site=site, country="CZE",
                       id=transmitter_id("CZE", site, hz), lat=lat, lon=lon,
                       pi=pi, erp_w=str(round(Decimal(erp))) if erp else "",
                       polarization=row["Polarizace"])


def days_of_week(value):
    if value in ("", "USB", "LSB"):
        return ""
    if re.fullmatch("[1-7]+", value):
        return " ".join(DAY_NAMES[int(day) - 1] for day in value)
    days = []
    for part in value.split(","):
        if len(part) == 5 and part[2] == "-" and part[:2] in DAY_NAMES and part[3:] in DAY_NAMES:
            first, last = DAY_NAMES.index(part[:2]), DAY_NAMES.index(part[3:])
            days.extend(DAY_NAMES[(first + step) % 7] for step in range((last - first) % 7 + 1))
        elif part and len(part) % 2 == 0 and all(part[i:i + 2] in DAY_NAMES for i in range(0, len(part), 2)):
            days.extend(part[i:i + 2] for i in range(0, len(part), 2))
        else:
            return None
    return " ".join(days)


def eibi_readme_sites(source):
    """Read explicit site keys and unambiguous DMS points from the EiBi site list."""
    for line in source:
        if re.fullmatch(r"IV\)\s+Transmitter site codes\.", line.strip()):
            break
    else:
        raise ValueError("EiBi README has no transmitter-site section")
    countries = {}
    ambiguous = set()
    country = ""
    dms = re.compile(r"(?<!\S)(\d{1,2})([NS])(\d{2})(?:'(\d{2})\")?"
                     r"-(\d{1,3})([EW])(\d{2})(?:'(\d{2})\")?(?=\s|$)")

    def decimal(degrees, hemisphere, minutes, seconds):
        degrees, minutes, seconds = int(degrees), int(minutes), int(seconds or "0")
        if minutes >= 60 or seconds >= 60:
            raise ValueError("invalid DMS")
        point = degrees + minutes / 60 + seconds / 3600
        return str(-point if hemisphere in "SW" else point)

    for line in source:
        entry = line.strip()
        group = re.match(r"^([A-Z0-9]{1,3}):\s*(.*)$", entry)
        if group:
            country, entry = group.groups()
        elif not line.startswith(" ") and entry:
            if country:
                break
        if not country:
            continue
        prefix = re.match(r"^([A-Za-z0-9]{1,3})-", entry)
        if not prefix and not group:
            continue
        matches = list(dms.finditer(entry))
        if len(matches) != 1 or matches[0].end() != len(entry):
            continue
        match = matches[0]
        try:
            lat, lon = decimal(*match.groups()[:4]), decimal(*match.groups()[4:])
            coordinates({"lat": lat, "lon": lon})
        except ValueError:
            continue
        key = country, prefix[1] if prefix else ""
        if key in countries and countries[key] != (lat, lon):
            ambiguous.add(key)
        countries[key] = lat, lon
    for key in ambiguous:
        del countries[key]
    return countries


def eibi_rows(source, valid_from, valid_until, skipped, sites):
    def season_date(day, month):
        for year in range(valid_from // 10000, valid_until // 10000 + 1):
            date = date_number(datetime.date(year, month, day).isoformat())
            if valid_from <= date <= valid_until:
                return date
        return None

    reader = csv.reader(source, delimiter=";")
    if not next(reader, [""])[0].startswith("kHz:"):
        raise ValueError("missing EiBi CSV header")
    winter = valid_from // 100 % 100 >= 9 or valid_from // 100 % 100 <= 2
    for line, row in enumerate(reader, 2):
        try:
            khz, utc, days, country, name, language, target, remarks, persistence, first, last = row[:11]
            hz = frequency(khz, 1000)
            if not 100_000 <= hz < 60_000_000:
                skipped["outside receiver range"] += 1
                continue
            if persistence == "8":
                skipped["inactive"] += 1
                continue
            if persistence == ("5" if winter else "4"):
                skipped["other broadcasting season"] += 1
                continue
            if persistence not in ("0", "1", "2", "3", "4", "5", "6"):
                skipped["unknown persistence code"] += 1
                continue
            day_names = days_of_week(days)
            first_date = last_date = 0
            if day_names is None:
                one_day = re.fullmatch(r"(\d{1,2})(Jan|Feb|Mar|Apr|May|Jun|Jul|Aug|Sep|Oct|Nov|Dec)", days)
                if one_day:
                    first_date = last_date = season_date(int(one_day[1]), (
                        "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
                    ).index(one_day[2]) + 1)
                    day_names = ""
                    if not first_date:
                        skipped["outside source season"] += 1
                        continue
                else:
                    skipped["non-weekly or uncertain schedule"] += 1
                    continue
            if persistence == "6":
                start = re.fullmatch(r"(\d\d)(\d\d)", first)
                stop = re.match(r"(\d\d)(\d\d)(?:\[|$)", last)
                if not (start or stop):
                    skipped["missing limited-operation dates"] += 1
                    continue
                minimum = season_date(int(start[1]), int(start[2])) if start else valid_from
                maximum = season_date(int(stop[1]), int(stop[2])) if stop else valid_until
                if not minimum or not maximum or minimum > maximum:
                    skipped["outside source season"] += 1
                    continue
                first_date = max(minimum, first_date or minimum)
                last_date = min(maximum, last_date or maximum)
                if first_date > last_date:
                    skipped["outside source season"] += 1
                    continue
            start, end = utc.split("-")
            if not re.fullmatch(r"\d{4}-\d{4}", utc):
                raise ValueError("invalid UTC column")
            if start == end:
                skipped["equal start and end"] += 1
                continue
            direct = sites.get((country, remarks)) if remarks else None
            remote = re.fullmatch(r"/([A-Z0-9]{1,3})(?:-([A-Za-z0-9]{1,3}))?", remarks)
            relayed = sites.get((remote[1], remote[2] or "")) if remote else None
            lat, lon = direct or relayed or ("", "")
            yield dict(hz=hz, name=name, country=country, site=remarks, lat=lat, lon=lon,
                       id=transmitter_id(country, remarks, name, hz),
                       start_utc=start[:2] + ":" + start[2:], end_utc=end[:2] + ":" + end[2:],
                       days=day_names, language=language, target=target, first=first_date, last=last_date)
        except (ValueError, ArithmeticError) as error:
            raise ValueError(f"EiBi line {line}: {error}") from error


def cty_rows(source):
    seen = set()
    entity = None
    for line in source:
        if not line.strip():
            continue
        if not line[0].isspace():
            if entity:
                raise ValueError("missing CTY entity terminator")
            name, cq, itu, continent, lat, west, _, code, tail = line.strip().split(":")
            if tail:
                raise ValueError("invalid CTY entity header")
            entity = dict(name=name, cq=int(cq), itu=int(itu), country=continent.strip(),
                          lat=lat.strip(), lon=str(-Decimal(west)), id=code.strip())
            continue
        if not entity:
            raise ValueError("missing CTY entity")
        entries = line.strip()
        for entry in entries.rstrip(",;").split(","):
            match = re.fullmatch(r"(=?[A-Z0-9/]+)((?:\(\d+\)|\[\d+\]|<[^>]+>|\{[A-Z]{2}\}|~[^~]+~)*)",
                                 entry.strip())
            if not match:
                raise ValueError(f"invalid CTY alias {entry}")
            alias, overrides = match.groups()
            if alias in seen:
                continue
            seen.add(alias)
            row = dict(entity, alias=alias)
            for pattern, key in ((r"\((\d+)\)", "cq"), (r"\[(\d+)\]", "itu"), (r"\{([A-Z]{2})\}", "country")):
                override = re.search(pattern, overrides)
                if override:
                    row[key] = int(override[1]) if key != "country" else override[1]
            point = re.search(r"<([^/]+)/([^>]+)>", overrides)
            if point:
                row.update(lat=point[1], lon=str(-Decimal(point[2])))
            if not 1 <= row["cq"] <= 40 or not 1 <= row["itu"] <= 90:
                raise ValueError(f"invalid CTY zones for {alias}")
            yield row
        if entries.endswith(";"):
            entity = None
    if entity:
        raise ValueError("missing CTY entity terminator")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kind", choices=("fm", "sw", "cty"))
    parser.add_argument("csv_file", type=pathlib.Path)
    parser.add_argument("output", type=pathlib.Path)
    parser.add_argument("--source-date", type=date_number, required=True)
    parser.add_argument("--coverage", required=True)
    parser.add_argument("--valid-from", type=date_number, default=0)
    parser.add_argument("--valid-until", type=date_number, default=0)
    parser.add_argument("--input-format", choices=("normalized", "ctu", "eibi", "cty"), default="normalized")
    parser.add_argument("--sites", type=pathlib.Path, help="EiBi site coordinates CSV (country,site,lat,lon)")
    parser.add_argument("--eibi-readme", type=pathlib.Path, help="EiBi README.TXT with transmitter coordinates")
    parser.add_argument("--merge-fm", type=pathlib.Path, action="append", default=[],
                        help="additional authorized FM CSV in the normalized format")
    parser.add_argument("--country", action="append", default=[], help="include these FM country codes")
    parser.add_argument("--manifest", type=pathlib.Path)
    parser.add_argument("--source-url")
    args = parser.parse_args()
    skipped = Counter()
    try:
        fmt = args.input_format
        if fmt != "normalized" and args.kind != {"ctu": "fm", "eibi": "sw", "cty": "cty"}[fmt]:
            raise ValueError("input format does not match the database kind")
        if args.kind == "cty" and fmt != "cty":
            raise ValueError("CTY requires --input-format cty")
        if args.kind != "fm" and (args.merge_fm or args.country):
            raise ValueError("--merge-fm and --country are only available for FM")
        if fmt == "eibi" and not (0 < args.valid_from <= args.valid_until <= args.valid_from + 10000):
            raise ValueError("EiBi requires one season's explicit --valid-from and --valid-until")
        if args.manifest and not args.source_url:
            raise ValueError("--manifest requires --source-url")
        sites = {}
        if args.eibi_readme:
            if fmt != "eibi":
                raise ValueError("--eibi-readme is only used for EiBi")
            with args.eibi_readme.open(encoding="latin1") as source:
                sites = eibi_readme_sites(source)
            if not sites:
                raise ValueError("no transmitter coordinates in EiBi README")
        if args.sites:
            if fmt != "eibi":
                raise ValueError("--sites is only used for EiBi")
            added = set()
            with args.sites.open(encoding="utf-8-sig", newline="") as source:
                for row in csv.DictReader(source):
                    key = (row["country"].strip(), row["site"].strip())
                    if key in added or not all(key) or not all(row[field].strip() for field in ("lat", "lon")):
                        raise ValueError("invalid or duplicate EiBi site")
                    coordinates(row)
                    added.add(key)
                    sites[key] = row["lat"], row["lon"]
        def extra_rows():
            for path in args.merge_fm:
                with path.open(encoding="utf-8-sig", newline="") as source:
                    yield from csv.DictReader(source)

        with args.csv_file.open(encoding="latin1" if fmt == "eibi" else "utf-8-sig", newline="") as source:
            rows = {"ctu": ctu_rows, "cty": cty_rows, "normalized": csv.DictReader}
            entries = (eibi_rows(source, args.valid_from, args.valid_until, skipped, sites)
                       if fmt == "eibi" else rows[fmt](source))
            entries = itertools.chain(entries, extra_rows())
            if args.country:
                allowed = {code.upper() for code in args.country}
                entries = (row for row in entries if row["country"].strip().upper() in allowed)
            data = build(args.kind, entries, args.source_date, args.coverage, args.valid_from,
                         args.valid_until, dated=fmt == "eibi")
        with args.output.open("xb") as output:
            output.write(data)
        if args.manifest:
            metadata = dict(schema=1, kind=args.kind, version=data[4], payload=args.output.name,
                            size=len(data), sha256=hashlib.sha256(data).hexdigest(),
                            source=args.source_url, source_date=args.source_date,
                            valid_from=args.valid_from, valid_until=args.valid_until, coverage=args.coverage)
            with args.manifest.open("x", encoding="utf-8") as manifest:
                json.dump(metadata, manifest, ensure_ascii=False, indent=2)
                manifest.write("\n")
    except (OSError, KeyError, ValueError, ArithmeticError) as error:
        parser.exit(1, f"{error}\n")
    print(f"{len(data)} bytes written to {args.output}")
    for reason, count in sorted(skipped.items()):
        print(f"Skipped {count} entries ({reason})")


if __name__ == "__main__":
    main()
