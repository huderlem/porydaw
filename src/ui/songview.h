#pragma once

#include <QColor>
#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QRectF>
#include <QSet>
#include <QString>
#include <QWidget>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>

#include "ui/keymap.h"
#include <map>
#include <optional>
#include <utility>
#include <vector>

#include "audio/midiroutes.h"
#include "core/chord.h"
#include "core/miditimeline.h"
#include "core/ripplescope.h"
#include "core/songdocument.h"
#include "core/velocitymodel.h"
#include "ui/cpubudget.h"
#include "ui/songviewmodel.h"
#include "ui/timelinesurface.h"

extern "C" {
#include "voicegroup_loader.h"
}

class EventListView;
class QKeyEvent;
class QMenu;
class QScrollArea;
class QScrollBar;
class QSplitter;
class QStackedWidget;
class QTimer;
class QWheelEvent;
struct CpuProfile;
struct DocNote;
struct DocLanePoint;

namespace songview {
class TimeRuler;
class PianoRoll;
class AutomationArea;
class VelocityLane;
class LaneToggleBar;
class OtherStrip;
class CpuProfileStrip;
class MarkerStrip;
class PlayheadOverlay;
class TrackHeaderPanel;

// Fixed gutter geometry shared by every timeline-aligned child: the track
// header column plus the piano-roll keyboard column. All children put
// timeline tick 0 at the same global x. Exposed for roll interaction checks.
constexpr int kHeaderW = 210;
constexpr int kKeyboardW = 52;
constexpr int kGutterW = kHeaderW + kKeyboardW;
// A recording take's ghost notes (docs/midi-input/PLAN.md step 4): the
// track's fill at the range-duplicate preview's alpha.
constexpr int kRecordingGhostAlpha = 110;
// A punch take's silenced notes (RecordingPreview::silenced): their fill's
// alpha, so they read as "going" under the take's ghosts.
constexpr int kPunchSilencedAlpha = 70;
// Velocity bar handle: with at least this much vertical zoom, or while the
// roll.velocity_drag modifier chord (Ctrl by default, Ableton-style) is
// held, each note shows a thin horizontal bar at its velocity level (bottom
// = 0, top = 127). The bar — grabbable anywhere across the note's width —
// drags the velocity at the threshold zoom; below it, the held shortcut
// starts the same drag from anywhere on the note. The right-click menu
// remains the velocity fallback, and the default key height makes the
// handle available out of the box.
constexpr int kVelHandleMinKeyH = 12;
// Note-name labels: with the View toggle on, each active-track note carries
// its pitch name unless the velocity shortcut is held. The label face is
// fixed, and it hides — never shrinks — whenever its padded height misses
// the row; this floor is only a cheap pre-gate that no padded face ever
// fits under.
constexpr int kNoteNameMinKeyH = 12;
// Auto snap grid: the zoom-adaptive grid shows the finest subdivision from
// the feel's ladder whose cells are at least this wide, so lower values
// mean a busier grid at the same zoom. Exposed so viewcheck derives its
// expectations from the same knob being tuned.
constexpr double kAutoGridMinCellPx = 16.0;
// The velocity bar's rect inside a note rect; painted by the roll at the
// threshold zoom or while the velocity shortcut is held. From
// kVelHandleMinKeyH up, it is also the grab target for velocity drags.
// Exposed for roll interaction checks. The default DPR keeps integer-DIP
// callers compatible while the roll supplies its actual display scale.
inline QRectF velBarRect(const QRectF &noteRect, int velocity, qreal dpr = 1.0)
{
    const qreal pixel = 1.0 / dpr;
    const qreal barH = qRound(noteRect.height() / pixel) >= 20 ? 2 * pixel : pixel;
    const qreal innerH = noteRect.height() - 2 * pixel;
    const qreal y = std::min(noteRect.top() + pixel + (127 - velocity) * (innerH - pixel) / 127.0,
                             noteRect.bottom() - pixel - barH);
    return QRectF(noteRect.left() + pixel, y, std::max(pixel, noteRect.width() - 2 * pixel), barH);
}
// Frame weights for note borders and the selection ring, in physical
// pixels for the given display ratio. Authored in DIPs (border 1, ring
// 1.5) so a display at 100% scale shows the same visual weight a HiDPI
// display does; painting still lands on whole physical pixels so
// fractional scale factors cannot open seams. Exposed so roll checks
// assert the same math the paint code uses.
inline int noteBorderPixels(qreal dpr)
{
    return std::max(1, qRound(dpr));
}
inline int selectionRingPixels(qreal dpr)
{
    return std::max(1, qRound(1.5 * dpr));
}
// One region of the marker strip (docs/markers/PLAN.md M2, M4) as laid out
// at the current zoom and scroll, in the strip's widget coordinates. Paint
// and hit-testing share the layout (SongView::markerBands), so harnesses
// and later decorations read exactly what is drawn.
struct MarkerBand {
    uint64_t tick = 0;    // the marker's tick (the region start)
    uint64_t endTick = 0; // the next marker's tick, or the song end (>= tick)
    qreal x0 = 0.0;       // the region's left edge (device-pixel rounded)
    qreal x1 = 0.0;       // its right edge; the last band's runs on to the strip end
    QString text;         // the marker's full text
    QString label;        // the text as drawn, elided; empty = edge tick only
    QRectF labelRect;     // where label is drawn (empty when label is)
    // A chord marker (M9, M19): the resolved chord, nullopt for a plain
    // label (a numeral with no key in force is one). Chord bands paint in
    // song_view_marker_chord_band with a note glyph (glyphRect, empty when
    // there is no room) before the label.
    std::optional<chord::Chord> chord;
    // The derived text (M17, M19), never stored: a literal chord's numeral
    // in the key in force ("i"), a numeral's chord name ("F"); empty
    // without one (no key, N.C.). label carries it after " \u00B7 " when
    // there is room; it is dropped before the text is elided.
    QString derived;
    QRectF glyphRect;
};
// A key change's chip in the marker strip (docs/markers/PLAN.md M16), laid
// out with the bands (SongView::keyChips): a compact pill at the key's
// tick showing the key's short name, a band label starting under it
// shifts right of it, and a later chip or marker edge clips it.
struct KeyChip {
    uint64_t tick = 0;
    SongKey key;
    QString text;  // "Key: A minor", the tooltip's name for it
    QString label; // the short name as drawn ("Am"), elided; empty = a bare chip
    QRectF rect;   // the chip; empty when off-screen or covered
};
// The marker strip's gutter readout (docs/markers/PLAN.md M16): the key in
// force at SongView::markerPositionTick(), as SongView::markerKeyReadout
// hands it out. text is "Key: A minor", or a shorter form where that does
// not fit ("A minor", "Am"); empty (and rect empty) with no key in force.
// A click on rect opens the key picker on the key signature at tick.
struct KeyReadout {
    QString text;
    QRectF rect;
    uint64_t tick = 0; // the key signature in force
};
// The chord and scale guide on the keyboard column (docs/markers/PLAN.md
// M12, M19), as SongView::chordGuide hands it to the column: pitch-class
// bit masks (bit 0 C .. bit 11 B). Empty when nothing is marked: no chord
// and no key, the View toggle off, or a voice whose keys are not pitches
// (a drum kit, a noise voice or a fixed-pitch sample on the selected
// track).
struct ChordGuide {
    uint16_t chordTones = 0; // the current chord's pitch classes, slash bass included
    int root = -1;           // the chord's root, -1 without chord tones
    int bass = -1;           // its slash bass, -1 for none
    uint16_t scaleTones = 0; // the key in force's scale (natural minor in minor keys)
    int tonic = -1;          // that key's tonic, -1 without a key
    bool empty() const { return chordTones == 0 && scaleTones == 0; }
    bool operator==(const ChordGuide &o) const
    {
        return chordTones == o.chordTones && root == o.root && bass == o.bass &&
               scaleTones == o.scaleTones && tonic == o.tonic;
    }
    bool operator!=(const ChordGuide &o) const { return !(*this == o); }
};
// What the guide paints on one key row: nothing, a scale tone (a small dot
// in the faint ink), a chord tone (a dot) or the chord's root (the dot in
// a ring, or a wide pill where the row is too short for a ring).
enum class ChordGuideMark { None, Scale, Tone, Root };
inline ChordGuideMark chordGuideMark(const ChordGuide &guide, int key)
{
    const int pc = ((key % 12) + 12) % 12;
    if (pc == guide.root && (guide.chordTones >> pc) & 1)
        return ChordGuideMark::Root;
    if ((guide.chordTones >> pc) & 1)
        return ChordGuideMark::Tone;
    if ((guide.scaleTones >> pc) & 1)
        return ChordGuideMark::Scale;
    return ChordGuideMark::None;
}
// Where a mark sits in a key row (roll widget coordinates; row is the
// keyboard column's key rect): near the column's left edge, clear of the
// right-aligned octave labels and the hover chip. dot is the filled mark
// (a pill for a root in a short row); ring the root's ring, empty for no
// ring; both empty when the mark is hidden at this row height (scale marks
// under kChordGuideMinScaleRowH, every mark under kChordGuideMinRowH, both
// in logical pixels so every display scale agrees). Snapped to
// device pixels so the dot's centre is solid ink. Exposed for the checks.
constexpr qreal kChordGuideCenterX = 9.0;
constexpr qreal kChordGuideMinRowH = 3.0;
constexpr qreal kChordGuideMinScaleRowH = 8.0; // logical px, at any display scale
struct ChordGuideShape {
    QRectF dot;
    QRectF ring;
    qreal ringWidth = 1.0; // the ring's pen width (logical)
};
inline ChordGuideShape chordGuideShape(ChordGuideMark mark, const QRectF &row, qreal dpr)
{
    ChordGuideShape shape;
    if (mark == ChordGuideMark::None || row.height() < kChordGuideMinRowH ||
        (mark == ChordGuideMark::Scale && row.height() < kChordGuideMinScaleRowH))
        return shape;
    const qreal rowPx = row.height() * dpr;
    const int stroke = std::max(1, qRound(dpr)); // device pixels
    // The chord dot: about half the row, 2-7 px.
    int dot = std::clamp(int(rowPx * 0.55), 2, std::max(2, qRound(7 * dpr)));
    int width = dot;
    bool ring = false;
    if (mark == ChordGuideMark::Scale) {
        dot = width = std::max(2, dot / 2); // never under 2 device pixels
    } else if (mark == ChordGuideMark::Root) {
        // A ring 2 px out from the dot when it fits the row, else the dot
        // widened by as much: either way the root is the widest mark.
        ring = rowPx >= dot + 4 * stroke + 2;
        if (!ring)
            width = dot + 4 * stroke;
    }
    const qreal cx = std::round(kChordGuideCenterX * dpr);
    const qreal cy = (row.top() + row.height() / 2.0) * dpr;
    const qreal left = std::round(cx - width / 2.0);
    const qreal top = std::round(cy - dot / 2.0);
    shape.dot = QRectF(left / dpr, top / dpr, width / dpr, dot / dpr);
    if (ring) {
        // The pen is centred on the rect: its outer edge 2 strokes out.
        const qreal grow = 1.5 * stroke / dpr;
        shape.ring = shape.dot.adjusted(-grow, -grow, grow, grow);
        shape.ringWidth = stroke / dpr;
    }
    return shape;
}
} // namespace songview

