#pragma once

#include <QObject>
#include <QString>
#include <QUndoStack>
#include <QVector>
#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "core/noteid.h"
#include "core/ripplescope.h"
#include "core/smf.h"
#include "core/songkey.h"
#include "project/decompproject.h"

class MidiTimeline;

// Pseudo-CC numbers for lanes that aren't controller-backed. DOC_CC_BEND
// matches LANE_CC_BEND in the view model.
constexpr uint8_t DOC_CC_BEND = 0xFF;  // pitch-bend events (0xE)
constexpr uint8_t DOC_CC_TEMPO = 0xFE; // tempo metas; live in SMF track 0 only,
                                       // because mid2agb reads seq events
                                       // (tempo/timesig/loop markers) from the
                                       // first MTrk chunk exclusively
constexpr uint8_t DOC_CC_VOICE = 0xFD; // program changes (0xC): the track's
                                       // voice; value is the voicegroup entry

// Loop markers as mid2agb reads them: a text-type meta (0x01-0x07) whose
// content, truncated to 32 bytes and whitespace-trimmed, is the single
// marker character. Matches MidiTimeline::build.
bool metaIsLoopMarker(const SmfEvent &ev, char marker);

// True for names mid2agb would read as a loop/label command instead of a
// name — it accepts ANY text-type meta (0x01-0x07, Track Name included)
// in the seq chunk whose whole text is one of these.
bool nameIsLoopMarker(const QString &name);

// True for a text-type meta (0x01-0x07) whose text mid2agb or porydaw's
// playback reads as a loop/label command: smfMetaIsMarker's reading, or
// the same vocabulary after MidiTimeline's 32-byte truncation.
bool metaIsLoopCommand(const SmfEvent &ev);
// A song marker event: a Marker meta (0x06) that is not a loop command.
bool metaIsSongMarker(const SmfEvent &ev);
// A song key event (docs/markers/PLAN.md M15): a Key Signature meta (0x59)
// whose payload SongKey::fromMetaPayload reads. Malformed ones (wrong length,
// sf outside -7..7, mi above 1, a third mode byte that is unknown or does not
// fit the quality) are not keys: every key edit leaves them be.
bool metaIsKeySig(const SmfEvent &ev);

// Maps every pre-mutation SMF chunk and engine slot to its post-mutation
// owner (tracksRemapped). A value of -1 means the old owner was deleted or
// stopped being an engine track; the post-mutation counts identify inserted
// owners.
struct TrackRemap {
    std::vector<int> smfTrackMap;    // old chunk -> new chunk
    std::vector<int> engineTrackMap; // old engine slot -> new engine slot
    int newSmfTrackCount = 0;
    int newEngineTrackCount = 0;

    bool isIdentity() const;
};

// A note located in the SMF model: the note-on event plus the event that ends
// it, paired exactly as mid2agb pairs them (first same-channel same-key
// note-off or velocity-0 note-on after the note-on). Indices are valid only
// until the next document mutation; re-resolve after documentChanged().
// noteId is the mutation-stable identity: it survives moves, resizes,
// velocity edits, and undo/redo, so it can re-resolve a note after any of
// them (findNote(NoteId)).
struct DocNote {
    NoteId noteId;
    int engineTrack = -1;
    int smfTrack = -1;
    size_t onIndex = 0;
    size_t endIndex = SIZE_MAX; // SIZE_MAX = unterminated note-on
    uint64_t tick = 0;
    uint32_t duration = 0; // ticks (0 when unterminated)
    uint8_t key = 0;
    uint8_t velocity = 0;
    uint8_t channel = 0;

    bool unterminated() const { return endIndex == SIZE_MAX; }
};

// An automation point (CC value, pitch bend, tempo, or voice change) located
// in the SMF model. Same staleness rule as DocNote.
struct DocLanePoint {
    int smfTrack = -1;
    size_t index = 0;
    uint64_t tick = 0;
    int value = 0; // CC: 0-127; bend: -8192..8191; tempo: BPM; voice: 0-127
};

// A time-signature event (meta 0x58) located in the SMF model. Same
// staleness rule as DocNote.
struct DocTimeSig {
    int smfTrack = -1;
    size_t index = 0;
    uint64_t tick = 0;
    uint8_t numerator = 4;
    uint8_t denomPow2 = 2; // denominator = 1 << denomPow2
};

// A song marker (docs/markers/PLAN.md M1-M3): a MIDI Marker meta (0x06)
// labelling the region that runs from its tick to the next marker's (or the
// song end). Text metas mid2agb or porydaw read as loop/label commands ("[",
// "]", "][", ":") are loop markers, never song markers. Same staleness rule
// as DocNote.
struct DocMarker {
    int smfTrack = -1;
    size_t index = 0;
    uint64_t tick = 0;
    QString text; // the payload as Latin-1, trimmed (never a loop command)
};

// A key change (docs/markers/PLAN.md M15): a Key Signature meta (0x59)
// setting the song key from its tick until the next one. Same staleness
// rule as DocNote.
struct DocKeySig {
    int smfTrack = -1;
    size_t index = 0;
    uint64_t tick = 0;
    SongKey key;
};

// Why a label can't be written as a marker (SongDocument::markerTextError).
enum class MarkerTextError {
    None,
    Empty,       // nothing left after trimming
    TooLong,     // more than SongDocument::kMarkerTextMax characters
    Unprintable, // a control character or one outside Latin-1
    LoopCommand, // mid2agb (or porydaw's playback) would read a loop/label command
};

