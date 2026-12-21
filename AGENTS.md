# MDinabox App Agent Guide

## Project Overview

MDinabox is a high-performance, real-time desktop music library, set list manager, multi-channel backing track player, metronome/guide engine, key-following Ambient Pad synth/sampler, ChordPro chart viewer/editor/printer, MIDI Clock & section-cue controller, and LAN stage display/remote server with chunked disk streaming, automatic sample-rate resampling, lossless FLAC stem storage, YouTube/local AI stem separation, per-song/per-channel-count multi-output routing, CoreAudio Exclusive Output (Hog Mode), live key/tempo shifting, Beat Grid alignment, tempo & meter automation, per-section click subdivisions & directions, looping `Pre Song`, live Go-to-Click, MIDI/keyboard control surface support, offline neural TTS song announcements, and seamless song-to-song transitions.

It is implemented as a native C++17 desktop application (`MDinabox.app`) built with CMake, JUCE 8, SQLite3 (WAL mode), and Signalsmith Stretch.

Primary entry points:

- `Source/Main.cpp` — JUCE application, macOS dock icon setup, and maximised `DocumentWindow` entry point (`display->userArea`).
- `Source/MainComponent.cpp` — Attached color-tinted tab navigation (`Library`, `Live`, `Settings`), clickable hardware status pills, view switcher, keyboard/MIDI action dispatch, per-song/per-channel-count routing resolution, song announcement coordination, LAN `StageDisplayServer` lifecycle/remote-command dispatch, and transport container (docked bar in Library/Settings, expanded full-height mixer + collapsible right-edge Lyrics/Pads/Meters drawers in Live).
- `Source/Audio/AudioEngine*.cpp` — Modular real-time JUCE audio engine split across 6 subsystem files (`AudioEngine.cpp`, `AudioEngineDevice.cpp`, `AudioEngineGuideAndTts.cpp`, `AudioEngineLoader.cpp`, `AudioEngineNavigation.cpp`, `AudioEngineAmbientPad.cpp`) with chunked 16-bit disk streaming (`StreamingAudioTrack`), phase-locked resampling, Signalsmith Stretch buses, `SoftLimiter`, `AmbientPadSynth`, `TempoMap` + meter automation, Beat Grid anchor alignment & preview, `Pre Song` loop & hard audio gate/cut-off, live Go-to-Click, 4-second raised-cosine fade-out stop, CoreAudio hot-plug failover & Hog Mode, offline Kokoro-82M / macOS TTS announcements, and post-mix peak metering.
- `Source/Database/Database*.cpp` — Modular SQLite3 persistence layer (`DatabaseService.cpp`, `DatabaseSchema.cpp`, `DatabaseSongs.cpp`, `DatabaseRouting.cpp`, `DatabaseSetlists.cpp`, `SqliteStatementGuard.h`) in WAL mode with FK indexes, atomic transactions, targeted in-place updates, per-song/per-channel-count routing profiles, schema migrations, portable backup snapshots, and cascading deletes.

## Project Structure