// Song view: time ruler, multi-track piano roll (selected track in full
// color, others ghosted), per-track automation lanes with m4a names, an
// "other events" strip, and track headers with instrument names from the
// loaded voicegroup. Read-only over a MidiTimeline (M1); when a SongDocument
// is attached (M2) the selected track is editable: note draw/move/resize/
// velocity/delete in the roll, point editing in the lanes, loop-marker
// dragging in the ruler. The MidiTimeline and LoadedVoiceGroup must outlive
// the view or be cleared with setSong(nullptr, nullptr) first.
// What a plugin overlay painter gets from the piano roll: the note area
// and the roll's own tick/key ↔ pixel mappings (device-pixel snapped, so an
// overlay lines up with the notes it decorates).
struct RollOverlayGeometry {
    QRect grid; // the note area in roll widget coordinates (keyboard excluded)
    qreal dpr = 1.0;
    std::function<qreal(double tick)> xForTick;
    std::function<double(qreal x)> tickForX;
    std::function<qreal(int key)> keyTop;
    std::function<qreal(int key)> keyBottom;
    std::function<int(qreal y)> keyAtY;
};

// A recording take's live display (docs/midi-input/PLAN.md step 4): what a
// commit at this moment would write, held notes grown to the clock, and the
// spans the take has punched. View-only; the document is untouched until
// the take commits.
struct RecordingPreview {
    // As RecordingTake::toNotes returns them, so a playhead tick moves its
    // result in without a copy.
    using Note = SongDocument::NewNote;
    int track = -1;          // engine track the notes go to
    uint32_t take = 0;       // which take it shows (its capture generation)
    std::vector<Note> notes; // sorted by tick, then key
    // Punched [start, end) tick spans, sorted and merged: the ruler's REC
    // tint. Empty once the take has ended (a commit still pending).
    std::vector<std::pair<uint64_t, uint64_t>> spans;
    // A punch take's silenced [start, end) tick spans, sorted and merged
    // (docs/punch/PLAN.md P9, RecordingTake::silencedTickSpans): the
    // track's own notes starting there are muted while it records, and the
    // roll dims them. Empty for an overdub; once the take has ended, the
    // spans its pending commit replaces (still muted), until it lands.
    std::vector<std::pair<uint64_t, uint64_t>> silenced;
    bool silences(int engineTrack, uint64_t tick) const
    {
        if (engineTrack != track)
            return false;
        for (const auto &[start, end] : silenced)
            if (tick >= start && tick < end)
                return true;
        return false;
    }
    // The take's bend and lane moves: each lane's whole curve as the commit
    // would leave it, and the tick ranges the take rewrites ([begin, end],
    // inclusive, as SongDocument::writeLanePoints takes them), painted as
    // ghosts. Only lanes the take has moved; sorted by cc.
    struct Lane {
        uint8_t cc = 0; // a CC lane (0x01 MOD, 0x07 VOL, ...) or LANE_CC_BEND
        std::vector<LanePoint> points;
        std::vector<std::pair<uint64_t, uint64_t>> ranges;
        bool operator==(const Lane &o) const
        {
            return cc == o.cc && ranges == o.ranges &&
                   std::equal(points.begin(), points.end(), o.points.begin(), o.points.end(),
                              [](const LanePoint &a, const LanePoint &b) {
                                  return a.tick == b.tick && a.value == b.value;
                              });
        }
        bool operator!=(const Lane &o) const { return !(*this == o); }
    };
    std::vector<Lane> lanes;
    const Lane *lane(int engineTrack, uint8_t cc) const
    {
        if (engineTrack != track)
            return nullptr;
        for (const Lane &l : lanes) {
            if (l.cc == cc)
                return &l;
        }
        return nullptr;
    }
    bool empty() const { return notes.empty() && spans.empty() && lanes.empty(); }
};

class SongView : public QWidget
{
    Q_OBJECT

  public:
    explicit SongView(QWidget *parent = nullptr);

    void setSong(const MidiTimeline *timeline, const LoadedVoiceGroup *voicegroup);
    // Timeline swap after a document edit: keeps zoom, scroll, track
    // selection, mute/solo, and re-resolves the note selection.
    void updateSong(const MidiTimeline *timeline);
    void setPlayheadSample(uint64_t samplePos, bool playing);

    // Editing is enabled while a document is attached (may be null).
    void setDocument(SongDocument *document);
    // A strip above the ruler for the owner's notice (the read-only banner
    // of a song-bundle tab, a draft's banner, the unterminated-notes
    // warning). The view takes ownership; banners stack, the latest on
    // top. Deleting a banner removes it.
    void setTopBanner(QWidget *banner);
    SongDocument *document() const { return m_document; }

    // Voicegroup swap after a -G settings change (labels only; may be null
    // while the audio engine frees the old one).
    void setVoicegroup(const LoadedVoiceGroup *voicegroup);

    // Per-song sidecar view state (SPEC §4.4): the cosmetic state worth
    // restoring when the song is reopened. Everything is clamped/validated
    // on apply, so a stale or hand-edited sidecar can't wedge the view.
    struct ViewState {
        bool valid = false;
        double pxPerBeat = 32.0;                        // horizontal zoom (ticks-per-beat neutral)
        double keyHeight = songview::kVelHandleMinKeyH; // vertical roll zoom
        double scrollPx = 0.0;
        double scrollY = 0.0;
        int selectedTrack = 0;
        uint64_t editCursorTick = 0;
        int laneHeight = 48;                             // shared automation row height
        QHash<QString, int> laneHeights;                 // per-row overrides (AutomationArea keys)
        QHash<QString, int> laneRanges;                  // per-lane display max (AutomationArea
                                                         // keys); 0 = auto-fit to the data
        QSet<QString> hiddenLanes;                       // hidden CC lanes (AutomationArea keys)
        bool tempoLane = false;                          // the global tempo row is shown
        QList<int> splitterSizes;                        // roll pane, lanes pane
        std::vector<std::pair<int, uint8_t>> emptyLanes; // (track, cc)
        int gridMinDenom = 0;                            // drawn-grid floor as a note denominator
                                                         // (4/8/16/32); 0 = down to the clock grid
        bool gridTriplet = false;                        // triplet vs straight beat subdivisions
        bool eventList = false;                          // raw MIDI event list instead of the roll
    };
    ViewState viewState() const;
    // Call after setSong (and setDocument); a default-constructed (invalid)
    // state is a no-op.
    void applyViewState(const ViewState &state);

    // User-added automation lanes with no events yet (SPEC §6.1 "addable from
    // the m4a parameter list"). They live in view state — the model derives
    // lanes from events — and survive document rebuilds until the song is
    // swapped; once the lane gets its first point the model carries it.
    void addEmptyLane(int track, uint8_t cc);
    void removeEmptyLane(int track, uint8_t cc);

    // Display max for a CC lane's value axis (0 = auto-fit): the lane
    // menu's "Value range" choice, exposed for the harnesses. View state
    // only — lane values themselves are untouched.
    void setLaneDisplayRange(int track, uint8_t cc, int maxValue);
    // The lane's value axis max as currently drawn (the chosen range, or
    // the auto-fit rung, grown to hold the data); 127 for unzoomable lanes.
    int laneDisplayMax(int track, uint8_t cc) const;

    // Velocity lane: a hidden-by-default pane between the roll and the
    // automation lanes showing the selected track's note velocities. App-wide
    // preference (View menu / view.velocity_lane, default V), like Follow
    // Playhead; the pane's height is per-song view state (the splitter's).
    bool velocityLaneVisible() const;
    void setVelocityLaneVisible(bool visible);

    // The automation lanes' pane. App-wide preference like the velocity
    // lane's (View menu / view.automation_lanes, default A), except it
    // starts shown — the lanes have always been part of the editor. Hiding
    // is view-only: the rows, their heights, and their points are untouched,
    // and per-lane "Hide lane" stays a separate, per-song thing.
    bool automationLanesVisible() const;
    void setAutomationLanesVisible(bool visible);

