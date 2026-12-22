# The Main Window

## Overview

Porydaw has several main panels. They are all resizable and can even be repositioned by dragging on each of their header areas.

1. **Song list**: All the songs are listed here. You can filter and order it.
2. **Voicegroup editor**: Displays all of the instruments used in the current song's voicegroup. Also allows editing!
3. **Piano roll**: View and edit the MIDI notes.
4. **Automation lanes**: View and edit the "effects" (MIDI CC events).

![Porydaw Panels](../img/quick-start-littleroot-panels.png)

## The song list

![Porydaw Panels](../img/main-window-song-list.png)

All of the project's songs are listed in the song list. This includes sound effects. It supports filtering by prefix, as well as ordering by ID or alphabetical. Use `Ctrl+F` to type and search for song names.

To open a song, double-click on an item.

The right-click menu allows:

- `Open Song`
- `Open Song in New Tab`
    - You can have multiple songs open in different Porydaw tabs!
- `Register Song` (writes any missing file changes to the decomp project)
- `Delete Song`
    - This deletes the song from the standard locations, but it doesn't fully delete all references to the song from e.g. scripts or C code.

## Track headers

Track headers appear to the left of the piano roll. They display the track name, its current instrument/voice, mute and solo buttons. Click on a track to focus it. When focused, its notes and MIDI events can be edited in the piano roll area.

See [Working with Tracks](tracks.md) for more details.

## The piano roll

<!-- TODO: Timeline, grid, loop region markers, edit cursor vs. playhead.
Editing details in [Editing Notes](piano-roll.md). -->

## Markers

The **Markers** row under the timeline ruler labels parts of the song: "Intro",
"Verse A", "Am7", anything you like. Each marker starts a region that runs until
the next marker (the last one runs to the end of the song), so you can always see
which part of the song you're looking at.

The row is hidden until you turn it on with `View -> Markers`. `Shift+M` and
*Add marker from selection...* turn it on for you.

- **Add a marker:** double-click an empty spot in the row, type a name and press
  `Enter` (`Escape` cancels). It lands on the nearest grid line. `Shift+M` adds one
  at the edit cursor.
- **Rename:** double-click a marker's name, or click it and press `F2`.
- **Move:** drag a marker's left edge. Hold `Alt` to place it between grid lines.
- **Delete:** click a marker and press `Delete`, or right-click it.
- **Right-click** a marker for Rename, Delete and *Select region*, which selects the
  marker's whole region as a time selection. `Ctrl`+double-click a marker does the
  same.

