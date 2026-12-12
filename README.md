# MDinabox

MDinabox is a high-performance, real-time desktop music library, set list manager, multi-channel backing track player, metronome/guide engine, ChordPro chart viewer, and LAN stage display server built with native C++17 and JUCE 8.

## Features

- **Auto-Saving Music Library**:
  - Manage songs with title, artist, tempo, key, time signature, ChordPro chord sheet, and notes — edits auto-save automatically with no manual Save button needed.
  - Instant multi-word search bar above the song list, auto-selection of the top song on open, quick **Add to Set** support, and confirmation prompts before deleting songs or removing arrangements.
- **Multiple Arrangements (Tracks, Trackless, or "Just click")**:
  - Attach multiple WAV, FLAC, MP3, or M4A stem folders per song as named arrangements (e.g., *Full Band*, *Acoustic*, *Short Ending*), create **click/guide-only arrangements** with sections and tempo maps, or switch any song to **"Just click"** mode directly on the Live screen.
  - **YouTube & Local AI Stem Separation**: Extract 4-stem (Drums, Bass, Other, Vocals) or 6-stem (Drums, Bass, Guitar, Piano, Other, Vocals) lossless FLAC stems directly from a YouTube URL or local audio file inside the arrangement editor.
  - **Unified Add / Edit Arrangement Editor** with three tabs:
    - **Track Sections**: Spoken section cues, bar lengths, **From ChordPro** section suggestion import, and **Pre Song** support (loops continuously by default with zero backing audio until loop is turned off, followed by a user-length **Count** section that trims excess pre-roll audio cleanly if shorter than the pre-roll).
    - **Tempo Map**: Step and linear-ramp tempo automation plus Standard MIDI (`.mid`) tempo map import.
    - **Beat Grid Anchor**: Interactive waveform editor with Auto-BPM detection and live click preview to align any beat/section downbeat cleanly.
  - Configurable external audio storage directory and optional lossless FLAC compression in **Settings**, plus full multi-line duration mismatch warnings when stem lengths differ.
- **ChordPro Charts & Collapsible Live Lyrics Panel**:
  - Import, view, transpose, and live-edit ChordPro (`.cho`, `.chopro`, `.crd`, `.pro`, `.txt`) charts per song with fast debounced preview rendering.
  - Repeated title-only sections and `{chorus}` directives automatically reuse lyrics/chords from the matching populated section.
  - Collapsible right-hand **Live Lyrics / Chords** teleprompter on the **Live** screen (toggled via an attached vertical `LYRICS` tab) with **Both**, **Lyrics Only**, and **Chords Only** modes, smooth section-synced scrolling, count-in highlighting, and automatic exclusion of `Pre Song` sections.
- **LAN Stage Display & QR Code**:
  - Built-in local HTTP + Server-Sent Events server (`StageDisplayServer`) streaming live song metadata, transposed ChordPro teleprompter, NOW/NEXT banner, beat pulse, setlist, and waveform to phones, tablets, and stage monitors on your local network.
  - Landing page at `/views` with one-tap view cards (**Full Band**, **Lyrics**, **Band Chords**, **MD / Drums**) and a scannable QR code right in **Settings**.
  - Per-viewer customization drawer (theme, font size, line spacing, personal capo on chord views, and wider chord spacing in Chords Only mode).
- **Low-Memory Disk Streaming & Automatic Sample-Rate Sync**:
  - Stems stream in chunks from disk with background prefetch and automatic cache eviction to keep RAM and CPU usage low.
  - Phase-locked real-time sample-rate resampling ensures 44.1 kHz stems stay 100% locked to the click on 48 kHz devices (such as AirPods, MacBook speakers, and 48 kHz audio interfaces), automatically reloading when switching output devices.
