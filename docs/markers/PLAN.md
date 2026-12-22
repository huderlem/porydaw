# Markers — plan

A marker strip under the ruler for labelling parts of a song ("Verse A",
"Am7", "turnaround"), with extra behavior when a label is a chord symbol.
Direction agreed with the user 2026-12-18: one strip, free plain text,
chord-aware extras on top, plus a song key and Roman numerals. Decisions
M1–M19 CONFIRMED by the user 2026-12-18 ("drive to completion").

## 1. Background

- Text metas already round-trip through the `.mid` byte-conservatively and
  show in the event list; they have no timeline UI.
- mid2agb acts only on text that is exactly `[`, `]`, `][` or `:`
  (`smfTextIsMarker`, src/core/smf.cpp). Any other text is ignored, so
  markers never change the built song.
- mid2agb skips every meta except end-of-track, tempo and time signature
  (tools/mid2agb/midi.cpp `default: SkipEventData()`), so a Key Signature
  meta (0x59) is inert in the build too. Verified 2026-12-18.
- Loop markers live in the ruler's bold top row (`TimeRuler`,
  src/ui/songview.cpp) and are edited through `SongDocument::setLoopTick`.
- `AudioEngine::previewNoteTimed` already stacks timed previews
  polyphonically (the band-sweep chord preview), through the live engine.

## 2. Decisions

