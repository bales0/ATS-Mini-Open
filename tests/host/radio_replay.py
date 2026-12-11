"""Replay the local radio WAV corpus with the shared native DSP."""

import argparse
import array
import collections
import concurrent.futures
import csv
import hashlib
import io
import json
import math
import pathlib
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
        yield p.relative_to(CORPUS).as_posix(), "navtex", [1585, 1415], 120
    for rate in (31, 63, 125):
        yield f"PSK{rate}/dog{rate}.wav", f"psk{rate}", [1000], None
    for p in sorted((CORPUS / "RTTY").glob("*.wav")):
        yield p.relative_to(CORPUS).as_posix(), "rtty", [2125, 2295, 45.454545, 30], 60
    yield "RTTY_DWD/rtty_lw_50_85.wav", "rtty", [2125, 2210, 50, 30], None
    yield "RTTY_DWD/rtty_sw_50_450.wav", "rtty", [2125, 2575, 50, 30], None
    for p in sorted((CORPUS / "SSTV").rglob("*.wav")):
        yield p.relative_to(CORPUS).as_posix(), "sstv", [], None
    for p in sorted((CORPUS / "WEFAX").glob("*.wav")):
        yield p.relative_to(CORPUS).as_posix(), "wefax", [120, 576, 0, 0, int(p.name != "hffax.wav"), 0], None


def audio_run(ffmpeg, case, index):
    relative, mode, args, seconds = case
    path = CORPUS / relative
    pcm = convert(ffmpeg, path, seconds)
    results = []
    for profile, block in (("slot", 0), ("normal", 1500 if mode in {"sstv", "wefax"} else 3840),
                           ("small-block", 383)):
        command = ([mode, 12000] if not block else ["replay", block, "-", "normal", mode, 12000]) + args
        if not block and mode == "sstv" and len(pcm) > 2 * 12000 * SLOT_SSTV_SECONDS:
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
        trials.append({"stop_hz": stop_hz, "rows": rows, "missing": missing, "partial": bool(partial)})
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


def main():
    global BASELINE, REPLAY, OUT, SLOT_SSTV_SECONDS
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--decoder", required=True, type=pathlib.Path, help="path to ats-ft8-pcm from CMake")
    parser.add_argument("--slot-decoder", type=pathlib.Path, help="optional older binary for one-shot reference trials")
    parser.add_argument("--out", required=True, type=pathlib.Path, help="directory for reports and rasters")
    parser.add_argument("--suite", choices=("all", "ft", "auto-deep", "audio", "supplemental"), default="all")
    parser.add_argument("--ffmpeg", default=shutil.which("ffmpeg"), help="FFmpeg path for native-rate audio fixtures")
    args = parser.parse_args()
    BASELINE = (args.slot_decoder or args.decoder).resolve(strict=True)
    REPLAY = args.decoder.resolve(strict=True)
    SLOT_SSTV_SECONDS = 150 if args.slot_decoder else 310
    OUT = args.out.resolve()
    if OUT == CORPUS or OUT.is_relative_to(CORPUS):
        parser.error("keep outputs outside the original WAV corpus")
    if not args.ffmpeg and args.suite in ("all", "audio", "supplemental"):
        parser.error("provide FFmpeg to run the audio or supplemental suites")
    OUT.mkdir(parents=True, exist_ok=True)
    metadata = {"decoder_sha256": digest(REPLAY), "slot_decoder_sha256": digest(BASELINE), "suite": args.suite}
    if args.suite in ("all", "audio", "supplemental"):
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


if __name__ == "__main__":
    main()
