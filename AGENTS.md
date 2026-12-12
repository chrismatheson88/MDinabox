# MDinabox App Agent Guide

## Project Overview

MDinabox is a high-performance, real-time desktop music library, set list manager, multi-channel backing track player, metronome/guide engine, ChordPro chart viewer, and LAN stage display server with chunked disk streaming, automatic sample-rate resampling, lossless FLAC stem storage, YouTube/local AI stem separation, multi-output routing, live key/tempo shifting, Beat Grid alignment, tempo automation, section cues (including looping `Pre Song`), MIDI/keyboard control surface support, offline neural TTS song announcements, and seamless song-to-song transitions.

It is implemented as a native C++17 desktop application (`MDinabox.app`) built with CMake, JUCE 8, SQLite3 (WAL mode), and Signalsmith Stretch.

Primary entry points:

- `Source/Main.cpp` — JUCE application, macOS dock icon setup, and maximised `DocumentWindow` entry point (`display->userArea`).
- `Source/MainComponent.cpp` — Attached color-tinted tab navigation (`Library`, `Live`, `Settings`), view switcher, keyboard/MIDI action dispatch, song announcement coordination, LAN `StageDisplayServer` lifecycle/publishing, macOS sleep prevention during playback, and transport container (docked bar in Library/Settings, expanded full-height mixer + collapsible Live Lyrics panel in Live).
- `Source/Audio/AudioEngine.cpp` — Real-time JUCE audio engine with chunked 16-bit disk streaming (`StreamingAudioTrack`), phase-locked sample-rate resampling, multi-channel stereo/mono routing, Signalsmith Stretch bus-grouped pitch/tempo shifting, `TempoMap` click automation, Beat Grid anchor alignment & preview, `Pre Song` continuous loop & hard audio gate/cut-off, section skip/repeat/direct-jump, 4-second raised-cosine fade-out stop, click-only loop & bar-end restart (`ClickLoopController`), song transition crossfade tail, offline Kokoro-82M / macOS TTS guide announcements, and post-mix peak metering.
- `Source/Database/DatabaseService.cpp` — SQLite3 persistence layer (WAL mode + FK indexes + bulk queries) with atomic transactions, targeted in-place updates, schema migrations, arrangement/section/tempo-point/beat-grid/accent/chord-sheet persistence, portable backup snapshots, and cascading foreign key deletes.

## Project Structure