| # | Topic | Decision |
|---|---|---|
| M1 | Storage | A marker is a standard **MIDI Marker meta (0x06)** in the conductor chunk. No sidecar data. Markers written by other DAWs appear in the strip with no import step. Other text metas (0x01 text, lyrics, cue points) are not markers and stay event-list only. |
| M2 | Model | A marker is a **point with text**. Its region runs to the next marker (or the song end). The span before the first marker is unlabelled. At most one marker per tick: adding at an occupied tick edits the existing one. |
| M3 | Text rules | Free text, trimmed, 1–64 characters, Latin-1 printable only (what every reader in the code base decodes). The four mid2agb strings `[`, `]`, `][`, `:` are refused with a status message. Existing 0x06 metas that break these rules still display, read-only text until renamed. A marker never goes past the song end, `markerTickLimit`: placing one further would lengthen the built song. mid2agb writes an output track per chunk and channel with a sounding note and ends it at the later of its chunk's end-of-track and chunk 0's, so chunk 0 (where markers go) may grow up to the earliest end of the chunks with notes, never below its own end (final review; first built as chunk 0's end, which in mus_cable_car is tick 0). |
| M4 | Strip | A new fixed-height row directly under the ruler, scrolling and zooming with it. Each region paints as a band with its label elided to fit; a band too narrow for any text shows only its left edge tick. View → Markers toggles the row (QSettings, app-wide, default off; changed from on after landing). |
| M5 | Editing | Double-click empty strip: add at the snapped grid line and open an inline editor. Double-click a label or F2: rename. Drag a marker's left edge: move (snapped, Alt = unsnapped, as elsewhere). Right-click: Rename / Delete / Select region. Delete key with a marker focused deletes. A command `markers.addAtCursor` (default `Shift+M`) adds at the edit cursor. Every edit is one undo step. Adds and moves stop at the song end: a drag clamps to it, a double-click past it adds nothing (with a status message). |
| M6 | Navigation | Single click on a band places the edit cursor at the region start. "Select region" (menu, or Ctrl+double-click) sets the time selection to the region. Commands `markers.previous` / `markers.next` move the edit cursor (no default keys: `Ctrl+Left` / `Ctrl+Right` are the roll's Nudge in the same context). |
| M7 | Where am I | The band holding the playhead (while playing) or the edit cursor (while stopped) is highlighted. |
| M8 | Whole-song edits | Markers ripple with whole-song insert-space, delete-time and cut/paste exactly as loop markers and tempo events do. Track-scoped edits never move them. |
| M9 | Chord detection | A marker is a **chord marker** when its whole label parses as a chord symbol (§3). No flag is stored: the label is the data, so chord markers survive other DAWs and hand edits. Chord bands get a distinct tint and a small note glyph. Known cost: a section named `A` or `B` reads as a chord; name it `A section` or `Part A` to avoid that. |
| M10 | Chord audition | Clicking a chord band also plays the chord for a fixed length (about one beat at the song tempo, clamped 0.4–1.2 s) on the **selected track's voice**, at a fixed VOL 100 (the song's master volume still applies, never the track's VOL automation; below a fresh track's 127 for mixer headroom) and centred (never the track's PAN automation), through the live engine. On a voice that can sound only one note at a time (CGB square/wave/noise) the chord plays as a fast upward arpeggio instead. Setting: Settings → Audio → "Play chord markers on click" (default on). |
| M11 | Voicing | Root in MIDI 48–59, remaining chord tones stacked upward in close position (each pitch class once), slash-bass note one octave below the root octave. No voice-leading between chords. At most the engine's PCM channel count on a DirectSound voice (1–6; a CGB arpeggio up to 6): over that, tones go in order — one the slash bass doubles, the perfect 5th, natural 11th, natural 9th, the root under a slash bass, natural 13th, altered tensions, 6th/7th, altered 5th, 3rd/sus, root — the bass last of all. |
| M12 | Chord-tone guide | While a chord region is current (M7), the roll's key column marks that chord's pitch classes (a dot per key, root emphasized). View → Chord Guide toggles it (default on). The grid rows are not tinted in the first cut. |
| M13 | Name from selection | "Add marker from selection" (roll context menu + command `markers.addFromSelection`): places a marker at the selection's start with the label prefilled from the selected notes' pitch classes (lowest note decides root/slash bass). Falls back to an empty label when nothing matches. |
| M14 | Scripting | `porydaw.song.markers` → `[{tick, text, chord}]` where `chord` is `null` or `{root, bass, quality, pitchClasses, keys}`; `porydaw.edit.addMarker(tick, text)`, `removeMarker(tick)`; `porydaw.music.parseChord(text)`. Lets a plugin (an arpeggiator, a chord stamper) follow the progression. |
| M15 | Key | The song key is a standard **MIDI Key Signature meta (0x59**, `sf` = sharps/flats −7..7, `mi` = 0 major / 1 minor) in the conductor chunk. Several may exist (modulations); the key in force at a tick is the latest one at or before it. No key event = no key (numerals off). Keys ripple with whole-song edits like markers (M8). |
| M16 | Key chip | A key change paints in the strip as a compact pill with the key's short name ("Am", "F#", "Bbm"; the tooltip has "Key: A minor") at its tick, sharing the row with marker bands (drawn at the band's top-left edge, never hiding the marker label start: the label shifts right of the pill). A key never keeps a marker off its tick: markers win everywhere but on the pill itself. The strip's left gutter reads the key in force at the current position ("Key: A minor"); clicking it changes that key. Right-click strip → "Set key here…" (tonic + major/minor picker, placed at the snapped tick; tick 0 when the song has no key yet is offered as "Set song key…"), right-click a pill → Change / Remove, then the marker at its tick (Rename / Delete / Select region) or "Add marker here…". Song Settings also shows the tick-0 key. One undo step each. |
| M17 | Numeral display | A chord marker inside a keyed span shows its derived Roman numeral after the label: `Am · i`. Derived from chord root vs tonic and the chord quality (upper case major/aug/dominant, lower case minor/dim, `°` for dim, `+` for aug, extensions carried over: `V7`, `ii7`, `vii°`). Never stored. Out-of-key roots get a plain accidental (`bVII`, `#iv°`). No functional analysis (no `V/V`). |
| M18 | Minor convention | In a minor key numerals are relative to the **natural minor scale**: in A minor, C is `III`, G is `VII`, E major is `V`. Typed input accepts both that and the major-referenced spelling (`bIII`, `bVII`). |
| M19 | Numeral input | A label whose whole text parses as a Roman numeral chord (§3) is a chord marker **when a key is in force at its tick**; it resolves to a literal chord for audition and the guide and displays as `IV · F`. With no key it is a plain label. Changing the key re-resolves it. Enharmonic spelling of resolved and detected chords follows the key (flat keys spell `Bb`, sharp keys `A#`; no key = sharps except `Bb`/`Eb`/`Ab`). M12's guide additionally marks the key's scale tones (fainter than chord tones) whenever a key is in force. |

## 3. Chord symbols

Grammar, matched against the whole trimmed label, case-sensitive root:

```
chord   = root quality? ext* ("/" root)?   |  "N.C."
root    = [A-G] ("#" | "b")?
quality = "m" | "min" | "maj" | "M" | "dim" | "aug" | "+" | "sus2" | "sus4" | "sus"
ext     = "5" | "6" | "7" | "9" | "11" | "13" | "maj7" | "M7"
        | "add9" | "add11" | "b5" | "#5" | "b9" | "#9" | "#11" | "b13"
        | "m7b5" (as a whole quality) | "dim7"
```

Roman numerals (M19) use the same quality/ext/slash tail:

```
numeral = ("b" | "#")? ("I".."VII" | "i".."vii") ("°" | "o" | "+")? ext* ("/" numeral-root)?
```

Case sets major/minor unless an explicit quality follows. The degree sign
is Latin-1 (0xB0), so it is storable; `o` is accepted as a typed stand-in.

Parentheses around alterations are accepted and ignored (`C7(b9)`). `N.C.`
parses as a chord marker with no pitches (silent, clears the guide).
Anything else is a plain label. The parser lives in `src/core` with no Qt
UI dependencies and gets its own harness table (symbol → pitch classes),
including rejects such as `Bridge`, `Ab section`, `Chorus`, `Am7 (x2)`.

## 4. Steps

Per-step workflow (user's standing process): Opus 5.5 subagent implements →
Opus 5.5 subagent reviews → Opus 5.5 subagent fixes worthwhile findings →
commit (no Claude attribution). The user asked for all steps to be driven
to completion without a per-step stop; Windows checks follow at the end.
Each step: all builds clean, clang-format, harness checks with mutation
testing, normal + ASAN sweeps, SPEC/manual/CHANGELOG updated.

1. **Document model + strip.** `SongDocument` marker list (read from
   conductor 0x06 metas), add/rename/move/delete edit ops with undo, M3
   validation, M8 ripple behavior verified and covered. Strip widget with
   painting, elision, View toggle, inline editor, drag, context menu (M4,
   M5). Checks: round-trip bytes unchanged for untouched markers, mid2agb
   vocabulary refused, one-per-tick, ripple insert/delete, undo/redo,
   offscreen strip driving.
2. **Navigation.** Click-to-cursor, Select region, previous/next commands,
   current-band highlight during playback and while stopped (M6, M7),
   keymap entries and Settings → Keyboard Shortcuts rows.
3. **Key signature.** `SongDocument` key list from conductor 0x59 metas,
   set/change/remove ops with undo, ripple (M15); key chip, picker, Song
   Settings row (M16). Checks: round-trip, key-in-force lookup across
   modulations, ripple, undo, chip driving. As built: a chip sits just right
   of the band edge at its tick and is clipped (elided, then bare) by the
   next chip or marker edge so it never hides where a region starts; a band
   label under a chip starts right of it. A click on a chip is the band
   click under it; a double-click opens Change key. On a whole-song delete
   the last key inside the span moves to the seam (as for markers) unless it
   equals the key in force just before the span. Malformed 0x59 metas are
   never edited and travel with their chunk on Move Track; in a deleted
   non-zero chunk they are deleted with it. Delete Track pulls a rescued
   marker or key past chunk 0's end back to that end (dropped when one of
   its kind is already there), so the build never gets longer. A new key
   equal to the key already in force is no change.
4. **Chord + numeral parsing, display, audition.** Parser (§3) for literal
   and Roman chords, numeral derivation and key-aware spelling (M17–M19),
   chord band styling (M9), click audition with voicing and the mono-voice
   arpeggio (M10, M11), the Audio setting. Checks: parser tables (accepts,
   rejects, numerals in major and minor keys), voicing table, audition
   events emitted on the live engine for a poly and a CGB voice.
   As built: the parser is `src/core/chord.h` (`chord::parseChord`,
   `parseNumeral`, `parseLabel`, `chordName`, `numeralName`, `spell`,
   `toneNames`, `voicing`); `--chordcheck` holds its tables. Deviations:
   half-diminished displays as `ø7` (`iiø7`, `ø` is Latin-1 0xF8, so storable;
   `ii7b5` is accepted too, and after a lower-case numeral a redundant
   `m`/`min`/`mi`/`-` before a number is ignored: `iim7b5`, `vim7`; never after an
   upper-case one, `Im7` is refused); literal chords take `mi` and `-` for minor
   (`Cmi7`, `C-7`), and `M` only before 7/9/11/13 (`CM7`; a bare `CM`, like "AM"
   or "FM", is a plain label, `Cmaj` is C); with a key, any short label that is a
   numeral (`I`, `V`, `vi`, `io`) becomes a chord; in minor keys the unaltered
   numerals are natural-minor degrees, so `vii°` in A minor is Gdim and the
   leading-tone chord is `#vii°`; a numeral's slash bass is a note
   name (`I/E`), never a numeral (that would read as a secondary dominant);
   out-of-key notes spell as their numeral does, so a sharp key can show a flat
   (D major `bVI` = Bb), with the flat/sharp side of the key only as a fallback
   (double accidentals, or E#/B#/Cb/Fb the scale lacks: Bb minor `bII` = B).
   Figured-bass inversions are not read (`I6` is the added-sixth chord). A
   mono (CGB) voice is detected per chord key (a keysplit can mix). The audition
   plays during playback, like every other preview, and on locked songs. Review
   fixes: a DirectSound chord fits the engine's PCM channel count (M11 order
   above) so channel stealing never drops a tone; the next audition releases
   only notes still inside their length (a run-out key may be held on the
   keyboard).
5. **Chord and scale guide.** Key-column marks for the current chord
   region and the key's scale tones, View toggle (M12, M19).
   As built: marks sit near the column's left edge (the octave labels and the
   hover chip are right-aligned); a chord tone is a dot, the root a dot in a
   ring (a pill as wide as the ring in rows too short for one), a scale tone a
   smaller dot in a fainter ink; a slash bass is a chord tone; no tonic
   distinction (it would compete with the root ring). Scale marks need an 8 px
   row, chord marks a 3 px one. Each mark has a white-key and a black-key ink
   (four theme roles); a key lit as sounding takes the keyboard's own black or
   white. The key column has no drum-name mode, so "meaningless" is decided by
   the selected track's voice at the current position: a drum kit
   (`voice_keysplit_all`), a noise voice or a fixed-pitch sample
   (`voice_directsound_no_resample`) hides the guide. Mark visibility
   thresholds are in logical pixels (the same rows at every display scale).
   Review fix outside step 5: the marker strip's hairlines (band edges, the
   focus ring, the current-band stripe, key chip borders, the bottom
   separator) were one logical pixel, so at 125 %/150 % some edges painted
   one device pixel wide and others two, and the separator vanished under the
   bands; they are now whole device pixels with the separator in its own
   bottom row. The step 1-3 strip probes now read device pixels, and
   `--markercheck` passes at QT_SCALE_FACTOR 1, 1.25, 1.5, 1.75 and 2. The command is
   `view.chord_guide` (unbound), beside the other View toggles; View → Markers
   has none. `SongView::chordGuide()` exposes what the column marks.
