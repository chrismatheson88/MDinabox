# MDinabox User Guide

Welcome to **MDinabox** — your all-in-one desktop music library, setlist manager, multi-channel backing track player, metronome/guide engine, ChordPro chart viewer/editor, and local Stage Display server.

---

## 1. Quick Start (5-Minute Setup)

1. **Choose Your Audio Output (`Settings → Audio`)**
   - Open **Settings → Audio** and select your audio interface or speakers under **Audio Output Device**.
   - Pick your preferred **Click Sound** pack (`tone`, `Classic`, `Blip`), **Guide Voice** (with **Preload** and **Test** for Kokoro neural voices), and optional spoken song & key announcements.
2. **Add Your First Song (`Song Library`)**
   - Open **Song Library** and click **Add new song** at the top of the **SONGS** pane to enter a song manually or import ChordPro files (single, multiple, or a folder).
   - Edit **Title**, **Artist**, **Tempo (BPM)** (with **Tap**), **Key**, **Time**, and **Notes** in **SONG DETAILS** — everything **auto-saves** automatically.
   - Click **Add Arrangement** under **ARRANGEMENTS** to import audio stems (WAV, FLAC, MP3, or M4A), extract 4 or 6 stems from YouTube, or create a click/guide-only arrangement with sections.
3. **View or Edit a ChordPro Chart (Optional)**
   - Use the live **CHORDS** pane on the right side of **Song Library** to click **`+ Add`**, **`Edit`** (Visual chords-over-lyrics drag editor or raw Source mode), or **`Remove`**, and transpose, set a Capo, switch to 2 Columns, or print/export PDFs.
4. **Build a Setlist (`Play Live`)**
   - Switch to **Play Live**, use the **SET** box to create, copy, schedule (via the combined date & time calendar picker), or print chord sheets for a set.
   - Add songs using the **`+`** button on any song row in **Song Library**, or via the searchable **Add song to set...** bar at the bottom of Play Live's **SONGS** list.
5. **Perform Live & Share Stage Screens**
   - Press **Space** (or click Play on the transport deck) to start, click sections on the waveform to jump or repeat, slide out the vertical **LYRICS** tab on the right edge, and enable **Settings → Stage Display** so band members can scan the QR code on their phones or tablets.

---

## 2. Song Library, Arrangements & Chords

**Song Library** is organized into three panes: **SONGS** on the left, **SONG DETAILS** and **ARRANGEMENTS** in the middle, and a live **CHORDS** preview on the right. All edits in **Song Details** auto-save continuously (watch the subtle `"Saved"` status in the top-right header).