```
Tracks/
├── CMakeLists.txt                     # Root CMake project configuration (Release default, -O3 DSP)
├── .gitignore                         # Build, database, backup, stems, chord sheets, TTS cache ignore rules
├── AGENTS.md                          # Native C++ developer & agent guide
├── README.md                          # User documentation and build instructions
│
├── assets/                            # Audio packs, Stage Display web UI & branding (core defaults via BinaryData)
│   ├── clicks/
│   │   ├── tone/                      # Embedded default click pack (quarter, accent, eighth, sixteenth)
│   │   ├── Classic/                   # Additional click pack (M4A)
│   │   └── Blip/                      # Additional click pack (M4A)
│   ├── guide/
│   │   ├── female/                    # Embedded default count-in voice (count-1..8.wav)
│   │   └── playback_female/           # Section & count guide cues (M4A)
│   ├── stage_display/
│   │   └── stage.html                 # Embedded LAN Stage Display web app (/views landing + teleprompter)
│   ├── help/
│   │   └── user_guide.html            # Embedded print/PDF-friendly User Manual (served at /help & launched from Help dialog)
│   ├── icon/
│   │   ├── TracksIcon.png             # App bundle & dock icon
│   │   └── TracksLogo.png             # In-app header logo (blue/purple/pink palette)
│   └── tts/                           # Optional local Kokoro-82M ONNX model & voice pack (ignored by git)
│
├── scripts/
│   ├── kokoro_tts_worker.py           # Persistent offline Kokoro-82M TTS worker (line protocol, atomic WAV write)
│   ├── youtube_stem_extractor.py      # YouTube / local audio Demucs 4-stem & 6-stem FLAC extractor worker
│   ├── test_kokoro_tts_worker.py      # Unit tests for TTS worker
│   └── test_youtube_stem_extractor.py # Unit tests for stem extractor
│
├── Source/                            # Application source code
│   ├── Main.cpp                       # App entry point & maximised MainWindow
│   ├── MainComponent.h / .cpp         # Header tabs (Library/Live/Settings), action dispatch, Stage server, Relaunch
│   ├── Common/
│   │   ├── AppTheme.h / .cpp          # LookAndFeel dark theme, tab/page tints, arrowless ComboBox support
│   │   ├── MacDockIcon.h / .mm        # macOS dock icon helper
│   │   ├── MacSleepAssertion.h / .mm  # RAII IOPMAssertion preventing display/idle sleep during playback
│   │   └── QrCodeGenerator.h          # Offline ISO/IEC 18004 QR code encoder (Versions 1-5, EC Level L)
│   ├── Models/
│   │   ├── AvailableSections.h        # Canonical section cue vocabulary (incl. Pre Song & Count)
│   │   ├── ChordProParser.h           # ChordPro parser, transposition, section matching, empty-section reuse, flow suggestions
│   │   ├── MidiBinding.h              # ControlAction, MidiBinding (CC/Note/PC), KeyBinding serialization/matching
│   │   ├── Song.h, SongTrack.h        # Song, SongArrangement (incl. clickAccent, anchor), SongSection, TempoPoint, SongTrack
│   │   ├── Setlist.h, SetlistEntry.h  # Setlist, SetlistEntry (incl. justClick flag), SongTransitionMode
│   │   └── StageViewPreset.h          # LAN Stage Display view preset definitions & JSON serialization
│   ├── Database/
│   │   └── DatabaseService.h / .cpp   # SQLite3 WAL engine, migrations, transactions, targeted updates, cascade deletes
│   ├── Audio/
│   │   ├── AudioEngine.h / .cpp       # Multi-channel engine, streaming, StretchBus DSP, Pre Song gate/loop, fade-out, TTS
│   │   ├── StreamingAudioTrack.h/.cpp # Chunked 16-bit PCM disk streamer & 4-point cubic Hermite resampler
│   │   ├── Metronome.h / .cpp         # Click accent/subdivisions, 6/8 & 12/8 meters, Pre Song/Count timing, TempoMap, voice cues
│   │   ├── BpmDetector.h              # Onset-envelope autocorrelation auto-BPM detector (prefers Drums stem)
│   │   ├── PitchShiftUtils.h          # Semitone math, +/-10 BPM limits, drum/FX pitch exclusions
│   │   ├── SectionJumpUtils.h         # Section spans, Pre Song helpers, direct/queued jumps, transitions, Now/Next banner, ClickLoopController
│   │   ├── TapTempoUtils.h            # Tap-tempo interval tracker
│   │   ├── TempoMap.h                 # Closed-form piecewise constant & linear-ramp beat<->frame
│   │   └── MidiTempoImporter.h        # Standard MIDI File (.mid) tempo map importer
│   ├── Services/
│   │   ├── AudioAttachmentService.h / .cpp # WAV/FLAC/MP3/M4A inspection, external storage, FLAC compression, duration checks
│   │   ├── ChordProService.h / .cpp        # Managed chord_sheets/ storage & file import/read/write/cleanup
│   │   ├── ControlSurfaceService.h / .cpp  # MIDI device input, MIDI Learn, keyboard shortcut persistence & matching
│   │   ├── LibraryBackupService.h / .cpp   # Compressed .zip library backup & restore (DB, stems, chord sheets)
│   │   ├── StageDisplayServer.h / .cpp     # Embedded HTTP + SSE LAN server (/views, /stage, /api/state, /events)
│   │   └── YouTubeStemService.h / .cpp     # Async YouTube/local audio stem extraction process bridge
│   ├── UI/
│   │   ├── Widgets/
│   │   │   ├── AnchorWaveformComponent.h / .cpp   # Beat Grid waveform anchor editor & live click preview
│   │   │   ├── BeatPlayheadComponent.h / .cpp     # Clickable waveform/section timeline, Pre Song clipping, count-in, loop state
│   │   │   ├── CalendarPopupComponent.h / .cpp    # Setlist date picker popup
│   │   │   ├── ChordSheetViewerComponent.h / .cpp # Cached, viewport-culled ChordPro viewer & debounced split live editor
│   │   │   ├── HelpDialogComponent.h / .cpp       # Searchable in-app User Guide + live Shortcuts/MIDI table + tour/manual launch
│   │   │   ├── LiveChordPanelComponent.h / .cpp   # Collapsible Live teleprompter panel (Both/Lyrics/Chords, continuous scroll)
│   │   │   ├── OnboardingTourOverlay.h / .cpp     # 8-step interactive spotlight walkthrough overlay (auto-run once on first launch)
│   │   │   ├── OutputMeterComponent.h / .cpp      # Multi-channel peak meters (30 FPS)
│   │   │   ├── TimePopupComponent.h / .cpp        # Setlist time picker popup
│   │   │   └── TransportComponent.h / .cpp        # Docked transport, Live expanded mixer, Now/Next banner, Tap Tempo, Lyrics tab
│   │   └── Views/
│   │       ├── LibraryView.h / .cpp   # Auto-saving song library, search, ChordPro import/edit, arrangement/section/tempo/anchor editor
│   │       ├── OpenSetView.h / .cpp   # "Live" tab: set controls, Duplicate Set, drag-reorder, Save-to-Library, searchable song adder
│   │       └── SettingsView.h / .cpp  # Audio device, storage/FLAC, click/voice/TTS packs, Stage Display + QR code, MIDI/keys, .zip backup
│   └── Tests/                         # Automated C++ test targets
│       ├── DatabaseTests.cpp          # SQLite schema, CRUD, overrides, cascade deletes
│       ├── AudioEngineTests.cpp       # Metronome, routing, pitch/tempo, TempoMap, ChordPro, Stage server, QR, Pre Song math
│       └── AppIntegrationTests.cpp    # Headless AudioEngine callbacks, UI components, Beat Grid, Pre Song gate/cut-off, Live lyrics
│
├── ThirdParty/                        # External dependencies
│   ├── JUCE/                          # JUCE 8 framework (ignored by git; auto-fetched if absent)
│   └── signalsmith-stretch/           # Header-only polyphonic pitch/time-stretch library
│
├── build/                             # CMake build directory (ignored by git)
├── audio_tracks/                      # Attached user stems (ignored by git; configurable external path in Settings)
├── chord_sheets/                      # Managed ChordPro charts per song (ignored by git)
├── tts_cache/                         # Cached synthesized TTS WAV files (ignored by git)
├── Backup/                            # Local backup archives (ignored by git)
└── song_library.sqlite3               # Local SQLite database + -wal/-shm sidecars (ignored by git)
```