// The editable song document (SPEC.md §4): a full-fidelity SMF model plus the
// song's midi.cfg properties, with every mutation undoable. The .mid file is
// canonical storage; saving writes it plus (when changed) the song's midi.cfg
// line — nothing else in the project is ever touched.
class SongDocument : public QObject
{
    Q_OBJECT

  public:
    explicit SongDocument(QObject *parent = nullptr);

    bool load(const SongInfo &song, QString *error);
    // A draft (docs/draft-songs/PLAN.md): the same as load, from an
    // in-memory SMF instead of song.midPath, which need not exist yet. The
    // caller passes the path the song will be saved to and hasCfg=false, so
    // the first save() writes the .mid and the song's flags line.
    bool loadDraft(const SmfFile &smf, const SongInfo &song, QString *error);
    // Renames a draft before its commit (the Rename dialog, PLAN step 2):
    // the label and the .mid path the first save() writes. Drafts only — an
    // ordinary song's file and flags line already live under the old name.
    // Changes nothing the song's content depends on, so no revision bump.
    void setDraftIdentity(const QString &label, const QString &midPath);
    // Renames a draft's new voicegroup (the same Rename, PLAN step 3): every
    // cfg that names oldArg as its -G voicegroup — the current one, the
    // saved one, and those the undo history's settings edits restore — names
    // newArg instead. Also used when the commit abandons the voicegroup
    // (the cfg switched away): newArg is then the committed -G, so those
    // settings edits no longer change it. Drafts only; no revision bump, no
    // undo entry.
    void renameDraftVoicegroupArg(const QString &oldArg, const QString &newArg);
    // Whether a settings edit in the undo history (either side, macros
    // included) names arg as its -G voicegroup: an undo or redo could make
    // the song use it again. Read-only.
    bool historyNamesVoicegroupArg(const QString &arg) const;
    bool save(QString *error);

    const QString &midPath() const { return m_midPath; }
    const QString &label() const { return m_label; }
    const SmfFile &smf() const { return m_smf; }
    const SongCfg &cfg() const { return m_cfg; }
    QUndoStack *undoStack() { return &m_undoStack; }
    bool isDirty() const { return !m_locked && !m_undoStack.isClean(); }
    // A locked document is read-only (a song-bundle tab): every mutation
    // funnels through pushCommand, which drops the command unapplied, so
    // nothing changes, nothing is undoable, and it is never dirty. save()
    // refuses. UI gating sits on top of this, never instead of it.
    void setLocked(bool locked) { m_locked = locked; }
    bool isLocked() const { return m_locked; }
    // Bumped once per published mutation (edit, undo, redo, load), so a
    // caller can detect that state resolved earlier — DocNote indices, a
    // pending batch write — may be stale.
    uint64_t revision() const { return m_revision; }

    // The song's clock base for snapping: ticks per mid2agb clock. mid2agb
    // rescales everything to 24 (or 48 with -X) clocks/beat; finer positions
    // are quantized away by the build, so the editor snaps to this grid.
    uint32_t ticksPerClock() const;

    // Engine-track mapping (mirrors MidiTimeline::build).
    int engineTrackCount() const { return int(m_engineToSmf.size()); }
    int smfTrackFor(int engineTrack) const;
    uint8_t channelFor(int engineTrack) const;

    // Tracks this song's music player allocates in-game (DecompProject::
    // trackBudgetFor, set by the owner after load). MPlayStart never starts
    // tracks at or beyond this index, so playback mutes them and the UI
    // marks them; editing is never gated on it. Default 16 = engine ceiling.
    int trackBudget() const { return m_trackBudget; }
    void setTrackBudget(int budget) { m_trackBudget = std::clamp(budget, 0, 16); }

    // Lookups. Results go stale on any mutation.
    std::vector<DocNote> notesForTrack(int engineTrack) const;
    bool findNote(int engineTrack, uint64_t tick, uint8_t key, DocNote *out) const;
    // Re-resolve a note by its mutation-stable identity. False when the id
    // is unassigned or its note no longer exists (or its chunk lost its
    // engine slot).
    bool findNote(NoteId id, DocNote *out) const;
    std::vector<DocLanePoint> lanePoints(int engineTrack, uint8_t cc) const;
    bool findLanePoint(int engineTrack, uint8_t cc, uint64_t tick, DocLanePoint *out) const;
    // Loop markers ('[' / ']' text metas); UINT64_MAX when absent.
    uint64_t loopTick(bool endMarker) const;
    // Time signatures (meta 0x58), sorted by tick. When several share a tick
    // the last one is the one the bar grid honors.
    std::vector<DocTimeSig> timeSigs() const;
    // Song markers (docs/markers/PLAN.md M1-M2), sorted by tick, one per
    // tick: Marker metas (0x06) from any chunk that are not loop commands
    // (metaIsLoopCommand). When several share a tick, the last in chunk and
    // event order is the one shown and renamed; moveMarker and deleteMarker
    // take every one at the tick.
    std::vector<DocMarker> markers() const;
    bool findMarker(uint64_t tick, DocMarker *out) const;
    // Song keys (docs/markers/PLAN.md M15), sorted by tick, one per tick:
    // the valid Key Signature metas (metaIsKeySig) from any chunk; when
    // several share a tick, the last in chunk and event order is the one
    // read and changed. keyAt is the key in force at tick: the latest at
    // or before it, nullopt before the first (or with none: no key).
    std::vector<DocKeySig> keySignatures() const;
    bool findKeySig(uint64_t tick, DocKeySig *out) const;
    std::optional<SongKey> keyAt(uint64_t tick) const;

