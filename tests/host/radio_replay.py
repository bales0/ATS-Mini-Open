"""Replay the local radio WAV corpus with the shared native DSP."""

import argparse
import array
import binascii
import collections
import concurrent.futures
import csv
import hashlib
import io
import json
import math
import pathlib
import random
import re
import shutil
import statistics
import subprocess
import sys
import time
import wave
import zipfile


ROOT = pathlib.Path(__file__).resolve().parents[2]
CORPUS = ROOT / "tests" / "fixtures" / "radio"
FT_LIMIT = {"ft8": 180_000, "ft4": 90_000, "ft2": 45_000}
FREQUENCY_TOLERANCE_HZ = 25


def decode(executable, args, data):
    start = time.perf_counter()
    result = subprocess.run([executable, *map(str, args)], input=data, capture_output=True, timeout=120)
    elapsed = round((time.perf_counter() - start) * 1000, 3)
    return result, elapsed


def pcm16le(samples):
    if sys.byteorder != "little":
        samples.byteswap()
    return samples.tobytes()


def wav(path, channel=None):
    with wave.open(str(path), "rb") as source:
        rate = source.getframerate()
        width = source.getsampwidth()
        channels = source.getnchannels()
        data = source.readframes(source.getnframes())
    if width == 1:
        data = pcm16le(array.array("h", ((x - 128) << 8 for x in data)))
    elif width != 2:
        raise ValueError(f"{path}: unsupported sample format")
    if channels != 1:
        if channel is None or channel >= channels:
            raise ValueError(f"{path}: select a channel explicitly")
        data = array.array("h", data)[channel::channels].tobytes()
    return rate, data


def digest(path):
    with path.open("rb") as source:
        return hashlib.file_digest(source, "sha256").hexdigest()


def paths_for_mode(mode):
    return sorted((CORPUS / mode.upper()).rglob("*.wav"))


def read_truth(zip_path, entry_name, mode):
    with zipfile.ZipFile(zip_path) as source:
        path = next(x for x in source.namelist() if x.endswith("/" + entry_name))
        reader = csv.DictReader(io.StringIO(source.read(path).decode("utf-8-sig")), delimiter="\t")
        rows = list(reader)
    frequency_field = "freq" if mode == "ft8" else mode + "_hz"
    accepted = collections.defaultdict(list)
    for row in rows:
        if row.get("status", row.get("verdict")) not in {"kept", "confirmed"}:
            continue
        try:
            hz = float(row[frequency_field])
        except ValueError:
            continue
        if 200 <= hz <= 3000:
            accepted[row.get("period", "")].append((row["message"], hz))
    return accepted


def matches(results, truth):
    available = list(truth)
    found = 0
    for item in results:
        text, hz = item["message"], float(item["audio_hz"])
        distances = [(abs(other_hz - hz), i) for i, (other_text, other_hz) in enumerate(available)
                     if text == other_text and abs(other_hz - hz) <= FREQUENCY_TOLERANCE_HZ]
        if distances:
            available.pop(min(distances)[1])
            found += 1
    return found


def ft_run(task):
    path, mode, variant, oracle = task
    rate, pcm = wav(path)
    if variant == "slot":
        args = [mode, rate]
        pcm = pcm[: 2 * FT_LIMIT[mode]]
    else:
        depth, _, tail = variant.partition("+")
        if tail == "tail":
            pcm += bytes(2 * rate * 2)
        args = ["replay", 3840, "-", depth, mode, rate]
    result, elapsed = decode(BASELINE if variant == "slot" else REPLAY, args, pcm)
    output = result.stdout.decode("utf-8", errors="replace")
    messages = list(csv.DictReader(io.StringIO(output), delimiter="\t")) if not result.returncode else []
    return {
        "fixture": path.relative_to(CORPUS).as_posix(), "mode": mode, "variant": variant,
        "elapsed_ms": elapsed, "returncode": result.returncode, "stderr": result.stderr.decode(errors="replace").strip(),
        "messages": messages, "expected": None if oracle is None else len(oracle),
        "matched": None if oracle is None else matches(messages, oracle),
    }


def ft_diagnostics():
    rows = []
    for mode, seconds in (("ft8", 15), ("ft4", 7.5), ("ft2", 3.75)):
        paths = paths_for_mode(mode)
        for path in [paths[i] for i in (0, 50, 100, 150, 200, 239)]:
            rate, pcm = wav(path)
            for lead_seconds in (0.25, 0.6, 1.15):
                prepared = bytes(round(rate * lead_seconds) * 2) + pcm + bytes(round(rate * seconds * 0.32) * 2)
                base, _ = decode(REPLAY, ["replay", 3840, "-", "normal", mode, rate], prepared)
                for block in (383, 4096):
                    other, _ = decode(REPLAY, ["replay", block, "-", "normal", mode, rate], prepared)
                    rows.append({
                        "mode": mode, "fixture": path.name, "lead_seconds": lead_seconds, "block": block,
                        "exact_match": base.returncode == other.returncode == 0 and base.stdout == other.stdout,
                        "messages": max(0, len(base.stdout.splitlines()) - 1),
                    })
    own = []
    for name in ("real_adc_261209_114845.wav", "recorded_ft8_gain50.wav", "recorded_ft8_gain90.wav"):
        path = CORPUS / name
        for channel in ([None] if path.name.startswith("real_adc") else [0, 1]):
            rate, pcm = wav(path, channel)
            for variant in ["slot", "normal", "normal-tail", "deep-tail"]:
                if variant == "slot":
                    args = ["ft8", rate]
                    data = pcm[: 30 * rate]
                else:
                    args = ["replay", 3840, "-", variant.split("-")[0], "ft8", rate]
                    data = pcm + (bytes(rate * 6) if variant.endswith("-tail") else b"")
                executable = BASELINE if variant == "slot" else REPLAY
                result, elapsed = decode(executable, args, data)
                own.append({
                    "fixture": path.name, "sha256": digest(path), "variant": variant, "rate": rate,
                    "channel": channel, "elapsed_ms": elapsed, "returncode": result.returncode,
                    "stderr": result.stderr.decode(errors="replace").strip(),
                    "messages": list(csv.DictReader(io.StringIO(result.stdout.decode()), delimiter="\t")),
                })
    rate, pcm = wav(paths_for_mode("ft8")[0])
    reset_input = pcm + pcm
    reset_sample = len(pcm) // 2
    reset, _ = decode(REPLAY, ["replay", 383, reset_sample, "normal", "ft8", rate], reset_input)
    epochs = [x["epoch"] for x in csv.DictReader(io.StringIO(reset.stdout.decode()), delimiter="\t")]
    return rows, own, {"gap_sample": reset_sample, "returncode": reset.returncode, "epochs": dict(collections.Counter(epochs))}


def summarize(rows):
    reports = []
    for (mode, variant), group in sorted(bucket(rows, lambda r: (r["mode"], r["variant"])).items()):
        elapsed = sorted(item["elapsed_ms"] for item in group)
        reports.append({
            "mode": mode, "variant": variant, "files": len(group),
            "failures": sum(item["returncode"] != 0 for item in group),
            "messages": sum(len(item["messages"]) for item in group),
            "ref_expected": sum(item["expected"] or 0 for item in group),
            "ref_matched": sum(item["matched"] or 0 for item in group),
            "elapsed_p50_ms": statistics.median(elapsed),
            "elapsed_p95_ms": elapsed[math.ceil(0.95 * len(elapsed)) - 1],
            "elapsed_max_ms": elapsed[-1],
        })
    return reports


def bucket(items, key):
    result = collections.defaultdict(list)
    for item in items:
        result[key(item)].append(item)
    return result


