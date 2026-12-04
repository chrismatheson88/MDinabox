#!/usr/bin/env python3
"""Unit and integration tests for scripts/youtube_stem_extractor.py (4-stem & 6-stem)."""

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

    def test_prepare_stems_4stem_and_balance(self) -> None:
        drums_in = np.full((2, 4), 0.20, dtype=np.float32)
        bass_in = np.full((2, 4), 0.30, dtype=np.float32)
        other_in = np.full((2, 4), 0.15, dtype=np.float32)
        vocals_in = np.full((2, 4), 0.60, dtype=np.float32)
        sources = np.stack([drums_in, bass_in, other_in, vocals_in], axis=0)

        stems = extractor.prepare_stems(sources, ["drums", "bass", "other", "vocals"], stem_count=4)
        self.assertEqual(list(stems.keys()), ["Drums", "Bass", "Other", "Vocals"])
        self.assertTrue(np.allclose(stems["Drums"], 0.20, atol=1e-6))
        self.assertTrue(np.allclose(stems["Bass"], 0.30, atol=1e-6))
        self.assertTrue(np.allclose(stems["Other"], 0.15, atol=1e-6))
        self.assertTrue(np.allclose(stems["Vocals"], 0.60, atol=1e-6))

        # Joint peak scaling when any stem exceeds 0.99 preserves exact ratios across all stems
        hot = np.stack([
            np.full((2, 4), 0.50, dtype=np.float32),
            np.full((2, 4), 1.40, dtype=np.float32),
            np.full((2, 4), 0.35, dtype=np.float32),
            np.full((2, 4), 0.80, dtype=np.float32),
        ], axis=0)
        s2 = extractor.prepare_stems(hot, ["drums", "bass", "other", "vocals"], stem_count=4)
        self.assertAlmostEqual(float(np.max(np.abs(s2["Bass"]))), 0.99, places=5)
        self.assertAlmostEqual(float(s2["Drums"][0, 0] / s2["Bass"][0, 0]), 0.50 / 1.40, places=5)
        self.assertAlmostEqual(float(s2["Vocals"][0, 0] / s2["Bass"][0, 0]), 0.80 / 1.40, places=5)

    def test_prepare_stems_6stem_model(self) -> None:
        names = ["drums", "bass", "other", "vocals", "guitar", "piano"]
        vals = [0.10, 0.12, 0.13, 0.88, 0.14, 0.15]
        sources = np.stack([np.full((2, 8), v, dtype=np.float32) for v in vals], axis=0)
        stems = extractor.prepare_stems(sources, names, stem_count=6)
        self.assertEqual(list(stems.keys()), ["Drums", "Bass", "Guitar", "Piano", "Other", "Vocals"])
        self.assertTrue(np.allclose(stems["Drums"], 0.10, atol=1e-6))
        self.assertTrue(np.allclose(stems["Bass"], 0.12, atol=1e-6))
        self.assertTrue(np.allclose(stems["Other"], 0.13, atol=1e-6))
        self.assertTrue(np.allclose(stems["Vocals"], 0.88, atol=1e-6))
        self.assertTrue(np.allclose(stems["Guitar"], 0.14, atol=1e-6))
        self.assertTrue(np.allclose(stems["Piano"], 0.15, atol=1e-6))
        self.assertEqual(extractor.model_for_stem_count(4), "htdemucs")
        self.assertEqual(extractor.model_for_stem_count(6), "htdemucs_6s")

    def test_write_stereo_wav_int16_roundtrip_and_atomic(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            out_wav = os.path.join(tmp, "Drums.wav")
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

    def test_write_stereo_flac_int16_roundtrip_and_atomic(self) -> None:
        import soundfile as sf  # type: ignore

        with tempfile.TemporaryDirectory() as tmp:
            out_flac = os.path.join(tmp, "Drums.flac")
            t = np.arange(4410, dtype=np.float32) / 44100.0
            audio = np.stack([0.5 * np.sin(2.0 * np.pi * 220.0 * t), -0.4 * np.cos(2.0 * np.pi * 110.0 * t)], axis=0)
            extractor.write_stereo_flac_int16(out_flac, audio, 44100)

            self.assertTrue(os.path.isfile(out_flac))
            self.assertFalse(os.path.exists(out_flac + ".tmp"))
            info = sf.info(out_flac)
            self.assertEqual(info.format, "FLAC")
            self.assertEqual(info.subtype, "PCM_16")
            self.assertEqual(info.channels, 2)
            self.assertEqual(info.samplerate, 44100)
            self.assertEqual(info.frames, 4410)
            decoded, sr = sf.read(out_flac, dtype="float32")
            self.assertEqual(sr, 44100)
            self.assertTrue(np.allclose(decoded.T, audio, atol=1e-4))

    def _run_local_extraction(self, stem_count: int, expected_files: list) -> None:
        import soundfile as sf  # type: ignore

        with tempfile.TemporaryDirectory() as tmp:
            src_wav = os.path.join(tmp, "test_song.wav")
            out_dir = os.path.join(tmp, f"stems_{stem_count}")

            sr = 44100
            n = int(sr * 1.1)
            t = np.arange(n, dtype=np.float32) / float(sr)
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
                "--stems",
                str(stem_count),
                "--device",
                "cpu",
            ]
            res = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, timeout=180)
            self.assertEqual(res.returncode, 0, f"Extractor ({stem_count}-stem) failed:\nstdout={res.stdout}\nstderr={res.stderr}")

            lines = [ln.strip() for ln in res.stdout.splitlines() if ln.strip()]
            self.assertTrue(any(ln.startswith("TITLE test_song") for ln in lines), lines)
            self.assertTrue(any(ln.startswith("PROGRESS ") for ln in lines), lines)
            self.assertTrue(any(ln.startswith("DONE ") for ln in lines), lines)

            self.assertEqual(sorted(os.listdir(out_dir)), sorted(expected_files))
            frame_counts = set()
            for fname in expected_files:
                fpath = os.path.join(out_dir, fname)
                info = sf.info(fpath)
                self.assertEqual(info.format, "FLAC")
                self.assertEqual(info.subtype, "PCM_16")
                self.assertEqual(info.channels, 2)
                self.assertEqual(info.samplerate, 44100)
                frame_counts.add(info.frames)
            self.assertEqual(len(frame_counts), 1, "All extracted stems must have identical frame counts")
            self.assertGreater(next(iter(frame_counts)), sr)

    def test_end_to_end_4stem_and_6stem_local_flac(self) -> None:
        self._run_local_extraction(4, ["Drums.flac", "Bass.flac", "Other.flac", "Vocals.flac"])
        self._run_local_extraction(6, ["Drums.flac", "Bass.flac", "Guitar.flac", "Piano.flac", "Other.flac", "Vocals.flac"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