    // Edits. Each call pushes one undoable command and emits documentChanged.
    void addNote(int engineTrack, uint64_t tick, uint8_t key, uint32_t duration, uint8_t velocity);
    // Batch insert (clipboard paste): all notes land in one undoable command.
    struct NewNote {
        uint64_t tick;
        uint8_t key;
        uint32_t duration;
        uint8_t velocity;
        bool operator==(const NewNote &o) const
        {
            return tick == o.tick && key == o.key && duration == o.duration &&
                   velocity == o.velocity;
        }
        bool operator!=(const NewNote &o) const { return !(*this == o); }
    };
    void addNotes(int engineTrack, const std::vector<NewNote> &notes);
    void deleteNotes(const std::vector<DocNote> &notes);
    // Move by a tick/key delta (note lengths preserved). mergeable marks a
    // keyboard transpose/nudge press: consecutive mergeable moves of the
    // same notes collapse into one undo command that re-lands from the
    // gesture's start, so a neighbor trimmed by a merely-passed-through
    // overlap comes back (only the final resting position trims). A merged
    // press that returns every note to the gesture's start removes the
    // command entirely — dragging away and back leaves no undo entry — but
    // still publishes so views refresh. Mouse gestures stay one command per
    // drag. A move whose clamped result changes nothing pushes nothing.
    void moveNotes(const std::vector<DocNote> &notes, int64_t dTick, int dKey,
                   bool mergeable = false);
    void resizeNotes(const std::vector<DocNote> &notes, int64_t dDuration);
    // Left-edge resize: move the note-on by dTick with the note-off pinned
    // (tick and duration adjust together, at least 1 tick of note remains).
    void resizeNotesLeft(const std::vector<DocNote> &notes, int64_t dTick);
    void setNotesVelocity(const std::vector<DocNote> &notes, uint8_t velocity);
    // Batch velocity write by NoteId, one undo entry, values clamped to
    // 1-127 (a later entry for the same note wins). All-or-nothing: refuses
    // — mutating nothing — when expectedRevision is not the current
    // revision or any id fails to resolve, returning nullopt so the caller
    // re-resolves and retries; otherwise returns the revision the write
    // committed at (unchanged when every note already had its target).
    std::optional<uint64_t> setNotesVelocities(uint64_t expectedRevision,
                                               const std::vector<NoteVelocity> &velocities);
    // Relative velocity change, clamped to 1-127 per note; notes whose
    // clamped result is their current value are skipped (an all-skipped
    // call pushes nothing).
    void nudgeNotesVelocity(const std::vector<DocNote> &notes, int delta);

    void addLanePoint(int engineTrack, uint8_t cc, uint64_t tick, int value);
    // The one tempo range, shared by every tempo read, write, and the
    // transport spinner. The floor is 4, not 1: SMF's tempo meta is a
    // 24-bit microseconds-per-beat field, and 0xFFFFFF us rounds to 4 BPM —
    // anything slower would overflow the field and store a wrong tempo.
    static constexpr int kTempoMin = 4;
    static constexpr int kTempoMax = 999;
    static constexpr int kTempoDefault = 120; // SMF's tempo when a song sets none
    // The song's starting tempo, the transport bar's Tempo spinner: the
    // tempo in effect at tick 0 (the last tick-0 tempo meta in the seq
    // chunk; kTempoDefault when the song sets none). Reads clamp a foreign
    // file's out-of-range meta into kTempoMin-kTempoMax, matching the write
    // clamp. setStartTempo writes a tick-0 tempo meta, replacing any already
    // there (addLanePoint's rule), clamped the same way; a value the song
    // already starts at pushes nothing. Later tempo changes are untouched.
    int startTempo() const;
    void setStartTempo(int bpm);
    // How many tempo metas sit after tick 0 — nonzero means the song's
    // tempo is not a single number, and the start tempo alone does not
    // describe it.
    int tempoChangesAfterStart() const;
    // How many tempo metas sit outside the first chunk. mid2agb reads tempo
    // from the first chunk only, so these never play — in-game or in the app
    // (MidiTimeline mirrors mid2agb). Import moves them into the first chunk
    // (moveTempoMetasToFirstChunk); a nonzero count here means a hand-placed
    // foreign file, surfaced on the transport's tempo warning.
    int tempoMetasOutsideFirstChunk() const;
    // Gesture write (freehand sweep / line ramp): replaces every point of the
    // lane inside [tickBegin, tickEnd] with the given stream, as one undoable
    // command. An empty stream just clears the range; a call with nothing to
    // remove and nothing to write pushes nothing. With DOC_CC_VOICE (a
    // recording take's program changes: the voice row has no drag editing)
    // the track's tick-0 program change is never removed, only replaced by
    // a point the write puts at tick 0 (keepInitialVoiceOps). Every write
    // keeps a track alive (appendTrackKeepAliveOps).
    struct LanePointValue {
        uint64_t tick;
        int value;
    };
    void writeLanePoints(int engineTrack, uint8_t cc, uint64_t tickBegin, uint64_t tickEnd,
                         const std::vector<LanePointValue> &points);
    // Batch lane-point move, one undo entry. Landing on an occupied tick
    // replaces what sits there (addLanePoint's rule), including shadowed
    // same-tick duplicates under a value edit; two moved points converging
    // on one tick resolve last-input-wins. Stale moves (the point no longer
    // matches the document) are dropped, and a batch that changes nothing
    // pushes nothing. engineTrack -1 with DOC_CC_TEMPO targets the tempo
    // lane.
    struct LanePointMove {
        int engineTrack = -1;
        uint8_t cc = 0;
        DocLanePoint point;
        uint64_t newTick = 0;
        int newValue = 0;
    };
    void moveLanePoints(const std::vector<LanePointMove> &moves);
    // Single-point convenience over moveLanePoints for the existing editor.
    void moveLanePoint(int engineTrack, uint8_t cc, const DocLanePoint &point, uint64_t newTick,
                       int newValue);
    void deleteLanePoints(int engineTrack, uint8_t cc, const std::vector<DocLanePoint> &points);