def run_ft():
    own_truth = read_truth(CORPUS / "FT2" / "ft2_onair_0.5h.zip", "ft2_periods_truth.tsv", "ft2")
    mixed_zip = CORPUS / "FT_mixed" / "crowded_band.zip"
    tasks = []
    for mode in FT_LIMIT:
        for path in paths_for_mode(mode):
            tasks.extend((path, mode, profile, own_truth[path.name] if mode == "ft2" else None)
                         for profile in ("slot", "normal"))
    for path in sorted((CORPUS / "FT_mixed").rglob("*.wav")):
        mode = path.name.split("_")[0]
        truth = read_truth(mixed_zip, path.stem.rsplit("_", 1)[0] + "_truth.tsv", mode)[""]
        tasks.extend((path, mode, profile, truth) for profile in ("slot", "fast", "normal", "deep"))
    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
        results = list(pool.map(ft_run, tasks))
    grouped = bucket(results, lambda row: "mixed" if row["fixture"].startswith("FT_mixed") else "periods")
    diagnostics, own, gap = ft_diagnostics()
    (OUT / "ft-results.json").write_text(json.dumps(results, indent=2), encoding="utf-8")
    (OUT / "ft-diagnostics.json").write_text(json.dumps({"blocks": diagnostics, "own": own, "gap": gap}, indent=2),
                                            encoding="utf-8")
    summary = {name: summarize(group) for name, group in grouped.items()}
    summary["chunk_checks"] = {"total": len(diagnostics), "exact": sum(x["exact_match"] for x in diagnostics)}
    summary["gap"] = gap
    summary["own"] = [
        {**{k: row[k] for k in ("fixture", "channel", "variant", "returncode")}, "n": len(row["messages"])}
        for row in own
    ]
    (OUT / "ft-summary.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
    print(json.dumps(summary, indent=2))


def run_auto_deep():
    oracle = read_truth(CORPUS / "FT2" / "ft2_onair_0.5h.zip", "ft2_periods_truth.tsv", "ft2")
    mixed = CORPUS / "FT_mixed"
    tasks = []
    for mode in FT_LIMIT:
        for path in paths_for_mode(mode):
            tasks.extend((path, mode, depth + "+tail", oracle[path.name] if mode == "ft2" else None)
                         for depth in ("normal", "auto-deep"))
    for path in sorted(mixed.rglob("*.wav")):
        mode = path.name.split("_")[0]
        truth = read_truth(mixed / "crowded_band.zip", path.stem.rsplit("_", 1)[0] + "_truth.tsv", mode)[""]
        tasks.extend((path, mode, depth + "+tail", truth) for depth in ("normal", "auto-deep"))
    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
        rows = list(pool.map(ft_run, tasks))
    summary = {name: summarize(group) for name, group in
               bucket(rows, lambda row: "mixed" if row["fixture"].startswith("FT_mixed") else "periods").items()}
    (OUT / "auto-deep-results.json").write_text(json.dumps(rows, indent=2), encoding="utf-8")
    (OUT / "auto-deep-summary.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
    print(json.dumps(summary, indent=2))
    if any(row["returncode"] for row in rows):
        raise SystemExit("One or more FT trials failed")


def convert(ffmpeg, path, seconds, channel=0):
    args = [ffmpeg, "-nostdin", "-v", "error", "-i", str(path)]
    if seconds:
        args += ["-t", str(seconds)]
    args += ["-af", f"pan=mono|c0=c{channel}", "-ar", "12000", "-acodec", "pcm_s16le", "-f", "s16le", "-"]
    return subprocess.run(args, capture_output=True, timeout=120, check=True).stdout


def audio_cases():
    yield "CW/last_500khz_cw.wav", "cw", [0, 0], 60
    for p in sorted((CORPUS / "DTMF").glob("*.wav")):
        yield p.relative_to(CORPUS).as_posix(), "dtmf", [], None
    for p in sorted((CORPUS / "NAVTEX").glob("*.wav")):
        yield p.relative_to(CORPUS).as_posix(), "navtex", [1085, 915], None
    for rate in (31, 63, 125):
        yield f"PSK{rate}/dog{rate}.wav", f"psk{rate}", [1000], None
    for p in sorted((CORPUS / "RTTY").glob("*.wav")):
        yield p.relative_to(CORPUS).as_posix(), "rtty", [2125, 2295, 45.454545, 30], 60
    yield "RTTY_DWD/rtty_lw_50_85.wav", "rtty", [1315, 1400, 50, 25], None
    yield "RTTY_DWD/rtty_sw_50_450.wav", "rtty", [1130, 1580, 50, 25], None
    for p in sorted((CORPUS / "SSTV").rglob("*.wav")):
        yield p.relative_to(CORPUS).as_posix(), "sstv", [], None
    for p in sorted((CORPUS / "WEFAX").glob("*.wav")):
        yield p.relative_to(CORPUS).as_posix(), "wefax", [120, 576, 0, 0, int(p.name != "hffax.wav"), 0], None


def audio_run(ffmpeg, case, index):
    relative, mode, args, seconds = case
    path = CORPUS / relative
    pcm = convert(ffmpeg, path, seconds)
    results = []
    profiles = (("slot", 0), ("normal", 1500 if mode in {"sstv", "wefax"} else 3840), ("small-block", 383))
    for profile, block in profiles:
        command = ([mode, 12000] if not block else ["replay", block, "-", "normal", mode, 12000]) + args
        if not block and mode == "sstv" and len(pcm) > 2 * 12000 * SLOT_SSTV_SECONDS:
            continue
        if not block and mode == "navtex" and len(pcm) > 2 * 12000 * 120:
            continue
        result, elapsed = decode(BASELINE if not block else REPLAY, command, pcm)
        row = {
            "fixture": relative, "sha256": digest(path), "mode": mode, "variant": profile,
            "args": args, "input_samples": len(pcm) // 2, "elapsed_ms": elapsed,
            "returncode": result.returncode, "stderr": result.stderr.decode(errors="replace").strip(),
            "output_sha256": hashlib.sha256(result.stdout).hexdigest(),
        }
        if mode in {"sstv", "wefax"}:
            header = re.match(rb"P[56]\n(\d+) (\d+)\n255\n", result.stdout)
            row["dimensions"] = [int(x) for x in header.groups()] if header else None
            if header and profile != "small-block":
                suffix = "ppm" if mode == "sstv" else "pgm"
                (OUT / "rasters" / f"{index:02d}-{profile}.{suffix}").write_bytes(result.stdout)
        else:
            row["text"] = result.stdout.decode(errors="replace")
        results.append(row)
    return results


def run_audio(ffmpeg):
    (OUT / "rasters").mkdir(exist_ok=True)
    with concurrent.futures.ThreadPoolExecutor(max_workers=3) as pool:
        futures = [pool.submit(audio_run, ffmpeg, case, index) for index, case in enumerate(audio_cases())]
        results = [item for future in futures for item in future.result()]
    (OUT / "audio-results.json").write_text(json.dumps(results, indent=2), encoding="utf-8")
    for relative, group in sorted(bucket(results, lambda row: row["fixture"]).items()):
        report = " | ".join(f"{r['variant']}: {r['dimensions'] if 'dimensions' in r else repr(r['text'][:36])}"
                            + (f" ({r['stderr'][:100]})" if r['stderr'] else "") for r in group[:2])
        normal, small = group[-2:]
        print(relative, report, "exact_blocks:", normal["output_sha256"] == small["output_sha256"])


def fax_stop_trials():
    rate = 12000
    trials = []
    for stop_hz in (450, 300, 455):
        pcm = array.array("h")
        phase = 0.0
        for index in range(rate * 9):
            seconds = index / rate
            if seconds < 4:
                frequency = 1500 + 800 * ((2 * seconds) % 1)
            else:
                frequency = 2300 if (seconds * stop_hz) % 1 < 0.5 else 1500
            phase = (phase + 2 * math.pi * frequency / rate) % (2 * math.pi)
            pcm.append(round(15000 * math.sin(phase)))
        result, _ = decode(REPLAY, ["replay", 1500, "-", "normal", "wefax", rate, 120, 576, 0, 0, 0, 0],
                           pcm16le(pcm))
        match = re.search(rb"rows=(\d+) missing=(\d+) partial=(\d+)", result.stderr)
        if result.returncode or not match:
            raise SystemExit(f"APT trial {stop_hz} Hz failed: {result.stderr!r}")
        rows, missing, partial = map(int, match.groups())
        row = {"stop_hz": stop_hz, "rows": rows, "missing": missing, "partial": bool(partial)}
        if apt := re.search(rb"apt_stop=(\d+)", result.stderr):
            row["apt_stop"] = bool(int(apt[1]))
            expected_stop = stop_hz in (450, 455)
            if row["apt_stop"] != expected_stop or (expected_stop and rows != 8):
                raise SystemExit(f"Unexpected WEFAX stop result: {row}")
        trials.append(row)
    (OUT / "wefax-stop.json").write_text(json.dumps(trials, indent=2), encoding="utf-8")
    print(json.dumps(trials, indent=2))


def run_supplemental(ffmpeg):
    ft4 = paths_for_mode("ft4")
    mixed_dir = CORPUS / "FT_mixed"
    mixed = sorted(mixed_dir.rglob("ft4_*.wav"))
    tasks = [(p, "ft4", "normal+tail", None) for p in ft4]
    for path in mixed:
        truth = read_truth(mixed_dir / "crowded_band.zip",
                           path.stem.rsplit("_", 1)[0] + "_truth.tsv", "ft4")[""]
        tasks.extend((path, "ft4", depth + "+tail", truth) for depth in ("fast", "normal", "deep"))
    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
        results = list(pool.map(ft_run, tasks))
    lengths = collections.Counter()
    for p in ft4:
        with wave.open(str(p), "rb") as source:
            lengths[source.getnframes()] += 1
    print("ft4 period sample counts:", dict(lengths))
    tail = {
        "ft4_input_lengths": dict(lengths),
        "periods_with_tail": summarize(results[:len(ft4)]),
        "mixed_with_tail": summarize(results[len(ft4):]),
        "ft4_rows": results,
    }

    psk = CORPUS / "PSK125" / "dog125.wav"
    psk_pcm = convert(ffmpeg, psk, None)
    trial = []
    for name, pcm in [("original", psk_pcm), ("tail_2s", psk_pcm + bytes(2 * 12000 * 2)),
                      ("tail_5s", psk_pcm + bytes(5 * 12000 * 2))]:
        r, _ = decode(REPLAY, ["replay", 3840, "-", "normal", "psk125", 12000, 1000], pcm)
        trial.append({"fixture": "PSK125/dog125.wav", "trial": name, "text": r.stdout.decode(), "rc": r.returncode})
    for format_name, vis in (("Robot_36", 8), ("Martin_M1", 44), ("Scottie_S2", 56)):
        file = next((CORPUS / "SSTV" / format_name).glob("testcard_sample*.wav"))
        audio = convert(ffmpeg, file, None)
        offset = 10 * 12000 * 2
        fields = (
            ("mid_frame_auto", audio[offset:], "-", "auto"),
            ("mid_frame_manual", audio[offset:], "-", vis),
            ("continuous_1s_silence", audio[:offset] + bytes(2 * 12000) + audio[offset+2*12000:], "-", "off"),
            ("epoch_reset", audio, offset // 2, "off"),
        )
        for name, pcm, gap, selection in fields:
            r, _ = decode(REPLAY, ["replay", 1500, gap, "normal", "sstv", 12000, selection], pcm)
            trial.append({"fixture": format_name, "trial": name, "rc": r.returncode,
                          "result": r.stderr.decode().strip()})

    tail["trials"] = trial
    (OUT / "supplemental-results.json").write_text(json.dumps(tail, indent=2), encoding="utf-8")
    print(json.dumps({key: value for key, value in tail.items() if key != "ft4_rows"}, indent=2))


def run_wspr():
    fixture = CORPUS / "WSPR" / "150426_0918.wav"
    rate, pcm = wav(fixture)
    # Audio frequencies from the independent wsprd report linked in DSP_REFERENCE.md.
    reference = {
        "ND6P DM04 30": 1446.3, "W5BIT EL09 17": 1460.4, "G8VDQ IO91 37": 1465.2,
        "WD4LHT EL89 30": 1489.1, "NM7J DM26 30": 1502.8, "KI7CI DM09 37": 1517.4,
        "DJ6OL JO52 37": 1529.8, "W3HH EL89 30": 1586.8, "W3BI FN20 30": 1594.4,
    }

    def replay(audio, block=1500, gap="-"):
        result, elapsed = decode(REPLAY, ["replay", block, gap, "normal", "wspr", rate], audio)
        if result.returncode:
            raise SystemExit(result.stderr.decode(errors="replace"))
        rows = list(csv.DictReader(io.StringIO(result.stdout.decode("ascii")), delimiter="\t"))
        for row in rows:
            expected = reference.get(row["message"])
            if expected is None or abs(float(row["audio_hz"]) - expected) > .6:
                raise SystemExit(f"Unmatched WSPR result: {row}")
        return rows, elapsed

    shift = round(4.7 * rate) * 2
    random_samples = random.Random(3107)
    noise = pcm16le(array.array("h", (round(random_samples.gauss(0, 2100)) for _ in range(120 * rate))))
    cases = (
        ("original", pcm, "-", 6),
        ("shifted_4.7s", bytes(shift) + pcm[:-shift], "-", 7),
        ("two_slots", pcm + pcm, "-", 12),
        ("new_epoch", pcm[:180 * rate] + pcm, 90 * rate, 6),
        ("noise", noise, "-", 0),
    )
    report = {}
    for label, audio, gap, minimum in cases:
        rows, elapsed = replay(audio, gap=gap)
        if len(rows) < minimum or (label == "noise" and rows):
            raise SystemExit(f"Unexpected WSPR result count for {label}: {len(rows)}")
        if label == "new_epoch" and any(row["epoch"] != "1" for row in rows):
            raise SystemExit("WSPR result crossed the input gap")
        if label == "two_slots":
            first = sum(float(row["stream_offset_s"]) < 120 for row in rows)
            if first < 6 or len(rows) - first < 6:
                raise SystemExit("WSPR did not decode both continuous slots")
        if label in ("original", "shifted_4.7s") and replay(audio, block=383)[0] != rows:
            raise SystemExit(f"WSPR block length changed the results for {label}")
        report[label] = {"elapsed_ms": elapsed, "results": rows}
        print(f"WSPR {label}: {len(rows)} messages ({elapsed:.1f} ms)")
    (OUT / "wspr-results.json").write_text(json.dumps(report, indent=2), encoding="utf-8")


def run_r7a(ffmpeg):
    psk125 = CORPUS / "PSK125" / "dog125.wav"
    # Double the symbol rate of the known PSK125 waveform and restore its 1 kHz carrier.
    psk250 = subprocess.run(
        [ffmpeg, "-nostdin", "-v", "error", "-i", psk125, "-af",
         "pan=mono|c0=c0,aresample=12000,asetrate=24000,aresample=12000,afreqshift=shift=-1000",
         "-acodec", "pcm_s16le", "-f", "s16le", "-"],
        capture_output=True, check=True, timeout=30,
    ).stdout
    phrase = b"The Quick Brown Fox Jumped Over The Lazy Dog 1234567890 Times!"
    tests = []
    for block, tone in ((383, 1000), (1500, 1000), (4096, 1000), (1500, 915), (1500, 1085)):
        result, elapsed = decode(REPLAY, ["replay", block, "-", "normal", "psk250", 12000, tone], psk250)
        if result.returncode or result.stdout != phrase:
            raise SystemExit(f"Unexpected PSK250 text with tone {tone} and block {block}: {result.stdout!r}")
        tests.append(dict(block=block, tone_hz=tone, characters=len(result.stdout), elapsed_ms=elapsed))

    rate = 12000
    columns = (0, 0b0011110, 0b0100100, 0b0001000, 0b1111110, 0, 0b0110000, 0b1010100, 0b0011110, 0) * 5
    expected = [bool(col & (1 << (row // 2))) for col in columns for row in range(14)]
    bits = [False] * 67 + expected + [False] * 35
    samples = array.array("h")
    for i in range(math.ceil(len(bits) * rate / 245)):
        key = bits[i * 245 // rate]
        samples.append(round(7000 * math.sin(math.tau * 1000 * i / rate)) if key else 0)
    audio = pcm16le(samples)
    raster = None
    for block in (383, 1500, 4096):
        result, _ = decode(REPLAY, ["replay", block, "-", "normal", "feld-hell", rate, 1000], audio)
        if result.returncode or (raster is not None and result.stdout != raster):
            raise SystemExit(f"Feld Hell output changed with block {block}")
        raster = result.stdout
    _, dimensions, _, pixels = raster.split(b"\n", 3)
    width, height = map(int, dimensions.split())
    if height != 28 or len(pixels) != width * height or pixels[:14 * width] != pixels[14 * width:]:
        raise SystemExit("Feld Hell double raster has unexpected dimensions or content")
    received = [pixels[x + row * width] < 150 for x in range(width) for row in range(13, -1, -1)]
    errors = min(sum(a != b for a, b in zip(expected, received[offset:])) for offset in range(64, 71))
    if errors:
        raise SystemExit(f"Feld Hell known raster has {errors} pixel errors")
    (OUT / "r7a-results.json").write_text(json.dumps({
        "psk250": tests, "feld_hell": {"pixels": len(expected), "errors": errors},
    }, indent=2), encoding="utf-8")
    print(f"R7a: {len(tests)} PSK250 trials and {len(expected)} Feld Hell pixels match")


def run_packet():
    rate = 12000
    flag = [0, 1, 1, 1, 1, 1, 1, 0]

    def reverse(value, width):
        return int(f"{value:0{width}b}"[::-1], 2)

    def fcs(data):
        value = binascii.crc_hqx(bytes(reverse(byte, 8) for byte in data), 0xffff)
        return (reverse(value, 16) ^ 0xffff).to_bytes(2, "little")

    def address(call, flags):
        return bytes(ord(char) << 1 for char in call.ljust(6)) + bytes((flags,))

    def packet(data, preamble=12, tail=3, damaged=False):
        check = fcs(data)
        if damaged:
            check = bytes((check[0] ^ 0x80, check[1]))
        bits = flag * preamble
        ones = 0
        for byte in data + check:
            for shift in range(8):
                bit = (byte >> shift) & 1
                bits.append(bit)
                ones = ones + 1 if bit else 0
                if ones == 5:
                    bits.append(0)
                    ones = 0
        return bits + flag * tail

    def audio(bits):
        pcm = array.array("h", [0] * 267)
        phase = 0.0
        mark = True
        for bit in bits:
            if not bit:
                mark = not mark
            step = math.tau * (1200 if mark else 2200) / rate
            for _ in range(rate // 1200):
                phase += step
                pcm.append(round(6500 * math.sin(phase)))
        pcm.extend([0] * 300)
        return pcm16le(pcm)

    def replay(samples, block, gap):
        result, elapsed = decode(REPLAY, ["replay", block, gap, "normal", "packet1200", rate], samples)
        if result.returncode:
            raise SystemExit(result.stderr.decode(errors="replace"))
        rows = list(csv.DictReader(io.StringIO(result.stdout.decode("ascii")), delimiter="\t"))
        stats = {key: int(value) for key, value in re.findall(rb"(\w+)=(\d+)", result.stderr)}
        return rows, stats, elapsed

    if fcs(b"123456789") != bytes.fromhex("6e90"):
        raise SystemExit("AX.25 FCS fixture generator failed the check vector")
    header = address("APRS", 0x60) + address("N0CALL", 0x6e) + address("WIDE1", 0xe3) + b"\x03\xf0"
    first = header + b"!4903.50N/07201.75W>HELLO"
    second = header + b">status\x09\xff\\<>\x0d"
    a = "N0CALL-7>APRS,WIDE1-1*:!4903.50N/07201.75W>HELLO"
    b = r"N0CALL-7>APRS,WIDE1-1*:>status\x09\xFF\\<>\x0D"
    cases = (
        ("shared_flag", audio(packet(first, tail=1) + packet(second, preamble=0)), "-", (a, b)),
        ("bad_fcs_then_good", audio(packet(first, damaged=True) + packet(second)), "-", (b,)),
        ("missing_flag", audio(packet(first, tail=0)), "-", ()),
        ("abort_then_good", audio(packet(first, tail=0) + [1] * 9 + packet(second)), "-", (b,)),
        ("repeated_payload", audio(packet(first) + packet(first)), "-", (a, a)),
        ("input_gap", audio(packet(first))[:6000] + audio(packet(second)), 3000, (b,)),
        ("silence", bytes(rate * 2), "-", ()),
    )
    report = {}
    for label, samples, gap, expected in cases:
        rows, stats, elapsed = replay(samples, 480, gap)
        if tuple(row["frame"] for row in rows) != expected or stats[b"frames"] != len(expected):
            raise SystemExit(f"Unexpected Packet/APRS frames for {label}: {rows}")
        if label == "bad_fcs_then_good" and not stats[b"bad_fcs_candidates"]:
            raise SystemExit("The damaged Packet/APRS frame did not reach the FCS check")
        if label == "input_gap" and any(row["epoch"] != "1" for row in rows):
            raise SystemExit("Packet/APRS decoded across the input gap")
        for block in (1, 383, 1500, 4096):
            if replay(samples, block, gap)[:2] != (rows, stats):
                raise SystemExit(f"Packet/APRS result changed with block {block} for {label}")
        report[label] = {"results": rows, "elapsed_ms": elapsed,
                         "stats": {key.decode("ascii"): value for key, value in stats.items()}}
    (OUT / "packet-results.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(f"Packet/APRS: {len(cases)} cases match across five block lengths")


def run_r7(reference):
    phrase = "HELLO WORLD DE ATS MINI"
    fixtures = [
        *((mode, f"{mode}-known.wav", 1500, ("HELLO WORLD",)) for mode in ("js8", "js8-slow", "js8-fast", "js8-40")),
        ("jt9", "jt9-guide.wav", 1500, ("G0XYZ K1ABC FN42",)),
        ("jt9", "jt9-130418.wav", 1500, ("K1JT N5KDV EM41", "G7CNF N4HFA EL89", "JA1KAU PD0JAC -23")),
        ("jt65a", "jt65-guide-12k.wav", 1500, ("G0XYZ K1ABC FN42",)),
        ("jt65a", "jt65-reference-12k.wav", 1500, ("HELLO WORLD",)),
        ("jt65b", "jt65b-guide-12k.wav", 1500, ("G0XYZ K1ABC FN42",)),
        ("fst4", "fst4-210115.wav", 1500, ("CQ K9KFR EN71",)),
        ("fst4w", "fst4w-reference.wav", 1500, ("K1ABC FN42 30",)),
        ("mfsk16", "mfsk16-reference.wav", 1500, (phrase,)),
        ("olivia", "bartg-olivia-12k.wav", 1697, ("LUCK QSO NUMBER",)),
        ("domino11", "bartg-dominoex-12k.wav", 1626, ("CQ CQ CQ DE...GU0SUP",)),
        ("domino16", "domino16-reference.wav", 1500, (phrase,)),
        ("mt63-1000s", "bartg-mt63-12k.wav", 1006, ("64 BPSK tones, 10 baud", "CQ CQ CQ de EA2BAJ")),
        ("mt63-1000l", "mt63-long-reference.wav", 1000, (phrase,)),
        ("jtty", "260807_134110.wav", 1500, ("RAN A", "GHT O", "ECODE", "S!")),
    ]
    report = []
    for mode, name, center, expected in fixtures:
        fixture = reference / name
        rate, samples = wav(fixture)
        outputs = []
        for block in (383, 1500, 3840):
            result, _ = decode(REPLAY, ["replay", block, "-", "normal", mode, rate, center], samples)
            if result.returncode:
                raise SystemExit(result.stderr.decode(errors="replace"))
            outputs.append(result.stdout.decode("ascii"))
        if outputs[0] != outputs[1] or outputs[0] != outputs[2]:
            raise SystemExit(f"R7 block length changed the result for {mode} on {name}")
        if any(text not in outputs[0] for text in expected):
            raise SystemExit(f"R7 expected text missing for {mode} on {name}: {outputs[0]}")
        silent, _ = decode(REPLAY, ["replay", 3840, "-", "normal", mode, rate, center], bytes(len(samples)))
        if silent.returncode or silent.stdout.rstrip().count(b"\n") or (
                silent.stdout and not silent.stdout.startswith(b"epoch\t")):
            raise SystemExit(f"R7 silence produced a result for {mode}")
        report.append({"mode": mode, "fixture": name, "sha256": digest(fixture), "center_hz": center,
                       "expected": expected, "output": outputs[0]})
    (OUT / "r7-results.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(f"R7: {len(report)} reference replays match across three block lengths")


CW_RATE = 12000
CW_CODES = dict(zip("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,?/-=@",
                    ".- -... -.-. -.. . ..-. --. .... .. .--- -.- .-.. -- -. --- .--. --.- .-. ... - ..- ...- .-- -..- -.-- --.. ----- .---- ..--- ...-- ....- ..... -.... --... ---.. ----. .-.-.- --..-- ..--.. -..-. -....- -...- .--.-.".split()))


def synth_cw(text, wpm, hz=613, *, seed=0, amplitude=7000, jitter=0, spacing=1,
             noise_db=None, drift=0, fade=0, neighbor=0, neighbor_ratio=0, ppm=0,
             dropout=0):
    """Generate an independent keyed oscillator and the true end of each character."""
    rng = random.Random(seed)
    clock = 1 + ppm * 1e-6
    dot = CW_RATE * 1.2 / wpm * clock
    states = bytearray(round(.1 * CW_RATE))
    edges = []
    marks = []

    def interval(units, keyed):
        length = round(dot * units * (1 + jitter * rng.uniform(-1, 1)))
        if keyed:
            marks.append((len(states), length))
        states.extend(bytes([keyed]) * length)

    words = text.split()
    for wi, word in enumerate(words):
        for ci, letter in enumerate(word):
            for ei, element in enumerate(CW_CODES[letter]):
                if ei:
                    interval(1, 0)
                interval(1 if element == "." else 3, 1)
            edges.append(len(states))
            if ci + 1 < len(word):
                interval(3 * spacing, 0)
        if wi + 1 < len(words):
            interval(7 * spacing, 0)
    states.extend(bytes(max(round(9 * dot), CW_RATE // 2)))
    if dropout:
        width = round(dot * dropout)
        for start, length in marks[6::13]:
            cut = max(start, start + (length - width) // 2)
            end = min(cut + width, len(states))
            states[cut:end] = bytes(end - cut)
    noise = amplitude / math.sqrt(2) * 10 ** (-noise_db / 20) if noise_db is not None else 0
    samples = array.array("h")
    for i, keyed in enumerate(states):
        t = i / (CW_RATE * clock)
        scale = 1 - fade * (1 + math.sin(2 * math.pi * .78 * t)) / 2
        value = amplitude * keyed * scale * math.sin(2 * math.pi * (hz * t + .5 * drift * t * t))
        value += amplitude * neighbor_ratio * math.sin(2 * math.pi * neighbor * t)
        if noise:
            value += rng.gauss(0, noise)
        samples.append(round(min(32767, max(-32768, value))))
    return pcm16le(samples), edges


def cw_edits(expected, actual):
    row = list(range(len(actual) + 1))
    for i, lhs in enumerate(expected, 1):
        next_row = [i]
        for j, rhs in enumerate(actual, 1):
            next_row.append(min(row[j] + 1, next_row[-1] + 1, row[j - 1] + (lhs != rhs)))
        row = next_row
    return row[-1]


def run_cw(ffmpeg, reference, radio_pcm, rtty_pcm, wide=False):
    target = "CQ CQ EE 555 SOS 00"
    rows = []
    failures = []

    def trial(name, pcm, expected=None, *, tone=0, speed=0, edges=(), gap="-", required=False,
              reference_limit=None):
        args = ["replay", 1200, gap, "normal"]
        common = [CW_RATE, tone, speed]
        old_mode = "cw-window" if REPLAY == BASELINE else "cw"
        baseline, old_ms = decode(BASELINE, [*args, old_mode, *common], pcm)
        live_args = [*args, "cw-wide", *common, 2700] if wide else [*args, "cw-events", *common]
        live, new_ms = decode(REPLAY, live_args, pcm)
        if baseline.returncode or live.returncode:
            raise RuntimeError(f"{name}: {baseline.stderr!r} {live.stderr!r}")
        events = [line.split("\t") for line in live.stdout.decode().splitlines()]
        new_text = "".join(chr(int(event[3])) for event in events)
        old_text = baseline.stdout.decode()
        row = dict(name=name, samples=len(pcm) // 2, sha256=hashlib.sha256(pcm).hexdigest(),
                   tone=tone, speed=speed, expected=expected, baseline=old_text, live=new_text,
                   baseline_ms=old_ms, live_ms=new_ms, decoder_status=live.stderr.decode().strip())
        if expected is not None:
            for label, value in (("baseline", old_text), ("live", new_text)):
                comparison = value[:reference_limit] if reference_limit else value
                row[label + "_edits"] = cw_edits(expected, comparison)
                row[label + "_edits_no_space"] = cw_edits(expected.replace(" ", ""), comparison.replace(" ", ""))
                if not expected:
                    row[label + "_false_confirmed"] = len(comparison.replace(" ", ""))
            if required and expected != new_text:
                failures.append(name)
        if edges and new_text == expected:
            letters = [event for event in events if int(event[3]) != ord(" ")]
            latencies = sorted((int(event[2]) - boundary) * 1000 / CW_RATE
                               for event, boundary in zip(letters, edges, strict=True))
            row["latency_ms"] = dict(p50=statistics.median(latencies), p95=latencies[math.ceil(.95 * len(latencies))-1],
                                     max=latencies[-1])
        rows.append(row)
        return live.stdout

    for speed in (5, 12, 20, 30, 40, 60):
        pcm, edges = synth_cw(target, speed)
        trial(f"clean-{speed}-manual", pcm, target, tone=613, speed=speed, edges=edges, required=True)
        trial(f"clean-{speed}-auto", pcm, target, edges=edges, required=True)
    for hz in (300, 450, 600, 750, 900, 1200):
        pcm, edges = synth_cw(target, 20, hz)
        trial(f"tone-{hz}", pcm, target, edges=edges)
    full = "ABCDEFGHIJKLMNOPQRSTUVWXYZ 0123456789 .,?/-=@"
    pcm, edges = synth_cw(full, 20)
    trial("all-symbols", pcm, full, edges=edges, required=True)
    for jitter, spacing in ((.1, 1), (.2, 1), (0, 3), (.1, 3)):
        pcm, edges = synth_cw(target, 20, jitter=jitter, spacing=spacing, seed=3)
        trial(f"timing-{jitter}-{spacing}", pcm, target, edges=edges, required=not jitter)
    for speed in (12, 20):
        first, _ = synth_cw(target, speed)
        second, _ = synth_cw(target, 25 if speed == 12 else 40)
        trial(f"speed-shift-{speed}", first + second + bytes(CW_RATE * 12) + first,
              " ".join([target] * 3))
    for drift in (-10, -5, -1, 1, 5, 10):
        pcm, edges = synth_cw(target, 20, hz=750, drift=drift)
        trial(f"drift-{drift}", pcm, target, edges=edges)
    for detune in (-100, -50, -20, 20, 50, 100):
        pcm, edges = synth_cw(target, 20, hz=750 + detune)
        trial(f"detune-{detune}", pcm, target, edges=edges)
    for ppm in (-1500, -500, -100, 100, 500, 1500):
        pcm, edges = synth_cw(target, 20, hz=750, ppm=ppm)
        trial(f"sample-clock-{ppm}", pcm, target, edges=edges)
    for seed in range(10):
        for snr in (10, 0, -5, -10, -15):
            pcm, _ = synth_cw(target, 20, seed=seed, noise_db=snr)
            trial(f"awgn-{snr}-{seed}", pcm, target)
        pcm, _ = synth_cw(target, 20, seed=seed, noise_db=0, fade=.86)
        trial(f"fading-{seed}", pcm, target)
    for length in (.1, .25, .5, 1, 2, 3):
        pcm, _ = synth_cw(target, 20, dropout=length)
        trial(f"dropout-{length}", pcm, target)
    for offset in (-200, -100, -50, -30, 30, 50, 100, 200):
        for db in (-6, 0, 6, 12):
            pcm, _ = synth_cw(target, 20, neighbor=613 + offset, neighbor_ratio=10 ** (db / 20))
            trial(f"neighbor-{offset}-{db}", pcm, target, required=abs(offset) == 100 and db == 6)
    first, _ = synth_cw(target, 20)
    second, _ = synth_cw("SOS 555", 24, hz=713, amplitude=3000)
    a, b = array.array("h", first), array.array("h", second)
    for i, value in enumerate(b[:len(a)]):
        a[i] += value
    trial("two-keyed-tones", pcm16le(a), target)
    for amplitude in (30, 150, 3000, 25000, 48000):
        pcm, _ = synth_cw(target, 20, amplitude=amplitude)
        trial(f"level-{amplitude}", pcm, target)
    colored = array.array("h")
    rng = random.Random(42)
    sample = 0.0
    for _ in range(6 * CW_RATE):
        sample = .85 * sample + rng.gauss(0, 1300)
        colored.append(round(sample))
    for name, pcm in (
        ("silence", bytes(CW_RATE * 12)),
        ("dc", pcm16le(array.array("h", [4000]) * (CW_RATE * 6))),
        ("noise", synth_cw("", 5, noise_db=0, seed=19)[0] * 4),
        ("colored-noise", pcm16le(colored)),
        ("carrier", synth_cw("", 5, neighbor=650, neighbor_ratio=1)[0] * 4),
        ("impulses", pcm16le(array.array("h", [32767] + [0] * 568) * 100)),
    ):
        trial(name, pcm, "", required=True)
    block_pcm, edges = synth_cw(target, 20)
    reference_events = trial("blocks", block_pcm, target, edges=edges, required=True)
    for block in (1, 17, 60, 127, 383, 480, 1500, 3840):
        mode = ["cw-wide", CW_RATE, 0, 0, 2700] if wide else ["cw-events", CW_RATE, 0, 0]
        reply, _ = decode(REPLAY, ["replay", block, "-", "normal", *mode], block_pcm)
        if reply.returncode or reply.stdout != reference_events:
            failures.append(f"block-{block}")
    incomplete, _ = synth_cw("O", 20)
    prefix = incomplete[:(CW_RATE // 10 + CW_RATE // 12) * 2]
    trial("epoch", prefix + block_pcm, target, gap=len(prefix) // 2, required=True)
    trial("incomplete", prefix, "", tone=613, speed=20, required=True)
    repeated = math.ceil(600 * CW_RATE * 2 / len(block_pcm))
    trial("long", block_pcm * repeated, " ".join([target] * repeated), required=True)
    missing = []
    fixture = CORPUS / "CW" / "last_500khz_cw.wav"
    try:
        converted = radio_pcm.read_bytes() if radio_pcm else subprocess.check_output(
            [ffmpeg, "-v", "error", "-i", str(fixture), "-t", "60", "-ac", "1", "-ar", str(CW_RATE), "-f", "s16le", "-"])
        trial("last_500khz_cw", converted)
    except (OSError, TypeError, subprocess.CalledProcessError) as error:
        missing.append(f"{fixture.name}: {error}")
    if rtty_pcm:
        trial("rtty-dwd-negative", rtty_pcm.read_bytes(), "", required=True)
    else:
        missing.append("RTTY DWD negative: pass --cw-rtty-pcm with the first 20 s of rtty_lw_50_85.wav")
    if reference:
        for speed in (5, 20, 40):
            path = reference / f"w1aw-{speed}.pcm"
            transcript = reference / f"w1aw-{speed}.txt"
            if not path.is_file() or not transcript.is_file():
                missing.append(f"W1AW {speed}: PCM or transcript missing")
                continue
            known = " ".join(transcript.read_text(encoding="utf-8-sig").split())
            limit = {5: 33, 20: 145, 40: 300}[speed]
            trial(f"w1aw-{speed}", path.read_bytes()[:80 * CW_RATE * 2], known[:limit], tone=750,
                  reference_limit=limit)
    else:
        missing.append("W1AW: pass --cw-reference with prepared original-rate 12 kHz PCM and transcripts")
    (OUT / "cw-results.json").write_text(json.dumps({"cases": rows, "failures": failures, "not_run": missing},
                                                   indent=2), encoding="utf-8")
    print(f"CW: {len(rows)} paired cases, {len(failures)} required failures, {len(missing)} unavailable")
    if failures:
        raise SystemExit("CW acceptance failures: " + ", ".join(failures))


def cw_alignment(expected, actual):
    """Map received positions to reference characters using a minimum edit alignment."""
    table = [list(range(len(actual) + 1))]
    for i, lhs in enumerate(expected, 1):
        row = [i]
        for j, rhs in enumerate(actual, 1):
            row.append(min(table[-1][j] + 1, row[-1] + 1, table[-1][j - 1] + (lhs != rhs)))
        table.append(row)
    i, j = len(expected), len(actual)
    aligned = [None] * j
    while i or j:
        if i and j and table[i][j] == table[i - 1][j - 1] + (expected[i - 1] != actual[j - 1]):
            aligned[j - 1] = expected[i - 1]
            i, j = i - 1, j - 1
        elif j and table[i][j] == table[i][j - 1] + 1:
            j -= 1
        else:
            i -= 1
    return aligned


def run_cw_deep(step1, radio_pcm):
    results, failures, faults = [], [], []
    additional_delay = {"certain": [], "uncertain": []}
    target = "CQ CQ EE 555 SOS 00"

    def replay(pcm, depth, *, block=1200, gap="-", fault=None, exe=REPLAY, tone=0, speed=0):
        args = ["replay", block, gap, depth, "cw-events", CW_RATE, tone, speed]
        result, elapsed = decode(exe, args + ([fault] if fault else []), pcm)
        if result.returncode:
            raise RuntimeError(result.stderr.decode(errors="replace"))
        raw = result.stdout.decode()
        events = [line.split("\t") for line in raw.splitlines()]
        match = re.search(r"^cw_deep (.*)$", result.stderr.decode(), re.MULTILINE)
        stats = {key: int(value) for key, value in re.findall(r"(\w+)=(\d+)", match[1])} if match else {}
        return events, "".join(chr(int(event[3])) for event in events), stats, elapsed, raw

    def test(name, pcm, truth, *, unchanged=False, tone=0, speed=0):
        normal, old, _, normal_ms, raw = replay(pcm, "normal", tone=tone, speed=speed)
        deep, new, stats, deep_ms, _ = replay(pcm, "auto-deep", tone=tone, speed=speed)
        if step1 and raw != replay(pcm, "normal", exe=step1, tone=tone, speed=speed)[-1]:
            failures.append(name + ": NORMAL event trace changed against step 1")
        if [x[:2] for x in normal] != [x[:2] for x in deep] or (unchanged and old != new):
            failures.append(name + ": events reordered or protected text changed")
        repaired = [i for i, event in enumerate(deep) if int(event[8])]
        if len(repaired) != stats.get("accepted") or any(not int(normal[i][7]) for i in repaired):
            failures.append(name + ": repair was applied to an event without uncertainty")
        row = dict(name=name, sha256=hashlib.sha256(pcm).hexdigest(), samples=len(pcm) // 2, reference=truth,
                   normal=old, deep=new, normal_ms=normal_ms, deep_ms=deep_ms, **stats)
        if truth is not None:
            expected = cw_alignment(truth, old)
            row.update(normal_edits=cw_edits(truth, old), deep_edits=cw_edits(truth, new),
                       normal_no_space=cw_edits(truth.replace(" ", ""), old.replace(" ", "")),
                       deep_no_space=cw_edits(truth.replace(" ", ""), new.replace(" ", "")),
                       helpful=sum(expected[i] == new[i] and expected[i] != old[i] for i in repaired),
                       harmful=sum(expected[i] == old[i] and expected[i] != new[i] for i in repaired))
        for label, uncertain in (("certain", 0), ("uncertain", 1)):
            holds = sorted((int(b[2]) - int(a[2])) * 1000 / CW_RATE
                           for a, b in zip(normal, deep) if int(a[7]) == uncertain)
            if holds:
                additional_delay[label].extend(holds)
                row[label + "_extra_ms"] = dict(p50=statistics.median(holds),
                                                p95=holds[math.ceil(.95 * len(holds))-1], max=holds[-1])
        results.append(row)
        return deep

    for speed in (5, 12, 20, 40, 60):
        pcm, _ = synth_cw(target, speed)
        test(f"clean-{speed}", pcm, target, unchanged=True)
    for name, pcm in (
        ("silence", bytes(CW_RATE * 12)),
        ("carrier", synth_cw("", 5, neighbor=650, neighbor_ratio=1)[0]),
        ("noise", synth_cw("", 5, noise_db=0, seed=19)[0] * 4),
    ):
        test(name, pcm, "", unchanged=True)
        if results[-1]["normal"] or results[-1]["samples_read"]:
            failures.append(name + ": unnecessary repair work on a negative control")
    for seed in range(40, 50):
        for snr, fade in ((0, .35), (-4, .45), (-7, .2)):
            pcm, _ = synth_cw(target, 20, noise_db=snr, fade=fade, seed=seed)
            test(f"noise-fade-{snr}-{seed}", pcm, target)
    for length in (.1, .25, .4, .5, .7, 1, 2):
        pcm, _ = synth_cw(target, 20, dropout=length)
        test(f"dropout-{length}", pcm, target)
    for ratio in (0.5, 1, 2):
        pcm, _ = synth_cw(target, 20, neighbor=663, neighbor_ratio=ratio)
        test(f"adjacent-50-{ratio}", pcm, target)
    pcm, edges = synth_cw(target, 20)
    removed = pcm[:CW_RATE // 5] + bytes(2 * edges[0] - CW_RATE // 5) + pcm[2 * edges[0]:]
    test("fully-erased-symbol", removed, target, unchanged=True)
    probe, _ = synth_cw(target, 20, dropout=.5)
    deep = test("wrap", bytes(9 * CW_RATE * 2) + probe, target)
    if not results[-1]["samples_read"] or not deep:
        failures.append("wrap: repair did not reread PCM")
    normal = replay(probe, "normal")[1]
    for fault, counter in (("missing", "unavailable"), ("gap", "gaps"), ("stale", "cancelled"),
                           ("overwrite", "overwritten"), ("deadline", "expired"), ("cancel", "cancelled"),
                           ("backlog", "overloaded")):
        data = probe * 12 if fault == "backlog" else probe
        _, decoded, stats, _, _ = replay(data, "auto-deep", fault=fault)
        expected = replay(data, "normal")[1] if fault == "backlog" else normal
        faults.append(dict(name=fault, output=decoded, **stats))
        if decoded != expected or not stats.get(counter) or stats.get("accepted"):
            failures.append(fault + ": missing fault telemetry or original text was changed")
    expected = replay(probe, "auto-deep")[-1]
    for block in (1, 17, 127, 383, 480, 1500, 3840):
        if replay(probe, "auto-deep", block=block)[-1] != expected:
            failures.append(f"block-{block}: repair depended on PCM chunk boundaries")
    old_epoch = replay(probe + pcm, "normal", gap=len(probe) // 2)[1]
    new_epoch = replay(probe + pcm, "auto-deep", gap=len(probe) // 2)[1]
    if old_epoch != new_epoch:
        failures.append("epoch: repair crossed a discontinuity")
    merge_pcm, _ = synth_cw("TE ETEE EEEE ETE TTE EEET EEEE TTET EEEEE", 60, seed=20, jitter=.25,
                         spacing=.83, noise_db=-3)
    merge_normal = replay(merge_pcm, "normal", tone=613, speed=60)[0]
    merge_events, _, merge_stats, _, _ = replay(merge_pcm, "auto-deep", tone=613, speed=60)
    if not merge_stats.get("merged") or [x[:2] for x in merge_events] != [x[:2] for x in merge_normal]:
        failures.append("merge: overlapping jobs did not reuse PCM in order")
    if radio_pcm:
        test("last_500khz_cw", radio_pcm.read_bytes(), None)
    latency = {}
    for label, delays in additional_delay.items():
        if delays:
            ordered = sorted(delays)
            latency[label] = dict(p50=statistics.median(ordered), p95=ordered[math.ceil(.95 * len(ordered)) - 1],
                                  max=ordered[-1], events=len(ordered))
    (OUT / "cw-deep-results.json").write_text(json.dumps({"cases": results, "faults": faults, "merge": merge_stats,
                                                        "failures": failures,
                                                        "extra_latency_ms": latency},
                                                        indent=2), encoding="utf-8")
    print(f"CW AUTO DEEP: {len(results)} paired cases, {len(faults)} history faults, {len(failures)} failures")
    if failures:
        raise SystemExit("CW AUTO DEEP acceptance failures: " + ", ".join(failures))


def run_cw_acquire(rtty_pcm):
    rows, failures = [], []
    length = 4 * CW_RATE * 2

    def trial(name, pcm, expected, require_empty_normal=False, *, preferred=None, tone=0, wpm=0, upper=2700):
        pcm = pcm[:length].ljust(length, b"\0")
        live, _ = decode(REPLAY, ["replay", 1200, "-", "normal", "cw", CW_RATE, 0, 0], pcm)
        result, elapsed = decode(REPLAY, ["cw-acquire", tone, wpm, upper], pcm)
        if live.returncode or result.returncode:
            raise RuntimeError(f"{name}: {live.stderr!r} {result.stderr!r}")
        events = [line.split("\t") for line in result.stdout.decode().splitlines()]
        actual = "".join(chr(int(event[4])) for event in events)
        normal = live.stdout.decode()
        complete = preferred and actual.replace(" ", "") == preferred.replace(" ", "")
        if (actual != expected and not complete) or (require_empty_normal and normal):
            failures.append(name)
        rows.append(dict(name=name, expected=preferred or expected, normal=normal, acquired=actual, ms=elapsed,
                         cer=cw_edits(preferred or expected, actual) / len(preferred or expected)
                         if preferred or expected else None,
                         samples=length // 2, sha256=hashlib.sha256(pcm).hexdigest(),
                         diagnostics=result.stderr.decode().strip()))

    for seed in range(50, 65):
        pcm, _ = synth_cw("CQ TEST K1ABC", 20, 773, seed=seed, noise_db=2, amplitude=12)
        trial(f"low-level-{seed}", pcm, "CQ TEST", require_empty_normal=True)
    for seed in (102, 200):
        pcm, _ = synth_cw("CQ TEST K1ABC", 20, 1077, seed=seed, noise_db=-12, fade=.2)
        trial(f"weak-in-noise-{seed}", pcm, "TEST", require_empty_normal=True, preferred="CQ TEST")

    for hz, seed in ((200, 815), (255, 816), (1460, 817), (2050, 818), (2700, 819)):
        pcm, _ = synth_cw("CQ TEST K1ABC", 20, hz, seed=seed, noise_db=3, amplitude=12)
        trial(f"extended-tone-{hz}", pcm, "CQ TEST", require_empty_normal=True)
    trial("tone-above-filter", pcm, "", require_empty_normal=True, upper=1200)
    for wpm in (40, 50, 60):
        pcm, _ = synth_cw("CQ TEST K1ABC", wpm, 913, seed=932 + wpm, noise_db=3, amplitude=12)
        trial(f"fast-fixed-{wpm}", pcm, "CQ TEST K1ABC", require_empty_normal=True, tone=913, wpm=wpm)
        pcm, _ = synth_cw("CQ TEST K1ABC", wpm, 913, seed=1432 + wpm, noise_db=3, amplitude=12)
        trial(f"fast-auto-{wpm}", pcm, "CQ TEST K1ABC", require_empty_normal=True)
    for text, seed in (("CQ", 905), ("73", 907), ("599", 909)):
        pcm, _ = synth_cw(text, 20, 800, seed=seed, noise_db=8, amplitude=12)
        trial(f"short-{text}", pcm, text, require_empty_normal=True)
    for seed, drift in ((811, -15), (811, 20), (823, -20), (823, 15), (922, -20), (922, 20)):
        pcm, _ = synth_cw("CQ TEST K1ABC", 20, 915, seed=seed, noise_db=-9, amplitude=30, drift=drift)
        trial(f"drift-{seed}-{drift}", pcm, "CQ TEST")

    trial("silence", bytes(length), "")
    for seed in range(3):
        rng = random.Random(301 + seed)
        noise = array.array("h", (round(rng.gauss(0, 2000)) for _ in range(length // 2)))
        carrier = array.array("h", (value + round(2600 * math.sin(math.tau * 720 * i / CW_RATE))
                                    for i, value in enumerate(noise)))
        trial(f"white-noise-{seed}", pcm16le(noise), "")
        trial(f"continuous-carrier-{seed}", pcm16le(carrier), "")
    if rtty_pcm:
        recorded = rtty_pcm.read_bytes()
        for start in range(0, len(recorded) - length + 1, length // 2):
            trial(f"recorded-rtty-{start // 2}", recorded[start:start + length], "")

    (OUT / "cw-acquire-results.json").write_text(json.dumps(rows, indent=2), encoding="utf-8")
    print(f"CW independent acquisition: {len(rows)} cases, {len(failures)} failures")
    if failures:
        raise SystemExit("CW acquisition acceptance failures: " + ", ".join(failures))


def run_cw_acquire_x3(rtty_pcm):
    rows = []
    length = 4 * CW_RATE

    def trial(name, pcm, expected, require_empty_normal=False):
        pcm = pcm[:2 * length].ljust(2 * length, b"\0")
        live, _ = decode(REPLAY, ["replay", 1200, "-", "normal", "cw-wide-x3", CW_RATE, 0, 0, 2700], pcm)
        deep, elapsed = decode(REPLAY, ["cw-acquire-x3", 0, 0], pcm)
        if live.returncode or deep.returncode:
            raise RuntimeError(f"{name}: {live.stderr!r} {deep.stderr!r}")
        channels = {}
        for line in deep.stdout.decode().splitlines():
            first, last, hz, wpm, character, channel, generation = line.split("\t")
            lane = channels.setdefault((channel, generation), dict(text="", audio_hz=float(hz), wpm=float(wpm), end=0))
            if lane["end"] > int(last) or abs(float(hz) - lane["audio_hz"]) > 30:
                raise AssertionError(f"{name}: inconsistent channel identity")
            lane["text"] += chr(int(character))
            lane["end"] = int(last)
        observed = {}
        lanes = list(channels.values())
        for lane in lanes:
            if not expected:
                raise AssertionError(f"{name}: false CW output {lane['text']!r}")
            nearest = min(expected, key=lambda tone: abs(tone - lane["audio_hz"]))
            if abs(nearest - lane["audio_hz"]) > 20 or nearest in observed:
                raise AssertionError(f"{name}: wrong tone or duplicate lane {lane}")
            observed[nearest] = lane["text"]
        rows.append(dict(name=name, expected=expected, observed=observed, normal_events=len(live.stdout.splitlines()),
                         cer=sum(cw_edits(msg, observed.get(hz, "")) for hz, msg in expected.items()) /
                         max(1, sum(map(len, expected.values()))),
                         ms=elapsed, sha256=hashlib.sha256(pcm).hexdigest(),
                         diagnostics=deep.stderr.decode().strip()))
        if expected != observed or (require_empty_normal and live.stdout):
            raise AssertionError(f"{name}: expected {expected!r}, decoded {observed!r}")

    mixtures = (
        ("one", ((1640, 20, "RADIO"),), 2500),
        ("two-low-level", ((440, 20, "CQ TEST"), (735, 20, "HELLO")), 12),
        ("three-clean", ((430, 20, "RADIO"), (755, 23, "MORSE"), (1840, 35, "CQ TEST")), 2500),
        ("three-low-level", ((200, 20, "CQ TEST"), (755, 23, "MORSE"), (2700, 20, "RADIO")), 12),
    )
    for name, lanes, amplitude in mixtures:
        mix = array.array("h", [0]) * length
        for i, (hz, wpm, text) in enumerate(lanes):
            raw, _ = synth_cw(text, wpm, hz, seed=711 + i, amplitude=amplitude)
            samples = array.array("h")
            samples.frombytes(raw)
            if sys.byteorder != "little":
                samples.byteswap()
            offset = 40 * i
            for j, value in enumerate(samples[:length - offset]):
                mix[j + offset] += value
        trial(name, pcm16le(mix), {hz: text for hz, _, text in lanes}, require_empty_normal=amplitude == 12)

    trial("silence", bytes(2 * length), {})
    crossing = array.array("h", [0]) * length
    for i, (hz, wpm, text, drift) in enumerate(((750, 20, "CQ TEST", 22), (905, 23, "MORSE", -22))):
        raw, _ = synth_cw(text, wpm, hz, seed=5211 + i, amplitude=1200, drift=drift, fade=.25)
        samples = array.array("h")
        samples.frombytes(raw)
        if sys.byteorder != "little":
            samples.byteswap()
        offset = 40 * i
        for j, value in enumerate(samples[:length - offset]):
            crossing[j + offset] += value
    # Keep the supported text before the crossing and refuse the other candidate.
    trial("crossing", pcm16le(crossing), {783: "CQ TEST"})
    if rtty_pcm:
        data = rtty_pcm.read_bytes()
        for start in range(0, len(data) - 2 * length + 1, length):
            trial(f"rtty-{start // 2}", data[start:start + 2 * length], {})
    (OUT / "cw-acquire-x3-results.json").write_text(json.dumps(rows, indent=2), encoding="utf-8")
    print(f"CW x3 independent acquisition: {len(rows)} cases")


def main():
    global BASELINE, REPLAY, OUT, SLOT_SSTV_SECONDS
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--decoder", required=True, type=pathlib.Path, help="path to ats-ft8-pcm from CMake")
    parser.add_argument("--slot-decoder", type=pathlib.Path, help="optional older binary for one-shot reference trials")
    parser.add_argument("--out", required=True, type=pathlib.Path, help="directory for reports and rasters")
    parser.add_argument("--suite", choices=("all", "ft", "auto-deep", "audio", "supplemental", "wspr", "r7a", "packet", "r7",
                                            "cw", "cw-deep", "cw-acquire", "cw-acquire-x3"),
                        default="all")
    parser.add_argument("--r7-reference", type=pathlib.Path, help="directory with prepared R7 reference WAV files")
    parser.add_argument("--cw-reference", type=pathlib.Path, help="directory with W1AW 12 kHz PCM and transcripts")
    parser.add_argument("--cw-step1", type=pathlib.Path, help="optional frozen step 1 decoder for event comparison")
    parser.add_argument("--cw-radio-pcm", type=pathlib.Path, help="optional first 60 s of last_500khz_cw.wav as mono PCM16 at 12 kHz")
    parser.add_argument("--cw-rtty-pcm", type=pathlib.Path, help="optional first 20 s of rtty_lw_50_85.wav as mono PCM16 at 12 kHz")
    parser.add_argument("--cw-wide", action="store_true", help="run the CW NORMAL suite with the extended audio passband")
    parser.add_argument("--ffmpeg", default=shutil.which("ffmpeg"), help="FFmpeg path for native-rate audio fixtures")
    args = parser.parse_args()
    BASELINE = (args.slot_decoder or args.decoder).resolve(strict=True)
    REPLAY = args.decoder.resolve(strict=True)
    SLOT_SSTV_SECONDS = 150 if args.slot_decoder else 310
    OUT = args.out.resolve()
    if OUT == CORPUS or OUT.is_relative_to(CORPUS):
        parser.error("keep outputs outside the original WAV corpus")
    needs_ffmpeg = args.suite in ("all", "audio", "supplemental", "r7a")
    if not args.ffmpeg and needs_ffmpeg:
        parser.error("provide FFmpeg to run the audio or supplemental suites")
    if args.suite == "r7" and not args.r7_reference:
        parser.error("--suite r7 requires --r7-reference")
    OUT.mkdir(parents=True, exist_ok=True)
    metadata = {"decoder_sha256": digest(REPLAY), "slot_decoder_sha256": digest(BASELINE), "suite": args.suite}
    if needs_ffmpeg:
        version = subprocess.run([args.ffmpeg, "-version"], capture_output=True, check=True, timeout=10)
        metadata["ffmpeg"] = version.stdout.decode(errors="replace").splitlines()[0]
    (OUT / "replay-run.json").write_text(json.dumps(metadata, indent=2), encoding="utf-8")
    print(json.dumps(metadata), flush=True)
    if args.suite in ("all", "ft"):
        run_ft()
    if args.suite in ("all", "auto-deep"):
        run_auto_deep()
    if args.suite in ("all", "audio"):
        run_audio(args.ffmpeg)
    if args.suite in ("all", "supplemental"):
        run_supplemental(args.ffmpeg)
        fax_stop_trials()
    if args.suite in ("all", "wspr"):
        run_wspr()
    if args.suite in ("all", "r7a"):
        run_r7a(args.ffmpeg)
    if args.suite in ("all", "packet"):
        run_packet()
    if args.suite in ("all", "r7") and args.r7_reference:
        run_r7(args.r7_reference.resolve(strict=True))
    if args.suite in ("all", "cw"):
        run_cw(args.ffmpeg, args.cw_reference, args.cw_radio_pcm, args.cw_rtty_pcm, args.cw_wide)
    if args.suite in ("all", "cw-deep"):
        run_cw_deep(args.cw_step1, args.cw_radio_pcm)
    if args.suite in ("all", "cw-acquire"):
        run_cw_acquire(args.cw_rtty_pcm)
    if args.suite in ("all", "cw-acquire-x3"):
        run_cw_acquire_x3(args.cw_rtty_pcm)


if __name__ == "__main__":
    main()
