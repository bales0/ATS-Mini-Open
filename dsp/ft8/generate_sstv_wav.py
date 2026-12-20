"""Generate a deterministic Robot 72 test card for SSTV PCM replay."""

import argparse
from array import array
import math
import random
import sys
import wave


RATE = 12000


def robot72_segments(rows, sync_loss_at, sync_loss_rows, bad_parity, mid_frame):
    yield 150, 0
    if not mid_frame:
        yield from ((300, 1900), (10, 1200), (300, 1900), (30, 1200))
        bits = [(12 >> bit) & 1 for bit in range(7)]
        bits.append((sum(bits) + bad_parity) % 2)
        yield from ((30, 1100 if bit else 1300) for bit in bits)
        yield 30, 1200
    for row in range(rows):
        yield 9, 0 if sync_loss_at <= row < sync_loss_at + sync_loss_rows else 1200
        yield 3, 1500
        yield from ((34.5, hz) for hz in (1500, 1750, 2050, 2300))
        yield from ((4.5, 1500), (1.5, 1900), (69, 1900), (4.5, 2300), (1.5, 1900), (69, 1900))
    yield 750, 0


def write_wave(output, args):
    rng = random.Random(args.seed)
    amplitude = 7500
    # SNR uses the active sine RMS and input white noise across the PCM Nyquist band.
    noise = amplitude / (math.sqrt(2) * 10 ** (args.snr / 20))
    phase = 0.0
    count = 0
    ideal_count = 0.0
    samples = array("h")
    output.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
    for ms, hz in robot72_segments(args.rows, args.sync_loss_at, args.sync_loss_rows,
                                  args.bad_parity, args.mid_frame):
        ideal_count += ms * RATE / 1000 * (1 + args.clock_ppm / 1e6)
        end = round(ideal_count)
        rotation = math.tau * (hz + args.offset) / RATE
        while count < end:
            tone = amplitude * math.sin(phase) if hz else 0
            value = round(tone + rng.gauss(0, noise))
            samples.append(max(-32768, min(32767, value)))
            phase += rotation
            if phase >= math.tau or phase < 0:
                phase %= math.tau
            count += 1
            if len(samples) == 1500:
                if sys.byteorder != "little":
                    samples.byteswap()
                output.writeframesraw(samples.tobytes())
                del samples[:]
    if sys.byteorder != "little":
        samples.byteswap()
    output.writeframesraw(samples.tobytes())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", help="new WAV file")
    parser.add_argument("--rows", type=int, default=240, choices=range(1, 241), metavar="1..240")
    parser.add_argument("--seed", type=int, default=1713)
    parser.add_argument("--snr", type=float, default=40, help="active-tone SNR in dB")
    parser.add_argument("--offset", type=float, default=0, help="audio frequency offset in Hz")
    parser.add_argument("--clock-ppm", type=float, default=0)
    parser.add_argument("--sync-loss-at", type=int, default=10, help="first zero-based row with no sync tone")
    parser.add_argument("--sync-loss-rows", type=int, default=0)
    parser.add_argument("--bad-parity", action="store_true")
    parser.add_argument("--mid-frame", action="store_true", help="start with video, omitting VIS")
    args = parser.parse_args()
    if not all(math.isfinite(v) for v in (args.snr, args.offset, args.clock_ppm)):
        parser.error("SNR, offset and clock mismatch must be finite")
    if not -60 <= args.snr <= 100 or not -500 <= args.offset <= 500 or not -10000 <= args.clock_ppm <= 10000:
        parser.error("out of range SNR, audio offset or clock mismatch")
    if min(args.sync_loss_at, args.sync_loss_rows) < 0:
        parser.error("sync loss row indices must be non-negative")
    with open(args.output, "xb") as file, wave.open(file, "wb") as output:
        write_wave(output, args)


if __name__ == "__main__":
    main()