- **SONGS**: Click **Add new song** at the top, filter with multi-word search (title, artist, key, notes), and click the **`+`** button at the right end of any song row to add that song directly to any setlist.
- **SONG DETAILS**: Edit Title, Artist, default Tempo (with **Tap**), Key, Time Signature, and Notes. **Delete Song** sits at the bottom right (with confirmation).
- **CHORDS**: Switch between attached chord sheets or click **`+ Add`**, **`Edit`**, or **`Remove`** in the top bar. Adjust **Transpose** (`-5` to `+6` relative to the song's key, with **Reset**), **Text** (`A-`, `A+`, **2 Columns**), **Capo** (`0–11`), **Use Arrangement flow**, and **Printable Version** / **Visual Version** (revealing **Fit to 1 Page** and **Print / PDF...**).

### Arrangements (`Import Tracks`, AI Stems & Safety Warnings)
A single song can hold multiple named arrangements (for example, *Full Band*, *Acoustic*, or *Short Ending*):
- **Import Tracks**: Inside **Add / Edit Arrangement**, browse a folder containing WAV, FLAC, MP3, or M4A stems. Files are copied into MDinabox's managed storage only when you confirm the arrangement.
  - When editing an existing arrangement, **Import Tracks** opens blank so your existing tracks remain untouched.
  - The **Clear** button next to **Browse...** only clears the browsed folder path (never removes attached tracks).
  - Attached or newly browsed tracks appear as a compact inline comma-separated list below Tempo/Key. When saved tracks exist, click **Remove Current Tracks** (or **Undo Remove** before saving) to mark them for removal.
  - Replacing or removing existing tracks always displays a confirmation warning when you click **Save Changes**.
- **AI Stem Separation (YouTube)**: Paste a YouTube URL inside **Add / Edit Arrangement** to automatically split it into **4 stems** (Drums, Bass, Other, Vocals) or **6 stems** (Drums, Bass, Guitar, Piano, Other, Vocals) in lossless FLAC format.
- **Trackless (Click/Guide-Only) Arrangements**: Leave **Import Tracks** blank to build an arrangement with click, spoken section cues, and tempo automation.
- **Duration Warnings**: If stem files in a folder have mismatched lengths, MDinabox lists every mismatch so you can verify before saving.

### Track Sections & Pre Song
In the **Sections** tab of the Arrangement editor, define your song's structure (e.g. `Intro`, `Verse 1`, `Chorus 1`, `Bridge`, `Ending`) and bar lengths:
- **Live Inline Editing & Reordering**: Click any row to edit its name or bar length live immediately (no Save button needed) with inline **Duplicate** and **Delete** buttons. Drag rows by their handle to reorder; new rows at the bottom include **Add** and **Cancel**.
- **Copy from (`Other Arrangement` / `ChordPro`)**: Use **`Copy from:`** **Other Arrangement** or **ChordPro** (each greyed out if unavailable) to populate sections from another arrangement or from your chart's `{flow: ...}` / headings.
- **Pre Song**: Add `Pre Song` at the beginning of a song when you want click-only pads/intro space before any backing tracks start:
  - `Pre Song` is always placed at the start and automatically adds a manual-length `Count` section right after it (click `Count` to adjust its length).
  - When you press Play, **`Pre Song` loops continuously by default** with **zero backing-track audio**.
  - To enter the song, turn **Loop** off (click Loop, press `R`, or trigger your MIDI binding). `Pre Song` finishes its current pass and flows straight into `Count` and the song.
  - If your Beat Grid has pre-roll audio longer than your `Count` length, audio before the end of `Pre Song` is cleanly cut off so `Intro` Beat 1 stays dead-on.
  - `Pre Song` never pulls in lyrics and keeps the lyrics teleprompter stationary until `Count` begins.

### Tempo Map & Beat Grid Anchor
- **Tempo Map**: Add instant tempo changes or smooth linear ramps (ritardandos / accelerandos), or import an existing tempo map directly from a Standard MIDI File (`.mid`).
- **Beat Grid**: Align your audio stems to the click visually on the waveform:
  - Apply the auto-detected BPM (prefers the Drums stem when available).
  - Drag the anchor marker onto Beat 1 of any bar/section and click **Preview** to audition the click against your audio.
  - When a song starts with `Pre Song`, Beat Grid `Bar 1` refers to the first musical section after `Pre Song + Count`, so resizing `Count` never shifts your downbeat alignment.

---

## 3. Live Performance (`Play Live`)

### Set & Songs Sidebar
- **SET**: Pick a setlist (dates & times appear as subtitles), set a combined date & time via the calendar icon, or click **New Set**, **Copy Set**, **Delete Set**, or **Print Chord Sheets**.
- **SONGS**: Drag songs to reorder, click the subtle **`x`** button on the right end of any row to remove a song, or use the searchable **Add song to set...** bar at the bottom without interrupting playback.
- **Setlist Overrides**: Changing Tempo, Key, or Time Signature live highlights that song in amber with a `*` in the setlist without altering your Library defaults.

### Play Live Song Settings & `USING` Modes
The left half of the header organizes active song controls into labeled groups: **TEMPO** (with **Tap**), **KEY**, **TIME SIGNATURE**, **ARRANGEMENT**, **USING**, **CLICK SOUNDS** (**Accent**, **8ths**, **16ths**), **CHORD SHEET**, and **LIVE EDITS** (**Reset** / **Save to Library**).

Choose how the song plays under **USING**:
- **Click Loop** — continuous click-only loop using the song's base tempo, key, and time signature.
- **Guide** — runs the selected arrangement's full sections, tempo map, and spoken guide cues without loading any backing audio files.
- **Tracks** — full multi-channel backing stems, summed waveform, and spoken cues.

### Playback Buttons, Current/Next & Waveform
- **Playback Deck**: The two-tier transport deck on the right half of the header holds **Prev Song**, **Prev Section**, **Play/Pause**, **Stop**, **Next Section**, and **Next Song** (plus **Back to Start** in `Click Loop` mode), with **Fade Out** (4-second raised-cosine fade; click again to stop immediately), **Loop**, and **AT END** transitions (**Stay in current song**, **Cue next song**, **Autoplay next song**, or **Crossfade** 1–4 bars) below.
- **Current / Next & Waveform**: Glance at the **Current / Next** section banner right above the interactive summed waveform:
  - **Before Play**: Click any section on the waveform (or use `Left` / `Right`) to start partway through the song with a 1-bar count-in.
  - **During Play**: Click any section on the waveform to queue a seamless jump at the end of the current section, or click the active section (or **Loop**) to repeat it.
- **Live Pitch & Tempo**: Transpose melodic stems (`±6` semitones; drums, percussion, FX, click, and guide stay unpitched) and adjust tempo (`±10 BPM` on tracks, `20–300 BPM` click/guide-only) or tap along with **Tap Tempo**.

### Console Faders, Routing & Lyrics Pull-Out
- **Desk-Style Faders**: Mix **Master**, **Click** (plus **8th Click** / **16th Click** when enabled), **Guide**, and individual stem faders alongside live output peak meters. Faders subtly highlight on cap hover and only move when clicked and dragged directly on the cap (scroll-wheel is disabled to prevent accidental bumps on stage).
- **Per-Fader Channel Routing**: Click the channel dropdown below Click, Guide, or any stem fader to route to hardware mono outputs or stereo pairs (stereo tracks fold to mono cleanly when routed to mono outputs).
- **Solo Safety**: When any stem is soloed, a prominent banner alerts you and lets you clear all solos in one click.
- **Lyrics Pull-Out**: Click the vertical **LYRICS** tab on the right edge to expand or collapse the live scrolling teleprompter (up to 40% of Play Live width while faders resize smoothly to fit), switching between **Both**, **Lyrics Only**, and **Chords Only**.

---

## 4. LAN Stage Display

Broadcast live lyrics, transposed chords, NOW/NEXT cues, beat pulse, waveform, and setlist to any phone, tablet, or stage monitor on the same Wi-Fi network — no app install required.

1. Open **Settings → Stage Display** and enable **Stage Server**.
2. Have band members scan the **QR Code** in Settings (or open `http://<your-ip>:8090/views` in any browser).
3. On the `/views` landing page, each musician taps their preferred view (customizable via **Configure Views...**):
   - **Full Band** — Teleprompter, NOW/NEXT banner, beat pulse, setlist, and waveform.
   - **Lyrics** — Clean large-print lyrics teleprompter.
   - **Band Chords** — Transposed chords & lyrics (or Chords Only) with personal capo support.
   - **MD / Drums** — Large NOW/NEXT cue banner, beat pulse, setlist, and section waveform.
   - **Chord Sheets** — Clean full-chart chord sheet view.
4. Each device can tap the gear icon (`⚙`) to customize its own **Theme**, **Font Size**, **Line Spacing**, and (on chord views) **Personal Capo** without affecting anyone else.
5. This User Guide is also available to anyone on the network at `http://<your-ip>:8090/help`.

---

## 5. ChordPro Quick Reference

MDinabox supports standard ChordPro syntax as well as simple plain-text headers:

```text
{title: Amazing Grace}
{artist: Traditional}
{key: G}
{tempo: 72}
{time: 3/4}
{flow: Verse 1, Chorus, Verse 2, Chorus}

Verse 1:
[G]Amazing [G7]grace how [C]sweet the [G]sound
That saved a [Em]wretch like [D]me

Chorus:
[G]My chains are [C]gone, I've been set [G]free

Verse 2:
[G]'Twas grace that [G7]taught my [C]heart to [G]fear

Chorus:
```

- **Visual & Source Editing**: Click **Edit** in Song Library's **CHORDS** bar to drag chords directly over lyrics in **Visual Mode** (with snapping and Undo/Redo) or edit raw text in **Source Mode**.
- **Auto-Repeat Empty Sections**: Writing a section title with no lines underneath (like the second `Chorus:` above) or `{chorus}` automatically reuses the lyrics and chords from the matching populated section.
- **Shorthand Headers**: `V1:`, `Ch:`, `Br:`, `PC:`, `Intro:`, `Outro:`, `Tag:` are all recognized and matched to your Track Sections automatically.
- **Transposition**: Chords inside `[...]` transpose automatically whenever you change the song's key in Library, Live, or via a personal capo on Stage Display.

---

## 6. Settings, Shortcuts & Backups

**Settings** is split into four tabs (switching tabs never interrupts active playback):

- **Audio**:
  - **Audio Output Device & Sample-Rate Sync**: Automatically resamples 44.1 kHz stems on 48 kHz devices (AirPods, MacBook speakers, 48 kHz interfaces) so tracks stay locked to the click.
  - **Click & Kokoro Guide Voices**: Pick Click Sound packs, choose from Kokoro neural guide voices (`af_heart` preloaded default plus on-demand voices with **Preload** & **Test**, +6 dB guide boost), and set Default Volumes.
  - **Song Announcements (Offline Neural TTS)**: Enable **Announce song name on Guide channel** to hear `"{Song Title} in {Key}"` (with natural `"B-flat"` / `"F-sharp"` pronunciation) spoken on your Guide channel before pressing Play.
- **Storage & Backup**:
  - Choose independent local or external folders for **Audio Storage & FLAC** (with one-click WAV-to-FLAC compression saving ~40–60% disk space with zero quality loss) and **Chord Sheets Storage**.
  - **Library Backup & Restore (`.zip`)**: Export a complete `.zip` snapshot of your database, stems, setlists, and ChordPro charts — and restore it cleanly on any Mac.
- **MIDI & Shortcuts**:
  - Assign custom keyboard shortcuts or bind any MIDI controller (Note On, CC, or Program Change) with **MIDI Learn**.
  - **Default Keyboard Shortcuts**:
    - `Space` — Play / Pause
    - `Esc` — Stop
    - `F` — Fade Out & Stop (4s)
    - `[` / `]` — Previous / Next Song
    - `Left` / `Right` — Skip Back / Forward Section
    - `R` — Repeat / Loop Current Section (and exit `Pre Song` loop)
    - `T` — Tap Tempo
    - `F1` or `Cmd+/` — Open in-app Help, live bindings & 13-step Guided Tour
- **Stage Display**:
  - Enable the LAN Stage Server, configure port and view presets, scan the QR code, and set Click Scroll duration for click-only songs.

---

## 7. Troubleshooting

- **No sound on click or tracks?** Check **Settings → Audio** to verify your Audio Output Device, and confirm the channel dropdowns below each fader on **Play Live** match your interface outputs.
- **Backing track out of sync with the click?** Open the arrangement's **Beat Grid** tab, place the anchor cleanly on Beat 1 of a musical bar (after any count-in), and press **Preview** to confirm alignment.
- **Stage Display won't load on a tablet?** Confirm both devices are on the same Wi-Fi network, Stage Server is enabled in **Settings → Stage Display**, and macOS Firewall allows incoming connections for MDinabox.
- **Need a refresher during rehearsal?** Click the **`?`** button in the top-right header anytime to search this guide, check your active MIDI/keyboard bindings, or replay the 13-step **Guided Tour**.
