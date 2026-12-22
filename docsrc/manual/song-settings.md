# Song Settings

<!-- The midi.cfg flags as friendly controls. One section per setting:
what it does, audible effect, sensible defaults, in-game consequences. -->

## Opening Song Settings

<!-- TODO: Edit → Song Settings; these are per-song and saved with it
(undoable like other edits). -->

## Voicegroup

<!-- TODO: Which instrument bank the song uses; changing it re-voices the
whole song; link to Instruments & Voicegroups. -->

## Reverb

<!-- TODO: The GBA's echo effect; slider range; "game default" vs. song
override behavior; audible examples of low vs. high. -->

## Master volume

<!-- TODO: The song's own volume in-game (distinct from the transport's
listening volume — cross-link the disambiguation in Playing Songs). -->

## Priority

<!-- TODO: What song priority resolves in-game (music vs. fanfares vs. SE
stealing channels); when to raise/lower it. -->

## Key

The key the song starts in, or *None*, and its mode beside it (Ionian, Lydian or
Mixolydian for a major key; Aeolian, Dorian, Phrygian or Locrian for a minor one;
picking a key of the other quality sets the mode back to the plain scale). It's
shown in the [Markers](main-window.md#song-key) row and saved in the song's `.mid`
file, not with the other settings; it never changes how the song sounds in-game. Key changes later
in the song are set from the Markers row.

## Exact gate

<!-- TODO: The exact-note-length flag in plain words: when off, note ends
quantize coarsely (the classic mid2agb behavior); when on, lengths are
preserved exactly. When it matters (staccato, tight rhythms). -->
