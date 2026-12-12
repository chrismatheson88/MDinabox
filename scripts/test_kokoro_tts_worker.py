#!/usr/bin/env python3
"""Unit & protocol tests for scripts/kokoro_tts_worker.py."""

import io
import os
import subprocess
import sys
import tempfile
import types
import unittest
import wave
from pathlib import Path
from unittest import mock

import numpy as np

SCRIPTS_DIR = Path(__file__).resolve().parent
PROJECT_ROOT = SCRIPTS_DIR.parent
sys.path.insert(0, str(SCRIPTS_DIR))

import kokoro_tts_worker as worker  # noqa: E402


class KokoroTtsWorkerTests(unittest.TestCase):
    def test_lang_for_voice(self):
        self.assertEqual(worker.lang_for_voice("af_heart"), "en-us")
        self.assertEqual(worker.lang_for_voice("am_michael"), "en-us")
        self.assertEqual(worker.lang_for_voice("bf_emma"), "en-gb")
        self.assertEqual(worker.lang_for_voice("bm_george"), "en-gb")

    def test_write_wav_int16_mono_clipping_and_atomic_replace(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            out_wav = os.path.join(tmpdir, "nested", "out.wav")
            samples = np.array([-1.5, -1.0, 0.0, 0.5, 1.0, 2.0], dtype=np.float32)
            worker.write_wav_int16(out_wav, samples, 24000)

            self.assertTrue(os.path.exists(out_wav))
            self.assertFalse(os.path.exists(out_wav + ".tmp"))

            with wave.open(out_wav, "rb") as wf:
                self.assertEqual(wf.getnchannels(), 1)
                self.assertEqual(wf.getsampwidth(), 2)
                self.assertEqual(wf.getframerate(), 24000)
                self.assertEqual(wf.getnframes(), len(samples))
                pcm = np.frombuffer(wf.readframes(len(samples)), dtype="<i2")

            self.assertEqual(pcm[0], -32767)
            self.assertEqual(pcm[1], -32767)
            self.assertEqual(pcm[2], 0)
            self.assertAlmostEqual(int(pcm[3]), 16384, delta=1)
            self.assertEqual(pcm[4], 32767)
            self.assertEqual(pcm[5], 32767)

    def test_write_wav_int16_stereo_downmix(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            out_wav = os.path.join(tmpdir, "stereo_downmix.wav")
            stereo = np.array([[0.8, 0.2], [-0.4, 0.4]], dtype=np.float32)
            worker.write_wav_int16(out_wav, stereo, 48000)

            with wave.open(out_wav, "rb") as wf:
                self.assertEqual(wf.getnchannels(), 1)
                self.assertEqual(wf.getframerate(), 48000)
                pcm = np.frombuffer(wf.readframes(2), dtype="<i2")

            self.assertAlmostEqual(int(pcm[0]), round(0.5 * 32767), delta=1)
            self.assertEqual(pcm[1], 0)

    def test_extract_cue_before_suffix_slices_exact_boundary(self):
        sr = 24000
        # Build a distinctive synthetic cue (300ms chirp 220->520Hz), 60ms pause, and suffix (600ms multi-tone 800/1400/2400Hz)
        t_cue = np.linspace(0.0, 0.30, int(sr * 0.30), dtype=np.float32)
        cue = (0.35 * np.sin(2.0 * np.pi * (220.0 + 600.0 * t_cue) * t_cue)).astype(np.float32)
        gap = np.zeros(int(sr * 0.06), dtype=np.float32)
        t_suf = np.linspace(0.0, 0.60, int(sr * 0.60), dtype=np.float32)
        suffix = (
            0.22 * np.sin(2.0 * np.pi * 880.0 * t_suf)
            + 0.16 * np.sin(2.0 * np.pi * 1550.0 * t_suf) * (0.5 + 0.5 * np.sin(2.0 * np.pi * 6.0 * t_suf))
            + 0.12 * np.sin(2.0 * np.pi * 2600.0 * t_suf)
        ).astype(np.float32)

        full = np.concatenate([cue, gap, suffix])
        sliced, score = worker.extract_cue_before_suffix(full, suffix, sr)
        self.assertGreater(score, 0.70)
        # Should cut cleanly in the pause between 0.28s and 0.37s (preserving full cue, dropping suffix)
        self.assertGreater(sliced.size, int(sr * 0.28))
        self.assertLess(sliced.size, int(sr * 0.38))

    def test_trim_and_normalize_cue_strips_leading_silence(self):
        sr = 24000
        silence = np.zeros(sr // 5, dtype=np.float32)  # 200 ms leading silence
        t = np.linspace(0.0, 0.1, sr // 10, dtype=np.float32)
        tone = 0.25 * np.sin(2.0 * np.pi * 440.0 * t).astype(np.float32)
        raw = np.concatenate([silence, tone, silence])
        trimmed = worker.trim_and_normalize_cue(raw, sr)
        # Should be much shorter than raw (0.5s) and start nearly immediately (~2ms pad)
        self.assertLess(trimmed.size, int(sr * 0.15))
        self.assertGreater(float(np.abs(trimmed[:200]).max()), 0.05)

    def test_main_line_protocol_with_mocked_kokoro(self):
        created_calls = []

        class FakeKokoro:
            def __init__(self, model, voices):
                self.model = model
                self.voices = voices

            def create(self, text, voice, speed=1.0, lang="en-us"):
                created_calls.append((text, voice, speed, lang))
                if text == "__BOOM__":
                    raise RuntimeError("synth boom")
                return np.linspace(-0.25, 0.25, 240, dtype=np.float32), 24000

        fake_mod = types.ModuleType("kokoro_onnx")
        fake_mod.Kokoro = FakeKokoro

        with tempfile.TemporaryDirectory() as tmpdir:
            out_wav = os.path.join(tmpdir, "song.wav")
            stdin_payload = "\n".join([
                "",
                "malformed_no_tabs",
                f"bf_emma\t{out_wav}\tHouse of the Lord",
                f"af_heart\t{out_wav}\t__BOOM__",
                "QUIT",
            ]) + "\n"

            fake_stdout = io.StringIO()
            with mock.patch.dict(sys.modules, {"kokoro_onnx": fake_mod}), \
                 mock.patch.object(sys, "argv", ["kokoro_tts_worker.py", "--model", "m.onnx", "--voices", "v.bin"]), \
                 mock.patch.object(sys, "stdin", io.StringIO(stdin_payload)), \
                 mock.patch.object(sys, "stdout", fake_stdout):
                rc = worker.main()

            self.assertEqual(rc, 0)
            lines = fake_stdout.getvalue().splitlines()
            self.assertEqual(lines[0], "READY")
            self.assertEqual(lines[1], "ERR malformed request")
            self.assertEqual(lines[2], "OK")
            self.assertTrue(lines[3].startswith("ERR synth boom"))
            self.assertEqual(len(created_calls), 2)
            self.assertEqual(created_calls[0], ("House of the Lord", "bf_emma", 1.0, "en-gb"))
            self.assertTrue(os.path.exists(out_wav))

    def test_live_kokoro_subprocess_if_weights_present(self):
        model_path = PROJECT_ROOT / "assets" / "tts" / "kokoro-v1.0.int8.onnx"
        voices_path = PROJECT_ROOT / "assets" / "tts" / "voices-v1.0.bin"
        if not (model_path.exists() and voices_path.exists()):
            self.skipTest("Optional local Kokoro ONNX weights not present")

        with tempfile.TemporaryDirectory() as tmpdir:
            out_wav = os.path.join(tmpdir, "live_smoke.wav")
            with subprocess.Popen(
                [sys.executable, str(SCRIPTS_DIR / "kokoro_tts_worker.py"),
                 "--model", str(model_path), "--voices", str(voices_path)],
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
            ) as proc:
                try:
                    ready = proc.stdout.readline().strip()
                    self.assertEqual(ready, "READY")
                    proc.stdin.write(f"af_heart\t{out_wav}\tAmazing Grace\n")
                    proc.stdin.flush()
                    reply = proc.stdout.readline().strip()
                    self.assertEqual(reply, "OK")
                    proc.stdin.write("QUIT\n")
                    proc.stdin.flush()
                    proc.wait(timeout=10)
                finally:
                    if proc.poll() is None:
                        proc.kill()

            with wave.open(out_wav, "rb") as wf:
                self.assertEqual(wf.getnchannels(), 1)
                self.assertEqual(wf.getsampwidth(), 2)
                self.assertGreater(wf.getnframes(), 4000)


if __name__ == "__main__":
    unittest.main(verbosity=2)