    // The global Tempo row inside the automation lanes. Hidden by default:
    // a song's tempo is usually one number, which the transport bar's Tempo
    // spinner already shows and edits, so the row only earns its space when
    // the tempo moves mid-song. Per-song view state (sidecar), like the
    // per-lane "Hide lane"; showing it also opens the automation pane so
    // the row actually appears.
    bool tempoLaneVisible() const;
    void setTempoLaneVisible(bool visible);

    // The CPU profile strip under the ruler (docs/cpu-meter/PLAN.md D3): the
    // song's estimated GBA CPU cost per frame along the timeline, as a heat
    // strip coloured against the CPU budget. App-wide preference (View →
    // CPU Profile), mirrored into every tab. The profile is computed by
    // MainWindow's background render; `profiling` marks one in flight (the
    // strip dims what it shows, if anything, until the new one lands).
    bool cpuProfileVisible() const;
    void setCpuProfileVisible(bool visible);
    void setCpuProfile(std::shared_ptr<const CpuProfile> profile, bool profiling);
    const CpuProfile *cpuProfile() const { return m_cpuProfile.get(); }
    bool cpuProfiling() const { return m_cpuProfiling; }
    // Settings → Audio → CPU budget, in cycles per frame: where the
    // strip's ramp turns amber. Repaints only.
    void setCpuBudgetCycles(int32_t cycles);
    int32_t cpuBudgetCycles() const { return m_cpuBudgetCycles; }
    // The strip's hover text at x in the strip's coordinates (the gutter
    // describes the strip; the timeline the frame under x); empty where
    // there is nothing to say.
    QString cpuProfileToolTip(qreal x) const;
    // The strip's colour for a frame of `cycles` (harness and paint).
    QColor cpuProfileColor(int32_t cycles) const;

    // The marker strip under the ruler (docs/markers/PLAN.md M4, M5): the
    // song's Marker metas as labelled regions. App-wide preference (View →
    // Markers, shown by default), mirrored into every tab. markers() is the
    // document's list as of the last setSong/updateSong/setDocument (empty
    // without a document).
    bool markersVisible() const;
    void setMarkersVisible(bool visible);
    const std::vector<DocMarker> &markers() const { return m_markers; }
    // The strip's layout at the current zoom and scroll (see MarkerBand),
    // the dragged marker's live position included.
    std::vector<songview::MarkerBand> markerBands() const;
    // The strip's tooltip for a hover at pos (strip coordinates): a chord
    // band's chord, notes and numeral; a plain band's full label where it
    // is elided.
    QString markerToolTip(QPointF pos) const;
    // The tick the marker strip treats as the song end: the last region
    // runs to it.
    uint64_t markerSongEndTick() const;
    // Opens the strip's inline editor on the marker at tick, or on a new
    // one there (added when the editor commits non-empty text). Shows the
    // strip if hidden and scrolls tick into view. False when the song is
    // not editable.
    // A non-empty prefill replaces the editor's text (selected, so Enter
    // writes it and typing replaces it). Only Return writes it as offered:
    // a focus-out (a click elsewhere, a window switch) or Escape with the
    // prefill untouched writes nothing; an edited prefill commits on
    // focus-out like any typed text.
    bool beginMarkerEdit(uint64_t tick, const QString &prefill = QString());
    // The markers.add_at_cursor command: beginMarkerEdit at the edit cursor.
    void addMarkerAtEditCursor();
    // M13, the markers.add_from_selection command and the note menu's "Add
    // marker from selection…": beginMarkerEdit at the earliest selected
    // note's start (exactly), prefilled with the chord the selected notes
    // spell (chord::detectChord, spelled in the key in force there), else
    // empty. On a track whose voice there is unpitched (see trackPitchedAt)
    // nothing is detected. A marker already at that tick opens for rename;
    // with none there, a start past markerTickLimit is refused with a status
    // message. False with no selection, a refusal or a song not editable.
    bool addMarkerFromSelection();
    // The chord the selected notes spell, as addMarkerFromSelection
    // prefills it ("" for none), and the tick it would use.
    QString selectionChordName(uint64_t *tick = nullptr) const;
    // Whether the track's voice at tick plays its keys as pitches: not a
    // drum kit (voice_keysplit_all), a noise voice or a fixed-pitch sample
    // (voice_directsound_no_resample). True when unknown.
    bool trackPitchedAt(int track, uint64_t tick) const;
    // Writes a marker label typed into the strip (setMarker), announcing
    // why when the text is refused. True when the text was accepted (even
    // if unchanged); an empty label is a no-op.
    bool commitMarkerText(uint64_t tick, const QString &text);
    // The status line's explanation for a refused label.
    static QString markerTextErrorMessage(MarkerTextError error, const QString &text);
    // The strip's "Select region": the time selection over the marker's
    // region [tick, end).
    void selectMarkerRegion(uint64_t tick);
    // A click on the marker at tick's band (docs/markers/PLAN.md M6): the
    // edit cursor goes to the region start (seeking playback when it runs,
    // like a ruler click). The view does not scroll: the click points at
    // something already on screen. The one place a band click acts, for
    // later per-click behaviour to hang off.
    void markerRegionClicked(uint64_t tick);
    // The markers.previous / markers.next commands (M6): the edit cursor to
    // the nearest marker before / after markerPositionTick(), scrolled into view
    // while stopped. Previous from inside a region lands on its start first
    // (while playing, within a beat of a marker counts as on it, so
    // repeated presses step back, except past the first marker); no wrap.
    // False (and a status message) when there is no marker that way.
    bool goToPreviousMarker();
    bool goToNextMarker();
    // M7: the marker whose region holds markerPositionTick() (the playhead
    // while playing, the edit cursor otherwise), or null: before the first marker,
    // past the song end, no markers. Points into markers(); valid until
    // currentMarkerChanged or the next marker refresh. The strip highlights
    // its band.
    const DocMarker *currentMarker() const;
    // The tick markers treat as "now": the edit cursor while stopped; while
    // playing the playhead, counted as on a tick once it reaches the sample
    // that tick maps to (the truncated playheadTick can sit a hair under a
    // marker a seek just landed on).
    uint64_t markerPositionTick() const;

    // Song keys (docs/markers/PLAN.md M15, M16): the document's key changes
    // as of the last refresh (with markers()), empty without a document.
    // keyAt is the key in force at tick (nullopt before the first key or
    // with none); currentKey the key in force at markerPositionTick(),
    // announced by currentKeyChanged. keyChips is the strip's chip layout
    // (see KeyChip).
    const std::vector<DocKeySig> &keySignatures() const { return m_keys; }
    std::optional<SongKey> keyAt(uint64_t tick) const;
    std::optional<SongKey> currentKey() const { return m_currentKey; }
    std::vector<songview::KeyChip> keyChips() const;
    // The strip's gutter readout of currentKey() (see KeyReadout).
    songview::KeyReadout markerKeyReadout() const;
    // The strip's "Set key here…" / "Change key…": the key picker for the
    // key at tick (a new one there: preset to the key in force, else C
    // major), its choice written with SongDocument::setKey. False when the
    // song is not editable, the picker is cancelled, or nothing changed (a
    // new key equal to the key already in force counts as no change); a
    // new key past the song end is refused with a status message.
    bool editKeyAt(uint64_t tick);

    // Chord markers (docs/markers/PLAN.md M9, M17-M19): a marker whose label
    // parses as a chord symbol, or as a Roman numeral where a key is in
    // force (chord::parseLabel with keyAt(tick)). markerChord is the marker
    // at tick's resolved chord (nullopt: no marker there, or a plain
    // label); currentChord the current marker's (M7), announced by
    // currentChordChanged when its value changes (another region, a rename,
    // or a key change re-resolving a numeral).
    std::optional<chord::Chord> markerChord(uint64_t tick) const;
    std::optional<chord::Chord> currentChord() const { return m_currentChord; }
    // M12, M19: the chord and scale guide the keyboard column marks: the
    // current chord's tones and the key in force's scale (see ChordGuide).
    // Recomputed with currentChord / currentKey, on a track switch, a
    // voicegroup swap and the toggle; announced by chordGuideChanged, and
    // only then is the keyboard column repainted (playhead frames inside
    // one region repaint nothing). View → Chord Guide (app-wide, mirrored
    // into every tab) turns it off; on by default. Independent of the
    // marker strip's visibility: it follows the markers, not the strip.
    songview::ChordGuide chordGuide() const { return m_chordGuide; }
    void setChordGuideEnabled(bool on);
    bool chordGuideEnabled() const { return m_chordGuideOn; }
    // M10: a click on a chord band plays the chord (auditionChordMarker).
    // App-wide preference (Settings → Audio), mirrored into every tab; on
    // by default.
    void setChordAuditionEnabled(bool on);
    bool chordAuditionEnabled() const { return m_chordAuditionOn; }
    // M11: how many notes a chord audition may sound at once on a
    // DirectSound voice, the engine's PCM channel count (Settings → Audio
    // polyphony), clamped to 1..chord::kMaxVoicingNotes. Past it the
    // voicing sheds tones (chord::voicing); a CGB arpeggio is unaffected.
    void setChordAuditionMaxNotes(int notes);
    int chordAuditionMaxNotes() const { return m_chordAudMaxNotes; }
    // Harness only: stops the chord audition's clock (which decides
    // whether a previous audition's note still sounds) at ms; negative
    // runs it again.
    void setChordAuditionClockForTest(qint64 ms) { m_chordAudClockForTest = ms; }
    // Plays the chord marker at tick (M10, M11) on the selected track's
    // voice at a fixed VOL 100 (the song's master volume still applied:
    // never the track's VOL automation, so a chord in a fade is heard; below
    // 127 for mixer headroom) and centred (never the track's PAN), for about
    // a beat (0.4-1.2 s) through
    // auditionNoteTimed, cutting a chord audition still sounding (only its
    // notes not yet run out get an early release). A voice
    // that sounds one note at a time (a CGB channel) gets a fast upward
    // arpeggio instead, timed here. Nothing for a plain label, N.C., an
    // unused selected track, while a take records here (count-in
    // included), or with the preference off. True when it played.
    bool auditionChordMarker(uint64_t tick);
    // Stops a running chord arpeggio (no more notes start; sounding ones
    // run out on their own).
    void cancelChordAudition();
    // Whether a recording take (punch or overdub, its count-in included)
    // is latched here (setPunchLatch / setOverdubLatch).
    bool recordingTake() const
    {
        return m_overdubLatch || m_punchLatch.second > m_punchLatch.first;
    }