```
Tracks/
├── CMakeLists.txt                     # Shared MDinaboxData & MDinaboxAppCore libraries, MDinabox.app & test targets (Release default, -O3 DSP)
├── .gitignore                         # Build, database, backup, stems, chord sheets, custom pads, TTS cache ignore rules
├── AGENTS.md                          # Native C++ developer & agent guide
├── README.md                          # User documentation and build instructions
├── docs/
│   └── USER_GUIDE.md                  # Markdown user guide
│
├── assets/                            # Audio packs, Stage Display web UI, Help & branding (core defaults via BinaryData)
│   ├── clicks/
│   │   ├── tone/                      # Embedded default click pack (quarter, accent, eighth, sixteenth)
│   │   ├── Classic/                   # Additional click pack (M4A)
│   │   └── Blip/                      # Additional click pack (M4A)
│   ├── guide/
│   │   ├── af_heart/                  # Embedded default Kokoro guide voice (count-1..12 + section cues)
│   │   ├── af_river/                  # Additional preloaded Kokoro guide voice
│   │   └── af_sarah/                  # Additional preloaded Kokoro guide voice
│   ├── stage_display/
│   │   └── stage.html                 # Embedded LAN Stage Display & opt-in MD Remote web app (/views, /stage)
│   ├── help/
│   │   └── user_guide.html            # Embedded print/PDF-friendly User Manual (served at /help & launched from Help dialog)
│   ├── icon/
│   │   ├── MDinaboxIcon.png           # App bundle & dock icon
│   │   └── MDinaboxWordmark.png       # In-app header wordmark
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
│   ├── MainComponent.h / .cpp         # Header tabs, status pills, routing resolution, action dispatch, Stage server, Relaunch
│   ├── Common/
│   │   ├── AppTheme.h / .cpp          # LookAndFeel dark theme, console fader painting, tab/page tints, arrowless ComboBox
│   │   ├── MacDockIcon.h / .mm        # macOS dock icon helper
│   │   ├── MacPrintHelper.h / .mm     # Native macOS NSPrintOperation helper for ChordPro sheets
│   │   ├── MacSleepAssertion.h / .mm  # RAII IOPMAssertion preventing display/idle sleep during playback
│   │   └── QrCodeGenerator.h          # Offline ISO/IEC 18004 QR code encoder (Versions 1-5, EC Level L)
│   ├── Models/
│   │   ├── AvailableSections.h        # Canonical section cue vocabulary (incl. Pre Song & Count)
│   │   ├── ChordProParser.h / .cpp    # ChordPro parser, transposition, capo, grids, chords-over-lyrics conversion, flow
│   │   ├── MidiBinding.h              # ControlAction, MidiBinding (CC/Note/PC), KeyBinding serialization/matching
│   │   ├── Song.h, SongTrack.h        # Song, SongArrangement, SongSection (direction, subdivisions, MIDI cue), TempoPoint, SongChordSheet
│   │   ├── Setlist.h, SetlistEntry.h  # Setlist, SetlistEntry (justClick, customNotes, transitionMode), SongTransitionMode
│   │   └── StageViewPreset.h          # LAN Stage Display view preset definitions (incl. MD Remote) & JSON serialization
│   ├── Database/
│   │   ├── DatabaseService.h / .cpp   # SQLite3 WAL lifecycle, backup snapshots, path normalization, app_settings CRUD
│   │   ├── SqliteStatementGuard.h     # RAII SqliteStmt wrapper guaranteeing sqlite3_finalize()
│   │   ├── DatabaseSchema.cpp         # Schema creation, indexes & automatic migrations
│   │   ├── DatabaseSongs.cpp          # Song, arrangement, section, tempo-point, chord-sheet & print-setting CRUD
│   │   ├── DatabaseRouting.cpp        # Track mix/gain/mute & per-song, per-output-channel-count routing profiles
│   │   └── DatabaseSetlists.cpp       # Setlist & setlist_items CRUD
│   ├── Audio/
│   │   ├── AudioEngine.h / .cpp       # Real-time audio callback, DSP rendering, transport, anchor preview, mix setters
│   │   ├── AudioEngineDevice.cpp      # CoreAudio hot-plug listeners, System Default failover, Exclusive Output (Hog Mode)
│   │   ├── AudioEngineGuideAndTts.cpp # Click/Kokoro guide packs, voice preloading, offline Kokoro/macOS TTS worker
│   │   ├── AudioEngineLoader.cpp      # Background setlist preloader, chunked disk streamer thread, waveform peaks, loadSong
│   │   ├── AudioEngineNavigation.cpp  # Section spans, Pre Song loop, jumps, Go-to-Click, click-only loop, stretch buses
│   │   ├── AudioEngineAmbientPad.cpp  # Ambient Pad key/preset/custom-pack management, resampling & pitch-shifting cache
│   │   ├── AmbientPadSynth.h          # Built-in 4-preset polyphonic pad synth & seamless-looping custom sample player
│   │   ├── SoftLimiter.h              # Transparent brickwall output limiter
│   │   ├── StreamingAudioTrack.h/.cpp # Chunked 16-bit PCM disk streamer & 4-point cubic Hermite resampler
│   │   ├── Metronome.h / .cpp         # Click accent/subdivisions, variable meters, Pre Song/Count, TempoMap, voice & MIDI cues
│   │   ├── BpmDetector.h              # Onset-envelope autocorrelation auto-BPM detector (prefers Drums stem)
│   │   ├── PitchShiftUtils.h          # Semitone math, +/-10 BPM limits, drum/FX pitch exclusions
│   │   ├── SectionJumpUtils.h         # Section spans, Pre Song helpers, jumps, Go-to-Click, Now/Next banner, ClickLoopController
│   │   ├── TapTempoUtils.h            # Tap-tempo interval tracker
│   │   ├── TempoMap.h                 # Closed-form piecewise constant & linear-ramp tempo + meter map
│   │   └── MidiTempoImporter.h        # Standard MIDI File (.mid) tempo & time-signature importer
│   ├── Services/
│   │   ├── AudioAttachmentService.h / .cpp # WAV/FLAC/MP3/M4A inspection, external storage, FLAC compression, duration checks
│   │   ├── ChordProService.h / .cpp        # Managed chord_sheets/ storage & file import/read/write/cleanup
│   │   ├── ChordProPrintExporter.h         # Printable A4 HTML chord sheet generator
│   │   ├── ControlSurfaceService.h / .cpp  # MIDI device input, per-device profiles, MIDI Learn, keyboard shortcuts
│   │   ├── LibraryBackupService.h / .cpp   # Compressed .zip library backup & restore (DB, stems, chord sheets, custom pads)
│   │   ├── MidiOutputService.h / .cpp      # Outgoing 24-PPQN MIDI Clock & per-section PC/CC/Note MIDI cues
│   │   ├── PadPackService.h / .cpp         # Managed custom_pads/ multi-key folder & single-file bounce import/storage
│   │   ├── StageDisplayServer.h / .cpp     # Embedded HTTP + SSE LAN server (/views, /stage, /api/state, /events, /api/command)
│   │   └── YouTubeStemService.h / .cpp     # Async YouTube/local audio stem extraction process bridge
│   ├── UI/
│   │   ├── Widgets/
│   │   │   ├── AmbientPadPanelComponent.h / .cpp  # Right-drawer key-following Ambient Pad & custom pack controls
│   │   │   ├── AnchorWaveformComponent.h / .cpp   # Beat Grid waveform anchor editor & live click preview
│   │   │   ├── ArrangementEditorDialog.h / .cpp   # Add/Edit/Duplicate Arrangement modal (tracks, sections, tempo/meter, Beat Grid)
│   │   │   ├── BatchChordProImportDialog.h / .cpp # Multi-file ChordPro batch importer with duplicate resolution
│   │   │   ├── BeatPlayheadComponent.h / .cpp     # Clickable waveform/section/bar timeline, meter/click change pills, Pre Song clipping
│   │   │   ├── CalendarPopupComponent.h / .cpp    # Setlist date picker popup
│   │   │   ├── ChordGridRenderer.h                # Bar-line chord grid renderer
│   │   │   ├── ChordSheetPrintRenderer.h          # Paginated A4 ChordPro print layout & renderer
│   │   │   ├── ChordSheetViewerComponent.h / .cpp # Cached ChordPro viewer, printable view, lazy-synced Visual & Source editor
│   │   │   ├── ConsoleFaderSlider.h               # Desk-style vertical fader with cap-only hover/drag
│   │   │   ├── HelpDialogComponent.h / .cpp       # Searchable in-app User Guide + live Shortcuts/MIDI table + tour/manual launch
│   │   │   ├── LiveChordPanelComponent.h / .cpp   # Collapsible Live teleprompter panel (Both/Lyrics/Chords, continuous scroll)
│   │   │   ├── OnboardingTourOverlay.h / .cpp     # Interactive spotlight walkthrough overlay (auto-run once on first launch)
│   │   │   ├── OutputMeterComponent.h / .cpp      # Channel-adaptive right-drawer multi-channel peak meters (30 FPS)
│   │   │   ├── SetlistPrintDialogComponent.h/.cpp # Whole-set printable chord book dialog
│   │   │   ├── TimePopupComponent.h / .cpp        # Setlist time picker popup
│   │   │   ├── TransportComponent.h / .cpp        # Docked transport, Live controls, song/arrangement/drawer coordination
│   │   │   ├── TransportSubWidgets.h              # Internal custom transport buttons, track strip, MD Note pill, crossfade stepper
│   │   │   ├── TransportComponentMixer.cpp        # Unified Click strip (Quart/8th/16th), track strips, channel routing, mute/solo
│   │   │   ├── TransportComponentLayout.cpp       # Live timer polling, Now/Next stage banner, Docked/Expanded paint & resized
│   │   │   └── VisualChordEditorComponent.h/.cpp  # Drag-and-drop visual chords-over-lyrics editor with single-pass glyph layout
│   │   └── Views/
│   │       ├── LibraryView.h / .cpp               # Auto-saving song library, search, ChordPro import/preview/edit, arrangements list
│   │       ├── OpenSetView.h / .cpp               # "Live" tab: set controls, Copy Set, drag-reorder, Save-to-Library, song adder
│   │       ├── SettingsView.h / .cpp              # Settings tab shell & card framing
│   │       ├── SettingsViewAudioTab.cpp           # Audio device, Exclusive Output (Hog Mode), Click/Guide/Song voices, Default Volumes
│   │       ├── SettingsViewStorageTab.cpp         # Audio storage/FLAC, Chord sheets storage, .zip Library Backup & Restore
│   │       ├── SettingsViewMidiTab.cpp            # MIDI Input/Output/Profiles, MIDI Clock/Cues, Keyboard Shortcuts
│   │       └── SettingsViewStageTab.cpp           # LAN Stage Display server, QR code, MD Remote + PIN, Stage View Preset Editor
│   └── Tests/                         # Automated C++ test targets
│       ├── DatabaseTests.cpp          # SQLite schema, CRUD, overrides, MD notes, per-song routing profiles, cascade deletes
│       ├── AudioEngineTests.cpp       # Runner (--filter / --list) for AudioEngineCoreTests, AudioEngineServicesTests, AudioEngineChordStageTests
│       ├── AudioEngineCoreTests.cpp   # Metronome, routing, pitch/tempo, streaming, sections, Pre Song, meters, subdivisions, limiter, pad synth
│       ├── AudioEngineServicesTests.cpp # Storage, FLAC, backups, TempoMap/MIDI import, MIDI bindings/clock, YouTube stems, Auto-BPM
│       ├── AudioEngineChordStageTests.cpp # ChordPro parser/storage/backup, Stage Display server/presets/QR, Chord Flow
│       ├── AppIntegrationTestHelpers.h # Shared headless test helpers (require, pumpMessageLoop, renderAudioBlocks, TempDbGuard)
│       ├── AppIntegrationTests.cpp    # Runner (--filter / --list) for AppAudioIntegrationTests, AppChordUiIntegrationTests, AppLiveUiIntegrationTests
│       ├── AppAudioIntegrationTests.cpp # Headless AudioEngine, Beat Grid, Pre Song, Go-to-Click, Hog Mode, per-song routing profiles
│       ├── AppChordUiIntegrationTests.cpp # ChordSheetViewer, Visual Chord Editor, Chord Grids, Printable & Flow UI
│       └── AppLiveUiIntegrationTests.cpp  # Control surface, SettingsView, OpenSetView, Transport, ConsoleFader, LibraryView, Tour, Notes, Pads
│
├── ThirdParty/                        # External dependencies
│   ├── JUCE/                          # JUCE 8 framework (ignored by git; auto-fetched if absent)
│   └── signalsmith-stretch/           # Header-only polyphonic pitch/time-stretch library
│
├── build/                             # CMake build directory (ignored by git)
├── audio_tracks/                      # Attached user stems (ignored by git; configurable external path in Settings)
├── chord_sheets/                      # Managed ChordPro charts per song (ignored by git)
├── custom_pads/                       # Imported custom Ambient Pad packs (ignored by git)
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
# Configure with CMake (defaults to Release; builds shared MDinaboxData & MDinaboxAppCore static libraries)
.venv/bin/cmake -B build -S .

# Build MDinabox application and all automated test suites
make -C build MDinabox DatabaseTests AudioEngineTests AppIntegrationTests -j 8

# Run all C++ unit & integration tests (or target a single test with --filter / --list)
./build/DatabaseTests
./build/AudioEngineTests
./build/AppIntegrationTests
./build/AppIntegrationTests --filter PerSongChannel

# Sync Release bundle to the canonical launch/relaunch path
rm -rf build/MDinabox_artefacts/MDinabox.app && cp -R build/MDinabox_artefacts/Release/MDinabox.app build/MDinabox_artefacts/MDinabox.app && touch build/MDinabox_artefacts/MDinabox.app

# Launch the compiled macOS app
open build/MDinabox_artefacts/MDinabox.app
```

