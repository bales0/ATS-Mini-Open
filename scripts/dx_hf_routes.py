#!/usr/bin/env python3
"""Convert detailed reports from ITU-R ITURHFProp to a local ATS Mini HF route file."""

import argparse
from pathlib import Path
import re
import struct
import zlib


def report(path):
    text = path.read_text(encoding="ascii")
    if text.count("DumpPathData - p533()") != 1 or text.count("End DumpPathData()") != 1:
        raise ValueError(f"{path}: expected one complete ITURHFProp detailed report")

    def field(name, pattern, separator=r"[ \t]*=[ \t]*", *, section=None):
        source = text if section is None else section
        matches = re.findall(rf"^[ \t]*{re.escape(name)}{separator}({pattern})", source, re.MULTILINE)
        if len(matches) != 1:
            raise ValueError(f"{path}: missing or ambiguous {name}")
        return matches[0]

    def scaled(value, factor, lo, hi):
        result = round(float(value) * factor)
        if not lo <= result <= hi:
            raise ValueError(f"{path}: value outside [{lo}, {hi}]: {value}")
        return result

    decimal = r"[-+]?\d+(?:\.\d+)?"

    def endpoint(prefix):
        result = []
        for axis, limit in (("latitude", 90), ("longitude", 180)):
            degrees = field(f"{prefix} {axis}", decimal, rf"\s*=\s*{decimal}\s*\(\s*")
            result.append(scaled(degrees, 10**6, -limit * 10**6, limit * 10**6))
        return tuple(result)

    rx, tx = endpoint("Rx"), endpoint("Tx")
    if rx == tx:
        raise ValueError(f"{path}: identical endpoints")
    frequency = scaled(field("Frequency", decimal), 10**6, 2000000, 30000000)
    headings = re.findall(r"^\*+ Maximum Usable Frequencies \(MHz\) \*+\s*\n([^*]+)", text, re.MULTILINE)
    if len(headings) != 1:
        raise ValueError(f"{path}: missing or ambiguous maximum usable frequencies section")
    basic = scaled(field("basic MUF", decimal, section=headings[0]), 10**6, 0, 100000000)
    operational = scaled(field("Operational MUF", decimal, section=headings[0]), 10**6, 0, 100000000)
    year = scaled(field("Year", r"\d{4}\b"), 1, 1900, 2099)
    months = "January February March April May June July August September October November December".split()
    month = 1 + months.index(field("Month", r"[A-Za-z]+"))
    hour = scaled(field("Hour", r"\d+"), 1, 0, 23)
    route = {"Short": 0, "Long": 1}[field("Short or Long Path", r"Short|Long")]
    required = scaled(field("Required Reliability (%)", r"\d+"), 1, 0, 100)
    reliability = scaled(field("Basic Circuit Reliability", decimal), 100, 0, 10000)
    target = field("Tx Location", r"[ -~]+", r"[ \t]+").strip().encode("ascii")
    if not 0 < len(target) < 24:
        raise ValueError(f"{path}: transmitter label must have 1–23 ASCII characters")
    key = (*rx, *tx, route, year, month, hour, frequency)
    packed = struct.pack("<iiiiIIIHHBBBB24s", *rx, *tx, frequency, basic, operational,
                         year, reliability, month, hour, route, required, target)
    return key, packed


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("reports", type=Path, nargs="+")
    args = parser.parse_args()
    try:
        records = sorted(report(path) for path in args.reports)
        if len(records) > 1024:
            raise ValueError("at most 1024 reports per file")
        if any(a[0] == b[0] for a, b in zip(records, records[1:])):
            raise ValueError("duplicate receiver, transmitter, path, UTC month/hour and frequency")
        body = b"".join(record for _, record in records)
        args.output.write_bytes(struct.pack("<4sIII", b"HFR1", len(records), zlib.crc32(body), 0) + body)
    except (OSError, ValueError, KeyError) as error:
        parser.exit(2, f"{error}\n")
    print(f"{len(records)} ITU-R P.533 predictions, {args.output.stat().st_size} bytes")


if __name__ == "__main__":
    main()