- **Live Performance View (`Live`)**:
  - Opens maximised with a compact left-hand setlist sidebar: set picker (with set dates & times as muted subtitles), date/time pickers, **New Set**, **Duplicate Set**, **Delete Set**, searchable **Add song to set...** dropdown (appends at the bottom without interrupting your current song), and drag-to-reorder songs.
  - **Setlist Overrides & Save to Library**: Live BPM, Key, and Time Signature changes highlight in amber with `*` in the setlist; click **Save changes to library** in the top-right to commit click/trackless edits back to your Library defaults.
  - **Real-Time Pitch & Tempo Shifting**: Transpose keys live (`±6` semitones via Signalsmith Stretch, automatically excluding drums, percussion, FX, click, and guide stems), adjust tempo live (`±10 BPM` on tracks, `20–300 BPM` click-only), or use **Tap Tempo**.
  - **Direct Section Navigation, Pre Song Loop, Fade-Out Stop & Click Restart**:
    - Click any section directly on the timeline (or use `◀◀` / `↻` / `▶▶`) to pre-select a starting section with a 1-bar count-in or queue a seamless live jump/repeat.
    - Songs starting with **Pre Song** automatically loop until Repeat/Loop is toggled off, flowing straight into `Count` and the song.
    - Dedicated **Fade-Out Stop** button performs a smooth 4-second raised-cosine fade-out (click again to stop immediately).
    - In **"Just click"** mode, toggle **Loop** to end cleanly at the end of the current bar, or press **Back to Start** (`↺`) to temporarily cancel the loop, restart the full count-in at the end of the bar, and reinstate looping afterward.
  - **Now & Next Stage Banner, Solo Safety & Sleep Prevention**: Large live section status banner, prominent solo-active warning indicator, and automatic macOS display/idle sleep prevention during playback.
  - **Song-to-Song Transitions**: Per-song **At end:** transition dropdown (**Stay in current song**, **Cue next song**, **Autoplay next song**, or **Crossfade** with a 1–4 bar stepper and smooth cosine fade-out tail).
  - **Full-Height Live Mixer & Metering**: Vertical Master, Click (with **Accent**, **8ths**, and **16ths** toggles and subdivision faders), Guide, and per-track stem faders (scroll-wheel disabled to prevent accidental bumps), compact click-to-open channel routing buttons below each fader (stereo pairs with correlation-aware mono fallback), and 30 FPS multi-channel output peak meters.
- **Metronome, Click Packs & Guide Voices**:
  - Standard and compound meters (`4/4`, `3/4`, `6/8`, `12/8`, `2/4`, `5/4`, `7/8`) with spoken count-ins (`1,-,2,-,1,2,3,4` in 4/4; single beat-1 accent and `1,-,-,2,-,-,1,2,3,4,5,6` count-in in 6/8) and spoken section guide cues.
  - Toggleable bar-1 **Accent** (when deselected, all main beats play the normal click) with +6 dB headroom boost on accent and normal clicks.
  - Selectable click sound packs (`tone`, `Classic`, `Blip`) and guide voice packs (`female`, `playback_female`).
  - **Offline Neural Song Announcements**: Optional Guide-channel text-to-speech announces the song name when you select or transition to a song, powered by local Kokoro-82M neural voices (loudness-matched to guide cues, with voice picker & Test button in Settings and automatic macOS system voice fallback).
- **MIDI Learn & Keyboard Shortcuts**:
  - Bind external MIDI controllers (Note, CC, Program Change) and customizable keyboard shortcuts in **Settings** for hands-free live transport and section control.
- **Library Backup & Restore (`.zip`)**:
  - Export your entire library (SQLite database, songs, arrangements, stems, ChordPro charts, and setlists) to a single portable `.zip` backup and restore from **Settings**.
- **Built-In Help, Interactive Guided Tour & Printable User Guide**:
  - Click the **`?`** button in the top header (or press `F1` / `Cmd+/`) to open the searchable in-app User Guide with your live active Keyboard Shortcuts & MIDI bindings, replay the 8-step interactive Spotlight Guided Tour, or open the print/PDF-ready manual (also available at [docs/USER_GUIDE.md](docs/USER_GUIDE.md) and `/help` on Stage Display).