Click a marker to put the edit cursor at the start of its region; during playback
this jumps playback there. A double-click on a marker acts as a click first, so it
also moves the edit cursor (and plays a chord marker's chord). The marker you're in (where the playhead is while
playing, or the edit cursor while stopped) is underlined in the row, so you can
always tell which part you're hearing.

To step from marker to marker with the keyboard, give *Go to Previous Marker* and
*Go to Next Marker* a shortcut in `Edit -> Settings -> Keyboard Shortcuts` (under
Markers). Previous jumps to the start of the region you're in first, like the
previous button on a CD player.

Markers can't go past the end of the song's shortest track, because there they
would make the built song longer. That's usually the end of the song, but a track
that ends early holds it back. Dragging a marker stops there, and
double-clicking past it does nothing.

Every change can be undone. Markers are saved in the song's `.mid` file as
standard MIDI markers, so they also show up in other music programs, and they never
change how the song sounds in-game. A few names are reserved because the song build
reads them as loop markers: `[`, `]`, `][` and `:`.

When you insert or remove time across the whole song, the markers move with
everything else. Hide the row again with `View -> Markers`.

### Song key

The Markers row can also show the song's key. Right-click the row and choose
*Set song key...* to pick a key (a tonic, Major or Minor, and a mode). It shows as
a small tag with the key's short name, like "Am" for A minor or "Bb" for B-flat
major, at the start of the song. If the key changes partway through, right-click where it
changes and choose *Set key here...*; each change gets its own tag, and the key
lasts until the next one. Hover a tag for the key's full name.

The left end of the row, beside "Markers", says which key you're in ("Key: A
minor"): the key at the playhead while playing, or at the edit cursor while
stopped. Click it to change that key.

Right-click a key tag (or double-click it) to change it, or right-click it and
choose *Remove key*. Clicking a tag works like clicking the marker under it. The
song's starting key is also in [Song Settings](song-settings.md).

A key tag never stops you putting a marker at the same spot. Double-click just to
the right of a tag to add a marker exactly where the key changes, or right-click the
tag and choose *Add marker here...*. When a marker is already there, the tag's
right-click menu also renames, deletes or selects it, and you can still drag the
marker by its edge just left of the tag.

The *Mode* list picks a mode of the key: Ionian (plain major), Lydian or
Mixolydian for a major key; Aeolian (natural minor), Dorian, Phrygian or Locrian
for a minor one. Switching between Major and Minor sets it back to the plain
scale. F major with Lydian is "F Lydian", tagged "F Lyd" ("Dm Dor" for D
Dorian). The mode changes the scale the piano keys mark, but not the Roman
numerals: those always count from the major (or natural minor) scale, so in F
Lydian, G is still `II` and B dim is `#iv°`. Other music programs read a moded
key as its plain major or minor key (F Lydian as F major).

Keys where the same notes have two spellings, like F# major and Gb major, are
offered both ways, so the key reads the way you think of it. Keys are saved in the
`.mid` file as standard MIDI key signatures: other music programs show them too, and
they never change how the song sounds in-game. Like markers, they move with
whole-song time inserts and removals, and can't go past the end of the song's
shortest track.

### Chord markers

A marker named after a chord, like `Am`, `F#m7`, `Cmaj7`, `G7sus4`, `C/E` or
`N.C.` (no chord), is a **chord marker**. It gets a tinted band and a small note
before its name. The whole name must be the chord: "Am7 (x2)" or "Bridge" are
ordinary markers. A lone letter A to G counts as a chord too, so name a section
"Part A" rather than "A".

Chord names you can use: a root `A`–`G` with `#` or `b`, then `m` (or `min`, `mi`,
`-`), `maj`, `dim` (or `°`), `aug` (or `+`), `ø`, `sus2`, `sus4`; numbers `5`, `6`,
`7`, `9`, `11`, `13`, `6/9`; and `b5`, `#5`, `b9`, `#9`, `#11`, `b13`, `add9`,
`add11`, also in parentheses (`C7(b9)`). A slash and a note name sets the bass
(`C/E`). `M` works for major sevenths (`CM7`, `CM9`), but not on its own: `CM`, like
"AM" or "FM", is an ordinary marker. Write `C` or `Cmaj` instead.

When the song has a key, a chord marker also shows its Roman numeral: `Am · i` in A
minor, `G7 · V7` in C major. You can also name a marker with a numeral, like `IV`,
`V7`, `ii7`, `bVII` or `vii°` (type `o` for `°`); it then shows the chord it stands
for, like `IV · F` in C major, and follows the key if you change it. Lower case
already means minor, so `iim7` is the same as `ii7`. Without a key, a numeral is an
ordinary marker. Once the song has a key, any short marker name that happens to be
a numeral becomes a chord too: `I`, `V`, `vi`, `io` and so on. Name sections
"Part I" or "Intro" rather than "I".

In minor keys the numerals follow the natural minor scale, so the chords
written without `b` or `#` are the ones built on its notes. In A minor:

| Numeral | Chord |
|---|---|
| `i` | Am |
| `ii°` | Bdim |
| `III` (or `bIII`) | C |
| `iv` | Dm |
| `v` / `V` | Em / E |
| `VI` (or `bVI`) | F |
| `VII` (or `bVII`) | G |
| `vii°` | Gdim |
| `#vii°` | G#dim (the leading-tone chord) |
| `#vi°` | F#dim |
| `bII` | Bb |

So the leading-tone diminished chord is written `#vii°`; a plain `vii°` is
built on G.

A numeral after the slash (`V/V`) isn't supported; use a note name for the bass,
like `I/E`. Chord names are spelled the way the key and the numeral suggest: in D
major `bVI` is Bb, not A#, and `#IV` is G#. The ` · ` part is only shown, never
saved in the marker. Hover over a chord marker to see its notes and numeral.

Clicking a chord marker also plays the chord, for about a beat, on the selected
track's instrument, at a fixed volume so you hear it even where the track is
faded out or silent, and always centred, whatever the track's panning there (it
still follows the song's master volume). Square, wave and noise instruments can only play one note at a
time, so they play it as a quick arpeggio. Other instruments play the notes
together, up to the polyphony set in `Edit -> Settings -> Audio`; a big chord
like a 13th leaves out its 5th and then its upper notes to fit, keeping the
bass, 3rd and 7th longest. It also works during playback, but
never while recording. Turn it off with `Edit -> Settings -> Audio -> Play chord
markers on click`.

### Naming a marker after the notes

Select the notes of a chord in the roll, right-click one of them and choose **Add
marker from selection...**. A new marker opens for naming where the earliest selected
note starts (exactly there, not on the grid), with the chord those notes make
already filled in, like `Am`, `G7` or `C/E`. Press Enter to keep it, or just type to
replace it. Escape, or clicking somewhere else without changing the name, adds
nothing (and leaves an existing marker's name alone). If a marker is already there, it opens for
renaming with the chord offered instead. It's also a command, *Add Marker from
Selection*, which has no key until you give it one in `Edit -> Settings ->
Keyboard Shortcuts`.

The chord is worked out from which notes are selected, not their order or octave,
and the lowest note decides the bass: `E G C` is `C/E`, `C E G A` is `C6` but `A C
E G` is `Am7`. A seventh chord may leave out its 5th (`C E Bb` is `C7`), a chord over a
different bass note reads as a slash chord (`G B D` over C is `G/C`), and two
notes only count as a power chord (`C G` is `C5`). When the notes don't make a
chord the strip knows, or the track's instrument is a drum kit, noise or a
fixed-pitch sample, the name starts empty. Note names follow the song's key there
(`Bb` in F major, `A#` in B major).

### Chord guide

While the edit cursor (or, during playback, the playhead) is in a chord marker's
region, the piano keys at the left of the roll mark that chord's notes in every
octave: a dot on each chord note, with the root circled. A slash chord's bass
note is marked like the other chord notes. When the song has a key, the other
notes of its scale get a smaller, fainter dot, so you can see at a glance which
notes fit. In minor keys that's the natural minor scale, and in a key with a mode
it's the mode's scale (F Lydian marks B, not Bb).

In an ordinary marker's region, or under `N.C.`, only the scale is marked (and
nothing at all if the song has no key). The marks are hidden for a drum kit, a
noise instrument or a fixed-pitch sample (`voice_directsound_no_resample`), where
the keys don't change the pitch, and at the smallest zoom levels
only the chord notes are marked. Hiding the Markers row doesn't hide the guide;
turn it off with `View -> Chord Guide`.

## The transport bar

<!-- TODO: Play/pause/stop, Record (only shown while a MIDI keyboard is
connected — see [MIDI Keyboard](midi-keyboard.md)), Punch toggle (see
[MIDI Keyboard](midi-keyboard.md#punch-recording)), loop toggle, metronome toggle (see
[Playing Songs](playback.md#metronome)), follow-playhead toggle, position
and tempo display, master volume, polyphony meter (link to
[Polyphony](polyphony.md) for what the meter means). -->

## Automation lanes

<!-- TODO: The bottom strip; per-track lanes + the tempo lane. Details in
[Automation](automation.md). -->

## The voicegroup dock

<!-- TODO: The current song's instrument list; click to audition. Details in
[Instruments & Voicegroups](voicegroups.md). -->

## Working with multiple songs (tabs)

<!-- TODO: Open in New Tab, switching, per-tab dirty state, Close Tab. -->

## Navigation cheat-sheet

<!-- TODO: Scroll/zoom gestures (wheel, modifiers), jumping the playhead,
following playback. Full key list in [Keyboard Shortcuts](shortcuts.md). -->