## Building and Testing

### Prerequisites
- macOS with Xcode Command Line Tools (`clang++`, `make`)
- CMake 3.22+ (`.venv/bin/cmake` or system `cmake`)
- Optional for local neural TTS voices: `.venv/bin/python3` with `kokoro-onnx` and model files in `assets/tts/` (`kokoro-v1.0.int8.onnx` and `voices-v1.0.bin`); falls back automatically to macOS `say` if absent.
- Optional for YouTube/local AI stem separation: `.venv/bin/python3` with `yt-dlp`, `demucs`, and `ffmpeg` for `scripts/youtube_stem_extractor.py`.

### Build Commands

```bash
# Configure with CMake (defaults to Release; AudioEngine/Metronome compile with -O3)
.venv/bin/cmake -B build -S .

# Build MDinabox application and all automated test suites
make -C build MDinabox DatabaseTests AudioEngineTests AppIntegrationTests -j 8

# Run all C++ unit & integration tests
./build/DatabaseTests
./build/AudioEngineTests
./build/AppIntegrationTests

# Sync Release bundle to the canonical launch/relaunch path
rm -rf build/MDinabox_artefacts/MDinabox.app && cp -R build/MDinabox_artefacts/Release/MDinabox.app build/MDinabox_artefacts/MDinabox.app && touch build/MDinabox_artefacts/MDinabox.app

# Launch the compiled macOS app
open build/MDinabox_artefacts/MDinabox.app
```