> **Notes:**
> - Because CMake defaults to `CMAKE_BUILD_TYPE=Release`, `MDinabox.app` is built at `build/MDinabox_artefacts/Release/MDinabox.app`. Always copy it to `build/MDinabox_artefacts/MDinabox.app` after rebuilding so both `open build/MDinabox_artefacts/MDinabox.app` and the in-app **Relaunch** button pick up the new binary.
> - Release builds define `-DNDEBUG`, which strips `assert(...)` macros. Never place side-effecting code inside `assert()`, and prefer explicit runtime checks (e.g., `require(cond, msg)` throwing `std::runtime_error`) in tests.
> - Modifying `assets/stage_display/stage.html` or `assets/help/user_guide.html` triggers `AudioBinaryData` regeneration automatically on the next `make -C build MDinabox ...`.

## Audio Assets

Bundled application assets live in `assets/`:

- **Click packs** (`assets/clicks/<pack>/`): `tone` (embedded default WAVs: `quarter`, `accent`, `eighth`, `sixteenth`), plus selectable packs such as `Classic` and `Blip` (M4A). Accent and normal (quarter) clicks receive a +6 dB gain boost (`kMainClickBoost = 2.0f`) during pack loading in `AudioEngineGuideAndTts.cpp`.
- **Guide voice packs** (`assets/guide/<pack>/`): Preloaded Kokoro neural voices (`af_heart` default embedded count-in + section cues, `af_river`, `af_sarah`), plus additional Kokoro voices synthesized and cached on demand.
- **Stage Display web app** (`assets/stage_display/stage.html`): single-file HTML/CSS/JS app embedded via `AudioBinaryData` for LAN browsers (including opt-in MD Remote view).
- **Icons** (`assets/icon/`): `MDinaboxIcon.png` and `MDinaboxWordmark.png` (embedded into `AudioBinaryData`).
- **Neural TTS weights** (`assets/tts/`, untracked): optional Kokoro-82M ONNX model (`kokoro-v1.0.int8.onnx`) and voices (`voices-v1.0.bin`) powering offline Guide-channel song announcements and on-demand guide voices.

