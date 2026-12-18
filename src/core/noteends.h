#pragma once

#include <cstdint>
#include <vector>

#include "core/smf.h"

// Unterminated notes: note-ons nothing ends. mid2agb pairs every note-on
// with the first later note end (note-off, or note-on with velocity 0) of
// the same channel and raw key byte in its chunk, and refuses to build a
// song where one has no partner. The editor keeps such notes as it finds
// them (SongDocument::notesForTrack, the roll's dashed notes); this is the
// one repair rule, shared by MIDI import (silent) and the document's
// "End unterminated notes" edit.
//
// The rule, per chunk and per (channel, raw key) slot — every unterminated
// note-on of a slot sits after the slot's last note end, so they form its
// tail:
//  - each one ends at the next note-on of the slot (chaining: one shared
//    end at song end would stack them into overlapping notes);
//  - the last one ends at the song's end: the last event tick of the song
//    (a loop end marker is an event, so a later loop end counts);
//  - a note that would end up zero-length — it sits at or after the song's
//    end — gets one beat (division ticks) instead;
//  - a note starting before the loop end (the first ']' marker, found as
//    MidiTimeline finds it) never ends past it: it ends at the loop end
//    instead. mid2agb would write a crossing note as TIE with its EOT after
//    the GOTO, unreachable — held forever, stacking every pass. At the loop
//    end tick mid2agb emits note ends ahead of the GOTO whatever the file
//    order, so the end's position among that tick's events doesn't matter.
// Same-tick note-ons of one slot are indistinguishable to the pairing rule
// (any end after both is claimed by both), so they share one end, placed as
// if they were a single note. Ends are velocity-0 note-ons on the note's
// channel and key, the form every editor-written end takes, inserted at the
// tick's canonical position (smfCanonicalInsertIndex: ahead of same-tick
// note-ons) and never after the note-on a chained end chains to, so it is
// claimed by the earlier note, never by the next one — even in a foreign
// file that puts a setup event after that note-on within the tick. Linear in the event count (plus a sort of the unterminated
// note-ons), so hostile files of countless note-ons stay fast.

// How many note-ons in the file have no end, counted exactly as
// notesForTrack pairs (every chunk, all channels, all 256 key bytes).
int countUnterminatedNotes(const SmfFile &smf);

struct NoteEndPlan {
    // Per chunk (sized to smf.tracks): the ends to insert, sorted by tick.
    std::vector<std::vector<SmfEvent>> ends;
    // Parallel to ends: the index (in the chunk as planned) the end must
    // land at or before — a chained end's next note-on, which a file with a
    // setup event after it in the same tick would otherwise put ahead of
    // the end (canonical placement only steps back over trailing note-ons).
    // SIZE_MAX when the end has no such bound.
    std::vector<std::vector<size_t>> limits;
    int notes = 0; // unterminated note-ons the ends give a partner to
};
NoteEndPlan planUnterminatedNoteEnds(const SmfFile &smf);

// Inserts tick-sorted events into the chunk at their canonical positions
// in one linear merge (equal-tick events keep their given order) and grows
// endTick to cover them. limits, when given (parallel to events, indices
// into the chunk as it is now), caps each position: the event lands at or
// before it. Returns the inserted events' indices in the merged list,
// ascending.
std::vector<size_t> insertEventsCanonical(SmfTrack *track, const std::vector<SmfEvent> &events,
                                          const std::vector<size_t> *limits = nullptr);

// The import path: plans and applies the repair. Returns the number of
// notes it ended.
int endUnterminatedNotes(SmfFile *smf);
