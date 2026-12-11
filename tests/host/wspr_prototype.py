"""Reproduce the WSPR Type 1 receive experiment using only Python.

Protocol constants and packing follow G4JNT's The WSPR Coding Process.
This slot-based experiment is not the ATS Mini firmware decoder.
"""

import argparse
import array
import cmath
import heapq
import math
import random
import sys
import wave
from pathlib import Path


SYNC = tuple(map(int,
    "110000001000111000100101111000000010010100"
    "000010110011010001101000011010101010010010"
    "110001101010001000001001001110110011010001"
    "110000010100110000000110101100011000"))
INPUT_RATE = 12000
RATE = 375
SYMBOL = 256
FFT_SIZE = 1024
FIRST_BIN, LAST_BIN = -275, 275
POLYNOMIALS = (0xF2D05351, 0xE4613C47)
AMPLITUDES = tuple(2 ** (value / 10) for value in range(256))


def decimate(samples):
    half_length = 127
    step = cmath.exp(-2j * math.pi * 1500 / INPUT_RATE)
    taps = []
    for offset in range(-half_length, half_length + 1):
        x = 2 * 142 * offset / INPUT_RATE
        sinc = 2 * 142 / INPUT_RATE * (math.sin(math.pi * x) / (math.pi * x) if x else 1)
        window = 0.5 + 0.5 * math.cos(math.pi * offset / (half_length + 1))
        taps.append(sinc * window * step ** offset)
    # The 32-sample stride is exactly four oscillator cycles.
    return [sum(samples[start + i] * tap for i, tap in enumerate(taps))
            for start in range(0, len(samples) - len(taps), INPUT_RATE // RATE)]


def reverse_bits(value, width):
    reversed_value = 0
    for _ in range(width):
        reversed_value = (reversed_value << 1) | (value & 1)
        value >>= 1
    return reversed_value


def spectra(samples):
    order = [reverse_bits(i, 10) for i in range(FFT_SIZE)]
    rotations = [
        tuple(cmath.exp(-2j * math.pi * i / span) for i in range(span // 2))
        for span in (2, 4, 8, 16, 32, 64, 128, 256, 512, FFT_SIZE)
    ]
    for offset in range(0, len(samples) - SYMBOL + 1, 64):
        bins = [samples[offset + i] if i < SYMBOL else 0j for i in order]
        for rotation in rotations:
            half = len(rotation)
            for block in range(0, FFT_SIZE, 2 * half):
                for i, phase in enumerate(rotation):
                    left = bins[block + i]
                    right = bins[block + i + half] * phase
                    bins[block + i] = left + right
                    bins[block + i + half] = left - right
        yield bytes(min(255, round(10 * math.log2(max(1, abs(bins[k % FFT_SIZE])))))
                    for k in range(FIRST_BIN, LAST_BIN + 15))


def unpack(payload):
    callsign = payload >> 22
    packed_grid_power = payload & ((1 << 22) - 1)
    grid, power_code = divmod(packed_grid_power, 128)
    power = power_code - 64
    if not (0 <= power <= 60 and power % 10 in (0, 3, 7) and grid < 32400):
        return None

    letters = "ABCDEFGHIJKLMNOPQRSTUVWXYZ "
    alphanumeric = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ "
    suffix = []
    for _ in range(3):
        callsign, index = divmod(callsign, 27)
        suffix.append(letters[index])
    callsign, number = divmod(callsign, 10)
    first, second = divmod(callsign, 36)
    if first >= 37:
        return None
    text = (alphanumeric[first] + alphanumeric[second] + str(number) + "".join(reversed(suffix))).strip()
    if len(text) < 3 or " " in text or not any(character.isalpha() for character in text):
        return None
    x, y = 179 - grid // 180, grid % 180
    locator = chr(65 + x // 10) + chr(65 + y // 10) + str(x % 10) + str(y % 10)
    return f"{text} {locator} {power}"


def decode(likelihood):
    order = [index for value in range(256) if (index := reverse_bits(value, 8)) < len(SYNC)]
    soft = [likelihood[index] for index in order]
    paths = [(0.0, 0, 0)]
    for step in range(81):
        next_paths = []
        for score, state, payload in paths:
            for bit in ((0, 1) if step < 50 else (0,)):
                current = ((state << 1) | bit) & 0xFFFFFFFF
                first = (current & POLYNOMIALS[0]).bit_count() % 2
                second = (current & POLYNOMIALS[1]).bit_count() % 2
                observed = (2 * first - 1) * soft[step * 2] + (2 * second - 1) * soft[step * 2 + 1]
                bits = (payload << 1) | bit if step < 50 else payload
                next_paths.append((score + observed, current, bits))
        paths = heapq.nlargest(64, next_paths)
    score, _, payload = paths[0]
    return unpack(payload), score / max(1e-12, sum(map(abs, soft)))


def candidates(rows):
    ranked = []
    for start in range(min(55, len(rows) - 4 * (len(SYNC) - 1))):
        frame = rows[start:start + 4 * len(SYNC):4]
        for bin_index in range(LAST_BIN - FIRST_BIN):
            sync = 0.0
            for row, expected in zip(frame, SYNC):
                even = AMPLITUDES[row[bin_index]] + AMPLITUDES[row[bin_index + 8]]
                odd = AMPLITUDES[row[bin_index + 4]] + AMPLITUDES[row[bin_index + 12]]
                sync += (odd - even if expected else even - odd) / (even + odd + 1e-7)
            ranked.append((sync / len(SYNC), start, bin_index))
    return heapq.nlargest(450, ranked)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    root = Path(__file__).resolve().parents[2]
    parser.add_argument("wav", type=Path, nargs="?", default=root / "tests/fixtures/radio/WSPR/150426_0918.wav")
    trials = parser.add_mutually_exclusive_group()
    trials.add_argument("--shift", action="store_true", help="delay the WAV by 4.7 seconds within the slot")
    trials.add_argument("--noise", action="store_true", help="use 120 seconds of deterministic white noise")
    args = parser.parse_args()

    if args.noise:
        random_source = random.Random(3107)
        samples = array.array("h", (int(random_source.gauss(0, 2000)) for _ in range(INPUT_RATE * 120)))
    else:
        with wave.open(str(args.wav), "rb") as wav:
            if (wav.getframerate(), wav.getnchannels(), wav.getsampwidth()) != (INPUT_RATE, 1, 2):
                parser.error("expected a 12 kHz mono PCM16 WAV")
            samples = array.array("h", wav.readframes(min(wav.getnframes(), INPUT_RATE * 120)))
        if sys.byteorder != "little":
            samples.byteswap()
        if args.shift:
            leading = int(INPUT_RATE * 4.7)
            samples = array.array("h", [0]) * leading + samples[:-leading]

    narrow = decimate(samples)
    rows = list(spectra(narrow))
    print(f"WSPR I/Q samples: {len(narrow)}, spectra: {len(rows)}, spectral bytes: {sum(map(len, rows))}")
    seen = []
    reported = set()
    for sync, start, bin_index in candidates(rows):
        if sync < 0.23:
            break
        if any(abs(bin_index - previous_bin) <= 7 and abs(start - previous_start) <= 5
               for previous_start, previous_bin in seen):
            continue
        seen.append((start, bin_index))
        likelihood = []
        for i, expected in enumerate(SYNC):
            row = rows[start + i * 4]
            base = bin_index + expected * 4
            low, high = AMPLITUDES[row[base]], AMPLITUDES[row[base + 8]]
            likelihood.append((high - low) / (low + high))
        message, strength = decode(likelihood)
        if message and strength > 0.82 and message not in reported:
            reported.add(message)
            frequency = 1500 + (FIRST_BIN + bin_index + 6) * RATE / FFT_SIZE
            offset = (start * 64 + 127 / 32) / RATE
            print(f"{message}\t{frequency:.3f} Hz\t{offset:.2f} s\t{sync:.3f}\t{strength:.3f}")
    print(f"WSPR decoded: {len(reported)}")


if __name__ == "__main__":
    main()
