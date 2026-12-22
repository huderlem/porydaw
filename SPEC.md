# porydaw — Design Specification

*Status: v1, approved — 2026-07-03*

porydaw is a purpose-built, cross-platform (Windows/macOS/Linux) DAW for composing and
editing music for Gen 3 Pokémon decompilation projects (pokeemerald, pokefirered,
pokeruby, and forks). It is configured with a single path — the user's decomp project
directory — and from that it knows how to load instruments, samples, and songs, play
them back GBA-accurately, and save drop-in `.mid` files that the project's existing
`mid2agb` build pipeline consumes unchanged.

## 1. Vision

**Primary audience:** ROM hackers who are *not* DAW power users — people who want to
import a MIDI file, tweak an existing song, or compose something simple without
learning Reaper/FL Studio, voicegroup assembly syntax, or the m4a CC conventions.

**Secondary audience:** power users, who keep their preferred DAW + the poryaaaa CLAP
plugin for composition, but may still use porydaw for quick edits, project-aware
auditioning, and its m4a-semantic views.

**Design principle:** the editor's data model *is* the m4a engine's constraint set.
Track count, polyphony, quantization, and parameter semantics are first-class concepts
in the UI, not fights against a general-purpose DAW's assumptions.

### Non-goals

- No audio tracks, recording, or mixing buses. m4a is a MIDI-sequence engine; so is porydaw.
- No plugin hosting (CLAP/VST). There is exactly one instrument: the embedded poryaaaa engine.
  Power users who want plugin routing already have poryaaaa.clap in their DAW of choice.
- Not a replacement for power users' DAWs. Interop with them instead (see §4).
- No editing of project files beyond the song-related set: `.mid` files,
  `sound/songs/midi/midi.cfg`, the registration files, and voicegroup
  `.inc` files (see §6, "song-files write-back").

## 2. Locked decisions

| Decision | Choice | Rationale |
|---|---|---|
| Fork vs. scratch | **Build from scratch** | Existing DAWs (LMMS, Qtractor, Ardour, …) are enormous codebases centered on features we don't need (audio tracks, plugin graphs), while porydaw's value is m4a-native constraints. The hard real-time parts already exist in poryaaaa. |
| UI stack | **Qt 6 / C++** | Same stack as porymap: proven cross-platform shipping to this exact audience, native menus/dialogs/docking, well-trodden piano-roll territory (LMMS/Qtractor are Qt). |
| Song source of truth | **The `.mid` file is canonical** | porydaw edits `sound/songs/midi/*.mid` in place, constrained to the mid2agb-compatible subset. Saving *is* exporting. Perfect interop: the same file opens in any DAW; porydaw can never corrupt a build. |
| Project write-back depth | **All song-related files** *(revised 2026-07-05; originally "songs only" with copy-paste snippets)* | porydaw writes `.mid` files, the song's `midi.cfg` line, and the registration files (`song_table.inc`, `songs.h`, `ld_script.ld`, `charmap.txt`, `src/debug.c`) directly — inserting or correcting only the song's own lines, byte-conservative for everything else (§6.3). Voicegroup `.inc` files: the editor rewrites only the edited voice lines, preserving every other byte (§5.3). Nothing outside this set is ever modified. |
| Repo shape | **New repo; poryaaaa as git submodule** | porydaw is its own CMake project consuming poryaaaa's engine sources (`ENGINE_SOURCES` set). Fixes the engine needs (see §9) are upstreamed to poryaaaa so the CLAP plugin benefits too. |
| Synth | **poryaaaa engine core, statically linked** | `plugin/m4a_engine.{h,c}` + `m4a_channel.c` + `m4a_tables.c` + the mixers (`m4a_mixer.c`, `m4a_hq_mixer.c`), the GBA output model (`m4a_gba.c`, `m4a_psg.c`, `m4a_resampler.c`) + `voicegroup_loader.c` — a self-contained C11 library with no CLAP/GUI dependency, already proven embeddable by `cmd/poryaaaa_render.c`. |

## 3. Architecture

Four layers; dependencies point downward only.

```
┌─────────────────────────────────────────────────────────┐
│  UI shell (Qt 6 / C++)                                  │
│  main window · track list · piano roll · automation     │
│  lanes · instrument browser · transport · wizards       │
├─────────────────────────────────────────────────────────┤
│  Script host (C++ · QJSEngine, src/scripting/)          │
│  plugin discovery/manifests · per-plugin JS engine +    │
│  watchdog · hot reload · `porydaw.*` facades · edit     │
│  transactions (one undo entry each) · Script Console    │
│  dock · Settings → Plugins (docs/scripting/)            │
├─────────────────────────────────────────────────────────┤
│  Document + Sequencer (C++)                             │
│  SongDocument (in-memory SMF + m4a semantics) · undo/   │
│  redo · mid2agb simulation (LUTs, CC map) · transport   │
│  state · sample-accurate event scheduler                │
├─────────────────────────────────────────────────────────┤
│  Decomp Project Adapter (C++)                           │
│  project discovery/profile · song list (song_table.inc, │
│  songs.h, midi.cfg) · SMF read/write · midi.cfg write · │
│  registration writer                                    │
├─────────────────────────────────────────────────────────┤
│  poryaaaa engine core (C11, git submodule)              │
│  m4a_engine · m4a_channel · voicegroup_loader ·         │
│  reverb/tables  +  miniaudio for device output          │
└─────────────────────────────────────────────────────────┘
```

### Threading model

- **UI thread:** all Qt widgets, document mutation, undo/redo, and every
  plugin script (each plugin owns one `QJSEngine`; a watchdog thread only
  ever calls `setInterrupted` on a script that overruns its budget). The
  audio callback never touches a script engine.
- **Audio thread:** miniaudio (or RtAudio) callback owning the `M4AEngine` instance;
  runs the sequencer, calling `m4a_engine_note_on/off/cc/pitch_bend` and
  `m4a_engine_process(outL, outR, n)`.
- Communication via lock-free SPSC queues: UI → audio (transport commands, immutable
  snapshots of the playable event timeline, live-edit "preview note" events) and
  audio → UI (playhead position, polyphony/overflow telemetry from the engine's
  debug counters — the UI takes a lock-free snapshot copy of the counters, channel
  states, and event ring each tick). The sequencer stamps the engine's
  `polyEventClock` with each note-on's timeline tick so overflow events carry song
  positions; live/preview notes stamp a sentinel instead.
- Document edits during playback swap in a new immutable timeline snapshot; the
  sequencer picks it up at the next tick boundary. No locks on the audio thread.

The engine is multi-instance-safe (all state hangs off a caller-owned `M4AEngine`),
so an optional second instance can serve auditioning (clicking piano keys / previewing
voices) without disturbing playback.

## 4. Data model: the song document

### 4.1 Canonical storage: Standard MIDI File

The document is `sound/songs/midi/<song>.mid`, plus its options line in
`sound/songs/midi/midi.cfg` (e.g. `mus_foo.mid: -E -R50 -G_foo -V080`). porydaw:

- Reads any SMF, but **writes only the mid2agb-compatible subset** (format 1,
  channel-per-track semantics as mid2agb expects, the CC vocabulary below, loop
  markers as `[` / `]` text/marker meta events). A format-0 file is coerced to
  format 1 at the parse layer (`SmfFile::read` → `convertToFormat1`, so an
  unconverted file cannot escape it): a conductor chunk 0 for the non-channel
  metas plus one chunk per used channel in ascending channel order — the order
  mid2agb emits agb tracks for a format-0 file, so the compiled `.s` output is
  unchanged (`--roundtrip` proves it). Channel-Prefix-scoped text metas travel
  to their channel's chunk — except marker text, which stays (prefixed) in the
  conductor chunk where mid2agb reads it, and a prefixed name on a channel
  with no events becomes a name-only chunk rather than lost data. Everything
  past the parse layer deals in format 1 only.
- Preserves unrecognized meta events and any data it doesn't model on round-trip,
  so a file authored in another DAW survives a porydaw edit session.
- Treats the `midi.cfg` flags as song properties editable in a Song Settings panel:
  voicegroup (`-G`), master volume (`-V`), reverb (`-R`), priority (`-P`),
  clocks/beat (`-X`), exact gate (`-E`), compression (`-N`).

### 4.2 The m4a semantic layer (presentation, not storage)

The stored bytes are plain MIDI; the UI *presents* them in m4a terms using mid2agb's
mapping (from `tools/mid2agb/agb.cpp`):

| MIDI event | m4a meaning | UI presentation |
|---|---|---|
| Program change | `VOICE n` | Instrument picker showing the actual voicegroup entry (name, type, ADSR) |
| CC 1 | `MOD` (LFO depth) | "Modulation" lane |
| CC 5 | `PORTAMENTO` (ext) | Advanced view only (engine opt-in, never enabled) |
| CC 7 / CC 10 | `VOL` / `PAN` | Volume / Pan lanes |
| CC 12–17, 33, 39 | `MEMACC` ops, loop label, `PRIO` | Advanced view only |
| CC 23 / 25 | `PWMC` / `PWMS` (ext) | Advanced view only (engine opt-in, never enabled) |
| CC 24 | `TUNE` | Fine-tune lane |
| CC 20 | `BENDR` | Bend-range lane |
| CC 21 / 22 / 26 | `LFOS` / `MODT` / `LFODL` | LFO speed / type / delay lanes |
| CC 29 / 30 / 31 | `XCMD` (pseudo-echo vol/len) | Advanced view only (played) |
| Pitch bend | `BEND c_v±` | Pitch-bend lane |
| Tempo meta | `TEMPO` | Tempo track |
| Marker `[` `]` | `GOTO` loop | Loop region overlay in the timeline |

