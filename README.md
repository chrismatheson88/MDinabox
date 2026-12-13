# MDinabox

MDinabox is a high-performance, real-time desktop music library, set list manager, multi-channel backing track player, metronome/guide engine, ChordPro chart viewer/editor, and LAN stage display server built with native C++17 and JUCE 8.

## Features

- **Three-Column Auto-Saving Song Library**:
  - **SONGS** card: **Add new song** at the top (enter manually, import 1 or multiple ChordPro files, or import a ChordPro folder), instant multi-word search (title, artist, key, notes), `CHART` badges, and a per-row **`+`** button to add any song straight into any setlist.
  - **SONG DETAILS** card: Edit Title (wrapping up to two lines), Artist, Tempo (with **Tap**), Key, Time Signature, and Notes — every edit auto-saves continuously with no manual Save button needed, and **Delete Song** sits cleanly at the bottom right with confirmation.
  - **ARRANGEMENTS** card: Manage multiple arrangements per song (**Add Arrangement**, **Edit Arrangement**, **Delete Arrangement**) with instant summary badges and track/section previews.
  - **CHORDS** card: Live embedded ChordPro viewer right beside your song details with sheet switcher + **`+ Add`**, **`Edit`**, **`Remove`**, **Transpose** (`-5` to `+6` relative to the song's key, with highlighted **Reset**), **Text** (`A-`, `A+`, **2 Columns**), **Capo** (`0–11`), **Use Arrangement flow**, and **Printable Version** / **Visual Version** (with **Fit to 1 Page** and **Print / PDF...**).
- **Multiple Arrangements (Click Loop, Guide, or Tracks)**:
  - Attach multiple WAV, FLAC, MP3, or M4A stem folders per song as named arrangements (e.g., *Full Band*, *Acoustic*, *Short Ending*), or create **click/guide-only arrangements** with sections and tempo maps.
  - **YouTube & Local AI Stem Separation**: Extract 4-stem (Drums, Bass, Other, Vocals) or 6-stem (Drums, Bass, Guitar, Piano, Other, Vocals) lossless FLAC stems directly from a YouTube URL or local audio file inside the arrangement editor.
  - **Unified Add / Edit Arrangement Editor**:
    - **Import Tracks**: Opens blank when editing an existing arrangement so attached stems remain untouched; **Clear** next to **Browse...** only clears the browsed path. Attached/imported tracks display as a compact inline comma-separated list below Tempo/Key with a **Remove Current Tracks** toggle (**Undo Remove** before save), and replacing or removing tracks always prompts for confirmation on save.
    - **Sections**: Live inline editing (changes apply immediately with no Save button), inline **Duplicate** & **Delete** buttons on editing rows, **Add** & **Cancel** on new rows, drag-to-reorder handles, **`Copy from:` Other Arrangement / ChordPro** (each disabled when unavailable), and **Pre Song** support (loops continuously by default with zero backing audio until loop is turned off, followed by a user-length **Count** section that cleanly trims excess pre-roll audio).
    - **Tempo Map**: Step and linear-ramp tempo automation plus Standard MIDI (`.mid`) tempo map import.
    - **Beat Grid**: Interactive waveform editor with Auto-BPM detection (prioritizing the Drums stem) and live click preview to align any beat/section downbeat cleanly.
- **ChordPro Visual & Source Editor + Collapsible Live Lyrics Drawer**:
  - Import, view, transpose, and edit ChordPro (`.cho`, `.chopro`, `.crd`, `.pro`, `.txt`) charts with both **Visual Mode** (drag chords directly over lyrics with snapping & Undo/Redo) and **Source Mode** (raw ChordPro text with debounced live preview).
  - Repeated title-only sections and `{chorus}` directives automatically reuse lyrics/chords from the matching populated section.
  - Collapsible right-hand **LYRICS** pull-out drawer on **Play Live** (up to 40% width, while mixer faders resize dynamically to fit) with **Both**, **Lyrics Only**, and **Chords Only** modes, smooth section-synced scrolling, count-in highlighting, and automatic exclusion of `Pre Song` sections.
- **LAN Stage Display & QR Code**:
  - Built-in local HTTP + Server-Sent Events server (`StageDisplayServer`) streaming live song metadata, transposed ChordPro teleprompter, NOW/NEXT banner, beat pulse, setlist, and waveform to phones, tablets, and stage monitors on your local network.
  - Landing page at `/views` with one-tap view cards (**Full Band**, **Lyrics**, **Band Chords**, **MD / Drums**, **Chord Sheets**), customizable layouts via **Configure Views...**, and a scannable QR code in **Settings → Stage Display**.
  - Per-viewer customization drawer (theme, font size, line spacing, personal capo on chord views, and wider chord spacing in Chords Only mode).
- **Low-Memory Disk Streaming & Automatic Sample-Rate Sync**:
  - Stems stream in chunks from disk with background prefetch and automatic cache eviction to keep RAM and CPU usage low.
  - Phase-locked real-time sample-rate resampling ensures 44.1 kHz stems stay 100% locked to the click on 48 kHz devices (such as AirPods, MacBook speakers, and 48 kHz audio interfaces), automatically reloading when switching output devices.
- **Play Live View**:
  - **SET & SONGS Sidebar**: Framed **SET** box (setlist picker with dates/times, combined date & time picker via calendar icon, **New Set**, **Copy Set**, **Delete Set**, **Print Chord Sheets**) above **SONGS** (drag-to-reorder rows with a subtle **`x`** button on the right end of each row to remove, plus searchable **Add song to set...** at the bottom without interrupting playback).
  - **Split Live Header**:
    - Left half — grouped **Song Settings**: **TEMPO** (with **Tap**), **KEY**, **TIME SIGNATURE**, **ARRANGEMENT**, **USING** (**`Click Loop`**, **`Guide`** — runs arrangement sections, tempo map & spoken cues without loading audio files, or **`Tracks`**), **CLICK SOUNDS** (**Accent**, **8ths**, **16ths**), **CHORD SHEET**, and **LIVE EDITS** (**Reset** / **Save to Library**; set-local overrides show an amber `*` in the setlist).
    - Right half — **Two-Tier Playback Deck**: Recessed studio pill bar (**Prev Song**, **Prev Section**, **Play/Pause**, **Stop**, **Next Section**, **Next Song**, plus **Back to Start** in `Click Loop` mode) over **Fade Out** (4-second raised-cosine fade; click again to stop immediately), **Loop**, and **AT END** transitions (**Stay in current song**, **Cue next song**, **Autoplay next song**, or **Crossfade** 1–4 bars).
  - **Real-Time Pitch & Tempo Shifting**: Transpose keys live (`±6` semitones via Signalsmith Stretch, automatically excluding drums, percussion, FX, click, and guide stems), adjust tempo live (`±10 BPM` on tracks, `20–300 BPM` click/guide-only), or use **Tap Tempo**.
  - **Current / Next Banner & Interactive Waveform**: Large glanceable section banner above the summed waveform — click any section while stopped to start there with a 1-bar count-in, or click during playback to queue a seamless jump or repeat. Includes solo-active safety warning and automatic macOS display/idle sleep prevention during playback.
  - **Console-Style Live Mixer & Metering**: Desk-style vertical faders (**Master**, **Click**, **8th/16th Click** when enabled, **Guide**, and per-track stems) with subtle cap hover highlight and cap-only click-and-drag (scroll-wheel disabled to prevent accidental stage bumps), per-fader **M/S** and output channel routing dropdowns (stereo pairs with correlation-aware mono fallback), and 30 FPS multi-channel output peak meters.
- **Metronome, Click Packs & Kokoro Neural Guide Voices**:
  - Standard and compound meters (`4/4`, `3/4`, `6/8`, `12/8`, `2/4`, `5/4`, `7/8`) with spoken count-ins (`1,-,2,-,1,2,3,4` in 4/4; single beat-1 accent and `1,-,-,2,-,-,1,2,3,4,5,6` count-in in 6/8) and spoken section guide cues (+6 dB guide boost).
  - Toggleable bar-1 **Accent** (when deselected, all main beats play the normal click) with +6 dB headroom boost on accent and normal clicks.
  - Selectable click sound packs (`tone`, `Classic`, `Blip`) and **Kokoro-82M neural guide voices** (`af_heart` preloaded default plus on-demand Kokoro voice catalog with **Preload** & **Test** in **Settings → Audio**).
  - **Offline Neural Song Announcements**: Optional Guide-channel text-to-speech announces `"{Song Title} in {Key}"` (with natural spoken keys such as `"B-flat"` and `"F-sharp"`) when selecting or transitioning to a song, powered by local Kokoro-82M voices with automatic macOS system voice fallback.
- **Four-Tab Settings (Playback-Safe)**:
  - **Audio**: Output device, click packs, Kokoro guide voices, song announcements, and default volumes.
  - **Storage & Backup**: Separate configurable folders for **Audio Storage & FLAC** (with one-click WAV-to-FLAC compression) and **Chord Sheets Storage**, plus portable `.zip` library backup & restore.
  - **MIDI & Shortcuts**: Customizable keyboard shortcuts and **MIDI Learn** (Note, CC, Program Change) across all actions.
  - **Stage Display**: LAN server toggle, port, view preset configuration, QR code, and click-only scroll duration.
- **Built-In Help, 13-Step Interactive Guided Tour & Printable User Guide**:
  - Click the **`?`** button in the top header (or press `F1` / `Cmd+/`) to open the searchable in-app User Guide with your live active Keyboard Shortcuts & MIDI bindings, replay the 13-step interactive Spotlight Guided Tour, or open the print/PDF-ready manual (also available at [docs/USER_GUIDE.md](docs/USER_GUIDE.md) and `/help` on Stage Display).
- **Self-Contained & Offline**:
  - Default click/guide audio, Stage Display web app, User Guide HTML, and icons are embedded into `MDinabox.app`, backed by a local WAL-mode SQLite3 database (`song_library.sqlite3`).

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
  - `UI/` — Views (`LibraryView`, `OpenSetView`, `SettingsView`) and widgets (`TransportComponent`, `ConsoleFaderSlider`, `BeatPlayheadComponent`, `AnchorWaveformComponent`, `ChordSheetViewerComponent`, `ChordSheetPrintRenderer`, `LiveChordPanelComponent`, `SetlistPrintDialogComponent`, `HelpDialogComponent`, `OnboardingTourOverlay`, `OutputMeterComponent`, `CalendarPopupComponent`, `TimePopupComponent`).
  - `Common/` — Dark theme & attached tab styling (`AppTheme`), offline QR generator (`QrCodeGenerator`), macOS dock icon helper (`MacDockIcon`), and macOS sleep assertion helper (`MacSleepAssertion`).
  - `Tests/` — Automated C++ test suites (`DatabaseTests`, `AudioEngineTests`, `AppIntegrationTests`).
- `scripts/` — Local Python helper workers & tests (`kokoro_tts_worker.py`, `youtube_stem_extractor.py`).
- `assets/` — Click packs, preloaded Kokoro guide voice packs (`assets/guide/af_heart/`, etc.), Stage Display web app (`stage_display/stage.html`), embedded User Guide (`help/user_guide.html`), and app icons/wordmark (`MDinaboxIcon.png`, `MDinaboxWordmark.png`).
- `ThirdParty/` — JUCE 8 (auto-fetched if not present) and Signalsmith Stretch.
- `CMakeLists.txt` — CMake build configuration linking JUCE 8, BinaryData, Signalsmith Stretch, and SQLite3.