    // Raw MIDI event list: an alternative to the piano roll in the same
    // screen space (the ruler, headers, and automation lanes stay). Per-song
    // view state; toggled from the View menu.
    bool eventListVisible() const;
    void setEventListVisible(bool visible);

    // --- shared state for the child widgets ---
    const MidiTimeline *timeline() const { return m_timeline; }
    const SongViewModel &model() const { return m_model; }
    const LoadedVoiceGroup *voicegroup() const { return m_voicegroup; }
    songview::TimelineSurfaces timelineSurfaces() noexcept;

    qreal contentX(double tick) const { return qreal(tick * m_pxPerTick - m_scrollX); }
    double tickAtContentX(qreal x) const { return (double(x) + m_scrollX) / m_pxPerTick; }
    // Camera dead space before tick 0: the horizontal scroll floor is
    // -leadPadPx(), so the song start can rest inside the viewport instead
    // of pinned to its left edge (zooming near the start clamps here, which
    // keeps tick 0 on screen).
    double leadPadPx() const;
    qreal displayX(double tick, qreal origin, qreal dpr) const;
    double pxPerTick() const { return m_pxPerTick; }
    double pxPerBeat() const;
    double scrollY() const { return m_scrollY; }
    double keyHeight() const { return m_keyHeight; }
    double playheadTick() const { return m_playheadTick; }

    // Edit cursor (Reaper-style): placed by clicking the ruler or empty
    // roll space (with a document, dragging or double-clicking there draws
    // a note instead), distinct from the moving playback cursor. Playback
    // starts here, and paste anchors here.
    uint64_t editCursorTick() const { return m_editCursorTick; }
    // The tick the view is "at" for readouts that follow the song rather
    // than a note: the playhead while playing, the edit cursor otherwise.
    uint64_t displayTick() const;
    // Visual placement only (ruler drag preview); commit emits
    // editCursorMoved so playback can follow.
    void setEditCursorTick(uint64_t tick);
    void commitEditCursor(uint64_t tick);
    // Transport "go to start": edit cursor to tick 0 and scroll home.
    void goToStart();

    int selectedTrack() const { return m_selectedTrack; }
    void selectTrack(int track);
    // The recording take's ghost notes and REC ruler tint, fed by the main
    // window once per playhead tick while recording. Repaints only what
    // changed; never scrolls. clearRecordingPreview drops it (the take
    // committed or was dropped); a new song clears it too.
    void setRecordingPreview(RecordingPreview preview);
    void clearRecordingPreview() { setRecordingPreview({}); }
    const RecordingPreview &recordingPreview() const { return m_recordingPreview; }
    // Where the preview's note sits in the piano roll and where its span
    // sits in the ruler, in those widgets' coordinates (harness probes).
    QRectF recordingPreviewNoteRect(const RecordingPreview::Note &note) const;
    QRectF recordingPreviewSpanRect(const std::pair<uint64_t, uint64_t> &span) const;
    // Where (tick, value) sits on the take's track's cc row, in the
    // automation area's coordinates; nullopt while that row isn't shown.
    // DOC_CC_VOICE: a voice change's chip line at tick, near its top (the
    // value is ignored).
    std::optional<QPointF> recordingPreviewLanePoint(uint8_t cc, uint64_t tick, int value) const;
    // The same on any track's row (harness probes).
    std::optional<QPointF> lanePoint(int track, uint8_t cc, uint64_t tick, int value) const;
    // The gutter menu's MIDI section on a routable lane's row
    // (docs/midi-controls/PLAN.md step 6), fed by the main window: whether
    // a keyboard is connected (no keyboard, no section), the routes and
    // the lane being learned (a document CC, or MidiRoutes::kNone).
    struct MidiControls {
        bool keyboard = false;
        MidiRoutes routes;
        int learning = MidiRoutes::kNone;
    };
    // A lane learning shows it in its gutter (a pulsing dot and what to do
    // in place of the caption), so the change repaints the gutters.
    void setMidiControls(const MidiControls &controls);
    const MidiControls &midiControls() const { return m_midiControls; }
    // Learn routed cc to lane: its gutter says so for a few seconds.
    void showMidiLearned(int lane, int cc);
    static constexpr int kMidiLearnedMs = 3000;
    static constexpr int kMidiLearnPulseMs = 500;
    // Keys held on a MIDI keyboard, lit on the roll's keyboard column like
    // a mouse-held key (bit k of lo for keys 0-63, of hi for 64-127).
    void setLiveHeldKeys(uint64_t lo, uint64_t hi);
    uint64_t liveHeldKeysLo() const { return m_liveHeldKeys[0]; }
    uint64_t liveHeldKeysHi() const { return m_liveHeldKeys[1]; }
    // Reveal a polyphony-overflow event's note: select its track, select the
    // last note on (track, key) starting at or before tick — the lost note (a
    // dropped note starts exactly there, a stolen one spans it, a cut tail
    // ended just before) — and scroll the key into view. Returns whether a
    // note was found and selected (the track selection sticks either way).
    bool revealNote(int track, uint8_t key, uint64_t tick);
    // Multi-track scope for time-range operations: the selected track plus
    // any Ctrl/Shift-clicked header rows (always contains the selected
    // track, intersected with used tracks).
    uint32_t trackSelectionMask() const;
    // Header-row click with modifiers: plain = select (collapses the multi-
    // selection), Ctrl = toggle the track in the scope, Shift = contiguous
    // range from the selected track.
    void trackHeaderClicked(int track, Qt::KeyboardModifiers modifiers);
    bool trackMuted(int track) const { return m_muteMask & (1u << track); }
    bool trackSoloed(int track) const { return m_soloMask & (1u << track); }
    // Full masks, for re-applying to the audio engine on a tab switch.
    uint32_t muteMask() const { return m_muteMask; }
    uint32_t soloMask() const { return m_soloMask; }
    void setTrackMute(int track, bool on);
    void setTrackSolo(int track, bool on);
    // Keyboard face of the header buttons, over the multi-track scope:
    // mixed state resolves toward on (mute/solo everything in the scope),
    // a second press turns it back off.
    void toggleMuteOnSelectedTracks();
    void toggleSoloOnSelectedTracks();

    static QColor trackColor(int track);
    static QColor noteColor(int track, int velocity);
    // Velocity-hue display mode (View menu, app-wide): the active track's
    // note fills take their hue from velocity — purple (1) sweeping the long
    // way around the wheel to red (127) — instead of the track identity.
    // Ghost notes and every other identity-colored surface are unchanged.
    static QColor velocityNoteColor(int velocity);
    bool velocityColorMode() const { return m_velocityColorMode; }
    void setVelocityColorMode(bool on);
    // Note-name display mode (View menu, app-wide): from kNoteNameMinKeyH of
    // vertical zoom up, each visible active-track note independently carries
    // its pitch name when its face fits the complete name plus two trailing
    // spaces. Ghost notes are never labeled.
    bool noteNameMode() const { return m_noteNameMode; }
    void setNoteNameMode(bool on);
    // App-wide Follow Playhead toggle (transport bar / View menu): off, the
    // playback follow-scroll — the roll's and the event list's — is
    // suppressed and the camera stays where the user put it.
    void setFollowPlayhead(bool on);
    // The active-track note fill under the current display mode.
    QColor noteFillColor(int track, int velocity) const;
    // The velocity a velocity-lane gesture is currently holding a note at,
    // if one is: the roll draws its notes at the value the lane's release
    // will write, so a lane edit recolors (and relabels) the roll live.
    std::optional<uint8_t> velocityLanePreview(const ViewNote &note) const;
    // A lane preview moved (or ended): the roll reads those previews too.
    void velocityPreviewChanged();
    // The mirror of velocityLanePreview: the velocity a roll velocity drag
    // is currently holding a note at, so the lane's node rides the drag
    // instead of sitting at the stored value until the release commits.
    std::optional<uint8_t> rollVelocityPreview(const ViewNote &note) const;
    // A roll velocity drag moved (or ended): the lane reads those previews.
    void rollVelocityPreviewChanged();
    // The track's program at a tick: the last voice change at or before
    // it. Before the first change it stays firstProgram (which is what
    // primes the engine), -1 if the track has none. The one statement of
    // "voice in effect", shared by the header label and the lanes' voice
    // hover so they can never disagree on screen.
    int programAtTick(int track, uint64_t tick) const;
    // programAtTick at the display position — the playhead while playing,
    // the edit cursor otherwise — so the header label follows the song's
    // voice changes.
    int currentProgram(int track) const;
    // The selected track's voice at a tick, resolved through the loaded
    // voicegroup, with the track volume and pan in force there and the tick
    // where any of them next changes (UINT64_MAX past the last change). The
    // velocity lane needs all of it: on a CGB channel the voice, the volume
    // and the pan together decide what loudness levels exist, and endTick says
    // how far across the plot that one set of level lines reaches.
    struct VoiceContext {
        const ToneData *voice = nullptr;
        int program = -1;
        uint64_t endTick = UINT64_MAX;
        // The compiled VOL byte: the track's own volume with the song's
        // master volume already folded in (m4aEffectiveTrackVolume).
        uint8_t trackVolume = uint8_t(kM4aMaxVolume);
        // The PAN in engine units (-64..63): the CC10 byte less 64.
        int8_t trackPan = 0;
    };
    VoiceContext voiceContext(uint64_t tick) const;
    // The compiled VOL byte in force on a track at a tick: its CC7 automation
    // (127 before the first point, as mid2agb primes it) with the song's
    // master volume folded in. When nextChangeTick is given it is lowered to
    // the next VOL point past the tick, if that comes first.
    uint8_t trackVolumeAt(int track, uint64_t tick, uint64_t *nextChangeTick = nullptr) const;
    // The same lookup without the master volume folded in: the raw VOL byte
    // the track's CC7 automation puts in force at the tick. Auditions want
    // this one — the engine applies the master volume itself.
    int trackRawVolumeAt(int track, uint64_t tick, uint64_t *nextChangeTick = nullptr) const;
    // The PAN in force on a track at a tick, in engine units (-64..63): its
    // CC10 automation less 64, centered before the first point as mid2agb
    // primes it. When nextChangeTick is given it is lowered to the next PAN
    // point past the tick, if that comes first.
    int8_t trackPanAt(int track, uint64_t tick, uint64_t *nextChangeTick = nullptr) const;
    // The VOL byte an audition aimed at atTick should sound at, or -1 for
    // "whatever the engine's track holds" (kAuditionAtCursor, or no song).
    int auditionVolume(int track, uint64_t atTick) const
    {
        if (atTick == kAuditionAtCursor || track < 0 || track >= 16)
            return -1;
        return trackRawVolumeAt(track, atTick);
    }
    // The PAN an audition aimed at atTick should sound at, or the engine's
    // no-override sentinel for "whatever the engine's track holds".
    int auditionPan(int track, uint64_t atTick) const
    {
        if (atTick == kAuditionAtCursor || track < 0 || track >= 16)
            return M4A_AUDITION_PAN_NONE;
        return trackPanAt(track, atTick);
    }
    QString instrumentLabel(int track) const; // "042 name (type)" from the voicegroup
    // instrumentLabel's text for the voice in effect at tick, not at the
    // display position (the Virtual Keyboard follows the edit cursor).
    QString instrumentLabelAt(int track, uint64_t tick) const;
    QString voiceShortName(uint8_t program) const;
    QString voiceLabel(uint8_t program) const; // "042 name", the marker/header format