> **Notes:**
> - Because CMake defaults to `CMAKE_BUILD_TYPE=Release`, `MDinabox.app` is built at `build/MDinabox_artefacts/Release/MDinabox.app`. Always copy it to `build/MDinabox_artefacts/MDinabox.app` after rebuilding so both `open build/MDinabox_artefacts/MDinabox.app` and the in-app **Relaunch** button pick up the new binary.
> - Release builds define `-DNDEBUG`, which strips `assert(...)` macros. Never place side-effecting code inside `assert()`, and prefer explicit runtime checks (e.g., `require(cond, msg)` throwing `std::runtime_error`) in tests.
> - Modifying `assets/stage_display/stage.html` triggers `AudioBinaryData` regeneration automatically on the next `make -C build MDinabox ...`.

## Audio Assets

Bundled application assets live in `assets/`:

- **Click packs** (`assets/clicks/<pack>/`): `tone` (embedded default WAVs: `quarter`, `accent`, `eighth`, `sixteenth`), plus selectable packs such as `Classic` and `Blip` (M4A). Accent and normal (quarter) clicks receive a +6 dB gain boost (`kMainClickBoost = 2.0f`) during pack loading in `AudioEngine.cpp`.
- **Guide voice packs** (`assets/guide/<pack>/`): `female` (embedded default `count-1.wav`–`count-8.wav`), plus `playback_female` (M4A count and spoken section cues like Intro, Verse, Chorus, Bridge, Ending).
- **Stage Display web app** (`assets/stage_display/stage.html`): single-file HTML/CSS/JS app embedded via `AudioBinaryData` for LAN browsers.
- **Icons** (`assets/icon/`): `TracksIcon.png` and `TracksLogo.png` (embedded into `AudioBinaryData`).
- **Neural TTS weights** (`assets/tts/`, untracked): optional Kokoro-82M ONNX model (`kokoro-v1.0.int8.onnx`) and voices (`voices-v1.0.bin`) powering offline Guide-channel song announcements.

Core defaults are embedded at compile time via `juce_add_binary_data` in `CMakeLists.txt`; additional packs under `assets/clicks/` and `assets/guide/` are discovered dynamically at runtime.

## Arrangements, Attached Audio & Storage

Each song can have zero, one, or multiple **Arrangements** (`SongArrangement`), each with its own name, tempo, key, time signature, optional audio stems, **Track Sections**, **Tempo Map**, **Beat Grid Anchor** (`audioAnchorSeconds`, `audioAnchorBar`), and remembered click settings (`clickAccent`, `clickEighths`, `clickSixteenths`, subdivision gains).

- **Trackless arrangements** are first-class: an arrangement may have no audio folder (click/guide-only) while still carrying its own tempo/key/time signature, sections, spoken section cues, tempo automation, and song-end transitions.
- **"Just click" mode** is selectable per song on the **Live** screen (and persisted on `setlist_items.just_click`), ignoring arrangement audio/sections to run pure click-only loop mode with the song's base tempo/key/time signature.
- **Supported stem formats:** WAV, FLAC, MP3, and M4A.
- **AI Stem Separation (`YouTubeStemService`):** Extracts 4-stem or 6-stem lossless FLAC tracks from YouTube URLs or local audio files into a staging directory, then attaches them upon arrangement confirmation.
- **Storage layout:** Attached audio files are stored relative to the configured storage root (default `audio_tracks/`, customizable in Settings) under:
  - `<storage-root>/<song-id>_<sanitized-title>/<arrangement-id>_<sanitized-name>/tracks/`