Dedicated automation lanes are offered only for parameters the embedded poryaaaa
engine actually renders — porydaw targets the engine as it exists, not the full m4a
command set. Today that is `MOD`, `VOL`, `PAN`, `BENDR`, `LFOS`, `MODT`, `TUNE`,
`LFODL` and `BEND`. CCs the engine honours only as opt-in extensions (`PORTAMENTO`,
`PWMC`, `PWMS`, which porydaw never enables) or treats as no-ops get no audible
lane; they are still preserved byte-for-byte on round-trip and visible in the
advanced/"other events" view. If poryaaaa gains support for one later, porydaw
simply enables its lane (as it did for `MODT` / `TUNE` / `LFODL` with the engine's
accuracy overhaul).

Pseudo-echo `XCMD`s are the exception in the other direction: played, but
lane-less. CC 30 selects the command and CC 29/31 fires it, and mid2agb pairs
the two while it compiles — the selector is compile-time state that never
rewinds at a loop, and it leaks from one printed track into the next. So
`MidiTimeline::build` does the same pairing up front and playback dispatches
the resolved `xIECV` / `xIECL`, never the raw CCs. The strip names what each
firing CC compiled to.

The pairing assumes a select and its fire sit on the same tick, which is how
every known song writes them. Apart, mid2agb has two quirks porydaw does not
model: a measure folded into a `PATT` call is not printed again (a select
inside it never updates the selector; a fire inside it replays what the first
occurrence compiled to), and no wait is printed after a select, so one that
is the last event on its clock makes the rest of its track play early
in-game.

### 4.3 WYHIWYG: simulating mid2agb on playback

To guarantee *what you hear is what the ROM plays*, playback and display pass note
data through mid2agb's transforms before it reaches the engine:

- Velocities snapped through `g_noteVelocityLUT`; durations through
  `g_noteDurationLUT` (both in `tools/mid2agb/tables.cpp` — small, portable, and
  reimplemented in the document layer).
- Timing quantized to the song's clock base (24 or 48 clocks/beat per its `-X` flag).
- Master volume (`-V`) and reverb (`-R`) from `midi.cfg` applied exactly as the
  compiled `.s` header would (`VOL * mvl / mxv`, `reverb_set + N`); a song with
  no `-R` flag plays at the vanilla `STD_REVERB` default (50).
- The UI shows both the drawn and the effective (quantized) value — e.g.
  "velocity 93 → GBA plays 90" — so quantization is visible, not mysterious.
- Music-player track budgets honored: the song's player only allocates
  `NUM_TRACKS_*` tracks (`sound/music_player_table.inc`, e.g. BGM = 10 in
  vanilla, engine ceiling 16), and `MPlayStart` silently never starts tracks
  beyond them — so playback mutes those tracks, their headers read "silent
  in-game", and import warns. Parsed from the project's own table, so raising
  `NUM_TRACKS_BGM` in the project raises porydaw's budget with it; editing is
  never gated on the budget.

### 4.4 Sidecar view state

Per-song UI state (zoom, lane visibility, track colors, last edit position) lives in
`<projectroot>/.porydaw/<song>.json`. Sidecars are cosmetic only — deleting them
loses nothing musical — and `.porydaw/` is recommended for the project's
`.gitignore`.

## 5. Decomp project adapter

### 5.1 Project profile

On open, porydaw scans the project root and builds a profile:

- **Layout:** pokeemerald-style (`sound/voicegroups/*.inc`) vs. pokefirered-style
  (monolithic `sound/voice_groups.inc`) — already auto-detected by poryaaaa's
  `voicegroup_loader`.
- **Engine feature set:** stock m4a vs. `m4a_extensions` (detected by probing for
  `PORTAMENTO`/`PWMC` opcodes in `sound/MPlayDef.s` and/or extension fields in
  `m4a_internal.h`). Unsupported automation lanes are shown grayed out with an
  explanatory tooltip, never hidden silently.
- **Song list:** parsed from `sound/song_table.inc` + `include/constants/songs.h`
  (names, IDs, player assignment) cross-referenced with `midi.cfg` and the presence
  of `.mid` sources. Songs that exist only as `.s` (no `.mid`) are listed but marked
  import-only (see agb2mid, §8 M4).
- **Voicegroups, keysplits, samples:** loaded via poryaaaa's `voicegroup_loader`
  (reused unmodified).

### 5.2 Reads

- SMF parser/writer (new, in the adapter; the document layer owns the model).
- `midi.cfg` parser (line format: `<file.mid>: <mid2agb flags>`).
- `song_table.inc` / `songs.h` parsers (read-only, for the song browser).

### 5.3 Writes — songs and voicegroups only

porydaw writes exactly three things into the project:

1. `sound/songs/midi/<song>.mid`
2. The song's line in `sound/songs/midi/midi.cfg`
3. Voicegroup `.inc` files: the voicegroup editor rewrites only the edited
   `voice_*` macro lines, preserving every other byte (comments, keysplit
   lines, labels, line endings). *(The first-save permission prompt was
   removed 2026-07-07 — with saving unified it no longer served a purpose.)*
   Saving is unified with the song: to the user the song and
   its voicegroup are one document, so Save Song writes 1–3 together (there
   is no separate voicegroup save). Creating a voicegroup adds
   `sound/voicegroups/<name>.inc` and appends its `.include` line to
   `sound/voice_groups.inc`. Pre-save auditioning never touches project
   files — edits are rendered to `.porydaw/vgpreview/` and loaded through
   the loader's search-path override.

It never touches `song_table.inc`, `include/constants/songs.h`, `ld_script.ld`,
`ld_script_modern.ld`, or samples.

## 6. UI specification

### 6.1 Main window

- **Left dock — Project panel:** song browser (grouped BGM / SE / fanfares, searchable),
  voicegroup browser for the current song's voicegroup (each entry with type icon,
  name, ADSR summary; click to audition). A sample or wave voice's symbol
  field is a picker button (not a combo — the project sample list is huge and
  prefix-heavy): its popup has a search filter, keysplit/sample/phoneme
  sections (the wave list for programmable-wave voices), loop badges with a
  rate/length detail line, and audition-on-highlight — samples and waves play
  through the voice's own envelope, keysplit rows play whichever sub-voice
  middle C resolves to with that sub-voice's envelope; typed symbols the
  project scan didn't list still commit via an explicit fallback row.
- **Bottom dock — Script Console** (View → Script Console, `Ctrl+Shift+J`,
  hidden by default): every plugin's log/warning/error lines (errors with
  file:line and stack) and a REPL line evaluated against a console engine
  that has the full `porydaw` API. **Settings → Plugins** lists every folder
  in the plugins directory that carries a `plugin.json`, with an enable
  checkbox (applies at once, persisted), the load state or failure reason,
  Reload / Reload All, and Open Plugins Folder. Plugin-registered commands
  appear in Settings → Keyboard Shortcuts under the plugin's name and are
  rebindable like shipped commands (docs/scripting/PLAN.md, API.md).
  Plugin edits go through `porydaw.edit.transaction`, which wraps any
  number of document calls in one `QUndoStack` macro named after the
  transaction (`SongDocument::beginEditGroup/endEditGroup`); a script
  error, a foreign edit while it is open, or a watchdog interrupt rolls
  the whole transaction back and leaves neither an undo nor a redo entry.
  Markers, keys and chords (docs/markers/PLAN.md M14): `song.markers()` →
  `[{tick, text, chord}]` (chord null for a plain label, else the label resolved
  in the key in force there: `{name, noChord, root, rootName, bass, bassName,
  quality, pitchClasses, tones, keys (the audition voicing), numeral}`),
  `song.keys()` / `song.keyAt(tick)` (`{tonic, tonicName, minor, sharps, name,
  scale}`), `song.markerTickLimit`; `edit.setMarker/moveMarker/deleteMarker/
  setKey/deleteKey` (the marker text rules and `markerTickLimit` throw for a new
  marker or key; one already past it renames / changes in place; a new key
  equal to the key in force is no change); the pure
  `porydaw.music.parseChord/detectChord/parseKey`. The bundled
  `plugins/examples/chord-stamp` writes each chord marker's voicing into the
  selected track across its region.
- **Center — Arrangement + Piano roll:** track headers (≤ 16 tracks; name, instrument,
  mute/solo, volume/pan mini-controls) beside a shared-timeline piano roll. Selected
  track is editable; other tracks ghosted. `M`/`S` (rebindable) toggle mute/solo over
  the selected track(s) — the whole Ctrl/Shift header scope, mixed state resolving
  toward on. Loop region rendered from `[`/`]` markers.
  The horizontal camera overshoots the song on both sides: a lead pad of dead
  space before tick 0 (10% of the viewport, 48–256 DIPs, drawn as a flat
  dimmed shade with no grid) is the scroll floor, so zooming near the song
  start comes to rest with tick 0 still on screen and the start never pins to
  the viewport edge — fresh songs and transport "go to start" home there; and
  a full viewport of scratch space past the song's end is scrollable at any
  zoom (grid continues), so notes can be pasted or drawn beyond the current
  bounds — edits out there grow the song, renewing the scratch space.
  View → Color Notes by Velocity (app-wide, persisted) swaps the selected track's
  note fills from track-identity color to a velocity hue ramp — purple `#5f44e9`
  (velocity 1) through the spectrum to red `#e90904` (127); ghost notes unchanged.
  View → Show Note Names (app-wide, persisted) labels the selected track's notes
  with their pitch name in a fixed face — the bundled family two layout pixels
  below Caption (SemiBold for 1x legibility; Regular on macOS, where CoreText
  keeps it crisp), even with Use System Font on. Each note decides
  independently: the label draws inside the note face only when the complete
  name plus a small trailing reserve fits the note's width, and it hides —
  never shrinks — when the padded row height misses the face; ghost notes are
  never labeled. Ink is the stronger of the two piano-key colors against the
  note's own fill — softer than pure black/white, and picked per fill so both
  identity and velocity-hue fills stay readable — and all note text sits on a
  plate of that fill so the velocity bar passes behind the glyphs, never
  through them. The
  pencil's pending note is exempt from the fit rules: it always shows a live
  pitch readout while drawing, overrunning the note or the row if it must.
  While the roll.velocity_drag chord is held or a velocity drag is live,
  notes show their velocity value instead of the pitch name, and velocity
  bars appear at any zoom.