    // Jump-from-context: surface the program in the voicegroup dock (the
    // main window raises it and selects the slot via revealVoiceRequested).
    // revealTrackVoice resolves the track's program at the display position
    // (what currentProgram shows in the header) first. Entry points: the
    // header row's voice line and context menu, and the event list's
    // program-change rows.
    void revealVoice(int program);
    void revealTrackVoice(int track);
    // Every program the song references: each track's first program plus
    // all voice changes. Feeds the dock's used-row highlighting.
    QSet<int> usedVoices() const;

    // Modal voicegroup-entry picker with press-and-hold audition. Returns
    // false on cancel; otherwise *outVoice is the chosen entry (0-127).
    bool pickVoice(const QString &title, int initialVoice, int *outVoice);
    // Modal destination picker for mergeTrack. Returns false on cancel;
    // otherwise *outDest is the chosen engine track and *outNotesOnly says
    // whether only notes carry over.
    bool askMergeTrack(int source, int *outDest, bool *outNotesOnly);
    // Engine slot `track` is about to disappear (delete/merge): move the
    // per-track view state (mute/solo masks, empty lanes, selection) down
    // over it and collapse the track-addressed scope and time selection.
    void shiftViewStateOverRemovedTrack(int track);
    // Track-header entry point: re-pick the voice governing the track (its
    // first program change), inserting one at tick 0 if the track has none.
    void editTrackVoice(int track);

    // Track create/duplicate/delete (header-panel entry points; all undoable
    // through the document). addTrack picks the new track's voice first, then
    // selects the created track; duplicateTrack selects the copy (a fresh
    // slot, so no per-track view state moves); deleteTrack shifts the view's
    // per-track state (mute/solo, empty lanes, selection) over the removed
    // engine slot; moveTrack (header-row drag; the track's chunk moves —
    // AGB track order is chunk order) rotates that state along with the
    // reordered engine slots — in onTrackMoved, off the document's
    // trackMoved signal, so undo/redo rotate it back too.
    void addTrack();
    void duplicateTrack(int track);
    void deleteTrack(int track);
    // Merge: a modal dialog (destination track, all events or notes only)
    // then SongDocument::mergeTrack; the source slot vanishes, so the
    // per-track view state shifts as for deleteTrack and the destination
    // is selected under its new number.
    void mergeTrack(int track);
    void moveTrack(int from, int to);
    // Inline rename: opens a line editor on the track's header row
    // (double-click and the context menu land here). commitTrackRename
    // applies the typed name — queued, since the edit rebuilds the header
    // panel out from under the editor's own signal — and refuses names
    // mid2agb would read as loop/label markers, with a status message.
    void renameTrack(int track);
    void commitTrackRename(int track, const QString &name);
    // Focus the current editing surface (roll or event list), e.g. after an
    // inline editor closes.
    void focusContent();

    // Bar/beat grid over [tickBegin, tickEnd): calls fn(tick, isBarStart,
    // barNumber, beatNumber) for every beat, honoring the song's time
    // signature changes.
    void forEachGridLine(uint64_t tickBegin, uint64_t tickEnd,
                         const std::function<void(uint64_t, bool, int, int)> &fn) const;

    // --- editing support for the child widgets ---
    // Grid feel and floor (the ruler's grid controls): the zoom-adaptive
    // grid subdivides beats by powers of two (straight) or by threes
    // (triplet), and the minimum subdivision — a note denominator, quarter =
    // one beat — stops the DRAWN grid from refining past the note value the
    // user cares about (display only; snapping still steps one rung finer).
    // 0 keeps the default clock-grid floor. Per-song view state.
    enum class GridFeel { Straight, Triplet };
    GridFeel gridFeel() const { return m_gridFeel; }
    void setGridFeel(GridFeel feel);
    int gridMinDenom() const { return m_gridMinDenom; }
    void setGridMinDenom(int denom); // 4/8/16/32; anything else means 0

    // Time-signature segment governing a tick. The grid — beats, snap
    // positions, sub-beat lines — restarts at every signature change and
    // scales the beat by the signature's denominator, exactly like
    // forEachGridLine; a signature placed mid-measure must still leave the
    // drawn lines snappable.
    struct GridSeg {
        uint64_t start = 0;         // governing signature's tick (0 = song start)
        uint64_t next = UINT64_MAX; // next signature's tick; the grid restarts there
        uint64_t beatTicks = 24;    // denominator-scaled beat length in ticks
    };
    GridSeg gridSegAt(uint64_t tick) const;

    // Visible grid in ticks at a position: the drawn subdivision of the
    // governing segment's beat at the current feel, floored at the minimum
    // subdivision (1/4 = one beat of that signature) and never finer than
    // the song's mid2agb clock base.
    uint64_t gridTicksAt(uint64_t tick) const;
    // Snap grid in ticks at a position: one feel-ladder step finer than the
    // visible grid, so edits can land halfway between drawn lines (thirds
    // stepping from beats in triplet feel). The minimum subdivision is a
    // display floor only — snapping steps past it — but the clock base
    // still bounds it, and it always divides the visible grid.
    uint64_t snapTicksAt(uint64_t tick) const;
    // Fine placement (Alt-drag in the lanes): the mid2agb clock grid — the
    // document's real resolution — regardless of the zoom-dependent grid.
    uint64_t fineGridTicks() const;
    // Nearest / previous snap-grid position, anchored at the governing
    // time-signature segment (fine snap stays on the absolute clock grid).
    uint64_t snapTick(double tick, bool fine = false) const;
    uint64_t snapTickDown(double tick) const;
    uint64_t snapTickUp(double tick) const;

    // Note selection on the selected track, identified by (startTick, key) so
    // it survives document rebuilds. Distinct from the document's ::NoteId
    // (core/noteid.h) — named apart so an unqualified mention can never
    // silently bind to the wrong identity type.
    struct NoteKey {
        uint32_t tick;
        uint8_t key;
        bool operator==(const NoteKey &other) const
        {
            return tick == other.tick && key == other.key;
        }
    };
    const std::vector<NoteKey> &selection() const { return m_selection; }
    bool isSelected(const ViewNote &note) const;
    void setSelection(std::vector<NoteKey> ids);
    void clearSelection();