- **Important rules:**
  - Copy/compress files only when an arrangement is confirmed/saved; browsing a folder must not copy or modify files.
  - Clearing audio tracks from an arrangement or removing an arrangement deletes its storage subfolder via `AudioAttachmentService::removeArrangementStorage()`.
  - Deleting a song removes its entire `<song-id>_*` audio directory via `AudioAttachmentService::removeSongStorage()` and its chord sheet directory via `ChordProService::removeSongStorage()`.
  - Unsupported or unreadable audio files must be reported and not attached.
  - Stem durations are checked across all files in an arrangement; mismatches display in full inside a multi-line scrollable warning box (one file per line) while remaining attachable.
  - Destructive actions (**Delete Song**, **Delete Set**, **Remove Arrangement**) require confirmation dialogs.

## Persistence & Database Conventions

SQLite database:

- Default library database: `song_library.sqlite3` in the project root (local state, untracked; automatically migrated from legacy `tracks_library.sqlite3` on startup).
- SQLite connections enable `PRAGMA foreign_keys = ON;`, `PRAGMA journal_mode = WAL;`, and `PRAGMA synchronous = NORMAL;` with indexes on child foreign keys and bulk-load queries for fast startup/refresh.
- Database access is centralized in `Source/Database/DatabaseService.h/.cpp`.
- Core tables: `songs`, `arrangements`, `tracks`, `song_sections`, `arrangement_tempo_points`, `setlists`, `setlist_items`, `app_settings`.
- Save methods (`saveSong`, `saveSetlist`) execute inside atomic SQLite transactions (`BEGIN TRANSACTION; ... COMMIT;`).
- `saveSong` upserts arrangements in place (preserving existing `arrangements.id` so `setlist_items.arrangement_id` stays intact) and recreates child `tracks`, `song_sections`, and `arrangement_tempo_points`.
- Targeted in-place updates (`updateSongBaseParams`, `updateArrangementBaseParams`, `updateSongClickSubdivisions`, `updateArrangementClickSubdivisions`, `updateSongChordSheetPath`, `updateTrackMix`) update columns directly without regenerating child rows or changing `tracks.id`.
- `LibraryBackupService` exports/imports full `.zip` snapshots containing `song_library.sqlite3`, `audio_tracks/`, and `chord_sheets/` (and remains backward-compatible when importing legacy `tracks_library.sqlite3` / `uploaded_tracks/` backups; `exportSnapshotToFile()` switches the snapshot to `PRAGMA journal_mode = DELETE;` so backups are self-contained and open cleanly with `SQLITE_OPEN_READONLY`).

## Audio Engine, Streaming, Routing & Pre Song

- **Chunked disk streaming & sample-rate synchronization (`StreamingAudioTrack`):**
  - Backing track stems stream on demand from disk in 16-bit PCM chunks (`65,536` frames/chunk) with Chunk 0 kept resident for instant start, background prefetch ahead of the playhead/queued section, and automatic eviction of distant chunks.
  - When a stem's native sample rate differs from the active output device's sample rate (e.g., 44.1 kHz stems on 48 kHz AirPods, speakers, or audio interfaces), each chunk is resampled on the fly with phase-locked 4-point cubic Hermite interpolation (`fileSampleRate / targetSampleRate`) for zero drift and seamless chunk boundaries; matching rates take the zero-overhead direct path.
  - `AudioEngine::audioDeviceAboutToStart()` detects output device sample-rate changes, invalidates stale-rate song caches, and reloads click/guide packs and the active song at the new device rate.
- **Multi-channel routing:**
  - Backing tracks route to their configured `outputChannel` (0-indexed) and `stereoOutput` flag.
  - Stereo tracks route across `[outputChannel, outputChannel + 1]` when available; at channel boundaries or in mono mode, stereo audio folds down cleanly using adaptive correlation-aware mono summing so right-channel content is never lost.
  - Mono tracks route directly to `outputChannel`.
  - Click, Guide, and per-track channel selectors live below each vertical fader on the **Live** screen (Click & Guide channel routing is persisted in `app_settings` and restored on startup/device change).