    // Multi-track range edit (time-selection delete/paste): removals and
    // insertions across any mix of tracks and lanes, applied as one undoable
    // command with a single documentChanged emission. Notes/points to remove
    // must be freshly resolved (their indices are read at push time); an
    // engineTrack of -1 targets the tempo lane (DOC_CC_TEMPO only).
    struct RangeEdit {
        std::vector<DocNote> removeNotes;
        std::vector<DocLanePoint> removePoints;
        struct TrackNotes {
            int engineTrack;
            std::vector<NewNote> notes;
        };
        std::vector<TrackNotes> addNotes;
        struct LaneWrite {
            int engineTrack; // -1 = tempo (seq chunk)
            uint8_t cc;
            std::vector<LanePointValue> points; // absolute ticks
        };
        std::vector<LaneWrite> addPoints;

        bool empty() const
        {
            return removeNotes.empty() && removePoints.empty() && addNotes.empty() &&
                   addPoints.empty();
        }
    };
    void applyRangeEdit(const QString &text, const RangeEdit &edit);

    // Time-selection nudge: shift notes and lane points (any mix of tracks
    // and lanes, tempo included) by a tick delta as one undoable command.
    // Events are re-inserted with their exact bytes, so tempo blobs keep
    // their precise microseconds and unterminated notes stay unterminated.
    void moveRange(const std::vector<DocNote> &notes, const std::vector<DocLanePoint> &points,
                   int64_t dTick);
    // Time-selection duplicate: the same events copied to +dTick as one
    // undoable command. Copies land with their exact bytes (fresh note
    // identities); existing notes the copies overlap — the originals
    // included, when |dTick| is shorter than a note — are trimmed the way
    // a draw trims them, since the pairing rule cannot represent a
    // same-key overlap. A copy that would coincide exactly with an
    // existing note (a run of equal notes duplicated by one step) is not
    // written, so that note keeps its identity. Lane points landing on an
    // occupied tick replace the point there (moveRange too). Unterminated
    // notes have no end to copy and are skipped.
    void duplicateRange(const std::vector<DocNote> &notes, const std::vector<DocLanePoint> &points,
                        int64_t dTick);

    // Ripple delete (time-selection "Remove contents"): erases [startTick,
    // endTick) on the scoped streams and closes the gap — everything at or
    // after endTick moves left by the span. Value streams (CC, bend, voice,
    // tempo, time signatures) keep the state the shifted content was
    // authored under: the last in-range point moves to startTick instead of
    // vanishing (unless a point shifts onto that seam from endTick anyway).
    // tracks ripple notes plus every non-note channel event of the track;
    // wholeSong — the all-tracks cut — ignores tracks/lanes and ripples
    // every engine track plus the global rows: tempo, time signatures, song
    // markers and song keys (value streams, as above), loop markers and
    // other metas (moved to the seam, never deleted), and each chunk's
    // end-of-track tick, so the song itself gets shorter. Song markers and
    // keys rescue nothing when the cut reaches the song end (no region runs
    // on past it), and a rescued key equal to the key in force just before
    // the cut is dropped instead (it would restate the key); a key exactly
    // at the cut's end only shifts. One undoable command; returns false
    // when nothing would change.
    using RippleScope = ::RippleScope;
    bool removeTimeRange(uint64_t startTick, uint64_t endTick, const RippleScope &scope);
    // Ripple insert (time-selection "Insert empty space", the insert-space
    // drag): the inverse of removeTimeRange. Opens a gap of `span` ticks at
    // atTick on the scoped streams — everything at or after atTick moves
    // right by the span. Notes travel as pairs keyed on their note-on, so a
    // note starting before the seam keeps its length and stays put. Value
    // streams need no seam rescue: the last point before the gap simply
    // keeps governing it. The one exception is a gap at tick 0: the song's
    // setup events there (voice, CCs, tempo, time signature, metas) stay at
    // tick 0 — they are the initial state, not content — while notes shift.
    // wholeSong shifts every engine track plus the global rows and grows
    // each chunk's end-of-track tick, so the song itself gets longer. One
    // undoable command; returns false when nothing would change.
    bool insertTimeRange(uint64_t atTick, uint64_t span, const RippleScope &scope);
    // insertTimeRange's rule for non-note events, shared with the drag
    // preview so the two can't drift: an event at `tick` shifts when the
    // gap opens at `at` — except the tick-0 setup when the gap opens at 0.
    static bool insertShiftsEvent(uint64_t at, uint64_t tick)
    {
        return tick >= at && !(at == 0 && tick == 0);
    }