6. **Name from selection + scripting.** M13 detection (reusing the §3
   tables in reverse, key-aware spelling), M14 API (markers, keys, chord
   parsing) with scriptcheck coverage and plugin docs.
   As built: `chord::detectChord(keys, key)` tries every pitch class as the
   root against every quality the parser reads back from its own canonical
   suffix (minus those with two tones on one pitch class), so a detected name
   always parses back equal, and picks the cheapest reading (costs in SPEC.md:
   simple qualities, then root at the bottom; a chord-tone bass is an
   inversion, a 9th/11th/13th or outside bass costs more, `F/G` not `Fadd9/G`;
   a 7th chord with a real third may drop its 5th; over a ceiling is no chord,
   so clusters read as nothing). Inherently ambiguous sets resolve by the bass
   (C6 / Am7, Csus2 / Gsus4) or, for symmetric dim7 and aug, the lowest key.
   The command is `markers.add_from_selection` (unbound), the note-menu item
   "Add marker from selection…" (sentence case after the final review); the selection is the selected track's (notes
   never span tracks), and a drum kit / noise / fixed-pitch voice there names
   nothing (`SongView::trackPitchedAt`, shared with the guide). The prefill is
   compared against the editor's text before it, so Enter on an untouched
   prefill writes it. Script API names follow the existing ones: lists are
   methods (`song.markers()`, `song.keys()`, `song.keyAt(tick)`, like
   `timeSigs()`), deletes are `edit.deleteMarker` / `edit.deleteKey` (like
   `deleteTimeSig`), plus `song.markerTickLimit`, `edit.moveMarker`,
   `edit.setKey(tick, sharps, minor | name | key)` and a new pure
   `porydaw.music` namespace (`parseChord`, `detectChord`, `parseKey`). The
   chord object adds `noChord`, `bassName` and `tones` to the plan's fields.
   Example: `plugins/examples/chord-stamp` ("Stamp chords from markers"), the
   chord stamper the "Not planned" list below mentions, as a plugin.
   Review fixes: only Return writes an untouched prefill (a focus-out writes
   nothing, so clicking back into the roll never renames "Chorus" to the
   offered "Am"); a missing 5th only under a dominant/major 7th with a major
   third or a minor 7th with a minor third, and the cost ceiling is exclusive
   (`C C# E`, `C# C E Bb`, `F# C E B` are no chord); a plain triad over an
   outside bass costs 35, not 40, and maj7sus +10, so pedals read `G/C` (not
   Cmaj7sus2) while a 7th in the bass stays `Dm7/C`; `SongDocument::setMarker`
   holds only inserts to the song end, so a foreign marker past chunk 0's end
   renames (strip and API), and `edit.setKey` changes a key past the end in
   place; `edit.setKey` at a tick with no key event writes nothing when the
   key equals the one in force; `edit.setMarker` needs string text and
   `setKey`'s `minor` a boolean; `song.markers()` walks the key list once.

