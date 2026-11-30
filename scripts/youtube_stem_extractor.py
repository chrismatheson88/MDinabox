#!/usr/bin/env python3
"""Download audio from a YouTube URL (or local file) and separate it into three
phase-locked stereo WAV stems tailored for Tracks:

  1. Drums.wav       - Drums / unpitched percussion (excluded from pitch shift)
  2. Instruments.wav - All non-drum, non-vocal instrumentation (pitch-shifted)
  3. Vocals.wav      - Isolated vocals (pitch-shifted; mute or use for rehearsal)

Stdout protocol (UTF-8 line-based, flushed immediately):
  TITLE <title>
  PROGRESS <0..100> <message>
  DONE <output_dir>
  ERR <message>
"""

import argparse
import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile
import urllib.parse
import wave
from typing import Callable, List, Optional, Tuple

import numpy as np


def parse_macos_version() -> Tuple[int, int]:
    ver_str = platform.mac_ver()[0]
    if not ver_str:
        return (0, 0)
    parts = ver_str.split(".")
    try:
        major = int(parts[0])
        minor = int(parts[1]) if len(parts) > 1 else 0
        return (major, minor)
    except ValueError:
        return (0, 0)


def is_mps_safe_for_demucs(torch_mod) -> bool:
    """Return True only when PyTorch MPS is available and safe on this macOS version.

    PyTorch 2.15+ MPS linear ops invoke -[MPSNDArray arrayViewWithShape:strides:],
    which was introduced in macOS 15 (Sequoia) and aborts with NSException on macOS 14.
    """
    if not (hasattr(torch_mod.backends, "mps") and torch_mod.backends.mps.is_available()):
        return False
    if sys.platform == "darwin":
        major, _ = parse_macos_version()
        if major > 0 and major < 15:
            return False
    return True


def emit(line: str) -> None:
    # Ensure single-line protocol messages
    clean = line.replace("\r", " ").replace("\n", " ").strip()
    sys.stdout.write(clean + "\n")
    sys.stdout.flush()


def emit_progress(percent: int, message: str) -> None:
    pct = max(0, min(100, int(percent)))
    emit(f"PROGRESS {pct} {message}")


def is_supported_youtube_url(url: str) -> bool:
    if not url:
        return False
    try:
        parsed = urllib.parse.urlparse(url.strip())
    except Exception:
        return False
    if parsed.scheme not in ("http", "https"):
        return False
    host = (parsed.hostname or "").lower()
    allowed_hosts = {
        "youtube.com",
        "www.youtube.com",
        "m.youtube.com",
        "music.youtube.com",
        "youtu.be",
        "www.youtu.be",
    }
    if host not in allowed_hosts:
        return False
    if host.endswith("youtu.be"):
        return len(parsed.path.strip("/")) > 0
    path = parsed.path or ""
    if path == "/watch":
        qs = urllib.parse.parse_qs(parsed.query)
        return bool(qs.get("v", [""])[0].strip())
    if path.startswith(("/shorts/", "/live/", "/embed/")):
        return len(path.split("/")) >= 3 and bool(path.split("/")[2].strip())
    return False


def find_ffmpeg() -> str:
    candidates = [
        shutil.which("ffmpeg"),
        "/opt/homebrew/bin/ffmpeg",
        "/usr/local/bin/ffmpeg",
    ]
    for c in candidates:
        if c and os.path.isfile(c) and os.access(c, os.X_OK):
            return c
    try:
        import imageio_ffmpeg  # type: ignore

        exe = imageio_ffmpeg.get_ffmpeg_exe()
        if exe and os.path.isfile(exe):
            return exe
    except Exception:
        pass
    raise RuntimeError(
        "ffmpeg not found. Install imageio-ffmpeg in .venv or install ffmpeg via Homebrew."
    )