    // Raw SMF edits (the MIDI event list view): direct event-level operations
    // on one chunk, indices being current positions in its event vector.
    // Insert places the event at its tick's canonical position (setup events
    // ahead of same-tick notes and note ends ahead of same-tick note-ons,
    // like every other edit); a modify that changes
    // the tick re-inserts so event order stays non-decreasing — re-resolve
    // indices afterwards. No semantic validation happens here: an orphan
    // note-on or a bogus meta is the raw editor's prerogative (the SMF still
    // writes, and the playable projection is built defensively).
    void insertRawEvent(int smfTrack, const SmfEvent &event);
    void modifyRawEvent(int smfTrack, size_t index, const SmfEvent &event);
    void deleteRawEvents(int smfTrack, std::vector<size_t> indices);
    // Reorder within a tick: the event at index ends up at destIndex (its
    // position in the post-move vector). Same-tick order is significant —
    // the file keeps it and mid2agb stable-sorts — so this is the one raw
    // edit that picks position directly. The destination is clamped to
    // rawEventMoveBounds, so a move can never cross a tick boundary or
    // break the canonical intra-tick invariants insert maintains; a move
    // whose clamped destination is the current position is a no-op.
    void moveRawEvent(int smfTrack, size_t index, size_t destIndex);
    // The inclusive [first, last] range moveRawEvent would accept for the
    // event at index: its own tick group, minus positions that would put a
    // setup event after a same-tick note or a note-end after a same-tick
    // note-on (in either direction — the moved event may not cross an
    // event the canonical order pins it against). False when index is out
    // of range.
    bool rawEventMoveBounds(int smfTrack, size_t index, size_t *first, size_t *last) const;
    // Move the chunk's end-of-track marker; clamped so it never precedes the
    // chunk's last event.
    void setTrackEndTick(int smfTrack, uint64_t tick);

    // Note-ons with no end (DocNote::unterminated, every chunk): mid2agb
    // refuses to build a song with any. Cached, refreshed on every load and
    // published mutation, so it is free to read on any repaint.
    int unterminatedNoteCount() const { return m_unterminatedNotes; }
    // Gives every unterminated note an end by the repair rule MIDI import
    // applies (core/noteends.h: chained to the slot's next note-on, else
    // the song's end, never past the loop end, never zero-length), as one
    // undoable command.
    // Returns the number of notes ended; 0 pushes nothing.
    int endUnterminatedNotes();

    // Move or create a loop marker; tick == -1 removes it.
    void setLoopTick(bool endMarker, int64_t tick);

    // Marker edits (docs/markers/PLAN.md M3, M5), one undo entry each; each
    // returns whether it pushed one. Text is trimmed and must pass
    // markerTextError (an existing marker whose text breaks the rules still
    // reads and moves; only new text is checked). setMarker adds a marker
    // in the first chunk, or renames the one already at the tick in place
    // (M2: one per tick); unchanged text pushes nothing. moveMarker
    // relocates every marker at fromTick and refuses a tick another marker
    // holds; deleteMarker removes every marker at the tick.
    // A marker must never change the build. An event past a chunk's
    // end-of-track grows that end, and mid2agb ends each output track (one
    // per chunk and channel with a sounding note) at the later of its own
    // chunk's end and the seq chunk's (MergeEvents). So chunk 0, where
    // setMarker writes, may grow up to markerTickLimit: the earliest such
    // output end over the chunks that produce a track (chunk 0's own end
    // when none does or chunk 0 does). setMarker refuses to add a marker
    // above it (renaming one already there is fine: it grows nothing);
    // moveMarker refuses ticks above the later of the moved marker's own
    // chunk end and markerTickLimit (markerMoveLimit: the lowest such bound
    // over the markers at fromTick, markerTickLimit when there are none).
    static constexpr int kMarkerTextMax = 64;
    uint64_t markerTickLimit() const;
    uint64_t markerMoveLimit(uint64_t fromTick) const;
    static MarkerTextError markerTextError(const QString &text);
    bool setMarker(uint64_t tick, const QString &text);
    bool moveMarker(uint64_t fromTick, uint64_t toTick);
    bool deleteMarker(uint64_t tick);

    // Key edits (docs/markers/PLAN.md M15, M16), one undo entry each; each
    // returns whether it pushed one. setKey changes the key already at the
    // tick in place (its chunk and spot in the tick group kept; the same
    // key pushes nothing) or adds a Key Signature meta in the first chunk,
    // refused past markerTickLimit for the reason markers are (a key must
    // never change the build). deleteKey removes every valid key at the
    // tick; malformed 0x59 metas are never touched.
    bool setKey(uint64_t tick, const SongKey &key);
    bool deleteKey(uint64_t tick);

    // Set the time signature at a tick: modifies the winning 0x58 meta
    // already there (keeping its chunk and metronome bytes), or inserts a
    // new one in the seq chunk, like tempo and loop markers. moveTimeSig
    // relocates every 0x58 at fromTick, overwriting any at toTick;
    // deleteTimeSig removes every 0x58 at the tick.
    void setTimeSig(uint64_t tick, int numerator, int denomPow2);
    void moveTimeSig(uint64_t fromTick, uint64_t toTick);
    void deleteTimeSig(uint64_t tick);

