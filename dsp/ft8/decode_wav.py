"""Decode digital radio modes from a mono PCM16 WAV file."""

import argparse
import json
import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import wave


def wspr(wav, backend, dial_mhz):
    if not re.fullmatch(r"\d{6}_\d{4}\.wav", wav.name, re.IGNORECASE):
        raise ValueError("WSPR expects a WSJT-style UTC filename YYMMDD_HHMM.wav")
    if not math.isfinite(dial_mhz) or not 0 < dial_mhz < 1000:
        raise ValueError("invalid USB dial frequency in MHz")
    with wave.open(str(wav), "rb") as source:
        if (source.getframerate(), source.getnchannels(), source.getsampwidth(), source.getcomptype()) != (
            12000, 1, 2, "NONE"
        ) or not 110 * 12000 <= source.getnframes() <= 121 * 12000:
            raise ValueError("WSPR requires a roughly two-minute 12000 Hz mono PCM16 WAV slot")
        pcm = source.readframes(source.getnframes())
        if len(pcm) != source.getnframes() * 2:
            raise ValueError("truncated WSPR PCM data")
    command = str(backend.resolve()) if backend else shutil.which("wsprd")
    if command is None:
        raise ValueError("supply WSJT-X's wsprd executable via --wsprd or PATH")
    with tempfile.TemporaryDirectory(prefix="ats-wspr-") as temp:
        # wsprd uses a standard WAV layout and writes auxiliary files in its working directory.
        prepared = Path(temp) / wav.name.lower()
        with wave.open(str(prepared), "wb") as out:
            out.setparams((1, 2, 12000, 0, "NONE", "not compressed"))
            out.writeframes(pcm)
        return subprocess.run([command, "-f", str(dial_mhz), prepared.name], cwd=temp,
                              capture_output=True, check=False, timeout=120)


def deliver(result, output):
    if result.stderr:
        sys.stderr.buffer.write(result.stderr)
    if result.returncode == 0:
        if output:
            with output.open("xb") as stream:
                stream.write(result.stdout)
        else:
            sys.stdout.buffer.write(result.stdout)
    return result.returncode


