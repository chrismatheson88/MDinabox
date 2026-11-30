#!/usr/bin/env python3
"""Unit and integration tests for scripts/youtube_stem_extractor.py."""

import os
import subprocess
import sys
import tempfile
import unittest
import wave

import numpy as np

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

import youtube_stem_extractor as extractor  # noqa: E402


class YouTubeStemExtractorTests(unittest.TestCase):
    def test_is_supported_youtube_url(self) -> None:
        valid = [
            "https://www.youtube.com/watch?v=dQw4w9WgXcQ",
            "https://youtube.com/watch?v=abc123&list=PL123",
            "https://m.youtube.com/watch?v=xyz789",
            "https://music.youtube.com/watch?v=xyz789",
            "https://youtu.be/dQw4w9WgXcQ?t=42",
            "https://www.youtube.com/shorts/abc123",
            "https://www.youtube.com/live/abc123",
        ]
        for url in valid:
            self.assertTrue(extractor.is_supported_youtube_url(url), f"Expected valid: {url}")

        invalid = [
            "",
            "not a url",
            "ftp://youtube.com/watch?v=abc123",
            "https://vimeo.com/123456",
            "https://youtube.com/watch",
            "https://youtube.com/watch?list=PL123",
            "https://youtu.be/",
            "https://evil-youtube.com/watch?v=abc123",
        ]
        for url in invalid:
            self.assertFalse(extractor.is_supported_youtube_url(url), f"Expected invalid: {url}")

    def test_combine_stems_separates_vocals_and_preserves_balance(self) -> None:
        # 4 stems: drums, bass, other, vocals (2 channels x 4 frames)
        drums_in = np.full((2, 4), 0.20, dtype=np.float32)
        bass_in = np.full((2, 4), 0.30, dtype=np.float32)
        other_in = np.full((2, 4), 0.15, dtype=np.float32)
        vocals_in = np.full((2, 4), 0.60, dtype=np.float32)
        sources = np.stack([drums_in, bass_in, other_in, vocals_in], axis=0)

        drums, inst, vocals = extractor.combine_stems(sources, ["drums", "bass", "other", "vocals"])
        self.assertTrue(np.allclose(drums, 0.20, atol=1e-6))
        self.assertTrue(np.allclose(inst, 0.45, atol=1e-6))   # bass + other, vocals excluded
        self.assertTrue(np.allclose(vocals, 0.60, atol=1e-6)) # vocals isolated cleanly

        # Joint peak scaling when instruments sum > 0.99 preserves exact drums/inst/vocals ratios
        hot_drums = np.full((2, 4), 0.50, dtype=np.float32)
        hot_bass = np.full((2, 4), 0.70, dtype=np.float32)
        hot_other = np.full((2, 4), 0.70, dtype=np.float32)  # sum = 1.40
        hot_vocals = np.full((2, 4), 0.80, dtype=np.float32)
        hot_sources = np.stack([hot_drums, hot_bass, hot_other, hot_vocals], axis=0)

        d2, i2, v2 = extractor.combine_stems(hot_sources, ["drums", "bass", "other", "vocals"])
        self.assertLessEqual(float(np.max(np.abs(d2))), 0.99 + 1e-6)
        self.assertAlmostEqual(float(np.max(np.abs(i2))), 0.99, places=5)
        self.assertAlmostEqual(float(d2[0, 0] / i2[0, 0]), 0.50 / 1.40, places=5)
        self.assertAlmostEqual(float(v2[0, 0] / i2[0, 0]), 0.80 / 1.40, places=5)

    def test_combine_stems_6stem_model(self) -> None:
        names = ["drums", "bass", "other", "vocals", "guitar", "piano"]
        vals = [0.1, 0.12, 0.13, 0.88, 0.14, 0.15]
        sources = np.stack([np.full((2, 8), v, dtype=np.float32) for v in vals], axis=0)
        drums, inst, vocals = extractor.combine_stems(sources, names)
        self.assertTrue(np.allclose(drums, 0.1, atol=1e-6))
        self.assertTrue(np.allclose(inst, 0.12 + 0.13 + 0.14 + 0.15, atol=1e-6))
        self.assertTrue(np.allclose(vocals, 0.88, atol=1e-6))

    def test_write_stereo_wav_int16_roundtrip_and_atomic(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            out_wav = os.path.join(tmp, "Drums.wav")
            # (2, 100) with distinct L/R values including >1.0 clip test
            audio = np.zeros((2, 100), dtype=np.float32)
            audio[0, :] = 0.5
            audio[1, :] = -1.5
            extractor.write_stereo_wav_int16(out_wav, audio, 44100)

            self.assertTrue(os.path.isfile(out_wav))
            self.assertFalse(os.path.exists(out_wav + ".tmp"))
            with wave.open(out_wav, "rb") as wf:
                self.assertEqual(wf.getnchannels(), 2)
                self.assertEqual(wf.getsampwidth(), 2)
                self.assertEqual(wf.getframerate(), 44100)
                self.assertEqual(wf.getnframes(), 100)
                pcm = np.frombuffer(wf.readframes(100), dtype="<i2").reshape(-1, 2)
                self.assertAlmostEqual(int(pcm[0, 0]), int(round(0.5 * 32767)), delta=1)
                self.assertEqual(int(pcm[0, 1]), -32767)

    def test_end_to_end_local_wav_with_htdemucs(self) -> None:
        # Verify full pipeline (ffmpeg conversion -> Demucs separation -> Drums.wav + Instruments.wav)
        # using cached local htdemucs weights on a short 1.2s synthetic clip.
        with tempfile.TemporaryDirectory() as tmp:
            src_wav = os.path.join(tmp, "test_song.wav")
            out_dir = os.path.join(tmp, "stems_out")

            sr = 44100
            n = int(sr * 1.2)
            t = np.arange(n, dtype=np.float32) / float(sr)
            # Synthetic mix: kick-like burst + A4/C#5/E5 chord
            kick = 0.35 * np.sin(2.0 * np.pi * 65.0 * t) * np.exp(-12.0 * (t % 0.5))
            chord = 0.20 * (
                np.sin(2.0 * np.pi * 440.0 * t) + np.sin(2.0 * np.pi * 554.37 * t)
            )
            mix = np.stack([kick + chord, kick + chord], axis=0)
            extractor.write_stereo_wav_int16(src_wav, mix, sr)

            script_path = os.path.join(SCRIPT_DIR, "youtube_stem_extractor.py")
            cmd = [
                sys.executable,
                "-u",
                script_path,
                "--input-file",
                src_wav,
                "--output-dir",
                out_dir,
                "--device",
                "cpu",
            ]
            res = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, timeout=180)
            self.assertEqual(res.returncode, 0, f"Extractor failed:\nstdout={res.stdout}\nstderr={res.stderr}")

            lines = [ln.strip() for ln in res.stdout.splitlines() if ln.strip()]
            self.assertTrue(any(ln.startswith("TITLE test_song") for ln in lines), lines)
            self.assertTrue(any(ln.startswith("PROGRESS ") for ln in lines), lines)
            self.assertTrue(any(ln.startswith("DONE ") for ln in lines), lines)

            drums_path = os.path.join(out_dir, "Drums.wav")
            inst_path = os.path.join(out_dir, "Instruments.wav")
            vocals_path = os.path.join(out_dir, "Vocals.wav")
            self.assertTrue(os.path.isfile(drums_path))
            self.assertTrue(os.path.isfile(inst_path))
            self.assertTrue(os.path.isfile(vocals_path))
            self.assertEqual(sorted(os.listdir(out_dir)), ["Drums.wav", "Instruments.wav", "Vocals.wav"])

            with wave.open(drums_path, "rb") as dw, wave.open(inst_path, "rb") as iw, wave.open(vocals_path, "rb") as vw:
                self.assertEqual(dw.getnchannels(), 2)
                self.assertEqual(iw.getnchannels(), 2)
                self.assertEqual(vw.getnchannels(), 2)
                self.assertEqual(dw.getframerate(), 44100)
                self.assertEqual(iw.getframerate(), 44100)
                self.assertEqual(vw.getframerate(), 44100)
                self.assertEqual(dw.getnframes(), iw.getnframes())
                self.assertEqual(dw.getnframes(), vw.getnframes())
                self.assertGreater(dw.getnframes(), sr)


if __name__ == "__main__":
    unittest.main(verbosity=2)
