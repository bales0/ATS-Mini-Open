"""Run repeatable WEFAX acquisition and polarity comparisons on the host."""

import argparse
import array
import hashlib
import json
import math
import random
import subprocess
import time
import wave
from pathlib import Path

from audio_spectrum import spectrum

RATE = 12000


def pattern(x, y):
    if x < .09:
        return 0
    if x > .90:
        return 1
    if .16 < x < .26:
        return .18 if (int(x * 70) + int(y * 3)) % 5 == 0 else .30
    if .64 < x < .78:
        return .24 if x < .69 + .025 * math.sin(y * .22) else .76
    return x


def stimulus(lpm=120, offset=0, reverse=False, framed=False, snr=None, kind="fax", seconds=10, ppm=0,
             seed=7880, amplitude=10000, interference=0):
    rng = random.Random(seed)
    samples = array.array("h")
    phase = 0.
    sigma = 0 if snr is None else amplitude / math.sqrt(2) * 10 ** (-snr / 20)
    for i in range(RATE * seconds):
        time = i / RATE * (1 + ppm * 1e-6)
        y = (time + (0.137 if not framed else 0)) * lpm / 60
        if framed and time < 5:
            gray = float(time * 300 % 1 < .5)
        elif framed and time < 5 + 60 * 60 / lpm:
            gray = float(y % 1 < .05)
        elif framed and time >= seconds - 5:
            gray = float(time * 450 % 1 < .5)
        else:
            gray = pattern(y % 1, y)
        hz = 1500 + 800 * (1 - gray if reverse else gray) + offset
        if kind != "fax":
            hz = 1247
        phase = (phase + math.tau * hz / RATE) % math.tau
        value = amplitude * math.sin(phase)
        if kind == "am":
            value *= .55 + .45 * math.cos(math.tau * 2 * time)
        elif kind == "cw":
            value *= (int(time * 12) % 13) in (0, 2, 4, 6, 7, 8)
        elif kind == "noise":
            value = rng.gauss(0, amplitude / math.sqrt(2))
        if sigma:
            value += rng.gauss(0, sigma)
        if interference:
            value += interference * amplitude * math.sin(math.tau * 489 * time)
        samples.append(round(max(-32768, min(32767, value))))
    return samples.tobytes()


def replay(decoder, pcm, path, mode, lpm, automatic, reverse, block=383):
    args = ["replay", str(block), "-", mode, "wefax", str(RATE), str(lpm), "576", "0", str(int(reverse)),
            str(int(automatic)), "0"]
    start = time.perf_counter()
    result = subprocess.run([decoder, *args], input=pcm, capture_output=True, check=False)
    elapsed = (time.perf_counter() - start) * 1000
    if result.stdout.startswith(b"P5\n"):
        path.write_bytes(result.stdout)
    return {"result": result.returncode, "elapsed_ms": elapsed, "diagnostic": result.stderr.decode(errors="replace").strip(),
            "raster_sha256": hashlib.sha256(result.stdout).hexdigest() if result.stdout else None}