Core defaults are embedded at compile time via `juce_add_binary_data` in `CMakeLists.txt`; additional packs under `assets/clicks/` and `assets/guide/` are discovered dynamically at runtime.

## Arrangements, Attached Audio & Storage

Each song can have zero, one, or multiple **Arrangements** (`SongArrangement`), each with its own name, tempo, key, time signature, optional audio stems, **Track Sections** (with optional spoken `direction`, sticky per-section 8th/16th overrides, and per-section `midiCue`), **Tempo & Meter Map**, **Beat Grid Anchor** (`audioAnchorSeconds`, `audioAnchorBar`), and remembered click settings (`clickAccent`, `clickEighths`, `clickSixteenths`, subdivision gains).

- **Trackless arrangements** are first-class: an arrangement may have no audio folder (click/guide-only) while still carrying its own tempo/key/time signature, sections, spoken section cues, tempo/meter automation, and song-end transitions.
- **"Click Loop" mode** is selectable per song on the **Live** screen (and persisted on `setlist_items.just_click`), ignoring arrangement audio/sections to run pure click-only loop mode with the song's base tempo/key/time signature.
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
- Database access is centralized in `Source/Database/DatabaseService.h` and implemented across `DatabaseService.cpp`, `DatabaseSchema.cpp`, `DatabaseSongs.cpp`, `DatabaseRouting.cpp`, and `DatabaseSetlists.cpp` (using `SqliteStmt` RAII guards from `SqliteStatementGuard.h`).
- Core tables: `songs`, `arrangements`, `tracks`, `song_sections`, `arrangement_tempo_points`, `song_chord_sheets`, `song_channel_routings`, `track_channel_routings`, `setlists`, `setlist_items`, `app_settings`.
- Save methods (`saveSong`, `saveSetlist`) execute inside atomic SQLite transactions (`BEGIN TRANSACTION; ... COMMIT;`).
- `saveSong` upserts arrangements in place (preserving existing `arrangements.id` so `setlist_items.arrangement_id` and `track_channel_routings` stay intact) and recreates child `tracks`, `song_sections`, and `arrangement_tempo_points`.
- Targeted in-place updates (`updateSongBaseParams`, `updateArrangementBaseParams`, `updateSongClickSubdivisions`, `updateArrangementClickSubdivisions`, `updateSongChordSheetPath`, `updateTrackMix`, `updateTrackGain`, `updateTrackMuted`, `updateSetlistItemNotes`, `saveSongClickGuideRouting`, `saveTrackChannelRouting`) update columns directly without regenerating child rows.
- `LibraryBackupService` exports/imports full `.zip` snapshots containing `song_library.sqlite3`, `audio_tracks/`, `chord_sheets/`, and `custom_pads/` (`exportSnapshotToFile()` switches the snapshot to `PRAGMA journal_mode = DELETE;` so backups are self-contained and open cleanly with `SQLITE_OPEN_READONLY`).