    // Track create/delete. A track needs a channel event to occupy an engine
    // slot (rebuildTrackMap), so a new track is seeded with a program change
    // at tick 0 carrying the given voicegroup entry, in a new MTrk chunk
    // appended on an unused MIDI channel. Returns the new engine track, -1
    // if none is free.
    bool canAddTrack() const;
    int addTrack(int voice);
    // Copy a track onto a fresh engine slot: the channel events on the
    // track's OWN channel land in a new appended chunk on a free MIDI
    // channel (a foreign file's chunk can interleave several channels; the
    // other channels' events belong to other engine tracks and are not
    // copied). Metas are not copied — a duplicated tempo, time signature,
    // or loop marker would double up as a global event. Returns the copy's
    // engine track, -1 when no slot is free.
    int duplicateTrack(int engineTrack);
    // Removes the track's chunk — except chunk 0 (the seq chunk mid2agb
    // reads tempo/timesig/loop from), which only has its channel events
    // stripped; a winning loop marker, time signatures, song markers and
    // song keys inside a removed chunk are moved to chunk 0 so they survive
    // (markers and keys past the post-delete markerTickLimit land on it, or
    // are dropped when one of their kind is already there).
    void deleteTrack(int engineTrack);
    // Fold one track into another, one undo entry: the source's channel
    // events on its OWN channel (duplicateTrack's rule) land in the
    // destination's chunk on the destination's channel — every terminated
    // note and, unless notesOnly, its controllers, pitch bends, aftertouch
    // and voice changes — and the source track is then deleted exactly as
    // deleteTrack does (chunk 0 stripped, any other chunk removed with its
    // seq globals rescued). Landing follows the paste rules: a merged note
    // wins any same-key overlap on the destination (resolveNoteOverlaps),
    // a merged lane point replaces the destination's point on that tick,
    // and the destination keeps its own starting voice (the source's
    // initial program change — every change on its first change's tick,
    // as the header reads it — is that track's identity, not an event to
    // carry). An unterminated or zero-length source note is dropped: in
    // the destination the former would claim a later note's end and the
    // latter would trim a note without sounding. The destination's end
    // tick grows to the source's so the song keeps its length. Returns
    // false when either slot is unmapped or the two are the same track.
    bool mergeTrack(int sourceEngine, int destEngine, bool notesOnly);
    // Reorder: the track lands at the target track's engine slot. The
    // track's chunk moves, events untouched — AGB track order is chunk
    // order — and when the move displaces chunk 0, the seq globals (tempo,
    // time signatures, loop markers, and the song markers and keys with them) migrate
    // to the new first chunk, where mid2agb and the tempo lane read them.
    // Returns true when a command was
    // pushed (false: no-op or unmapped slot).
    bool moveTrack(int engineTrack, int targetEngine);

    // Track display name, exactly as MidiTimeline reads it: the chunk's
    // first unprefixed Track Name meta (0x03; one scoped to a channel by a
    // MIDI Channel Prefix meta 0x20 never counts). Rename modifies the 0x03
    // in place (keeping its tick and position) or inserts it at tick 0; an
    // empty name removes it. Names mid2agb would read as loop/label markers
    // (nameIsLoopMarker) are refused.
    QString trackName(int engineTrack) const;
    void renameTrack(int engineTrack, const QString &name);

    // Undo grouping for callers that issue several edits as one user-level
    // action (a script transaction): every edit pushed between
    // beginEditGroup and the matching endEditGroup lands in one undo entry
    // named text. Groups nest by flattening into the outermost. The macro
    // opens lazily on the group's first push, so a group that pushes
    // nothing leaves the stack untouched — redo list and clean state
    // included. endEditGroup with discard reverts the group's edits; a
    // discarded group leaves no entry and no redo of its own. Returns
    // whether an entry remains (always false for a nested end). Only the
    // outermost group's discard flag matters; a nested discard is
    // remembered until the outermost end.
    void beginEditGroup(const QString &text);
    bool endEditGroup(bool discard = false);
    int editGroupDepth() const { return m_editGroupDepth; }
    // True while a fresh command is being pushed (its redo runs, or
    // moveNotes publishes right after the push). A documentChanged that
    // arrives with this clear came from the undo stack replaying history:
    // an undo/redo, or an edit group's revert.
    bool pushing() const { return m_pushing; }
    // The open edit group has pushed at least once: the QUndoStack macro
    // is open, sitting at undoStack()->command(index()) — applied but not
    // yet counted by index().
    bool editGroupMacroOpen() const { return m_editGroupMacroOpen; }

    void setCfg(const SongCfg &cfg);

    // Pushes a foreign command (a voicegroup voice edit, which lives on
    // this document's stack so song and voicegroup share one undo/save
    // pipeline) onto the undo stack. Every push goes through here so an
    // open edit group can start its macro on the first command — a script
    // transaction then groups and rolls back voice edits like its own.
    void pushCommand(QUndoCommand *command);

    // Playable projection for the audio engine (MidiTimeline::build).
    std::unique_ptr<MidiTimeline> buildTimeline(double sampleRate) const;

