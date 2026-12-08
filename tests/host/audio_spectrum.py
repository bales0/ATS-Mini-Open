"""Analyze one frame of signed 16-bit mono PCM WAV without Arduino libraries."""

import argparse
import cmath
import csv
import math
import struct
import sys
import wave


def fft(samples):
    size = len(samples)
    if size < 2 or size & (size - 1):
        raise ValueError("FFT size must be a power of two greater than one")
    result = list(samples)
    reverse = 0
    for index in range(1, size):
        bit = size >> 1
        while reverse & bit:
            reverse ^= bit
            bit >>= 1
        reverse ^= bit
        if index < reverse:
            result[index], result[reverse] = result[reverse], result[index]

    width = 2
    while width <= size:
        half = width // 2
        for offset in range(half):
            weight = cmath.exp(-2j * math.pi * offset / width)
            for index in range(offset, size, width):
                lower = result[index]
                upper = weight * result[index + half]
                result[index] = lower + upper
                result[index + half] = lower - upper
        width *= 2
    return result


def spectrum(samples, sample_rate):
    size = len(samples)
    if sample_rate <= 0 or size < 2:
        raise ValueError("A positive sample rate and at least two samples are required")
    mean = sum(samples) / size
    window = [0.5 - 0.5 * math.cos(2 * math.pi * index / size) for index in range(size)]
    windowed = [(sample - mean) * weight for sample, weight in zip(samples, window)]
    bins = fft(windowed)
    gain = sum(window) * 32768
    for index in range(size // 2 + 1):
        amplitude = abs(bins[index]) / gain
        if 0 < index < size // 2:
            amplitude *= 2
        yield index * sample_rate / size, 20 * math.log10(max(amplitude, 1e-12))


def read_frame(path, offset, size):
    with wave.open(path, "rb") as source:
        if source.getnchannels() != 1 or source.getsampwidth() != 2 or source.getcomptype() != "NONE":
            raise ValueError("Input must be uncompressed 16-bit mono PCM WAV")
        if offset < 0 or offset + size > source.getnframes():
            raise ValueError("The complete FFT frame must fit inside the WAV file")
        source.setpos(offset)
        data = source.readframes(size)
        if len(data) != size * 2:
            raise ValueError("Truncated WAV data")
        return struct.unpack(f"<{size}h", data), source.getframerate()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("wav")
    parser.add_argument("--offset", type=int, default=0, help="first sample of the frame")
    parser.add_argument("--size", type=int, default=2048, choices=[2**power for power in range(8, 17)])
    args = parser.parse_args()
    try:
        samples, rate = read_frame(args.wav, args.offset, args.size)
    except (OSError, EOFError, ValueError, wave.Error) as error:
        parser.exit(2, f"{error}\n")
    writer = csv.writer(sys.stdout, lineterminator="\n")
    writer.writerow(["audio_hz", "dbfs_peak"])
    writer.writerows((f"{frequency:.6f}", f"{level:.6f}") for frequency, level in spectrum(samples, rate))


if __name__ == "__main__":
    main()
