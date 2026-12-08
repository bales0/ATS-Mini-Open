"""Save a 15-second PCM recording from the ATS Mini ADC1 probe as WAV."""

import argparse
from datetime import datetime, timezone
from pathlib import Path
import re
import sys
from time import monotonic, sleep, time_ns
import wave
from zlib import crc32


SAMPLE_RATE = 48000
SAMPLE_COUNT = 15 * SAMPLE_RATE
HEADER = re.compile(rb"PCM1 DATA (\d{1,5}) (\d{1,6}) (\d{1,8}) (\d{1,6}) ([0-9a-f]{8})\r?\n")
FT_SLOT_NS = {"ft8": 15_000_000_000, "ft4": 7_500_000_000, "ft2": 3_750_000_000}
FT_LEAD_NS = 250_000_000
FT_START_TOLERANCE_NS = 100_000_000


def wait_for_ft_slot(mode):
    period = FT_SLOT_NS[mode]
    slot = ((time_ns() + FT_LEAD_NS) // period + 1) * period
    target = slot - FT_LEAD_NS
    utc = datetime.fromtimestamp(slot / 1e9, timezone.utc)
    print(f"Waiting for {mode.upper()} slot {utc.isoformat(timespec='milliseconds')}", file=sys.stderr, flush=True)
    sleep(max(0, (target - time_ns()) / 1e9))
    if abs(time_ns() - target) > FT_START_TOLERANCE_NS:
        raise TimeoutError("missed the scheduled USB start or the system clock changed; retry the capture")


def read_header(stream):
    deadline = monotonic() + 24
    line = bytearray()
    capturing = False
    while monotonic() < deadline:
        line.extend(stream.read_until(b"\n", 160))
        if not line.endswith(b"\n"):
            if len(line) >= 160:
                line.clear()
            continue
        if line.startswith(b"PCM1 ERROR "):
            raise ValueError(line.decode("ascii", errors="replace").strip())
        if line.rstrip(b"\r\n") == b"PCM1 CAPTURE":
            capturing = True
        elif line.startswith(b"PCM1 "):
            match = HEADER.fullmatch(line)
            if not capturing or not match:
                raise ValueError("invalid ADC1 recording header")
            rate, count, elapsed, rails = map(int, match.groups()[:4])
            if (rate, count) != (SAMPLE_RATE, SAMPLE_COUNT) or not 0 < elapsed <= 25_000_000 or rails > count:
                raise ValueError("unexpected ADC1 recording parameters")
            return elapsed, rails, int(match[5], 16)
        line.clear()
    raise TimeoutError("no recording header from the ADC1 probe")


def record(stream, output):
    if stream.write(b"p") != 1:
        raise OSError("could not send the recording command")
    elapsed, rails, checksum = read_header(stream)
    pcm = bytearray()
    deadline = monotonic() + 35
    size = 2 * SAMPLE_COUNT
    while len(pcm) < size and monotonic() < deadline:
        pcm.extend(stream.read(min(size - len(pcm), 16384)))
    if len(pcm) != size:
        raise TimeoutError(f"incomplete USB transfer ({len(pcm)} of {size} bytes)")
    if crc32(pcm) != checksum:
        raise ValueError("USB transfer failed the CRC-32 check")
    with output.open("xb") as stream_out, wave.open(stream_out, "wb") as wav:
        wav.setparams((1, 2, SAMPLE_RATE, 0, "NONE", "not compressed"))
        wav.writeframes(pcm)
    return elapsed, rails


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port", help="USB serial port, e.g. COM7 or /dev/ttyACM0")
    parser.add_argument("output", type=Path, help="new WAV file")
    parser.add_argument("--align-ft", choices=FT_SLOT_NS, help="schedule the recording just before an FT UTC slot")
    args = parser.parse_args()
    try:
        import serial
    except ImportError:
        parser.exit(2, "Install pyserial==3.5 in your Python environment before using the probe.\n")
    try:
        if args.output.exists():
            raise FileExistsError(f"output already exists: {args.output}")
        with serial.Serial(args.port, 115200, timeout=0.25, write_timeout=2) as stream:
            stream.reset_input_buffer()
            if args.align_ft:
                wait_for_ft_slot(args.align_ft)
            elapsed, rails = record(stream, args.output)
        print(f"{args.output} | {SAMPLE_COUNT} samples at nominal {SAMPLE_RATE} Hz | "
              f"ADC window {elapsed / 1e6:.3f} s | rail samples {rails}")
    except (OSError, ValueError, wave.Error) as error:
        parser.exit(2, f"{error}\n")
    except KeyboardInterrupt:
        parser.exit(130, "Recording interrupted.\n")


if __name__ == "__main__":
    main()