  signals:
    // Emitted after every mutation, undo, and redo.
    void documentChanged();
    // Emitted after the track map is rebuilt — before the documentChanged
    // that follows — whenever a mutation, undo, or redo changes chunk or
    // engine-track ownership (add/delete/move/duplicate, or a raw edit that
    // gives a chunk its first channel event or removes its last). Receivers
    // holding per-track or per-chunk state remap it here.
    void tracksRemapped(TrackRemap remap);
    // Emitted while a track-reorder MoveTrack op applies or reverts, before
    // the documentChanged that follows. fromChunk/toChunk are the chunk
    // endpoints. engineMap has 16 entries: engineMap[t] is where the track
    // at engine slot t (pre-move numbering) lands — a contiguous rotation
    // between the endpoints, identity elsewhere. Undo emits the inverse, so
    // receivers holding per-track or per-chunk state remap it here and stay
    // right across undo/redo. The document is mid-mutation when this fires:
    // remap state only, don't read back. Transitional: tracksRemapped above
    // covers every ownership change (moves included); existing receivers
    // migrate there and this signal then goes away.
    void trackMoved(int fromChunk, int toChunk, QVector<int> engineMap);

  private:
    friend class SongEditCommand;
    friend class SongCfgCommand;
    friend class MoveNotesCommand;

    // The part of load/loadDraft after the read: takes over the parsed file
    // and the song's identity, and resets the undo history.
    void adopt(SmfFile smf, const SongInfo &song);

    struct EditOp {
        enum Type {
            InsertEvent,
            RemoveEvent,
            ModifyEvent,
            MoveEvent,   // reorder within a tick group: index -> indexTo
            InsertTrack, // insert trackData as chunk smfTrack
            RemoveTrack, // remove chunk smfTrack (contents recorded on apply)
            SetTrackEnd, // set chunk endTick to event.tick (old recorded on apply)
            MoveTrack,   // move chunk smfTrack so it lands at index smfTrackTo
            InsertEvents // merge tick-sorted `events` into chunk smfTrack at their
                         // canonical positions in one linear pass (indices recorded
                         // on apply, ascending); for batches too big for one
                         // InsertEvent each
        } type;
        int smfTrack = 0;
        int smfTrackTo = 0;      // MoveTrack: the chunk's index after the move
        size_t index = 0;        // Remove/Modify/Move: target; Insert: recorded on apply
        size_t indexTo = 0;      // MoveEvent: the event's index after the move
        SmfEvent event;          // Insert: new event; Modify: new content (same tick)
        SmfEvent oldEvent;       // recorded on apply (Remove/Modify)
        uint64_t oldEndTick = 0; // recorded on apply (Insert past track end)
        // Insert/Modify of a note-on: event.noteId is the moved note's
        // identity, keep it. Otherwise applyOps mints a fresh id on first
        // apply and sets this, so redo replays the same identity.
        bool preservesNoteId = false;
        SmfTrack trackData;           // InsertTrack: content; RemoveTrack: recorded on apply
        std::vector<SmfEvent> events; // InsertEvents: the batch (no note-ons)
        std::vector<size_t> limits;   // InsertEvents: insertEventsCanonical's caps
        std::vector<size_t> indices;  // InsertEvents: recorded on apply
    };
    // What trackRemap diffs against: the chunk count and engine mapping
    // before a command's ops applied.
    struct TrackMapState {
        int smfTrackCount = 0;
        std::vector<int> engineToSmf;
    };

    void applyOps(std::vector<EditOp> &ops);
    void revertOps(std::vector<EditOp> &ops);
    void pushEdit(const QString &text, std::vector<EditOp> ops);
    void rebuildTrackMap();
    TrackMapState trackMapState() const;
    // Identity maps sized to the current document (what an edit that never
    // touches track structure publishes).
    TrackRemap currentTrackRemap() const;
    // The remap a just-applied op list produced: chunk ownership replayed
    // from the ops, engine ownership diffed against the rebuilt map.
    TrackRemap trackRemap(const TrackMapState &before, const std::vector<EditOp> &ops) const;
    // The one place every mutation, undo, and redo reports through: bumps
    // the revision, emits tracksRemapped for a non-identity remap, then
    // documentChanged.
    void publishMutation(TrackRemap remap);
    void mintNoteId(SmfEvent *event);
    void mintUnassignedNoteIds();
    int engineTrackForChunk(int chunk) const; // -1 = no engine slot
    // Lowest MIDI channel no existing engine track uses; -1 when all 16 are
    // taken.
    int freeChannel() const;