## Audio Engine, Streaming, Routing & Pre Song

- **Chunked disk streaming & sample-rate synchronization (`StreamingAudioTrack`, `AudioEngineLoader.cpp`):**
  - Backing track stems stream on demand from disk in 16-bit PCM chunks (`65,536` frames/chunk) with Chunk 0 kept resident for instant start, background prefetch ahead of the playhead/queued section, and automatic eviction of distant chunks.
  - When a stem's native sample rate differs from the active output device's sample rate (e.g., 44.1 kHz stems on 48 kHz AirPods, speakers, or audio interfaces), each chunk is resampled on the fly with phase-locked 4-point cubic Hermite interpolation (`fileSampleRate / targetSampleRate`) for zero drift and seamless chunk boundaries; matching rates take the zero-overhead direct path.
  - `AudioEngine::audioDeviceAboutToStart()` detects output device sample-rate changes, invalidates stale-rate song caches, and reloads click/guide packs and the active song at the new device rate.
- **CoreAudio Hot-Plug & Exclusive Output (`AudioEngineDevice.cpp`):**
  - Automatically follows macOS system default output and recovers when devices are plugged/unplugged.
  - Optional CoreAudio Hog Mode (`audio.exclusive_output`) takes exclusive ownership of the active output device to block macOS alerts/notifications during live sets.