- **Live Pitch & Tempo Shifting:**
  - Powered by `Signalsmith Stretch`, grouped into `StretchBus` instances by `(outputChannel, routeAsStereo, pitchShiftExcluded)` with `splitComputation = true` for low CPU usage (lazily allocated only when pitch != 0 or playback tempo != recorded tempo).
  - Key changes transpose melodic stems by the shortest interval (`[-6, +6]` semitones) while excluding drum, percussion, FX, click, and guide stems (`shouldExcludeFromPitchShift()` in `PitchShiftUtils.h`).
  - Live tempo changes on track-bearing arrangements are clamped to `±10 BPM` around the arrangement's recorded tempo (unclamped `20–300 BPM` in click-only or trackless arrangements).
- **Metronome, Accent, Tempo Map & Count-In:**
  - Clicks route to `clickChannel` with `clickGain`, plus independent **Accent** (`clickAccent`, default on; when off, all main beats use the normal quarter click), **8ths**, and **16ths** toggles/faders.
  - Spoken count-in and section guide cues route to `guideChannel` with `guideGain`.
  - Compound meters (`6/8`, `12/8`): tempo defines the dotted-quarter duration (3 eighth-note pulses per dotted quarter).
    - `6/8`: accents **beat 1 only** (`beatInBar == 0`); beat 4 plays the normal unaccented main click (even when 8th subdivisions are active, with beats 2/3/5/6 on the 8th click). 2-bar count-in pattern: `"one"`, `[rest]`, `[rest]`, `"two"`, `[rest]`, `[rest]`, `"one"`, `"two"`, `"three"`, `"four"`, `"five"`, `"six"`.
    - `12/8`: accents every 3 pulses (`beatInBar % 3 == 0`).
  - `4/4` 2-bar count-in pattern: `"one"`, `[rest]`, `"two"`, `[rest]`, `"one"`, `"two"`, `"three"`, `"four"`.
  - `TempoMap` supports step and linear-ramp tempo changes (manual or imported from `.mid` files via `MidiTempoImporter`) with proportional scaling when live tempo is adjusted.
- **Pre Song Track Section (`Pre Song` + manual `Count`):**
  - Canonical `"Pre Song"` section (`SongSection::isPreSongSection()`, `SectionSpan::isPreSong`) must be placed at the start of the song and immediately followed by a manual-length `"Count"` section (auto-inserted and validated in `LibraryView.cpp`).
  - Sets `prependedCountBars = 0` in `Metronome` (click starts immediately at Bar 0 with no spoken count-in during `Pre Song`), `audioGateBar = leadingPreSongBars`, and `audioOriginBar = leadingPreSongBars + postPreSongCountBars`.
  - `AudioEngine::play()` arms continuous looping (`preSongLoopActive_` / `armPreSongLoopLocked()`) by default, repeating `Pre Song` indefinitely until the user manually disables Repeat/Loop, at which point `Pre Song` finishes its current pass and flows straight into `Count` and the rest of the song.
  - Enforces a hard audio gate at `audioGateFrame`: zero backing track audio ever plays during `Pre Song`. Beat Grid `Bar 1` aligns to `audioOriginBar` (first musical section after `Pre Song + Count`). If pre-roll audio (`audioAnchorSeconds`) exceeds the user's `Count` length (`audioStartFrame < audioGateFrame`), audio before `audioGateFrame` is cleanly cut off (with a 64-sample micro-fade-in and upfront prefetch), and `BeatPlayheadComponent` / Stage Display clip the drawn waveform at the `Pre Song | Count` boundary.
  - `Pre Song` is excluded from ChordPro matching (`ChordProParser::normalizeSectionKey("Pre Song") == "pre song"` and rejected in `matchSectionIndex()`) and never displays or scrolls in `LiveChordPanelComponent` or `stage.html`.