    // Time-range selection: a half-open [startTick, endTick) span with a
    // scope — the header-selected tracks (ruler sweep and Shift+right-drag
    // in the roll behave identically; the scope resolves LIVE from
    // trackSelectionMask(), so Ctrl/Shift-clicking headers re-scopes an
    // active selection) or individual automation lanes (right-drag in the
    // lanes area). Mutually exclusive with the note selection; survives
    // document rebuilds (it is tick-addressed) and plain track switches (a
    // track scope re-scopes to the new track; docs/punch/PLAN.md P11: sweep
    // the ruler, then pick the track to punch-record into), cleared on song
    // swap. A lane scope naming a track's rows goes with a track switch:
    // they are the old track's (one on the tempo row alone stays).
    // timeSelectionChanged follows it.
    struct TimeSelection {
        enum Scope { Tracks, Lanes };
        uint64_t startTick = 0;
        uint64_t endTick = 0; // <= startTick means no selection
        Scope scope = Tracks;
        std::vector<std::pair<int, uint8_t>> lanes; // Scope::Lanes: (track, cc);
                                                    // track -1 = the tempo row
        bool active() const { return endTick > startTick; }
    };
    const TimeSelection &timeSelection() const { return m_timeSel; }
    void setTimeSelection(const TimeSelection &sel);
    void clearTimeSelection();
    bool timeSelectionCoversTrack(int track) const;
    // Punch recording's ruler tint (docs/punch/PLAN.md P2), in the record
    // colour. While a punch take records into this view it is the take's
    // latched range (setPunchLatch; a later selection change or Punch
    // toggle moves nothing); while an overdub take records here, nothing
    // (setOverdubLatch: Punch turned on mid-take doesn't make it one);
    // otherwise, with punch mode on, the time selection's span. Fed by the
    // main window; clearPunchLatch ends either latch. punchRange() is
    // {0, 0} when nothing is tinted.
    void setPunchMode(bool on);
    bool punchMode() const { return m_punchMode; }
    void setPunchLatch(uint64_t in, uint64_t out);
    void setOverdubLatch();
    void clearPunchLatch();
    std::pair<uint64_t, uint64_t> punchRange() const;
    // Where the ruler paints it, in the ruler's coordinates (harness probe).
    QRectF punchRangeRect() const;
    // Whether a lanes-area row (identified as the lane scope encodes it) is
    // inside the selection; track scopes cover a track's CC/voice rows but
    // never the global tempo row.
    bool timeSelectionCoversRow(int track, uint8_t cc) const;
    // "Time selection: 8 beats · 3 tracks" status-bar line; children call it
    // when a selection gesture commits.
    void announceTimeSelection();

    // Range operations on the time selection. Copy captures notes plus every
    // editable lane (including voice changes) of the scoped tracks — or just
    // the scoped lanes — with ticks relative to the range start. Paste
    // anchors at the edit cursor and REPLACES the covered span: pasted
    // "silence" clears, and a single-source-track clip retargets to the
    // selected track. All one undoable command each.
    void copyTimeSelection();
    void deleteTimeSelection();
    // "Remove contents": ripple delete — the selected span vanishes and
    // everything after it shifts left to close the gap. Selecting every
    // track cuts the whole song (tempo, time signatures, loop markers and
    // track ends ripple too); a partial scope shifts only its own tracks or
    // lanes so the rest of the song keeps its alignment.
    void removeTimeSelectionContents();
    // "Insert empty space": ripple insert — a gap the size of the selection
    // opens at its start and everything after it shifts right (the mirror
    // of removeTimeSelectionContents, same scope rules). The band stays,
    // now framing the empty space.
    void insertTimeSelectionSpace();
    void pasteRangeAtEditCursor();
    // The roll's note selection resolved to document notes (keys that no
    // longer match a note are skipped). Results go stale on any mutation.
    std::vector<DocNote> resolveSelection() const;
    // Ctrl+Up/Down (Shift: octave) on the note selection. Transposes keep
    // intervals: if any selected note would clamp at the key range, the
    // whole move is a no-op. The selection follows the notes and the row
    // the move headed toward scrolls into view just enough. mergeable
    // marks a keyboard press (SongDocument::moveNotes). Returns whether
    // anything moved.
    bool transposeSelection(int dKey, bool mergeable = true);
    // Ctrl+Left/Right on the note selection: the earliest selected note's
    // start moves to the previous/next ruler grid line — absolute
    // positions, like a draw or edge resize, so an off-grid selection
    // lands on the grid first — and the rest keep their offsets from it.
    // Selection and view follow. Returns whether anything moved.
    bool nudgeSelection(bool right, bool mergeable = true);
    // The tick span the roll viewport currently shows (from is clamped to
    // 0: the lead pad before the song start is not a tick).
    void visibleTickRange(uint64_t *from, uint64_t *to) const;
    // Ctrl+Up/Down on the selection: transpose every covered note (all
    // scoped tracks at once). Same all-or-nothing rule as the roll's note
    // selection — if any note would clamp at the key range, nothing moves.
    void transposeTimeSelection(int dKey);
    // Ctrl+Left/Right: the selection start moves to the previous/next
    // ruler grid line and the covered contents (notes and automation
    // points) move with it; the band follows.
    void nudgeTimeSelection(bool right);
    // Shared shortcut handling for the roll and the lanes area: range
    // copy/cut/delete while a time selection is active, paste of range
    // clips, and transpose/nudge of the selection (keymap commands).
    // Returns true when consumed.
    // surface: the keymap context of the focused surface (the automation
    // lanes share the roll's), so plugin commands only fire where their
    // context says.
    bool handleEditKey(QKeyEvent *event, keymap::Context surface);
    // Plugin commands (scripting): consulted after every built-in editor
    // command failed to match, with the surface and whether a time
    // selection is active so range-context commands only fire inside one.
    // Process-wide: plugin commands are not per-view. Returns true when
    // consumed.
    using PluginKeyHandler =
        std::function<bool(QKeyEvent *event, keymap::Context surface, bool timeSelectionActive)>;
    static void setPluginKeyHandler(PluginKeyHandler handler);
    // Plugin context-menu items (scripting): called as the roll's note menu
    // ("notes") or the time-selection menu ("range") opens, to append
    // entries. Process-wide like the key handler.
    using PluginMenuProvider = std::function<void(QMenu &menu, const QString &surface)>;
    static void setPluginMenuProvider(PluginMenuProvider provider);
    // Plugin roll overlays (scripting): painted over the notes, inside the
    // note area's clip, every time the roll's content repaints.
    using PluginOverlayPainter =
        std::function<void(QPainter &painter, SongView &view, const RollOverlayGeometry &geometry)>;
    static void setPluginOverlayPainter(PluginOverlayPainter painter);
    // Repaints the roll's cached content (a plugin overlay changed).
    void invalidateRoll();
    // Automation-lane pencil mode (automation.pencil_mode, default B): a
    // left drag in the lanes always draws, and Shift locks the stroke to a
    // horizontal line. The key is Ableton-style momentary: releases route
    // through handleEditKeyRelease, which reverts a hold (or a hold that
    // drew — the lanes report that via markPencilKeyGesture) and keeps a
    // quick tap as a sticky toggle.
    bool automationPencilMode() const;
    void setAutomationPencilMode(bool on);
    bool handleEditKeyRelease(QKeyEvent *event);
    void markPencilKeyGesture();
    // Semitone step for the transpose command the event matches (0 if none);
    // shared by the note- and time-selection key paths.
    int transposeStepFor(const QKeyEvent *event) const;
    // Copy/Cut/Delete/Paste/Clear context menu on the active selection.
    void showTimeSelectionMenu(const QPoint &globalPos);

    // Mouse drag of the time selection's contents: with the range.move
    // chord (Ctrl by default) held, a left drag anywhere inside the band —
    // roll, lanes area or ruler — slides the covered notes and automation
    // points horizontally; range.duplicate (Ctrl+Alt) leaves the originals
    // and drops a copy where the drag lands. The band itself stays where it
    // was swept (a dashed landing frame previews the destination); only the
    // contents move. The delta snaps so the band's start stays on the
    // grid and can never cross tick 0; the gesture is one SongView-level
    // state so the three surfaces share the preview and the commit (a
    // single moveRange/duplicateRange undo command, released with no
    // travel pushes nothing). The chord is latched at the press.
    enum class RangeGesture { None, Move, Duplicate };
    RangeGesture rangeGestureFor(Qt::KeyboardModifiers mods) const;
    // Which streams an insert-space drag ripples: the whole song (a ruler
    // drag), the tracks (a roll drag: the shown track) or the lane rows (a
    // lanes-area drag: the pressed row; track -1 = tempo). The document's
    // own scope type, so the commit hands it over as is.
    using InsertScope = RippleScope;
    struct RangeDrag {
        bool active = false;
        bool duplicate = false;
        double pressTick = 0.0; // raw tick under the press
        bool armed = false;     // travelled past the drag threshold once
        int64_t dTick = 0;      // live snapped delta
        TimeSelection sel;      // the band latched at the press
        // Insert-space drag (no band needed): the gap opens at `at` (the
        // snapped press) and dTick is its live width — everything at or
        // past `at` on the scoped streams previews displaced by it.
        bool insert = false;
        uint64_t at = 0;
        InsertScope insertScope;
    };
    const RangeDrag &rangeDrag() const { return m_rangeDrag; }
    // pressTick is the raw (unsnapped) tick under the cursor. Fails when no
    // selection is active.
    bool beginRangeDrag(double pressTick, bool duplicate);
    // The insert-space chord (range.insert_space), live with or without a
    // band: a drag from the press opens a gap there on release.
    bool insertGestureFor(Qt::KeyboardModifiers mods) const;
    bool beginInsertDrag(double pressTick, const InsertScope &scope);
    // The header-selected tracks as an InsertScope (every used track
    // selected = whole song); false when nothing usable is selected.
    bool selectedTracksInsertScope(InsertScope *scope) const;
    void updateRangeDrag(double cursorTick);
    void commitRangeDrag();
    void cancelRangeDrag();
    // Whether an event at tick on the given track (or lane row) is carried
    // by the live drag: covered by the latched band. Surfaces displace (or
    // ghost, for a duplicate) those events by rangeDrag().dTick.
    bool rangeDragCarriesTrackTick(int track, uint64_t tick) const;
    bool rangeDragCarriesRowTick(int track, uint8_t cc, uint64_t tick) const;
    // Whether the live drag's scope covers the track / lane row at all
    // (the band's scope for a move or duplicate, the latched InsertScope
    // for an insert). Surfaces use it to decide which rows preview.
    bool rangeDragCoversTrack(int track) const;
    bool rangeDragCoversRow(int track, uint8_t cc) const;

