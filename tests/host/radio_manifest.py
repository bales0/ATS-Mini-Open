"""Generate or check the local radio-fixture inventory, without extracting archives."""

import argparse
import csv
import hashlib
import struct
import sys
import zipfile
from pathlib import Path, PurePosixPath


ROOT = Path(__file__).resolve().parents[2]
CORPUS = ROOT / "tests" / "fixtures" / "radio"
MANIFEST = ROOT / "tests" / "fixtures" / "radio-manifest.tsv"
FIELDS = ("path", "bytes", "sha256", "format_tag", "rate_hz", "channels", "sample_bits", "frames")
OPTIONAL_ARCHIVES = {"FT8/ft8_onair_1h.zip"}


def wav_header(path):
    with path.open("rb") as source:
        header = source.read(12)
        if header[:4] != b"RIFF" or header[8:12] != b"WAVE":
            raise ValueError(f"expected a RIFF WAV: {path}")
        details = None
        data_bytes = None
        size = path.stat().st_size
        while chunk := source.read(8):
            name, length = struct.unpack("<4sI", chunk)
            end = source.tell() + length
            if end > size:
                raise ValueError(f"truncated WAV chunk: {path}")
            if name == b"fmt ":
                fmt = source.read(min(length, 40))
                tag, channels, rate, _, align, bits = struct.unpack_from("<HHIIHH", fmt)
                if tag == 0xFFFE and len(fmt) >= 40:
                    tag, = struct.unpack_from("<H", fmt, 24)
                details = tag, rate, channels, bits, align
            elif name == b"data":
                data_bytes = length
            if details is not None and data_bytes is not None:
                tag, rate, channels, bits, align = details
                frames = data_bytes // align if tag in (1, 3) and align else "-"
                return tag, rate, channels, bits, frames
            source.seek(end + (length & 1))
    raise ValueError(f"missing WAV format or data: {path}")


def inventory(root):
    rows = []
    for path in sorted(root.rglob("*"), key=lambda item: item.relative_to(root).as_posix()):
        if not path.is_file() or path.suffix.lower() not in {".wav", ".zip", ".bz2", ".json", ".tsv"}:
            continue
        if path.is_symlink() or not path.resolve().is_relative_to(root.resolve()):
            raise ValueError(f"fixture outside the corpus: {path}")
        with path.open("rb") as source:
            digest = hashlib.file_digest(source, "sha256").hexdigest()
        row = dict(zip(FIELDS, (path.relative_to(root).as_posix(), str(path.stat().st_size), digest)))
        if path.suffix.lower() == ".wav":
            row.update(zip(FIELDS[3:], map(str, wav_header(path))))
        rows.append(row)
    if not rows:
        raise ValueError(f"empty corpus: {root}")
    return rows


def check_archives(root, rows):
    by_path = {row["path"]: row for row in rows}
    verified = 0
    for name in ("FT2/ft2_onair_0.5h.zip", "FT4/ft4_onair_1h.zip",
                 "FT8/ft8_onair_1h.zip", "FT_mixed/crowded_band.zip"):
        if name in OPTIONAL_ARCHIVES and name not in by_path:
            continue
        relative = PurePosixPath(name)
        with zipfile.ZipFile(root / name) as archive:
            for entry in archive.infolist():
                member = PurePosixPath(entry.filename)
                if member.suffix.lower() != ".wav":
                    continue
                if member.is_absolute() or ".." in member.parts or "\\" in entry.filename:
                    raise ValueError(f"unsafe archive member: {entry.filename}")
                key = (relative.parent / relative.stem / member).as_posix()
                row = by_path[key]
                if entry.file_size != int(row["bytes"]):
                    raise ValueError(f"archive size mismatch: {key}")
                with archive.open(entry) as source:
                    digest = hashlib.file_digest(source, "sha256").hexdigest()
                if digest != row["sha256"]:
                    raise ValueError(f"archive hash mismatch: {key}")
                verified += 1
    return verified


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--corpus", type=Path, default=CORPUS)
    parser.add_argument("--manifest", type=Path, default=MANIFEST)
    parser.add_argument("--inventory", action="store_true", help="print the current inventory to stdout")
    args = parser.parse_args()
    rows = inventory(args.corpus)
    if args.inventory:
        writer = csv.DictWriter(sys.stdout, FIELDS, delimiter="\t", lineterminator="\n", restval="-")
        writer.writeheader()
        writer.writerows(rows)
        return
    with args.manifest.open(encoding="utf-8", newline="") as source:
        expected = list(csv.DictReader(source, delimiter="\t"))
    actual = {row["path"]: {key: row.get(key, "-") for key in FIELDS} for row in rows}
    missing_optional = {row["path"] for row in expected if row["path"] in OPTIONAL_ARCHIVES and row["path"] not in actual}
    mismatches = [row["path"] for row in expected
                  if row["path"] not in missing_optional and actual.get(row["path"]) != row]
    if mismatches:
        raise SystemExit("Missing or changed fixtures:\n" + "\n".join(mismatches))
    archived = check_archives(args.corpus, rows)
    wavs = [row for row in rows if row["path"].endswith(".wav")]
    print(f"{len(expected) - len(missing_optional)} pinned fixtures, "
          f"{len(wavs)} WAV ({len({row['sha256'] for row in wavs})} distinct), "
          f"{archived} WAV verified against ZIP members")
    if missing_optional:
        print("Verified the extracted FT8 WAV directly against the manifest; the source ZIP is optional.")


if __name__ == "__main__":
    main()