- **Section Navigation, Fade-Out Stop, Click Loop & Back to Start:**
  - Structured timelines (track-bearing arrangements with tracks enabled, or trackless arrangements with sections) support pre-play start section selection (via `◀◀`/`▶▶` or clicking a section directly on the timeline, with a 1-bar count-in), live queued section skip/repeat/direct-click jump, and end-of-song transitions (`Stay in current song`, `Cue next song`, `Autoplay next song`, `Crossfade` 1–4 bars with cosine fade-out tail).
  - **Fade-Out Stop** button performs a smooth 4-second raised-cosine fade-out across all channels (clicking again while fading stops immediately).
  - Pure click-only / `"Just click"` mode turns the Repeat button into a **Loop** toggle (active by default; deselecting stops cleanly at the end of the current bar) and displays a **Back to Start** (`↺`) button (`ClickLoopController` in `SectionJumpUtils.h`) that temporarily cancels the loop, jumps sample-accurately to Bar 0 Beat 1 at the end of the current bar to replay the count-in, and reinstates the loop afterward.
- **Guide-Channel Song Announcements (Offline Neural TTS):**
  - When enabled in Settings, selecting or transitioning to a new song announces its title on the Guide channel (suppressed on app startup and tab switches).
  - Uses a persistent local Kokoro-82M Python worker (`scripts/kokoro_tts_worker.py`) with 8 selectable voices, disk cache (`tts_cache/`), RMS loudness matching (`-20 dBFS` active RMS, `-6 dBFS` peak ceiling) to match `playback_female` guide cues, and automatic fallback to macOS `say`.
- **Master output & metering:**
  - All output channels are scaled by `masterGain` and clamped to `[-0.95f, 0.95f]`.
  - Hardware output buffers are zero-filled before mixing to prevent stale-channel bleed.
  - Peak levels are tracked per channel with `0.82` decay for 30 FPS GUI metering (adaptive 30 Hz active / 5 Hz idle timer).

## ChordPro Charts & LAN Stage Display

- **ChordPro Engine (`ChordProParser.h`, `ChordProService.h/.cpp`):**
  - Parses ChordPro directives (`{title}`, `{artist}`, `{key}`, `{tempo}`, `{time}`, `{capo}`, `{flow}`, `{start_of_verse}`/`{sov}`, `{start_of_chorus}`/`{soc}`, `{start_of_bridge}`/`{sob}`, `{chorus}`, `{comment}`/`{c}`), bare section headers (`Verse 1:`, `V1:`, `Ch:`, etc.), inline `[Chord]` tags, and tab blocks.
  - `extractSections()` populates empty/title-only repeated sections (and `{chorus}`) from the nearest matching populated section with the same name.
  - `suggestTrackSections()` builds ordered canonical `SongSection` suggestions from `{flow: ...}` or chart section order (used by the **From ChordPro** button in `LibraryView.cpp`).
- **In-App Viewer & Live Panel:**
  - `ChordSheetViewerComponent` uses single-pass cached layout + viewport culling, persistent `FontWidthCache`, opaque surfaces, and 120 ms debounced live-preview updates while editing.
  - `LiveChordPanelComponent` renders a collapsible right-hand teleprompter in the Live tab (toggled via an attached vertical `LYRICS` tab on `TransportComponent`, persisted under `ui.live_lyrics_panel_expanded`).
- **LAN Stage Display (`StageDisplayServer.h/.cpp`, `StageViewPreset.h`, `QrCodeGenerator.h`, `assets/stage_display/stage.html`):**
  - Serves `/views` (view selector landing page), `/stage` / `/` (live view), `/api/state` (JSON snapshot), and `/events` (SSE stream) over LAN HTTP.
  - `SettingsView` renders an offline scannable QR code pointing to `StageDisplayServer::getViewsLandingUrl()` (`http://<lan-ip>:<port>/views`).
  - `stage.html` supports per-viewer settings (theme, font size, line spacing via `--line-gap`, personal capo on chord views, wider `1.35em` chord gap in Chords Only mode) and automatically omits capo/chord-mode controls where not applicable.