- **Per-song, per-output-channel-count multi-channel routing (`DatabaseRouting.cpp`, `MainComponent.cpp`):**
  - Default split routing sends Click & Guide to Ch 1 (L) and backing tracks to Ch 2 (R) mono until customized.
  - Click, Guide, Track, and Ambient Pad channel assignments are persisted **per song and per available output channel count** (not device name): switching between 2-ch and 4-ch interfaces automatically switches between each song's saved 2-ch and 4-ch profiles, and plugging in a different interface with the same channel count restores that profile immediately.
  - Stereo tracks route across `[outputChannel, outputChannel + 1]` when available; at channel boundaries or in mono mode, stereo audio folds down cleanly using adaptive correlation-aware mono summing.
- **Live Pitch & Tempo Shifting:**
  - Powered by `Signalsmith Stretch`, grouped into `StretchBus` instances by `(outputChannel, routeAsStereo, pitchShiftExcluded)` with `splitComputation = true` (lazily allocated only when pitch != 0 or playback tempo != recorded tempo).
  - Key changes transpose melodic stems by the shortest interval (`[-6, +6]` semitones) while excluding drum, percussion, FX, click, and guide stems (`shouldExcludeFromPitchShift()` in `PitchShiftUtils.h`).
  - Live tempo changes on track-bearing arrangements are clamped to `±10 BPM` around the arrangement's recorded tempo (unclamped `20–300 BPM` in click-only or trackless arrangements).