    // Builder helpers (operate on current state; see applyOps for index rules).
    SmfEvent makeChannelEvent(uint8_t typeNibble, uint8_t channel, uint64_t tick, uint8_t data0,
                              uint8_t data1) const;
    void appendNoteInsertOps(std::vector<EditOp> &ops, int smfTrack, uint8_t channel, uint64_t tick,
                             uint8_t key, uint32_t duration, uint8_t velocity) const;
    void appendRemoveOps(std::vector<EditOp> &ops, int smfTrack, std::vector<size_t> indices) const;
    // The tick-0 program change a new track is born with (addTrack), also
    // the keep-alive re-seed below.
    void appendVoiceSeedOp(std::vector<EditOp> &ops, int smfTrack, uint8_t channel,
                           int voice) const;
    // deleteTrack's op list (mergeTrack appends it after the destination's
    // edits): chunk 0 is stripped of its channel events, any other chunk
    // is removed with its time signatures and winning loop markers moved
    // to chunk 0 first. Removing a chunk renumbers the ones after it, so
    // callers put every op addressing another chunk BEFORE this list.
    void appendDeleteTrackOps(std::vector<EditOp> &ops, int smfTrack) const;
    // A chunk is an engine track only while it holds a channel event
    // (rebuildTrackMap), so a musical edit that strips the last one would
    // silently delete the track. Appends, for every chunk whose channel
    // events are ALL in `removals` and that no InsertEvent already in `ops`
    // gives a new channel event, a tick-0 program-change re-seed on the
    // track's channel carrying the voice in effect at tick 0 — the track
    // survives, empty. When the only removed channel event IS that seed, the
    // removal is dropped instead (no dirtying no-op command). Call after the
    // removals AND inserts are in `ops`. The raw event-list edits
    // (deleteRawEvents/modifyRawEvent) deliberately bypass this: they are how
    // a track is turned back into a metadata chunk.
    void appendTrackKeepAliveOps(std::vector<EditOp> &ops,
                                 const std::vector<std::vector<size_t>> &removals) const;
    // Range gestures (a time-selection delete/cut/paste, a ripple delete)
    // sweep every lane, the voice lane included, so a range from tick 0
    // would take the track's initial voice with it even when other events
    // (advanced CCs with no lane, say) keep the track alive. Drops the
    // removal of every tick-0 program change on the track's channel from
    // `ops` — unless an InsertEvent in `ops` writes a new tick-0 voice, which
    // replaces it. Call after removals AND inserts are in `ops`, before
    // appendTrackKeepAliveOps. Explicit voice-node deletes (deleteLanePoints)
    // don't go through this: there the user asked for exactly that.
    void keepInitialVoiceOps(std::vector<EditOp> &ops,
                             const std::vector<std::vector<size_t>> &removals) const;
    // Lane points landing (at +dTick) on an occupied tick of their own lane
    // replace the point sitting there — addLanePoint's same-tick rule; only
    // the last same-tick duplicate is audible, so keeping it would leave an
    // inert ghost under the arrival.
    void appendLaneLandingRemovals(const std::vector<DocLanePoint> &points, int64_t dTick,
                                   std::vector<std::vector<size_t>> &removals) const;
    // Same-key overlap resolution for edits that write notes. The pairing
    // rule (every note-on takes the first same-key end after it) cannot
    // represent two overlapping notes on one key — a written note landing
    // over a stationary one would silently re-pair the neighbor's end. So
    // the edited note wins: a stationary same-track same-key note
    // overlapping a written span keeps its head (end trimmed to the span
    // start), keeps its tail (start moved to the span end), or is removed
    // when fully covered — never split. written spans are the notes the
    // edit is inserting; editNotes are the notes it already rewrites
    // (excluded from trimming). Victim indices are appended to removals
    // (per SMF track, for the caller's appendRemoveOps pass) and the
    // trimmed events re-inserted with their exact bytes via trims (the
    // caller appends them after all its removals).
    struct PlannedNote {
        int engineTrack;
        uint8_t key;
        uint64_t tick;
        uint64_t endTick; // exclusive
    };
    void resolveNoteOverlaps(const std::vector<PlannedNote> &written,
                             const std::vector<DocNote> &editNotes,
                             std::vector<std::vector<size_t>> &removals,
                             std::vector<EditOp> &trims) const;
    // moveNotes' op builder, split out so MoveNotesCommand can rebuild the
    // move with an accumulated delta when merging keyboard presses.
    std::vector<EditOp> buildMoveNotesOps(const std::vector<DocNote> &notes, int64_t dTick,
                                          int dKey) const;
    // Replace one event: modify in place when the tick is unchanged (the
    // event keeps its position within its tick group — mid2agb stable-sorts,
    // so same-tick order is significant), else remove + re-insert so ticks
    // stay sorted.
    void appendEventEditOps(std::vector<EditOp> &ops, int smfTrack, size_t index,
                            const SmfEvent &event) const;
    bool laneEventMatches(const SmfEvent &ev, uint8_t cc) const;
    int laneValue(const SmfEvent &ev, uint8_t cc) const;
    SmfEvent makeLaneEvent(uint8_t cc, uint8_t channel, uint64_t tick, int value) const;
    void addLanePoint(const QString &text, int engineTrack, uint8_t cc, uint64_t tick, int value);
    // Locates the loop marker event, mirroring MidiTimeline::build's rule
    // (first matching text meta in track/event order). Returns false if absent.
    bool findLoopMarkerEvent(bool endMarker, int *smfTrack, size_t *index) const;

    SmfFile m_smf;
    SongCfg m_cfg;
    SongCfg m_savedCfg; // as on disk, to detect midi.cfg write-back needs
    QString m_midPath;
    QString m_label;
    QString m_projectRoot;
    bool m_hadCfgLine = false;
    QUndoStack m_undoStack;
    uint64_t m_revision = 0;
    int m_unterminatedNotes = 0;
    bool m_locked = false;
    int m_editGroupDepth = 0;
    bool m_pushing = false;
    bool m_editGroupDiscard = false;
    bool m_editGroupMacroOpen = false;
    QString m_editGroupText;
    // Monotonic across loads (never reset), so a stale NoteId from before a
    // reload can never alias a freshly minted one.
    uint64_t m_nextNoteId = 1;

    std::vector<int> m_engineToSmf;       // engine track -> SMF track
    std::vector<uint8_t> m_engineChannel; // engine track -> MIDI channel
    int m_trackBudget = 16;
};