## Control Surface (MIDI Learn & Keyboard Shortcuts)

- Centralized in `Source/Services/ControlSurfaceService.h/.cpp` and `Source/Models/MidiBinding.h`.
- Supports customizable **Keyboard Shortcuts** and **MIDI Learn** (Note On, CC, Program Change) for Play/Pause, Stop, Fade Out, Previous/Next Song, Skip Back/Forward Section, and Repeat/Loop, persisted in `app_settings`.
- Both keyboard and MIDI assignment boxes in `SettingsView` use a consistent click-to-assign box UI with an explicit **Cancel** button (so keys like `Esc` can be bound directly as shortcuts).

## UI & LookAndFeel Conventions

- Uses JUCE 8 components and custom dark `AppTheme`.
- Main window opens maximised to `display->userArea` (keeping macOS menu bar and Dock visible).
- **Attached color-tinted tabs** derived from `TracksLogo.png`:
  - Recessed dark header (`#101014`) with attached top-rounded tabs for **Library** (blue `#3B82F6` / `#171B24`), **Live** (purple `#9D4EFF` / `#1D1826`), and **Settings** (pink `#EC2E8C` / `#231820`), seamlessly merging into subtly tinted page backgrounds.
- **Library view:**
  - Auto-selects the top song on open, includes a live multi-word search bar above the song list, ChordPro chart import/view/edit, and **auto-saves** all edits (immediate save for dropdowns, arrangements, sections, and tempo maps; 450ms debounced save + flush on blur/switch for text fields) with a `"Saving..."` / `"Saved"` status indicator.
  - **Add / Edit Arrangement** dialog combines audio folder selection (optional, with Clear & YouTube/local AI stem extraction), tempo/key/time sig (with Auto-BPM), and tabbed **Track Sections** (with **From ChordPro** + `Pre Song` validation), **Tempo Map** (with MIDI import), and **Beat Grid** (`AnchorWaveformComponent`) editors.
- **Live view (`OpenSetView`):**
  - Left sidebar (25% width) stacks compact set controls (**Setlist** dropdown with small grey date/time subtitles in the popup list, **Date** & **Time** pickers, **New Set**, **Duplicate**, **Delete Set**) above the drag-reorderable setlist song list (orange `*` indicates setlist-specific BPM/Key/Time Signature overrides) and searchable **Add song to set...** dropdown (appends at the bottom and scrolls into view without changing selection).
  - Right panel hosts the song header with a top-right **Save changes to library** button, full-height expanded transport (Now & Next banner, `"At end:"` transition dropdown + 1–4 bar crossfade stepper, Tap Tempo, Solo Safety badge), clickable waveform/section playhead, full-height vertical mixer faders (Accent/8ths/16ths checkboxes, scroll-wheel disabled, arrowless centered channel selector buttons via `hideDropdownArrow`), output peak meters, and the collapsible right-hand `LiveChordPanelComponent`.
- **String encoding note:** Avoid raw UTF-8 punctuation (such as `—`) inside plain `const char*` literals passed to `juce::String`; use ASCII `-` or `juce::String::fromUTF8(...)` to prevent Latin-1 mojibake.

## Git Workflow

- Keep ignored: `build/`, `ThirdParty/JUCE/`, `*.sqlite3`, `*.sqlite3-wal`, `*.sqlite3-shm`, `*.sqlite3-journal`, `audio_tracks/`, `uploaded_tracks/`, `chord_sheets/`, `assets/tts/`, `tts_cache/`, `Backup/`, `MDinabox_Backup_*.zip`, `Tracks_Backup_*.zip`, `.DS_Store`.
- Before committing:
  ```bash
  git status
  git diff --stat
  ```
- Before pushing:
  ```bash
  make -C build DatabaseTests AudioEngineTests AppIntegrationTests -j 8
  ./build/DatabaseTests
  ./build/AudioEngineTests
  ./build/AppIntegrationTests
  ```
