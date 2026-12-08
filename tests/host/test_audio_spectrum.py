import math
from pathlib import Path
import struct
import tempfile
import unittest
import wave

from audio_spectrum import fft, read_frame, spectrum


class AudioSpectrumTest(unittest.TestCase):
    def test_wav_to_tone_and_amplitude(self):
        size = 1024
        rate = 8192
        tone = 800
        samples = [round(1800 + 16384 * math.sin(2 * math.pi * tone * n / rate)) for n in range(size)]
        with tempfile.TemporaryDirectory() as directory:
            path = str(Path(directory) / "tone.wav")
            with wave.open(path, "wb") as output:
                output.setparams((1, 2, rate, size, "NONE", "not compressed"))
                output.writeframes(struct.pack(f"<{size}h", *samples))
            frame, sample_rate = read_frame(path, 0, size)
            with self.assertRaises(ValueError):
                read_frame(path, 1, size)
        bins = list(spectrum(frame, sample_rate))
        frequency, level = max(bins, key=lambda pair: pair[1])
        self.assertEqual(frequency, tone)
        self.assertAlmostEqual(level, -6.0206, places=3)
        self.assertLess(bins[0][1], -90)

    def test_silence_and_invalid_size(self):
        self.assertTrue(all(level == -240 for _, level in spectrum([0] * 256, 12000)))
        with self.assertRaises(ValueError):
            fft([0] * 300)


if __name__ == "__main__":
    unittest.main()