**As built (final review).** `markerTickLimit` was chunk 0's end-of-track,
far too strict: in 365 of 531 vanilla songs the conductor chunk ends before
the chunks with notes (in 88 by a bar or more), and in mus_cable_car, mus_rayquaza_appears,
mus_rg_game_freak and se_roulette_ball at tick 0, so markers could only go at
tick 0. From mid2agb's `ReadMidiTracks`: a chunk and channel produce an output
track exactly when the channel has a note-on of nonzero velocity and nonzero
length (`s_minNote`); every other event only feeds such a track. `MergeEvents`
ends that track at the later of its chunk's end-of-track and chunk 0's, and
nothing else lengthens the final wait (other metas are skipped; a marker or key
meta resets mid2agb's running status, which porydaw's writer already does after
every meta). So the limit is the minimum over the chunks with a note-on of
max(chunk end, chunk 0's end), or chunk 0's end when none has one; zero-length
notes count (a stricter limit, never a longer build). A move may go up to the
later of the marker's own chunk end and the limit; Delete Track pulls rescues
back to the limit of the song after the delete. Proven by a one-off run over all
531 vanilla .mid files (midi.cfg flags each): a marker and a key at the limit gave
531 byte-identical .s files (365 songs' limits moved past chunk 0's end), and
`--markercheck` keeps six songs plus a stretched one through the real mid2agb.
Also: Add marker from selection no longer clamps a start past the limit (it
could rename an unrelated marker at the limit; now it is refused with the
song-end message); an open inline editor closes writing nothing when an edit
under it (an Undo from the menu, a script) moves, removes or renames its marker,
or adds one at a new marker's tick; the note menu item is "Add marker from
selection…"; a double-click on a band first acts as its click (cursor, chord
audition), as documented in the manual. Once chunk 0 has grown to the limit, a
note track added or shortened later to end before it gets its built track end
at the conductor's end (that track's built bytes differ; the song length does not).

