#!/usr/bin/env python3
"""Persistent local Kokoro-82M neural TTS worker for MDinabox.

Protocol (UTF-8 line-based over stdin/stdout):
  Startup -> prints "READY" once the ONNX model is loaded.
  Request -> "<voice>\\t<out_wav_path>\\t<text>[\\t<mode>]\\n"
             where optional <mode> is "" (default), "count", or "cue".
  Reply   -> "OK\\n" or "ERR <message>\\n"
"""

import argparse
import os
import sys
import wave
import numpy as np


CARRIER_SUFFIX = "Thank you very much."


def trim_and_normalize_cue(samples: np.ndarray, sample_rate: int) -> np.ndarray:
    """Trim leading/trailing silence tightly and normalize loudness for click-locked cues."""
    arr = np.asarray(samples, dtype=np.float32)
    if arr.ndim > 1:
        arr = arr.mean(axis=1)
    if arr.size == 0:
        return arr

    abs_arr = np.abs(arr)
    peak = float(abs_arr.max())
    if peak <= 1e-4:
        return arr

    # Tight onset trim so count-in and section cues lock cleanly onto the beat
    lead_thresh = max(0.012, 0.035 * peak)
    trail_thresh = max(0.005, 0.015 * peak)
    above_lead = np.flatnonzero(abs_arr >= lead_thresh)
    above_trail = np.flatnonzero(abs_arr >= trail_thresh)
    if above_lead.size == 0 or above_trail.size == 0:
        return arr

    lead_pad = max(1, int(round(sample_rate * 0.002)))   # 2 ms lookback
    trail_pad = max(1, int(round(sample_rate * 0.018)))  # 18 ms tail
    start = max(0, int(above_lead[0]) - lead_pad)
    end = min(arr.size, int(above_trail[-1]) + 1 + trail_pad)
    out = arr[start:end].copy()
    if out.size == 0:
        return arr

    # Match consistent guide cue loudness (~ -18 dBFS active RMS, capped at -3.5 dBFS peak)
    out_abs = np.abs(out)
    out_peak = float(out_abs.max())
    active = out[out_abs > 0.01]
    target_rms = 0.125
    max_peak = 0.67
    if out_peak > 1e-4:
        gain = max_peak / out_peak
        if active.size > 0:
            rms = float(np.sqrt(np.mean(active * active)))
            if rms > 1e-4:
                gain = min(target_rms / rms, max_peak / out_peak)
        gain = float(np.clip(gain, 0.15, 3.0))
        out *= gain

    # Short click-free ramps (1.5 ms fade-in, 6 ms fade-out)
    fade_in = min(out.size // 4, max(1, int(round(sample_rate * 0.0015))))
    fade_out = min(out.size // 4, max(1, int(round(sample_rate * 0.006))))
    if fade_in > 1:
        out[:fade_in] *= np.linspace(0.0, 1.0, fade_in, dtype=np.float32)
    if fade_out > 1:
        out[-fade_out:] *= np.linspace(1.0, 0.0, fade_out, dtype=np.float32)

    return np.clip(out, -1.0, 1.0)


def _compute_log_spec_frames(
    samples: np.ndarray,
    sample_rate: int,
    hop_ms: int = 10,
    win_ms: int = 25,
    n_bands: int = 24,
) -> tuple[np.ndarray, int]:
    """Compute lightweight log-spaced spectral energy frames for suffix template matching."""
    arr = np.asarray(samples, dtype=np.float32)
    if arr.ndim > 1:
        arr = arr.mean(axis=1)
    hop = max(1, int(round(sample_rate * hop_ms / 1000.0)))
    win = max(16, int(round(sample_rate * win_ms / 1000.0)))
    if arr.size < win:
        return np.zeros((1, n_bands), dtype=np.float32), hop

    n_fft = 1
    while n_fft < win:
        n_fft <<= 1
    hann = np.hanning(win).astype(np.float32)
    n_frames = (arr.size - win) // hop + 1

    freqs = np.fft.rfftfreq(n_fft, 1.0 / float(sample_rate))
    hi_freq = min(7000.0, sample_rate * 0.45)
    edges = np.geomspace(100.0, max(200.0, hi_freq), n_bands + 1)
    masks = np.zeros((n_bands, len(freqs)), dtype=np.float32)
    for b in range(n_bands):
        m = (freqs >= edges[b]) & (freqs < edges[b + 1])
        if np.any(m):
            masks[b, m] = 1.0 / float(np.sum(m))

    # Vectorized framing
    indices = np.arange(win)[None, :] + (np.arange(n_frames) * hop)[:, None]
    frames = arr[indices] * hann[None, :]
    spec = np.abs(np.fft.rfft(frames, n=n_fft, axis=1)) ** 2
    feats = np.log1p((spec @ masks.T) * 1000.0).astype(np.float32)
    return feats, hop


def _resample_frames(feats: np.ndarray, scale: float) -> np.ndarray:
    """Linearly time-scale a 2D feature matrix along the frame axis."""
    if abs(scale - 1.0) < 1e-3 or len(feats) < 3:
        return feats
    new_len = max(4, int(round(len(feats) * scale)))
    src_x = np.linspace(0.0, len(feats) - 1, new_len, dtype=np.float32)
    idx0 = np.floor(src_x).astype(np.int32)
    idx1 = np.minimum(idx0 + 1, len(feats) - 1)
    frac = (src_x - idx0)[:, None]
    return (feats[idx0] * (1.0 - frac) + feats[idx1] * frac).astype(np.float32)


def extract_cue_before_suffix(
    full_samples: np.ndarray,
    suffix_ref: np.ndarray,
    sample_rate: int,
) -> tuple[np.ndarray, float]:
    """Slice the leading cue out of '<Cue>. <CARRIER_SUFFIX>' via multi-scale spectral matching.

    Returns (sliced_samples, best_correlation_score). If no reliable match is found,
    returns (full_samples, -1.0).
    """
    full = np.asarray(full_samples, dtype=np.float32)
    if full.ndim > 1:
        full = full.mean(axis=1)
    ref = np.asarray(suffix_ref, dtype=np.float32)
    if ref.ndim > 1:
        ref = ref.mean(axis=1)

    # Trim leading/trailing silence from the FULL suffix reference so it anchors directly to the end of full_samples
    ref_peak = float(np.max(np.abs(ref))) if ref.size else 0.0
    full_peak = float(np.max(np.abs(full))) if full.size else 0.0
    if ref_peak <= 1e-4 or full_peak <= 1e-4 or full.size < int(sample_rate * 0.25):
        return full, -1.0

    nz_ref = np.flatnonzero(np.abs(ref) > max(0.010, 0.03 * ref_peak))
    nz_full = np.flatnonzero(np.abs(full) > max(0.010, 0.03 * full_peak))
    if nz_ref.size < 16 or nz_full.size < 16:
        return full, -1.0
    ref_start = max(0, int(nz_ref[0]) - int(sample_rate * 0.005))
    ref_end = min(ref.size, int(nz_ref[-1]) + int(sample_rate * 0.005))
    tail_full = ref[ref_start:ref_end]

    f_full, hop = _compute_log_spec_frames(full, sample_rate)
    f_tail_base, _ = _compute_log_spec_frames(tail_full, sample_rate)
    n_full = len(f_full)
    if n_full < 14 or len(f_tail_base) < 6:
        return full, -1.0

    full_active_end_frame = min(n_full, int(nz_full[-1]) // hop + 1)
    min_cue_frames = 18  # >= 180 ms minimum spoken cue duration + lead silence
    end_slack = 8        # suffix end must align within +/-80 ms of full_samples end
    best_score = -1.0
    best_frame = -1

    # Suffix in a 2-sentence utterance is spoken at or slightly faster than standalone speed (<= 1.0x)
    for scale in (0.84, 0.90, 0.95, 1.00):
        f_tail = _resample_frames(f_tail_base, scale)
        m = len(f_tail)
        if n_full <= min_cue_frames + m:
            continue
        t_centered = f_tail - float(np.mean(f_tail))
        t_norm = float(np.linalg.norm(t_centered))
        if t_norm < 1e-6:
            continue

        lo_i = max(min_cue_frames, full_active_end_frame - m - end_slack)
        hi_i = min(n_full - m, full_active_end_frame - m + end_slack)
        if hi_i < lo_i:
            continue

        for i in range(lo_i, hi_i + 1):
            window = f_full[i : i + m]
            w_centered = window - float(np.mean(window))
            w_norm = float(np.linalg.norm(w_centered))
            if w_norm < 1e-6:
                continue
            score = float(np.sum(w_centered * t_centered) / (w_norm * t_norm))
            if score > best_score:
                best_score = score
                best_frame = i

    if best_frame < min_cue_frames or best_score < 0.35:
        return full, best_score

    # Snap the cut point to the deepest local RMS valley right before suffix onset ([-45 ms, +25 ms])
    raw_cut = best_frame * hop
    search_lo = max(int(sample_rate * 0.14), raw_cut - int(sample_rate * 0.045))
    search_hi = min(full.size, raw_cut + int(sample_rate * 0.025))
    win_e = max(16, int(sample_rate * 0.010))
    step_e = max(8, win_e // 2)

    best_cut = raw_cut
    best_energy = float("inf")
    for p in range(search_lo, max(search_lo + 1, search_hi - win_e), step_e):
        e = float(np.mean(full[p : p + win_e] ** 2))
        if e < best_energy:
            best_energy = e
            best_cut = p + win_e // 2

    if best_cut < int(sample_rate * 0.08):
        return full, -1.0
    return full[:best_cut].copy(), best_score


def synthesize_cue_with_carrier(
    kokoro,
    text: str,
    voice: str,
    speed: float,
    lang: str,
    suffix_cache: dict[tuple[str, float, str], tuple[np.ndarray, int]],
) -> tuple[np.ndarray, int]:
    """Synthesize a crisp short guide/count cue inside a natural multi-word carrier sentence.

    Kokoro-82M indexes its voice style vector by phoneme length and tends to add trailing
    vowel artifacts (e.g. 'three-ah') on isolated 1-word inputs. Speaking '<Cue>. Thank you
    very much.' places the cue in full declarative sentence prosody matching normal speech,
    and spectral template matching slices out the exact leading cue cleanly.
    """
    clean = text.strip()
    if not clean:
        return kokoro.create(text, voice=voice, speed=speed, lang=lang)

    # Capitalize the cue and terminate with a period for clean falling declarative cadence
    cue_sentence = clean[0].upper() + clean[1:]
    if cue_sentence[-1] not in ".!?":
        cue_sentence += "."

    cache_key = (voice, round(speed, 3), lang)
    if cache_key not in suffix_cache:
        suffix_cache[cache_key] = kokoro.create(CARRIER_SUFFIX, voice=voice, speed=speed, lang=lang)
    suffix_ref, suffix_sr = suffix_cache[cache_key]

    carrier_text = f"{cue_sentence} {CARRIER_SUFFIX}"
    full_samples, sr = kokoro.create(carrier_text, voice=voice, speed=speed, lang=lang)
    if sr == suffix_sr:
        sliced, score = extract_cue_before_suffix(full_samples, suffix_ref, sr)
        if score >= 0.35 and sliced.size >= int(sr * 0.08):
            return sliced, sr

    # Safe fallback: punctuated single cue with stabilized mid-length voice style when available
    voice_arg = voice
    if hasattr(kokoro, "get_voice_style"):
        try:
            v = kokoro.get_voice_style(voice)
            if isinstance(v, np.ndarray) and v.ndim == 3 and v.shape[0] >= 44:
                ref_style = np.mean(v[24:44], axis=0, keepdims=True)
                voice_arg = np.broadcast_to(ref_style, v.shape).copy()
        except Exception:
            voice_arg = voice
    return kokoro.create(cue_sentence, voice=voice_arg, speed=speed, lang=lang)


def write_wav_int16(path: str, samples: np.ndarray, sample_rate: int) -> None:
    arr = np.asarray(samples, dtype=np.float32)
    if arr.ndim > 1:
        arr = arr.mean(axis=1)
    arr = np.clip(arr, -1.0, 1.0)
    pcm = np.rint(arr * 32767.0).astype("<i2")
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    tmp_path = path + ".tmp"
    with wave.open(tmp_path, "wb") as wf:
        wf.setnchannels(1)
        wf.setsampwidth(2)
        wf.setframerate(int(sample_rate))
        wf.writeframes(pcm.tobytes())
    os.replace(tmp_path, path)


def lang_for_voice(voice: str) -> str:
    if voice.startswith(("bf_", "bm_")):
        return "en-gb"
    return "en-us"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--model", required=True)
    parser.add_argument("--voices", required=True)
    args = parser.parse_args()

    try:
        from kokoro_onnx import Kokoro
        kokoro = Kokoro(args.model, args.voices)
    except Exception as exc:
        sys.stdout.write(f"ERR init: {exc}\n")
        sys.stdout.flush()
        return 1

    sys.stdout.write("READY\n")
    sys.stdout.flush()

    suffix_cache: dict[tuple[str, float, str], tuple[np.ndarray, int]] = {}

    for raw_line in sys.stdin:
        line = raw_line.rstrip("\r\n")
        if not line:
            continue
        if line == "QUIT":
            break
        parts = line.split("\t")
        if len(parts) < 3 or len(parts) > 4:
            sys.stdout.write("ERR malformed request\n")
            sys.stdout.flush()
            continue

        voice, out_path, text = parts[0], parts[1], parts[2]
        mode = parts[3].strip().lower() if len(parts) == 4 else ""
        lang = lang_for_voice(voice)
        speed = 1.04 if mode == "count" else (1.02 if mode == "cue" else 1.0)
        try:
            if mode in ("count", "cue"):
                samples, sr = synthesize_cue_with_carrier(
                    kokoro, text, voice, speed, lang, suffix_cache
                )
                samples = trim_and_normalize_cue(samples, sr)
            else:
                samples, sr = kokoro.create(
                    text,
                    voice=voice,
                    speed=speed,
                    lang=lang,
                )
            write_wav_int16(out_path, samples, sr)
            sys.stdout.write("OK\n")
            sys.stdout.flush()
        except Exception as exc:
            sys.stdout.write(f"ERR {exc}\n")
            sys.stdout.flush()

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