- **Bottom — Automation lanes** (View → Automation Lanes, or `view.automation_lanes`,
  default **A**, dispatched from the roll/lanes focus like V and M/S/B): per-track,
  addable from the m4a parameter list (§4.2),
  drawn as line/step editors. Visibility is an app-wide preference (QSettings, like
  the velocity lane's and Follow Playhead), shown by default; closing the pane is
  view-only, leaving the rows, their heights, and their points untouched, and it is a
  separate thing from a single lane's "Hide lane" (§6.1), which is per-song. A pane
  reopened after the splitter has sized it comes back where it was; one that was never
  sized — the preference persisted off — borrows its classic height from the roll. With the pencil mode below owning freehand drawing, the
  **arrow tool never creates data on a plain click**: a left click on empty lane space
  parks the edit cursor at the snapped tick and writes nothing, and a left click on a
  point's dot **deletes** that point as one undo entry (of a node selection, only the
  clicked node; of same-tick duplicates, the one the press grabbed). Shift+click on a
  dot spares it — that chord starts the axis-locked drag below, and a modifier slip
  must not destroy a node — and off-dot it is still a line ramp, which commits its
  degenerate single point as it always has. A freehand sweep therefore starts only once
  the drag clears a font-scaled activation distance (`layout::fontPx(5/12)`, the axis
  lock's), and the slop is subtracted from the stroke so crossing the threshold is not
  itself movement: sub-threshold hand jitter leaves the document byte-identical. The
  click spends the pair, so a double-click **on a node** is a no-op; the double-click
  type-in stays on empty lane space, and a node's exact value is typed through the
  point menu's Set value… below. None of this touches the pencil: it draws from the
  first pixel, and a pencil click still leaves a single point.
  Ctrl while dragging magnetizes lanes with a meaningful
  center (pan/tune 64, bend 0) to that neutral inside a font-scaled pixel window
  (`layout::fontPx(2/3)` mapped through the row height into value units), so
  dead-center never needs pixel-perfect aim at any lane height or font scale.
  Dragging an existing point with **Shift** held locks the drag to one axis, picked
  by the dominant direction once the travel passes a font-scaled activation distance
  (`layout::fontPx(5/12)`): mostly-horizontal keeps the value exact while the tick
  follows the cursor (SizeHor cursor), mostly-vertical keeps the tick (SizeVer).
  The lock is sticky once resolved — wobbling past 45° later doesn't flip it;
  releasing Shift mid-drag frees the drag, re-pressing re-resolves from the total
  travel, and the release restores the tool cursor. Shift+press **on** a point's dot
  starts this locked drag; the Shift line ramp starts anywhere off-dot (a constrained
  nudge of a dot is common, a ramp anchored exactly on one is not).
  A pencil mode (`automation.pencil_mode`, default **B**,
  dispatched from the roll/lanes focus like M/S) turns every left drag into a freehand
  draw — point grabs and the Shift ramp are suspended while it is on — and holding
  Shift locks the stroke to a horizontal line at the value where the lock engaged;
  the cursor becomes a pencil. The key is Ableton-style momentary besides the tap
  toggle: a quick tap sticks, while holding it past 500 ms — or drawing a lane
  stroke during the hold — reverts the mode on release, making it a hold-to-draw
  (or, from pencil mode, hold-to-arrow) chord. Sweeps and Shift ramps step on the
  drawn grid per time-signature segment — the grid restarts (and can change spacing)
  at a signature change, and generated points follow it — with the ramp's endpoint
  exact at the release tick. Tempo lane always available at the top level. 0-based CC
  lanes have a zoomable value axis (gutter menu → Value range: auto-fit or a fixed
  0–16/32/64/127 display max, persisted in the sidecar §4.4); MOD auto-fits by default
  since its musical range is roughly 0–20. Display only — event values are untouched,
  and data beyond the chosen range grows the axis rather than clipping.
  CC lanes can also be hidden (gutter menu → Hide lane; Tempo/Voice rows cannot):
  the row leaves the lanes area with its events untouched — a view-only op, no undo
  entry — and comes back through the add-lane menu's "Hidden lanes" section
  ("Show: … (hidden)"). A hidden CC is never re-offered as a plain add candidate.
  The hidden set persists in the sidecar (§4.4) keyed like the row heights, so like
  them it goes harmlessly stale when tracks move. The add-lane strip opens on
  right-click as well as left, and the gutter menu works on an added-but-empty lane.
  A lane-scoped time selection (the right-drag band) derives a **node selection**:
  a point is selected iff its lane is one of the selection's lanes and
  `startTick <= tick < endTick` (half-open) — nothing is stored, so the set can
  never go stale, and nodes highlight live while the band is still sweeping.
  Selected nodes draw a ring in the palette highlight; with two or more selected,
  nodes in unselected lanes dim toward the palette mid color. Dragging a selected
  node moves **every** selected node (cross-lane) by one shared tick/value delta
  from the grabbed node — the shift clamped so the earliest node can't go below
  tick 0, each value clamped to its own row's display range (tempo floored at 1) —
  as a single undo entry, with a live preview of each affected row's pending curve;
  the selection band shifts with the move and republishes. Pressing a node outside
  the selection stays a plain single-point move. Delete/Backspace precedence: with
  a **Lanes**-scope selection the range delete *is* the node delete — it removes
  exactly the covered lane points (voice markers of a covered Voice row included)
  as one undo entry, leaving out-of-range points untouched; with a Tracks-scope
  selection the same shortcut keeps deleting the range contents across notes and
  lanes via the shared `roll.delete` dispatch.
  A right release in place on a lane point opens its context menu — **Set value…**
  and **Delete** — instead of deleting outright (fast removal stays on the Delete
  key via the node selection). Set value… is the same per-row type-in the
  double-click opens (BPM for tempo, signed bend, c_v for pan/tune), seeded with
  the aimed point's value; committing retypes that point and, like every value
  edit on a tick (drags, the double-click write), heals shadowed same-tick
  duplicates — the tick ends up holding one point at the typed value. Delete
  removes exactly the aimed point: of same-tick duplicates, only the one under
  the cursor's y. The menu is aimed by a circular nearest-wins hit test against
  the document (9 px, the old x-only right-click radius; the ±7 px dot box stays
  the left-drag grab rule), so the cursor's y picks among same-tick duplicates,
  and the aimed node paints the highlight ring while the popup is open (at zooms
  where the node dots draw, sharing the selection rings' gate). Right-clicking
  another point while it is open re-aims the menu in one gesture — the roll's
  note-menu retarget, shared through `ui::ContextMenu` — and a right-click on
  nothing falls through and dismisses it. The lanes' right-click precedence
  holds while the popup is open: a retarget onto a selection-covered point
  declines (the range menu owns that click, so the popup just dismisses).
  Inside a covering time selection a fresh right-click keeps opening the range
  menu, a voice-row right release still deletes the marker directly, and empty
  lane space still clears the selection.
- **Between them — Velocity lane** (View → Velocity Lane, or `view.velocity_lane`,
  default **V**, dispatched from the roll/lanes focus like M/S/B): a hidden-by-default
  pane in the same splitter, above the automation lanes, showing the selected track's
  notes on the shared timeline. Each note is a node — a filled circle at (start tick,
  velocity) with a stem across its duration, in the track identity color, the stems a
  third of the way to black. The value ruler covers the whole editable domain 1–127
  and there is no vertical zoom: the pane's height only sets how densely the ruler is
  graduated (five density bands), and dragging the splitter resizes it. The lane
  mirrors the roll's note selection — selected nodes gain a ring and their extreme
  velocities are marked on the ruler; with more than one selected, the rest dim toward
  the palette mid color — and shares the timeline camera: middle-drag pans, the plain
  wheel zooms time at the cursor, Shift (or a horizontal wheel) scrolls, and the wheel
  over the ruler column is left alone. Visibility is an app-wide preference (QSettings,
  like Follow Playhead); the pane's height is per-song sidecar state (§4.4).
- **Lane toggles:** two checkable icon buttons — a two-node step glyph for the
  automation lanes and a handle-on-a-rail glyph for the velocity lane, traced from
  specker's SVG icons. They lead the "other events" strip's gutter, which pushes that
  row's label to the gutter's right edge; the strip is the view's last row, below the
  splitter. The toggles are never hidden, so with both panes closed they are still the
  way back without the View menu. The buttons, the View menu items, and the A/V keys
  are three faces of the same two preferences and stay in sync in every direction.
  The glyphs are painted (no SVG module is linked) and tinted from the button role
  ramp, so they follow the theme and the checked/hover fills.
  Editing is deferred throughout: the pointer only moves a preview, and the
  document mutates once — one undo entry — when the button comes up, refusing the
  write outright if the notes changed underneath ("Velocity edit cancelled because
  notes changed."). A left press grabs the note under it (its node's circle, or
  anywhere along its stem; a node outranks a stem, and a selected note outranks an
  unselected one) — an unselected note's press takes the selection over, Ctrl adds
  to it — and dragging moves the velocity of *every* selected note by the drag's own
  vertical distance, each from its own starting value, so the selection keeps its
  shape and notes that clamp at 1 or 127 come back when the pointer does. Under the
  activation slop the press is a click instead: plain collapses the selection onto
  that note, Ctrl toggles its membership. A drag from empty plot **paints**: it
  brushes the selected notes whose ticks the stroke crosses — and only those,
  never an unselected neighbor under it — taking each note's new velocity from the
  stroke's own height there, starting at the press, so a click straight below a
  selected node sets that one note. A stroke that reaches nothing is a click, and a
  click on empty plot clears the selection (on the release, never on the press).
  **Shift** anywhere in the plot is a **ramp** instead: the straight line from the
  press to the pointer, drawn in the lanes' preview ink, read as the velocity for
  every selected note whose tick it spans. A click on one of the **ruler's printed
  values** sets the whole selection to it in one edit (only the labels are targets,
  and the track-header column beside them is not the lane's). Escape, focus loss, or
  losing the mouse grab abandons the gesture and restores the selection the press
  found. While a gesture runs the status bar reads out the aimed note (key, stored
  velocity, the velocity the engine will really play, length) and playback
  follow-scroll pauses. Hovering a node makes *that* note what the ruler describes
  — its value is marked, and its own voice decides the context below — ahead of the
  selection. **PSG detents** (`core/velocitymodel.h`): when the lane's context is one
  CGB channel — the hovered note's voice, else the selected notes' if they agree on
  one channel *and one volume*, else the voice in effect at the playhead/edit cursor
  — the ruler becomes one labeled row per real loudness level ("Vol 1…N", the active
  levels accented), nodes sit at their level's row rather than their stored velocity,
  the levels paint as lines along those same rows for as long as that voice and
  volume last (`song_view_psg_velocity_levels`) — a line is the rail its nodes sit
  on, not a fence between two of them — and every edit lands on a level: drags move
  whole levels (returning to the level it started in restores the exact velocity it
  found there), ruler clicks and strokes take the level's representative, and each
  note answers to its own voice, so a selection across a voice change still lands
  correctly on both sides. The levels are the engine's, derived per note from
  velocity *and* the compiled VOL byte together (`ChnVolSetAsm` then `CgbModVol`):
  mid2agb folds the song's master volume into every VOL (`vol*mvl/mxv`), so a
  quieter song genuinely has fewer detents rather than the same ones played softer —
  a square channel has 16 levels at full volume, 8 at volume 64, and none below
  about 16, where it is silent whatever the velocity says and the lane keeps the
  plain ruler. The header's **Detents** checkbox (shown only where there are
  detents, and rearmed whenever the context leaves PSG) puts the plain ruler and
  exact values back for the track, and holding `velocity.detent_unlock` (**Ctrl** by
  default, read at the press) does the same for one gesture. The **right button** is
  the lane's marquee: a right drag bands the nodes it covers (previewed as selected
  while it is swept) and replaces the selection with them, Ctrl unions instead;
  released in place it is a click — on a node it selects it, Ctrl toggles its
  membership, and on empty plot it clears the selection. It never touches a velocity,
  and the lane has no context menu.
- **Transport bar:** play/pause/stop, loop toggle, a follow-playhead toggle (also in
  the View menu; off, playback stops scrolling the roll and event list — the camera
  stays where the user put it; app-wide, persisted), position, tempo display, master
  volume, and a **polyphony meter** fed by the engine's overflow-debug counters
  showing DirectSound channel usage against the project's `maxChans` (dropped/stolen
  notes flash a warning — the #1 mystery for newcomers), and beside its counts a
  **`CPU n%` readout** (docs/cpu-meter/PLAN.md): the song engine's estimated GBA CPU
  time of `m4aSoundMain` per frame, in percent of the VBlank window (83776 cycles =
  100 %), "--" unless the song plays; amber above the CPU budget (Settings → Audio,
  in cycles per frame, default 60000 ≈ 72 %), red past the VBlank window whatever
  the budget (the whole frame, 280896 cycles = 335 %, is shown for scale only); its
  tooltip has the cycles, the sequencer / CGB / mixer split, the peak and where in
  the song it was, the budget, VBlank and whole-frame lines and the engine
  configuration.
- **Polyphony dock** (View → Polyphony Debugger, hidden by default): the full
  overflow debugger, mirroring the poryaaaa plugin's Polyphony tab. A live
  channel-usage grid (real PCM/CGB channels plus the shadow pool of lost sounds), a
  "Solo overflow (invert audio)" toggle that mutes normal playback and plays only
  the sounds lost to the polyphony limit (session-sticky: survives play/stop and
  song switches, never persisted; note auditions are exempt and stay audible, so
  the lost note under investigation can be struck against the inverted output), a per-track overflow table (Dropped / Cut Off /
  Tail Cut, document track names, red flash on increase, Reset), and a recent-events
  log where each event carries its bar:beat song position — double-click jumps the
  edit cursor/playhead there and selects the losing track and the lost note in the
  roll; live preview notes read "live" instead.
- **CPU dock** (View → CPU, hidden by default; the Polyphony dock's sibling, placement
  and visibility saved with the window layout): the CPU readout in full, one column
  (redesigned 2026-10-29). A status pill (Within budget / Over budget / Past VBlank /
  Stopped); the current frame's percent in large fixed-pitch type coloured by its
  band, with its cycles; a meter on one linear scale from 0 to 140 % of the
  VBlank window (a faint amber band from the budget to the VBlank line, hatched red
  past it; the mixer, sequencer and CGB terms of the current frame stacked from the
  left, clamped at the scale's end with a chevron past it; the budget an amber line,
  the VBlank end a red one drawn over it; the peak a dashed line with its percent
  above; captions 0, Budget and its cycles ending at its line, VBlank end and 83,776
  starting at its line, 140 % — never overlapping: a budget with no room beside its
  line drops below the others); the last 10 seconds of playback frame by frame (a
  filled line on the same scale, newest at the right, coloured by band, with the
  VBlank and budget lines; "max n %, never over budget" or "over budget p % of the
  time"; stopped, the last run stays dimmed until the next play from stop); a table
  of the three terms (swatch, a proportional bar, cycles, share of the frame; the
  sequencer marked "est." when it is the MIDI-path estimate); a card with the peak
  since playback last started from stop ("Peak since Play", stopped "Peak in last
  run"), its cycles and the song position it played at ("at m:ss.s", left out when
  its frame did not play), and Reset peak (which also starts the history over); no
  peak card or marker before the song has played, nor after a Reset or a change that
  makes the engine clear the peak — mix rate, mixer, voicegroup or a voice edit that
  reloads it — while not playing, until the song plays (`porydaw.audio.cpu()` follows
  the same rule); a legend of the budget, VBlank and whole-frame lines with their
  cycles and percent (the whole frame for scale only), and the engine configuration
  it was costed for. Narrower than 400 px the legend's descriptions go under their
  marks and Reset beside the card's title. Colours are theme roles (`cpu_meter_*`).
  Fed from the status bar's reading at the same cadence plus the engine's history
  copy; nothing CPU-related is in the Polyphony dock. Plugins read the same numbers
  through `porydaw.audio.cpu()`.
- **CPU profile strip** (View → CPU Profile, hidden by default, app-wide and
  persisted; D3 of docs/cpu-meter/PLAN.md): a thin band directly under the time
  ruler — its own widget, so none of the ruler's hit zones move — part of the header:
  the playhead and its triangle start below it. A background render of the active song
  (a looping song once through to its loop end — past it the strip would only repeat;
  any other to its last event plus playback's 3 s release tail before auto-stop) on a
  private engine with playback's settings and the
  cost hooks on collects every SoundMain's cost, placed on the timeline from the end of
  the engine's boot (where playback's sample 0 plays) (`CpuProfiler`, one job at a time, its
  own copy of the timeline; the voicegroup is borrowed, so the job is cancelled and
  joined before that session's voicegroup is freed). Recomputed on song load and tab
  switch (when stale), 500 ms after the last edit or voice edit (an edit cancels the
  job in flight), and on an engine-settings change; a budget change only recolours.
  Each device-pixel column shows the costliest frame in its span: a ramp from
  `cpu_profile_low_fill` toward `cpu_profile_warn_fill` up to the budget, amber above
  it, `cpu_profile_over_fill` past the VBlank window; chrome past the profiled span; the
  shown profile dims while a new one is on its way ("CPU · profiling…" in the gutter).
  Hover gives the frame's percent, cycles, bar and the three terms (the gutter: the
  peak); right-click hides it. Hidden, nothing is rendered. Songs over 10 minutes are
  skipped. Plugins read it through `porydaw.audio.cpuProfile()`.
- **Marker strip** (View → Markers, shown by default, app-wide and persisted;
  docs/markers/PLAN.md M1–M7): a row directly under the time ruler (above the CPU
  profile strip), part of the header like it — the playhead and its triangle start
  below it. A marker is a standard MIDI Marker meta (0x06) — no sidecar data, so
  markers from other DAWs show up as is — read from any chunk and written to the
  first; text metas mid2agb (or porydaw's playback, after its 32-byte truncation)
  reads as a loop/label command (`[`, `]`, `][`, `:`) are loop markers and never
  show here, and other text metas (0x01 text, lyrics, cue points) stay event-list
  only. A marker is a point with text: its region runs to the next marker (the
  last to the song end, the chunks' end-of-track); at most one per tick (several
  0x06 at one tick in a foreign file: the last in chunk/event order shows and is
  renamed; move and delete take them all). Each region paints as a band
  (`song_view_marker_band`, left edge `song_view_marker_edge`) with its label elided
  to fit and held at the timeline's left edge while the band starts off-screen; a
  band with no room for a letter and an ellipsis shows only its edge. Labels are
  trimmed, 1–64 characters, Latin-1 printable; the loop vocabulary is refused with
  a status message (a foreign marker that breaks the rules still shows). Editing:
  double-click a label or an edge to rename it inline, anywhere else to add a marker
  at the snapped grid line (inline editor: Return commits, Escape cancels, an empty
  name writes nothing, an untouched name — even a foreign one the editor shows cut
  to 64 characters — writes nothing); drag an edge to move (snapped, Alt on the
  clock grid; never onto another marker). A marker never goes past the song end
  (`SongDocument::markerTickLimit`): inserting past a chunk's end grows it, and
  mid2agb (`ReadMidiTracks`, `MergeEvents`) writes one output track per chunk and
  channel with a note-on of nonzero velocity and length, ending it at the later of
  its chunk's end and the seq chunk's (chunk 0's). So chunk 0, where new markers go,
  may grow up to the earliest such end over the chunks with notes (chunk 0's own end
  when no chunk has notes or chunk 0 has); zero-length notes count too (stricter,
  never longer). Chunk 0 often ends well before the music (in mus_cable_car at tick
  0). A move may also go up to the marker's own chunk end when that is later. Delete
  Track measures the limit on the song left after the delete. `--markercheck` builds
  six vanilla songs (and one with a chunk stretched a bar) through mid2agb with a
  marker and a key at the limit and requires a byte-identical .s. A drag clamps to the end, a
  double-click past it adds nothing and says so in the status bar, and the menu's
  Add marker here is disabled there. Right-click for Add marker here / Rename /
  Delete / Select region (the time selection over the region) / Hide Markers; a
  click focuses a marker (the strip never takes click focus otherwise: a click off
  the bands, Escape, or a cancelled new marker hand the keyboard back to the roll,
  and any other key on a focused marker goes to the roll too): F2 renames, the
  Delete binding deletes. `markers.add_at_cursor`
  (default `Shift+M`, dispatched from the focused roll/lanes/strip like M/S) opens
  the editor at the edit cursor, showing the strip if hidden. Navigation (M6): a
  click on a band (press and release within the drag distance; an edge click too,
  a drag never) puts the edit cursor at the region start, seeking playback when it
  runs, without scrolling (`SongView::markerRegionClicked`, the one place a band
  click acts). A double-click's first click is such a click, so a rename or an add
  leaves the cursor at the start of the clicked region. Ctrl+double-click on a band
  selects its region (also on a locked song; never renames or adds).
  `markers.previous` / `markers.next` (Markers category, no default keys:
  Ctrl+Left/Right are the roll's Nudge in the same context) move the edit cursor
  to the nearest marker before / after `SongView::markerPositionTick()` (the
  edit cursor while stopped or paused; the playhead while playing, counted as on a
  tick once it reaches the sample that tick maps to, since the truncated playhead
  tick can sit a hair under a marker a seek just landed on; previous from inside a region lands on its
  start first; while playing, within a beat past a marker counts as on it, except
  the first marker, which restarts; no wrap; nothing that way says so in the
  status bar), scrolling it into view while stopped (playing, the view follows the
  playhead as for other seeks). Where am I (M7): `SongView::currentMarker()` is
  the marker whose region holds `markerPositionTick()` (none before the first marker or
  past the song end; a marker at the song end holds its own tick), and its band
  carries a 2-px stripe along its foot (`song_view_marker_current`, the accent).
  `currentMarkerChanged` fires when it moves to another marker or the marker list
  (ticks, texts) changes, never for other document edits; the playhead's per-frame
  update repaints the strip only then (or every frame during a live edge drag while
  playing, whose stripe follows the dragged layout). Every edit is one undo
  step (`SongDocument::setMarker` / `moveMarker` / `deleteMarker`). Markers ripple
  with the whole-song insert-space and remove-range edits like tempo and time
  signatures (a removed span takes its markers, the one whose region runs past it
  moves to the seam unless the span reaches the song end; a gap at tick 0 leaves a
  tick-0 marker in place; loop commands are not part of this stream); track- and
  lane-scoped ripples never move them, and Move/Delete Track keep them in the first
  chunk. Locked (bundle) songs show markers read-only. `--markercheck` covers it.
- **Song key** (docs/markers/PLAN.md M15–M16): a standard MIDI Key Signature meta
  (0x59: `sf` −7..7 sharps/flats, `mi` 0 major / 1 minor), read from any chunk and
  written to the first (mid2agb skips it: the build never changes). Several may
  exist (modulations): the key in force at a tick is the latest at or before it
  (`SongDocument::keyAt`; none before the first key, none at all without one).
  One per tick (the last in chunk/event order wins, as for markers). A key may
  carry a mode (`KeyMode`): major keys Ionian (the default), Lydian, Mixolydian;
  minor keys Aeolian (the default), Dorian, Phrygian, Locrian. A non-default mode
  rides in a third payload byte, `FF 59 03 sf mi mode` (Lydian 1, Mixolydian 2,
  Dorian 3, Phrygian 4, Locrian 5; fixed forever); `sf`/`mi` keep their standard
  meaning, the parallel major / natural-minor signature (F Lydian is sf −1, mi 0,
  mode 1, so other tools read "F major"), and a default-mode key keeps the standard
  2-byte payload (existing files round-trip byte for byte). A 0x59 whose payload
  is malformed (not 2 or 3 bytes, `sf` out of range, `mi` > 1, a third byte that is
  0, unknown, or a mode of the other quality) is no key and no key edit touches it.
  `SongKey` (src/core/songkey.h, no UI dependency) names the
  30 signatures as their signature spells them ("A minor", "Bb major", "F# major";
  the enharmonic pairs sf ±5/±6/±7 are distinct keys; a moded key by tonic and mode,
  "F Lydian", "D Dorian") and gives the scale's pitch classes (major, natural
  minor, or the mode's). The mode changes only the scale (the key-column guide,
  the script API's `scale`), the names and key equality: Roman numerals, numeral
  input and chord spelling stay relative to the major / natural-minor scale of the
  key's quality (in F Lydian, G is `II` and B dim `#iv°`). Each key change paints in the marker strip
  as a compact pill at its tick (2 px right of the band edge) with the key's short
  name, `SongKey::shortName()` ("Am", "F#", "Bbm", "F Lyd", "Dm Dor"; tooltip "Key: A minor")
  (`song_view_key_chip`, outline `song_view_key_chip_border`): a band label starting
  under a pill shifts right of it, the next pill or marker edge clips a pill (elided,
  then bare), and off-screen pills skip the text work. A pill takes the hit inside
  its rect: a click there is the band click (the cursor to the region start), never
  an edge drag, and never focuses the marker under it; Ctrl+double-click selects the
  region under it; a double-click or right-click → Change key… opens the key picker,
  Remove key deletes it. The edge's grab reach left of the pill still drags the
  marker at its tick. A key never keeps a marker off its tick: the pill's menu goes
  on with the marker at its tick (Rename / Delete / Select region) or, with none
  there, Add marker here… at the pill's tick. A pill hides its tick and the grid
  lines just after it, so when no marker is at its tick its right edge stands in
  for the key's tick: adding a marker (double-click, Add marker here…) between that
  edge and the first grid line visible right of it goes to the nearer of the two
  (the key's tick on a tie), at or past that line the grid applies as everywhere;
  Alt measures against the clock grid. Set key here… always uses the plain snapped
  line, beside a pill too. The strip's gutter reads the key in force at
  `markerPositionTick()` (`SongView::markerKeyReadout`), left of the "Markers" title
  in `song_view_secondary_text`: "Key: A minor", or "A minor" / "Am" where that does
  not fit, nothing with no key in force; it repaints only the gutter, when
  `updateCurrentKey` sees the key change (playback, cursor, key edits, undo), and a
  click on it, or its right-click → Change key… (editable songs), opens the picker
  on that key signature. Right-click elsewhere on the strip → Set key here… (the snapped
  tick, the picker preset to the key in force; choosing the key already in force
  there writes nothing; a key differing from it only in mode is a change) — or, while the song has no key, Set song key… at tick 0. The picker: tonic (the quality's 15 signatures by pitch
  class, both spellings of an enharmonic pair), Quality (Major / Minor) and Mode
  (the quality's modes, the default first: "Ionian (major)", Lydian, Mixolydian /
  "Aeolian (natural minor)", Dorian, Phrygian, Locrian); switching quality
  keeps the tonic and its flat side where it can and resets the mode to the default. Keys never go past `markerTickLimit`
  (as markers). One undo step each (`SongDocument::setKey` —
  changes the key at the tick in place or adds one — and `deleteKey`). Ripple: as
  markers (whole-song edits only; a gap at tick 0 leaves a tick-0 key; Move/Delete
  Track keep valid keys in the first chunk — Delete Track pulls a marker or key
  past the post-delete `markerTickLimit` back to it, or drops it when one of its
  kind is already there, so the build never gets longer; malformed 0x59 metas go with a deleted
  chunk), and on a whole-song delete the last
  key inside the span moves to the seam — unless a key sits exactly at the span's
  end (it shifts onto the seam itself), the span reaches the song end, or it
  equals the key in force just before the span (it would only restate it).
  `SongView::currentKey()` is the key in force at `markerPositionTick()`;
  `currentKeyChanged` fires only when that key's value changes. Locked songs show
  keys read-only. The event list summarizes a valid 0x59 as "Key signature A
  minor" ("Key signature F Lydian"). `--markercheck` covers it (`--chordcheck`
  checks that modes leave numerals alone).
- **Chord markers** (docs/markers/PLAN.md M9–M11, M17–M19; parser `src/core/chord.h`,
  no UI dependency): a marker whose whole trimmed label parses as a chord symbol
  (§3 grammar: root `A`–`G` + `#`/`b`; `m min mi - maj Maj dim ° aug + ø sus2 sus4 sus`,
  `M` only before `7 9 11 13` (`CM`, like "AM", is a plain label);
  `5 6 7 9 11 13`, `6/9`; `b5 #5 b9 #9 #11 b13 add9 add11`, parentheses ignored;
  `/` + note-name bass; `N.C.`), or — where a key is in force at its tick — as a
  Roman numeral (`b`/`#`, `I`–`VII` / `i`–`vii`, `°`/`o`/`ø` on lower case, `+` on
  upper case, a redundant `m`/`min`/`mi`/`-` ignored between a lower-case numeral
  and a number (`iim7` = `ii7`, `Im7` refused), the same tail, a note-name slash
  bass; a numeral after the slash is refused). With a key, any short label that is
  a numeral (`I`, `V`, `vi`, `io`) is a chord. Nothing is stored: the label is the data. A bare `A`–`G` is a chord
  (known cost). Numerals: major keys on the major scale; minor keys on the natural
  minor (`III`, `VI`, `VII`; `bIII`/`bVI`/`bVII` are the same chords; any other
  accidental moves the natural-minor degree: A minor `bII` = Bb, `#vi°` = F#dim,
  `#vii°` = G#dim; plain `vii°` = Gdim). Chord bands paint in `song_view_marker_chord_band` with a painted
  eighth note (`song_view_marker_chord_glyph`) before the label; N.C. is tinted with
  no numeral. In a keyed span a literal shows its derived numeral (`Am · i`: case
  from the third, `°` dim, `ø7` half-diminished, `+` aug, extensions carried,
  out-of-key roots `bII bIII #IV bVI bVII` in major and `bII #III #IV #VI #VII` in
  minor, slash bass as a note name) and a numeral its resolved chord (`IV · F`);
  ` · ` is display only, dropped before the label is elided. Spelling follows the
  key: scale tones as the scale spells them, others as their numeral would (no
  double accidentals; E#/B#/Cb/Fb only where the scale has them; otherwise flats in
  flat keys, sharps in sharp keys; so D major `bVI` = Bb); no key: sharps except
  Bb/Eb/Ab. The tooltip gives
  the chord, its notes, its numeral and the click hint. `SongView::markerChord(tick)`
  / `currentChord()` with `currentChordChanged` (a key edit re-resolving the current
  numeral included). A band click (`markerRegionClicked`) on a chord band also plays
  it (`auditionChordMarker`): root in MIDI 48–59, tones stacked upward in close
  position, each pitch class once, slash bass an octave below the root's octave; a
  DirectSound voice sounds at most the engine's PCM channel count (Settings → Audio
  polyphony, pushed to `SongView::setChordAuditionMaxNotes`, clamped 1–6), a CGB
  arpeggio at most 6. Over budget, tones go in order (ties: the higher first): one
  the slash bass doubles, the perfect 5th, a natural 11th, a natural 9th, the root
  under a slash bass, a natural 13th, altered tensions, the 6th/7th, an altered 5th
  (or a power chord's 5th), the 3rd/sus tone, the root; the bass never
  (`chord::voicing(chord, maxNotes)`); on the selected track at a fixed raw VOL 100
  (`kChordAuditionVolume`, below a fresh track's 127 for mixer headroom; the engine
  applies the song's master volume as for every audition, the track's VOL
  automation never) and centred (`kChordAuditionPan`, an explicit centre: the
  track's PAN automation never; hard-panned, a chord's one-side sum wrapped in the
  mixer's 8-bit lanes), for a
  beat at the tempo there (0.4–1.2 s) through the live engine's timed previews. A
  CGB voice (any chord key resolving to square/wave/noise) gets an upward arpeggio,
  80 ms a note (less when the length is short), the last ringing to the end, timed by
  a SongView-owned timer stopped by the next audition, a song or document swap, a
  take starting, the preference going off, and the view's destruction. The next
  audition releases early only the last one's notes still inside their length
  (each note's end kept on a view clock), never a key that has run out, which may
  be held on the keyboard by then. Nothing plays for N.C., plain labels, an
  unused selected track, while a take (count-in included) is latched, or with
  Settings → Audio → Play chord markers on click off (`chordMarkerAudition`, default
  on, app-wide). It plays during playback and on locked songs. `--chordcheck` covers
  the parser, numerals, spelling and voicing; `--markercheck` the strip and audition.
- **Chord and scale guide** (docs/markers/PLAN.md M12, M19; View → Chord Guide,
  `view.chord_guide`, unbound, app-wide and persisted as `chordGuide`, on by
  default): the roll's keyboard column marks, on every octave, the current chord's
  pitch classes (`currentChord()`, slash bass included) with a dot, the root's dot
  ringed (a pill as wide as the ring where the row has no room for one), and, while
  a key is in force (`currentKey()`), the key's other scale tones (natural minor in
  minor keys) with a smaller dot in a fainter ink. N.C., a plain label or no current
  marker: scale marks only; no key either: nothing. No tonic distinction. Marks sit
  centred 9 px from the column's left edge, clear of the right-aligned octave labels
  and the hover chip, over the key's hover tint; they scale with the row (chord dot
  about half the row, 2–7 px, never under 2 device pixels; scale marks only from
  an 8 px row, no marks under 3 px, both thresholds in logical pixels so every
  display scale agrees) and stay inside it (`songview::chordGuideShape`). Inks:
  `song_view_chord_guide_tone` / `_tone_on_black_key` (3:1 on the fixed keys) and
  `song_view_chord_guide_scale` / `_scale_on_black_key` (2:1 or more off each key,
  well under the chord ink: presets about 2.3:1);
  a key lit as sounding takes the keyboard's black or white, whichever reads on the
  lit fill. The guide is empty while the selected track's voice at the same position
  is a drum kit (`voice_keysplit_all`), a noise voice or a fixed-pitch sample
  (`voice_directsound_no_resample`, which ignores the key; the `_alt` squares and
  wave and reversed samples still follow it, so they keep the guide). `SongView::chordGuide()`
  (`songview::ChordGuide` pitch-class masks, root, bass, tonic) is recomputed with
  the current marker and key, on a track switch, a voicegroup swap and the toggle;
  `chordGuideChanged` fires and only the keyboard column is invalidated when it
  changes, so playhead frames inside one region repaint nothing. The marker strip's
  visibility doesn't affect it. Grid rows are never tinted. `--markercheck` covers
  it; themecheck the inks.
- **Marker from selection** (docs/markers/PLAN.md M13): the note menu's Add marker
  from selection… (enabled on editable songs) and `markers.add_from_selection`
  (Markers category, unbound) open the strip's inline editor at the earliest
  selected note's start tick, exactly (no snap), showing the strip if hidden; a
  marker already there opens for rename. With none there, a start past
  `markerTickLimit` is refused with the strip's song-end message and nothing opens. The editor
  is prefilled with the chord the selected notes spell (`chord::detectChord`,
  spelled in the key in force there) and the text is selected, so Return writes it
  (the unchanged-text rule compares against the text as opened before the prefill)
  and typing replaces it. Only Return writes the prefill as offered: Escape, or a
  focus-out (a click elsewhere, a window switch) with it untouched, writes nothing,
  neither a new marker nor a rename; an edited prefill commits on focus-out like any
  typed text. No chord,
  or a selected track whose voice there is a drum kit, noise or fixed-pitch sample
  (`SongView::trackPitchedAt`, the guide's test): an empty editor. Detection: the
  distinct pitch classes, each tried as the root against every quality the parser
  reads back from its own canonical suffix (so the name always parses back equal;
  qualities with two tones on one pitch class, like `m#9`, are left out); a lowest
  key other than the root is a slash bass. The cheapest reading wins: a triad 0,
  sixths/sevenths/add9 about 10–15 more each, sus +20 (+30 with a major 7th), an
  everyday altered 5th
  (dim, half-dim, dim7, aug) +10 and any other +30, natural 11/13 +15, altered
  tensions +25; a 3rd/5th/6th/7th in the bass +20, a 9th/11th/13th or a note outside
  the chord in the bass (`F/G`, the rest a whole chord) +40, but a plain major or
  minor triad over an outside bass (a pedal: `G B D` over C = G/C, not Cmaj7sus2)
  +35, still dearer than a 7th in the bass (`Dm7/C`, not Dm/C); a left-out perfect 5th
  (only under a dominant or major 7th with a major third, or a minor 7th with a minor
  third: `C E Bb` = C7, `C Eb Bb` = Cm7) +10; 60 or more is no chord (`C C# E`,
  `C# C E Bb`, `F# C E B` read as nothing). Ties: the root nearer the bottom, then fewer tones. So inversions read as
  slash chords (`E G C` = C/E, not Em#5), the bass picks C6 vs Am7 and Csus2 vs
  Gsus4, dim7 and aug take the lowest key as root; one pitch class, more than 7, a
  dyad other than root + 5th (`C5`, root lowest), and clusters are no chord. A
  chord-tone bass is spelled from the root (C#/E#).
- **Song Settings dialog:** the `midi.cfg` flags presented as friendly controls
  (voicegroup dropdown, reverb slider, master volume, priority, exact-gate toggle),
  plus the song's Key (the tick-0 Key Signature, None or one of the 30
  signatures, with a Mode list beside it holding the chosen key's quality's modes —
  refilled back to the default when the quality changes, disabled for None;
  written to the `.mid` with the flags as one undo step; disabled on a
  locked song).
- **MIDI event list** (View → MIDI Event List; swaps in for the piano roll):
  every event of one SMF chunk as an editable table row — tick, type, channel,
  data bytes, meta/sysex payload, decoded summary — with per-category
  filtering, an end-of-track row, and a playhead-following row tint. Cell
  edits go through the document's raw-event API (shared undo stack); inserts
  land at their tick's canonical position (setup events → note ends →
  note-ons, the intra-tick order mid2agb's pairing depends on). Because
  same-tick order is otherwise significant — the file preserves it and
  mid2agb stable-sorts by time+type — rows can be reordered directly: drag a
  row between same-tick siblings (the drop indicator only appears where the
  drop is legal), nudge with Alt+Up/Down (rebindable), or use the context
  menu's "Move up/down within tick". Reorders never cross a tick boundary
  (the Tick cell retimes) and never unpin the canonical class order. The
  list is anchored to its chunk, not to a chunk number: track adds, deletes,
  and moves (interactive or via undo/redo) re-index the chunks and the list
  follows its chunk to the new index; deleting the viewed chunk's own track
  falls back to the selected track's chunk.
- **Typeface preference:** the UI ships with the bundled Atkinson Hyperlegible
  scale (Body 1.25× the platform's base font size, Caption at the base size),
  rendered unhinted and antialiased — hinting distorts the letterforms on
  Windows at 100% scale, and the faces' gasp tables ask for the same
  smoothing from renderers that consult the font.
  Edit → Settings → Appearance → Use the system font (app-wide, persisted)
  swaps the whole scale onto the
  platform font at its native size — Body at the platform size, Caption one
  1.25 step below, Body Mono on the platform's fixed-pitch face — so porydaw
  matches the machine's other Qt applications; toggling re-installs the
  application font and re-asserts inheritance on every polished widget
  directly, never through a stylesheet repolish (a repaint hazard while
  playback is painting on Windows — theme changes still repolish).

### 6.2 Editing behaviors

- Note draw/move/resize/velocity with snapping to the song's clock base; the effective
  quantized velocity/length shown inline (§4.3).
- Modifier velocity drag (`roll.velocity_drag` chord, Ctrl by default): a
  vertical drag from anywhere on a note adjusts its velocity (1 px = 1 step);
  the chord's click without the drag keeps Ctrl's selection toggle. On an
  unselected note the Ctrl-chord drag joins it to the bulk selection and
  nudges the whole selection — except that once a modifier velocity drag has
  committed, the next one during the same uninterrupted chord hold replaces
  the selection with its note instead (one-shot, re-armed by each committed
  drag). Repeating the drag on the same note keeps a deliberate bulk
  selection; releasing any modifier key, or losing focus or the window,
  restores the join behavior.
- Live audition: notes sound (through the correct voice) while being drawn or dragged.
- Undo/redo across all document mutations, including `midi.cfg` property
  changes and voicegroup voice edits — song and voicegroup share one undo
  stack and one dirty/save state (they are one document to the user).
- Undo-stack hygiene: an edit whose clamped result changes nothing (a move
  pinned at tick 0 or a key rail, a velocity already at its target or clamp)
  pushes no command, and a merged keyboard move gesture that returns every
  note to its origin removes its command entirely — Ctrl+Z never replays
  no-ops. Moves and resizes re-insert the note's own events (every unmodeled
  byte survives); Duplicate Track copies only the source engine track's own
  channel from a mixed-channel chunk.
- Document contracts under the editing surfaces: every note-on carries a
  transient `NoteId` (stable across move/resize/velocity/undo — never
  serialized), the document exposes a `revision()` counter bumped once per
  published mutation, batch APIs (`setNotesVelocities` — revision-checked and
  all-or-nothing — and `moveLanePoints`) land as single undo entries, and a
  `tracksRemapped` signal reports every chunk/engine ownership change with
  its old→new map. `--editcheck` and `--noteidcheck` harnesses cover them.
- MIDI file import: open an arbitrary external `.mid`, get a guided analysis pass —
  channels → tracks (warn > 16 or > polyphony budget), unmapped CCs flagged — then
  saved into the project as a new song file. Import silently drops same-tick
  duplicate state-setters (repeated channel-init blocks are a common export
  artifact), keeping the last of each run — the only one mid2agb's output ever
  lets the engine hear; notes, text/marker metas, and coupled-protocol CCs
  (MEMACC, XCMD, the loop Label) always survive. Files already in the project
  are never sanitized on open (the round-trip guarantee): the editing surfaces
  instead resolve a same-tick run last-wins — matching playback — and writing
  onto an occupied tick replaces the run rather than stacking another duplicate.

**Sample Editor (custom DirectSound samples; design: `docs/sample-editor/`):**
Tools → Import Sample (or "New…" / "Edit…" beside the sample picker in the
voicegroup dock) opens a modal editor over any .wav/.aif/.mp3/.flac/.ogg
source or .sf2 zone: non-destructive crop / loop / retune / resample /
normalize on an immutable hi-res decode, with loop auto-suggestion, live
seam-click metrics, pitch-detect prefill, and engine-true audition — the
auditioned bytes, porydaw playback after commit, and the built ROM's `.bin`
are bit-identical (retune rides the `smpl`/`agbp` metadata; porydaw never
resamples for tuning). Committing writes the 8-bit `.wav` into
`sound/direct_sound_samples/` and appends its registration block to
`sound/direct_sound_data.inc` (write-through, not undoable;
wav2agb-pipeline projects only, actionable refusals otherwise) —
browser-initiated imports then point the requesting voice at the new symbol
as an ordinary undoable voice edit. A provenance sidecar
(`.porydaw/samples/<name>.json`: source path + content hash + edit params)
lets "Edit…" reopen the hi-res source exactly where the user left off; a
missing sidecar or changed source falls back to re-importing the committed
8-bit `.wav` (still crop/loop-editable), and edits save over the `.wav` in
place with the registration untouched. `--samplecheck` harness (registrar
refusals, DSP acceptance, audition==build parity, offscreen editor driving,
compressed formats, SoundFont zones, engine loop integration, provenance).

### 6.3 New Song flow (write-through registration)

The "New Song" wizard collects name, voicegroup, player (BGM/SE), and `midi.cfg`
flags; writes the `.mid` and the `midi.cfg` line; then **registers the song
itself**, writing one line into each of the registration files. The
voicegroup picker (both blank and import modes) also offers *"create a new
voicegroup for this song"* on per-file-layout projects: the wizard creates
`sound/voicegroups/<label>.inc` from the dummy template, points the song's
`-G` at it, and the user configures its voices in the Voicegroup dock
afterwards.

```
sound/song_table.inc      →  song mus_foo, MUSIC_PLAYER_BGM, 0
include/constants/songs.h →  #define MUS_FOO 610
ld_script.ld              →  sound/songs/midi/mus_foo.o(.rodata);
charmap.txt               →  MUS_FOO = 62 02
src/debug.c               →  X(MUS_FOO)          \
```

Each line is computed from the parsed project (next free ID, existing
indentation/alignment) and inserted after the file's last matching entry —
except in `charmap.txt`, where the line lands at its position in the sound
section's ID order, so a backfilled song sits between its neighbors; every
other line keeps its exact bytes. `charmap.txt`'s sound section — recognized as
the two-hex-byte entries named by `songs.h` constants — maps each constant to
its ID as little-endian bytes so text control codes like `{PLAY_BGM}` can name
songs. Registration is idempotent — existing entries are left untouched, except
a `songs.h` define or `charmap.txt` entry whose ID drifted from the song's
table index, which is corrected in place. Projects whose `ld_script.ld` has no
per-song object lines skip that file, and likewise a `charmap.txt` with no song
entries (or none at all). On pokeemerald-expansion projects, `src/debug.c`'s
debug-menu sound tester lists every song as an X-macro entry under
`SOUND_LIST_BGM` / `SOUND_LIST_SE`; porydaw inserts the entry in the
prefix-matching list at its ID position (rewiring the macro's `\`
continuations when it lands at a list's end) and removes it on song deletion.
Projects without those lists (vanilla) skip the file.

Some expansion lines bound the constants into contiguous regions closed by
`songs.h` markers — `END_SE`, `START_MUS`, `END_MUS` — and size ID-indexed
arrays from them: pre-#9713 checkouts alias the last constant and size
`src/debug.c`'s sound-tester arrays (`sBGMNames[END_MUS - START_MUS + 1]`),
and the night-music feature re-added value-form markers
(`#define END_MUS 558`) sizing `overworld.c`'s `sNightMusicTable`. Either
way a song appended past the phoneme block sits outside the region — at
best the feature cannot address it, at worst its designated initializer
breaks the build. Whenever an `END_MUS` marker resolves in either form
(modern checkouts have none — PR #9713 deleted all three), registration
turns region-aware: new music inserts at `END_MUS + 1` ahead of the phoneme
block, whose defines and `charmap.txt` values all shift up by one; new
sound effects fill the placeholder (`dummy_song_header`) slots between the
SE region and `START_MUS` — bounded by `END_SE`, or by the highest define
below `START_MUS` on layouts that lost that marker — overflowing into the
music region only when the gap is exhausted (their debug entry lands in
`SOUND_LIST_BGM` only on the pre-#9713 shape, where the two lists feed
separately indexed arrays and routing is functional); each marker follows
its region's last song — alias
markers re-point, value markers renumber — through registration, free-slot
reuse, and deletion alike. A registration stranded past `END_MUS` (left by
a porydaw predating this) is flagged as mis-registered and migrates into
the region on re-register.

If registration fails (e.g. an unwritable file), the chosen constant/player
persist in the sidecar and the song shows a badge in the song browser;
**File → Register Song** (or right-click → **Register Song** in the browser)
retries. The same action registers stray `.mid` files dropped into
`sound/songs/midi/` by hand, and completes *partial* registrations — a song
present in the table but missing an entry elsewhere (e.g. one registered
before porydaw wrote `charmap.txt` entries) is badged "not fully registered",
with per-song gaps audited in one pass over the registration files at project
open.

## 7. Playback integration

- Engine sources built from the poryaaaa submodule as a static lib; device output via
  miniaudio (already vendored in poryaaaa) with a small device-selection settings page.
- The sequencer replicates what `cmd/poryaaaa_render.c` proves out: build an event
  timeline (after mid2agb simulation), drive engine event calls + `m4a_engine_process`
  from the audio callback, honor loop markers with configurable loop behavior.
- GBA-accuracy knobs surfaced in app settings, defaulted to hardware-accurate:
  PCM mix rate (13379 Hz default), HQ mixer (ipatix, off by default), polyphony
  (`maxChans`), reverb, and the CPU budget (GBA cycles per frame the CPU readout
  turns amber above — past the VBlank window it is red whatever the budget — 1000 to
  280896, 60000 ≈ 72 % of the VBlank window by default, its
  percent shown beside it; QSettings `engine/cpuBudgetCycles`, a legacy
  `engine/cpuBudgetPercent` converted once on load and removed — except the old
  default 100, or an unreadable value, which just leaves the 60000 default).
- **CPU cost model** (docs/cpu-meter/PLAN.md): poryaaaa counts the cycles `m4aSoundMain`
  would take on the GBA for every frame the song engine runs, from per-path constants
  measured against mGBA 0.10.5 running the real m4a engine (vanilla and ipatix HQ
  mixers): the sequencer term (MPlayMain — estimated from the MIDI events porydaw
  plays, since there are no song bytes), the CGB term (CgbSound) and the mixer term
  (SoundMainRAM, the dominant one, by channel path, mix rate and mixer). The engine
  publishes the last frame's cost and the peak, and every frame's cost in a short
  ring (`costHistory`, with its CPU-clock stamp and peak epoch); the audio callback
  copies the last frame and the peak out through a seqlock for the UI, and drains the
  ring after each render into its own ten-second history of the frames the song
  played (each with its song position; also where the peak played), which a stop
  keeps and the peak's resets clear. Only the song engine is costed: the live and preview
  engines, the game's own load, modified mixers, WAITCNT changes and samples in RAM
  are outside the model.
- **Offline WAV export** reuses the same timeline against a faster-than-realtime
  render loop (loop count, fadeout — feature parity with `poryaaaa_render`).

### 7.1 Playhead rendering & timeline paint caching

- One transparent `PlayheadOverlay` widget spans every timeline-aligned surface
  (ruler triangle, roll, automation lanes, other-events strip; the marker and CPU
  profile strips, when shown, extend the ruler's header and the triangle sits below
  them) and draws the
  glow + 1 px core at a sample-accurate, fractional x.
- **Native compositor paths:** on macOS the playhead is CALayer sublayers of the
  top-level window's content view (masked to the visible surfaces); on Windows a
  DirectComposition visual tree in a transparent `WS_EX_NOREDIRECTIONBITMAP`
  child window. A playhead tick is then a single float position update + commit —
  no Qt repaints at all. Any platform failure logs a warning and falls back
  permanently (for that overlay) to the widget path; the
  `PORYDAW_FORCE_WIDGET_PLAYHEAD` environment variable forces the fallback for
  debugging. Elsewhere (Linux, and whenever the platform path is unavailable)
  the overlay paints antialiased vectors, which keeps the same subpixel motion.
- **Timeline paint caching:** roll, lanes, the other-events strip, the marker strip
  and the CPU profile strip derive from
  `TimelineSurface`, which rasterizes content into a cached pixmap so the
  playhead sweeping across them costs blits, not note/lane re-rasters. Content
  changes must go through `invalidateContent()` — a plain `update()` repaints
  the stale cache (see the class comment in `src/ui/timelinesurface.h`).
  Partial updates and clips are snapped to a device-aligned logical grid so
  fractional scale factors cannot leave stale boundary pixels;
  `PORYDAW_FORCE_UNCACHED_TIMELINE` disables the cache entirely for
  diagnosing stale-pixel artifacts in the field.
- **Update cadences:** playhead timer 60 Hz while playing; time/polyphony status
  labels 10 Hz while playing, 2 Hz otherwise, writing widgets only on change.

## 8. Roadmap

Each milestone is releasable on all three OSes.

**M0 — Player** *(foundations)*
Repo, CMake + Qt skeleton, poryaaaa submodule, CI builds for Win/macOS/Linux.
Open a project directory → pick any song with a `.mid` → GBA-accurate playback with
transport, per-track mute/solo, and the polyphony meter.
*Accept:* pokeemerald's `mus_abandoned_ship` plays indistinguishably from
`poryaaaa_render` output; project open < 5 s.

**M1 — Viewer**
Read-only piano roll + automation lanes with full m4a-semantic presentation (§4.2),
instrument names from the voicegroup, loop-region display, playhead following.
*Accept:* every event type in every vanilla pokeemerald song renders legibly; no
event is silently invisible (unknown data shows in an "other events" strip).

**M2 — Editor**
Note + automation editing, quantization display, Song Settings (`midi.cfg`), loop
marker editing, undo/redo, save with byte-conservative round-trip.
*Accept:* load → save with no edits is semantically identical through mid2agb
(compiled `.s` diff-clean); edit sessions in Reaper before/after porydaw survive.

**M3 — Onboarding**
New Song wizard + write-through registration (§6.3), external MIDI import with the
guided mapping pass, voicegroup *browser* with audition (still read-only).
*Accept:* a first-time user goes from downloaded `.mid` to hearing their song in-game
without hand-editing any project file.

**M4 — Power polish**
WAV export, keysplit/drumset-aware drum lane (row-per-instrument view for drum
tracks), memacc/loop helpers in an advanced view, `.s`-only song import via
`agb2mid`, app theming, auto-update checks, packaging polish (installer/dmg/AppImage).

**Voicegroup editing (shipped after M3):**
basic voice types (DirectSound variants, square 1/2, programmable wave, noise)
editable in the voicegroup dock with live audition before save — audible
mid-playback via a hot track-instrument refresh; keysplit voices swappable
(the Sample list offers the project's keysplit instruments first, each paired
with its table); byte-conservative dirty-line-only writes (§5.3; the
first-save confirmation prompt was later removed as pointless);
create-voicegroup (copy of an existing one or the dummy
template); `--vgcheck` harness; drumset (keysplit_all) voices selectable and
swappable like keysplits (the Drumkit list offers the project's observed
drumkit sub-voicegroups). Cry voices stay read-only and round-trip verbatim;
keysplit *tables* are not editable. Voice edits ride the song's undo stack
and save with Save Song (no separate save/revert; a `-G` voicegroup switch
keeps unsaved voice edits in the undo history and replays them when the
switch is undone); `--vgsavecheck` harness covers the unified pipeline.
Golden Sun synth instruments (ipatix improved-mixer feature; zero-size
DirectSound samples selecting pulse/saw/triangle) get their own
"Synth (Golden Sun)" type in the dock: waveform + pulse duty-LFO
parameters are editable, and edits resolve to param-named shared
definitions (`DirectSoundSynth_GoldenSun_<params>`) deduplicated by value
across `sound/direct_sound_data.inc` and
`sound/direct_sound_synth_data.inc`. Definitions minted by param edits
stay in memory (pending): the edit is auditioned by patching the
descriptor bytes straight into the loaded tone (live, no reload — the
engine re-reads them every tick), and only the definitions the SAVED
voicegroup references are appended to `direct_sound_synth_data.inc` on
Save Song, so abandoned tweaks never touch disk. The save also wires
`direct_sound_synth_data.inc` into the ROM build (an `.include` inserted
next to `direct_sound_data.inc`'s) when nothing assembles it yet, refusing
with instructions when no anchor is found — porydaw's own loader scans the
file unconditionally, which would otherwise mask an undefined-symbol build
break. The definition dropdown
lists on-disk entries only; a pending symbol shows as the voice's current
value until a save lands it. Gated on the project defining the
`set_synth_*` macros; `--vgcheck` covers naming/scan/dedupe/write and a
loader roundtrip, `--vgsavecheck` the pending-until-save pipeline
end-to-end.

**WAV export (shipped after M3, from M4):**
File → Export WAV renders the loaded song (including unsaved edits) offline
through a private engine instance with §7 semantics — loop count + fadeout
for looping songs, ring-out tail otherwise, selectable sample rate, streamed
16-bit stereo output with progress/cancel; `--exportcheck` harness.

**Sample Editor (shipped after M4):**
Custom DirectSound sample creation end to end — import → crop / retune /
resample / normalize / loop → engine-true audition → write-through commit
and registration, with provenance sidecars for reopening. Details in §6.2;
design and formats in `docs/sample-editor/`.

**Later / opt-in ideas (explicitly out of scope for v1):**
keysplit table *editing*, full project
write-back behind a "let porydaw edit project files" setting, pokeruby profile
validation, MIDI keyboard live input.

## 9. Prerequisites & upstream work in poryaaaa

- **License (release blocker):** poryaaaa has no LICENSE file; porydaw links it
  statically, so poryaaaa needs an explicit license before any porydaw release.
  porydaw itself also needs a license choice at repo creation.
- `voicegroup_loader_set_log_path()` is process-global — make it per-config for a
  multi-project host.
- Optional: a small query API for voice metadata (type/name/ADSR per voicegroup
  entry) if the loader doesn't already expose enough for the instrument browser.

No engine feature work is a prerequisite: porydaw's parameter surface is defined by
what poryaaaa currently supports (§4.2). Engine no-ops simply don't get automation
lanes.

## 10. Risks

| Risk | Mitigation |
|---|---|
| mid2agb round-trip subtleties (compression, exact-gate `gtp`, memacc labels) | M2 acceptance test compiles saved `.mid` through the project's real mid2agb and diffs the `.s`; keep a corpus of all vanilla songs as regression tests. |
| Fork divergence in project layouts (renamed dirs, custom macros) | Project profile + explicit extra-search-path config (loader already supports this); fail with actionable messages, never crash on parse. |
| Engine-extension mismatch (song uses PORTAMENTO, project engine is stock) | Profile detection (§5.1) + save-time validation warning listing unsupported events. |
| Qt licensing/deployment weight | LGPL dynamic linking as with porymap; CI packaging from M0 so deployment pain surfaces immediately. |
| Scope creep toward general DAW features | §1 non-goals are the contract; new features must serve the decomp workflow. |