**As built: usability fixes 2026-12-21** (after the user's Windows test).
(1) Pressing Shift in the inline marker editor closed it, so no capital
could be typed: the editor ignores bare modifier presses (and arrows it
cannot use), which propagated to the strip's `keyPressEvent`, whose "anything
else is the roll's" tail took the keyboard back to the roll. While the editor
is open the strip now accepts every key press and release that reaches it.
QLineEdit keeps every key release, so the momentary pencil key held from the
roll is ended in the editor's eventFilter (`handleEditKeyRelease`, which only
touches the lanes' mode). The track rename editor's parents have no such
routing, so it never had the Shift flaw. `--markercheck` types through the window-system key path
(`qt_handleKeyEvent`, as QtTest does) with real Shift/Ctrl/Alt/Meta presses,
and in the window checks that Shift+M and M stay text. (2) The key chip
("Key: A minor") covered the start of the band at its tick, the song key's
tick 0 included, so no marker could be made there. The chip is now a pill
with `SongKey::shortName()`; the gutter readout (`SongView::markerKeyReadout`)
names the key in force at `markerPositionTick()` in the longest form that
fits beside the "Markers" title ("Key: A minor", "A minor", "Am"; nothing
with no key in force, no hint), repaints only the gutter when
`updateCurrentKey` sees a change, and opens the picker on that key
signature on a click (release) or its right-click → Change key… when editable. Hit priority beside a pill:
the pill (from 2 px right of the edge) is the key's — double-click edits the
key, a press is the band's click, never a drag; the edge's grab reach left of
the pill still drags the marker at that tick; Ctrl+double-click on the pill
selects the region under it. A pill hides its tick and the grid lines just
after it, so with no marker at its tick its right edge stands in for the
key's tick: a double-click (or the menu's Add marker here…) between that edge
and the first grid line visible right of it adds at the nearer of the two
(the key's tick on a tie); at or past that line, the grid as everywhere. Alt
measures against the clock grid. "Set key here…" keeps the plain snapped
line (a pill never turns it into Change key). The pill's menu adds the marker entries. Shift+M and
Add marker from selection needed no change. (3) The chord audition followed
the track's VOL automation at the marker, so a chord in a fade was silent;
it now plays at a fixed raw VOL 100 (`kChordAuditionVolume`) and centred
(`kChordAuditionPan` = 0, an explicit centre, not the engine's "track pan"
sentinel), master volume applied by the engine as for every audition; the
mono (CGB) test resolves at that level and pan too. First built at VOL 127
with the track's PAN: the user heard crackles, traced to a hard right PAN in
the track's automation. A hard pan nearly doubles each note's gain on one
side (the engine's volMR/volML), and the classic m4a mixer sums channels
into 8-bit lanes that wrap instead of clipping, so a loud chord overflowed.
VOL 100 leaves about 2 dB more headroom besides.

**As built: key modes 2026-12-21** (user ask: "F major Lydian"). Decisions
the user confirmed: (1) the modes follow the quality — major Ionian (the
default), Lydian, Mixolydian; minor Aeolian (the default), Dorian, Phrygian,
Locrian; no harmonic / melodic minor. (2) Storage is a third byte on the key
meta, `FF 59 03 sf mi mode` (`KeyMode` in `src/core/songkey.h`: Lydian 1,
Mixolydian 2, Dorian 3, Phrygian 4, Locrian 5, fixed forever); `sf`/`mi` stay
the parallel major / natural-minor signature (F Lydian is sf −1, mi 0, so
other tools read F major); a default-mode key keeps the 2-byte payload, so
existing files round-trip unchanged. A 3-byte payload whose mode byte is 0,
unknown, or of the other quality is malformed like any other (no key, never
touched by key edits) — 0 is rejected rather than read as the plain key so
each key has exactly one payload. (3) Roman numerals are unchanged: numeral
names, numeral input, chord spelling and detection stay relative to the
major / natural-minor scale of the key's quality (in F Lydian, G is `II` and
B dim `#iv°`); `chord.cpp` never used `scalePitchClasses()`, so it needed no
change, and `--chordcheck` asserts every numeral, spelling, tone name and
detection is identical across a tonic's modes. The mode changes only the
scale (`scalePitchClasses()`: the key-column guide, the script API's
`scale`), the names (`name()` "F Lydian", `shortName()` "F Lyd" / "Dm Dor")
and equality (so a new key that differs from the key in force only in mode
is written, and a mode-only change is one in-place undo step). The picker's
old "Mode:" radio row is now "Quality:", with a "Mode:" combo (`keyMode`)
under it listing the quality's modes, the default first ("Ionian (major)" /
"Aeolian (natural minor)"); switching quality refills it and resets to the
default. Song Settings' key row has a mode combo beside it (`songKeyMode`),
refilled (default) only when the chosen key's quality changes, disabled for
None. Scripts: key objects gain `mode` ("ionian", "lydian", …), `edit.setKey`
and `music` key arguments take `{sharps, minor, mode}` and names like
"F lydian", "F major lydian", "D minor dorian", "Dm Dor"; a mode of the
other quality is refused (throws, or `parseKey` → null).

Not planned here: a second strip for sections vs chords, stamping chord
notes into a track, transposing chord labels with a whole-song transpose,
grid-row tinting for chord tones. Each can follow without changing storage.