def main():
    project = Path(__file__).resolve().parents[2]
    executable = "ats-ft8-pcm.exe" if os.name == "nt" else "ats-ft8-pcm"
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("wav", type=Path)
    parser.add_argument("--start-sample", type=int, default=0, help="first sample of a slot or the beginning of a WEFAX line")
    parser.add_argument("--decoder", type=Path, default=project / "build" / "ft8" / executable)
    parser.add_argument("--replay-block", type=int, help="use streaming DSP in blocks of this many input samples")
    parser.add_argument("--replay-gap", type=int, help="reset streaming DSP before this input sample, relative to the start")
    parser.add_argument("--replay-eof", action="store_true", help="search remaining complete FT frames at file end")
    parser.add_argument("--depth", choices=("fast", "normal", "auto-deep", "deep"),
                        help="depth for FT, CW, SSTV or WEFAX streaming replay, default: normal")
    parser.add_argument("--sstv-vis", help="streaming SSTV mid-frame mode: off, auto or a supported numeric VIS code")
    parser.add_argument("--sstv-afc-off", action="store_true", help="disable frequency correction in SSTV streaming replay")
    parser.add_argument("--sstv-metadata", type=Path, help="report the ADC JSON rate estimate without changing replay timing")
    parser.add_argument("--mode", choices=("ft8", "ft4", "ft2", "cw", "rtty", "rtty-dwd", "psk31", "psk63", "psk125",
                                           "psk250", "dtmf", "navtex", "sstv", "wefax", "wspr", "feld-hell",
                                           "packet1200", "js8", "jt9", "jt65a", "jt65b", "fst4", "fst4w",
                                           "mfsk16", "olivia", "domino11", "domino16", "mt63-1000s", "mt63-1000l",
                                           "jtty", "js8-slow", "js8-fast", "js8-40"), default="ft8")
    parser.add_argument("--tone", type=float, help="audio tone or receive center in Hz")
    parser.add_argument("--js8-raw", action="store_true", help="show the frame code for JSC-compressed JS8")
    parser.add_argument("--wpm", type=float, default=0, help="CW speed, zero for auto")
    parser.add_argument("--mark", type=float, help="RTTY or NAVTEX mark tone (Hz)")
    parser.add_argument("--space", type=float, help="RTTY space tone (Hz)")
    parser.add_argument("--baud", type=float, help="RTTY symbol rate")
    parser.add_argument("--dwd-shift", type=int, choices=(85, 450), help="DWD shift in Hz, default: 450")
    parser.add_argument("--afc", type=float, default=0, help="RTTY frequency search radius (Hz)")
    parser.add_argument("--reverse", action="store_true", help="swap FSK tones or invert the WEFAX grayscale")
    parser.add_argument("--output", type=Path, help="new output file, required for SSTV (PPM), WEFAX and Feld Hell (PGM)")
    parser.add_argument("--lpm", type=float, default=120, help="WEFAX lines per minute")
    parser.add_argument("--width", type=int, default=576, help="WEFAX output width in pixels")
    parser.add_argument("--slant", type=float, default=0, help="WEFAX horizontal correction in pixels per row")
    parser.add_argument("--phasing", action="store_true", help="find periodic phasing pulses before WEFAX image lines")
    parser.add_argument("--lines", type=int, default=0, help="limit WEFAX output to this many lines; zero for no limit")
    parser.add_argument("--station", help="accept NAVTEX station letters from this set")
    parser.add_argument("--subject", help="accept NAVTEX subject letters from this set")
    parser.add_argument("--wsprd", type=Path, help="path to the optional WSJT-X WSPR decoder")
    parser.add_argument("--dial-mhz", type=float, help="USB dial frequency for WSPR reporting")
    args = parser.parse_args()

    try:
        replay = args.replay_block is not None
        if args.dwd_shift is not None and (args.mode != "rtty-dwd" or args.space is not None):
            raise ValueError("--dwd-shift requires rtty-dwd and derives the space tone from mark")
        if replay and not 1 <= args.replay_block <= 65536:
            raise ValueError("replay block length must be within 1 to 65536 samples")
        if args.replay_gap is not None and (not replay or args.replay_gap <= 0):
            raise ValueError("replay gap requires --replay-block and a positive sample index")
        if (args.sstv_vis is not None or args.sstv_afc_off or args.sstv_metadata) and (not replay or args.mode != "sstv"):
            raise ValueError("SSTV VIS and AFC options require SSTV streaming replay")
        if args.sstv_metadata:
            metadata = json.loads(args.sstv_metadata.read_text(encoding="utf-8-sig"))
            rate_hint = metadata.get("estimated_rate_hz") if isinstance(metadata, dict) else None
            if not isinstance(rate_hint, (int, float)) or not math.isfinite(rate_hint) or rate_hint <= 0:
                raise ValueError("expected a positive estimated_rate_hz in SSTV ADC metadata")
            print(f"adc_reported_rate_hz={rate_hint:g} (diagnostic)", file=sys.stderr)
        if args.depth is not None and (not replay or
                (args.mode not in ("ft8", "ft4", "ft2") and
                 not (args.mode in ("cw", "sstv", "wefax") and args.depth in ("normal", "auto-deep")))):
            raise ValueError("--depth requires FT streaming replay or CW/SSTV/WEFAX in normal/auto-deep")
        if args.replay_eof and (not replay or args.mode not in ("ft8", "ft4", "ft2")):
            raise ValueError("--replay-eof requires FT streaming replay")
        if args.mode == "wspr" and (args.wsprd is not None or args.dial_mhz is not None):
            if args.dial_mhz is None or args.start_sample or replay:
                raise ValueError("WSPR requires --dial-mhz and an intact UTC-aligned recording")
            return deliver(wspr(args.wav, args.wsprd, args.dial_mhz), args.output)
        with wave.open(str(args.wav), "rb") as source:
            rate = source.getframerate()
            if (source.getnchannels(), source.getsampwidth(), source.getcomptype()) != (1, 2, "NONE"):
                raise ValueError("input must be a mono PCM16 WAV file")
            if not 0 <= args.start_sample < source.getnframes():
                raise ValueError("start sample lies outside the WAV data")
            frames = source.getnframes() - args.start_sample
            if args.replay_gap is not None and args.replay_gap >= frames:
                raise ValueError("replay gap lies outside the WAV data after the selected start sample")
            native = [str(args.decoder.resolve()), args.mode]
            if args.mode in ("ft8", "ft4", "ft2"):
                if rate not in (12000, 24000, 48000):
                    raise ValueError("FT modes require a 12000, 24000 or 48000 Hz WAV file")
                if not replay:
                    frames = min(frames, {"ft8": 180000, "ft4": 90000, "ft2": 45000}[args.mode] * (rate // 12000))
                native.append(str(rate))
                if args.replay_eof:
                    native.append("eof")
            elif args.mode == "wspr":
                if rate not in (12000, 24000, 48000) or frames > 900 * rate:
                    raise ValueError("native WSPR accepts up to 900 seconds at 12000, 24000 or 48000 Hz")
                native.append(str(rate))
            elif args.mode == "feld-hell":
                if args.output is None:
                    raise ValueError("Feld Hell requires --output for the PGM raster")
                if not 8000 <= rate <= 48000 or frames > 900 * rate:
                    raise ValueError("Feld Hell accepts up to 900 seconds at 8000 to 48000 Hz")
                native += [str(rate), str(args.tone if args.tone is not None else 1000)]
            elif args.mode in ("js8", "js8-slow", "js8-fast", "js8-40", "jt9", "jt65a", "jt65b", "fst4", "fst4w", "jtty",
                               "mfsk16", "olivia", "domino11", "domino16", "mt63-1000s", "mt63-1000l"):
                if rate != 12000 or frames > 900 * rate:
                    raise ValueError("framed FSK accepts up to 900 seconds at 12000 Hz")
                native += [str(rate), str(args.tone if args.tone is not None else 1500)]
                if args.mode in ("mfsk16", "olivia", "domino11", "domino16"):
                    native.append(str(int(args.reverse)))
                elif args.mode.startswith("js8") and args.js8_raw:
                    native.append("1")
            elif args.mode == "packet1200":
                if not 8000 <= rate <= 48000 or frames > 900 * rate:
                    raise ValueError("Packet 1200 accepts up to 900 seconds at 8000 to 48000 Hz")
                native.append(str(rate))
            elif args.mode in ("sstv", "wefax"):
                if args.output is None:
                    raise ValueError("image modes require --output")
                limit = 310 if args.mode == "sstv" else 900
                if not 8000 <= rate <= 48000 or frames > limit * rate:
                    raise ValueError(f"image mode accepts up to {limit} seconds at 8000 to 48000 Hz")
                native.append(str(rate))
                if args.mode == "sstv" and (args.sstv_vis is not None or args.sstv_afc_off):
                    native.append(args.sstv_vis or "off")
                    if args.sstv_afc_off:
                        native.append("off")
                if args.mode == "wefax":
                    if not 0 <= args.lines <= 3600:
                        raise ValueError("WEFAX line limit must be within 0 to 3600")
                    if not 128 <= args.width <= 2048:
                        raise ValueError("WEFAX width must be within 128 to 2048 pixels")
                    native += [str(args.lpm), str(args.width), str(args.slant), str(int(args.reverse)),
                               str(int(args.phasing)), str(args.lines)]
            else:
                limit = 600 if replay and args.mode == "navtex" else 120
                if not 8000 <= rate <= 48000 or frames > limit * rate:
                    raise ValueError(f"{args.mode} accepts up to {limit} seconds at 8000 to 48000 Hz")
                native.append(str(rate))
                if args.mode == "cw":
                    native += [str(args.tone if args.tone is not None else 0), str(args.wpm)]
                elif args.mode.startswith("psk"):
                    native.append(str(args.tone if args.tone is not None else 1000))
                elif args.mode != "dtmf":
                    dwd = args.mode == "rtty-dwd"
                    navtex = args.mode == "navtex"
                    native[1] = "navtex" if navtex else "rtty"
                    mark = args.mark if args.mark is not None else (1585 if navtex else 2125)
                    shift = -170 if navtex else ((args.dwd_shift or 450) if dwd else 170)
                    space = args.space if args.space is not None else mark + shift
                    tones = [mark, space]
                    if args.reverse:
                        tones.reverse()
                    baud = args.baud if args.baud is not None else (50 if dwd else 45.454545)
                    native += [str(tone) for tone in tones]
                    if not navtex:
                        native += [str(baud), str(args.afc)]
            source.setpos(args.start_sample)
            pcm = source.readframes(frames)
            if len(pcm) != frames * source.getsampwidth():
                raise ValueError("truncated WAV PCM data")
        if replay:
            gap = str(args.replay_gap) if args.replay_gap is not None else "-"
            native[1:1] = ["replay", str(args.replay_block), gap, args.depth or "normal"]
        filters = args.mode == "navtex" and (args.station or args.subject)
        result = subprocess.run(native, input=pcm, capture_output=bool(args.output or filters), check=False)
        if filters and result.returncode == 0:
            text = re.sub(r"\r\n|\n\r|\r", "\n", result.stdout.decode("ascii", errors="replace"))
            headers = list(re.finditer(r"(?m)(?:^|(?<=\*))ZCZC +([A-Z])([A-Z])\d{2}(?=\s|$)", text))
            frames = []
            for i, header in enumerate(headers):
                if ((args.station and header.group(1) not in args.station.upper()) or
                        (args.subject and header.group(2) not in args.subject.upper())):
                    continue
                limit = headers[i + 1].start() if i + 1 < len(headers) else len(text)
                frame = text[header.start():limit]
                end = re.search(r"(?m)^NNNN(?=\s|$)", frame)
                if end:
                    frames.append(frame[:end.end()])
            result.stdout = "\n".join(frames).encode("ascii")
        return deliver(result, args.output) if args.output or filters else result.returncode
    except (OSError, EOFError, ValueError, wave.Error, subprocess.TimeoutExpired) as error:
        parser.exit(2, f"{error}\n")


if __name__ == "__main__":
    raise SystemExit(main())
