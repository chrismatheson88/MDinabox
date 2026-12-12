# MDinabox User Guide

Welcome to **MDinabox** — your all-in-one desktop music library, setlist manager, multi-channel backing track player, metronome/guide engine, ChordPro chart viewer, and local Stage Display server.

---

## 1. Quick Start (5-Minute Setup)

1. **Choose Your Audio Output (`Settings`)**
   - Open the **Settings** tab and select your audio interface or speakers under **Audio Device**.
   - Pick your preferred **Click Sound Pack** (`tone`, `Classic`, `Blip`) and **Guide Voice Pack** (`female`, `playback_female`).
2. **Add Your First Song (`Song Library`)**
   - Open **Song Library** and click **+ New Song**.
   - Enter the **Title**, **Artist**, **Tempo (BPM)**, **Key**, and **Time Signature** — everything **auto-saves** automatically.
   - Click **+ Add Arrangement** to attach audio stems (WAV, FLAC, MP3, or M4A), extract stems from a YouTube URL or audio file, or create a click/guide-only arrangement with sections.
3. **Attach a ChordPro Chart (Optional)**
   - Click **Import Chord Sheet** or **Create Chord Sheet** to add lyrics and chords that automatically transpose and scroll with your song.
4. **Build a Setlist (`Play Live`)**
   - Switch to **Play Live**, click **New Set**, give it a name/date/time, and add songs using the searchable **Add song to set...** bar at the bottom of the sidebar.
5. **Perform Live & Share Stage Screens**
   - Press **Space** (or Play) to start, click sections on the timeline to jump or repeat, and open the **Stage Display** QR code in **Settings** so band members can view live lyrics/chords on their phones or tablets.

---

## 2. Song Library & Arrangements

All changes in **Song Library** auto-save automatically (watch the `"Saving..."` / `"Saved"` indicator in the top-right). Use the multi-word search bar above the song list to find any song instantly.

### Arrangements (Tracks vs. Trackless)
A single song can have multiple named arrangements (for example, *Full Band*, *Acoustic*, or *Short Ending*):
- **Audio Stems**: Select a folder containing WAV, FLAC, MP3, or M4A stems. Files are copied into MDinabox's managed storage (`audio_tracks/`) only when you confirm the arrangement.
- **AI Stem Separation (YouTube / Local Audio)**: Inside **Add / Edit Arrangement**, paste a YouTube URL or pick a local audio file to automatically split it into **4 stems** (Drums, Bass, Other, Vocals) or **6 stems** (Drums, Bass, Guitar, Piano, Other, Vocals) in lossless FLAC format.
- **Trackless (Click/Guide-Only) Arrangements**: Leave the audio folder empty to build an arrangement with just click, spoken section cues, and tempo automation.
- **Duration Warnings**: If stem files in a folder have mismatched lengths, MDinabox lists every mismatch so you can verify before saving.

### Track Sections & Pre Song
In the **Track Sections** tab of the Arrangement editor, define your song's structure (e.g. `Intro`, `Verse 1`, `Chorus 1`, `Bridge`, `Ending`) and bar lengths:
- **From ChordPro**: If the song has a ChordPro chart attached, click **From ChordPro** to automatically suggest Track Sections from `{flow: ...}` or your chart's section headers.
- **Pre Song**: Add `Pre Song` at the beginning of a song when you want click-only pads/intro space before any backing tracks start:
  - `Pre Song` is always placed at the start and automatically adds a manual-length `Count` section right after it (click `Count` to change its length, e.g. 1 or 2 bars).
  - When you press Play, **`Pre Song` loops continuously by default** with **zero backing-track audio**.
  - To enter the song, turn **Repeat/Loop** off (click the Loop button, press your Repeat shortcut, or trigger your MIDI binding). `Pre Song` finishes its current pass and flows straight into `Count` and the song.
  - If your Beat Grid has pre-roll audio longer than your `Count` length, audio before the end of `Pre Song` is cleanly cut off so `Intro` Beat 1 stays dead-on.
  - `Pre Song` never pulls in lyrics and keeps the lyrics teleprompter stationary until `Count` begins.

### Tempo Map & Beat Grid Anchor
- **Tempo Map**: Add instant tempo changes or smooth linear ramps (ritardandos / accelerandos), or import an existing tempo map directly from a Standard MIDI File (`.mid`).
- **Beat Grid**: Align your audio stems to the click visually on the waveform:
  - Use **Auto-BPM** to detect tempo automatically (prefers the Drums stem when available).
  - Drag the anchor marker onto Beat 1 of any bar/section and click **Preview** to audition the click against your audio.
  - When a song starts with `Pre Song`, Beat Grid `Bar 1` refers to the first musical section after `Pre Song + Count`, so resizing `Count` never shifts your downbeat alignment.

---

## 3. Live Performance (`Play Live`)

### Managing Your Setlist
- **Set Controls**: Switch sets from the dropdown (dates & times appear as subtitles), edit Date/Time, or click **New Set**, **Duplicate Set**, or **Delete Set**.
- **Adding & Reordering**: Use **Add song to set...** to search and append songs without interrupting the currently playing song. Drag songs up or down to reorder your set.
- **Setlist Overrides**: Changing BPM, Key, or Time Signature live highlights that song in amber with a `*` in the setlist (keeping your Library defaults untouched). On click-only or trackless arrangements, click **Save changes to library** in the top-right to make your live edits permanent, or **Reset** to revert.
- **Just Click Mode**: Switch any song's arrangement selector to **Just click** to ignore stems/sections and run pure click-only loop mode.