    // App-shared clipboard: one clipboard for every tab/SongView, so copies
    // travel between songs (paste into another tab, or into a song opened
    // over this one). A plain note copy (roll selection) has span 0 and
    // pastes additively; a range copy carries span > 0 plus lane segments
    // and pastes with replace semantics. Ticks are offsets from the copied
    // block's start so paste can re-anchor at the edit cursor, and are in
    // the SOURCE song's resolution: copies stamp ticksPerBeat (see
    // setClipboard) and pastes rescale through clipForPaste, so the music
    // keeps its length across songs with different MIDI divisions. Entirely
    // self-contained value data — no pointers into a document, timeline, or
    // voicegroup — so it safely outlives the song it came from. Voice-change
    // values are indices into the source song's voicegroup, which another
    // song's may lay out differently; copies stamp the referenced voices'
    // names (voiceNames) so a paste can say when they'd sound as different
    // instruments (see foreignVoiceCount).
    struct ClipNote {
        uint32_t relTick;
        uint8_t key;
        uint32_t duration;
        uint8_t velocity;
    };
    struct ClipTrack {
        int track; // source engine track
        std::vector<ClipNote> notes;
    };
    struct ClipLane {
        int track; // source engine track; -1 = tempo
        uint8_t cc;
        std::vector<std::pair<uint32_t, int>> points; // (relTick, value)
    };
    struct Clip {
        uint64_t span = 0;      // ticks covered; 0 = plain note clip
        bool wholeLane = false; // gutter "Copy lane" (paste-lane anchor is 0)
        // Source song's resolution at copy time.
        uint32_t ticksPerBeat = MidiTimeline::kDefaultTicksPerBeat;
        // Source voicegroup's name for each voice index the lanes' voice
        // changes reference (empty for square/noise voices, which have no
        // symbol). Only indices actually referenced are present.
        std::map<int, QString> voiceNames;
        std::vector<ClipTrack> tracks;
        std::vector<ClipLane> lanes;
        bool empty() const { return tracks.empty() && lanes.empty(); }
    };
    // Read-only: the clipboard only changes through setClipboard, which
    // stamps the clip, so pastes can trust the stamps.
    static const Clip &clipboard();
    // The one way onto the clipboard for copies: stamps this song's
    // ticksPerBeat and the referenced voices' names into the clip so a paste
    // into another song knows how to rescale and what the voices meant.
    void setClipboard(Clip clip);
    // Stores a clip as given, stamps included — for the harnesses' foreign-
    // resolution fixtures. Copies go through setClipboard.
    static void storeClipboard(Clip clip);
    // The clipboard's contents rescaled to this song's resolution (identity
    // when they match — the common case). Downscaling rounds and can land
    // two events on one tick; the later one wins, matching the editor's
    // same-tick convention, so paste sites never see colliding events.
    Clip clipForPaste() const;
    // How many of the clip's voice changes would sound as a different
    // instrument here: their stamped source voice name differs from this
    // song's voicegroup's name at the same index. 0 when the clip carries no
    // voice changes. Exposed for the harnesses.
    int foreignVoiceCount(const Clip &clip) const;

    // "velocity 93 → plays 96 · length 25 → 24 clocks" for the status bar.
    void announceNote(const ViewNote &note);

    // Child-widget entry point for the auditionNote signal. atTick is the
    // tick whose track VOL and PAN the note should sound at — the start of
    // the note being auditioned, not wherever the edit cursor happens to sit,
    // so a note under a volume ramp previews at its own loudness and one in a
    // panned passage previews where it really sits. kAuditionAtCursor (the
    // default) leaves the engine on the state chased to the playhead, which
    // is what a bare keyboard-column click wants.
    static constexpr uint64_t kAuditionAtCursor = UINT64_MAX;
    void audition(int track, int key, int velocity, uint64_t atTick = kAuditionAtCursor)
    {
        emit auditionNote(track, key, velocity, auditionVolume(track, atTick),
                          auditionPan(track, atTick));
    }

    // Fixed-length audition for the band-sweep chord preview: the note's tick
    // span converts to samples through the display timeline, so the preview
    // lasts at most as long as the note does in the song (tempo changes
    // included).
    void auditionTimed(int track, int key, int velocity, uint64_t startTick, uint64_t endTick);

    // Early release for a timed audition (the band no longer covers the
    // note); the velocity-0 form of the same signal.
    void auditionTimedOff(int track, int key)
    {
        emit auditionNoteTimed(track, key, 0, 0, -1, M4A_AUDITION_PAN_NONE);
    }

    // Child-widget entry point for the statusMessage signal.
    void announce(const QString &text) { emit statusMessage(text); }

    // Interaction from children.
    void zoomAroundContentX(double factor, qreal anchorContentX);
    // Vertical roll zoom (key height) from Ctrl+wheel, pinning the key under
    // the cursor. The wheel event supplies continuous deltas.
    void zoomKeyHeight(const QWheelEvent *event);
    void scrollByPx(double dx);
    void scrollRollBy(double dy);
    // The configurable wheel actions (Settings → Keyboard Shortcuts → Mouse
    // Wheel), applied for one child surface. headerW is the surface's
    // header column (no timeline under the cursor there); pan names the
    // vertical camera the surface owns; zoomVertical is its own vertical
    // zoom, taking the wheel delta, or empty to fall back to the timeline
    // zoom. Returns false when the event is not the surface's to consume.
    enum class WheelPan { Roll, Lanes, None };
    bool applyWheel(QWheelEvent *event, int headerW, WheelPan pan,
                    const std::function<void(int delta)> &zoomVertical = {});
    // Scrolls horizontally so the tick sits a third of the way into the
    // viewport if it is currently off-screen; on-screen ticks are left
    // alone. Pastes anchor at the edit cursor, which can be scrolled out
    // of view — without this the paste looks like a no-op.
    void ensureTickVisible(uint64_t tick);
    // Minimal-scroll companion for the keyboard transpose/nudge moves:
    // shifts the view just enough to bring the tick span back inside,
    // instead of ensureTickVisible's jump-to-a-third anchoring. A span
    // wider than the viewport keeps the edge the move headed toward
    // (the end when preferEnd, else the start).
    void ensureRangeVisible(uint64_t startTick, uint64_t endTick, bool preferEnd);
    // Vertical counterpart: scrolls the roll just enough for the key's
    // row to be fully visible.
    void ensureKeyVisible(int key);
    void refreshTimelineViews();

  signals:
    // A lane's "Value range" choice changed (menu, sidecar restore).
    void laneRangesChanged();
    void muteMaskChanged(uint32_t mask);
    void soloMaskChanged(uint32_t mask);
    void selectedTrackChanged(int track);
    // The time selection was set or cleared (not emitted for a range edit
    // that only shifts it).
    void timeSelectionChanged();
    // Audition request (velocity 0 releases); forwarded to the audio engine.
    // rawVolume is the track VOL byte to sound it at, or -1 for the track's
    // current one (AudioEngine::kPreviewVolNone); pan is the track PAN to
    // sound it at, or M4A_AUDITION_PAN_NONE for the track's current one.
    void auditionNote(int track, int key, int velocity, int rawVolume, int pan);
    // Self-releasing audition (band-sweep chord preview); forwarded to
    // AudioEngine::previewNoteTimed, which sends the note-off itself.
    // velocity 0 releases the track+key's preview early. rawVolume and pan as
    // above.
    void auditionNoteTimed(int track, int key, int velocity, quint32 durationSamples, int rawVolume,
                           int pan);
    // Voicegroup-entry audition from the voice picker; routed to
    // AudioEngine::previewVoice like the voicegroup browser's signal.
    void auditionVoice(int voice, int key, int velocity);
    void statusMessage(const QString &text);
    // Edit cursor committed to a new position (click released); the main
    // window seeks playback here when not stopped.
    void editCursorMoved(uint64_t tick);
    // Roll/event-list swap (user toggle or applyViewState); the main window
    // mirrors it into the View-menu checkbox.
    void eventListVisibilityChanged(bool visible);
    // Velocity-lane toggle from the keyboard; the main window mirrors it into
    // the View-menu checkbox, which owns the persisted preference.
    void velocityLaneVisibilityChanged(bool visible);
    // Automation-lanes toggle from the keyboard or the lane toggle bar; the
    // main window mirrors it into the View-menu checkbox, which owns the
    // persisted preference.
    void automationLanesVisibilityChanged(bool visible);
    // The CPU profile strip's own "Hide CPU Profile" (its context menu);
    // the main window mirrors it into the View-menu checkbox.
    void cpuProfileVisibilityRequested(bool visible);
    // The marker strip's own "Hide Markers", or the add-marker command
    // asking to show it; the main window mirrors it into the View-menu
    // checkbox (which then calls setMarkersVisible on every tab).
    void markersVisibilityRequested(bool visible);
    // currentMarker() changed: another region became current (the playhead
    // or edit cursor crossed a marker), the current marker was renamed, or
    // a marker was added, moved, renamed or removed. A document edit that
    // leaves the markers alone emits nothing.
    void currentMarkerChanged();
    // currentKey() changed: the key in force at markerPositionTick() is
    // another one, or none, or now some (the playhead or edit cursor
    // crossed a key change that changes it, or a key edit did). Crossing a
    // change to the same key, and edits that leave the key in force alone,
    // emit nothing.
    void currentKeyChanged();
    // currentChord() changed value (or spelling): see markerChord.
    void currentChordChanged();
    // chordGuide() changed (the keyboard column has been invalidated).
    void chordGuideChanged();
    // Jump-from-context voice navigation: the main window raises the
    // voicegroup dock and selects this slot.
    void revealVoiceRequested(int program);
    // The Record key (transport.record) from the focused roll or lanes; the
    // main window triggers its Record action, if Record is available.
    void recordRequested();
    // The metronome key (transport.metronome) from the focused roll.
    void metronomeRequested();
    // The lane menu's "Learn MIDI control…" on a routable lane (its
    // document CC), and its "Cancel MIDI learn" while that lane learns.
    void midiLearnRequested(int lane);
    void midiLearnCancelRequested();

