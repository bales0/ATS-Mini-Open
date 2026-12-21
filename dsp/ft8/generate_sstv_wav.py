"""Generate deterministic Robot and Martin M1 test cards for SSTV PCM replay."""

import argparse
from array import array
import math
import random
import sys
import wave


RATE = 12000


def vis_header(vis, bad_parity):
    yield from ((300, 1900), (10, 1200), (300, 1900), (30, 1200))
    bits = [(vis >> bit) & 1 for bit in range(7)]
    bits.append((sum(bits) + bad_parity) % 2)
    yield from ((30, 1100 if bit else 1300) for bit in bits)
    yield 30, 1200


def robot72_segments(rows, sync_loss_at, sync_loss_rows):
    for row in range(rows):
        yield 9, 0 if sync_loss_at <= row < sync_loss_at + sync_loss_rows else 1200
        yield 3, 1500
        yield from ((34.5, hz) for hz in (1500, 1750, 2050, 2300))
        yield from ((4.5, 1500), (1.5, 1900), (69, 1900), (4.5, 2300), (1.5, 1900), (69, 1900))
    yield 750, 0


def robot36_segments(args):
    for row in range(args.rows):
        sync = 0 if args.sync_loss_at <= row < args.sync_loss_at + args.sync_loss_rows else 1200
        yield 9, sync, .1, 0
        yield 3, 1500, .1, 0
        for column in range(16):
            inside = (column - 7) ** 2 + (row // 5 - 6) ** 2 < 19
            shade = 203 if inside else (column * 37 + row // 7 * 19) % 161 + 35
            if (column + row // 9) % 11 == 0:
                shade = 242
            yield 5.5, 1500 + 800 * shade / 255, 1, args.jammer if row % 3 else 0
        yield 4.5, 2300 if row % 2 else 1500, .1, 0
        yield 1.5, 1900, .1, 0
        yield 44, 0 if args.chroma_loss and row % 6 == 1 else 1900, 1, 0
    yield 750, 0, 0, 0


def martin_segments(args):
    for row in range(args.rows):
        sync = 0 if args.sync_loss_at <= row < args.sync_loss_at + args.sync_loss_rows else 1200
        yield 4.862, sync, .5, 0
        for channel in (1, 2, 0):
            yield .572, 1500, .5, 0
            for column in range(10):
                mark = 700 if channel == 0 and 4 <= column <= 7 else 0
                yield 14.6432, 1500 + (column * 147 + row // 4 * 85 + mark) % 800, 1, 0
        yield .572, 1500, .5, 0
    yield 150, 0, 0, 0


def segments(args):
    robot36 = args.mode == "robot36"
    martin = args.mode == "martin-m1"
    header_noise = .1 if martin else 0 if robot36 else 1
    yield 150, 0, header_noise, 0
    if not args.mid_frame:
        vis = 44 if martin else 8 if robot36 else 12
        yield from ((ms, hz, header_noise, 0) for ms, hz in vis_header(vis, args.bad_parity))
    if robot36:
        yield from robot36_segments(args)
    elif martin:
        yield from martin_segments(args)
    else:
        yield from ((ms, hz, 1, 0) for ms, hz in robot72_segments(args.rows, args.sync_loss_at, args.sync_loss_rows))


def write_wave(output, args):
    rng = random.Random(args.seed)
    amplitude = 7500 if args.level_dbfs is None else 32768 * math.sqrt(2) * 10 ** (args.level_dbfs / 20)
    # SNR uses the active sine RMS and input white noise across the PCM Nyquist band.
    noise = amplitude / (math.sqrt(2) * 10 ** (args.snr / 20))
    phase = 0.0
    count = 0
    ideal_count = 0.0
    samples = array("h")
    output.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
    for ms, hz, noise_gain, jammer in segments(args):
        ideal_count += ms * RATE / 1000 * (1 + args.clock_ppm / 1e6)
        end = round(ideal_count)
        frequency_rate = RATE * (1 + args.clock_ppm / 1e6) if args.mode == "martin-m1" else RATE
        rotation = math.tau * (hz + args.offset) / frequency_rate
        while count < end:
            tone = amplitude * math.sin(phase) if hz else 0
            awgn = rng.gauss(0, noise * noise_gain) if noise_gain else 0
            interference = jammer * math.sin(math.tau * 2820 * count / RATE)
            value = round(tone + awgn + interference)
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
    parser.add_argument("--mode", choices=("robot36", "robot72", "martin-m1"), default="robot72")
    parser.add_argument("--rows", type=int, default=240, choices=range(1, 241), metavar="1..240")
    parser.add_argument("--seed", type=int, default=1713)
    parser.add_argument("--snr", type=float, default=40, help="active-tone SNR in dB")
    parser.add_argument("--level-dbfs", type=float, help="RMS of the transmitted tone before noise")
    parser.add_argument("--offset", type=float, default=0, help="audio frequency offset in Hz")
    parser.add_argument("--clock-ppm", type=float, default=0)
    parser.add_argument("--sync-loss-at", type=int, default=10, help="first zero-based row with no sync tone")
    parser.add_argument("--sync-loss-rows", type=int, default=0)
    parser.add_argument("--bad-parity", action="store_true")
    parser.add_argument("--mid-frame", action="store_true", help="start with video, omitting VIS")
    parser.add_argument("--chroma-loss", action="store_true", help="Robot 36: omit chroma in every sixth scan")
    parser.add_argument("--jammer", type=int, default=0, help="Robot 36: peak level of intermittent 2820 Hz interference")
    args = parser.parse_args()
    if not all(math.isfinite(v) for v in (args.snr, args.offset, args.clock_ppm)):
        parser.error("SNR, offset and clock mismatch must be finite")
    if not -60 <= args.snr <= 100 or not -500 <= args.offset <= 500 or not -10000 <= args.clock_ppm <= 10000:
        parser.error("out of range SNR, audio offset or clock mismatch")
    if args.level_dbfs is not None and not -100 <= args.level_dbfs <= -3:
        parser.error("level must be between -100 and -3 dBFS")
    if min(args.sync_loss_at, args.sync_loss_rows) < 0:
        parser.error("sync loss row indices must be non-negative")
    if not 0 <= args.jammer <= 32767 or (args.mode != "robot36" and (args.chroma_loss or args.jammer)):
        parser.error("use --chroma-loss and a jammer between 0 and 32767 with --mode robot36")
    with open(args.output, "xb") as file, wave.open(file, "wb") as output:
        write_wave(output, args)


if __name__ == "__main__":
    main()