def combine_stems(
    sources: np.ndarray, source_names: List[str]
) -> Tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Combine separated stems into (drums, instruments, vocals).

    Args:
        sources: Array of shape (num_sources, channels, frames), float32/float64.
        source_names: List of stem names matching axis 0 (e.g. ['drums', 'bass', 'other', 'vocals']).

    Returns:
        Tuple (drums, instruments, vocals), each float32 with shape (channels, frames).
        If peak exceeds 0.99, all outputs share a single attenuation scale factor
        to prevent clipping while preserving exact relative mix balance.
    """
    arr = np.asarray(sources, dtype=np.float32)
    if arr.ndim != 3:
        raise ValueError(f"Expected 3D sources array (stems, channels, frames), got shape {arr.shape}")
    if arr.shape[0] != len(source_names):
        raise ValueError("Length of source_names does not match sources.shape[0]")

    lower_names = [n.strip().lower() for n in source_names]
    if "drums" not in lower_names:
        raise ValueError(f"Model sources {source_names} do not include a 'drums' stem")

    drums_idx = lower_names.index("drums")
    drums = arr[drums_idx].copy()

    vocals = np.zeros_like(drums, dtype=np.float32)
    instruments = np.zeros_like(drums, dtype=np.float32)
    included_any_inst = False
    for idx, name in enumerate(lower_names):
        if name == "drums":
            continue
        if name in ("vocals", "vocal"):
            vocals += arr[idx]
            continue
        instruments += arr[idx]
        included_any_inst = True

    if not included_any_inst:
        raise ValueError(f"Model sources {source_names} do not include non-drum instrumental stems")

    peak = float(max(np.max(np.abs(drums)), np.max(np.abs(instruments)), np.max(np.abs(vocals))))
    if peak > 0.99:
        scale = 0.99 / peak
        drums *= scale
        instruments *= scale
        vocals *= scale

    return drums, instruments, vocals


def write_stereo_wav_int16(path: str, audio: np.ndarray, sample_rate: int) -> None:
    """Atomically write a (channels, frames) float array as 16-bit PCM stereo WAV."""
    arr = np.asarray(audio, dtype=np.float32)
    if arr.ndim == 1:
        stereo = np.stack([arr, arr], axis=1)
    elif arr.ndim == 2:
        if arr.shape[0] == 1:
            stereo = np.repeat(arr, 2, axis=0).T
        elif arr.shape[0] == 2:
            stereo = arr.T
        elif arr.shape[1] == 2:
            stereo = arr
        else:
            # Mix down >2 channels to stereo
            stereo = np.stack([arr[0], arr[1]], axis=1)
    else:
        raise ValueError(f"Unsupported audio shape {arr.shape}")

    stereo = np.clip(stereo, -1.0, 1.0)
    pcm = np.rint(stereo * 32767.0).astype("<i2")

    out_dir = os.path.dirname(os.path.abspath(path))
    os.makedirs(out_dir, exist_ok=True)
    tmp_path = path + ".tmp"
    with wave.open(tmp_path, "wb") as wf:
        wf.setnchannels(2)
        wf.setsampwidth(2)
        wf.setframerate(int(sample_rate))
        wf.writeframes(pcm.tobytes())
    os.replace(tmp_path, path)


def convert_to_wav_44100(ffmpeg_exe: str, src_path: str, dst_wav: str) -> None:
    cmd = [
        ffmpeg_exe,
        "-y",
        "-loglevel",
        "error",
        "-i",
        src_path,
        "-vn",
        "-ac",
        "2",
        "-ar",
        "44100",
        "-c:a",
        "pcm_f32le",
        dst_wav,
    ]
    res = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if res.returncode != 0:
        err = (res.stderr or "").strip()
        raise RuntimeError(f"ffmpeg audio conversion failed: {err or res.returncode}")


def download_youtube_audio(
    url: str,
    work_dir: str,
    ffmpeg_exe: str,
    on_progress: Callable[[int, str], None],
) -> Tuple[str, str]:
    try:
        import yt_dlp  # type: ignore
    except ImportError as exc:
        raise RuntimeError(
            "yt-dlp is not installed in .venv. Run: .venv/bin/python3 -m pip install yt-dlp"
        ) from exc

    last_pct = [5]

    def hook(d: dict) -> None:
        status = d.get("status")
        if status == "downloading":
            total = d.get("total_bytes") or d.get("total_bytes_estimate") or 0
            downloaded = d.get("downloaded_bytes") or 0
            if total > 0:
                frac = min(1.0, max(0.0, float(downloaded) / float(total)))
                pct = 5 + int(frac * 23.0)
                if pct > last_pct[0]:
                    last_pct[0] = pct
                    on_progress(pct, f"Downloading audio ({int(frac * 100)}%)...")
        elif status == "finished":
            on_progress(29, "Download complete, decoding audio...")

    out_template = os.path.join(work_dir, "source.%(ext)s")
    ydl_opts = {
        "format": "bestaudio/best",
        "noplaylist": True,
        "quiet": True,
        "no_warnings": True,
        "noprogress": True,
        "outtmpl": out_template,
        "ffmpeg_location": ffmpeg_exe,
        "progress_hooks": [hook],
    }

    on_progress(5, "Fetching YouTube audio stream...")
    with yt_dlp.YoutubeDL(ydl_opts) as ydl:
        info = ydl.extract_info(url, download=True)
        title = (info.get("title") or "").strip() if isinstance(info, dict) else ""
        downloaded_path = ydl.prepare_filename(info)

    if not os.path.isfile(downloaded_path):
        # Fallback scan in case yt-dlp changed extension
        for fname in os.listdir(work_dir):
            if fname.startswith("source."):
                candidate = os.path.join(work_dir, fname)
                if os.path.isfile(candidate):
                    downloaded_path = candidate
                    break

    if not os.path.isfile(downloaded_path):
        raise RuntimeError("Failed to locate downloaded audio file.")

    return downloaded_path, title


def separate_wav_with_demucs(
    wav_path: str,
    output_dir: str,
    model_name: str,
    device_pref: str,
    on_progress: Callable[[int, str], None],
) -> Tuple[str, str, str]:
    try:
        import soundfile as sf  # type: ignore
        import torch  # type: ignore
        from demucs.apply import apply_model  # type: ignore
        from demucs.pretrained import get_model  # type: ignore
    except ImportError as exc:
        raise RuntimeError(
            f"Missing stem-separation dependency ({exc}). "
            "Install with: .venv/bin/python3 -m pip install torch torchaudio demucs soundfile"
        ) from exc

    on_progress(35, f"Loading Demucs model ({model_name})...")
    model = get_model(model_name)
    model.eval()

    audio_data, sr = sf.read(wav_path, dtype="float32", always_2d=True)
    if audio_data.size == 0:
        raise RuntimeError("Decoded audio file is empty.")

    # (frames, channels) -> (channels, frames)
    wav_np = audio_data.T
    if wav_np.shape[0] == 1:
        wav_np = np.repeat(wav_np, 2, axis=0)
    elif wav_np.shape[0] > 2:
        wav_np = wav_np[:2, :]

    wav_tensor = torch.from_numpy(np.ascontiguousarray(wav_np)).unsqueeze(0)  # (1, 2, frames)

    target_sr = int(getattr(model, "samplerate", 44100))
    if sr != target_sr:
        try:
            import torchaudio  # type: ignore

            wav_tensor = torchaudio.functional.resample(wav_tensor, sr, target_sr)
            sr = target_sr
        except Exception:
            pass

    if device_pref == "auto":
        device = "mps" if is_mps_safe_for_demucs(torch) else "cpu"
    else:
        device = device_pref

    total_frames = max(1, int(wav_tensor.shape[-1]))
    last_sep_pct = [42]

    def _run_model(run_device: str):
        on_progress(42, f"Separating Drums & Instruments on {run_device.upper()}...")

        def _cb(info: dict) -> None:
            if info.get("state") != "end":
                return
            num_models = max(1, int(info.get("models", 1)))
            model_idx = max(0, int(info.get("model_idx_in_bag", 0)))
            seg_offset = max(0, int(info.get("segment_offset", 0)))
            seg_sec = float(getattr(model, "segment", 7.8) or 7.8)
            seg_frames = max(1, int(seg_sec * target_sr))
            model_frac = min(1.0, float(seg_offset + seg_frames) / float(total_frames))
            overall_frac = min(1.0, (float(model_idx) + model_frac) / float(num_models))
            pct = 42 + int(overall_frac * 50.0)
            if pct > last_sep_pct[0]:
                last_sep_pct[0] = pct
                on_progress(
                    pct,
                    f"Separating Drums & Instruments ({int(overall_frac * 100)}%)...",
                )

        with torch.no_grad():
            return apply_model(
                model,
                wav_tensor,
                device=run_device,
                shifts=1,
                split=True,
                overlap=0.25,
                progress=False,
                callback=_cb,
            )

    try:
        estimates = _run_model(device)
    except Exception as exc:
        if device != "cpu":
            last_sep_pct[0] = 42
            on_progress(42, f"GPU separation unavailable ({exc}), retrying on CPU...")
            estimates = _run_model("cpu")
        else:
            raise

    # estimates shape: (1, num_sources, channels, frames)
    sources_np = estimates[0].detach().cpu().numpy()
    source_names = list(getattr(model, "sources", ["drums", "bass", "other", "vocals"]))

    on_progress(93, "Mixing Drums.wav, Instruments.wav & Vocals.wav...")
    drums, instruments, vocals = combine_stems(sources_np, source_names)

    os.makedirs(output_dir, exist_ok=True)
    drums_path = os.path.join(output_dir, "Drums.wav")
    instruments_path = os.path.join(output_dir, "Instruments.wav")
    vocals_path = os.path.join(output_dir, "Vocals.wav")

    on_progress(95, "Writing Drums.wav...")
    write_stereo_wav_int16(drums_path, drums, sr)
    on_progress(97, "Writing Instruments.wav...")
    write_stereo_wav_int16(instruments_path, instruments, sr)
    on_progress(99, "Writing Vocals.wav...")
    write_stereo_wav_int16(vocals_path, vocals, sr)

    return drums_path, instruments_path, vocals_path


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(description="Extract Drums.wav and Instruments.wav from YouTube or local audio")
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--url", help="YouTube video URL")
    group.add_argument("--input-file", help="Local audio file path")
    parser.add_argument("--output-dir", required=True, help="Directory to write Drums.wav and Instruments.wav")
    parser.add_argument("--model", default="htdemucs", help="Demucs model name (default: htdemucs)")
    parser.add_argument("--device", default="auto", choices=["auto", "mps", "cpu"])
    args = parser.parse_args(argv)

    work_dir = tempfile.mkdtemp(prefix="tracks_yt_work_")
    try:
        ffmpeg_exe = find_ffmpeg()

        if args.url:
            url = args.url.strip()
            if not is_supported_youtube_url(url):
                emit("ERR Please enter a valid YouTube link (youtube.com or youtu.be).")
                return 1
            src_audio, title = download_youtube_audio(url, work_dir, ffmpeg_exe, emit_progress)
            if title:
                emit(f"TITLE {title}")
        else:
            src_audio = os.path.abspath(args.input_file)
            if not os.path.isfile(src_audio):
                emit(f"ERR Input audio file not found: {src_audio}")
                return 1
            title = os.path.splitext(os.path.basename(src_audio))[0]
            if title:
                emit(f"TITLE {title}")
            emit_progress(25, "Preparing local audio...")

        emit_progress(31, "Converting audio to 44.1 kHz stereo WAV...")
        decoded_wav = os.path.join(work_dir, "decoded_44100.wav")
        convert_to_wav_44100(ffmpeg_exe, src_audio, decoded_wav)

        out_dir = os.path.abspath(args.output_dir)
        separate_wav_with_demucs(decoded_wav, out_dir, args.model, args.device, emit_progress)

        emit_progress(100, "Extracted Drums.wav, Instruments.wav, and Vocals.wav")
        emit(f"DONE {out_dir}")
        return 0
    except KeyboardInterrupt:
        emit("ERR Extraction cancelled.")
        return 130
    except Exception as exc:
        msg = re.sub(r"\s+", " ", str(exc)).strip()
        emit(f"ERR {msg or 'Stem extraction failed'}")
        return 1
    finally:
        shutil.rmtree(work_dir, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