- **Metronome, Accent, Tempo/Meter Map & Count-In (`Metronome.cpp`, `TempoMap.h`):**
  - Clicks route to `clickChannel` with a unified Click fader box containing `Quart`, `8th`, and `16th` faders (all muted together by the Click Mute button) plus an independent **Accent** toggle.
  - Spoken count-in, section names, and optional section `direction` cues route to `guideChannel` with `guideGain`.
  - `TempoMap` supports step and linear-ramp tempo changes AND mid-song time-signature changes (manual or imported from `.mid` files via `MidiTempoImporter`), locking the Live time-signature dropdown read-only with an explanatory tooltip when meter changes are programmed.
  - Compound meters (`6/8`, `12/8`): tempo defines the dotted-quarter duration (3 eighth-note pulses per dotted quarter). `6/8` accents beat 1 only (`beatInBar == 0`); `12/8` accents every 3 pulses (`beatInBar % 3 == 0`).
- **Pre Song Track Section (`Pre Song` + manual `Count`):**
  - Canonical `"Pre Song"` section (`SongSection::isPreSongSection()`, `SectionSpan::isPreSong`) must be placed at the start of the song and immediately followed by a manual-length `"Count"` section (auto-inserted and validated in `ArrangementEditorDialog.cpp`).
  - `AudioEngine::play()` arms continuous looping by default until Repeat/Loop is disabled, enforces a hard audio gate at `audioGateFrame`, clips pre-roll audio before `audioGateFrame` with a 64-sample micro-fade-in, and excludes `Pre Song` from ChordPro matching.
- **Section/Bar Navigation, Go-to-Click, Fade-Out Stop & Click Loop (`AudioEngineNavigation.cpp`):**
  - Structured timelines support section-level and bar-level selection/scrubbing (toggleable on `BeatPlayheadComponent`), live queued skip/repeat/jump, and end-of-song transitions (default `Cue next song`; options: `Stay in current song`, `Cue next song`, `Autoplay next song`, `Crossfade` 1–4 bars).
  - **Go to Click** smoothly fades out backing tracks (extending 1 bar if pressed late), speaks `"Reverting to click loop"` on the Guide channel, and seamlessly switches to Click Loop at the barline without losing the beat.
  - **Fade-Out Stop** performs a smooth 4-second raised-cosine fade-out across all channels (clicking again stops immediately).
- **Key-Following Ambient Pads (`AmbientPadSynth.h`, `AudioEngineAmbientPad.cpp`, `PadPackService.cpp`):**
  - Independent continuous pad engine (runs even while stopped/fading out) with 4 built-in synth presets plus custom multi-key folder or single-file bounce packs (seamless loop crossfade + Signalsmith pitch-shifting) and Manual/Auto start toggle on Play Live.
