# MDinabox User Guide

Welcome to **MDinabox** — your all-in-one desktop music library, setlist manager, multi-channel backing track player, metronome/guide engine, ChordPro chart viewer/editor, MIDI Clock & cue controller, and local Stage Display server.

---

## 1. Quick Start (5-Minute Setup)

1. **Choose Your Audio Output (`Settings → Audio`)**
   - Open **Settings → Audio** (or click the **Audio** status pill in the top header) and select your audio interface or speakers under **Audio Output Device**.
   - MDinabox automatically detects plugged/unplugged headphones or interfaces and fails over cleanly. On macOS, enable **Exclusive Output (Hog Mode)** during live gigs so system notifications never sound through your outputs.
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
- **SONG DETAILS**: Edit Title, Artist, default Tempo (with **Tap**), Key, Time Signature, and Notes (copied automatically as the starting MD Note when added to a set). **Delete Song** sits at the bottom right (with confirmation).
- **CHORDS**: Switch between attached chord sheets or click **`+ Add`**, **`Edit`**, or **`Remove`** in the top bar. Adjust **Transpose** (`-5` to `+6` relative to the song's key, with **Reset**), **Text** (`A-`, `A+`, **2 Columns**), **Capo** (`0–11`), **Use Arrangement flow**, and **Printable Version** / **Visual Version** (revealing **Fit to 1 Page** and **Print / PDF...**).

### Arrangements (`Import Tracks`, Duplicate, AI Stems & Safety Warnings)
A single song can hold multiple named arrangements (for example, *Full Band*, *Acoustic*, or *Short Ending*):
- **Duplicate Arrangement**: Click **Duplicate Arrangement** next to Add/Edit/Delete to pre-populate a new arrangement (`" copy"`) with all sections, tempo/meter changes, Beat Grid anchor, and click settings.
- **Import Tracks**: Inside **Add / Edit Arrangement**, browse a folder containing WAV, FLAC, MP3, or M4A stems. Files are copied into MDinabox's managed storage only when you confirm the arrangement.
  - When editing an existing arrangement, **Import Tracks** opens blank so your existing tracks remain untouched.
  - The **Clear** button next to **Browse...** only clears the browsed folder path (never removes attached tracks).
  - Attached or newly browsed tracks appear as a compact inline comma-separated list below Tempo/Key. When saved tracks exist, click **Remove Current Tracks** (or **Undo Remove** before saving) to mark them for removal.
  - Replacing or removing existing tracks always displays a confirmation warning when you click **Save Changes**.
- **AI Stem Separation (YouTube)**: Paste a YouTube URL inside **Add / Edit Arrangement** to automatically split it into **4 stems** (Drums, Bass, Other, Vocals) or **6 stems** (Drums, Bass, Guitar, Piano, Other, Vocals) in lossless FLAC format.
- **Trackless (Click/Guide-Only) Arrangements**: Leave **Import Tracks** blank to build an arrangement with click, spoken section cues, and tempo/meter automation.
- **Duration Warnings**: If stem files in a folder have mismatched lengths, MDinabox lists every mismatch so you can verify before saving.

### Track Sections, Directions, Sticky Clicks, MIDI Cues & Pre Song
In the **Sections** tab of the Arrangement editor, define your song's structure (e.g. `Intro`, `Verse 1`, `Chorus 1`, `Bridge`, `Ending`) and bar lengths:
- **Live Inline Editing & Reordering**: Click any row to edit its name, Direction, bar length, click override, or MIDI cue live immediately (no Save button needed) with inline **Duplicate** and **Delete** buttons. Drag rows by their handle to reorder; new rows at the bottom include **Add** and **Cancel**.
- **Spoken Direction Cues**: Add optional free text in the **Direction** box beside the section name (for example, `Chorus` + `drop down`). MDinabox announces `"Chorus, drop down"` and automatically fits whichever count-in numbers remain in the bar.
- **Sticky Per-Section 8ths / 16ths Clicks**: Section 1 defaults to the arrangement's base click toggles; every following section inherits the previous section unless you explicitly change it, and any change stays active for subsequent sections until changed back.
- **Per-Section MIDI Cues**: Click the compact MIDI cue button on any section row to fire a **Program Change**, **CC**, or **Note On/Off** message on Beat 1 of that section (for switching guitar presets, lighting scenes, or synth patches), complete with an inline **Test** button.
- **Copy from (`Other Arrangement` / `ChordPro`)**: Use **`Copy from:`** **Other Arrangement** or **ChordPro** (each greyed out if unavailable) to populate sections from another arrangement or from your chart's `{flow: ...}` / headings.
- **Pre Song**: Add `Pre Song` at the beginning of a song when you want click-only pads/intro space before any backing tracks start:
  - `Pre Song` is always placed at the start and automatically adds a manual-length `Count` section right after it (click `Count` to adjust its length).
  - When you press Play, **`Pre Song` loops continuously by default** with **zero backing-track audio**.
  - To enter the song, turn **Loop** off (click Loop, press `R`, or trigger your MIDI binding). `Pre Song` finishes its current pass and flows straight into `Count` and the song.
  - If your Beat Grid has pre-roll audio longer than your `Count` length, audio before the end of `Pre Song` is cleanly cut off so `Intro` Beat 1 stays dead-on.
  - `Pre Song` never pulls in lyrics and keeps the lyrics teleprompter stationary until `Count` begins.

### Tempo & Meter Map & Beat Grid Anchor
- **Tempo & Meter**: Program instant BPM steps, smooth linear ramps (ritardandos / accelerandos), and bar-based **Time Signature** changes (e.g., dropping into a `6/8` bridge or `2/4` turnaround), or import an existing tempo & meter map directly from a Standard MIDI File (`.mid`).
  - When an arrangement contains programmed meter changes, the **TIME SIGNATURE** dropdown on **Play Live** locks automatically to read-only (with an explanatory tooltip) so you don't accidentally overwrite the meter timeline.
- **Beat Grid**: Align your audio stems to the click visually on the waveform:
  - Apply the auto-detected BPM (prefers the Drums stem when available).
  - Drag the anchor marker onto Beat 1 of any bar/section and click **Preview** to audition the click against your audio.
  - When a song starts with `Pre Song`, Beat Grid `Bar 1` refers to the first musical section after `Pre Song + Count`, so resizing `Count` never shifts your downbeat alignment.

---

## 3. Live Performance (`Play Live`)

### Set & Songs Sidebar
- **SET**: Pick a setlist (dates & times appear as subtitles), set a combined date & time via the calendar icon, or click **New Set**, **Copy Set**, **Delete Set**, or **Print Chord Sheets**.
- **SONGS**: Drag songs to reorder, click the subtle **`x`** button on the right end of any row to remove a song, or use the searchable **Add song to set...** bar at the bottom without interrupting playback.
- **Setlist Badges & Overrides**: Changing Tempo, Key, or Time Signature live highlights that song in amber with a `*` in the setlist without altering your Library defaults. End transitions default to **Cue next song** (no badge); songs set to **Stay**, **Autoplay**, or **Crossfade** display a compact sky-blue transition pill.

### Set-Specific Live MD Notes
- Right beside the active song's title on **Play Live**, an amber **`NOTE`** pill displays your note for that song (or **`+ Note`** when empty).
- When you add a song to a set, its Song Library note is automatically copied in. From then on, the note is **set-specific** — click the pill to edit, **Clear**, or **Reset to Song Note** without modifying your Song Library.
- Notes also push live to Stage Display (amber callout on teleprompter and Chord Sheets views, automatically hidden when empty).

### Play Live Song Settings & `USING` Modes
The left half of the header organizes active song controls into labeled groups: **TEMPO** (with **Tap**), **KEY**, **TIME SIGNATURE**, **ARRANGEMENT** (with an inline **Edit** button to open the full Arrangement Editor right from Play Live), **USING**, **CLICK SOUNDS** (**Accent**, **8ths**, **16ths**), **CHORD SHEET**, **AMBIENT PAD** (**`Manual`** or **`Auto`** — in `Auto`, the pad fades in automatically on Play and fades out on Stop/Fade Out/Song End while staying on across Autoplay/Crossfade transitions; switch to `Manual` anytime to hold the pad while tracks are stopped), and **LIVE EDITS** (**Reset** / **Save to Library**).

Choose how the song plays under **USING**:
- **Click Loop** — continuous click-only loop using the song's base tempo, key, and time signature.
- **Guide** — runs the selected arrangement's full sections, tempo/meter map, and spoken guide cues without loading any backing audio files.
- **Tracks** — full multi-channel backing stems, summed waveform, and spoken cues.

### Playback Buttons, Go to Click, Current/Next & Waveform Scrubbing
- **Playback Deck**: The two-tier transport deck on the right half of the header holds **Prev Song** / **Next Song** (always cue without auto-playing), **Prev Section**, **Play/Pause**, **Stop**, and **Next Section** (plus **Back to Start** in `Click Loop` mode), with **Fade Out** (4-second raised-cosine fade; click again to stop immediately), **Loop**, **Go to Click**, and sky-blue **`AT END`** / **`BARS`** transition controls (**Cue next song** default, **Stay in current song**, **Autoplay next song**, or **Crossfade** 1–4 bars) below.
- **Go to Click**: Need to go spontaneous mid-song? Click **Go to Click** (or trigger its MIDI/keyboard binding) during playback. MDinabox announces *"Reverting to click loop"*, smoothly fades backing tracks out, and drops seamlessly into **Click Loop** at the end of the bar with **no count-in** — never losing your place in the groove.
- **Current / Next & Waveform (`Section` / `Bar` Toggle)**: Glance at the **Current / Next** section banner right above the interactive summed waveform, which also shows stacked bottom-left pills wherever a section changes time signature or 8th/16th clicks:
  - **`Section` mode (default for live safety)**: Click any section while stopped to start there with a 1-bar count-in, or click during playback to queue a seamless jump at the end of the current section (or click the active section / **Loop** to repeat it).
  - **`Bar` mode (rehearsal auditioning)**: Flip the **`[ Section | Bar ]`** toggle on the waveform header to click or drag any bar (or step bar-by-bar with `Left` / `Right` / `◀◀` / `▶▶`) to park a mid-section start bar while stopped or jump directly to Beat 1 of that bar during playback.
- **Live Pitch & Tempo**: Transpose melodic stems (`±6` semitones; drums, percussion, FX, click, and guide stay unpitched) and adjust tempo (`±10 BPM` on tracks, `20–300 BPM` click/guide-only) or tap along with **Tap Tempo**.

### Console Faders, Split L/R Defaults, Soft Limiter & Lyrics Pull-Out
- **Desk-Style Faders**: Mix **Master**, **Click** (plus **8th Click** / **16th Click** when enabled), **Guide**, and individual stem faders alongside live output peak meters. Faders subtly highlight on cap hover and only move when clicked and dragged directly on the cap (scroll-wheel is disabled to prevent accidental bumps on stage).
- **Default Split L/R Routing & Per-Fader Channels**: Out of the box, **Click & Guide** default to **Ch 1 (Left)** and newly attached **Tracks** default to **Ch 2 (Right, mono sum)** for instant split-mono rigs — click the channel dropdown below any fader anytime to change it to another mono output or stereo pair.
- **Per-Channel Soft Limiter**: Every output channel passes through a transparent zero-latency brickwall soft limiter so loud stem sums never clip digitally, without ducking your Click/Guide channel.
- **Solo Safety**: When any stem is soloed, a prominent banner alerts you and lets you clear all solos in one click.
- **Lyrics, Ambient Pads & Output Meters Pull-Out Tabs**: Three vertical pull-tabs on the bottom-right edge switch between **LYRICS** (scrolling teleprompter in **Both**, **Lyrics Only**, or **Chords Only**), **PADS** (key-following **Ambient Pads** with built-in `Warm`, `Shimmer`, and `Deep` synth presets plus **`+` Import Custom Pad Packs** — 12-key/multi-key WAV/FLAC/MP3/M4A folders or single bounced files like Spitfire Audio bounces, looped seamlessly and pitch-shifted across all 12 keys), and **METERS** (live per-channel output meters with dB scale that expand automatically to fit your interface's channel count while giving mixer faders full width when collapsed).

---

## 4. LAN Stage Display & MD Remote

Broadcast live lyrics, transposed chords, set-specific MD Notes, NOW/NEXT cues, beat pulse, waveform, and setlist to any phone, tablet, or stage monitor on the same Wi-Fi network — no app install required.

1. Open **Settings → Stage Display** (or click the **Stage Display** status pill in the top header) and enable **Stage Server**.
2. Have band members scan the **QR Code** in Settings (or open `http://<your-ip>:8090/views` in any browser).
3. On the `/views` landing page, each musician taps their preferred view (customizable via **Configure Views...**, including per-preset **Show MD Notes**):
   - **Full Band** — Teleprompter, NOW/NEXT banner, beat pulse, setlist, and waveform.
   - **Lyrics** — Clean large-print lyrics teleprompter (with MD Notes).
   - **Band Chords** — Transposed chords & lyrics (or Chords Only) with personal capo & transpose support.
   - **MD / Drums** — Large NOW/NEXT cue banner, beat pulse, setlist, and section waveform.
   - **Chord Sheets** — Clean full-chart chord sheet view (with MD Notes).
   - **MD Remote** (`/view/remote`) — Opt-in touch controller for the MD (see below).
4. **Per-Device Capo, Transpose & Settings**: Each musician can tap the gear icon (`⚙`) to adjust their own **Theme**, **Font Size**, **Line Spacing**, **Show/Hide MD Notes**, per-song **Capo (`0–11`)** (showing played keys and guitar-friendly `★` indicators), and local **Transpose (`-5` to `+6`, per-song or all-songs)** without affecting anyone else.
5. **Opt-In MD Remote (`/view/remote`)**:
   - Disabled by default so all band views stay strictly read-only.
   - Enable **Enable MD Remote Control** in **Settings → Stage Display** (and optionally set a **4-digit PIN** lock pad).
   - Gives the MD touch controls for Play/Pause, Stop, Fade Out, Loop, Go to Click / Back to Start, Prev/Next Song, Prev/Next Section, tappable waveform sections (with cyan highlight), a slide-down **Setlist** switcher, and a **Mix & Tempo** drawer (Tempo, Key, Master/Click/Guide faders & Mutes).
6. This User Guide is also available to anyone on the network at `http://<your-ip>:8090/help`.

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
- **Transposition**: Chords inside `[...]` transpose automatically whenever you change the song's key in Library, Live, or via a personal capo/transpose on Stage Display.

---

## 6. Settings, MIDI Clock, Shortcuts & Backups

**Settings** is split into four tabs (switching tabs never interrupts active playback, and clicking any status pill in the top header jumps directly to its matching Settings tab):

- **Audio**:
  - **Audio Output Device, Hot-Plug & Sample-Rate Sync**: Automatically detects connected/disconnected headphones or interfaces and fails over cleanly, while resampling 44.1 kHz stems on 48 kHz devices so tracks stay locked to the click.
  - **Exclusive Output (Hog Mode, macOS)**: Claims exclusive access to your selected audio device so macOS notifications and alert sounds never bleed into your live outputs.
  - **Click & Kokoro Guide Voices**: Pick Click Sound packs, choose from Kokoro neural guide voices (`af_heart` preloaded default plus on-demand voices with **Preload** & **Test**, +6 dB guide boost), and set Default Volumes.
  - **Song Announcements (Offline Neural TTS)**: Enable **Announce song name on Guide channel** to hear `"{Song Title} in {Key}"` (with natural `"B-flat"` / `"F-sharp"` pronunciation) spoken on your Guide channel before pressing Play.
- **Storage & Backup**:
  - Choose independent local or external folders for **Audio Storage & FLAC** (with one-click WAV-to-FLAC compression saving ~40–60% disk space with zero quality loss) and **Chord Sheets Storage**.
  - **Library Backup & Restore (`.zip`)**: Export a complete `.zip` snapshot of your database, stems, setlists, and ChordPro charts — and restore it cleanly on any Mac.
- **MIDI & Shortcuts**:
  - Assign custom keyboard shortcuts or bind any MIDI controller (Note On, CC, or Program Change) with **MIDI Learn** across all 56 actions (including **Go to Click** and **Toggle Ambient Pad**).
  - **MIDI Clock Out (24 PPQN + Start/Stop)**: Select a MIDI output port to sync external guitar pedals, delays, and synths (Helix, Strymon, Kemper, etc.) to your live tempo, compound meters, and tempo ramps, alongside per-section MIDI cues.
  - **Default Keyboard Shortcuts**:
    - `Space` — Play / Pause
    - `Esc` — Stop
    - `F` — Fade Out & Stop (4s)
    - `[` / `]` — Previous / Next Song (cues without auto-playing)
    - `Left` / `Right` — Skip Back / Forward Section (or Bar in `Bar` scrub mode)
    - `R` — Repeat / Loop Current Section (and exit `Pre Song` loop)
    - `T` — Tap Tempo
    - `F1` or `Cmd+/` — Open in-app Help, live bindings & 13-step Guided Tour
- **Stage Display**:
  - Enable the LAN Stage Server, configure port and view presets (including `Show MD Notes`), toggle opt-in **Enable MD Remote Control** + optional 4-digit PIN lock, scan the QR code, and set Click Scroll duration for click-only songs.

---

## 7. Troubleshooting

- **No sound on click or tracks?** Check **Settings → Audio** (or click the **Audio** pill in the top header) to verify your Audio Output Device, check **Exclusive Output (Hog Mode)** if another app holds the interface, and confirm the channel dropdowns below each fader on **Play Live** match your interface outputs (defaults are Click/Guide on Ch 1 L and Tracks on Ch 2 R).
- **Backing track out of sync with the click?** Open the arrangement's **Beat Grid** tab (you can click **Edit** right next to the Arrangement dropdown on Play Live), place the anchor cleanly on Beat 1 of a musical bar (after any count-in), and press **Preview** to confirm alignment.
- **Stage Display or MD Remote won't load on a tablet?** Confirm both devices are on the same Wi-Fi network, **Stage Server** is enabled in **Settings → Stage Display** (plus **Enable MD Remote Control** for `/view/remote`), and macOS Firewall allows incoming connections for MDinabox.
- **Need a refresher during rehearsal?** Click the **`?`** button in the top-right header anytime to search this guide, check your active MIDI/keyboard bindings, or replay the 13-step **Guided Tour**.