  protected:
    void resizeEvent(QResizeEvent *event) override;
    // Application-wide filter, watching only for mouse presses inside this
    // view: see refocusAfterDeadClick.
    bool eventFilter(QObject *watched, QEvent *event) override;

  private:
    uint64_t gridTicksIn(const GridSeg &seg, bool snap = false) const;
    // The bare-letter shortcuts (A, V, B, M, S, …) dispatch from whichever
    // editing surface holds the keyboard focus, so a press on a part of the
    // view that takes no focus of its own — a track header, the ruler, the
    // toggle strip, a scrollbar — used to leave them stranded wherever the
    // focus was (the song list, a dock's search field). Such a press now
    // hands the focus to the editing surface, unless one of the view's
    // surfaces already holds it: clicking a header's M/S button with the
    // lanes focused keeps the lanes' shortcuts on the lanes. Presses that
    // land on a click-focusable widget (the surfaces, an inline editor, the
    // event table) are Qt's to focus and are left alone.
    void refocusAfterDeadClick(QWidget *clicked);
    // Document trackMoved handler: rotates the per-track view state with the
    // renumbered engine slots on apply, undo, and redo alike.
    void onTrackMoved(int fromChunk, int toChunk, const QVector<int> &map);
    // Document tracksRemapped handler: the recording preview follows its
    // track to the new slot (before the documentChanged that rebuilds the
    // rows), and shows nothing once the track is gone.
    void onTracksRemapped(const TrackRemap &remap);
    // A mouse gesture is live in the ruler, roll, or lanes (pan, drag,
    // sweep); playhead follow-scroll pauses while one runs.
    bool userGestureActive() const;
    void syncPlayheadOverlay();
    int viewportWidth() const;
    void setHScroll(double px);
    double minHScroll() const;
    double maxHScroll() const;
    void setVScroll(double y);
    double maxRollScroll() const;
    void updateScrollbars();
    void rebuildAfterSongChange();
    // Re-reads the document's markers into m_markers (cleared without one).
    void refreshMarkers();
    // Recomputes currentMarker() from markerPositionTick(); when its tick
    // changed (or when force: the marker list changed) repaints the
    // strip and emits currentMarkerChanged. Cheap when nothing changed, so
    // the playhead tick can call it every frame (during a live edge drag
    // while playing it repaints the strip each frame).
    void updateCurrentMarker(bool force = false);
    // Recomputes currentKey(); emits currentKeyChanged when it changed.
    void updateCurrentKey();
    // Recomputes currentChord(); emits currentChordChanged when it changed.
    void updateCurrentChord();
    // Recomputes chordGuide(); when it changed, repaints the keyboard
    // column only and emits chordGuideChanged. Cheap otherwise, so it runs
    // with every updateCurrentMarker.
    void updateChordGuide();
    // Starts the next pending arpeggio note (m_chordArpTimer).
    void playNextChordArpNote();
    // Adds the empty lanes (and the take's lanes) the model lacks; true
    // when it added one.
    bool mergeEmptyLanes();
    // Engine tracks a track-scoped time selection resolves to (used and
    // document-mapped), and the copyable lane identities of one track (its
    // model lanes plus the voice changes).
    std::vector<int> timeSelectionTracks() const;
    // The ripple scope of the active time selection; false when it resolves
    // to nothing.
    bool timeSelectionRippleScope(InsertScope *scope, QString *scopeText) const;
    std::vector<uint8_t> trackCcs(int track) const;
    // This song's MIDI resolution, clamped to at least 1 (the default when
    // no song is loaded). Copy and paste both derive theirs from here.
    uint32_t songTicksPerBeat() const;

    const MidiTimeline *m_timeline = nullptr;
    const LoadedVoiceGroup *m_voicegroup = nullptr;
    SongDocument *m_document = nullptr;
    SongViewModel m_model;

    double m_pxPerTick = 1.0;
    double m_scrollX = 0.0;
    double m_scrollY = 0.0;
    double m_keyHeight = songview::kVelHandleMinKeyH;
    int m_selectedTrack = 0;
    uint64_t m_liveHeldKeys[2] = {0, 0};
    RecordingPreview m_recordingPreview;
    MidiControls m_midiControls;
    double m_playheadTick = 0.0;
    uint64_t m_playheadSample = 0; // as last given to setPlayheadSample
    uint64_t m_editCursorTick = 0;
    bool m_playing = false;
    uint32_t m_muteMask = 0;
    uint32_t m_soloMask = 0;
    std::vector<NoteKey> m_selection;
    TimeSelection m_timeSel;
    bool m_punchMode = false;
    std::pair<uint64_t, uint64_t> m_punchLatch{0, 0};
    bool m_overdubLatch = false; // an overdub take is recording here
    RangeDrag m_rangeDrag;
    // The notes and lane points the active time selection covers, with the
    // selection's scope resolved (nudge, move and duplicate all act on the
    // same set).
    void gatherTimeSelectionContents(std::vector<DocNote> &notes,
                                     std::vector<DocLanePoint> &points) const;
    uint32_t m_trackSelMask = 0; // header multi-selection (see trackSelectionMask)
    GridFeel m_gridFeel = GridFeel::Straight;
    int m_gridMinDenom = 0;                            // note denominator; 0 = clock-grid floor
    bool m_velocityColorMode = false;                  // velocityNoteColor fills (View menu)
    bool m_noteNameMode = false;                       // pitch labels on notes (View menu)
    bool m_followPlayhead = true;                      // playback follow-scroll (transport bar)
    std::vector<std::pair<int, uint8_t>> m_emptyLanes; // (track, cc), unsorted

    songview::TimeRuler *m_ruler = nullptr;
    songview::TrackHeaderPanel *m_headers = nullptr;
    songview::PianoRoll *m_roll = nullptr;
    QStackedWidget *m_rollStack = nullptr; // page 0: roll (+vbar), page 1: event list
    EventListView *m_events = nullptr;
    songview::AutomationArea *m_lanes = nullptr;
    QScrollArea *m_lanesScroll = nullptr;
    songview::VelocityLane *m_velocityLane = nullptr;
    songview::LaneToggleBar *m_laneToggles = nullptr; // owned by m_strip's gutter
    // Momentary pencil-key hold: press state kept until the matching
    // release decides sticky tap vs momentary hold (see handleEditKey /
    // handleEditKeyRelease).
    bool m_pencilKeyHeld = false;
    bool m_pencilKeyGesture = false; // a lane gesture started during the hold
    bool m_pencilKeyPrior = false;   // mode before the press; momentary restores it
    int m_pencilKey = 0;             // the pressed key, robust across rebinds
    std::chrono::steady_clock::time_point m_pencilKeyPressedAt;
    QSplitter *m_splitter = nullptr; // roll above, lanes area below
    bool m_splitInit = false;        // initial sizes applied on first layout
    songview::OtherStrip *m_strip = nullptr;
    songview::CpuProfileStrip *m_cpuStrip = nullptr;
    songview::MarkerStrip *m_markerStrip = nullptr;
    std::vector<DocMarker> m_markers; // the document's, refreshed with the timeline
    int m_currentMarker = -1;         // index into m_markers (M7), -1 for none
    // The current marker's tick as last announced, -1 for none
    // (currentMarkerChanged fires when it moves, not when only the index does).
    int64_t m_currentMarkerTick = -1;
    std::vector<DocKeySig> m_keys;              // the document's, refreshed with the markers
    std::optional<SongKey> m_currentKey;        // the key in force at markerPositionTick()
    std::optional<chord::Chord> m_currentChord; // the current marker's (currentChord)
    songview::ChordGuide m_chordGuide;          // what the keyboard column marks
    bool m_chordGuideOn = true;
    bool m_chordAuditionOn = true;
    int m_chordAudMaxNotes = chord::kMaxVoicingNotes;
    // The chord audition sounding or arpeggiating: its track, the keys it
    // started with when each runs out on its own (chordAuditionNowMs; the
    // next audition releases only those still sounding), and an arpeggio's
    // notes still to start, one per m_chordArpTimer tick.
    struct ChordArpNote {
        int key = 0;
        quint32 samples = 0;
    };
    struct ChordAudKey {
        int key = 0;
        qint64 endMs = 0;
    };
    qint64 chordAuditionNowMs() const;
    void startChordAudKey(int key, quint32 samples);
    int m_chordAudTrack = -1;
    std::vector<ChordAudKey> m_chordAudKeys;
    QElapsedTimer m_chordAudClock;
    qint64 m_chordAudClockForTest = -1;
    std::vector<ChordArpNote> m_chordArpPending;
    int m_chordAudVolume = -1;
    int m_chordAudPan = 0;
    QTimer *m_chordArpTimer = nullptr;
    std::shared_ptr<const CpuProfile> m_cpuProfile;
    bool m_cpuProfiling = false;
    int32_t m_cpuBudgetCycles = cpubudget::kDefault;
    songview::PlayheadOverlay *m_playheadOverlay = nullptr;
    QScrollBar *m_hbar = nullptr;
    QScrollBar *m_vbar = nullptr;
};