- **Self-Contained & Offline**:
  - Default click/voice audio, Stage Display web app, and icons are embedded into `MDinabox.app`, backed by a local WAL-mode SQLite3 database (`song_library.sqlite3`).

## Quick Start (macOS)

### Prerequisites
- macOS with Xcode Command Line Tools installed (`clang++`, `make`)
- CMake 3.22+ (`.venv/bin/cmake` or system `cmake`)
- Optional for local neural TTS voices and AI stem extraction: `.venv/bin/python3` with `kokoro-onnx` (plus model files in `assets/tts/`) and `yt-dlp` / `demucs` for `scripts/youtube_stem_extractor.py`

### Build and Launch

```bash
# Configure with CMake (defaults to Release with -O3 DSP optimizations)
.venv/bin/cmake -B build -S .

# Build the MDinabox application and automated tests
make -C build MDinabox DatabaseTests AudioEngineTests AppIntegrationTests -j 8

# Run automated tests
./build/DatabaseTests
./build/AudioEngineTests
./build/AppIntegrationTests

# Sync the Release app bundle to the standard launch/Relaunch path
rm -rf build/MDinabox_artefacts/MDinabox.app && cp -R build/MDinabox_artefacts/Release/MDinabox.app build/MDinabox_artefacts/MDinabox.app && touch build/MDinabox_artefacts/MDinabox.app

# Launch MDinabox
open build/MDinabox_artefacts/MDinabox.app
```

## Project Structure

- `Source/` — Native C++17 application code:
  - `Audio/` — Real-time multi-channel engine (`AudioEngine`), chunked disk streamer & resampler (`StreamingAudioTrack`), `Metronome`, `TempoMap`, `MidiTempoImporter`, `PitchShiftUtils`, `SectionJumpUtils` (section jumps, Pre Song spans, transitions, Now/Next banner, `ClickLoopController`), `TapTempoUtils`, and `BpmDetector`.
  - `Database/` — SQLite3 WAL persistence layer (`DatabaseService`) with migrations, bulk queries, targeted updates, and atomic transactions.
  - `Models/` — Domain structs (`Song`, `SongArrangement`, `SongSection`, `TempoPoint`, `SongTrack`, `Setlist`, `SetlistEntry`, `MidiBinding`, `AvailableSections`, `ChordProParser`, `StageViewPreset`).
  - `Services/` — Audio file inspection/storage/FLAC compression (`AudioAttachmentService`), ChordPro storage (`ChordProService`), MIDI/keyboard control surface (`ControlSurfaceService`), `.zip` backup/restore (`LibraryBackupService`), LAN HTTP/SSE stage server (`StageDisplayServer`), and YouTube/local AI stem extraction (`YouTubeStemService`).
  - `UI/` — Views (`LibraryView`, `OpenSetView`, `SettingsView`) and widgets (`TransportComponent`, `BeatPlayheadComponent`, `AnchorWaveformComponent`, `ChordSheetViewerComponent`, `LiveChordPanelComponent`, `OutputMeterComponent`, `CalendarPopupComponent`, `TimePopupComponent`).
  - `Common/` — Dark theme & attached tab styling (`AppTheme`), offline QR generator (`QrCodeGenerator`), macOS dock icon helper (`MacDockIcon`), and macOS sleep assertion helper (`MacSleepAssertion`).
  - `Tests/` — Automated C++ test suites (`DatabaseTests`, `AudioEngineTests`, `AppIntegrationTests`).
- `scripts/` — Local Python helper workers & tests (`kokoro_tts_worker.py`, `youtube_stem_extractor.py`).
- `assets/` — Click packs, guide/count-in voice packs, Stage Display web app (`stage_display/stage.html`), and app icons/logo.
- `ThirdParty/` — JUCE 8 (auto-fetched if not present) and Signalsmith Stretch.
- `CMakeLists.txt` — CMake build configuration linking JUCE 8, BinaryData, Signalsmith Stretch, and SQLite3.