- **Guide-Channel Song Announcements (Offline Neural TTS, `AudioEngineGuideAndTts.cpp`):**
  - Uses a persistent local Kokoro-82M Python worker (`scripts/kokoro_tts_worker.py`) with disk cache (`tts_cache/`), RMS loudness matching, musical key pronunciation formatting, and automatic fallback to macOS `say`.
- **Master Output & Metering:**
  - All output channels pass through `SoftLimiter` and are metered at 30 FPS inside the channel-adaptive right-edge `METERS` drawer.

## ChordPro Charts & LAN Stage Display

- **ChordPro Engine (`ChordProParser.h/.cpp`, `ChordProService.h/.cpp`):**
  - Parses ChordPro directives, bare section headers, inline `[Chord]` tags, `{sog}`/`{eog}` bar-line chord grids, tab blocks, and plain chords-over-lyrics conversion/re-conversion.
- **In-App Viewer, Visual Editor & Printable Sheets (`ChordSheetViewerComponent.cpp`, `VisualChordEditorComponent.cpp`, `ChordSheetPrintRenderer.h`):**
  - Cached layout + viewport culling + `FontWidthCache`, lazy edit-control syncing (fast song selection in Library), single-pass `GlyphArrangement` layout in the drag-and-drop Visual Editor, and paginated A4 print/PDF export (single song or whole setlist via `SetlistPrintDialogComponent`).
- **Right-Edge Live Drawers (`TransportComponent`):**
  - Collapsible right-edge drawer with three vertical tabs (`LYRICS`, `PADS`, `METERS`) persisted under `ui.live_right_drawer_tab`.
- **LAN Stage Display & MD Remote (`StageDisplayServer.h/.cpp`, `StageViewPreset.h`, `QrCodeGenerator.h`, `assets/stage_display/stage.html`):**
  - Serves `/views`, `/stage`, `/api/state`, `/events` (SSE), `/api/command` (opt-in PIN-protected MD Remote), and `/help` over LAN HTTP with an offline scannable QR code in Settings.

## Control Surface & MIDI Output

- **Input (`ControlSurfaceService.h/.cpp`, `MidiBinding.h`):** Customizable keyboard shortcuts and per-device MIDI Learn profiles (Note On, CC, PC) persisted in `app_settings`.
- **Output (`MidiOutputService.h/.cpp`):** 24-PPQN MIDI Clock + Start/Stop locked to live BPM/ramps and per-section MIDI PC/CC/Note cues fired on Beat 1.

## UI & LookAndFeel Conventions

- Uses JUCE 8 components (`juce::FontOptions` / `juce::GlyphArrangement`, zero deprecation warnings) and custom dark `AppTheme` + desk-style `ConsoleFaderSlider` (cap-only hover/drag).
- Main window opens maximised to `display->userArea` (keeping macOS menu bar and Dock visible).
- Attached color-tinted tabs for **Song Library** (blue), **Play Live** (purple), and **Settings** (pink), plus clickable header status pills (Audio, MIDI, Storage, Stage Display) that jump directly to the corresponding Settings tab.
- **String encoding note:** Avoid raw UTF-8 punctuation (such as `—`) inside plain `const char*` literals passed to `juce::String`; use ASCII `-` or `juce::String::fromUTF8(...)` to prevent Latin-1 mojibake.

## Git Workflow

- Keep ignored: `build/`, `ThirdParty/JUCE/`, `*.sqlite3`, `*.sqlite3-wal`, `*.sqlite3-shm`, `*.sqlite3-journal`, `audio_tracks/`, `uploaded_tracks/`, `chord_sheets/`, `custom_pads/`, `assets/tts/`, `tts_cache/`, `Backup/`, `MDinabox_Backup_*.zip`, `StageMD_Backup_*.zip`, `Tracks_Backup_*.zip`, `.DS_Store`.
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
