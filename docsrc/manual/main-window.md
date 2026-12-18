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
this jumps playback there. The marker you're in (where the playhead is while
playing, or the edit cursor while stopped) is underlined in the row, so you can
always tell which part you're hearing.

To step from marker to marker with the keyboard, give *Go to Previous Marker* and
*Go to Next Marker* a shortcut in `Edit -> Settings -> Keyboard Shortcuts` (under
Markers). Previous jumps to the start of the region you're in first, like the
previous button on a CD player.

Markers can't go past the end of the song: dragging one there stops at the end,
and double-clicking past the end does nothing.

Every change can be undone. Markers are saved in the song's `.mid` file as
standard MIDI markers, so they also show up in other music programs, and they never
change how the song sounds in-game. A few names are reserved because the song build
reads them as loop markers: `[`, `]`, `][` and `:`.

When you insert or remove time across the whole song, the markers move with
everything else. Hide the row with `View -> Markers`.

### Song key

The Markers row can also show the song's key. Right-click the row and choose
*Set song key...* to pick a key (a tonic and Major or Minor). It shows as a small
"Key: A minor" tag at the start of the song. If the key changes partway through,
right-click where it changes and choose *Set key here...*; each change gets its own
tag, and the key lasts until the next one.

Right-click a key tag (or double-click it) to change it, or right-click it and
choose *Remove key*. Clicking a tag works like clicking the marker under it. The
song's starting key is also in [Song Settings](song-settings.md).

Keys where the same notes have two spellings, like F# major and Gb major, are
offered both ways, so the key reads the way you think of it. Keys are saved in the
`.mid` file as standard MIDI key signatures: other music programs show them too, and
they never change how the song sounds in-game. Like markers, they move with
whole-song time inserts and removals, and can't go past the end of the song.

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