### Transport, Section Jumps & Transitions
- **Section Navigation**:
  - **Before Play**: Click any section on the timeline (or use `<<` / `>>`) to start partway through the song with a 1-bar count-in.
  - **During Play**: Click any section on the timeline to queue a seamless jump at the end of the current section, or click the active section (or **Repeat**) to loop it.
- **Fade-Out Stop**: Smoothly fades all channels out over 4 seconds (click a second time while fading for an immediate hard stop).
- **Back to Start (`Just click` mode)**: Press **Back to Start** to restart from the 2-bar count-in at the end of the current bar and automatically resume looping afterward.
- **At End Transitions**: Choose per song what happens when it finishes:
  - **Stay in current song** — stops cleanly at the end.
  - **Cue next song** — selects the next song in the set and waits for you to press Play.
  - **Autoplay next song** — immediately starts the next song.
  - **Crossfade (1–4 bars)** — begins the next song early while smoothly fading out the outgoing song's stems.
- **Live Pitch & Tempo**: Transpose melodic stems (`±6` semitones; drums, percussion, FX, click, and guide are automatically excluded from pitch shifting) and adjust tempo (`±10 BPM` on tracks, `20–300 BPM` click-only) or tap along with **Tap Tempo**.

### Mixer, Click Options & Output Routing
- **Click Controls**: Toggle **Accent** (uncheck to make every main beat a normal click), **8ths**, and **16ths**, each with its own level fader.
- **Per-Fader Channel Routing**: Click the channel button below Master, Click, Guide, or any stem fader to route it to any hardware mono output or stereo pair (tracks automatically fold to mono cleanly when routed to mono outputs).
- **Solo Safety**: When any stem is soloed, a prominent indicator alerts you so you don't accidentally start a song with muted instruments.
- **Live Lyrics Panel**: Click the vertical **LYRICS** tab on the right edge to expand or collapse the live scrolling lyrics/chords teleprompter (switch between **Both**, **Lyrics Only**, and **Chords Only**).

---

## 4. LAN Stage Display

Broadcast live lyrics, transposed chords, NOW/NEXT cues, beat pulse, waveform, and setlist to any phone, tablet, or stage monitor on the same Wi-Fi network — no app install required.

1. Open **Settings** and enable **Stage Display Server**.
2. Have band members scan the **QR Code** in Settings (or open `http://<your-ip>:8090/views` in any browser).
3. On the `/views` landing page, each musician taps their preferred view:
   - **Full Band** — Teleprompter, NOW/NEXT banner, beat pulse, setlist, and waveform.
   - **Lyrics** — Clean large-print lyrics teleprompter.
   - **Band Chords** — Transposed chords & lyrics (or Chords Only) with personal capo support.
   - **MD / Drums** — Large NOW/NEXT cue banner, beat pulse, setlist, and section waveform.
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

- **Auto-Repeat Empty Sections**: Writing a section title with no lines underneath (like the second `Chorus:` above) or `{chorus}` automatically reuses the lyrics and chords from the matching populated section.
- **Shorthand Headers**: `V1:`, `Ch:`, `Br:`, `PC:`, `Intro:`, `Outro:`, `Tag:` are all recognized and matched to your Track Sections automatically.
- **Transposition**: Chords inside `[...]` transpose automatically whenever you change the song's key in Library, Live, or via a personal capo on Stage Display.

---

## 6. Settings, Shortcuts & Backups

- **Audio Device & Sample-Rate Sync**: MDinabox automatically resamples 44.1 kHz stems on 48 kHz devices (like AirPods, MacBook speakers, or 48 kHz interfaces) so tracks stay locked to the click.
- **Song Announcements (Offline Neural TTS)**: Enable **Announce song names on Guide** to hear the next song's title spoken in your in-ears before you press Play. Choose from 8 offline neural voices or the macOS system voice.
- **External Audio Storage & FLAC Compression**: Store stems in a custom folder or external drive, and convert WAV stems to lossless FLAC to save ~40–60% disk space with zero quality loss.
- **Keyboard Shortcuts & MIDI Learn**: Click any action box in **Settings** to assign a custom keyboard shortcut or press a button/pad/pedal on a MIDI controller (Note On, CC, or Program Change).
- **Default Keyboard Shortcuts**:
  - `Space` — Play / Pause
  - `Esc` — Stop
  - `F` — Fade Out & Stop (4s)
  - `[` / `]` — Previous / Next Song
  - `Left` / `Right` — Skip Back / Forward Section
  - `R` — Repeat / Loop Current Section (and exit `Pre Song` loop)
  - `T` — Tap Tempo
  - `F1` or `Cmd+/` — Open in-app Help & User Guide
- **Library Backup & Restore (`.zip`)**: Export a complete `.zip` snapshot of your database, stems, setlists, and ChordPro charts — and restore it cleanly on any Mac from **Settings**.

---

## 7. Troubleshooting

- **No sound on click or tracks?** Check **Audio Device** in Settings and verify the channel numbers below each fader on the **Live** screen match your interface outputs.
- **Backing track out of sync with the click?** Open the arrangement's **Beat Grid** tab, place the anchor cleanly on Beat 1 of a musical bar (after any count-in), and press **Preview** to confirm alignment.
- **Stage Display won't load on a tablet?** Confirm both devices are on the same Wi-Fi network, Stage Display is enabled in Settings, and macOS Firewall allows incoming connections for MDinabox.
- **Need a refresher during rehearsal?** Click the **`?`** button in the top-right header anytime to search this guide, check your active MIDI/keyboard bindings, or replay the **Guided Tour**.