def real_analysis(path, out):
    with wave.open(str(path), "rb") as source:
        if (source.getframerate(), source.getnchannels(), source.getsampwidth()) != (RATE, 1, 2):
            raise ValueError("Expected mono s16le at 12 kHz")
        pcm = source.readframes(source.getnframes())
    samples = array.array("h")
    samples.frombytes(pcm)
    envelope = [math.sqrt(sum(x * x for x in samples[i:i + 120]) / 120)
                for i in range(0, len(samples) - 119, 120)]
    mean = sum(envelope) / len(envelope)
    centered = [x - mean for x in envelope]
    power = sum(x * x for x in centered)
    correlations = {str(lag * 10): sum(a * b for a, b in zip(centered, centered[lag:])) / power
                    for lag in (25, 33, 50, 60, 67, 100)} if power else {}
    bins = list(spectrum(samples[:131072], RATE))
    peaks = sorted((value, hz) for i, (hz, value) in enumerate(bins[1:-1], 1)
                   if 250 <= hz <= 3500 and value > bins[i - 1][1] and value > bins[i + 1][1])[-12:][::-1]
    frames = []
    for i in range(0, len(samples) - 4095, 1200):
        frame = list(spectrum(samples[i:i + 4096], RATE))
        band = [(hz, value) for hz, value in frame if 850 <= hz <= 2900]
        hz, level = max(band, key=lambda pair: pair[1])
        neighbors = [v for f, v in band if abs(abs(f - hz) - 800) <= 35]
        frames.append({"t": (i + 2048) / RATE, "peak_hz": hz, "peak_dbfs": level,
                       "paired_dbfs": max(neighbors, default=None),
                       "median_band_bin_dbfs": sorted(v for _, v in band)[len(band) // 2]})
    (out / "real-spectrum.json").write_text(json.dumps({
        "sha256": hashlib.sha256(path.read_bytes()).hexdigest(), "seconds": len(samples) / RATE,
        "rms_dbfs": 20 * math.log10(math.sqrt(sum(x * x for x in samples) / len(samples)) / 32768),
        "peaks_dbfs_hz": peaks, "envelope_autocorrelation_ms": correlations, "frames": frames,
    }, indent=2), encoding="utf-8")
    return pcm


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference", required=True, type=Path)
    parser.add_argument("--decoder", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--real", type=Path)
    parser.add_argument("--stage2", action="store_true", help="compare seeded noise and long clock-offset cases")
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    results = {}
    for lpm in (60, 90, 100, 120, 180, 240):
        for offset in (0, -500, 500):
            for reverse in (False, True):
                name = f"mid-{lpm}-{offset:+}-{int(reverse)}"
                pcm = stimulus(lpm, offset, reverse)
                results[name] = replay(args.decoder, pcm, args.out / (name + ".pgm"), "auto-deep", 0, True, reverse)
    for kind in ("tone", "am", "cw", "noise"):
        name = f"negative-{kind}"
        results[name] = replay(args.decoder, stimulus(kind=kind), args.out / (name + ".pgm"), "auto-deep", 0, True, False)
    for offset in (-350, -250, -200, -120, -30, 30, 120, 200, 250, 350):
        name = f"intermediate-offset-{offset:+}"
        results[name] = replay(args.decoder, stimulus(offset=offset), args.out / (name + ".pgm"), "auto-deep", 0, True, False)
    for snr in (20, 10, 0, -5, -10):
        name = f"awgn-{snr:+}"
        results[name] = replay(args.decoder, stimulus(snr=snr), args.out / (name + ".pgm"), "auto-deep", 0, True, False)
    for ppm in (-2500, -1600, -500, 500, 1600, 2500):
        name = f"clock-{ppm:+}"
        results[name] = replay(args.decoder, stimulus(ppm=ppm), args.out / (name + ".pgm"), "auto-deep", 0, True, False)
    for reverse in (False, True):
        for lpm in (60, 90, 100, 120, 180, 240):
            name = f"auto-phased-{lpm}-{int(reverse)}"
            pcm = stimulus(lpm=lpm, reverse=reverse, framed=True, seconds=16 + math.ceil(3600 / lpm))
            results[name] = replay(args.decoder, pcm, args.out / (name + ".pgm"), "auto-deep", 0, True, reverse)
        for offset in (0, 500):
            pcm = stimulus(offset=offset, reverse=reverse, framed=True, seconds=46)
            for label, decoder in (("baseline", args.reference), ("new", args.decoder)):
                name = f"framed-{label}-{offset:+}-{int(reverse)}"
                results[name] = replay(decoder, pcm, args.out / (name + ".pgm"), "auto-deep", 120, True, reverse)
    if args.stage2:
        for snr in (25, 20, 15, 10, 5, 0, -5, -10):
            for seed in (7880, 123, 51):
                pcm = stimulus(snr=snr, seed=seed, reverse=seed != 7880)
                for nickname, decoder in (("baseline", args.reference), ("new", args.decoder)):
                    name = f"seeded-{nickname}-{snr:+}-{seed}"
                    results[name] = replay(decoder, pcm, args.out / (name + ".pgm"), "auto-deep", 0, True, seed != 7880)
        for ppm in (-2500, -1600, -500, 500, 1600, 2500):
            pcm = stimulus(ppm=ppm, seconds=610)
            for nickname, decoder in (("baseline", args.reference), ("new", args.decoder)):
                name = f"long-{nickname}-{ppm:+}"
                results[name] = replay(decoder, pcm, args.out / (name + ".pgm"), "auto-deep", 0, True, False)
        for scale, interference in ((104, 0), (10000, .45)):
            pcm = stimulus(snr=15, amplitude=scale, interference=interference)
            for nickname, decoder in (("baseline", args.reference), ("new", args.decoder)):
                name = f"level-{nickname}-{scale}-{interference}"
                results[name] = replay(decoder, pcm, args.out / (name + ".pgm"), "auto-deep", 0, True, False)
    if args.real:
        pcm = real_analysis(args.real, args.out)
        for name, decoder, mode, lpm, auto in (
            ("real-normal", args.reference, "normal", 120, True),
            ("real-manual", args.reference, "normal", 120, False),
            ("real-old-deep", args.reference, "auto-deep", 120, True),
            ("real-new-deep", args.decoder, "auto-deep", 0, True),
        ):
            results[name] = replay(decoder, pcm, args.out / (name + ".pgm"), mode, lpm, auto, True)
    (args.out / "results.json").write_text(json.dumps(results, indent=2), encoding="utf-8")
    for name, result in results.items():
        print(name, result["diagnostic"])


if __name__ == "__main__":
    main()
