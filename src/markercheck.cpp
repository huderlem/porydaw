#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDeadlineTimer>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QProcess>
#include <QRadioButton>
#include <QScrollBar>
#include <QSettings>
#include <QStandardPaths>
#include <QTableView>
#include <QTemporaryDir>
#include <QTimer>
#include <QTreeWidget>
#include <QUndoStack>
#include <QWindow>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

#include "core/chord.h"
#include "core/miditimeline.h"
#include "core/songdocument.h"
#include "mainwindow.h"
#include "project/decompproject.h"
#include "songsession.h"
#include "ui/audiosettingspage.h"
#include "ui/keyboardshortcutspage.h"
#include "ui/keymap.h"
#include "ui/keypickerdialog.h"
#include "ui/layout.h"
#include "ui/settingsdialog.h"
#include "ui/songsettingsdialog.h"
#include "ui/songview.h"
#include "ui/theme/themeruntime.h"
#include "ui/typography.h"

// --markercheck <projectRoot> <songLabel>: the marker strip (docs/markers/
// PLAN.md step 1, M1-M5 and M8). Writes the song's .mid with foreign
// markers into the project (scratch copy only); QSettings is redirected
// into a temp dir first.
//
// Document: Marker metas (0x06) from any chunk read as markers, sorted, one
// per tick (the last wins); loop commands ("[" "]" "][" ":", the 32-byte
// truncated reading too) and other text metas never do; an untouched file
// writes back byte for byte, and so does one after a rename and its undo;
// add / rename / move / delete are one undo step each and redo; M3's text
// rules refuse the mid2agb vocabulary, empty, over-long and non-Latin-1
// text and push nothing; adding at an occupied tick renames (one per
// tick); a move onto another marker is refused, a move or delete takes
// every marker at the tick; a whole-song ripple insert shifts the markers
// at or past the gap (a gap at tick 0 leaves the tick-0 marker), a
// whole-song ripple delete removes the markers inside the span except the
// one whose region runs past it (moved to the seam), shifts the later
// ones, keeps one per tick; track- and lane-scoped ripples never move a
// marker; Move Track and Delete Track keep the markers (in chunk 0). No
// marker is added past markerTickLimit (the earliest end of a chunk with
// notes, never below chunk 0's end) or moved past the later of that and its
// own chunk's end (the build would get longer); a whole-song delete reaching
// the song end
// rescues nothing, and loop commands are never part of the marker stream.
//
// Strip, driven offscreen in a standalone SongView: directly under the
// ruler and shown by default; bands match the markers and paint in the
// band colour; double-click on a region adds at the snapped grid line
// through the inline editor (Return commits, Escape cancels, refused text
// is announced and writes nothing); double-click a label renames; an edge
// drag moves (snapped, Alt on the clock grid) and never lands on another
// marker; a click focuses a marker, F2 renames and Delete deletes it; the
// context menu's Add / Rename / Delete / Select region / Hide; Shift+M at
// the edit cursor (showing a hidden strip); a locked document opens no
// editor; narrow and zoomed-out layouts elide or drop labels and paint;
// a drag clamps at the song end, Add marker here is off and a double-click
// adds nothing past it; an untouched foreign marker's editor writes nothing
// on Return or focus-out; the strip never keeps click focus (clicks off the
// bands, Escape, a cancelled add, and other keys go to the roll); an open
// editor follows a zoom; a song or document swap under an open editor or a
// live drag writes nothing.
//
// Navigation (step 2, M6-M7), in a second standalone SongView: a click on a
// band (or an edge, or with a wobble inside the drag distance) puts the edit
// cursor at the region start and seeks, without scrolling; a drag across a
// band or an edge drag never moves it; a double-click on a label still
// renames (its first click placed the cursor); Ctrl+double-click selects the
// region, never renames, and works on a locked song; previous / next from
// inside a region, at a marker, before the first and after the last (no
// wrap, a status message), scrolling into view while stopped, and from the
// playhead while playing (within a beat past a marker steps back past it,
// the first marker restarts); the two commands sit under Markers, unbound,
// listed in Settings → Keyboard Shortcuts, and dispatch from the roll once
// bound. currentMarker follows the edit cursor while stopped (none before
// the first marker, past the song end, or without a document; an undo
// re-reads it) and the playhead while playing; playhead frames inside one
// region never repaint the strip, crossing a marker does; the current band
// alone carries the stripe at its foot, which follows the cursor and, while
// playing, the playhead (also during a live edge drag with the mouse still).
// A note edit announces no current-marker change, a rename of the current
// marker exactly one. Playing exactly onto a marker whose tick's sample
// round trip lands under it (checked; a start tempo is tried until one
// does) makes it current, next twice advances two markers, a band click
// lands on and stripes its band.
//
// Keys (step 3, M15-M16): SongKey names all 30 signatures with their own
// spelling, tonics, both spellings of each enharmonic pair, scales, and
// refuses malformed payloads. The document reads valid 0x59 metas from any
// chunk (sorted, the last at a tick wins), leaves malformed ones out and
// untouched by every key edit, writes an untouched file back byte for byte;
// keyAt is none before the first key and the latest at or before the tick
// across modulations; set (in place, or new in chunk 0), change and remove
// are one undo step each with byte-exact undo, refuse a key past
// markerTickLimit and out-of-range signatures; whole-song inserts shift keys (a tick-0
// key stays for a gap at 0), track-scoped ripples never move them, and a
// whole-song delete rescues the last key inside to the seam unless one sits
// at the cut's end, the cut reaches the song end, or it equals the key in
// force before the cut; Move Track and Delete Track keep keys in chunk 0;
// a saved key reloads. In a standalone SongView: Set song key… on a keyless
// song (tick 0, picker preset C major), Set key here… at the snapped tick
// (preset to the key in force), the picker's enharmonic spellings and mode
// switch, chip layout beside a band at the same tick and inside a band (no
// overlap, label shifted or ended, clipped by the next marker edge and the
// next chip, paints in its colour), off-screen chips not laid out, a chip
// click acting as a band click and never starting an edge drag, the chip
// menu (Change / Remove / Hide), cancel writing nothing, double-click
// opening the picker, currentKey / currentKeyChanged (only when the key in
// force changes), refusal past the song end, and a locked song offering no
// key edits. Chips are compact pills with the key's short name ("Am"); a
// chip's menu adds Add marker here… for its tick.
//
// Usability fixes (2026-12-21), in a standalone SongView: through the
// window-system key path, bare Shift / Ctrl / Alt / Meta presses and
// releases and unused arrows leave the inline editor open and focused, a
// capital typed with Shift held, Ctrl+A / C / V / Z stay the editor's,
// Return commits and Escape cancels; the song key's pill is a narrow "Am"
// in the chip colour with the full name in its tooltip; with a key at tick
// 0 a marker is added there by double-click just right of the pill and by
// the pill's Add marker here…; beside the pill the nearer of its edge and
// the first visible line wins (default zoom, beat 2, far zoomed in with a
// quarter-note minimum, Alt on the clock grid), and Set key here… there
// sets a key at the snapped line; with the marker there the pill's menu offers its Rename / Delete /
// Select region, the edge left of the pill drags it, a drag from the pill
// does not, Ctrl+double-click on the pill selects its region; Shift+M's
// command and Add marker from selection add at a key's tick; the gutter
// readout reads the key in force following the cursor, playback (repainting
// only the gutter), key edits and undo, its click opens the picker on that
// key (none off it, none on a locked song), and a keyless song shows
// nothing; its right-click offers Change key… (not when locked); the held
// pencil key's release ends its hold inside the editor. In the window, Shift+M and M typed into the editor stay text.
//
// Chords (step 4, M9-M11, M17-M19), in a standalone SongView: a literal
// chord marker is a tinted band with a painted note glyph and no suffix
// without a key; a numeral is a plain label until a key is in force, then a
// chord band showing its chord ("IV · D", "IV · Bb" in F major) while the
// literal shows its numeral ("Am7 · i7"); N.C. is tinted with no numeral;
// key edits, their undo and redo re-resolve the bands and currentChord
// (announced once per change, also for a rename of the current marker);
// tooltips; a band click places the cursor and plays the voicing for a beat
// at VOL 100 whatever the track's VOL automation there (a VOL 0 point at
// the marker included) and centred whatever its PAN (a PAN 100 point
// included), the next click releases it
// first; nothing for
// N.C., plain labels, unresolved numerals, the preference off or a latched
// take; it plays during playback and on a locked song; zooming out drops the
// suffix, then elides, then drops the label. In the window, on the live
// engine: a DirectSound track sounds the chord, a CGB track one note at a
// time upward within the chord's length; the Audio page's preference reaches
// the view; a song swap, a document reset and the view's destruction stop an
// arpeggio mid-way.
//
// Chord guide (step 5, M12, M19), in a standalone SongView, read back
// from the keyboard column's pixels over two octaves: a chord marker marks
// its tones on every octave with the root ringed (the widest mark, a pill
// in short rows), with no key nothing else; under a key the scale's other
// tones get the small faint mark; a plain label shows the scale alone, a
// numeral (IV in A minor = D major, F# on a black key) and E (G#) their
// resolved tones, a slash bass is a chord tone, N.C. leaves the scale;
// without the key a numeral and a plain label mark nothing; the toggle
// hides everything (announced once) and brings it back; a hidden strip
// leaves the guide; a drum-kit, noise or fixed-pitch (no_resample) voice
// hides it, a square, an _alt square and a reversed sample keep it; playhead frames inside one region repaint nothing, crossing
// into the next chord repaints once; rows 4-10 px tall keep each mark in
// its row, chord tones only below 8 px; the mark geometry, at display scales
// 1-3 and rows 4-32 px, shows scale marks from 8 logical px, keeps every
// mark 2 device px or more and inside its row, the root widest. Strip probes
// read device pixels, so the run passes at any QT_SCALE_FACTOR; the strip's
// bottom separator is a whole hairline under the current band's stripe.
//
// From selection (step 6, M13), in a standalone SongView: Add Marker from
// Selection opens the editor at the earliest selected note's exact tick,
// prefilled with the detected chord and selected (Return creates it in one
// step, Escape writes nothing, typing replaces it); a marker already there
// opens for rename with the chord offered; spelling follows the key (Bb /
// A#), an inversion names its bass; a cluster offers nothing and Return
// writes nothing; a drum kit track's notes name nothing; no selection says
// so; a hidden strip is shown; a locked song opens nothing; the note menu's
// item (disabled when locked) and the unbound markers.add_from_selection
// command reach it. Only Return writes an untouched prefill: a focus-out
// leaves a new tick empty and an existing marker as it was (an edited
// prefill commits). A foreign marker past markerTickLimit renames in place
// through the strip without growing a chunk; a new one there is refused.
//
// Final review, on a song shaped like mus_cable_car (a conductor chunk with
// no notes ending at 0): the limit is the earliest end of a chunk with
// notes; Delete Track rescues against the limit of the song left; Add
// marker from selection past the limit is refused (it once clamped and
// renamed the marker at the limit); an open inline editor closes writing
// nothing when an Undo or an edit moves, removes or renames its marker, or
// adds one at a new marker's tick, and stays open for edits elsewhere. With
// mid2agb, a marker and a key at the limit leave six vanilla songs' .s (and
// a stretched one's) byte-identical, a beat further changes it.
//
// Window: View → Markers is on by default, hides and shows the strip,
// persists, and the strip's own Hide unchecks it. View → Chord Guide is on
// by default, unbound, reaches the view and persists; with the strip
// hidden a pitched track marks the chord, the song's drum-kit tracks
// none. Song Settings' Key row
// shows and sets the tick-0 key (one undo step with the flags; None removes
// it; nothing changed pushes nothing; disabled on a locked song).

// QtGui's entry for a window-system key event (declared by QtTest's
// qtestkeyboard.h, which this binary does not link): see realKey.
Q_GUI_EXPORT void qt_handleKeyEvent(QWindow *window, QEvent::Type t, int k,
                                    Qt::KeyboardModifiers mods, const QString &text = QString(),
                                    bool autorep = false, ushort count = 1);

using songview::kGutterW;
using songview::MarkerBand;

// SongView's fixed chord audition VOL (kChordAuditionVolume in songview.cpp).
constexpr int kChordAuditionVolume = 100;

namespace {

int g_failures = 0;

bool check(bool ok, const char *what)
{
    if (!ok) {
        std::fprintf(stderr, "markercheck: FAIL: %s\n", what);
        g_failures++;
    }
    return ok;
}

// A timeline surface by object name. TimelineSurface has no Q_OBJECT, so
// findChild cannot take it as the type (Qt 6.5+ static-asserts): find the
// widget, then cast.
songview::TimelineSurface *surfaceNamed(QWidget &view, const QString &name)
{
    return dynamic_cast<songview::TimelineSurface *>(view.findChild<QWidget *>(name));
}

SmfEvent textMeta(uint64_t tick, uint8_t type, const QByteArray &text)
{
    SmfEvent ev;
    ev.tick = tick;
    ev.status = 0xFF;
    ev.metaType = type;
    ev.blob = text;
    return ev;
}

// Inserts ev into the track at the end of its tick group (file order).
void insertEvent(SmfTrack &track, const SmfEvent &ev)
{
    auto it = std::upper_bound(track.events.begin(), track.events.end(), ev.tick,
                               [](uint64_t t, const SmfEvent &e) { return t < e.tick; });
    track.events.insert(it, ev);
    track.endTick = std::max(track.endTick, ev.tick);
}

// Every song-marker event at tick, in any chunk.
int markerEventsAt(const SongDocument &doc, uint64_t tick)
{
    int n = 0;
    for (const SmfTrack &track : doc.smf().tracks) {
        for (const SmfEvent &ev : track.events)
            n += (ev.tick == tick && metaIsSongMarker(ev)) ? 1 : 0;
    }
    return n;
}

QString markerText(const SongDocument &doc, uint64_t tick)
{
    DocMarker marker;
    return doc.findMarker(tick, &marker) ? marker.text : QString();
}

std::vector<std::pair<uint64_t, QString>> markerList(const SongDocument &doc)
{
    std::vector<std::pair<uint64_t, QString>> out;
    for (const DocMarker &marker : doc.markers())
        out.push_back({marker.tick, marker.text});
    return out;
}

bool ticksUnique(const SongDocument &doc)
{
    const std::vector<DocMarker> list = doc.markers();
    for (size_t i = 1; i < list.size(); i++) {
        if (list[i].tick <= list[i - 1].tick)
            return false;
    }
    return true;
}

// The open popup menu, if any (a top-level scan: activePopupWidget is not
// reliable offscreen).
QMenu *openMenu()
{
    for (QWidget *w : QApplication::topLevelWidgets()) {
        if (auto *menu = qobject_cast<QMenu *>(w)) {
            if (menu->isVisible())
                return menu;
        }
    }
    return nullptr;
}

// Triggers the first enabled action of the next popup whose text starts
// with prefix (closes the menu when there is none; *found reports which),
// noting every action's text in *texts. A 0 ms poll: offscreen, an exec()'d
// menu can dismiss itself within a few ms.
void pickNextMenuAction(const QString &prefix, bool *found, QStringList *texts = nullptr,
                        QDeadlineTimer deadline = QDeadlineTimer(3000))
{
    QTimer::singleShot(0, [prefix, found, texts, deadline] {
        QMenu *menu = openMenu();
        if (!menu) {
            if (!deadline.hasExpired())
                pickNextMenuAction(prefix, found, texts, deadline);
            return;
        }
        QAction *hit = nullptr;
        for (QAction *a : menu->actions()) {
            if (texts && !a->isSeparator())
                texts->append(a->text());
            if (!hit && a->text().startsWith(prefix) && a->isEnabled())
                hit = a;
        }
        *found = hit != nullptr;
        if (hit) {
            // Activated as a keyboard pick would, so exec() returns it (a
            // programmatic trigger() leaves the menu open).
            menu->setActiveAction(hit);
            QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
            QCoreApplication::sendEvent(menu, &enter);
        } else {
            menu->close();
        }
    });
}

void sendMouse(QWidget *w, QEvent::Type type, QPointF pos, Qt::MouseButton button,
               Qt::KeyboardModifiers mods = Qt::NoModifier)
{
    const Qt::MouseButtons buttons =
        type == QEvent::MouseButtonRelease ? Qt::MouseButtons() : Qt::MouseButtons(button);
    QMouseEvent ev(type, pos, w->mapToGlobal(pos.toPoint()),
                   type == QEvent::MouseMove ? Qt::NoButton : button,
                   type == QEvent::MouseMove ? Qt::MouseButtons(button) : buttons, mods);
    QCoreApplication::sendEvent(w, &ev);
}

void click(QWidget *w, QPointF pos)
{
    sendMouse(w, QEvent::MouseButtonPress, pos, Qt::LeftButton);
    sendMouse(w, QEvent::MouseButtonRelease, pos, Qt::LeftButton);
}

void doubleClick(QWidget *w, QPointF pos)
{
    click(w, pos);
    sendMouse(w, QEvent::MouseButtonDblClick, pos, Qt::LeftButton);
    sendMouse(w, QEvent::MouseButtonRelease, pos, Qt::LeftButton);
}

void drag(QWidget *w, QPointF from, QPointF to, Qt::KeyboardModifiers mods = Qt::NoModifier)
{
    sendMouse(w, QEvent::MouseButtonPress, from, Qt::LeftButton, mods);
    const QPointF mid = (from + to) / 2;
    sendMouse(w, QEvent::MouseMove, mid, Qt::LeftButton, mods);
    sendMouse(w, QEvent::MouseMove, to, Qt::LeftButton, mods);
    sendMouse(w, QEvent::MouseButtonRelease, to, Qt::LeftButton, mods);
}

void key(QWidget *w, int k, Qt::KeyboardModifiers mods = Qt::NoModifier,
         const QString &text = QString())
{
    QKeyEvent press(QEvent::KeyPress, k, mods, text);
    QCoreApplication::sendEvent(w, &press);
    QKeyEvent release(QEvent::KeyRelease, k, mods, text);
    QCoreApplication::sendEvent(w, &release);
}

void contextMenu(QWidget *w, QPointF pos)
{
    QContextMenuEvent ev(QContextMenuEvent::Mouse, pos.toPoint(), w->mapToGlobal(pos.toPoint()));
    QCoreApplication::sendEvent(w, &ev);
}

const MarkerBand *bandAt(const std::vector<MarkerBand> &bands, uint64_t tick)
{
    for (const MarkerBand &band : bands) {
        if (band.tick == tick)
            return &band;
    }
    return nullptr;
}

// ------------------------------------------------------------ document

void checkDocument(const SongInfo &info, const SmfFile &injected, const QByteArray &injectedBytes,
                   uint64_t bar)
{
    QString error;
    SongDocument doc;
    if (!check(doc.load(info, &error), "the song with markers did not load"))
        return;
    QUndoStack *undo = doc.undoStack();

    // Reading: sorted, one per tick (the last wins), loop commands and
    // other text metas left out, foreign text shown as is.
    const auto expected = std::vector<std::pair<uint64_t, QString>>{
        {0, QStringLiteral("Intro")},
        {2 * bar, QStringLiteral("Verse A")},
        {4 * bar, QStringLiteral("Bridge") + QString(66, QLatin1Char('x'))},
        {5 * bar, QStringLiteral("Ch\x01orus")},
        {6 * bar, QStringLiteral("Other chunk")},
        {7 * bar, QStringLiteral("Dup second")},
    };
    const auto read = markerList(doc);
    check(read == expected, "markers() did not read the injected markers as expected");
    if (read != expected) {
        for (const auto &m : read)
            std::fprintf(stderr, "  read %llu \"%s\"\n", (unsigned long long)m.first,
                         qUtf8Printable(m.second));
    }
    check(doc.loopTick(false) != UINT64_MAX && !doc.findMarker(doc.loopTick(false), nullptr),
          "the song's loop start ([ as a Marker meta) reads as a song marker");
    check(doc.smf().write() == injectedBytes, "an untouched file with markers did not write back "
                                              "byte for byte");

    // M3 text rules.
    const struct {
        QString text;
        MarkerTextError error;
    } rules[] = {
        {QStringLiteral("["), MarkerTextError::LoopCommand},
        {QStringLiteral("]"), MarkerTextError::LoopCommand},
        {QStringLiteral("]["), MarkerTextError::LoopCommand},
        {QStringLiteral(":"), MarkerTextError::LoopCommand},
        {QStringLiteral("  [ "), MarkerTextError::LoopCommand},
        {QStringLiteral("[") + QString(31, QLatin1Char(' ')) + QStringLiteral("x"),
         MarkerTextError::LoopCommand},
        {QString(), MarkerTextError::Empty},
        {QStringLiteral(" \t "), MarkerTextError::Empty},
        {QString(65, QLatin1Char('a')), MarkerTextError::TooLong},
        {QStringLiteral("a\x01z"), MarkerTextError::Unprintable},
        {QString::fromUtf8("\xE6\x97\xA5\xE6\x9C\xAC"), MarkerTextError::Unprintable},
        {QStringLiteral("Am7"), MarkerTextError::None},
        {QString::fromUtf8("Caf\xC3\xA9 [x]"), MarkerTextError::None},
        {QString(64, QLatin1Char('a')), MarkerTextError::None},
        {QStringLiteral("[x"), MarkerTextError::None},
    };
    for (const auto &rule : rules) {
        if (!check(SongDocument::markerTextError(rule.text) == rule.error,
                   "markerTextError misjudged a label"))
            std::fprintf(stderr, "  label \"%s\"\n", qUtf8Printable(rule.text));
        if (rule.error != MarkerTextError::None) {
            const int before = undo->index();
            const QByteArray bytes = doc.smf().write();
            check(!doc.setMarker(9 * bar, rule.text) && undo->index() == before &&
                      doc.smf().write() == bytes,
                  "setMarker wrote a refused label");
        }
    }

    // Rename in place: one undo step, every other event untouched; undo is
    // byte for byte.
    {
        const int before = undo->index();
        check(doc.setMarker(2 * bar, QStringLiteral("  Verse B ")) && undo->index() == before + 1,
              "renaming a marker was not one undo step");
        check(markerText(doc, 2 * bar) == QStringLiteral("Verse B"),
              "the renamed marker does not read its trimmed new text");
        bool othersSame = doc.smf().tracks.size() == injected.tracks.size();
        for (size_t t = 0; othersSame && t < injected.tracks.size(); t++) {
            const auto &a = injected.tracks[t].events;
            const auto &b = doc.smf().tracks[t].events;
            othersSame =
                a.size() == b.size() && injected.tracks[t].endTick == doc.smf().tracks[t].endTick;
            for (size_t i = 0; othersSame && i < a.size(); i++) {
                if (a[i] == b[i])
                    continue;
                othersSame = a[i].metaType == 0x06 && a[i].tick == 2 * bar &&
                             b[i].blob == QByteArray("Verse B");
            }
        }
        check(othersSame, "a rename changed anything but the renamed marker's text");
        check(!doc.setMarker(2 * bar, QStringLiteral("Verse B")) && undo->index() == before + 1,
              "an unchanged rename pushed a command");
        undo->undo();
        check(doc.smf().write() == injectedBytes, "undoing a rename did not restore the bytes");
        undo->redo();
        check(markerText(doc, 2 * bar) == QStringLiteral("Verse B"), "redoing a rename failed");
        undo->undo();
    }

    // Add: chunk 0, one undo step; at an occupied tick it renames (M2).
    {
        const int before = undo->index();
        const size_t count = doc.markers().size();
        check(doc.setMarker(9 * bar, QStringLiteral("Chorus")) && undo->index() == before + 1 &&
                  doc.markers().size() == count + 1,
              "adding a marker was not one undo step");
        DocMarker added;
        check(doc.findMarker(9 * bar, &added) && added.smfTrack == 0 &&
                  doc.smf().tracks[0].events[added.index].metaType == 0x06,
              "a new marker is not a Marker meta in chunk 0");
        check(doc.setMarker(9 * bar, QStringLiteral("Chorus 2")) &&
                  doc.markers().size() == count + 1 && markerEventsAt(doc, 9 * bar) == 1,
              "adding at an occupied tick did not rename the marker there");
        check(ticksUnique(doc), "markers share a tick after adding");
        undo->undo();
        undo->undo();
        check(doc.markers().size() == count && doc.smf().write() == injectedBytes,
              "undoing an add did not restore the bytes");
        undo->redo();
        check(markerText(doc, 9 * bar) == QStringLiteral("Chorus"), "redoing an add failed");
    }

    // Move: refused onto another marker; one undo step; takes every marker
    // at the tick.
    {
        int before = undo->index();
        check(!doc.moveMarker(9 * bar, 2 * bar) && undo->index() == before,
              "a move onto another marker was not refused");
        check(!doc.moveMarker(8 * bar, 10 * bar) && undo->index() == before,
              "moving a tick with no marker pushed a command");
        check(doc.moveMarker(9 * bar, 10 * bar) && undo->index() == before + 1 &&
                  !doc.findMarker(9 * bar, nullptr) &&
                  markerText(doc, 10 * bar) == QStringLiteral("Chorus"),
              "moving a marker failed");
        undo->undo();
        check(markerText(doc, 9 * bar) == QStringLiteral("Chorus") &&
                  !doc.findMarker(10 * bar, nullptr),
              "undoing a move failed");
        undo->redo();
        check(markerText(doc, 10 * bar) == QStringLiteral("Chorus"), "redoing a move failed");
        before = undo->index();
        check(doc.moveMarker(7 * bar, 11 * bar) && markerEventsAt(doc, 7 * bar) == 0 &&
                  markerEventsAt(doc, 11 * bar) == 2 &&
                  markerText(doc, 11 * bar) == QStringLiteral("Dup second"),
              "a move did not take every marker at its tick");
        undo->undo();
        check(markerEventsAt(doc, 7 * bar) == 2, "undoing a shared-tick move failed");
    }

    // Delete: every marker at the tick, one undo step.
    {
        const int before = undo->index();
        check(doc.deleteMarker(7 * bar) && undo->index() == before + 1 &&
                  markerEventsAt(doc, 7 * bar) == 0,
              "deleting did not remove every marker at the tick");
        check(!doc.deleteMarker(7 * bar) && undo->index() == before + 1,
              "deleting nothing pushed a command");
        undo->undo();
        check(markerEventsAt(doc, 7 * bar) == 2, "undoing a delete failed");
        undo->redo();
        undo->undo();
    }
    undo->undo(); // the Chorus move
    undo->undo(); // the Chorus add
    check(doc.smf().write() == injectedBytes, "the edits above did not all undo");

    // Never past the song end: an insert there would grow the chunk's end,
    // and mid2agb would build a longer song.
    {
        const auto ends = [&] {
            std::vector<uint64_t> out;
            for (const SmfTrack &track : doc.smf().tracks)
                out.push_back(track.endTick);
            return out;
        };
        const std::vector<uint64_t> endsBefore = ends();
        const uint64_t limit = doc.markerTickLimit();
        check(limit == injected.tracks[0].endTick && limit > 7 * bar,
              "markerTickLimit is not this song's chunk 0 end");
        const int before = undo->index();
        check(!doc.setMarker(limit + 1, QStringLiteral("Past")) &&
                  !doc.setMarker(limit + 4 * bar, QStringLiteral("Far past")) &&
                  undo->index() == before && ends() == endsBefore,
              "a marker was added past the song end");
        check(!doc.moveMarker(2 * bar, limit + 1) && undo->index() == before &&
                  markerText(doc, 2 * bar) == QStringLiteral("Verse A") && ends() == endsBefore,
              "a marker moved past the song end");
        check(doc.setMarker(limit, QStringLiteral("At the end")) && ends() == endsBefore,
              "adding at the song end failed or moved an end");
        check(doc.deleteMarker(limit) && ends() == endsBefore && doc.smf().write() == injectedBytes,
              "adding and deleting a marker at the song end changed the file");
        check(doc.moveMarker(7 * bar, limit) && ends() == endsBefore &&
                  doc.moveMarker(limit, 7 * bar) && ends() == endsBefore &&
                  markerEventsAt(doc, 7 * bar) == 2,
              "moving markers to the song end and back changed an end");
        while (undo->index() > before)
            undo->undo();
        check(doc.smf().write() == injectedBytes, "the song-end edits did not all undo");
    }

    // M8: whole-song ripples move markers; track- and lane-scoped ones
    // never do.
    const auto before = markerList(doc);
    {
        RippleScope whole;
        whole.wholeSong = true;
        check(doc.insertTimeRange(3 * bar, bar, whole), "the whole-song insert pushed nothing");
        auto want = before;
        for (auto &m : want) {
            if (m.first >= 3 * bar)
                m.first += bar;
        }
        check(markerList(doc) == want, "a whole-song insert did not shift the later markers");
        doc.undoStack()->undo();
        check(doc.insertTimeRange(0, bar, whole) && markerText(doc, 0) == QStringLiteral("Intro") &&
                  markerText(doc, 3 * bar) == QStringLiteral("Verse A"),
              "a whole-song insert at tick 0 moved the tick-0 marker, or not the rest");
        doc.undoStack()->undo();

        RippleScope track;
        track.tracks = {0};
        check(doc.insertTimeRange(3 * bar, bar, track) && markerList(doc) == before,
              "a track-scoped insert moved a marker");
        doc.undoStack()->undo();
        check(doc.removeTimeRange(3 * bar, 6 * bar, track) && markerList(doc) == before,
              "a track-scoped delete moved or removed a marker");
        doc.undoStack()->undo();
        RippleScope tempo;
        tempo.lanes = {{-1, DOC_CC_TEMPO}};
        const int tempoUndo = doc.undoStack()->index();
        doc.removeTimeRange(0, 6 * bar, tempo);
        check(markerList(doc) == before, "a tempo-lane delete moved or removed a marker");
        while (doc.undoStack()->index() > tempoUndo)
            doc.undoStack()->undo();
        const auto loopCommandsAt = [&](uint64_t tick, const QByteArray &text) {
            int n = 0;
            for (const SmfTrack &track : doc.smf().tracks) {
                for (const SmfEvent &ev : track.events)
                    n += ev.tick == tick && ev.isMeta() && ev.metaType == 0x06 && ev.blob == text;
            }
            return n;
        };
        check(loopCommandsAt(3 * bar, ":") == 1, "the injected \":\" is not where expected");

        // [3 bars, 6 bars + 1): Bridge (4) and Ch.orus (5) inside, Other
        // chunk (6) inside too; Other chunk's region runs on past the cut,
        // so it moves to the seam; the rest shift left.
        const uint64_t s = 3 * bar, e = 6 * bar + 1;
        check(doc.removeTimeRange(s, e, whole), "the whole-song delete pushed nothing");
        const auto want2 = std::vector<std::pair<uint64_t, QString>>{
            {0, QStringLiteral("Intro")},
            {2 * bar, QStringLiteral("Verse A")},
            {s, QStringLiteral("Other chunk")},
            {7 * bar - (e - s), QStringLiteral("Dup second")},
        };
        check(markerList(doc) == want2,
              "a whole-song delete did not drop the covered markers, rescue the last to the seam "
              "and shift the rest");
        check(ticksUnique(doc) && markerEventsAt(doc, s) == 1,
              "a whole-song delete stacked markers on one tick");
        // The ":" loop command (at the span's start) is not the marker
        // stream's: it stays, at the seam.
        check(loopCommandsAt(s, ":") == 1, "a whole-song delete lost or moved a loop command");
        doc.undoStack()->undo();
        // From tick 0: Intro goes, Verse A's region runs past the cut and
        // takes tick 0.
        {
            const uint64_t e0 = 2 * bar + 1;
            check(doc.removeTimeRange(0, e0, whole), "the whole-song delete from 0 pushed nothing");
            const auto list = markerList(doc);
            check(list.size() == before.size() - 1 && list[0].first == 0 &&
                      list[0].second == QStringLiteral("Verse A") &&
                      list[1].first == 4 * bar - e0 && ticksUnique(doc),
                  "a whole-song delete from tick 0 did not rescue the region running past it");
            doc.undoStack()->undo();
        }
        // Up to the song end: nothing runs on past it, nothing is rescued
        // (no zero-length marker at the new end).
        {
            uint64_t songEnd = 0;
            for (const SmfTrack &track : doc.smf().tracks)
                songEnd = std::max(songEnd, track.endTick);
            check(doc.removeTimeRange(6 * bar + 1, songEnd, whole),
                  "the whole-song delete to the end pushed nothing");
            auto want = before;
            want.pop_back(); // Dup second (7 bars)
            check(markerList(doc) == want,
                  "a whole-song delete reaching the song end rescued a marker to the seam");
            doc.undoStack()->undo();
        }
        // A marker exactly at the span's end lands on the seam itself.
        check(doc.removeTimeRange(4 * bar, 6 * bar, whole) &&
                  markerText(doc, 4 * bar) == QStringLiteral("Other chunk") &&
                  markerEventsAt(doc, 4 * bar) == 1,
              "a marker at the delete's end did not win the seam");
        doc.undoStack()->undo();
        check(doc.smf().write() == injectedBytes, "the ripples did not all undo");
    }

    // Save and reload: the markers survive, the file's other bytes too.
    {
        check(doc.setMarker(9 * bar, QStringLiteral("Outro")), "adding before the save failed");
        QString saveError;
        check(doc.save(&saveError), "saving the song failed");
        SongDocument reloaded;
        check(reloaded.load(info, &error) &&
                  markerText(reloaded, 9 * bar) == QStringLiteral("Outro") &&
                  markerList(reloaded).size() == expected.size() + 1 &&
                  reloaded.smf().write() == doc.smf().write(),
              "a saved marker did not reload, or the file changed on reload");
    }
}

// ---------------------------------------------------------------- keys

// docs/markers/PLAN.md step 3 (M15): the key type on its own.
void checkKeyType()
{
    // All 30 signatures: name, tonic pitch class.
    const struct {
        int sf;
        bool minor;
        const char *name;
        int pc;
    } table[] = {
        {-7, false, "Cb major", 11}, {-6, false, "Gb major", 6}, {-5, false, "Db major", 1},
        {-4, false, "Ab major", 8},  {-3, false, "Eb major", 3}, {-2, false, "Bb major", 10},
        {-1, false, "F major", 5},   {0, false, "C major", 0},   {1, false, "G major", 7},
        {2, false, "D major", 2},    {3, false, "A major", 9},   {4, false, "E major", 4},
        {5, false, "B major", 11},   {6, false, "F# major", 6},  {7, false, "C# major", 1},
        {-7, true, "Ab minor", 8},   {-6, true, "Eb minor", 3},  {-5, true, "Bb minor", 10},
        {-4, true, "F minor", 5},    {-3, true, "C minor", 0},   {-2, true, "G minor", 7},
        {-1, true, "D minor", 2},    {0, true, "A minor", 9},    {1, true, "E minor", 4},
        {2, true, "B minor", 11},    {3, true, "F# minor", 6},   {4, true, "C# minor", 1},
        {5, true, "G# minor", 8},    {6, true, "D# minor", 3},   {7, true, "A# minor", 10},
    };
    for (const auto &row : table) {
        const SongKey key{row.sf, row.minor};
        if (!check(key.name() == QLatin1String(row.name) && key.tonicPc() == row.pc,
                   "a key signature's name or tonic is wrong"))
            std::fprintf(stderr, "  sf %d %s: \"%s\" pc %d\n", row.sf,
                         row.minor ? "minor" : "major", qUtf8Printable(key.name()), key.tonicPc());
        const std::optional<SongKey> back = SongKey::fromMetaPayload(key.metaPayload());
        check(back && *back == key, "a key did not round-trip through its meta payload");
    }
    // The pill's short names spell the tonic as name() does.
    check(SongKey{0, false}.shortName() == QStringLiteral("C") &&
              SongKey{6, false}.shortName() == QStringLiteral("F#") &&
              SongKey{-2, false}.shortName() == QStringLiteral("Bb") &&
              SongKey{0, true}.shortName() == QStringLiteral("Am") &&
              SongKey{3, true}.shortName() == QStringLiteral("F#m") &&
              SongKey{-5, true}.shortName() == QStringLiteral("Bbm"),
          "a key's short name is wrong");
    for (int minor = 0; minor <= 1; minor++) {
        const std::vector<SongKey> all = SongKey::all(minor != 0);
        bool ordered = all.size() == 15;
        for (size_t i = 1; ordered && i < all.size(); i++)
            ordered = all[i - 1].tonicPc() < all[i].tonicPc() ||
                      (all[i - 1].tonicPc() == all[i].tonicPc() && all[i - 1].sf > all[i].sf);
        check(ordered, "SongKey::all is not the 15 signatures by tonic, sharps first");
    }
    // Enharmonic pairs: both spellings offered, sharps first.
    const auto names = [](int pc, bool minor) {
        QStringList out;
        for (const SongKey &key : SongKey::forTonic(pc, minor))
            out << key.name();
        return out;
    };
    check(names(6, false) == QStringList{"F# major", "Gb major"} &&
              names(11, false) == QStringList{"B major", "Cb major"} &&
              names(1, false) == QStringList{"C# major", "Db major"} &&
              names(3, true) == QStringList{"D# minor", "Eb minor"} &&
              names(8, true) == QStringList{"G# minor", "Ab minor"} &&
              names(10, true) == QStringList{"A# minor", "Bb minor"} &&
              names(9, true) == QStringList{"A minor"} && names(0, false) == QStringList{"C major"},
          "forTonic did not offer an enharmonic pair's two spellings (or offered extra)");
    // Malformed payloads.
    const QByteArray bad[] = {QByteArray(),
                              QByteArray("\x01", 1),
                              QByteArray("\x00\x00\x00", 3),
                              QByteArray("\x08\x00", 2),
                              QByteArray("\xF8\x00", 2),
                              QByteArray("\x00\x02", 2),
                              QByteArray("\x00\xFF", 2)};
    for (const QByteArray &payload : bad)
        check(!SongKey::fromMetaPayload(payload), "a malformed key payload was read as a key");
    const std::optional<SongKey> flat7 = SongKey::fromMetaPayload(QByteArray("\xF9\x01", 2));
    check(flat7 && flat7->sf == -7 && flat7->minor, "sf -7 minor did not read");
    // Scales: major and natural minor.
    using Scale = std::array<int, 7>;
    check(SongKey{0, false}.scalePitchClasses() == Scale{0, 2, 4, 5, 7, 9, 11} &&
              SongKey{0, true}.scalePitchClasses() == Scale{9, 11, 0, 2, 4, 5, 7} &&
              SongKey{6, false}.scalePitchClasses() == Scale{6, 8, 10, 11, 1, 3, 5} &&
              SongKey{-6, true}.scalePitchClasses() == Scale{3, 5, 6, 8, 10, 11, 1} &&
              SongKey{-2, false}.scalePitchClasses() == Scale{10, 0, 2, 3, 5, 7, 9},
          "a key's scale pitch classes are wrong");

    // Modes: every signature in every mode of its quality round-trips; the
    // default mode keeps the standard two bytes, the others add a third.
    check(SongKey::modesFor(false) ==
                  std::vector<KeyMode>{KeyMode::Natural, KeyMode::Lydian, KeyMode::Mixolydian} &&
              SongKey::modesFor(true) == std::vector<KeyMode>{KeyMode::Natural, KeyMode::Dorian,
                                                              KeyMode::Phrygian, KeyMode::Locrian},
          "modes: modesFor is not the quality's modes, the default first");
    for (int minor = 0; minor <= 1; minor++) {
        for (const KeyMode mode : SongKey::modesFor(minor != 0)) {
            for (const SongKey &plain : SongKey::all(minor != 0)) {
                SongKey key = plain;
                key.mode = mode;
                const QByteArray payload = key.metaPayload();
                const bool natural = mode == KeyMode::Natural;
                const std::optional<SongKey> back = SongKey::fromMetaPayload(payload);
                if (!check(back && *back == key && payload.size() == (natural ? 2 : 3) &&
                               payload.left(2) == plain.metaPayload() &&
                               (natural || uint8_t(payload[2]) == uint8_t(mode)) &&
                               key.modeFits() && (natural || key != plain) &&
                               key.tonicPc() == plain.tonicPc(),
                           "modes: a moded key did not round-trip through its payload"))
                    std::fprintf(stderr, "  %s\n", qUtf8Printable(key.name()));
            }
        }
    }
    // Names, short names and the mode in the third byte (F Lydian is the F
    // major signature).
    const SongKey fLydian{-1, false, KeyMode::Lydian};
    const SongKey gMixolydian{1, false, KeyMode::Mixolydian};
    const SongKey dDorian{-1, true, KeyMode::Dorian};
    const SongKey ePhrygian{1, true, KeyMode::Phrygian};
    const SongKey bLocrian{2, true, KeyMode::Locrian};
    check(fLydian.name() == QStringLiteral("F Lydian") &&
              gMixolydian.name() == QStringLiteral("G Mixolydian") &&
              dDorian.name() == QStringLiteral("D Dorian") &&
              ePhrygian.name() == QStringLiteral("E Phrygian") &&
              bLocrian.name() == QStringLiteral("B Locrian") &&
              SongKey{-1, false}.name() == QStringLiteral("F major") &&
              SongKey{0, true}.name() == QStringLiteral("A minor"),
          "modes: a moded key's name is wrong");
    check(fLydian.shortName() == QStringLiteral("F Lyd") &&
              gMixolydian.shortName() == QStringLiteral("G Mix") &&
              dDorian.shortName() == QStringLiteral("Dm Dor") &&
              ePhrygian.shortName() == QStringLiteral("Em Phr") &&
              bLocrian.shortName() == QStringLiteral("Bm Loc") &&
              SongKey{-1, false}.shortName() == QStringLiteral("F"),
          "modes: a moded key's short name is wrong");
    check(fLydian.metaPayload() == QByteArray("\xFF\x00\x01", 3) &&
              SongKey::fromMetaPayload(QByteArray("\xFF\x00\x01", 3)) == fLydian &&
              SongKey::fromMetaPayload(QByteArray("\x02\x01\x05", 3)) == bLocrian,
          "modes: F Lydian is not FF 59 03 FF 00 01");
    check(fLydian != SongKey{-1, false} && SongKey{-1, false} == SongKey{-1, false},
          "modes: keys that differ only in mode compare equal");
    // Malformed moded payloads: a mode of the other quality, an unknown
    // mode, mode 0 in a third byte, a fourth byte, or a bad signature.
    const QByteArray badModes[] = {QByteArray("\x00\x00\x03", 3), QByteArray("\x00\x00\x05", 3),
                                   QByteArray("\x00\x01\x01", 3), QByteArray("\x00\x01\x02", 3),
                                   QByteArray("\x00\x00\x06", 3), QByteArray("\x00\x01\xFF", 3),
                                   QByteArray("\x00\x01\x00", 3), QByteArray("\x00\x00\x01\x00", 4),
                                   QByteArray("\x08\x00\x01", 3), QByteArray("\x00\x02\x03", 3)};
    for (const QByteArray &payload : badModes)
        check(!SongKey::fromMetaPayload(payload), "modes: a malformed moded payload was read");
    check(!SongKey{0, false, KeyMode::Dorian}.modeFits() &&
              !SongKey{0, true, KeyMode::Lydian}.modeFits() &&
              SongKey{0, true, KeyMode::Natural}.modeFits(),
          "modes: modeFits does not follow the quality");
    // The mode's scale.
    check(fLydian.scalePitchClasses() == Scale{5, 7, 9, 11, 0, 2, 4} &&
              gMixolydian.scalePitchClasses() == Scale{7, 9, 11, 0, 2, 4, 5} &&
              dDorian.scalePitchClasses() == Scale{2, 4, 5, 7, 9, 11, 0} &&
              ePhrygian.scalePitchClasses() == Scale{4, 5, 7, 9, 11, 0, 2} &&
              bLocrian.scalePitchClasses() == Scale{11, 0, 2, 4, 5, 7, 9},
          "modes: a mode's scale pitch classes are wrong");
}

SmfEvent keyMeta(uint64_t tick, const QByteArray &payload)
{
    return textMeta(tick, 0x59, payload);
}

std::vector<std::pair<uint64_t, QString>> keyList(const SongDocument &doc)
{
    std::vector<std::pair<uint64_t, QString>> out;
    for (const DocKeySig &sig : doc.keySignatures())
        out.push_back({sig.tick, sig.key.name()});
    return out;
}

void dumpKeys(const std::vector<std::pair<uint64_t, QString>> &list)
{
    for (const auto &k : list)
        std::fprintf(stderr, "  key %llu %s\n", (unsigned long long)k.first,
                     qUtf8Printable(k.second));
}

// Every valid key event at tick, in any chunk.
int keyEventsAt(const SongDocument &doc, uint64_t tick)
{
    int n = 0;
    for (const SmfTrack &track : doc.smf().tracks) {
        for (const SmfEvent &ev : track.events)
            n += (ev.tick == tick && metaIsKeySig(ev)) ? 1 : 0;
    }
    return n;
}

// Every 0x59 meta, valid or not, as (chunk, tick, payload), in file order.
std::vector<std::tuple<int, uint64_t, QByteArray>> rawKeyMetas(const SongDocument &doc)
{
    std::vector<std::tuple<int, uint64_t, QByteArray>> out;
    for (size_t t = 0; t < doc.smf().tracks.size(); t++) {
        for (const SmfEvent &ev : doc.smf().tracks[t].events) {
            if (ev.isMeta() && ev.metaType == 0x59)
                out.push_back({int(t), ev.tick, ev.blob});
        }
    }
    return out;
}

// docs/markers/PLAN.md step 3 (M15): the document's keys. `base` is the
// marker-injected song; keys go on top of it (u = one bar):
//   chunk 0: A minor at 1u; malformed at 2u (3 bytes, sf 8) and 3u (mi 2);
//            G major at 3u; D major at 5u; A minor at 6u
//   chunk 1: Eb major at 4u; Bb major at 5u (shares the tick: it wins)
void checkKeyDocument(const SongInfo &info, const SmfFile &base, uint64_t u)
{
    SmfFile smf = base;
    insertEvent(smf.tracks[0], keyMeta(1 * u, QByteArray("\x00\x01", 2)));
    insertEvent(smf.tracks[0], keyMeta(2 * u, QByteArray("\x01\x00\x00", 3)));
    insertEvent(smf.tracks[0], keyMeta(2 * u, QByteArray("\x08\x00", 2)));
    insertEvent(smf.tracks[0], keyMeta(3 * u, QByteArray("\x00\x02", 2)));
    insertEvent(smf.tracks[0], keyMeta(3 * u, QByteArray("\x01\x00", 2)));
    insertEvent(smf.tracks[1], keyMeta(4 * u, QByteArray("\xFD\x00", 2)));
    insertEvent(smf.tracks[0], keyMeta(5 * u, QByteArray("\x02\x00", 2)));
    insertEvent(smf.tracks[1], keyMeta(5 * u, QByteArray("\xFE\x00", 2)));
    insertEvent(smf.tracks[0], keyMeta(6 * u, QByteArray("\x00\x01", 2)));
    const QByteArray bytes = smf.write();
    {
        QFile out(info.midPath);
        if (!check(out.open(QIODevice::WriteOnly) && out.write(bytes) == bytes.size(),
                   "keys: cannot write the song"))
            return;
    }
    QString error;
    SongDocument doc;
    if (!check(doc.load(info, &error), "keys: the song with keys did not load"))
        return;
    QUndoStack *undo = doc.undoStack();
    check(doc.smf().write() == bytes, "keys: an untouched file with keys did not write back byte "
                                      "for byte");
    const auto malformed = [&] {
        std::vector<std::tuple<int, uint64_t, QByteArray>> out;
        for (const auto &k : rawKeyMetas(doc)) {
            if (!SongKey::fromMetaPayload(std::get<2>(k)))
                out.push_back(k);
        }
        return out;
    };
    const auto malformedBefore = malformed();
    check(malformedBefore.size() == 3, "keys: the malformed metas are not in the file");

    // Reading: sorted, one per tick (the last in chunk order wins), any
    // chunk, malformed ones left out.
    const auto expected = std::vector<std::pair<uint64_t, QString>>{{1 * u, "A minor"},
                                                                    {3 * u, "G major"},
                                                                    {4 * u, "Eb major"},
                                                                    {5 * u, "Bb major"},
                                                                    {6 * u, "A minor"}};
    if (!check(keyList(doc) == expected, "keys: keySignatures() did not read the injected keys"))
        dumpKeys(keyList(doc));
    DocKeySig other;
    check(doc.findKeySig(4 * u, &other) && other.smfTrack == 1 && !doc.findKeySig(2 * u, nullptr),
          "keys: findKeySig missed a chunk-1 key or found a malformed one");

    // keyAt: before the first key there is none; across the modulations,
    // the latest at or before the tick.
    const auto nameAt = [&](uint64_t tick) {
        const std::optional<SongKey> key = doc.keyAt(tick);
        return key ? key->name() : QStringLiteral("none");
    };
    check(nameAt(0) == "none" && nameAt(u - 1) == "none" && nameAt(u) == "A minor" &&
              nameAt(3 * u - 1) == "A minor" && nameAt(3 * u) == "G major" &&
              nameAt(4 * u + 5) == "Eb major" && nameAt(5 * u) == "Bb major" &&
              nameAt(6 * u) == "A minor" && nameAt(1000 * u) == "A minor",
          "keys: keyAt is not the latest key at or before the tick");

    // Change in place: one undo step, only the payload changes; the same
    // key pushes nothing; undo is byte for byte.
    {
        const int before = undo->index();
        DocKeySig g;
        doc.findKeySig(3 * u, &g);
        check(doc.setKey(3 * u, SongKey{1, true}) && undo->index() == before + 1 &&
                  nameAt(3 * u) == "E minor",
              "keys: changing a key was not one undo step");
        DocKeySig e;
        check(doc.findKeySig(3 * u, &e) && e.smfTrack == g.smfTrack && e.index == g.index &&
                  doc.smf().tracks[0].events.size() == smf.tracks[0].events.size(),
              "keys: a change did not modify the key in place");
        check(!doc.setKey(3 * u, SongKey{1, true}) && undo->index() == before + 1,
              "keys: an unchanged key pushed a command");
        check(!doc.setKey(3 * u, SongKey{8, false}) && !doc.setKey(9 * u, SongKey{-8, true}) &&
                  undo->index() == before + 1,
              "keys: an out-of-range signature was written");
        undo->undo();
        check(doc.smf().write() == bytes, "keys: undoing a change did not restore the bytes");
        undo->redo();
        check(nameAt(3 * u) == "E minor", "keys: redoing a change failed");
        undo->undo();
        // Several at a tick: the winner (chunk 1's) changes.
        check(doc.setKey(5 * u, SongKey{-1, false}) && nameAt(5 * u) == "F major" &&
                  keyEventsAt(doc, 5 * u) == 2,
              "keys: changing a shared-tick key did not change the winner in place");
        undo->undo();
    }

    // Add: chunk 0, before the first key too; one undo step.
    {
        const int before = undo->index();
        check(doc.setKey(u / 2, SongKey{-3, false}) && undo->index() == before + 1 &&
                  nameAt(u / 2) == "Eb major" && nameAt(0) == "none",
              "keys: adding a key was not one undo step");
        DocKeySig added;
        check(doc.findKeySig(u / 2, &added) && added.smfTrack == 0 &&
                  doc.smf().tracks[0].events[added.index].metaType == 0x59 &&
                  doc.smf().tracks[0].events[added.index].blob == QByteArray("\xFD\x00", 2),
              "keys: a new key is not a Key Signature meta in chunk 0");
        undo->undo();
        check(doc.smf().write() == bytes, "keys: undoing an add did not restore the bytes");
        // A tick holding only malformed ones: an add, the malformed ones stay.
        check(doc.setKey(2 * u, SongKey{2, false}) && nameAt(2 * u) == "D major" &&
                  malformed() == malformedBefore,
              "keys: adding where malformed metas sit touched them");
        undo->undo();
    }

    // Remove: every valid key at the tick, one step; malformed ones are
    // never touched (a tick with only those removes nothing).
    {
        const int before = undo->index();
        check(doc.deleteKey(5 * u) && undo->index() == before + 1 && keyEventsAt(doc, 5 * u) == 0 &&
                  nameAt(5 * u) == "Eb major",
              "keys: removing did not take every key at the tick");
        undo->undo();
        check(!doc.deleteKey(2 * u) && undo->index() == before && doc.smf().write() == bytes,
              "keys: removing at a tick with only malformed metas changed something");
        check(doc.deleteKey(3 * u) && malformed() == malformedBefore,
              "keys: removing a key took a malformed meta at its tick");
        undo->undo();
        check(doc.smf().write() == bytes, "keys: undoing the removes did not restore the bytes");
    }

    // Placement: never past markerTickLimit (the build would get longer).
    {
        const auto ends = [&] {
            std::vector<uint64_t> out;
            for (const SmfTrack &track : doc.smf().tracks)
                out.push_back(track.endTick);
            return out;
        };
        const std::vector<uint64_t> endsBefore = ends();
        const uint64_t limit = doc.markerTickLimit();
        check(limit > 6 * u, "keys: the song is too short for the key checks");
        const int before = undo->index();
        check(!doc.setKey(limit + 1, SongKey{1, false}) && undo->index() == before &&
                  ends() == endsBefore,
              "keys: a key was added past the song end");
        check(doc.setKey(limit, SongKey{1, false}) && ends() == endsBefore &&
                  doc.deleteKey(limit) && doc.smf().write() == bytes,
              "keys: adding and removing a key at the song end changed the file");
        while (undo->index() > before)
            undo->undo();
    }

    // Ripples (M15 = M8): whole-song inserts shift the keys at or past the
    // gap (a gap at tick 0 leaves a tick-0 key); track- and lane-scoped
    // ripples never move them.
    {
        RippleScope whole;
        whole.wholeSong = true;
        check(doc.insertTimeRange(2 * u, u, whole), "keys: the whole-song insert pushed nothing");
        auto want = expected;
        for (auto &k : want) {
            if (k.first >= 2 * u)
                k.first += u;
        }
        if (!check(keyList(doc) == want, "keys: a whole-song insert did not shift the later keys"))
            dumpKeys(keyList(doc));
        undo->undo();
        check(doc.setKey(0, SongKey{-2, false}) && doc.insertTimeRange(0, u, whole) &&
                  nameAt(0) == "Bb major" && doc.findKeySig(2 * u, nullptr),
              "keys: a whole-song insert at tick 0 moved the tick-0 key, or not the rest");
        undo->undo();
        undo->undo();
        RippleScope track;
        track.tracks = {0};
        check(doc.insertTimeRange(2 * u, u, track) && keyList(doc) == expected,
              "keys: a track-scoped insert moved a key");
        undo->undo();
        check(doc.removeTimeRange(2 * u, 5 * u, track) && keyList(doc) == expected,
              "keys: a track-scoped delete moved or removed a key");
        undo->undo();
        check(doc.smf().write() == bytes, "keys: the insert checks did not all undo");

        // Whole-song delete [3u, 4u+1): G and Eb inside; Eb (the last)
        // still governs what follows, so it moves to the seam; the rest
        // shift left.
        const uint64_t span = u + 1;
        check(doc.removeTimeRange(3 * u, 4 * u + 1, whole), "keys: the whole-song delete pushed "
                                                            "nothing");
        want = {{1 * u, "A minor"},
                {3 * u, "Eb major"},
                {5 * u - span, "Bb major"},
                {6 * u - span, "A minor"}};
        if (!check(keyList(doc) == want, "keys: a whole-song delete did not drop the covered keys, "
                                         "rescue the last to the seam and shift the rest"))
            dumpKeys(keyList(doc));
        check(keyEventsAt(doc, 3 * u) == 1, "keys: a whole-song delete stacked keys on one tick");
        undo->undo();

        // The seam rule's redundancy: a rescued key equal to the key in
        // force before the cut is dropped.
        doc.setKey(4 * u, SongKey{0, true}); // Eb major -> A minor, like the 1u key
        const int changed = undo->index();
        check(doc.removeTimeRange(3 * u, 4 * u + 1, whole), "keys: the redundant delete pushed "
                                                            "nothing");
        want = {{1 * u, "A minor"}, {5 * u - span, "Bb major"}, {6 * u - span, "A minor"}};
        if (!check(keyList(doc) == want, "keys: a rescued key equal to the key in force before the "
                                         "cut was kept"))
            dumpKeys(keyList(doc));
        undo->undo();
        // ... but a key exactly at the cut's end only shifts, whatever it
        // says.
        check(doc.removeTimeRange(3 * u, 4 * u, whole), "keys: the seam delete pushed nothing");
        want = {{1 * u, "A minor"}, {3 * u, "A minor"}, {4 * u, "Bb major"}, {5 * u, "A minor"}};
        if (!check(keyList(doc) == want && keyEventsAt(doc, 3 * u) == 1,
                   "keys: a key at the cut's end did not land alone on the seam"))
            dumpKeys(keyList(doc));
        undo->undo();
        while (undo->index() >= changed)
            undo->undo();

        // A mode makes a rescued key differ from the key in force: A Dorian
        // at 4u is not the A minor before the cut, so it takes the seam,
        // its three bytes intact; a whole-song insert shifts it intact too.
        {
            const int unmoded = undo->index();
            const auto modedAt = [&](uint64_t tick) {
                for (const auto &k : rawKeyMetas(doc)) {
                    if (std::get<1>(k) == tick && std::get<2>(k) == QByteArray("\x00\x01\x03", 3))
                        return true;
                }
                return false;
            };
            check(doc.setKey(4 * u, SongKey{0, true, KeyMode::Dorian}) &&
                      doc.removeTimeRange(3 * u, 4 * u + 1, whole),
                  "modes: the moded seam delete pushed nothing");
            want = {{1 * u, "A minor"},
                    {3 * u, "A Dorian"},
                    {5 * u - span, "Bb major"},
                    {6 * u - span, "A minor"}};
            if (!check(keyList(doc) == want && modedAt(3 * u),
                       "modes: a rescued A Dorian was dropped as equal to A minor, or lost its "
                       "mode byte"))
                dumpKeys(keyList(doc));
            undo->undo();
            check(doc.insertTimeRange(2 * u, u, whole) && nameAt(5 * u) == "A Dorian" &&
                      modedAt(5 * u),
                  "modes: a whole-song insert did not shift a moded key intact");
            undo->undo();
            while (undo->index() > unmoded)
                undo->undo();
        }

        // A cut reaching the song end rescues nothing.
        uint64_t songEnd = 0;
        for (const SmfTrack &t : doc.smf().tracks)
            songEnd = std::max(songEnd, t.endTick);
        check(doc.removeTimeRange(5 * u + 1, songEnd, whole), "keys: the delete to the end pushed "
                                                              "nothing");
        want = {{1 * u, "A minor"}, {3 * u, "G major"}, {4 * u, "Eb major"}, {5 * u, "Bb major"}};
        if (!check(keyList(doc) == want, "keys: a delete reaching the song end rescued a key"))
            dumpKeys(keyList(doc));
        undo->undo();
        // From tick 0: G (the last inside) takes tick 0.
        check(doc.removeTimeRange(0, 3 * u + 1, whole), "keys: the delete from 0 pushed nothing");
        want = {{0, "G major"},
                {4 * u - (3 * u + 1), "Eb major"},
                {5 * u - (3 * u + 1), "Bb major"},
                {6 * u - (3 * u + 1), "A minor"}};
        if (!check(keyList(doc) == want, "keys: a delete from tick 0 did not rescue the last key"))
            dumpKeys(keyList(doc));
        undo->undo();
        check(doc.smf().write() == bytes, "keys: the ripples did not all undo");
    }

    // Modes: a change that only switches the mode is a change, written as
    // a three-byte payload in place; back to the default mode is two bytes
    // again; a mode that does not fit the quality is refused.
    {
        const int before = undo->index();
        const auto payloadAt = [&](uint64_t tick) {
            for (const auto &k : rawKeyMetas(doc)) {
                if (std::get<1>(k) == tick && SongKey::fromMetaPayload(std::get<2>(k)))
                    return std::get<2>(k);
            }
            return QByteArray();
        };
        const SongKey gMix{1, false, KeyMode::Mixolydian};
        check(doc.setKey(3 * u, gMix) && undo->index() == before + 1 &&
                  nameAt(3 * u) == "G Mixolydian" &&
                  payloadAt(3 * u) == QByteArray("\x01\x00\x02", 3) && keyEventsAt(doc, 3 * u) == 1,
              "modes: a mode-only change was not one in-place undo step");
        check(!doc.setKey(3 * u, gMix) && undo->index() == before + 1,
              "modes: an unchanged moded key pushed a command");
        check(!doc.setKey(3 * u, SongKey{1, false, KeyMode::Dorian}) &&
                  !doc.setKey(7 * u, SongKey{0, true, KeyMode::Lydian}) &&
                  !doc.setKey(7 * u, SongKey{0, false, KeyMode(9)}) && undo->index() == before + 1,
              "modes: a mode that does not fit the quality was written");
        check(doc.setKey(3 * u, SongKey{1, false}) && undo->index() == before + 2 &&
                  nameAt(3 * u) == "G major" && payloadAt(3 * u) == QByteArray("\x01\x00", 2),
              "modes: back to the default mode was not a change to two bytes");
        undo->undo();
        undo->undo();
        check(doc.smf().write() == bytes && undo->index() == before,
              "modes: undoing the mode changes did not restore the bytes");
    }

    // Save and reload.
    {
        check(doc.setKey(u / 2, SongKey{4, true}), "keys: adding before the save failed");
        const SongKey fLydian{-1, false, KeyMode::Lydian};
        check(doc.setKey(u / 4, fLydian), "modes: adding a moded key before the save failed");
        QString saveError;
        check(doc.save(&saveError), "keys: saving the song failed");
        SongDocument reloaded;
        check(reloaded.load(info, &error) && reloaded.keyAt(u / 2) == SongKey{4, true} &&
                  reloaded.smf().write() == doc.smf().write(),
              "keys: a saved key did not reload, or the file changed on reload");
        check(reloaded.keyAt(u / 4) == fLydian && reloaded.keyAt(u / 4)->name() == "F Lydian" &&
                  reloaded.smf().write().contains(QByteArray("\xFF\x59\x03\xFF\x00\x01", 6)),
              "modes: a saved moded key did not reload as FF 59 03 FF 00 01");
    }
}

// Move Track / Delete Track keep the markers (in chunk 0).
void checkTrackOps(const SongInfo &info)
{
    SmfFile smf;
    smf.division = 24;
    smf.tracks.resize(3);
    // Chunk 0 is a track (channel 0) and the conductor; chunks 1-2 tracks.
    for (int c = 0; c < 3; c++) {
        SmfTrack &tr = smf.tracks[size_t(c)];
        SmfEvent pc;
        pc.status = uint8_t(0xC0 | c);
        pc.data0 = 1;
        tr.events.push_back(pc);
        for (int n = 0; n < 4; n++) {
            SmfEvent on;
            on.tick = uint64_t(n) * 96;
            on.status = uint8_t(0x90 | c);
            on.data0 = uint8_t(60 + c);
            on.data1 = 100;
            SmfEvent off = on;
            off.tick += 48;
            off.data1 = 0;
            insertEvent(tr, on);
            insertEvent(tr, off);
        }
        tr.endTick = 384;
    }
    insertEvent(smf.tracks[0], textMeta(0, 0x06, "A"));
    insertEvent(smf.tracks[0], textMeta(96, 0x06, "B"));
    insertEvent(smf.tracks[1], textMeta(192, 0x06, "C"));
    // Keys (M15): A minor in chunk 0, G major in chunk 1, and a malformed
    // one in chunk 1 (it stays with its chunk: key edits never touch it).
    insertEvent(smf.tracks[0], textMeta(0, 0x59, QByteArray("\x00\x01", 2)));
    insertEvent(smf.tracks[1], textMeta(288, 0x59, QByteArray("\x01\x00", 2)));
    insertEvent(smf.tracks[1], textMeta(300, 0x59, QByteArray("\x09\x00", 2)));
    // Chunk ends 432 / 384 / 480, every chunk with notes: the marker limit
    // is chunk 0's (the seq chunk mid2agb stretches every track to), not the
    // latest one.
    smf.tracks[0].endTick = 432;
    smf.tracks[2].endTick = 480;
    SongInfo draft = info;
    draft.hasCfg = false;
    QString error;
    SongDocument doc;
    if (!check(doc.loadDraft(smf, draft, &error), "the synthetic song did not load"))
        return;
    const auto before = markerList(doc);
    check(before.size() == 3, "the synthetic song's markers did not read");
    const auto keysBefore = keyList(doc);
    check(keysBefore.size() == 2, "the synthetic song's keys did not read");
    const auto keysInChunk0 = [&] {
        bool ok = true;
        for (size_t t = 1; t < doc.smf().tracks.size(); t++) {
            for (const SmfEvent &ev : doc.smf().tracks[t].events)
                ok = ok && !(metaIsKeySig(ev) && ev.tick == 0);
        }
        return ok;
    };
    const auto allInChunk0 = [&] {
        for (size_t t = 1; t < doc.smf().tracks.size(); t++) {
            for (const SmfEvent &ev : doc.smf().tracks[t].events) {
                if (metaIsSongMarker(ev) && ev.blob != QByteArray("C"))
                    return false;
            }
        }
        return true;
    };
    check(doc.moveTrack(0, 2) && markerList(doc) == before && allInChunk0(),
          "moving the first track took its markers along");
    check(keyList(doc) == keysBefore && keysInChunk0(),
          "moving the first track took its keys along");
    doc.undoStack()->undo();
    check(doc.markerTickLimit() == 432 && !doc.setMarker(460, QStringLiteral("Late")) &&
              markerList(doc) == before && doc.smf().tracks[0].endTick == 432,
          "a marker was added past chunk 0's end (inside a later chunk's)");
    // A marker moves past its own chunk's end (chunk 1: 384) only up to the
    // limit: chunk 1's output track ends with chunk 0's end (432) anyway.
    check(!doc.moveMarker(192, 433) && markerList(doc) == before && doc.moveMarker(96, 420) &&
              doc.smf().tracks[0].endTick == 432 && doc.smf().tracks[1].endTick == 384,
          "a move past the limit was not refused, or a move inside it failed");
    doc.undoStack()->undo();
    check(doc.moveMarker(192, 432) && doc.smf().tracks[1].endTick == 432 &&
              doc.smf().tracks[0].endTick == 432 && doc.markerTickLimit() == 432,
          "a chunk 1 marker did not move past its chunk's end up to the limit");
    doc.undoStack()->undo();
    check(markerList(doc) == before && doc.smf().tracks[1].endTick == 384,
          "undoing the move past chunk 1's end did not restore it");
    const auto nonMarkers = [&](size_t chunk) {
        std::vector<SmfEvent> out;
        for (const SmfEvent &ev : doc.smf().tracks[chunk].events) {
            if (!metaIsSongMarker(ev) && !metaIsKeySig(ev))
                out.push_back(ev);
        }
        return out;
    };
    const std::vector<SmfEvent> chunk0Others = nonMarkers(0);
    int chunk1Track = -1;
    for (int t = 0; t < doc.engineTrackCount(); t++) {
        if (doc.smfTrackFor(t) == 1)
            chunk1Track = t;
    }
    doc.deleteTrack(chunk1Track);
    check(markerList(doc) == before, "deleting a track lost a marker in its chunk");
    {
        bool keyRescued = false;
        for (const SmfEvent &ev : doc.smf().tracks[0].events)
            keyRescued = keyRescued || (ev.tick == 288 && metaIsKeySig(ev));
        check(keyList(doc) == keysBefore && keyRescued,
              "Delete Track lost a key in its chunk, or did not move it to chunk 0");
    }
    bool rescued = false;
    for (const SmfEvent &ev : doc.smf().tracks[0].events)
        rescued = rescued || (ev.tick == 192 && metaIsSongMarker(ev) && ev.blob == "C");
    check(rescued && nonMarkers(0) == chunk0Others,
          "Delete Track did not rescue the marker into chunk 0, or touched chunk 0's events");
    doc.undoStack()->undo();
    check(markerList(doc) == before, "undoing the track delete changed the markers");
}

// Delete Track never grows chunk 0 past the limit (the build would get
// longer): a rescued marker or key past the post-delete markerTickLimit
// lands on it, or is dropped when one of its kind already sits there. A
// malformed key goes with its chunk.
void checkDeleteTrackClamp(const SongInfo &info)
{
    SmfFile smf;
    smf.division = 24;
    smf.tracks.resize(3);
    for (int c = 0; c < 3; c++) {
        SmfTrack &tr = smf.tracks[size_t(c)];
        SmfEvent pc;
        pc.status = uint8_t(0xC0 | c);
        pc.data0 = 1;
        tr.events.push_back(pc);
        SmfEvent on;
        on.tick = 0;
        on.status = uint8_t(0x90 | c);
        on.data0 = uint8_t(60 + c);
        on.data1 = 100;
        SmfEvent off = on;
        off.tick = 48;
        off.data1 = 0;
        insertEvent(tr, on);
        insertEvent(tr, off);
    }
    // Chunk 0 ends at 384 with a marker there; chunk 1 at 480 with
    // markers at 400 (dropped: 384 is taken) and keys at 420 (G Dorian, a
    // three-byte payload, pulled back to 384) and 450 (dropped), a
    // malformed key at 470, and one of each inside chunk 0's span (rescued
    // as is).
    insertEvent(smf.tracks[0], textMeta(384, 0x06, "End"));
    insertEvent(smf.tracks[1], textMeta(96, 0x06, "Early"));
    insertEvent(smf.tracks[1], textMeta(400, 0x06, "Late"));
    insertEvent(smf.tracks[1], textMeta(96, 0x59, QByteArray("\x01\x00", 2)));
    insertEvent(smf.tracks[1], textMeta(420, 0x59, QByteArray("\xFE\x01\x03", 3)));
    insertEvent(smf.tracks[1], textMeta(450, 0x59, QByteArray("\x03\x00", 2)));
    insertEvent(smf.tracks[1], textMeta(470, 0x59, QByteArray("\x0A\x00", 2)));
    smf.tracks[0].endTick = 384;
    smf.tracks[1].endTick = 480;
    smf.tracks[2].endTick = 384;
    SongInfo draft = info;
    draft.hasCfg = false;
    QString error;
    SongDocument doc;
    if (!check(doc.loadDraft(smf, draft, &error), "clamp: the synthetic song did not load"))
        return;
    const QByteArray bytes = doc.smf().write();
    int chunk1Track = -1;
    for (int t = 0; t < doc.engineTrackCount(); t++) {
        if (doc.smfTrackFor(t) == 1)
            chunk1Track = t;
    }
    if (!check(chunk1Track >= 0, "clamp: no track in chunk 1"))
        return;
    doc.deleteTrack(chunk1Track);
    check(doc.smf().tracks[0].endTick == 384,
          "clamp: Delete Track grew chunk 0 with a rescued marker or key");
    const auto markers = markerList(doc);
    check(markers == std::vector<std::pair<uint64_t, QString>>{{96, "Early"}, {384, "End"}} &&
              markerEventsAt(doc, 384) == 1,
          "clamp: Delete Track did not keep, pull back or drop the rescued markers");
    const auto keys = keyList(doc);
    if (!check(
            keys == std::vector<std::pair<uint64_t, QString>>{{96, "G major"}, {384, "G Dorian"}} &&
                keyEventsAt(doc, 384) == 1,
            "clamp: Delete Track did not keep, pull back or drop the rescued keys"))
        dumpKeys(keys);
    bool modedKept = false;
    for (const auto &k : rawKeyMetas(doc))
        modedKept = modedKept || (std::get<0>(k) == 0 && std::get<1>(k) == 384 &&
                                  std::get<2>(k) == QByteArray("\xFE\x01\x03", 3));
    check(modedKept, "clamp: Delete Track did not move the moded key's three bytes to chunk 0");
    bool malformedLeft = false;
    for (const SmfTrack &track : doc.smf().tracks) {
        for (const SmfEvent &ev : track.events)
            malformedLeft =
                malformedLeft || (ev.isMeta() && ev.metaType == 0x59 && !metaIsKeySig(ev));
    }
    check(!malformedLeft, "clamp: a malformed key outlived its deleted chunk");
    doc.undoStack()->undo();
    check(doc.smf().write() == bytes, "clamp: undoing the track delete did not restore the file");

    // A conductor chunk with no notes that ends at 0 (mus_cable_car's
    // shape): the limit is the earliest end of a chunk with notes, measured
    // on the song after the delete. Chunk 1 (deleted) ends at 800 with a
    // marker at 600 and a key at 700; chunk 2 ends at 1000 (both kept as is,
    // chunk 0 grows to 700) or at 500 (both pulled back to 500).
    for (const uint64_t end2 : {uint64_t(1000), uint64_t(500)}) {
        SmfFile cc;
        cc.division = 24;
        cc.tracks.resize(3);
        for (int c = 1; c < 3; c++) {
            SmfTrack &tr = cc.tracks[size_t(c)];
            SmfEvent on;
            on.status = uint8_t(0x90 | c);
            on.data0 = 60;
            on.data1 = 100;
            SmfEvent off = on;
            off.tick = 48;
            off.data1 = 0;
            insertEvent(tr, on);
            insertEvent(tr, off);
        }
        insertEvent(cc.tracks[1], textMeta(600, 0x06, "Mid"));
        insertEvent(cc.tracks[1], textMeta(700, 0x59, QByteArray("\x01\x00", 2)));
        cc.tracks[0].endTick = 0;
        cc.tracks[1].endTick = 800;
        cc.tracks[2].endTick = end2;
        SongDocument ccDoc;
        if (!check(ccDoc.loadDraft(cc, draft, &error), "clamp: the conductor song did not load"))
            return;
        check(ccDoc.markerTickLimit() == std::min<uint64_t>(800, end2) &&
                  !ccDoc.setMarker(std::min<uint64_t>(800, end2) + 1, QStringLiteral("Past")),
              "clamp: the limit is not the earliest end of a chunk with notes");
        int doomed = -1;
        for (int t = 0; t < ccDoc.engineTrackCount(); t++) {
            if (ccDoc.smfTrackFor(t) == 1)
                doomed = t;
        }
        if (!check(doomed >= 0, "clamp: no track in the conductor song's chunk 1"))
            return;
        ccDoc.deleteTrack(doomed);
        const uint64_t markerAt = end2 > 800 ? 600 : end2;
        const uint64_t keyAt = end2 > 800 ? 700 : end2;
        check(markerList(ccDoc) == std::vector<std::pair<uint64_t, QString>>{{markerAt, "Mid"}} &&
                  keyList(ccDoc) == std::vector<std::pair<uint64_t, QString>>{{keyAt, "G major"}} &&
                  ccDoc.smf().tracks[0].endTick == std::max(markerAt, keyAt) &&
                  ccDoc.smf().tracks[0].endTick <= ccDoc.markerTickLimit(),
              "clamp: Delete Track did not rescue against the limit of the song left");
    }
}

// --------------------------------------------------------------- strip

void checkStrip(const SongInfo &info, uint64_t bar)
{
    QString error;
    SongDocument doc;
    if (!check(doc.load(info, &error), "the song did not load for the strip"))
        return;
    auto timeline = doc.buildTimeline(48000.0);
    SongView view;
    view.resize(1280, 700);
    view.setSong(timeline.get(), nullptr);
    view.setDocument(&doc);
    QObject::connect(&doc, &SongDocument::documentChanged, &view, [&] {
        auto rebuilt = doc.buildTimeline(48000.0);
        view.updateSong(rebuilt.get());
        timeline = std::move(rebuilt);
    });
    QStringList status;
    QObject::connect(&view, &SongView::statusMessage, &view,
                     [&](const QString &text) { status << text; });
    std::vector<bool> visRequests;
    QObject::connect(&view, &SongView::markersVisibilityRequested, &view,
                     [&](bool on) { visRequests.push_back(on); });
    view.setGridMinDenom(4); // quarter-note drawn grid, eighth-note snaps
    view.show();
    view.activateWindow();
    QCoreApplication::processEvents();
    (void)view.grab();

    auto *strip = surfaceNamed(view, QStringLiteral("markerStrip"));
    QWidget *ruler = view.findChild<QWidget *>(QStringLiteral("timeRuler"));
    if (!check(strip && ruler, "the marker strip or the ruler is missing"))
        return;
    check(view.markersVisible() && strip->isVisible() && strip->height() > 0,
          "the strip is not shown by default");
    check(strip->mapTo(&view, QPoint(0, 0)).y() ==
              ruler->mapTo(&view, QPoint(0, 0)).y() + ruler->height(),
          "the strip is not directly under the ruler");
    QUndoStack *undo = doc.undoStack();
    const qreal dpr = strip->devicePixelRatioF();
    const auto xOf = [&](uint64_t tick) { return view.displayX(double(tick), kGutterW, dpr); };
    const qreal midY = strip->height() / 2.0;
    const auto editor = [&] {
        return strip->findChild<QLineEdit *>(QStringLiteral("markerEditor"));
    };
    const auto editorOpen = [&] { return editor() && !editor()->isHidden(); };

    // Bands follow the markers and paint in the band colour.
    std::vector<MarkerBand> bands = view.markerBands();
    check(bands.size() == view.markers().size() && bands.size() == 6,
          "the strip's bands do not match the markers");
    for (size_t i = 0; i < bands.size(); i++) {
        check(bands[i].x0 == xOf(bands[i].tick) &&
                  bands[i].endTick ==
                      (i + 1 < bands.size() ? bands[i + 1].tick : view.markerSongEndTick()),
              "a band's edges are not its marker's region");
    }
    if (const MarkerBand *verse = bandAt(bands, 2 * bar)) {
        check(verse->label == QStringLiteral("Verse A"),
              "a roomy band does not show its whole label");
        const QImage image = strip->grab().toImage();
        const QColor fill = themes::color(themes::Role::song_view_marker_band);
        const QColor chrome = themes::color(themes::Role::song_view_timeline_chrome_background);
        // Probes in device pixels.
        const QPoint probe(int((verse->x1 - 4) * dpr), int(midY * dpr));
        check(QColor(image.pixel(probe)) == fill && fill != chrome,
              "a region does not paint in the marker band colour");
        // x0 is device-pixel rounded: its column is the edge's first.
        const QPoint edgeProbe(int(std::round(verse->x0 * dpr)), int(midY * dpr));
        check(QColor(image.pixel(edgeProbe)) == themes::color(themes::Role::song_view_marker_edge),
              "a region's left edge does not paint in the edge colour");
    }

    // Double-click inside a region (off labels and edges): add at the
    // snapped grid line through the editor; Return commits as one step.
    {
        const qreal x = xOf(2 * bar) + 0.6 * (xOf(3 * bar) - xOf(2 * bar)) + 3;
        const uint64_t want = view.snapTick(view.tickAtContentX(x - kGutterW));
        check(want > 2 * bar && want < 4 * bar && !doc.findMarker(want, nullptr),
              "the add probe is not inside the Verse region");
        const int before = undo->index();
        doubleClick(strip, QPointF(x, midY));
        check(editorOpen() && editor()->text().isEmpty(),
              "double-clicking an empty spot did not open an empty editor");
        if (editorOpen()) {
            editor()->setText(QStringLiteral("Pre-chorus"));
            key(editor(), Qt::Key_Return);
        }
        check(!editorOpen() && markerText(doc, want) == QStringLiteral("Pre-chorus") &&
                  undo->index() == before + 1,
              "Return did not add the named marker at the snapped tick as one step");
        undo->undo();
        // Escape writes nothing.
        doubleClick(strip, QPointF(x, midY));
        if (editorOpen()) {
            editor()->setText(QStringLiteral("Nope"));
            key(editor(), Qt::Key_Escape);
        }
        check(!editorOpen() && !doc.findMarker(want, nullptr) && undo->index() == before,
              "Escape in the editor wrote a marker");
        // A refused label is announced and writes nothing.
        status.clear();
        doubleClick(strip, QPointF(x, midY));
        if (editorOpen()) {
            editor()->setText(QStringLiteral("]["));
            key(editor(), Qt::Key_Return);
        }
        check(!doc.findMarker(want, nullptr) && undo->index() == before && !status.isEmpty() &&
                  status.last().contains(QStringLiteral("loop")),
              "a loop-command label was not refused with a message");
    }

    // The open editor follows its marker when the view scrolls or zooms
    // (placed from the view change, not from paint).
    {
        bands = view.markerBands();
        if (const MarkerBand *verse = bandAt(bands, 2 * bar)) {
            doubleClick(strip, verse->labelRect.center());
            const int x0 = editorOpen() ? editor()->x() : -1;
            view.zoomAroundContentX(2.0, 0.0);
            const int x1 = editorOpen() ? editor()->x() : -1;
            check(editorOpen() && x1 != x0 && std::abs(x1 - int(std::round(xOf(2 * bar)))) <= 1,
                  "the open editor did not follow a zoom");
            view.zoomAroundContentX(0.5, 0.0);
            if (editorOpen())
                key(editor(), Qt::Key_Escape);
        }
    }

    // Double-click a label: rename it.
    bands = view.markerBands();
    if (const MarkerBand *verse = bandAt(bands, 2 * bar)) {
        doubleClick(strip, verse->labelRect.center());
        check(editorOpen() && editor()->text() == QStringLiteral("Verse A"),
              "double-clicking a label did not open the editor on its text");
        if (editorOpen()) {
            editor()->setText(QStringLiteral("Verse 1"));
            key(editor(), Qt::Key_Return);
        }
        check(markerText(doc, 2 * bar) == QStringLiteral("Verse 1") && view.markers().size() == 6,
              "renaming through the editor failed");
    }

    // Drag an edge: snapped, Alt on the clock grid, never onto a marker.
    bands = view.markerBands();
    if (const MarkerBand *verse = bandAt(bands, 2 * bar)) {
        const qreal toX = xOf(2 * bar) + 0.35 * (xOf(3 * bar) - xOf(2 * bar)) + 2;
        const uint64_t want = view.snapTick(view.tickAtContentX(toX - kGutterW));
        const int before = undo->index();
        drag(strip, QPointF(verse->x0, midY), QPointF(toX, midY));
        check(want != 2 * bar && markerText(doc, want) == QStringLiteral("Verse 1") &&
                  !doc.findMarker(2 * bar, nullptr) && undo->index() == before + 1,
              "dragging an edge did not move the marker to the snapped tick in one step");
        undo->undo();
        // Alt: the clock grid.
        const qreal altX = xOf(2 * bar) + 13.3;
        const uint64_t fine = view.snapTick(view.tickAtContentX(altX - kGutterW), true);
        drag(strip, QPointF(xOf(2 * bar), midY), QPointF(altX, midY), Qt::AltModifier);
        check(markerText(doc, fine) == QStringLiteral("Verse 1") && fine % doc.ticksPerClock() == 0,
              "an Alt drag did not land on the clock grid");
        undo->undo();
        // Onto Intro's tick (0): never lands there; the release lands on
        // the last free tick the drag passed (its midpoint).
        const qreal midX = (xOf(2 * bar) + xOf(0)) / 2;
        const uint64_t lastFree = view.snapTick(view.tickAtContentX(midX - kGutterW));
        drag(strip, QPointF(xOf(2 * bar), midY), QPointF(xOf(0), midY));
        check(markerText(doc, 0) == QStringLiteral("Intro") && ticksUnique(doc) &&
                  view.markers().size() == 6,
              "an edge drag landed on another marker");
        check(lastFree > 0 && lastFree < 2 * bar &&
                  markerText(doc, lastFree) == QStringLiteral("Verse 1"),
              "a drag onto another marker did not land on the last free tick");
        if (!doc.findMarker(2 * bar, nullptr))
            undo->undo();
    }

    // Never past the song end: a drag clamps to it, Add marker here is off
    // past it, a double-click there adds nothing and says why.
    {
        const auto ends = [&] {
            std::vector<uint64_t> out;
            for (const SmfTrack &track : doc.smf().tracks)
                out.push_back(track.endTick);
            return out;
        };
        const std::vector<uint64_t> endsBefore = ends();
        const uint64_t limit = doc.markerTickLimit();
        view.zoomAroundContentX(0.25, 0.0); // the whole song on screen
        view.goToStart();
        const qreal pastX = std::min(qreal(strip->width() - 4), xOf(limit) + 60);
        check(xOf(limit) + 20 < pastX, "the song end is not on screen for the clamp checks");
        const int before = undo->index();
        drag(strip, QPointF(xOf(7 * bar), midY), QPointF(pastX, midY));
        check(markerText(doc, limit) == QStringLiteral("Dup second") && ends() == endsBefore &&
                  undo->index() == before + 1,
              "a drag past the song end did not clamp to the end");
        undo->undo();
        check(ends() == endsBefore && markerEventsAt(doc, 7 * bar) == 2,
              "undoing the clamped drag failed");

        bool found = true;
        QStringList texts;
        pickNextMenuAction(QStringLiteral("Add marker here"), &found, &texts);
        contextMenu(strip, QPointF(pastX, midY));
        QCoreApplication::processEvents();
        check(!found && !texts.isEmpty() && texts[0].startsWith(QStringLiteral("Add marker here")),
              "Add marker here is enabled past the song end");

        status.clear();
        const size_t count = doc.markers().size();
        doubleClick(strip, QPointF(pastX, midY));
        check(!editorOpen() && doc.markers().size() == count && undo->index() == before &&
                  !status.isEmpty() &&
                  status.last() ==
                      QStringLiteral("Markers can't go past the end of the song's shortest track."),
              "a double-click past the song end opened the editor or said nothing");
        view.zoomAroundContentX(4.0, 0.0);
        view.goToStart();
    }

    // Opening the editor on a foreign marker and leaving it untouched
    // writes nothing: not the 64-character cut of the long name, not the
    // control byte the text rules refuse (and no refusal message).
    // (Menus above took the activation; focus moves need it back.)
    view.activateWindow();
    QCoreApplication::processEvents();
    for (uint64_t tick : {4 * bar, 5 * bar}) {
        bands = view.markerBands();
        const MarkerBand *band = bandAt(bands, tick);
        if (!check(band && !band->label.isEmpty(), "a foreign marker's band has no label"))
            continue;
        const QByteArray bytes = doc.smf().write();
        const int before = undo->index();
        status.clear();
        doubleClick(strip, band->labelRect.center());
        check(editorOpen(), "double-clicking a foreign label did not open the editor");
        key(editor(), Qt::Key_Return);
        check(!editorOpen() && doc.smf().write() == bytes && undo->index() == before &&
                  status.isEmpty(),
              "Return on an untouched foreign marker rewrote it");
        doubleClick(strip, band->labelRect.center());
        view.timelineSurfaces().roll.widget.setFocus();
        QCoreApplication::processEvents();
        check(!editorOpen() && doc.smf().write() == bytes && undo->index() == before &&
                  status.isEmpty(),
              "clicking away from an untouched foreign marker's editor rewrote it");
        if (editorOpen())
            key(editor(), Qt::Key_Escape);
    }

    // The strip never keeps the keyboard from the roll: a click off the
    // bands, Escape, or a cancelled new marker hand it back.
    {
        QWidget &roll = view.timelineSurfaces().roll.widget;
        check(strip->focusPolicy() == Qt::NoFocus, "the strip takes click focus");
        bands = view.markerBands();
        const MarkerBand *verse = bandAt(bands, 2 * bar);
        if (verse) {
            click(strip, QPointF(verse->x1 - 5, midY));
            check(QApplication::focusWidget() == strip,
                  "clicking a marker did not give it the keyboard");
            click(strip, QPointF(kGutterW / 2.0, midY));
            check(QApplication::focusWidget() == &roll,
                  "a click off the bands did not give the keyboard back to the roll");
            click(strip, QPointF(verse->x1 - 5, midY));
            key(strip, Qt::Key_Escape);
            check(QApplication::focusWidget() == &roll,
                  "Escape on a focused marker did not give the keyboard back to the roll");
            // Another key on a focused marker is the roll's: Select All
            // (handled in the roll itself) selects the notes.
            click(strip, QPointF(verse->x1 - 5, midY));
            check(view.selection().empty(), "notes were selected before Select All");
            key(strip, Qt::Key_A, Qt::ControlModifier);
            check(!view.selection().empty() && QApplication::focusWidget() == &roll,
                  "Select All on a focused marker did not reach the roll");
            view.clearSelection();
            // Escape on a new marker's editor: no marker to focus, the roll
            // gets the keyboard.
            const QPointF empty(verse->x0 + 0.6 * (verse->x1 - verse->x0) + 3, midY);
            doubleClick(strip, empty);
            check(editorOpen() && editor()->text().isEmpty(), "no new-marker editor opened");
            if (editorOpen())
                key(editor(), Qt::Key_Escape);
            check(QApplication::focusWidget() == &roll,
                  "cancelling a new marker did not give the keyboard back to the roll");
            view.goToStart();
        }
    }

    // Click focuses a marker; F2 renames; Delete deletes.
    bands = view.markerBands();
    if (const MarkerBand *verse = bandAt(bands, 2 * bar)) {
        click(strip, QPointF(verse->x1 - 5, midY));
        key(strip, Qt::Key_F2);
        check(editorOpen() && editor()->text() == QStringLiteral("Verse 1"),
              "F2 on a focused marker did not open its editor");
        if (editorOpen())
            key(editor(), Qt::Key_Escape);
        const int before = undo->index();
        click(strip, QPointF(verse->x1 - 5, midY));
        key(strip, Qt::Key_Delete);
        check(!doc.findMarker(2 * bar, nullptr) && undo->index() == before + 1,
              "Delete on a focused marker did not delete it in one step");
        undo->undo();
        check(markerText(doc, 2 * bar) == QStringLiteral("Verse 1"), "undoing the delete failed");
    }

    // The context menu.
    bands = view.markerBands();
    if (const MarkerBand *verse = bandAt(bands, 2 * bar)) {
        // Well inside the region: off the label, and not snapping onto the
        // next marker.
        const QPointF inVerse(verse->x0 + 0.7 * (verse->x1 - verse->x0) + 3, midY);
        bool found = false;
        QStringList texts;
        pickNextMenuAction(QStringLiteral("Select region"), &found, &texts);
        contextMenu(strip, inVerse);
        QCoreApplication::processEvents();
        check(found && view.timeSelection().startTick == 2 * bar &&
                  view.timeSelection().endTick == verse->endTick,
              "Select region did not select the marker's region");
        check(texts.size() == 6 && texts[0].startsWith(QStringLiteral("Add marker here")) &&
                  texts[1] == QStringLiteral("Set song key…") &&
                  texts[2].startsWith(QStringLiteral("Rename")) &&
                  texts[3].startsWith(QStringLiteral("Delete")),
              "the marker menu does not offer Add / Set song key / Rename / Delete / Select "
              "region / Hide");
        view.clearTimeSelection();

        pickNextMenuAction(QStringLiteral("Rename"), &found);
        contextMenu(strip, inVerse);
        QCoreApplication::processEvents();
        check(found && editorOpen() && editor()->text() == QStringLiteral("Verse 1"),
              "Rename did not open the editor on the marker");
        if (editorOpen())
            key(editor(), Qt::Key_Escape);

        const int before = undo->index();
        pickNextMenuAction(QStringLiteral("Delete"), &found);
        contextMenu(strip, inVerse);
        QCoreApplication::processEvents();
        check(found && !doc.findMarker(2 * bar, nullptr) && undo->index() == before + 1,
              "Delete did not delete the marker in one step");
        undo->undo();

        const uint64_t addTick = view.snapTick(view.tickAtContentX(inVerse.x() - kGutterW));
        pickNextMenuAction(QStringLiteral("Add marker here"), &found);
        contextMenu(strip, inVerse);
        QCoreApplication::processEvents();
        check(found && editorOpen() && editor()->text().isEmpty(),
              "Add marker here did not open an empty editor");
        if (editorOpen()) {
            editor()->setText(QStringLiteral("Tag"));
            key(editor(), Qt::Key_Return);
        }
        check(markerText(doc, addTick) == QStringLiteral("Tag"),
              "Add marker here did not add at the snapped tick");
        undo->undo();

        visRequests.clear();
        pickNextMenuAction(QStringLiteral("Hide Markers"), &found);
        contextMenu(strip, inVerse);
        QCoreApplication::processEvents();
        check(found && visRequests == std::vector<bool>{false},
              "Hide Markers did not ask to hide the strip");
    }

    // Shift+M at the edit cursor, from the roll; a hidden strip shows.
    {
        QWidget &roll = view.timelineSurfaces().roll.widget;
        const uint64_t cursor = 8 * bar + 12;
        view.setEditCursorTick(cursor);
        view.setMarkersVisible(false);
        visRequests.clear();
        key(&roll, Qt::Key_M, Qt::ShiftModifier, QStringLiteral("M"));
        check(view.markersVisible() && visRequests == std::vector<bool>{true},
              "Shift+M did not show the hidden strip");
        check(editorOpen() && editor()->text().isEmpty(),
              "Shift+M did not open the editor at the edit cursor");
        if (editorOpen()) {
            editor()->setText(QStringLiteral("Outro"));
            key(editor(), Qt::Key_Return);
        }
        check(markerText(doc, cursor) == QStringLiteral("Outro"),
              "Shift+M did not add the marker at the edit cursor");
        key(&roll, Qt::Key_M, Qt::ShiftModifier, QStringLiteral("M"));
        check(editorOpen() && editor()->text() == QStringLiteral("Outro"),
              "Shift+M on a marker's tick did not open it for renaming");
        if (editorOpen())
            key(editor(), Qt::Key_Escape);
        undo->undo();
    }

    // Elision: a long name in a narrow band, a band too narrow for text.
    {
        view.goToStart(); // Shift+M scrolled to the edit cursor
        // One beat for the long name (32 px), two ticks for the tiny one.
        check(doc.setMarker(2 * bar + 24, QStringLiteral("A rather long section name")) &&
                  doc.setMarker(2 * bar + 48, QStringLiteral("Tiny")) &&
                  doc.setMarker(2 * bar + 50, QStringLiteral("After tiny")),
              "the elision markers did not add");
        bands = view.markerBands();
        const QFontMetricsF fm(typography::caption(strip->font()));
        const MarkerBand *longBand = bandAt(bands, 2 * bar + 24);
        const MarkerBand *tiny = bandAt(bands, 2 * bar + 48);
        check(longBand && longBand->label != longBand->text &&
                  longBand->label.endsWith(QChar(0x2026)) &&
                  longBand->labelRect.right() <= longBand->x1,
              "a long name was not elided inside its band");

        check(tiny && tiny->x1 - tiny->x0 < fm.horizontalAdvance(QStringLiteral("T\u2026")) &&
                  tiny->label.isEmpty(),
              "a band too narrow for text still shows a label");
        // Room for an ellipsis but not a letter and one: no lone "…".
        {
            const qreal inset = layout::space(layout::Space::One);
            const qreal want = fm.horizontalAdvance(QStringLiteral("\u2026")) + 2 + 2 * inset;
            const uint64_t at = 2 * bar + 50;
            const uint64_t span = uint64_t(std::ceil(want / view.pxPerTick()));
            check(doc.setMarker(at + span, QStringLiteral("After narrow")),
                  "the narrow band's end marker did not add");
            bands = view.markerBands();
            const MarkerBand *narrow = bandAt(bands, at);
            check(narrow &&
                      narrow->x1 - narrow->x0 - 2 * inset >=
                          fm.horizontalAdvance(QStringLiteral("\u2026")) &&
                      narrow->x1 - narrow->x0 - 2 * inset <
                          fm.horizontalAdvance(QStringLiteral("A\u2026")) &&
                      narrow->label.isEmpty(),
                  "a band with room for only an ellipsis shows one");
            undo->undo();
        }
        for (double factor : {0.2, 0.05, 0.01}) {
            view.zoomAroundContentX(factor, 0.0);
            bands = view.markerBands();
            bool fits = true;
            for (size_t i = 0; i + 1 < bands.size(); i++) {
                if (!bands[i].label.isEmpty() && bands[i].labelRect.right() > bands[i].x1)
                    fits = false;
            }
            check(fits, "a zoomed-out label runs past its band");
            check(!strip->grab().isNull(), "the zoomed-out strip did not paint");
        }
        view.resize(150, 400);
        QCoreApplication::processEvents();
        check(!strip->grab().isNull(), "a strip narrower than its gutter did not paint");
        (void)view.markerBands();
        view.resize(1280, 700);
        QCoreApplication::processEvents();
        undo->undo();
        undo->undo();
        undo->undo();
    }

    // PORYDAW_MARKER_SHOT=<png>: the view as checked, to look at.
    const QString shot = qEnvironmentVariable("PORYDAW_MARKER_SHOT");
    if (!shot.isEmpty()) {
        // Back to the default zoom (32 px a beat) after the elision zoom.
        view.zoomAroundContentX(32.0 / double(bar / 4) / view.pxPerTick(), 0.0);
        view.goToStart();
        doc.setMarker(2 * bar + 24, QStringLiteral("A rather long section name"));
        doc.setMarker(2 * bar + 48, QStringLiteral("Tiny"));
        doc.setMarker(2 * bar + 50, QStringLiteral("After tiny"));
        bands = view.markerBands();
        if (bands.size() > 2)
            click(strip, QPointF(bands[1].x1 - 5, midY)); // a focused marker
        view.grab().save(shot);
        undo->undo();
        undo->undo();
        undo->undo();
    }

    // The document or the song goes away under an open editor or a live
    // drag: nothing is written, nothing dangles (ASAN).
    {
        const QByteArray bytes = doc.smf().write();
        const int before = undo->index();
        bands = view.markerBands();
        if (const MarkerBand *verse = bandAt(bands, 2 * bar)) {
            const QPointF labelAt = verse->labelRect.center();
            const qreal edgeX = verse->x0;
            doubleClick(strip, labelAt);
            if (editorOpen())
                editor()->setText(QStringLiteral("Gone"));
            view.setDocument(nullptr);
            QCoreApplication::processEvents();
            check(!editorOpen(), "the editor stayed open without a document");
            (void)strip->grab();
            view.setDocument(&doc);

            doubleClick(strip, labelAt);
            if (editorOpen())
                editor()->setText(QStringLiteral("Gone"));
            view.setSong(nullptr, nullptr);
            QCoreApplication::processEvents();
            check(!editorOpen(), "the editor stayed open without a song");
            (void)strip->grab();
            view.setSong(timeline.get(), nullptr);
            view.setDocument(&doc);

            sendMouse(strip, QEvent::MouseButtonPress, QPointF(edgeX, midY), Qt::LeftButton);
            sendMouse(strip, QEvent::MouseMove, QPointF(edgeX + 40, midY), Qt::LeftButton);
            view.setDocument(nullptr);
            sendMouse(strip, QEvent::MouseMove, QPointF(edgeX + 60, midY), Qt::LeftButton);
            sendMouse(strip, QEvent::MouseButtonRelease, QPointF(edgeX + 60, midY), Qt::LeftButton);
            (void)strip->grab();
            view.setDocument(&doc);

            sendMouse(strip, QEvent::MouseButtonPress, QPointF(edgeX, midY), Qt::LeftButton);
            sendMouse(strip, QEvent::MouseMove, QPointF(edgeX + 40, midY), Qt::LeftButton);
            view.setSong(nullptr, nullptr);
            sendMouse(strip, QEvent::MouseMove, QPointF(edgeX + 60, midY), Qt::LeftButton);
            sendMouse(strip, QEvent::MouseButtonRelease, QPointF(edgeX + 60, midY), Qt::LeftButton);
            (void)strip->grab();
            view.setSong(timeline.get(), nullptr);
            view.setDocument(&doc);
            check(doc.smf().write() == bytes && undo->index() == before,
                  "an edit or drag cut off by a song swap wrote something");
        }
    }

    // A locked document opens no editor.
    {
        doc.setLocked(true);
        bands = view.markerBands();
        if (!bands.empty())
            doubleClick(strip, QPointF(bands.front().x0, midY));
        check(!editorOpen(), "a locked song opened the marker editor");
        doc.setLocked(false);
    }
    view.setDocument(nullptr);
}

// ---------------------------------------------------------- navigation

// docs/markers/PLAN.md step 2 (M6, M7), in its own standalone SongView.
void checkNavigation(const SongInfo &info, uint64_t bar)
{
    QString error;
    SongDocument doc;
    if (!check(doc.load(info, &error), "the song did not load for navigation"))
        return;
    auto timeline = doc.buildTimeline(48000.0);
    SongView view;
    view.resize(1280, 700);
    view.setSong(timeline.get(), nullptr);
    view.setDocument(&doc);
    QObject::connect(&doc, &SongDocument::documentChanged, &view, [&] {
        auto rebuilt = doc.buildTimeline(48000.0);
        view.updateSong(rebuilt.get());
        timeline = std::move(rebuilt);
    });
    std::vector<uint64_t> cursorMoves;
    QObject::connect(&view, &SongView::editCursorMoved, &view,
                     [&](uint64_t tick) { cursorMoves.push_back(tick); });
    int currentChanges = 0;
    QObject::connect(&view, &SongView::currentMarkerChanged, &view, [&] { currentChanges++; });
    QStringList status;
    QObject::connect(&view, &SongView::statusMessage, &view,
                     [&](const QString &text) { status << text; });
    view.setGridMinDenom(4);
    view.setFollowPlayhead(false); // the playback probes must not scroll
    view.show();
    view.activateWindow();
    QCoreApplication::processEvents();
    (void)view.grab();

    auto *strip = surfaceNamed(view, QStringLiteral("markerStrip"));
    if (!check(strip != nullptr, "navigation: the marker strip is missing"))
        return;
    QWidget &roll = view.timelineSurfaces().roll.widget;
    QUndoStack *undo = doc.undoStack();
    const qreal dpr = strip->devicePixelRatioF();
    const auto xOf = [&](uint64_t tick) { return view.displayX(double(tick), kGutterW, dpr); };
    const qreal midY = strip->height() / 2.0;
    const auto editor = [&] {
        return strip->findChild<QLineEdit *>(QStringLiteral("markerEditor"));
    };
    const auto editorOpen = [&] { return editor() && !editor()->isHidden(); };
    const auto currentTick = [&]() -> int64_t {
        const DocMarker *m = view.currentMarker();
        return m ? int64_t(m->tick) : -1;
    };
    const std::vector<uint64_t> ticks{0, 2 * bar, 4 * bar, 5 * bar, 6 * bar, 7 * bar};
    {
        std::vector<uint64_t> have;
        for (const DocMarker &marker : view.markers())
            have.push_back(marker.tick);
        if (!check(have == ticks, "navigation: the injected markers are not the expected ones"))
            return;
    }
    const qreal inVerseX = xOf(2 * bar) + 0.7 * (xOf(4 * bar) - xOf(2 * bar));

    // M6: a click on a band puts the edit cursor at the region start (and
    // seeks, through editCursorMoved); the view stays put.
    {
        view.commitEditCursor(5 * bar + 7);
        cursorMoves.clear();
        const qreal x0 = view.contentX(0.0);
        click(strip, QPointF(inVerseX, midY));
        check(view.editCursorTick() == 2 * bar && cursorMoves == std::vector<uint64_t>{2 * bar},
              "a click on a band did not put the edit cursor at the region start");
        check(view.contentX(0.0) == x0, "a click on a band scrolled the view");
        // On an edge, without moving: a click too.
        view.commitEditCursor(5 * bar + 7);
        click(strip, QPointF(xOf(4 * bar), midY));
        check(view.editCursorTick() == 4 * bar,
              "a click on a band's edge did not place the cursor");
        // Off the bands (none before the first marker here: the gutter).
        view.commitEditCursor(5 * bar + 7);
        click(strip, QPointF(kGutterW / 2.0, midY));
        check(view.editCursorTick() == 5 * bar + 7, "a click in the gutter moved the edit cursor");
    }

    // A drag is no click: across a band, or an edge drag (a move).
    {
        view.commitEditCursor(5 * bar + 7);
        drag(strip, QPointF(inVerseX, midY), QPointF(inVerseX + 40, midY));
        check(view.editCursorTick() == 5 * bar + 7, "a drag across a band moved the edit cursor");
        const int before = undo->index();
        drag(strip, QPointF(xOf(2 * bar), midY), QPointF(xOf(2 * bar) + 40, midY));
        check(undo->index() == before + 1 && view.editCursorTick() == 5 * bar + 7,
              "an edge drag moved the edit cursor (or did not move the marker)");
        if (undo->index() == before + 1)
            undo->undo();
        // A wobble inside the drag distance is still a click.
        sendMouse(strip, QEvent::MouseButtonPress, QPointF(inVerseX, midY), Qt::LeftButton);
        sendMouse(strip, QEvent::MouseMove, QPointF(inVerseX + 1, midY), Qt::LeftButton);
        sendMouse(strip, QEvent::MouseButtonRelease, QPointF(inVerseX + 1, midY), Qt::LeftButton);
        check(view.editCursorTick() == 2 * bar,
              "a click with a 1 px wobble did not place the cursor");
    }

    // Double-clicks: a plain one on a label still renames (its first click
    // placed the cursor); Ctrl+double-click selects the region, opens no
    // editor, and works on a locked song.
    {
        std::vector<MarkerBand> bands = view.markerBands();
        const MarkerBand *verse = bandAt(bands, 2 * bar);
        if (check(verse && !verse->label.isEmpty(), "navigation: the Verse band has no label")) {
            view.commitEditCursor(5 * bar + 7);
            doubleClick(strip, verse->labelRect.center());
            check(editorOpen() && editor()->text() == QStringLiteral("Verse A") &&
                      view.editCursorTick() == 2 * bar,
                  "a double-click on a label did not rename, or left the cursor off the region");
            if (editorOpen())
                key(editor(), Qt::Key_Escape);
        }
        const auto ctrlDoubleClick = [&](QPointF pos) {
            sendMouse(strip, QEvent::MouseButtonPress, pos, Qt::LeftButton, Qt::ControlModifier);
            sendMouse(strip, QEvent::MouseButtonRelease, pos, Qt::LeftButton, Qt::ControlModifier);
            sendMouse(strip, QEvent::MouseButtonDblClick, pos, Qt::LeftButton, Qt::ControlModifier);
            sendMouse(strip, QEvent::MouseButtonRelease, pos, Qt::LeftButton, Qt::ControlModifier);
        };
        view.clearTimeSelection();
        const int before = undo->index();
        ctrlDoubleClick(QPointF(inVerseX, midY));
        check(view.timeSelection().startTick == 2 * bar && view.timeSelection().endTick == 4 * bar,
              "Ctrl+double-click did not select the region");
        check(!editorOpen() && undo->index() == before,
              "Ctrl+double-click opened the editor or wrote something");
        bands = view.markerBands();
        if (const MarkerBand *verseLabel = bandAt(bands, 2 * bar)) {
            view.clearTimeSelection();
            ctrlDoubleClick(verseLabel->labelRect.center());
            check(view.timeSelection().startTick == 2 * bar && !editorOpen(),
                  "Ctrl+double-click on a label renamed instead of selecting");
        }
        view.clearTimeSelection();
        doc.setLocked(true);
        ctrlDoubleClick(QPointF(xOf(5 * bar) + 10, midY));
        check(view.timeSelection().startTick == 5 * bar && view.timeSelection().endTick == 6 * bar,
              "Ctrl+double-click did not select a region of a locked song");
        doc.setLocked(false);
        view.clearTimeSelection();
    }

    // M6: previous / next, from the edit cursor while stopped.
    {
        const auto prev = [&](uint64_t from) {
            view.commitEditCursor(from);
            view.goToPreviousMarker();
            return view.editCursorTick();
        };
        const auto next = [&](uint64_t from) {
            view.commitEditCursor(from);
            view.goToNextMarker();
            return view.editCursorTick();
        };
        check(prev(2 * bar + 30) == 2 * bar, "previous from inside a region is not its start");
        check(prev(2 * bar) == 0, "previous at a marker is not the marker before it");
        check(next(2 * bar) == 4 * bar, "next at a marker is not the marker after it");
        check(next(2 * bar + 30) == 4 * bar, "next from inside a region is not the next marker");
        check(prev(7 * bar + 30) == 7 * bar && next(6 * bar + 1) == 7 * bar,
              "previous / next into the last region failed");
        status.clear();
        check(next(7 * bar + 30) == 7 * bar + 30 && !view.goToNextMarker() && !status.isEmpty(),
              "next after the last marker moved (wrapped?) or said nothing");
        check(prev(0) == 0 && !view.goToPreviousMarker(), "previous at the first marker moved");
        // Before the first marker (Intro removed): previous stays, next
        // goes to the first.
        doc.deleteMarker(0);
        check(prev(bar) == bar && next(bar) == 2 * bar,
              "previous / next before the first marker failed");
        undo->undo();
        // Stopped, a marker off-screen is scrolled into view.
        view.zoomAroundContentX(8.0, 0.0);
        view.goToStart();
        check(xOf(7 * bar) > strip->width(), "navigation: the last marker is already on screen");
        view.commitEditCursor(6 * bar + 30);
        view.goToNextMarker();
        check(view.editCursorTick() == 7 * bar && xOf(7 * bar) >= kGutterW &&
                  xOf(7 * bar) < strip->width(),
              "next did not scroll the marker into view");
        view.zoomAroundContentX(1.0 / 8.0, 0.0);
        view.goToStart();
    }

    // While playing they step from the playhead; previous within a beat
    // of a marker steps past it.
    {
        view.commitEditCursor(0);
        const uint64_t beat = bar / 4;
        view.setPlayheadSample(timeline->sampleForTick(4 * bar + 3 * beat), true);
        view.goToPreviousMarker();
        check(view.editCursorTick() == 4 * bar, "playing, previous did not go to the region start");
        view.setPlayheadSample(timeline->sampleForTick(4 * bar + beat / 2), true);
        view.goToPreviousMarker();
        check(view.editCursorTick() == 2 * bar,
              "playing, previous just past a marker did not step back past it");
        view.setPlayheadSample(timeline->sampleForTick(5 * bar + 3), true);
        view.goToNextMarker();
        check(view.editCursorTick() == 6 * bar, "playing, next did not step from the playhead");
        view.setPlayheadSample(timeline->sampleForTick(beat / 2), true);
        view.goToPreviousMarker();
        check(view.editCursorTick() == 0,
              "playing, previous just past the first marker did not restart it");
        view.setPlayheadSample(0, false);
    }

    // The commands: listed (Markers, unbound by default: Ctrl+Left/Right
    // are the roll's Nudge), and dispatched from the roll once bound.
    {
        auto &keys = keymap::Registry::instance();
        for (const char *id : {"markers.previous", "markers.next"}) {
            const keymap::CommandInfo info = keys.command(QString::fromLatin1(id));
            check(info.id == QLatin1String(id) && info.category == QStringLiteral("Markers") &&
                      keys.bindings(info.id).isEmpty(),
                  "a marker navigation command is missing, misfiled or bound by default");
        }
        KeyboardShortcutsPage page;
        int rows = 0;
        if (auto *tree = page.findChild<QTreeWidget *>()) {
            for (int i = 0; i < tree->topLevelItemCount(); i++) {
                QTreeWidgetItem *category = tree->topLevelItem(i);
                if (category->text(0) != QStringLiteral("Markers"))
                    continue;
                for (int j = 0; j < category->childCount(); j++) {
                    const QString name = category->child(j)->text(0);
                    rows += name == QStringLiteral("Go to Previous Marker") ||
                            name == QStringLiteral("Go to Next Marker");
                }
            }
        }
        check(rows == 2, "Settings → Keyboard Shortcuts does not list the marker navigation rows");
        keys.setBinding(QStringLiteral("markers.previous"),
                        QKeySequence(Qt::ALT | Qt::Key_BracketLeft));
        keys.setBinding(QStringLiteral("markers.next"),
                        QKeySequence(Qt::ALT | Qt::Key_BracketRight));
        view.commitEditCursor(2 * bar + 30);
        key(&roll, Qt::Key_BracketRight, Qt::AltModifier);
        check(view.editCursorTick() == 4 * bar, "the bound markers.next key did not dispatch");
        key(&roll, Qt::Key_BracketLeft, Qt::AltModifier);
        check(view.editCursorTick() == 2 * bar, "the bound markers.previous key did not dispatch");
        keys.resetBinding(QStringLiteral("markers.previous"));
        keys.resetBinding(QStringLiteral("markers.next"));
    }

    // M7: the current marker follows the edit cursor while stopped...
    {
        view.commitEditCursor(2 * bar + 30);
        check(currentTick() == int64_t(2 * bar),
              "the current marker does not hold the edit cursor");
        currentChanges = 0;
        view.commitEditCursor(2 * bar + 60);
        check(currentChanges == 0, "a cursor move inside a region changed the current marker");
        view.commitEditCursor(4 * bar);
        check(currentTick() == int64_t(4 * bar) && currentChanges == 1,
              "the current marker did not change at a marker tick");
        view.commitEditCursor(view.markerSongEndTick() + 5 * bar);
        check(currentTick() == -1, "a cursor past the song end has a current marker");
        doc.deleteMarker(0);
        view.commitEditCursor(bar);
        check(currentTick() == -1, "a cursor before the first marker has a current marker");
        undo->undo();
        check(currentTick() == 0, "the current marker did not follow an undo");
        view.setDocument(nullptr);
        check(currentTick() == -1, "no document, yet a current marker");
        view.setDocument(&doc);
    }

    // ...and the playhead while playing, repainting the strip only when it
    // crosses a marker (stopped, the edit cursor again).
    {
        view.commitEditCursor(0);
        view.setPlayheadSample(timeline->sampleForTick(2 * bar + 10), true);
        check(currentTick() == int64_t(2 * bar),
              "playing, the current marker ignores the playhead");
        (void)strip->grab();
        const quint64 painted = strip->diagnostics().contentPaintCount;
        for (uint64_t t = 2 * bar + 20; t < 4 * bar; t += bar / 8)
            view.setPlayheadSample(timeline->sampleForTick(t), true);
        (void)strip->grab();
        check(strip->diagnostics().contentPaintCount == painted,
              "playhead frames inside one region repainted the strip");
        view.setPlayheadSample(timeline->sampleForTick(4 * bar + 1), true);
        check(currentTick() == int64_t(4 * bar), "playing, the current marker did not cross");
        (void)strip->grab();
        check(strip->diagnostics().contentPaintCount > painted,
              "crossing a marker did not repaint the strip");
        view.setPlayheadSample(timeline->sampleForTick(4 * bar + 1), false);
        check(currentTick() == 0, "stopped, the current marker does not follow the edit cursor");
    }

    // Only a change to the current marker (or the marker list) announces:
    // a note edit says nothing, renaming the current marker says so once.
    {
        view.commitEditCursor(2 * bar + 30);
        currentChanges = 0;
        doc.addNote(view.selectedTrack(), 2 * bar + 40, 60, 24, 100);
        check(currentChanges == 0, "a note edit announced a current-marker change");
        undo->undo();
        check(currentChanges == 0, "undoing a note edit announced a current-marker change");
        doc.setMarker(2 * bar, QStringLiteral("Verse renamed"));
        check(currentChanges == 1 && view.currentMarker() &&
                  view.currentMarker()->text == QStringLiteral("Verse renamed"),
              "renaming the current marker did not announce it exactly once");
        undo->undo();
    }

    // Playing onto a marker exactly: the playhead's tick round trip lands a
    // hair under it (checked, so this keeps covering that case), yet the
    // marker is current, next steps on past it, a band click lands on it.
    {
        // A tempo whose ticks are a fractional number of samples, if the
        // song's own isn't one (each change is undone below).
        uint64_t probeTick = 0;
        int tempoEdits = 0;
        for (int bpm : {0, 97, 113, 131, 77}) {
            if (bpm && bpm != doc.startTempo()) {
                doc.setStartTempo(bpm);
                tempoEdits++;
            }
            for (uint64_t t = 2 * bar + 1; t < 4 * bar && !probeTick; t++) {
                if (timeline->tickForSample(timeline->sampleForTick(t)) < double(t))
                    probeTick = t;
            }
            if (probeTick)
                break;
        }
        if (check(probeTick != 0, "navigation: no tick whose sample round trip lands under it")) {
            check(doc.setMarker(probeTick, QStringLiteral("Probe")),
                  "the probe marker did not add");
            check(timeline->tickForSample(timeline->sampleForTick(probeTick)) < double(probeTick),
                  "navigation: the probe tick's round trip no longer lands under it");
            // The main window's seek: playback (and the view) jump to the
            // edit cursor's sample.
            bool seekOnMove = true;
            const QMetaObject::Connection seek =
                QObject::connect(&view, &SongView::editCursorMoved, &view, [&](uint64_t tick) {
                    if (seekOnMove)
                        view.setPlayheadSample(timeline->sampleForTick(tick), true);
                });
            view.setPlayheadSample(timeline->sampleForTick(probeTick), true);
            check(currentTick() == int64_t(probeTick) && view.markerPositionTick() == probeTick,
                  "playing exactly onto a marker left the region before it current");
            view.setPlayheadSample(timeline->sampleForTick(2 * bar), true);
            view.goToNextMarker();
            check(view.editCursorTick() == probeTick && currentTick() == int64_t(probeTick),
                  "playing, next did not make the marker it landed on current");
            view.goToNextMarker();
            check(view.editCursorTick() == 4 * bar,
                  "playing, next twice did not advance two markers");
            view.setPlayheadSample(timeline->sampleForTick(4 * bar + 10), true);
            const std::vector<MarkerBand> bands = view.markerBands();
            if (const MarkerBand *probe = bandAt(bands, probeTick)) {
                click(strip, QPointF((probe->x0 + probe->x1) / 2, midY));
                check(view.editCursorTick() == probeTick && currentTick() == int64_t(probeTick),
                      "playing, a band click did not make its marker current");
                // The stripe's top row: the click focused the marker, whose
                // ring runs along the band's foot. Hairlines are whole
                // device pixels: the separator, then the stripe's two.
                const QImage image = strip->grab().toImage();
                const int hair = std::max(1, qRound(dpr));
                const int y = int(std::floor(strip->height() * dpr)) - 3 * hair;
                check(QColor(image.pixel(int(((probe->x0 + probe->x1) / 2) * dpr), y)) ==
                          themes::color(themes::Role::song_view_marker_current),
                      "playing, the clicked band does not carry the stripe");
                // The separator's whole hairline under it, at any scale.
                bool separated = true;
                const int bottom = int(std::floor(strip->height() * dpr));
                for (int row = bottom - hair; row < bottom; row++)
                    separated =
                        separated &&
                        QColor(image.pixel(int(((probe->x0 + probe->x1) / 2) * dpr), row)) ==
                            themes::color(themes::Role::song_view_separator);
                check(separated, "the strip's bottom separator is not a whole hairline");
            }
            seekOnMove = false;
            QObject::disconnect(seek);
            view.setPlayheadSample(0, false);
            undo->undo();
        }
        for (; tempoEdits > 0; tempoEdits--)
            undo->undo();
    }

    // A live edge drag while playing: the stripe follows the dragged
    // region as the playhead moves, with the mouse still.
    {
        view.commitEditCursor(0);
        view.setPlayheadSample(timeline->sampleForTick(2 * bar + 10), true);
        const int before = undo->index();
        sendMouse(strip, QEvent::MouseButtonPress, QPointF(xOf(2 * bar), midY), Qt::LeftButton);
        sendMouse(strip, QEvent::MouseMove, QPointF((xOf(2 * bar) + xOf(3 * bar)) / 2, midY),
                  Qt::LeftButton);
        sendMouse(strip, QEvent::MouseMove, QPointF(xOf(3 * bar), midY), Qt::LeftButton);
        (void)strip->grab();
        view.setPlayheadSample(timeline->sampleForTick(3 * bar + 10), true);
        const QImage image = strip->grab().toImage();
        const int y = int(std::floor((strip->height() - 2 * layout::singlePixel()) * dpr));
        const QColor current = themes::color(themes::Role::song_view_marker_current);
        check(QColor(image.pixel(int(((xOf(3 * bar) + xOf(4 * bar)) / 2) * dpr), y)) == current &&
                  QColor(image.pixel(int(xOf(bar) * dpr), y)) != current,
              "during a live edge drag the stripe did not follow the playhead");
        sendMouse(strip, QEvent::MouseButtonRelease, QPointF(xOf(3 * bar), midY), Qt::LeftButton);
        if (undo->index() == before + 1)
            undo->undo();
        view.setPlayheadSample(0, false);
    }

    // The highlight: a stripe in the current role at the band's foot, the
    // other bands plain.
    {
        view.commitEditCursor(2 * bar + 30);
        const QImage image = strip->grab().toImage();
        const QColor current = themes::color(themes::Role::song_view_marker_current);
        const QColor fill = themes::color(themes::Role::song_view_marker_band);
        const qreal px = layout::singlePixel();
        const int footY = int(std::floor((strip->height() - px - px) * dpr));
        const auto probe = [&](uint64_t from, uint64_t to, qreal y) {
            const qreal x = (xOf(from) + xOf(to)) / 2 + 7;
            return QColor(image.pixel(int(x * dpr), int(y)));
        };
        check(current != fill && probe(2 * bar, 4 * bar, footY) == current,
              "the current band does not carry the current stripe");
        check(probe(4 * bar, 5 * bar, footY) == fill,
              "a band that is not current carries the stripe");
        check(probe(2 * bar, 4 * bar, std::floor(midY * dpr)) != current,
              "the current stripe fills more than the band's foot");
        view.commitEditCursor(4 * bar + 5);
        const QImage moved = strip->grab().toImage();
        check(QColor(moved.pixel(int(((xOf(2 * bar) + xOf(4 * bar)) / 2 + 7) * dpr), footY)) ==
                      fill &&
                  QColor(moved.pixel(int(((xOf(4 * bar) + xOf(5 * bar)) / 2 + 7) * dpr), footY)) ==
                      current,
              "the stripe did not follow the edit cursor");
        // Playing: the playhead's band, not the edit cursor's.
        view.commitEditCursor(5 * bar + 5);
        view.setPlayheadSample(timeline->sampleForTick(2 * bar + 5), true);
        const QImage playing = strip->grab().toImage();
        check(QColor(playing.pixel(int(((xOf(2 * bar) + xOf(4 * bar)) / 2 + 7) * dpr), footY)) ==
                      current &&
                  QColor(playing.pixel(int(((xOf(5 * bar) + xOf(6 * bar)) / 2 + 7) * dpr),
                                       footY)) == fill,
              "playing, the stripe is not on the playhead's band");
        view.setPlayheadSample(0, false);
    }
    view.setDocument(nullptr);
}

// ------------------------------------------------------------ key chips

// Live DialogAnswerers; the stray-modal watchdog (runMarkerCheck) rejects
// any modal dialog that opens while there are none.
int g_liveAnswerers = 0;

// Answers the next modal dialog, once: fn sees it and may set it; true
// accepts, false cancels. *seen reports that one came up. Owned by the
// block that expects the dialog: it stops polling when the block ends, so
// it can never answer a later dialog or write to a dead frame. Past the
// deadline, or at the block's end, with no dialog it stops; when one was
// expected (the positive paths) that is a harness failure.
class DialogAnswerer
{
  public:
    DialogAnswerer(std::function<bool(QDialog *)> fn, bool *seen, int deadlineMs = 15000,
                   bool expected = true)
        : m_fn(std::move(fn))
        , m_seen(seen)
        , m_deadline(deadlineMs)
        , m_expected(expected)
    {
        *m_seen = false;
        g_liveAnswerers++;
        m_timer.setInterval(5);
        QObject::connect(&m_timer, &QTimer::timeout, [this] { poll(); });
        m_timer.start();
    }
    ~DialogAnswerer()
    {
        // The block that expected a dialog is done and none came.
        if (m_live && m_expected)
            check(false, "a dialog the harness waited for never opened");
        stop();
    }
    DialogAnswerer(const DialogAnswerer &) = delete;
    DialogAnswerer &operator=(const DialogAnswerer &) = delete;

  private:
    void stop()
    {
        if (!m_live)
            return;
        m_live = false;
        g_liveAnswerers--;
        m_timer.stop();
    }
    void poll()
    {
        if (!m_live)
            return;
        if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
            stop();
            *m_seen = true;
            if (m_fn(dialog))
                dialog->accept();
            else
                dialog->reject();
            return;
        }
        if (m_deadline.hasExpired()) {
            stop();
            if (m_expected)
                check(false, "a dialog the harness waited for never opened");
        }
    }

    std::function<bool(QDialog *)> m_fn;
    bool *m_seen;
    QDeadlineTimer m_deadline;
    bool m_expected;
    bool m_live = true;
    QTimer m_timer;
};

// Chooses a key in the picker through its widgets: the mode radio, then
// the tonic entry whose text starts with `tonic` and a space ("F#" and not
// "F").
bool pickKey(QDialog *dialog, const QString &tonic, bool minor)
{
    auto *combo = dialog->findChild<QComboBox *>(QStringLiteral("keyTonic"));
    auto *radio = dialog->findChild<QRadioButton *>(minor ? QStringLiteral("keyMinor")
                                                          : QStringLiteral("keyMajor"));
    if (!combo || !radio)
        return false;
    radio->click();
    for (int i = 0; i < combo->count(); i++) {
        if (combo->itemText(i).startsWith(tonic + QLatin1Char(' '))) {
            combo->setCurrentIndex(i);
            return true;
        }
    }
    return false;
}

QStringList comboTexts(QDialog *dialog)
{
    QStringList out;
    if (auto *combo = dialog->findChild<QComboBox *>(QStringLiteral("keyTonic"))) {
        for (int i = 0; i < combo->count(); i++)
            out << combo->itemText(i);
    }
    return out;
}

const songview::KeyChip *chipAt(const std::vector<songview::KeyChip> &chips, uint64_t tick)
{
    for (const songview::KeyChip &chip : chips) {
        if (chip.tick == tick)
            return &chip;
    }
    return nullptr;
}

// docs/markers/PLAN.md step 3 (M16), in its own standalone SongView on the
// marker-injected song (markers at 0, 2, 4, 5, 6 and 7 bars; no keys).
void checkKeyStrip(const SongInfo &info, uint64_t bar)
{
    QString error;
    SongDocument doc;
    if (!check(doc.load(info, &error), "chips: the song did not load"))
        return;
    auto timeline = doc.buildTimeline(48000.0);
    SongView view;
    view.resize(1280, 700);
    view.setSong(timeline.get(), nullptr);
    view.setDocument(&doc);
    QObject::connect(&doc, &SongDocument::documentChanged, &view, [&] {
        auto rebuilt = doc.buildTimeline(48000.0);
        view.updateSong(rebuilt.get());
        timeline = std::move(rebuilt);
    });
    int keyChanges = 0;
    QObject::connect(&view, &SongView::currentKeyChanged, &view, [&] { keyChanges++; });
    QStringList status;
    QObject::connect(&view, &SongView::statusMessage, &view,
                     [&](const QString &text) { status << text; });
    view.setGridMinDenom(4);
    view.setFollowPlayhead(false);
    view.show();
    view.activateWindow();
    QCoreApplication::processEvents();
    (void)view.grab();

    auto *strip = surfaceNamed(view, QStringLiteral("markerStrip"));
    if (!check(strip != nullptr, "chips: the marker strip is missing"))
        return;
    QUndoStack *undo = doc.undoStack();
    const qreal dpr = strip->devicePixelRatioF();
    const auto xOf = [&](uint64_t tick) { return view.displayX(double(tick), kGutterW, dpr); };
    const qreal midY = strip->height() / 2.0;
    // A chip's centre, from a layout that outlives the lookup.
    const auto chipCenter = [&](uint64_t tick) {
        const std::vector<songview::KeyChip> chips = view.keyChips();
        const songview::KeyChip *chip = chipAt(chips, tick);
        return chip ? chip->rect.center() : QPointF();
    };
    check(view.keySignatures().empty() && !view.currentKey() && view.keyChips().empty() &&
              !view.keyAt(0),
          "chips: the song already has a key");

    // No key yet: the menu offers "Set song key…", which places at tick 0
    // wherever the click was; the picker starts on C major.
    {
        const int before = undo->index();
        bool found = false, seen = false;
        QStringList texts;
        QString title;
        SongKey preset{99, false};
        DialogAnswerer answer1(
            [&](QDialog *d) {
                title = d->windowTitle();
                if (auto *picker = qobject_cast<KeyPickerDialog *>(d))
                    preset = picker->key();
                return pickKey(d, QStringLiteral("A"), true);
            },
            &seen);
        pickNextMenuAction(QStringLiteral("Set song key"), &found, &texts);
        contextMenu(strip, QPointF(xOf(3 * bar) + 5, midY));
        check(found && seen && title == QStringLiteral("Set Song Key") &&
                  preset == SongKey{0, false},
              "chips: Set song key… did not open the picker on C major");
        check(keyList(doc) == std::vector<std::pair<uint64_t, QString>>{{0, "A minor"}} &&
                  undo->index() == before + 1,
              "chips: Set song key… did not set A minor at tick 0 as one step");
        check(!texts.contains(QStringLiteral("Set key here…")),
              "chips: a keyless song offered Set key here…");
        view.commitEditCursor(3 * bar);
        check(view.currentKey() == SongKey{0, true} && view.keyAt(3 * bar) == SongKey{0, true},
              "chips: the view's current key is not the song key");
    }

    // The event list names the key.
    {
        view.setEventListVisible(true);
        auto *chunk = view.findChild<QComboBox *>(QStringLiteral("eventListChunk"));
        auto *table = view.findChild<QTableView *>(QStringLiteral("eventListTable"));
        bool named = false;
        if (chunk && table && table->model()) {
            const int index = chunk->findData(0);
            chunk->setCurrentIndex(index);
            emit chunk->activated(index); // a user's pick (setCurrentIndex alone is not)
            QCoreApplication::processEvents();
            const QAbstractItemModel *model = table->model();
            for (int r = 0; r < model->rowCount() && !named; r++) {
                for (int c = 0; c < model->columnCount(); c++)
                    named = named || model->index(r, c).data().toString() ==
                                         QStringLiteral("Key signature A minor");
            }
        }
        check(named, "chips: the event list does not name the key signature's key");
        view.setEventListVisible(false);
    }

    // A chip and a band at the same tick: the band's label shifts right of
    // the chip, neither hides the other; the chip paints in its colour.
    {
        const std::vector<songview::KeyChip> chips = view.keyChips();
        const std::vector<MarkerBand> bands = view.markerBands();
        const songview::KeyChip *chip = chipAt(chips, 0);
        const MarkerBand *intro = bandAt(bands, 0);
        check(chips.size() == 1 && chip && !chip->rect.isEmpty() &&
                  chip->label == QStringLiteral("Am") &&
                  chip->text == QStringLiteral("Key: A minor"),
              "chips: the song key's chip is not a pill with its short name");
        if (chip && intro) {
            check(intro->label == QStringLiteral("Intro") &&
                      intro->labelRect.left() >= chip->rect.right() &&
                      !intro->labelRect.intersects(chip->rect) && chip->rect.left() > intro->x0,
                  "chips: a band label starting at a chip's tick overlaps the chip");
            const QImage image = strip->grab().toImage();
            const QPoint probe(int((chip->rect.left() + 2) * dpr),
                               int(chip->rect.center().y() * dpr));
            check(QColor(image.pixel(probe)) == themes::color(themes::Role::song_view_key_chip),
                  "chips: a chip does not paint in the key chip colour");
        }
    }

    // "Set key here…" on a band: the snapped tick, preset to the key in
    // force; both spellings of an enharmonic pair on offer. Inside the
    // long Bridge band its elided label stops short of the chip.
    const uint64_t midBridge = 4 * bar + bar / 2;
    {
        const int before = undo->index();
        bool found = false, seen = false;
        QStringList texts, majors;
        QString title;
        SongKey preset{99, false};
        DialogAnswerer answer2(
            [&](QDialog *d) {
                title = d->windowTitle();
                if (auto *picker = qobject_cast<KeyPickerDialog *>(d))
                    preset = picker->key();
                const bool ok = pickKey(d, QStringLiteral("Eb"), false);
                majors = comboTexts(d);
                return ok;
            },
            &seen);
        pickNextMenuAction(QStringLiteral("Set key here"), &found, &texts);
        contextMenu(strip, QPointF(xOf(midBridge), midY));
        check(found && seen && title == QStringLiteral("Set Key") && preset == SongKey{0, true},
              "chips: Set key here… did not open the picker on the key in force");
        check(doc.keyAt(midBridge) == SongKey{-3, false} && doc.findKeySig(midBridge, nullptr) &&
                  undo->index() == before + 1,
              "chips: Set key here… did not set the key at the snapped tick as one step");
        // OK on an untouched picker at a new tick restates the key in
        // force: no change, no undo step.
        {
            bool okSeen = false;
            const int at = undo->index();
            DialogAnswerer untouched([](QDialog *) { return true; }, &okSeen);
            found = false;
            pickNextMenuAction(QStringLiteral("Set key here"), &found);
            contextMenu(strip, QPointF(xOf(3 * bar), midY));
            check(found && okSeen && undo->index() == at && !doc.findKeySig(3 * bar, nullptr),
                  "chips: an untouched Set key here… added a key equal to the key in force");
        }
        check(majors.contains(QStringLiteral("F# (6 sharps)")) &&
                  majors.contains(QStringLiteral("Gb (6 flats)")) &&
                  majors.contains(QStringLiteral("C (no sharps or flats)")) && majors.size() == 15,
              "chips: the picker does not offer both spellings of an enharmonic pair");
        const std::vector<songview::KeyChip> chips = view.keyChips();
        const songview::KeyChip *chip = chipAt(chips, midBridge);
        const std::vector<MarkerBand> bands = view.markerBands();
        const MarkerBand *bridge = bandAt(bands, 4 * bar);
        check(chip && bridge && !bridge->label.isEmpty() &&
                  bridge->labelRect.right() <= chip->rect.left() &&
                  !bridge->labelRect.intersects(chip->rect),
              "chips: a band label runs under a chip inside its band");
        check(chip && chip->rect.right() <= xOf(5 * bar) && chip->label == QStringLiteral("Eb"),
              "chips: a chip inside a band does not show its short name short of the next edge");
    }

    // A click on a chip is a band click (the cursor to the region start);
    // a press on the chip beside a band's edge never moves the marker.
    {
        const std::vector<songview::KeyChip> chips = view.keyChips();
        if (const songview::KeyChip *chip = chipAt(chips, midBridge)) {
            view.commitEditCursor(6 * bar + 3);
            click(strip, chip->rect.center());
            check(view.editCursorTick() == 4 * bar,
                  "chips: a click on a chip did not act as a band click");
            // ... and does not focus the marker under it: Delete and F2
            // then leave the markers (and keys) alone.
            const auto markersBefore = markerList(doc);
            const auto keysBefore = keyList(doc);
            click(strip, chip->rect.center());
            key(strip, Qt::Key_Delete);
            if (QWidget *focus = QApplication::focusWidget(); focus && focus != strip)
                key(focus, Qt::Key_Delete);
            key(strip, Qt::Key_F2);
            check(markerList(doc) == markersBefore && keyList(doc) == keysBefore &&
                      !(strip->findChild<QLineEdit *>(QStringLiteral("markerEditor")) &&
                        !strip->findChild<QLineEdit *>(QStringLiteral("markerEditor"))->isHidden()),
                  "chips: a click on a chip focused the marker under it (Delete / F2 acted)");
        }
        if (const songview::KeyChip *chip = chipAt(chips, 0)) {
            const int before = undo->index();
            drag(strip, QPointF(chip->rect.left() + 1, midY),
                 QPointF(chip->rect.left() + 60, midY));
            check(undo->index() == before && markerText(doc, 0) == QStringLiteral("Intro"),
                  "chips: a drag from a chip moved the marker under it");
        }
    }

    // A chip's menu: Change / Remove (and Hide), nothing of the band.
    {
        bool found = false, seen = false;
        QStringList texts;
        QString title;
        SongKey preset{99, false};
        SongKey toMinor{99, false}, back{99, false};
        const int before = undo->index();
        const QPointF at = chipCenter(midBridge);
        DialogAnswerer answer3(
            [&](QDialog *d) {
                title = d->windowTitle();
                auto *picker = qobject_cast<KeyPickerDialog *>(d);
                if (!picker)
                    return false;
                preset = picker->key();
                // A mode switch keeps the tonic and its flat spelling:
                // Eb major -> Eb minor (not D# minor) -> Eb major.
                if (auto *minor = d->findChild<QRadioButton *>(QStringLiteral("keyMinor")))
                    minor->click();
                toMinor = picker->key();
                if (auto *major = d->findChild<QRadioButton *>(QStringLiteral("keyMajor")))
                    major->click();
                back = picker->key();
                return pickKey(d, QStringLiteral("Gb"), false);
            },
            &seen);
        pickNextMenuAction(QStringLiteral("Change key"), &found, &texts);
        contextMenu(strip, at);
        check(found && seen && title == QStringLiteral("Change Key") &&
                  preset == SongKey{-3, false},
              "chips: Change key… did not open the picker on the chip's key");
        check(texts == QStringList{QStringLiteral("Change key…"), QStringLiteral("Remove key"),
                                   QStringLiteral("Add marker here…"),
                                   QStringLiteral("Hide Markers")},
              "chips: a chip's menu is not Change / Remove / Add marker here / Hide");
        check(toMinor == SongKey{-6, true} && back == SongKey{-3, false},
              "chips: the picker's mode switch lost the tonic or its flat spelling");
        check(doc.keyAt(midBridge) == SongKey{-6, false} && undo->index() == before + 1 &&
                  chipAt(view.keyChips(), midBridge) &&
                  chipAt(view.keyChips(), midBridge)->text == QStringLiteral("Key: Gb major"),
              "chips: Change key… did not change the key as one step");
        // Cancel writes nothing.
        seen = false;
        DialogAnswerer answer4([&](QDialog *d) { return !pickKey(d, QStringLiteral("D"), false); },
                               &seen);
        pickNextMenuAction(QStringLiteral("Change key"), &found);
        contextMenu(strip, at);
        check(seen && undo->index() == before + 1 && doc.keyAt(midBridge) == SongKey{-6, false},
              "chips: a cancelled picker wrote a key");
        // Changing a key to the one in force before it is an explicit
        // choice: written.
        {
            bool sameSeen = false;
            DialogAnswerer same([](QDialog *d) { return pickKey(d, QStringLiteral("A"), true); },
                                &sameSeen);
            pickNextMenuAction(QStringLiteral("Change key"), &found);
            contextMenu(strip, at);
            check(sameSeen && undo->index() == before + 2 &&
                      doc.keyAt(midBridge) == SongKey{0, true} &&
                      doc.findKeySig(midBridge, nullptr),
                  "chips: changing a key to the one in force before it was not written");
            undo->undo();
        }
        // Remove.
        pickNextMenuAction(QStringLiteral("Remove key"), &found);
        contextMenu(strip, at);
        check(found && !doc.findKeySig(midBridge, nullptr) && undo->index() == before + 2 &&
                  !chipAt(view.keyChips(), midBridge),
              "chips: Remove key did not remove the key as one step");
        undo->undo();
        check(doc.keyAt(midBridge) == SongKey{-6, false}, "chips: undoing Remove key failed");
    }

    // A double-click on a chip opens its picker.
    {
        bool seen = false;
        QString title;
        DialogAnswerer answer5(
            [&](QDialog *d) {
                title = d->windowTitle();
                return false;
            },
            &seen);
        doubleClick(strip, chipCenter(0));
        check(seen && title == QStringLiteral("Change Key"),
              "chips: double-clicking a chip did not open its picker");
    }

    // Modes: the picker's Mode list holds the quality's modes, the default
    // first; switching the quality refills it and resets it to the default;
    // a moded key presets it; the strip, the event list and the no-change
    // rule for a new key all see the mode.
    {
        const auto items = [](QComboBox *combo) {
            QStringList out;
            for (int i = 0; combo && i < combo->count(); i++)
                out << combo->itemText(i);
            return out;
        };
        const QStringList wantMajor{QStringLiteral("Ionian (major)"), QStringLiteral("Lydian"),
                                    QStringLiteral("Mixolydian")};
        const QStringList wantMinor{QStringLiteral("Aeolian (natural minor)"),
                                    QStringLiteral("Dorian"), QStringLiteral("Phrygian"),
                                    QStringLiteral("Locrian")};
        const int before = undo->index();
        bool seen = false;
        QStringList majorModes, minorModes;
        int majorIndex = -1, minorIndex = -1;
        SongKey lydian{99, false}, toMinor{99, false};
        DialogAnswerer pick(
            [&](QDialog *d) {
                auto *picker = qobject_cast<KeyPickerDialog *>(d);
                auto *mode = d->findChild<QComboBox *>(QStringLiteral("keyMode"));
                auto *minor = d->findChild<QRadioButton *>(QStringLiteral("keyMinor"));
                if (!picker || !mode || !minor)
                    return false;
                majorModes = items(mode);
                majorIndex = mode->currentIndex();
                mode->setCurrentIndex(mode->findData(int(KeyMode::Lydian)));
                lydian = picker->key();
                minor->click();
                minorModes = items(mode);
                minorIndex = mode->currentIndex();
                toMinor = picker->key();
                if (!pickKey(d, QStringLiteral("D"), true))
                    return false;
                mode->setCurrentIndex(mode->findData(int(KeyMode::Dorian)));
                return true;
            },
            &seen);
        view.editKeyAt(midBridge);
        check(seen && majorModes == wantMajor && majorIndex == 0 && minorModes == wantMinor &&
                  minorIndex == 0,
              "modes: the picker's Mode list is not the quality's modes, the default first");
        check(lydian == SongKey{-6, false, KeyMode::Lydian} && toMinor == SongKey{3, true},
              "modes: the picker's key() lost the mode, or a quality switch kept it");
        const SongKey dDorian{-1, true, KeyMode::Dorian};
        check(doc.keyAt(midBridge) == dDorian && undo->index() == before + 1 &&
                  chipAt(view.keyChips(), midBridge) &&
                  chipAt(view.keyChips(), midBridge)->text == QStringLiteral("Key: D Dorian"),
              "modes: the picker did not write D Dorian as one step");
        view.commitEditCursor(midBridge + 1);
        check(view.currentKey() == dDorian, "modes: the view's current key lost the mode");
        view.commitEditCursor(midBridge + 2);
        const songview::KeyReadout readout = view.markerKeyReadout();
        check(readout.text.contains(QStringLiteral("Dor")) && readout.tick == midBridge,
              "modes: the gutter readout does not show the mode");

        // A moded key presets the picker; a quality switch from it resets
        // the mode.
        bool presetSeen = false;
        SongKey preset{99, false}, switched{99, false};
        QString presetText;
        DialogAnswerer again(
            [&](QDialog *d) {
                auto *picker = qobject_cast<KeyPickerDialog *>(d);
                auto *mode = d->findChild<QComboBox *>(QStringLiteral("keyMode"));
                auto *major = d->findChild<QRadioButton *>(QStringLiteral("keyMajor"));
                if (!picker || !mode || !major)
                    return false;
                preset = picker->key();
                presetText = mode->currentText();
                major->click();
                switched = picker->key();
                return false;
            },
            &presetSeen);
        view.editKeyAt(midBridge);
        check(presetSeen && preset == dDorian && presetText == QStringLiteral("Dorian") &&
                  switched == SongKey{2, false} && undo->index() == before + 1,
              "modes: a moded key did not preset the picker, or Major kept Dorian");

        // The event list names the mode.
        {
            view.setEventListVisible(true);
            auto *chunk = view.findChild<QComboBox *>(QStringLiteral("eventListChunk"));
            auto *table = view.findChild<QTableView *>(QStringLiteral("eventListTable"));
            bool named = false;
            if (chunk && table && table->model()) {
                const int index = chunk->findData(0);
                chunk->setCurrentIndex(index);
                emit chunk->activated(index);
                QCoreApplication::processEvents();
                const QAbstractItemModel *model = table->model();
                for (int r = 0; r < model->rowCount() && !named; r++) {
                    for (int c = 0; c < model->columnCount(); c++)
                        named = named || model->index(r, c).data().toString() ==
                                             QStringLiteral("Key signature D Dorian");
                }
            }
            check(named, "modes: the event list does not name the key's mode");
            view.setEventListVisible(false);
        }

        // A new key where only the mode differs from the key in force is a
        // change; the untouched preset (the same mode) is not.
        const uint64_t later = midBridge + bar / 4;
        bool untouchedSeen = false;
        DialogAnswerer untouched([](QDialog *) { return true; }, &untouchedSeen);
        view.editKeyAt(later);
        check(untouchedSeen && undo->index() == before + 1 && !doc.findKeySig(later, nullptr),
              "modes: an untouched picker restated the moded key in force");
        bool naturalSeen = false;
        DialogAnswerer natural(
            [](QDialog *d) {
                auto *mode = d->findChild<QComboBox *>(QStringLiteral("keyMode"));
                if (!mode)
                    return false;
                mode->setCurrentIndex(mode->findData(int(KeyMode::Natural)));
                return true;
            },
            &naturalSeen);
        view.editKeyAt(later);
        check(naturalSeen && undo->index() == before + 2 && doc.findKeySig(later, nullptr) &&
                  doc.keyAt(later) == SongKey{-1, true},
              "modes: a new key differing only in mode from the key in force was not written");
        undo->undo();
        undo->undo();
        check(undo->index() == before && doc.keyAt(midBridge) == SongKey{-6, false},
              "modes: undoing the mode edits failed");
    }

    // currentKey follows the edit cursor; currentKeyChanged fires when the
    // key in force changes, never for a same-key crossing or a note edit.
    {
        view.commitEditCursor(bar);
        keyChanges = 0;
        view.commitEditCursor(midBridge + 1);
        check(view.currentKey() == SongKey{-6, false} && keyChanges == 1,
              "chips: crossing a key change did not announce the new key once");
        view.commitEditCursor(midBridge + 2);
        check(keyChanges == 1, "chips: a cursor move inside one key announced a change");
        const int notesBefore = undo->index();
        doc.addNote(0, midBridge + bar / 4, 60, uint32_t(bar / 8), 100);
        check(undo->index() == notesBefore + 1 && keyChanges == 1,
              "chips: a note edit announced a key change");
        undo->undo();
        // A same-key change at 2 bars: crossing it changes nothing.
        doc.setKey(2 * bar, SongKey{0, true});
        view.commitEditCursor(bar);
        keyChanges = 0;
        view.commitEditCursor(3 * bar);
        check(keyChanges == 0 && view.currentKey() == SongKey{0, true},
              "chips: crossing a change to the same key announced a change");
        // A key edit changing the key in force: announced once.
        doc.setKey(2 * bar, SongKey{2, false});
        check(keyChanges == 1 && view.currentKey() == SongKey{2, false},
              "chips: a key edit under the cursor did not announce the new key once");
        undo->undo();
        undo->undo();
        check(view.currentKey() == SongKey{0, true}, "chips: undo did not restore the current key");
    }

    // Two keys a tick apart: the first chip is clipped to a bare one, the
    // second shows in full beside it.
    {
        const int before = undo->index();
        // About 10 px apart: room for a bare chip, not for any text.
        const uint64_t gap = std::max<uint64_t>(1, uint64_t(std::lround(10.0 / view.pxPerTick())));
        doc.setKey(6 * bar, SongKey{1, false});
        doc.setKey(6 * bar + gap, SongKey{2, false});
        const std::vector<songview::KeyChip> chips = view.keyChips();
        const songview::KeyChip *a = chipAt(chips, 6 * bar);
        const songview::KeyChip *b = chipAt(chips, 6 * bar + gap);
        check(a && b && a->label.isEmpty() && !a->rect.isEmpty() &&
                  b->label == b->key.shortName() && a->rect.right() <= b->rect.left(),
              "chips: a chip crowded by the next one was not cut back");
        // A chip a few pixels before a marker edge stops short of it,
        // elided or bare.
        const uint64_t edgeGap =
            std::max<uint64_t>(1, uint64_t(std::lround(12.0 / view.pxPerTick())));
        doc.setKey(5 * bar - edgeGap, SongKey{5, true});
        const std::vector<songview::KeyChip> near = view.keyChips();
        const songview::KeyChip *c = chipAt(near, 5 * bar - edgeGap);
        check(c && !c->rect.isEmpty() && c->rect.right() <= xOf(5 * bar) &&
                  c->label != QStringLiteral("G#m") &&
                  (c->label.isEmpty() || c->label.endsWith(QChar(0x2026))),
              "chips: a chip runs over the next marker's edge instead of eliding");
        while (undo->index() > before)
            undo->undo();
    }

    // Off-screen chips: laid out by tick, no rect, no text work.
    {
        view.zoomAroundContentX(8.0, 0.0);
        view.goToStart();
        std::vector<songview::KeyChip> chips = view.keyChips();
        const songview::KeyChip *late = chipAt(chips, midBridge);
        check(late && xOf(midBridge) > strip->width() && late->rect.isEmpty() &&
                  late->label.isEmpty() && late->text == QStringLiteral("Key: Gb major"),
              "chips: a chip past the right edge was laid out");
        view.ensureTickVisible(midBridge + bar / 4);
        chips = view.keyChips();
        const songview::KeyChip *first = chipAt(chips, 0);
        check(first && xOf(0) < kGutterW && first->rect.isEmpty() && first->label.isEmpty(),
              "chips: a chip left of the timeline was laid out");
        view.zoomAroundContentX(1.0 / 8.0, 0.0);
        view.goToStart();
        // Scrolled just past the song-key chip, the next marker edge still
        // on screen: the chip is off the left edge, so no rect.
        chips = view.keyChips();
        const songview::KeyChip *start = chipAt(chips, 0);
        const qreal w0 = start ? start->rect.width() : 0;
        QScrollBar *hbar = nullptr;
        for (QScrollBar *sb : view.findChildren<QScrollBar *>()) {
            if (sb->orientation() == Qt::Horizontal && sb->maximum() > 0)
                hbar = sb;
        }
        bool placed = false;
        for (int v = hbar ? hbar->value() : 0; hbar && v <= hbar->maximum() && !placed; v++) {
            hbar->setValue(v);
            placed = xOf(0) + 2 + w0 < kGutterW - 2 && xOf(2 * bar) > kGutterW + 10;
        }
        chips = view.keyChips();
        start = chipAt(chips, 0);
        check(placed && w0 > 0 && start && start->rect.isEmpty() && start->label.isEmpty(),
              "chips: a chip scrolled just off the left edge was laid out");
        view.goToStart();
    }

    // Past the song end: no key there, and the status line says why.
    {
        const uint64_t limit = doc.markerTickLimit();
        status.clear();
        const int before = undo->index();
        check(!view.editKeyAt(limit + bar) && undo->index() == before && !status.isEmpty() &&
                  status.last() ==
                      QStringLiteral("Keys can't go past the end of the song's shortest track."),
              "chips: a key past the song end was not refused with a message");
    }

    // A locked song: no key items, no picker.
    {
        doc.setLocked(true);
        bool found = true;
        QStringList texts;
        pickNextMenuAction(QStringLiteral("Set key"), &found, &texts);
        contextMenu(strip, QPointF(xOf(3 * bar), midY));
        check(!found && !texts.contains(QStringLiteral("Set key here…")),
              "chips: a locked song offered Set key here…");
        texts.clear();
        const QPointF at = chipCenter(0);
        pickNextMenuAction(QStringLiteral("Change key"), &found, &texts);
        contextMenu(strip, at);
        check(!found && !texts.contains(QStringLiteral("Remove key")),
              "chips: a locked song's chip offered Change / Remove");
        bool seen = false;
        DialogAnswerer answer6([](QDialog *) { return false; }, &seen, 300, false);
        doubleClick(strip, at);
        QElapsedTimer wait;
        wait.start();
        while (wait.elapsed() < 400)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        check(!seen, "chips: a locked song's chip double-click opened the key picker");
        seen = false;
        DialogAnswerer answer7([](QDialog *d) { return pickKey(d, QStringLiteral("D"), false); },
                               &seen, 1000, false);
        const int before = undo->index();
        const bool wrote = view.editKeyAt(0);
        check(!wrote && doc.keyAt(0) == SongKey{0, true} && undo->index() == before,
              "chips: a locked song's editKeyAt opened the picker or wrote a key");
        wait.restart();
        while (wait.elapsed() < 1100)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        check(!seen, "chips: a locked song opened the key picker");
        doc.setLocked(false);
    }
}

// ------------------------------------------------------------ chord bands

// One auditionNoteTimed emission.
struct Emitted {
    int track;
    int key;
    int velocity;
    quint32 samples;
    int volume;
    int pan;
    qint64 ms; // since the recorder started
};

// Records a view's auditionNoteTimed emissions while alive.
class EmitRecorder
{
  public:
    explicit EmitRecorder(SongView *view)
    {
        m_clock.start();
        m_conn = QObject::connect(
            view, &SongView::auditionNoteTimed, view,
            [this](int track, int key, int velocity, quint32 samples, int volume, int pan) {
                list.push_back({track, key, velocity, samples, volume, pan, m_clock.elapsed()});
            });
    }
    ~EmitRecorder() { QObject::disconnect(m_conn); }
    EmitRecorder(const EmitRecorder &) = delete;
    EmitRecorder &operator=(const EmitRecorder &) = delete;
    std::vector<int> keys(bool releases = false) const
    {
        std::vector<int> out;
        for (const Emitted &e : list) {
            if ((e.velocity == 0) == releases)
                out.push_back(e.key);
        }
        return out;
    }
    std::vector<Emitted> list;

  private:
    QElapsedTimer m_clock;
    QMetaObject::Connection m_conn;
};

void waitMs(int ms)
{
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms)
        QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents, 5);
}

// The chord audition's length (M10): a beat at the tempo at tick, clamped
// to 0.4-1.2 s, in the timeline's samples.
quint32 chordAuditionSamples(const MidiTimeline &timeline, uint64_t tick)
{
    const double beat = double(timeline.sampleForTick(tick + timeline.ticksPerBeat) -
                               timeline.sampleForTick(tick)) /
                        timeline.sampleRate;
    return quint32(std::llround(std::clamp(beat, 0.4, 1.2) * timeline.sampleRate));
}

// docs/markers/PLAN.md step 4 in a standalone SongView (no voicegroup, so
// every voice is a poly one): chord bands, derived numerals and names,
// tint, glyph, elision, tooltip, currentChord, and the click audition's
// notes and gates.
// ------------------------------------------------------- usability fixes

// The key path a real keyboard takes (QtTest's qtestkeyboard.h uses the
// same entry): the shortcut map first, then the window's focus widget, the
// event propagating to its parents while ignored. QCoreApplication::
// sendEvent to the editor skips the shortcut map, and QLineEdit text
// helpers never send the bare modifier presses that once closed the marker
// editor.
void realKey(QWidget *w, QEvent::Type type, int k, Qt::KeyboardModifiers mods = Qt::NoModifier,
             const QString &text = QString())
{
    // No native window would mean no shortcut map: the check would not be
    // the path a keyboard takes.
    QWindow *window = w->window()->windowHandle();
    if (check(window != nullptr, "realKey: the widget's window has no native window"))
        qt_handleKeyEvent(window, type, k, mods, text);
}

void realClick(QWidget *w, int k, Qt::KeyboardModifiers mods = Qt::NoModifier,
               const QString &text = QString())
{
    realKey(w, QEvent::KeyPress, k, mods, text);
    realKey(w, QEvent::KeyRelease, k, mods, text);
}

// Types text one character at a time, a capital with Shift held around it
// as a keyboard sends it (Shift down, the letter, Shift up).
void realType(QWidget *w, const QString &text)
{
    for (const QChar c : text) {
        const bool upper = c.isUpper();
        const int k = c.isLetter() ? Qt::Key_A + (c.toUpper().unicode() - 'A') : c.unicode();
        if (upper)
            realKey(w, QEvent::KeyPress, Qt::Key_Shift, Qt::ShiftModifier);
        realClick(w, k, upper ? Qt::ShiftModifier : Qt::NoModifier, QString(c));
        if (upper)
            realKey(w, QEvent::KeyRelease, Qt::Key_Shift, Qt::NoModifier);
    }
}

// The 2026-12-21 usability fixes (docs/markers/PLAN.md "As built:
// usability fixes"), in a standalone SongView on the marker-injected song.
void checkUsability(const SongInfo &info, uint64_t bar)
{
    QString error;
    SongDocument doc;
    if (!check(doc.load(info, &error), "usability: the song did not load"))
        return;
    auto timeline = doc.buildTimeline(48000.0);
    SongView view;
    view.resize(1280, 700);
    view.setSong(timeline.get(), nullptr);
    view.setDocument(&doc);
    QObject::connect(&doc, &SongDocument::documentChanged, &view, [&] {
        auto rebuilt = doc.buildTimeline(48000.0);
        view.updateSong(rebuilt.get());
        timeline = std::move(rebuilt);
    });
    view.setGridMinDenom(4);
    view.setFollowPlayhead(false);
    view.show();
    view.activateWindow();
    QCoreApplication::processEvents();
    (void)view.grab();

    auto *strip = surfaceNamed(view, QStringLiteral("markerStrip"));
    if (!check(strip != nullptr, "usability: the marker strip is missing"))
        return;
    QUndoStack *undo = doc.undoStack();
    const int base = undo->index();
    const qreal dpr = strip->devicePixelRatioF();
    const auto xOf = [&](uint64_t tick) { return view.displayX(double(tick), kGutterW, dpr); };
    const qreal midY = strip->height() / 2.0;
    const uint64_t beat = bar / 4;
    const auto editor = [&] {
        return strip->findChild<QLineEdit *>(QStringLiteral("markerEditor"));
    };
    const auto editorOpen = [&] { return editor() && !editor()->isHidden(); };
    const auto chipCopy = [&](uint64_t tick) {
        const std::vector<songview::KeyChip> chips = view.keyChips();
        const songview::KeyChip *chip = chipAt(chips, tick);
        return chip ? *chip : songview::KeyChip();
    };

    // 1. Modifier keys never close the inline editor: a bare Shift, Ctrl,
    // Alt or Meta press and release, arrows it cannot use, then a capital
    // typed the way a keyboard sends it; Ctrl+A / C / V / Z stay its own.
    {
        const qreal x = xOf(2 * bar) + 0.6 * (xOf(3 * bar) - xOf(2 * bar)) + 3;
        const uint64_t want = view.snapTick(view.tickAtContentX(x - kGutterW));
        const int before = undo->index();
        doubleClick(strip, QPointF(x, midY));
        QLineEdit *ed = editorOpen() ? editor() : nullptr;
        if (check(ed && QApplication::focusWidget() == ed && !doc.findMarker(want, nullptr),
                  "usability: the editor did not open with the keyboard")) {
            const auto stillOpen = [&] {
                return editorOpen() && QApplication::focusWidget() == ed;
            };
            bool ok = true;
            for (const auto &[k, m] :
                 {std::pair<int, Qt::KeyboardModifiers>{Qt::Key_Shift, Qt::ShiftModifier},
                  {Qt::Key_Control, Qt::ControlModifier},
                  {Qt::Key_Alt, Qt::AltModifier},
                  {Qt::Key_Meta, Qt::MetaModifier}}) {
                realKey(ed, QEvent::KeyPress, k, m);
                ok = ok && stillOpen();
                realKey(ed, QEvent::KeyRelease, k, Qt::NoModifier);
                ok = ok && stillOpen();
            }
            check(ok, "usability: a bare modifier key closed the marker editor");
            for (const int k : {Qt::Key_Up, Qt::Key_Down, Qt::Key_PageUp})
                realClick(ed, k);
            check(stillOpen(), "usability: an arrow key closed the marker editor");
            realType(ed, QStringLiteral("Am7"));
            check(stillOpen() && ed->text() == QStringLiteral("Am7") && undo->index() == before,
                  "usability: Shift, A, Shift up, m, 7 did not type Am7 in the open editor");
            realKey(ed, QEvent::KeyPress, Qt::Key_Control, Qt::ControlModifier);
            realClick(ed, Qt::Key_A, Qt::ControlModifier);
            const bool all = ed->selectedText() == QStringLiteral("Am7");
            realClick(ed, Qt::Key_C, Qt::ControlModifier);
            realKey(ed, QEvent::KeyRelease, Qt::Key_Control, Qt::NoModifier);
            realClick(ed, Qt::Key_End);
            realKey(ed, QEvent::KeyPress, Qt::Key_Control, Qt::ControlModifier);
            realClick(ed, Qt::Key_V, Qt::ControlModifier);
            const bool pasted = ed->text() == QStringLiteral("Am7Am7");
            realClick(ed, Qt::Key_Z, Qt::ControlModifier);
            realKey(ed, QEvent::KeyRelease, Qt::Key_Control, Qt::NoModifier);
            check(stillOpen() && all && pasted && ed->text() == QStringLiteral("Am7") &&
                      undo->index() == before,
                  "usability: Ctrl+A / C / V / Z in the editor did not stay the editor's");
            realClick(ed, Qt::Key_Return);
            check(!editorOpen() && markerText(doc, want) == QStringLiteral("Am7") &&
                      undo->index() == before + 1,
                  "usability: Return did not commit the typed Am7 as one step");
            undo->undo();
        }
        // Escape still cancels, after a Shift.
        doubleClick(strip, QPointF(x, midY));
        if (editorOpen()) {
            realType(editor(), QStringLiteral("X"));
            realClick(editor(), Qt::Key_Escape);
        }
        check(!editorOpen() && !doc.findMarker(want, nullptr) && undo->index() == before,
              "usability: Escape after a capital did not cancel the editor");
    }

    // 2a. The compact pill: the key's short name, narrow, the full name in
    // its tooltip.
    check(doc.setKey(0, SongKey{0, true}) && doc.setKey(3 * bar, SongKey{-3, false}),
          "usability: the keys were not set");
    const int withKeys = undo->index();
    {
        const QFontMetricsF fm(typography::caption(strip->font()));
        const songview::KeyChip am = chipCopy(0);
        const songview::KeyChip eb = chipCopy(3 * bar);
        check(am.label == QStringLiteral("Am") && am.text == QStringLiteral("Key: A minor") &&
                  eb.label == QStringLiteral("Eb") && !am.rect.isEmpty() &&
                  am.rect.width() < fm.horizontalAdvance(QStringLiteral("Key: A")) &&
                  am.rect.left() > xOf(0),
              "usability: the song key's pill is not a narrow \"Am\" right of its edge");
        check(view.markerToolTip(am.rect.center()).contains(QStringLiteral("Key: A minor")),
              "usability: the pill's tooltip does not name the full key");
        const QImage image = strip->grab().toImage();
        const QPoint probe(int((am.rect.left() + 2) * dpr), int(am.rect.center().y() * dpr));
        check(QColor(image.pixel(probe)) == themes::color(themes::Role::song_view_key_chip),
              "usability: the pill does not paint in the key chip colour");
    }

    // 2c. A marker at the song key's tick: double-click just right of the
    // pill adds one there; its label lays out after the pill.
    check(doc.deleteMarker(0) && !doc.findMarker(0, nullptr),
          "usability: the tick-0 marker was not removed");
    const int noIntro = undo->index();
    {
        // The pill covers the grid lines just after tick 0: a spot within
        // a snap cell right of it means the key's tick.
        const songview::KeyChip am = chipCopy(0);
        const qreal x = am.rect.right() + 3;
        const qreal cell = double(view.snapTicksAt(0)) * view.pxPerTick();
        check(view.snapTick(view.tickAtContentX(x - kGutterW)) > 0 && cell > 3,
              "usability: the probe right of the pill already snaps to tick 0");
        doubleClick(strip, QPointF(x, midY));
        check(editorOpen() && editor()->text().isEmpty(),
              "usability: double-clicking right of the pill did not open a new marker's editor");
        if (editorOpen()) {
            realType(editor(), QStringLiteral("Intro"));
            realClick(editor(), Qt::Key_Return);
        }
        DocKeySig sig;
        check(markerText(doc, 0) == QStringLiteral("Intro") && doc.findKeySig(0, &sig) &&
                  sig.key == SongKey{0, true} && undo->index() == noIntro + 1,
              "usability: a marker was not added at the song key's tick");
        const std::vector<MarkerBand> bands = view.markerBands();
        const MarkerBand *intro = bandAt(bands, 0);
        check(intro && intro->label == QStringLiteral("Intro") &&
                  intro->labelRect.left() >= chipCopy(0).rect.right(),
              "usability: a marker's label at a key's tick does not follow the pill");
        undo->undo();
        // Past that cell, the grid as everywhere.
        const qreal far = am.rect.right() + cell + 2 * view.snapTicksAt(0) * view.pxPerTick();
        const uint64_t want = view.snapTick(view.tickAtContentX(far - kGutterW));
        doubleClick(strip, QPointF(far, midY));
        if (editorOpen()) {
            realType(editor(), QStringLiteral("Far"));
            realClick(editor(), Qt::Key_Return);
        }
        check(want > 0 && markerText(doc, want) == QStringLiteral("Far") &&
                  !doc.findMarker(0, nullptr),
              "usability: a double-click past the pill's cell did not snap to the grid");
        undo->undo();
    }

    // 2c'. Placement beside the pill: its right edge stands in for the
    // key's tick up to the first grid line visible right of it, the nearer
    // winning; a visible line is always reachable. Alt uses the clock grid.
    {
        // A double-click at x (Alt for the fine grid) naming the new
        // marker; the tick it landed on, or -1. Undone again.
        const auto addAt = [&](qreal x, bool alt) -> int64_t {
            const Qt::KeyboardModifiers mods = alt ? Qt::AltModifier : Qt::NoModifier;
            const QPointF pos(x, midY);
            sendMouse(strip, QEvent::MouseButtonPress, pos, Qt::LeftButton, mods);
            sendMouse(strip, QEvent::MouseButtonRelease, pos, Qt::LeftButton, mods);
            sendMouse(strip, QEvent::MouseButtonDblClick, pos, Qt::LeftButton, mods);
            sendMouse(strip, QEvent::MouseButtonRelease, pos, Qt::LeftButton, mods);
            if (!editorOpen())
                return -1;
            const auto before = markerList(doc);
            realType(editor(), QStringLiteral("Probe"));
            realClick(editor(), Qt::Key_Return);
            int64_t at = -1;
            for (const DocMarker &m : doc.markers()) {
                if (m.text == QStringLiteral("Probe"))
                    at = int64_t(m.tick);
            }
            if (at >= 0)
                undo->undo();
            return at;
        };
        // The first snap line (or fine line) at or right of the pill.
        const auto firstLine = [&](bool fine) {
            const qreal edge = chipCopy(0).rect.right();
            const uint64_t g = fine ? view.fineGridTicks() : view.snapTicksAt(0);
            uint64_t t = g;
            while (xOf(t) < edge)
                t += g;
            return t;
        };
        // Default zoom, no minimum note value: the visible line right of
        // the pill (a beat line here) is reachable a hair past it; a spot
        // nearer the pill is the key's tick.
        view.setGridMinDenom(0);
        {
            const qreal edge = chipCopy(0).rect.right();
            const uint64_t line = firstLine(false);
            check(xOf(line) - edge > 4, "usability: no room between the pill and the next line");
            check(addAt(xOf(line) + 0.8, false) == int64_t(line),
                  "usability: a double-click on the visible line right of the pill missed it");
            check(addAt(edge + 1, false) == 0,
                  "usability: a double-click hard right of the pill did not take the key's tick");
            check(addAt(xOf(beat) + 0.8, false) == int64_t(beat),
                  "usability: a double-click on beat 2 right of the pill missed it");
            // Alt: the clock grid's lines right of the pill are reachable.
            const uint64_t fine = firstLine(true) + view.fineGridTicks();
            check(fine < line && xOf(fine) > edge && addAt(xOf(fine), true) == int64_t(fine),
                  "usability: Alt+double-click beside the pill missed the clock grid line");
        }
        // Zoomed far in with a quarter-note minimum: one snap cell is wide;
        // the nearer of the pill's edge and the line wins.
        view.setGridMinDenom(4);
        view.zoomAroundContentX(1000.0, 0.0);
        view.goToStart();
        {
            const qreal edge = chipCopy(0).rect.right();
            const uint64_t line = firstLine(false);
            const qreal gap = xOf(line) - edge;
            check(gap > 40 && xOf(line) < strip->width(),
                  "usability: zoomed in, the snap cell right of the pill is not wide");
            check(addAt(edge + 0.4 * gap, false) == 0 &&
                      addAt(edge + 0.6 * gap, false) == int64_t(line) &&
                      addAt(xOf(line) + 1, false) == int64_t(line),
                  "usability: zoomed in, the nearer of the pill and the line did not win");
        }
        view.zoomAroundContentX(1.0 / 1000.0, 0.0);
        view.goToStart();
        check(undo->index() == noIntro, "usability: the placement probes left an edit behind");
    }

    // Set key here… right of the pill sets a key at the snapped line; it
    // never changes the pill's key.
    {
        const qreal x = chipCopy(0).rect.right() + 1;
        const uint64_t want = view.snapTick(view.tickAtContentX(x - kGutterW));
        bool found = false, seen = false;
        QString title;
        {
            DialogAnswerer answer(
                [&](QDialog *d) {
                    title = d->windowTitle();
                    return pickKey(d, QStringLiteral("D"), false);
                },
                &seen);
            pickNextMenuAction(QStringLiteral("Set key here"), &found);
            contextMenu(strip, QPointF(x, midY));
        }
        check(want > 0 && found && seen && title == QStringLiteral("Set Key") &&
                  doc.keyAt(want) == SongKey{2, false} && doc.findKeySig(want, nullptr) &&
                  doc.keyAt(0) == SongKey{0, true} && undo->index() == noIntro + 1,
              "usability: Set key here… right of the pill did not set a key at the snapped line");
        while (undo->index() > noIntro)
            undo->undo();
    }

    // The momentary pencil key held from the roll ends when released into
    // the open editor, which stays open.
    {
        view.activateWindow(); // the picker just had it
        QCoreApplication::processEvents();
        view.focusContent();
        QWidget *content = QApplication::focusWidget();
        const bool prior = view.automationPencilMode();
        if (check(content != nullptr, "usability: the roll has no keyboard")) {
            realKey(content, QEvent::KeyPress, Qt::Key_B, Qt::NoModifier, QStringLiteral("b"));
            const bool held = view.automationPencilMode() != prior;
            doubleClick(strip, QPointF(xOf(2 * bar) + 0.6 * (xOf(3 * bar) - xOf(2 * bar)), midY));
            const bool opened = editorOpen();
            waitMs(600);
            if (opened)
                realKey(editor(), QEvent::KeyRelease, Qt::Key_B, Qt::NoModifier,
                        QStringLiteral("b"));
            check(held && opened && view.automationPencilMode() == prior && editorOpen() &&
                      QApplication::focusWidget() == editor() && editor()->text().isEmpty(),
                  "usability: releasing the held pencil key in the editor did not end the hold");
            if (editorOpen())
                realClick(editor(), Qt::Key_Escape);
        }
        check(undo->index() == noIntro, "usability: the pencil probe wrote something");
    }

    // 2d. The pill's menu: its key, then Add marker here… for its tick.
    {
        bool found = false;
        QStringList texts;
        pickNextMenuAction(QStringLiteral("Add marker here"), &found, &texts);
        contextMenu(strip, chipCopy(0).rect.center());
        check(found &&
                  texts == QStringList{QStringLiteral("Change key…"), QStringLiteral("Remove key"),
                                       QStringLiteral("Add marker here…"),
                                       QStringLiteral("Hide Markers")},
              "usability: the pill's menu is not Change / Remove / Add marker here / Hide");
        check(editorOpen() && editor()->text().isEmpty(),
              "usability: the pill's Add marker here… did not open a new marker's editor");
        if (editorOpen()) {
            realType(editor(), QStringLiteral("C"));
            realClick(editor(), Qt::Key_Return);
        }
        check(markerText(doc, 0) == QStringLiteral("C") && doc.findKeySig(0, nullptr) &&
                  undo->index() == noIntro + 1,
              "usability: the pill's Add marker here… did not add the marker at its tick");
    }

    // With the marker there the menu carries its Rename / Delete / Select
    // region; Select region selects its region.
    {
        bool found = false;
        QStringList texts;
        pickNextMenuAction(QStringLiteral("Select region"), &found, &texts);
        contextMenu(strip, chipCopy(0).rect.center());
        check(found &&
                  texts == QStringList{QStringLiteral("Change key…"), QStringLiteral("Remove key"),
                                       QStringLiteral("Rename \u201CC\u201D…"),
                                       QStringLiteral("Delete \u201CC\u201D"),
                                       QStringLiteral("Select region"),
                                       QStringLiteral("Hide Markers")},
              "usability: the pill's menu does not offer the marker at its tick");
        check(view.timeSelection().startTick == 0 && view.timeSelection().endTick == 2 * bar,
              "usability: the pill menu's Select region did not select the marker's region");
        view.clearTimeSelection();
    }

    // Hit priority beside the pill: the edge's reach left of the pill
    // drags the marker; a Ctrl+double-click on the pill selects the
    // region; a press on the pill never drags.
    {
        const songview::KeyChip am = chipCopy(0);
        const qreal edgeX = xOf(0);
        if (check(edgeX - 2 >= kGutterW, "usability: no room left of the tick-0 edge")) {
            const qreal toX = xOf(bar) + 2;
            const uint64_t want = view.snapTick(view.tickAtContentX(toX - kGutterW));
            const int before = undo->index();
            drag(strip, QPointF(edgeX - 1, midY), QPointF(toX, midY));
            check(want > 0 && markerText(doc, want) == QStringLiteral("C") &&
                      !doc.findMarker(0, nullptr) && doc.findKeySig(0, nullptr) &&
                      undo->index() == before + 1,
                  "usability: the edge beside the pill did not drag the marker");
            undo->undo();
        }
        const int before = undo->index();
        drag(strip, QPointF(am.rect.center().x(), midY), QPointF(am.rect.center().x() + 60, midY));
        check(undo->index() == before && markerText(doc, 0) == QStringLiteral("C"),
              "usability: a drag from the pill moved the marker");
        const QPointF pos = am.rect.center();
        sendMouse(strip, QEvent::MouseButtonPress, pos, Qt::LeftButton, Qt::ControlModifier);
        sendMouse(strip, QEvent::MouseButtonRelease, pos, Qt::LeftButton, Qt::ControlModifier);
        sendMouse(strip, QEvent::MouseButtonDblClick, pos, Qt::LeftButton, Qt::ControlModifier);
        sendMouse(strip, QEvent::MouseButtonRelease, pos, Qt::LeftButton, Qt::ControlModifier);
        check(view.timeSelection().startTick == 0 && view.timeSelection().endTick == 2 * bar &&
                  !editorOpen(),
              "usability: Ctrl+double-click on the pill did not select the marker's region");
        view.clearTimeSelection();
    }
    while (undo->index() > withKeys)
        undo->undo();

    // 2e. Shift+M's command and Add marker from selection at a key's tick.
    {
        view.commitEditCursor(3 * bar);
        view.addMarkerAtEditCursor();
        check(editorOpen() && editor()->text().isEmpty(),
              "usability: add at cursor on a key's tick did not open the editor");
        if (editorOpen()) {
            realType(editor(), QStringLiteral("Pre"));
            realClick(editor(), Qt::Key_Return);
        }
        check(markerText(doc, 3 * bar) == QStringLiteral("Pre") &&
                  doc.findKeySig(3 * bar, nullptr) && undo->index() == withKeys + 1,
              "usability: add at cursor did not add a marker at a key's tick");
        undo->undo();
        int track = -1;
        for (int t = 0; t < 16 && track < 0; t++) {
            if (timeline->tracks[t].used)
                track = t;
        }
        if (check(track >= 0, "usability: no used track")) {
            std::vector<SongView::NoteKey> sel;
            for (const int k : {57, 60, 64}) {
                DocNote existing;
                if (!doc.findNote(track, 3 * bar, uint8_t(k), &existing))
                    doc.addNote(track, 3 * bar, uint8_t(k), uint32_t(beat), 100);
                sel.push_back({uint32_t(3 * bar), uint8_t(k)});
            }
            const int notes = undo->index();
            view.selectTrack(track);
            view.setSelection(sel);
            check(view.addMarkerFromSelection() && editorOpen() &&
                      editor()->text() == QStringLiteral("Am"),
                  "usability: from selection on a key's tick did not open with Am");
            if (editorOpen())
                realClick(editor(), Qt::Key_Return);
            check(markerText(doc, 3 * bar) == QStringLiteral("Am") &&
                      doc.findKeySig(3 * bar, nullptr) && undo->index() == notes + 1,
                  "usability: from selection did not add a marker at a key's tick");
            view.setSelection({});
        }
        while (undo->index() > withKeys)
            undo->undo();
    }

    // 2b. The gutter readout: the key in force at the strip's position,
    // following the edit cursor, playback and key edits; only the gutter
    // repaints for it.
    {
        const auto text = [&] { return view.markerKeyReadout().text; };
        view.commitEditCursor(bar);
        const songview::KeyReadout readout = view.markerKeyReadout();
        // Left in the gutter, clear of the row's "Markers" title.
        check(readout.text == QStringLiteral("Key: A minor") && readout.tick == 0 &&
                  readout.rect.left() >= 0 && readout.rect.right() < kGutterW - 40,
              "usability: the gutter does not read Key: A minor at the start");
        {
            const QImage image = strip->grab().toImage();
            const QColor chrome = themes::color(themes::Role::song_view_timeline_chrome_background);
            bool inked = false;
            for (int x = int(readout.rect.left() * dpr); x < int(readout.rect.right() * dpr); x++)
                inked = inked || QColor(image.pixel(x, int(midY * dpr))) != chrome;
            check(inked, "usability: the gutter readout paints nothing");
        }
        view.commitEditCursor(3 * bar + 5);
        check(text() == QStringLiteral("Key: Eb major") && view.markerKeyReadout().tick == 3 * bar,
              "usability: the gutter did not follow the edit cursor across a key change");
        check(view.markerToolTip(view.markerKeyReadout().rect.center())
                  .contains(QStringLiteral("click to change")),
              "usability: the gutter readout's tooltip does not offer the change");
        // Playback inside one region: crossing the key repaints the gutter
        // and nothing else.
        view.commitEditCursor(2 * bar + beat);
        view.setPlayheadSample(timeline->sampleForTick(2 * bar + beat), true);
        strip->repaint();
        const songview::TimelineSurfaceDiagnostics d0 = strip->diagnostics();
        view.setPlayheadSample(timeline->sampleForTick(3 * bar + beat), true);
        check(text() == QStringLiteral("Key: Eb major"),
              "usability: the gutter did not follow playback across a key change");
        strip->repaint();
        const songview::TimelineSurfaceDiagnostics d1 = strip->diagnostics();
        const quint64 gutterPx = quint64(std::ceil((kGutterW + 8) * dpr)) *
                                 quint64(std::ceil((strip->height() + 8) * dpr));
        check(d1.contentPaintCount == d0.contentPaintCount + 1 &&
                  d1.contentPaintPixelCount > d0.contentPaintPixelCount &&
                  d1.contentPaintPixelCount - d0.contentPaintPixelCount <= gutterPx,
              "usability: a key change during playback repainted more than the gutter");
        view.setPlayheadSample(0, false);
        // Key edits and undo.
        view.commitEditCursor(bar);
        doc.setKey(0, SongKey{1, true});
        check(text() == QStringLiteral("Key: E minor"),
              "usability: the gutter did not follow a key edit");
        undo->undo();
        check(text() == QStringLiteral("Key: A minor"),
              "usability: the gutter did not follow undo");
    }

    // A click on the readout opens the picker on the key in force there;
    // elsewhere in the gutter nothing opens.
    {
        view.commitEditCursor(3 * bar + 5);
        bool seen = false;
        QString title;
        SongKey preset{99, false};
        const int before = undo->index();
        {
            DialogAnswerer answer(
                [&](QDialog *d) {
                    title = d->windowTitle();
                    if (auto *picker = qobject_cast<KeyPickerDialog *>(d))
                        preset = picker->key();
                    return pickKey(d, QStringLiteral("D"), false);
                },
                &seen);
            click(strip, view.markerKeyReadout().rect.center());
        }
        check(seen && title == QStringLiteral("Change Key") && preset == SongKey{-3, false},
              "usability: a click on the gutter readout did not open the picker on its key");
        check(doc.keyAt(3 * bar) == SongKey{2, false} && doc.findKeySig(3 * bar, nullptr) &&
                  undo->index() == before + 1 &&
                  view.markerKeyReadout().text == QStringLiteral("Key: D major"),
              "usability: the gutter readout's picker did not change the key in force");
        undo->undo();
        const songview::KeyReadout readout = view.markerKeyReadout();
        // Its right-click: Change key… for the same key, then Hide.
        {
            bool found = false, menuSeen = false;
            QStringList texts;
            QString menuTitle;
            SongKey menuPreset{99, false};
            {
                DialogAnswerer answer(
                    [&](QDialog *d) {
                        menuTitle = d->windowTitle();
                        if (auto *picker = qobject_cast<KeyPickerDialog *>(d))
                            menuPreset = picker->key();
                        return false;
                    },
                    &menuSeen);
                pickNextMenuAction(QStringLiteral("Change key"), &found, &texts);
                contextMenu(strip, readout.rect.center());
            }
            check(found && menuSeen && menuTitle == QStringLiteral("Change Key") &&
                      menuPreset == SongKey{-3, false} &&
                      texts == QStringList{QStringLiteral("Change key…"),
                                           QStringLiteral("Hide Markers")} &&
                      undo->index() == before,
                  "usability: the gutter readout's menu does not offer Change key… for its key");
        }
        const QPointF off(readout.rect.right() + 6, midY);
        bool stray = false;
        {
            DialogAnswerer none([](QDialog *) { return false; }, &stray, 300, false);
            click(strip, off);
            waitMs(400);
        }
        check(!stray && off.x() < kGutterW,
              "usability: a gutter click off the readout opened a dialog");
        doc.setLocked(true);
        {
            DialogAnswerer none([](QDialog *) { return false; }, &stray, 300, false);
            click(strip, readout.rect.center());
            waitMs(400);
        }
        check(!stray, "usability: a locked song's gutter readout opened the picker");
        {
            bool found = true;
            QStringList texts;
            pickNextMenuAction(QStringLiteral("Change key"), &found, &texts);
            contextMenu(strip, readout.rect.center());
            check(!found && texts == QStringList{QStringLiteral("Hide Markers")},
                  "usability: a locked song's gutter readout menu offered Change key…");
        }
        doc.setLocked(false);
    }

    // No key in force (before the first, or none at all): nothing shown.
    {
        undo->undo();
        undo->undo(); // the two keys
        view.commitEditCursor(bar);
        check(view.keySignatures().empty() && view.markerKeyReadout().text.isEmpty() &&
                  view.markerKeyReadout().rect.isEmpty(),
              "usability: the gutter shows a key in a keyless song");
    }
    while (undo->index() > base)
        undo->undo();
}

void checkChordStrip(const SongInfo &info, uint64_t bar)
{
    QString error;
    SongDocument doc;
    if (!check(doc.load(info, &error), "chords: the song did not load"))
        return;
    auto timeline = doc.buildTimeline(48000.0);
    SongView view;
    view.resize(1280, 700);
    view.setSong(timeline.get(), nullptr);
    view.setDocument(&doc);
    QObject::connect(&doc, &SongDocument::documentChanged, &view, [&] {
        auto rebuilt = doc.buildTimeline(48000.0);
        view.updateSong(rebuilt.get());
        timeline = std::move(rebuilt);
    });
    int chordChanges = 0;
    QObject::connect(&view, &SongView::currentChordChanged, &view, [&] { chordChanges++; });
    view.setGridMinDenom(4);
    view.setFollowPlayhead(false);
    view.show();
    view.activateWindow();
    QCoreApplication::processEvents();
    (void)view.grab();
    auto *strip = surfaceNamed(view, QStringLiteral("markerStrip"));
    if (!check(strip != nullptr, "chords: the marker strip is missing"))
        return;
    QUndoStack *undo = doc.undoStack();
    const qreal midY = strip->height() / 2.0;
    const QString dot = QStringLiteral(" \u00B7 ");

    // Am7 at bar 2, IV half way through Verse A, N.C. in Other chunk.
    const uint64_t am = bar;
    const uint64_t four = 2 * bar + bar / 2;
    const uint64_t nc = 6 * bar + bar / 2;
    const uint64_t verse = 2 * bar;
    check(doc.setMarker(am, QStringLiteral("Am7")) && doc.setMarker(four, QStringLiteral("IV")) &&
              doc.setMarker(nc, QStringLiteral("N.C.")),
          "chords: the chord markers were not added");
    const int keyless = undo->index();
    const auto band = [&](uint64_t tick) {
        const std::vector<MarkerBand> bands = view.markerBands();
        const MarkerBand *b = bandAt(bands, tick);
        return b ? *b : MarkerBand();
    };
    const auto bandPoint = [&](uint64_t tick) {
        const MarkerBand b = band(tick);
        // Right of the label, inside the band, off the edge.
        return QPointF(std::max(b.labelRect.right(), b.x0) + (b.x1 - b.labelRect.right()) / 2,
                       midY);
    };

    // No key: a literal chord is a chord band with no suffix; a numeral is
    // a plain label; N.C. is a chord band with no pitches.
    {
        const MarkerBand a = band(am), iv = band(four), n = band(nc), v = band(verse);
        check(a.chord && *a.chord == *chord::parseChord(QStringLiteral("Am7")) &&
                  a.derived.isEmpty() && a.label == QStringLiteral("Am7") &&
                  !a.glyphRect.isEmpty() && a.labelRect.left() > a.glyphRect.right() &&
                  a.glyphRect.left() >= a.x0,
              "chords: a keyless Am7 band is not a chord band with its glyph and bare label");
        check(!iv.chord && iv.derived.isEmpty() && iv.label == QStringLiteral("IV") &&
                  iv.glyphRect.isEmpty(),
              "chords: a numeral with no key is not a plain label");
        check(n.chord && n.chord->noChord && n.derived.isEmpty() &&
                  n.label == QStringLiteral("N.C.") && !n.glyphRect.isEmpty(),
              "chords: N.C. is not a chord band without a numeral");
        check(!v.chord && v.glyphRect.isEmpty() && v.label == QStringLiteral("Verse A"),
              "chords: a section label became a chord band");
        check(view.markerChord(am) == chord::parseChord(QStringLiteral("Am7")) &&
                  !view.markerChord(four) && !view.markerChord(verse) &&
                  !view.markerChord(am + 1) && view.markerChord(nc) &&
                  view.markerChord(nc)->noChord,
              "chords: markerChord does not resolve the markers");
    }

    // The tint: a chord band paints in the chord band colour, a plain one
    // in the band colour; the glyph paints inside its rect.
    {
        const QImage image = strip->grab().toImage();
        const qreal dpr = image.devicePixelRatio();
        const QColor chordFill = themes::color(themes::Role::song_view_marker_chord_band);
        const QColor plainFill = themes::color(themes::Role::song_view_marker_band);
        const auto at = [&](QPointF p) {
            return QColor(image.pixel(int(p.x() * dpr), int(p.y() * dpr)));
        };
        const MarkerBand a = band(am), v = band(verse), n = band(nc);
        check(chordFill != plainFill && at(QPointF(a.x1 - 4, midY)) == chordFill &&
                  at(QPointF(n.x1 - 4, midY)) == chordFill &&
                  at(QPointF(v.x1 - 4, midY)) == plainFill,
              "chords: a chord band is not tinted, or a plain band is");
        const auto inked = [&](const QRectF &r) {
            int n = 0;
            for (int y = int(r.top() * dpr); y < int(r.bottom() * dpr); y++)
                for (int x = int(r.left() * dpr); x < int(r.right() * dpr); x++)
                    n += QColor(image.pixel(x, y)) != chordFill;
            return n;
        };
        const QRectF glyph = a.glyphRect;
        check(inked(glyph) > 4, "chords: the note glyph did not paint");
        // The same rect further into the band: nothing but the tint.
        check(inked(glyph.translated(a.x1 - 8 - glyph.right(), 0)) == 0,
              "chords: the glyph probe sees ink in an empty band");
    }

    // A key: the literal gains its numeral, the numeral becomes a chord
    // band showing its chord; undo makes it plain again.
    {
        const int changes = chordChanges;
        view.commitEditCursor(four + 1);
        check(!view.currentChord() && chordChanges == changes,
              "chords: a keyless numeral region has a current chord");
        check(doc.setKey(0, SongKey{0, true}), "chords: A minor was not set");
        const MarkerBand a = band(am), iv = band(four), n = band(nc);
        check(a.derived == QStringLiteral("i7") && a.label == QStringLiteral("Am7") + dot + "i7",
              "chords: Am7 in A minor does not show i7");
        check(iv.chord && chord::chordName(*iv.chord) == QStringLiteral("D") &&
                  iv.derived == QStringLiteral("D") &&
                  iv.label == QStringLiteral("IV") + dot + "D" && !iv.glyphRect.isEmpty(),
              "chords: IV in A minor is not a D chord band");
        check(n.derived.isEmpty() && n.label == QStringLiteral("N.C."),
              "chords: N.C. gained a numeral");
        check(view.currentChord() &&
                  chord::chordName(*view.currentChord()) == QStringLiteral("D") &&
                  chordChanges == changes + 1,
              "chords: a key did not make the numeral region's chord current, once");
        // A flat key respells it: IV in F major is Bb.
        check(doc.setKey(0, SongKey{-1, false}), "chords: F major was not set");
        check(band(four).label == QStringLiteral("IV") + dot + "Bb" &&
                  band(am).label == QStringLiteral("Am7") + dot + "iii7" &&
                  chord::chordName(*view.currentChord()) == QStringLiteral("Bb") &&
                  chordChanges == changes + 2,
              "chords: a key change did not re-resolve the numeral (Bb, iii7)");
        // A key change elsewhere: nothing current changes.
        check(doc.setKey(5 * bar, SongKey{2, false}) && chordChanges == changes + 2,
              "chords: a later key change announced a chord change");
        undo->undo();
        undo->undo();
        check(band(four).derived == QStringLiteral("D") && chordChanges == changes + 3,
              "chords: undoing the key change did not go back to D");
        undo->undo();
        check(!band(four).chord && band(four).label == QStringLiteral("IV") &&
                  band(am).label == QStringLiteral("Am7") && !view.currentChord() &&
                  chordChanges == changes + 4 && undo->index() == keyless,
              "chords: undoing the key did not make the numeral plain again");
        undo->redo();
        check(band(four).chord && band(four).derived == QStringLiteral("D"),
              "chords: redoing the key did not make IV a chord again");
        // The current chord follows the cursor; a rename re-resolves it.
        view.commitEditCursor(am);
        check(view.currentChord() && *view.currentChord() == *chord::parseChord("Am7") &&
                  chordChanges == changes + 6,
              "chords: the cursor in the Am7 region did not make it current");
        view.commitEditCursor(am + 1);
        check(chordChanges == changes + 6, "chords: moving inside a region announced a chord");
        doc.setMarker(am, QStringLiteral("Am9"));
        check(chord::chordName(*view.currentChord()) == QStringLiteral("Am9") &&
                  chordChanges == changes + 7,
              "chords: renaming the current chord marker was not announced");
        undo->undo();
        view.commitEditCursor(verse);
        check(!view.currentChord() && chordChanges == changes + 9,
              "chords: a plain region has a current chord");
    }

    // Tooltips: the chord, its notes, its numeral, the click hint; a plain
    // band shows nothing while its label fits.
    {
        const QString a = view.markerToolTip(bandPoint(am));
        check(a.contains(QStringLiteral("Chord Am7: A C E G")) &&
                  a.contains(QStringLiteral("i7 in A minor")) &&
                  a.contains(QStringLiteral("Click to hear")),
              "chords: the Am7 tooltip is missing its chord, notes, numeral or hint");
        const QString iv = view.markerToolTip(bandPoint(four));
        check(iv.contains(QStringLiteral("Chord D: D F# A")) &&
                  iv.contains(QStringLiteral("IV in A minor")),
              "chords: the IV tooltip is missing its chord or numeral");
        check(view.markerToolTip(bandPoint(nc)).contains(QStringLiteral("No chord")),
              "chords: the N.C. tooltip does not say no chord");
        check(view.markerToolTip(bandPoint(verse)).isEmpty(),
              "chords: a plain band whose label fits has a tooltip");
        view.setChordAuditionEnabled(false);
        check(!view.markerToolTip(bandPoint(am)).contains(QStringLiteral("Click to hear")),
              "chords: the click hint shows with the audition off");
        view.setChordAuditionEnabled(true);
    }

    // The audition (M10, M11): a click on a chord band places the cursor
    // and plays the chord on the selected track for about a beat; the next
    // click cuts it.
    int track = -1;
    for (int t = 0; t < 16 && track < 0; t++) {
        if (timeline->tracks[t].used)
            track = t;
    }
    view.selectTrack(track);
    {
        // Stopped: whether the last audition still sounds is the clock's
        // say, moved by hand below.
        view.setChordAuditionClockForTest(0);
        const quint32 samples = chordAuditionSamples(*timeline, am);
        EmitRecorder rec(&view);
        click(strip, bandPoint(am));
        check(view.editCursorTick() == am, "chords: a chord band click did not place the cursor");
        bool ok = rec.keys() == std::vector<int>{57, 60, 64, 67} && rec.keys(true).empty();
        for (const Emitted &e : rec.list)
            ok = ok && e.track == track && e.velocity == 100 && e.samples == samples &&
                 e.volume == kChordAuditionVolume && e.pan == 0;
        check(ok && samples >= 19200 && samples <= 57600,
              "chords: a click on Am7 did not play A C E G for about a beat");
        // The level is fixed: the track's VOL automation at the marker (a
        // fade to silence here) does not reach the chord, nor does its PAN
        // (hard right here): the chord plays centred.
        {
            const int before = undo->index();
            doc.addLanePoint(track, 7, am, 0);
            doc.addLanePoint(track, 10, am, 100);
            check(view.auditionVolume(track, am) == 0 && view.auditionPan(track, am) == 36,
                  "chords: the VOL 0 / PAN 100 probe points did not land");
            rec.list.clear();
            click(strip, bandPoint(am));
            bool fixed = rec.keys() == std::vector<int>{57, 60, 64, 67};
            for (const Emitted &e : rec.list) {
                if (e.velocity > 0)
                    fixed = fixed && e.volume == kChordAuditionVolume && e.pan == 0;
            }
            check(fixed, "chords: the chord audition followed the track's VOL or PAN "
                         "automation");
            while (undo->index() > before)
                undo->undo();
            rec.list.clear();
        }
        // The clamp: a slow tempo plays 1.2 s, a fast one 0.4 s.
        for (const auto &[bpm, want] : {std::pair<int, quint32>{30, 57600}, {240, 19200}}) {
            doc.setStartTempo(bpm);
            rec.list.clear();
            click(strip, bandPoint(am));
            check(rec.keys().size() == 4 && rec.list.back().samples == want,
                  "chords: the audition length is not clamped to 0.4-1.2 s");
            undo->undo();
        }
        rec.list.clear();
        click(strip, bandPoint(four));
        check(rec.keys(true) == std::vector<int>{57, 60, 64, 67} &&
                  rec.keys() == std::vector<int>{50, 54, 57} && rec.list[0].velocity == 0,
              "chords: the next chord did not cut the last one, or IV is not D F# A");
        // Only notes still sounding are released: one run out may be a
        // key held on the keyboard by now. IV's notes end ceil(ms) on.
        {
            const qint64 fourMs = qint64(
                std::ceil(chordAuditionSamples(*timeline, four) * 1000.0 / timeline->sampleRate));
            view.setChordAuditionClockForTest(fourMs);
            rec.list.clear();
            click(strip, bandPoint(am));
            check(rec.keys(true).empty() && rec.keys() == std::vector<int>{57, 60, 64, 67},
                  "chords: a run-out audition's keys were released by the next one");
            const qint64 amMs = qint64(std::ceil(samples * 1000.0 / timeline->sampleRate));
            view.setChordAuditionClockForTest(fourMs + amMs - 1);
            rec.list.clear();
            click(strip, bandPoint(four));
            check(rec.keys(true) == std::vector<int>{57, 60, 64, 67},
                  "chords: a still-sounding audition was not cut");
            view.setChordAuditionClockForTest(0);
        }
        // Gates: N.C. and plain labels, the preference, a take, an
        // unresolved numeral.
        rec.list.clear();
        click(strip, bandPoint(nc));
        click(strip, bandPoint(verse));
        check(rec.list.empty() || rec.keys().empty(),
              "chords: N.C. or a plain label played something");
        rec.list.clear();
        view.setChordAuditionEnabled(false);
        click(strip, bandPoint(am));
        check(rec.list.empty() && view.editCursorTick() == am,
              "chords: the click played with the preference off, or stopped navigating");
        view.setChordAuditionEnabled(true);
        view.setOverdubLatch();
        click(strip, bandPoint(am));
        view.clearPunchLatch();
        view.setPunchLatch(0, bar);
        click(strip, bandPoint(am));
        check(rec.list.empty(), "chords: the click played while a take records");
        view.clearPunchLatch();
        click(strip, bandPoint(am));
        check(rec.keys() == std::vector<int>{57, 60, 64, 67},
              "chords: the click did not play again after the take");
        // While playing it is still an ear check; a locked song plays too.
        rec.list.clear();
        view.setPlayheadSample(timeline->sampleForTick(bar / 2), true);
        doc.setLocked(true);
        click(strip, bandPoint(am));
        doc.setLocked(false);
        view.setPlayheadSample(timeline->sampleForTick(bar / 2), false);
        check(rec.keys() == std::vector<int>{57, 60, 64, 67},
              "chords: the click did not play during playback or on a locked song");
        rec.list.clear();
        undo->undo(); // the key: IV is plain again
        click(strip, bandPoint(four));
        check(rec.keys().empty(), "chords: an unresolved numeral played");
        undo->redo();
        // M11: the DirectSound chord fits the engine's PCM channels. Am13
        // is six notes; five drop the 5th, three keep root, 3rd and 7th.
        check(doc.setMarker(am, QStringLiteral("Am13")), "chords: Am13 was not set");
        for (const auto &[maxNotes, want] :
             {std::pair<int, std::vector<int>>{6, {57, 60, 64, 67, 71, 78}},
              {5, {57, 60, 67, 71, 78}},
              {3, {57, 60, 67}},
              {0, {57}},
              {9, {57, 60, 64, 67, 71, 78}}}) {
            view.setChordAuditionMaxNotes(maxNotes);
            rec.list.clear();
            const bool played = view.auditionChordMarker(am);
            if (!check(played && rec.keys() == want, "chords: Am13 did not fit the note budget")) {
                QStringList got;
                for (const int k : rec.keys())
                    got << QString::number(k);
                std::printf("  in %d notes: [%s]\n", maxNotes, qPrintable(got.join(' ')));
            }
        }
        check(view.chordAuditionMaxNotes() == chord::kMaxVoicingNotes,
              "chords: the note budget is not clamped to 1-6");
        undo->undo();
    }

    // PORYDAW_CHORD_SHOT=<png>: the strip with its chord bands, to look at.
    const QString shot = qEnvironmentVariable("PORYDAW_CHORD_SHOT");
    if (!shot.isEmpty())
        strip->grab().save(shot);

    // Elision (M17): zooming out drops the suffix before the label is
    // elided, then the label goes.
    {
        const QString full = QStringLiteral("Am7") + dot + "i7";
        int state = 0; // 0 full, 1 bare label, 2 elided, 3 none
        bool sawBare = false, ordered = true;
        for (int i = 0; i < 200 && state < 3; i++) {
            const MarkerBand a = band(am);
            int now;
            if (a.label == full)
                now = 0;
            else if (a.label == QStringLiteral("Am7"))
                now = 1;
            else if (!a.label.isEmpty() && a.label.endsWith(QChar(0x2026)) &&
                     !a.label.contains(QChar(0x00B7)))
                now = 2;
            else if (a.label.isEmpty())
                now = 3;
            else
                now = -1;
            ordered = ordered && now >= state;
            sawBare = sawBare || now == 1;
            state = std::max(state, now);
            (void)strip->grab();
            view.zoomAroundContentX(0.97, 0.0);
        }
        check(ordered && sawBare && state == 3,
              "chords: zooming out did not drop the suffix, then elide, then drop the label");
    }
}

// ------------------------------------------------------------ chord guide

// docs/markers/PLAN.md step 5 (M12, M19) in a standalone SongView: the
// keyboard column's chord and scale marks, read back from the roll's
// pixels.
void checkChordGuide(const SongInfo &info, uint64_t bar)
{
    using songview::ChordGuide;
    using songview::ChordGuideMark;
    QString error;
    SongDocument doc;
    if (!check(doc.load(info, &error), "guide: the song did not load"))
        return;
    auto timeline = doc.buildTimeline(48000.0);
    SongView view;
    view.resize(1280, 1100);
    view.setSong(timeline.get(), nullptr);
    view.setDocument(&doc);
    QObject::connect(&doc, &SongDocument::documentChanged, &view, [&] {
        auto rebuilt = doc.buildTimeline(48000.0);
        view.updateSong(rebuilt.get());
        timeline = std::move(rebuilt);
    });
    int guideChanges = 0;
    QObject::connect(&view, &SongView::chordGuideChanged, &view, [&] { guideChanges++; });
    view.setFollowPlayhead(false);
    view.show();
    view.activateWindow();
    QCoreApplication::processEvents();
    auto *roll = surfaceNamed(view, QStringLiteral("pianoRoll"));
    if (!check(roll != nullptr, "guide: the piano roll is missing"))
        return;
    QUndoStack *undo = doc.undoStack();
    check(view.chordGuideEnabled(), "guide: the chord guide is not on by default");

    // Regions: Am, IV, Am/G, then Verse A (plain), E, N.C.
    const uint64_t am = bar;
    const uint64_t four = bar + bar / 2;
    const uint64_t slash = bar + 3 * bar / 4;
    const uint64_t verse = 2 * bar;
    const uint64_t e = 2 * bar + bar / 2;
    const uint64_t nc = 3 * bar + bar / 2;
    const int base = undo->index();
    check(doc.setMarker(am, QStringLiteral("Am")) && doc.setMarker(four, QStringLiteral("IV")) &&
              doc.setMarker(slash, QStringLiteral("Am/G")) &&
              doc.setMarker(e, QStringLiteral("E")) && doc.setMarker(nc, QStringLiteral("N.C.")),
          "guide: the chord markers were not added");

    // Rows 14 px tall, A5 (81) at the top: two octaves of A, C and E show.
    const auto zoom = [&](double keyHeight, int topKey) {
        SongView::ViewState state = view.viewState();
        state.valid = true;
        state.keyHeight = keyHeight;
        state.scrollY = (127 - topKey) * keyHeight;
        state.editCursorTick = view.editCursorTick();
        view.applyViewState(state);
        QCoreApplication::processEvents();
    };
    zoom(14.0, 81);
    const qreal dpr = roll->devicePixelRatioF();
    const auto rowOf = [&](int key) {
        const auto edge = [&](int row) {
            return std::round((row * view.keyHeight() - view.scrollY()) * dpr) / dpr;
        };
        const qreal top = edge(127 - key);
        return QRectF(0, top, songview::kKeyboardW, edge(128 - key) - top);
    };
    const bool tall = roll->height() >= rowOf(45).bottom();
    check(tall, "guide: the roll is too short for two octaves");
    const auto isBlack = [](int key) {
        const int pc = key % 12;
        return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
    };
    const auto fillOf = [&](int key) {
        return themes::color(isBlack(key) ? themes::Role::song_view_piano_keyboard_black_key
                                          : themes::Role::song_view_piano_keyboard_natural_key);
    };
    const auto inkOf = [&](int key, ChordGuideMark mark) {
        const bool scale = mark == ChordGuideMark::Scale;
        if (isBlack(key))
            return themes::color(scale ? themes::Role::song_view_chord_guide_scale_on_black_key
                                       : themes::Role::song_view_chord_guide_tone_on_black_key);
        return themes::color(scale ? themes::Role::song_view_chord_guide_scale
                                   : themes::Role::song_view_chord_guide_tone);
    };
    const auto pixel = [&](const QImage &image, QPointF p) {
        return QColor(image.pixel(int(std::floor(p.x() * dpr)), int(std::floor(p.y() * dpr))));
    };
    // Pixels in the key's row, left of the octave labels, that are not the
    // key's own fill. A white key's edge pixels are left out: the B/C and
    // E/F separators run there, and every mark keeps a pixel clear of them.
    // A black key's whole row counts (what spills out of a neighbour).
    const auto inked = [&](const QImage &image, int key) {
        const QRectF row = rowOf(key);
        const QColor fill = fillOf(key);
        const int edge = isBlack(key) ? 0 : 1;
        int n = 0;
        const int y0 = int(std::round(row.top() * dpr)) + edge;
        const int y1 = int(std::round(row.bottom() * dpr)) - edge;
        for (int y = y0; y < y1; y++) {
            for (int x = int(2 * dpr); x < int(20 * dpr); x++)
                n += QColor(image.pixel(x, y)) != fill;
        }
        return n;
    };
    // What a key's row shows: the mark whose dot centre carries its ink,
    // with the root told apart by its extra ink (ring or pill); None when
    // the row is clean.
    const auto markOn = [&](const QImage &image, int key) {
        if (inked(image, key) == 0)
            return ChordGuideMark::None;
        const QRectF row = rowOf(key);
        for (const ChordGuideMark mark :
             {ChordGuideMark::Root, ChordGuideMark::Tone, ChordGuideMark::Scale}) {
            const songview::ChordGuideShape shape = songview::chordGuideShape(mark, row, dpr);
            if (shape.dot.isEmpty() || pixel(image, shape.dot.center()) != inkOf(key, mark))
                continue;
            if (mark == ChordGuideMark::Root) {
                // The ring's (or pill's) left end carries ink a plain dot's
                // doesn't.
                // (The ring's pen is centred on its rect's edge.)
                const QPointF end(shape.ring.isEmpty() ? shape.dot.left() + 0.5 / dpr
                                                       : shape.ring.left(),
                                  shape.dot.center().y());
                if (pixel(image, end) == fillOf(key))
                    continue;
                const songview::ChordGuideShape tone =
                    songview::chordGuideShape(ChordGuideMark::Tone, row, dpr);
                if (end.x() >= tone.dot.left())
                    continue;
            }
            if (mark == ChordGuideMark::Tone) {
                // A plain dot: nothing left of it.
                const QPointF left(shape.dot.left() - 1.5 / dpr, shape.dot.center().y());
                if (pixel(image, left) != fillOf(key))
                    continue;
            }
            return mark;
        }
        return ChordGuideMark(-1); // ink that is no mark
    };
    // Every key from 45 (A2) to 81 (A5) shows what the guide says, and the
    // guide what was expected.
    const auto rowsShow = [&](const ChordGuide &expect, const char *what) {
        (void)roll->grab();
        const QImage image = roll->grab().toImage();
        bool ok = view.chordGuide() == expect;
        for (int key = 45; key <= 81 && tall; key++) {
            const ChordGuideMark want = songview::chordGuideMark(expect, key);
            const ChordGuideMark got = markOn(image, key);
            if (got != want) {
                std::fprintf(stderr, "  key %d: mark %d, expected %d\n", key, int(got), int(want));
                ok = false;
            }
        }
        return check(ok, what);
    };
    const auto mask = [](std::initializer_list<int> pcs) {
        uint16_t m = 0;
        for (const int pc : pcs)
            m |= uint16_t(1u << pc);
        return m;
    };
    const uint16_t aMinor = mask({9, 11, 0, 2, 4, 5, 7});
    ChordGuide amGuide;
    amGuide.chordTones = mask({9, 0, 4});
    amGuide.root = 9;
    ChordGuide none;

    // No key: Am marks its tones (A ringed), nothing else.
    view.commitEditCursor(am + 10);
    rowsShow(amGuide, "guide: Am without a key does not mark A, C, E with A as the root");
    // Under A minor the scale's other tones get the faint mark.
    check(doc.setKey(0, SongKey{0, true}), "guide: the A minor key was not set");
    ChordGuide amInKey = amGuide;
    amInKey.scaleTones = aMinor;
    amInKey.tonic = 9;
    rowsShow(amInKey, "guide: Am in A minor does not mark its tones and the scale's others");
    {
        // The root is the widest mark; a scale mark the smallest.
        const QImage image = roll->grab().toImage();
        check(inked(image, 69) > inked(image, 72) && inked(image, 72) > inked(image, 71) &&
                  inked(image, 57) == inked(image, 69) && inked(image, 60) == inked(image, 72),
              "guide: the root's mark is not the biggest, or a scale mark not the smallest, or "
              "the octaves differ");
    }
    // A plain label: the scale stays, the chord goes.
    ChordGuide scaleOnly;
    scaleOnly.scaleTones = aMinor;
    scaleOnly.tonic = 9;
    view.commitEditCursor(verse + 10);
    rowsShow(scaleOnly, "guide: a plain label's region does not show the scale alone");
    // A mode changes the scale (A Dorian's F#), not the numerals: IV is
    // still D major.
    {
        check(doc.setKey(0, SongKey{0, true, KeyMode::Dorian}), "guide: A Dorian was not set");
        ChordGuide dorian = scaleOnly;
        dorian.scaleTones = mask({9, 11, 0, 2, 4, 6, 7});
        rowsShow(dorian, "guide: A Dorian's region does not show the Dorian scale");
        view.commitEditCursor(four);
        ChordGuide dorianIV = dorian;
        dorianIV.chordTones = mask({2, 6, 9});
        dorianIV.root = 2;
        rowsShow(dorianIV, "guide: IV in A Dorian is not D major over the Dorian scale");
        doc.undoStack()->undo();
        view.commitEditCursor(verse + 10);
        rowsShow(scaleOnly, "guide: undoing A Dorian did not restore the minor scale");
    }
    // The numeral IV in A minor: D major (F# on a black key).
    ChordGuide dMajor = scaleOnly;
    dMajor.chordTones = mask({2, 6, 9});
    dMajor.root = 2;
    view.commitEditCursor(four);
    rowsShow(dMajor, "guide: IV in A minor does not mark D major");
    // E (the major V): G# on a black key.
    ChordGuide eMajor = scaleOnly;
    eMajor.chordTones = mask({4, 8, 11});
    eMajor.root = 4;
    view.commitEditCursor(e + 5);
    rowsShow(eMajor, "guide: E in A minor does not mark E, G#, B");
    // A slash bass is a chord tone.
    ChordGuide amOverG = amInKey;
    amOverG.chordTones = mask({9, 0, 4, 7});
    amOverG.bass = 7;
    view.commitEditCursor(slash + 1);
    rowsShow(amOverG, "guide: Am/G does not mark its bass G as a chord tone");
    // N.C.: the scale alone.
    view.commitEditCursor(nc);
    rowsShow(scaleOnly, "guide: N.C. does not clear the chord marks");

    // Without the key: IV is a plain label (nothing at all), Am its tones.
    undo->undo();
    view.commitEditCursor(four + 1);
    rowsShow(none, "guide: IV without a key, or a keyless song, still marks something");
    view.commitEditCursor(verse + 1);
    rowsShow(none, "guide: a plain label without a key marks something");
    undo->redo();
    rowsShow(scaleOnly, "guide: redoing the key did not bring the scale back");

    // The toggle hides everything; back on, it returns.
    view.commitEditCursor(am);
    rowsShow(amInKey, "guide: Am at its own tick is not marked");
    guideChanges = 0;
    view.setChordGuideEnabled(false);
    check(!view.chordGuideEnabled() && guideChanges == 1,
          "guide: turning it off did not announce once");
    rowsShow(none, "guide: turned off, the keyboard still shows marks");
    view.setChordGuideEnabled(true);
    rowsShow(amInKey, "guide: turned back on, the marks did not return");
    // A hidden marker strip leaves it alone.
    view.setMarkersVisible(false);
    rowsShow(amInKey, "guide: hiding the marker strip hid the guide");
    view.setMarkersVisible(true);

    // A drum kit (or noise voice) on the selected track: no guide; a square
    // voice keeps it.
    {
        auto vg = std::make_unique<LoadedVoiceGroup>();
        const auto allVoices = [&](uint8_t type) {
            for (ToneData &voice : vg->voices)
                voice.type = type;
            view.setVoicegroup(vg.get());
        };
        allVoices(VOICE_KEYSPLIT_ALL);
        rowsShow(none, "guide: a drum kit voice still shows the guide");
        allVoices(VOICE_SQUARE_1);
        rowsShow(amInKey, "guide: a square voice hides the guide");
        allVoices(VOICE_NOISE);
        rowsShow(none, "guide: a noise voice still shows the guide");
        // A fixed-pitch sample plays at its own rate whatever the key; a
        // reversed sample and an _alt square still follow it.
        allVoices(VOICE_DIRECTSOUND_NO_RESAMPLE);
        rowsShow(none, "guide: a fixed-pitch (no_resample) voice still shows the guide");
        allVoices(VOICE_DIRECTSOUND_ALT);
        rowsShow(amInKey, "guide: a reversed sample voice hides the guide");
        allVoices(VOICE_SQUARE_1_ALT);
        rowsShow(amInKey, "guide: an _alt square voice hides the guide");
        view.setVoicegroup(nullptr);
        rowsShow(amInKey, "guide: dropping the drum kit did not bring the guide back");
    }

    // Playhead frames inside one region repaint nothing; crossing into the
    // next chord repaints the keyboard and announces once.
    {
        view.commitEditCursor(0);
        view.setPlayheadSample(timeline->sampleForTick(am + 5), true);
        check(view.chordGuide() == amInKey, "guide: playing, the guide ignores the playhead");
        (void)roll->grab();
        const quint64 painted = roll->diagnostics().contentPaintCount;
        guideChanges = 0;
        for (uint64_t t = am + 10; t < four; t += bar / 32)
            view.setPlayheadSample(timeline->sampleForTick(t), true);
        (void)roll->grab();
        check(roll->diagnostics().contentPaintCount == painted && guideChanges == 0,
              "guide: playhead frames inside one region repainted the roll or changed the guide");
        view.setPlayheadSample(timeline->sampleForTick(four + 1), true);
        (void)roll->grab();
        check(view.chordGuide() == dMajor && guideChanges == 1 &&
                  roll->diagnostics().contentPaintCount > painted,
              "guide: crossing into IV did not change the guide and repaint once");
        view.setPlayheadSample(timeline->sampleForTick(four + 1), false);
    }

    // The mark geometry at any display scale (the run above uses the
    // harness's own): scale marks from an 8 px row, chord marks always,
    // every mark at least 2 device pixels and inside its snapped row, the
    // root the widest, a scale dot smaller than a chord dot.
    {
        bool ok = true;
        for (const qreal scale : {1.0, 1.25, 1.5, 1.75, 2.0, 2.5, 3.0}) {
            for (int tenth = 40; tenth <= 320; tenth += 5) {
                const qreal h = tenth / 10.0;
                for (const qreal at : {0.0, 3.3, 17.7}) {
                    const qreal top = std::round(at * scale) / scale;
                    const qreal bottom = std::round((at + h) * scale) / scale;
                    const QRectF row(0, top, songview::kKeyboardW, bottom - top);
                    const auto shapeOf = [&](ChordGuideMark mark) {
                        return songview::chordGuideShape(mark, row, scale);
                    };
                    const songview::ChordGuideShape tone = shapeOf(ChordGuideMark::Tone);
                    const songview::ChordGuideShape root = shapeOf(ChordGuideMark::Root);
                    const songview::ChordGuideShape sc = shapeOf(ChordGuideMark::Scale);
                    const auto inside = [&](const songview::ChordGuideShape &shape) {
                        const qreal grow = shape.ring.isEmpty() ? 0.0 : shape.ringWidth / 2;
                        const QRectF outer = shape.ring.isEmpty()
                                                 ? shape.dot
                                                 : shape.ring.adjusted(-grow, -grow, grow, grow);
                        return outer.top() >= row.top() - 1e-9 &&
                               outer.bottom() <= row.bottom() + 1e-9 &&
                               shape.dot.width() * scale >= 2 - 1e-9 &&
                               shape.dot.height() * scale >= 2 - 1e-9;
                    };
                    const qreal rootWidth =
                        root.ring.isEmpty() ? root.dot.width() : root.ring.width() + root.ringWidth;
                    const bool good =
                        !tone.dot.isEmpty() && !root.dot.isEmpty() &&
                        sc.dot.isEmpty() == (row.height() < songview::kChordGuideMinScaleRowH) &&
                        inside(tone) && inside(root) && (sc.dot.isEmpty() || inside(sc)) &&
                        rootWidth > tone.dot.width() &&
                        (sc.dot.isEmpty() || sc.dot.width() < tone.dot.width());
                    if (!good && ok)
                        std::fprintf(stderr, "  scale %.2f row %.2f at %.1f\n", scale, row.height(),
                                     at);
                    ok = ok && good;
                }
            }
        }
        check(ok, "guide: the mark geometry breaks at some display scale or row height");
    }

    // Short rows: a chord dot (the root a pill) in its own row, no scale
    // marks, nothing in the rows between; nothing crashes at any height.
    view.commitEditCursor(am);
    for (const double h : {4.0, 5.0, 6.0, 8.0, 10.0}) {
        zoom(h, 81);
        (void)roll->grab();
        const QImage image = roll->grab().toImage();
        const int pills = inked(image, 69);
        const bool ok = pills > 0 && inked(image, 72) > 0 && inked(image, 70) == 0 &&
                        inked(image, 68) == 0 && inked(image, 61) == 0 &&
                        (h >= 8.0 || inked(image, 71) == 0) && inked(image, 72) < pills;
        if (!ok)
            std::fprintf(stderr, "  rows %.0f px: A %d C %d A# %d G# %d B %d\n", h, pills,
                         inked(image, 72), inked(image, 70), inked(image, 68), inked(image, 71));
        check(ok, "guide: short rows smear the marks, lose them, or keep scale marks");
    }
    zoom(14.0, 81);

    // PORYDAW_GUIDE_SHOT=<png>: the roll with the guide showing, to look at.
    const QString shot = qEnvironmentVariable("PORYDAW_GUIDE_SHOT");
    if (!shot.isEmpty())
        view.grab().save(shot);

    while (undo->index() > base)
        undo->undo();
    check(view.chordGuide() == none, "guide: undoing every marker and the key left marks");
}
// M13: Add Marker from Selection. A marker at the earliest selected note's
// start (exact, not snapped), its editor prefilled with the detected chord
// and the text selected: Return creates it in one undo step, Escape writes
// nothing; a marker already there opens for rename with the chord offered;
// spelling follows the key there; no chord, an empty editor; a drum track,
// no chord; a locked song, nothing; the note menu's item (enabled only when
// editable) and the unbound markers.add_from_selection command reach it;
// a hidden strip is shown.
void checkFromSelection(const SongInfo &info, uint64_t bar)
{
    QString error;
    SongDocument doc;
    if (!check(doc.load(info, &error), "from selection: the song did not load"))
        return;
    auto timeline = doc.buildTimeline(48000.0);
    SongView view;
    view.resize(1280, 700);
    view.setSong(timeline.get(), nullptr);
    view.setDocument(&doc);
    QObject::connect(&doc, &SongDocument::documentChanged, &view, [&] {
        auto rebuilt = doc.buildTimeline(48000.0);
        view.updateSong(rebuilt.get());
        timeline = std::move(rebuilt);
    });
    QStringList status;
    QObject::connect(&view, &SongView::statusMessage, &view,
                     [&](const QString &text) { status << text; });
    view.setFollowPlayhead(false);
    view.show();
    view.activateWindow();
    QCoreApplication::processEvents();
    (void)view.grab();
    auto *strip = surfaceNamed(view, QStringLiteral("markerStrip"));
    auto *roll = view.findChild<QWidget *>(QStringLiteral("pianoRoll"));
    if (!check(strip && roll, "from selection: the strip or the roll is missing"))
        return;
    const auto editor = [&] {
        return strip->findChild<QLineEdit *>(QStringLiteral("markerEditor"));
    };
    const auto editorOpen = [&] { return editor() && !editor()->isHidden(); };
    QUndoStack *undo = doc.undoStack();
    const int base = undo->index();

    // The first used track (no voicegroup: every voice counts as pitched;
    // a synthetic all-drum-kit one below).
    const uint64_t at = bar + 37; // off every grid line
    int pitched = -1;
    for (int t = 0; t < 16 && pitched < 0; t++) {
        if (timeline->tracks[t].used)
            pitched = t;
    }
    if (!check(pitched >= 0 && at < doc.markerTickLimit() && !doc.findMarker(at, nullptr),
               "from selection: no used track, or the probe tick is taken"))
        return;
    view.selectTrack(pitched);

    // Selects keys on the pitched track, the first at `at`, the others a
    // few ticks later (only the earliest decides the tick).
    const auto selectKeys = [&](const std::vector<int> &keys, int track) {
        std::vector<SongView::NoteKey> sel;
        for (size_t i = 0; i < keys.size(); i++) {
            const uint64_t tick = at + 5 * ((keys.size() - 1 - i) % 3);
            DocNote existing;
            if (!doc.findNote(track, tick, uint8_t(keys[i]), &existing))
                doc.addNote(track, tick, uint8_t(keys[i]), uint32_t(bar / 4), 100);
            sel.push_back({uint32_t(tick), uint8_t(keys[i])});
        }
        view.selectTrack(track);
        view.setSelection(sel);
    };

    // Am (A C E): Return creates "Am" at the earliest note, one step.
    selectKeys({57, 60, 64}, pitched);
    const int notesAdded = undo->index();
    check(view.selectionChordName() == QStringLiteral("Am"),
          "from selection: A C E does not name Am");
    check(view.addMarkerFromSelection() && editorOpen() &&
              editor()->text() == QStringLiteral("Am") &&
              editor()->selectedText() == QStringLiteral("Am") && !doc.findMarker(at, nullptr),
          "from selection: the editor did not open prefilled with Am selected, or wrote early");
    key(editor(), Qt::Key_Return);
    check(!editorOpen() && markerText(doc, at) == QStringLiteral("Am") &&
              undo->index() == notesAdded + 1,
          "from selection: Return on the untouched prefill did not add Am in one step");
    undo->undo();
    // Escape: nothing.
    view.addMarkerFromSelection();
    if (editorOpen())
        key(editor(), Qt::Key_Escape);
    check(!editorOpen() && !doc.findMarker(at, nullptr) && undo->index() == notesAdded,
          "from selection: Escape wrote a marker");
    // Typing replaces the prefill.
    view.addMarkerFromSelection();
    if (editorOpen()) {
        key(editor(), Qt::Key_X, Qt::ShiftModifier, QStringLiteral("X"));
        key(editor(), Qt::Key_Return);
    }
    check(markerText(doc, at) == QStringLiteral("X") && undo->index() == notesAdded + 1,
          "from selection: typing did not replace the prefill");
    undo->undo();

    // A marker already there: the rename flow, the chord offered.
    check(doc.setMarker(at, QStringLiteral("Verse")), "from selection: Verse was not added");
    const int withVerse = undo->index();
    view.addMarkerFromSelection();
    check(editorOpen() && editor()->text() == QStringLiteral("Am"),
          "from selection: an existing marker did not open with the chord offered");
    if (editorOpen())
        key(editor(), Qt::Key_Escape);
    check(markerText(doc, at) == QStringLiteral("Verse") && undo->index() == withVerse,
          "from selection: Escape on the rename changed the marker");
    view.addMarkerFromSelection();
    if (editorOpen())
        key(editor(), Qt::Key_Return);
    check(markerText(doc, at) == QStringLiteral("Am") && markerEventsAt(doc, at) == 1 &&
              undo->index() == withVerse + 1,
          "from selection: Return did not rename the marker to the chord in one step");
    undo->undo();
    undo->undo();

    // Spelling follows the key at the tick: Bb D F is Bb in F major, A# in
    // B major; no key, Bb. A first inversion names its slash bass.
    selectKeys({58, 62, 65}, pitched);
    check(view.selectionChordName() == QStringLiteral("Bb"), "from selection: keyless Bb");
    check(doc.setKey(0, SongKey{5, false}), "from selection: B major was not set");
    check(view.selectionChordName() == QStringLiteral("A#"),
          "from selection: B major does not spell A#");
    undo->undo();
    check(doc.setKey(0, SongKey{-1, false}), "from selection: F major was not set");
    check(view.selectionChordName() == QStringLiteral("Bb"),
          "from selection: F major does not spell Bb");
    undo->undo();
    selectKeys({52, 55, 60}, pitched);
    check(view.selectionChordName() == QStringLiteral("C/E"),
          "from selection: E G C does not name C/E");

    // Nothing detected: an empty editor, nothing written on Return.
    selectKeys({60, 61, 62}, pitched);
    const int clusterBase = undo->index();
    view.addMarkerFromSelection();
    check(editorOpen() && editor()->text().isEmpty(),
          "from selection: a cluster did not open an empty editor");
    if (editorOpen())
        key(editor(), Qt::Key_Return);
    check(!doc.findMarker(at, nullptr) && undo->index() == clusterBase,
          "from selection: Return on an empty prefill wrote something");

    // A focus-out (a click back in the roll) on an untouched prefill
    // writes nothing, over a new tick or an existing marker; an edited
    // prefill commits on focus-out like typed text.
    {
        view.activateWindow();
        QCoreApplication::processEvents();
        selectKeys({57, 60, 64}, pitched);
        const int before = undo->index();
        const auto focusOut = [&] {
            roll->setFocus();
            QCoreApplication::processEvents();
        };
        view.addMarkerFromSelection();
        check(editorOpen(), "from selection: the editor did not open for the focus-out probe");
        focusOut();
        check(!editorOpen() && !doc.findMarker(at, nullptr) && undo->index() == before,
              "from selection: a focus-out wrote the untouched prefill as a new marker");
        check(doc.setMarker(at, QStringLiteral("Chorus")), "from selection: Chorus not added");
        const int withChorus = undo->index();
        view.addMarkerFromSelection();
        focusOut();
        check(!editorOpen() && markerText(doc, at) == QStringLiteral("Chorus") &&
                  undo->index() == withChorus,
              "from selection: a focus-out renamed an existing marker to the untouched prefill");
        view.addMarkerFromSelection();
        if (editorOpen())
            editor()->setText(QStringLiteral("Am7"));
        focusOut();
        check(markerText(doc, at) == QStringLiteral("Am7") && undo->index() == withChorus + 1,
              "from selection: an edited prefill did not commit on focus-out");
        while (undo->index() > before)
            undo->undo();
    }

    // A foreign marker past markerTickLimit (in a longer chunk) renames in
    // place through the strip; the chunk ends stay as they were.
    {
        const uint64_t limit = doc.markerTickLimit();
        const uint64_t far = limit + 100;
        const int before = undo->index();
        doc.setTrackEndTick(1, limit + 200);
        doc.insertRawEvent(1, textMeta(far, 0x06, "Far"));
        std::vector<uint64_t> ends;
        for (const SmfTrack &track : doc.smf().tracks)
            ends.push_back(track.endTick);
        check(markerText(doc, far) == QStringLiteral("Far") && doc.markerTickLimit() == limit,
              "from selection: the synthetic far marker did not land");
        check(view.beginMarkerEdit(far) && editorOpen(),
              "from selection: a marker past the song end did not open for rename");
        if (editorOpen()) {
            editor()->setText(QStringLiteral("Farther"));
            key(editor(), Qt::Key_Return);
        }
        std::vector<uint64_t> after;
        for (const SmfTrack &track : doc.smf().tracks)
            after.push_back(track.endTick);
        check(markerText(doc, far) == QStringLiteral("Farther") && after == ends,
              "from selection: renaming a marker past the song end failed or grew a chunk");
        check(!doc.setMarker(far + 1, QStringLiteral("New")),
              "from selection: a new marker past the song end was added");
        while (undo->index() > before)
            undo->undo();
    }

    // A drum kit voice's keys are not pitches; a square's are.
    selectKeys({57, 60, 64}, pitched);
    {
        auto vg = std::make_unique<LoadedVoiceGroup>();
        const auto allVoices = [&](uint8_t type) {
            for (ToneData &voice : vg->voices)
                voice.type = type;
            view.setVoicegroup(vg.get());
        };
        allVoices(VOICE_KEYSPLIT_ALL);
        check(view.selectionChordName().isEmpty(),
              "from selection: a drum kit voice's notes named a chord");
        allVoices(VOICE_SQUARE_1);
        check(view.selectionChordName() == QStringLiteral("Am"),
              "from selection: a square voice's notes did not name Am");
        view.setVoicegroup(nullptr);
    }

    // No selection: nothing, with a status message.
    view.clearSelection();
    status.clear();
    check(!view.addMarkerFromSelection() && !editorOpen() && !status.isEmpty(),
          "from selection: no selection opened the editor or said nothing");

    // A hidden strip is shown.
    selectKeys({57, 60, 64}, pitched);
    view.setMarkersVisible(false);
    view.addMarkerFromSelection();
    check(view.markersVisible() && editorOpen(), "from selection: a hidden strip was not shown");
    if (editorOpen())
        key(editor(), Qt::Key_Escape);

    // Locked: nothing, not even the no-selection hint.
    doc.setLocked(true);
    check(!view.addMarkerFromSelection() && !editorOpen(),
          "from selection: a locked song opened the editor");
    const std::vector<SongView::NoteKey> kept = view.selection();
    view.clearSelection();
    status.clear();
    check(!view.addMarkerFromSelection() && status.isEmpty(),
          "from selection: a locked song answered the command");
    view.setSelection(kept);
    doc.setLocked(false);

    // The note menu: right-click a selected note. Enabled when editable,
    // and it opens the prefilled editor.
    const auto menuItem = [&](bool locked) -> QAction * {
        doc.setLocked(locked);
        view.ensureTickVisible(at);
        view.ensureKeyVisible(64);
        QCoreApplication::processEvents();
        const qreal dpr = roll->devicePixelRatioF();
        const qreal y =
            (std::round((127 - 64) * view.keyHeight() * dpr - view.scrollY() * dpr) / dpr) +
            view.keyHeight() / 2;
        const qreal x = songview::kKeyboardW + view.contentX(double(at)) + 4;
        sendMouse(roll, QEvent::MouseButtonPress, QPointF(x, y), Qt::RightButton);
        sendMouse(roll, QEvent::MouseButtonRelease, QPointF(x, y), Qt::RightButton);
        QCoreApplication::processEvents();
        QAction *found = nullptr;
        for (QMenu *menu : roll->findChildren<QMenu *>()) {
            if (!menu->isVisible())
                continue;
            for (QAction *action : menu->actions()) {
                if (action->objectName() == QStringLiteral("addMarkerFromSelection"))
                    found = action;
            }
        }
        return found;
    };
    {
        QAction *item = menuItem(true);
        check(item && !item->isEnabled(),
              "from selection: the note menu's item is missing or enabled on a locked song");
        if (item)
            qobject_cast<QMenu *>(item->parent())->hide();
        item = menuItem(false);
        check(item && item->isEnabled() &&
                  item->text() == SongView::tr("Add marker from selection…"),
              "from selection: the note menu's item is missing or disabled");
        if (item) {
            item->trigger();
            qobject_cast<QMenu *>(item->parent())->hide();
        }
        QCoreApplication::processEvents();
        check(editorOpen() && editor()->text() == QStringLiteral("Am") &&
                  !doc.findMarker(at, nullptr),
              "from selection: the note menu's item did not open the prefilled editor, or "
              "wrote before Return");
        if (editorOpen())
            key(editor(), Qt::Key_Escape);
    }

    // The command: listed under Markers, unbound, dispatched once bound.
    {
        auto &keys = keymap::Registry::instance();
        const keymap::CommandInfo cmd = keys.command(QStringLiteral("markers.add_from_selection"));
        check(cmd.id == QStringLiteral("markers.add_from_selection") &&
                  cmd.category == QStringLiteral("Markers") && keys.bindings(cmd.id).isEmpty(),
              "from selection: the command is missing, misfiled or bound by default");
        keys.setBinding(cmd.id, QKeySequence(Qt::ALT | Qt::Key_M));
        roll->setFocus();
        key(roll, Qt::Key_M, Qt::AltModifier);
        check(editorOpen() && editor()->text() == QStringLiteral("Am"),
              "from selection: the bound command did not open the prefilled editor");
        if (editorOpen())
            key(editor(), Qt::Key_Escape);
        keys.resetBinding(cmd.id);
    }

    while (undo->index() > base)
        undo->undo();
    check(!doc.findMarker(at, nullptr), "from selection: undoing everything left a marker");
}

// Add marker from selection past markerTickLimit, and an open editor whose
// marker changes under it (final review), on a song shaped like
// mus_cable_car: a conductor chunk with no notes ending at 0, chunk 1's
// notes ending at 384 (the limit), chunk 2's at 960 with an A minor chord at
// 600 and another at 200.
void checkLimitAndStaleEditor(const SongInfo &info)
{
    SmfFile smf;
    smf.division = 24;
    smf.tracks.resize(3);
    const auto note = [&](int chunk, uint64_t tick, uint8_t key) {
        SmfEvent on;
        on.tick = tick;
        on.status = uint8_t(0x90 | chunk);
        on.data0 = key;
        on.data1 = 100;
        SmfEvent off = on;
        off.tick += 48;
        off.data1 = 0;
        insertEvent(smf.tracks[size_t(chunk)], on);
        insertEvent(smf.tracks[size_t(chunk)], off);
    };
    note(1, 0, 60);
    for (const uint64_t tick : {uint64_t(200), uint64_t(600)}) {
        for (const uint8_t key : {uint8_t(57), uint8_t(60), uint8_t(64)})
            note(2, tick, key);
    }
    // A foreign marker in chunk 2, far past the limit but inside its chunk.
    insertEvent(smf.tracks[2], textMeta(900, 0x06, QByteArrayLiteral("Far")));
    smf.tracks[0].endTick = 0;
    smf.tracks[1].endTick = 384;
    smf.tracks[2].endTick = 960;
    SongInfo draft = info;
    draft.hasCfg = false;
    QString error;
    SongDocument doc;
    if (!check(doc.loadDraft(smf, draft, &error), "limit edges: the synthetic song did not load"))
        return;
    QUndoStack *undo = doc.undoStack();
    check(doc.markerTickLimit() == 384 && doc.setMarker(384, QStringLiteral("End")) &&
              doc.smf().tracks[0].endTick == 384,
          "limit edges: the limit is not chunk 1's end, or a marker there failed");
    auto timeline = doc.buildTimeline(48000.0);
    SongView view;
    view.resize(1280, 700);
    view.setSong(timeline.get(), nullptr);
    view.setDocument(&doc);
    QObject::connect(&doc, &SongDocument::documentChanged, &view, [&] {
        auto rebuilt = doc.buildTimeline(48000.0);
        view.updateSong(rebuilt.get());
        timeline = std::move(rebuilt);
    });
    QStringList status;
    QObject::connect(&view, &SongView::statusMessage, &view,
                     [&](const QString &text) { status << text; });
    view.setFollowPlayhead(false);
    view.show();
    view.activateWindow();
    QCoreApplication::processEvents();
    auto *strip = surfaceNamed(view, QStringLiteral("markerStrip"));
    if (!check(strip != nullptr, "limit edges: no marker strip"))
        return;
    const auto editor = [&] {
        return strip->findChild<QLineEdit *>(QStringLiteral("markerEditor"));
    };
    const auto editorOpen = [&] { return editor() && !editor()->isHidden(); };
    int chunk2Track = -1;
    for (int t = 0; t < doc.engineTrackCount(); t++) {
        if (doc.smfTrackFor(t) == 2)
            chunk2Track = t;
    }
    if (!check(chunk2Track >= 0, "limit edges: no track in chunk 2"))
        return;
    view.selectTrack(chunk2Track);
    const auto selectChord = [&](uint32_t tick) {
        view.setSelection({{tick, 57}, {tick, 60}, {tick, 64}});
    };

    // Past the limit: refused with the song-end message; nothing opens, and
    // the marker at the limit keeps its name (it was once renamed here).
    selectChord(600);
    {
        uint64_t tick = 0;
        const int before = undo->index();
        status.clear();
        check(view.selectionChordName(&tick) == QStringLiteral("Am") && tick == 600,
              "limit edges: a chord past the limit did not name Am at its own tick");
        check(
            !view.addMarkerFromSelection() && !editorOpen() && !status.isEmpty() &&
                status.last() ==
                    QStringLiteral("Markers can't go past the end of the song's shortest track.") &&
                markerText(doc, 384) == QStringLiteral("End") && undo->index() == before,
            "limit edges: Add marker from selection past the limit opened an editor, said "
            "nothing, or touched the marker at the limit");
    }
    // Inside it: the prefilled editor at the selection's start.
    selectChord(200);
    check(view.addMarkerFromSelection() && editorOpen() &&
              editor()->text() == QStringLiteral("Am") && !doc.findMarker(200, nullptr),
          "limit edges: Add marker from selection inside the limit did not open at the chord");
    if (editorOpen())
        key(editor(), Qt::Key_Escape);

    // An open editor whose marker an edit moves, removes or renames under
    // it (an Undo from the menu, a script) closes writing nothing; a new
    // marker's editor closes when one lands at its tick; an edit elsewhere
    // leaves it open.
    const int base = undo->index();
    check(doc.setMarker(96, QStringLiteral("Undoable")) && view.beginMarkerEdit(96) && editorOpen(),
          "limit edges: the editor did not open on Undoable");
    if (editorOpen())
        editor()->setText(QStringLiteral("Renamed"));
    undo->undo();
    QCoreApplication::processEvents();
    check(!editorOpen(), "limit edges: an Undo removing the edited marker left the editor open");
    if (editor())
        key(editor(), Qt::Key_Return);
    check(!doc.findMarker(96, nullptr) && undo->index() == base,
          "limit edges: Return after an Undo removed the edited marker added one");

    check(doc.setMarker(96, QStringLiteral("Verse")) && view.beginMarkerEdit(96) && editorOpen(),
          "limit edges: the editor did not open on Verse");
    if (editorOpen())
        editor()->setText(QStringLiteral("Chorus"));
    doc.moveMarker(96, 144);
    QCoreApplication::processEvents();
    check(!editorOpen() && !doc.findMarker(96, nullptr) &&
              markerText(doc, 144) == QStringLiteral("Verse"),
          "limit edges: a move of the edited marker left the editor open or wrote at the old "
          "tick");

    check(view.beginMarkerEdit(144) && editorOpen(),
          "limit edges: the editor did not open on the moved Verse");
    if (editorOpen())
        editor()->setText(QStringLiteral("Mine"));
    doc.setMarker(144, QStringLiteral("Theirs"));
    QCoreApplication::processEvents();
    check(!editorOpen() && markerText(doc, 144) == QStringLiteral("Theirs"),
          "limit edges: a rename under the editor left it open or was overwritten");

    check(view.beginMarkerEdit(48) && editorOpen() && !doc.findMarker(48, nullptr),
          "limit edges: the editor did not open for a new marker");
    if (editorOpen())
        editor()->setText(QStringLiteral("New"));
    doc.setMarker(48, QStringLiteral("Taken"));
    QCoreApplication::processEvents();
    check(!editorOpen() && markerText(doc, 48) == QStringLiteral("Taken") &&
              markerEventsAt(doc, 48) == 1,
          "limit edges: a marker added under a new marker's editor left it open");

    check(view.beginMarkerEdit(48) && editorOpen(),
          "limit edges: the editor did not open on Taken");
    if (editorOpen())
        editor()->setText(QStringLiteral("Kept"));
    doc.setMarker(240, QStringLiteral("Elsewhere"));
    QCoreApplication::processEvents();
    check(editorOpen(), "limit edges: an edit to another marker closed the editor");
    if (editorOpen())
        key(editor(), Qt::Key_Return);
    check(markerText(doc, 48) == QStringLiteral("Kept"),
          "limit edges: the editor left open by an unrelated edit did not commit");

    // A drag of the foreign marker clamps to where moveMarker lets it go
    // (its own chunk's end, 960), not to markerTickLimit (384): a few
    // pixels left lands next to it, a drag far right lands at 960.
    check(doc.markerMoveLimit(900) == 960 && doc.markerMoveLimit(384) == 384 &&
              doc.markerMoveLimit(500) == 384,
          "limit edges: markerMoveLimit is not the moved marker's own bound");
    view.zoomAroundContentX(0.25, 0.0); // the whole song on screen
    view.goToStart();
    QCoreApplication::processEvents();
    {
        const qreal dpr = strip->devicePixelRatioF();
        const auto xOf = [&](uint64_t tick) { return view.displayX(double(tick), kGutterW, dpr); };
        const qreal midY = strip->height() / 2.0;
        const qreal pastX = std::min(qreal(strip->width() - 4), xOf(960) + 60);
        if (check(xOf(960) + 20 < pastX, "limit edges: the foreign marker is not on screen")) {
            const qreal nearX = xOf(900) - 20;
            const uint64_t want = view.snapTick(view.tickAtContentX(nearX - kGutterW));
            const int before = undo->index();
            drag(strip, QPointF(xOf(900), midY), QPointF(nearX, midY));
            check(want > 384 && want < 900 && markerText(doc, want) == QStringLiteral("Far") &&
                      !doc.findMarker(900, nullptr) && undo->index() == before + 1,
                  "limit edges: a short drag of a foreign marker past the limit did not land "
                  "where it was dropped");
            if (undo->index() == before + 1)
                undo->undo();
            drag(strip, QPointF(xOf(900), midY), QPointF(pastX, midY));
            check(
                markerText(doc, 960) == QStringLiteral("Far") && doc.smf().tracks[2].endTick == 960,
                "limit edges: a drag of a foreign marker far right did not clamp to its chunk end");
        }
    }
}

// Through the real mid2agb (final review): for songs whose limit is far
// past chunk 0's end (mus_cable_car's and mus_rayquaza_appears' chunk 0
// ends at 0), whose limit is well past it (mus_rg_credits) and ordinary
// songs, a marker and a key placed exactly at markerTickLimit and saved
// build the same .s as the original file; one tick further is refused;
// and a raw marker a beat past the limit does change the .s (the check can
// see a longer build). Then the same on mus_cable_car with one chunk ending
// a bar later than the others.
void checkBuildLimit(const QString &projectRoot, const QString &mid2agbArg)
{
    // An explicit path that isn't there is broken wiring: fail. Only the
    // default path may be missing (an unbuilt project), with a SKIP line.
    QString mid2agb = mid2agbArg;
    if (!mid2agb.isEmpty()) {
        if (!check(QFileInfo::exists(mid2agb),
                   qPrintable(QStringLiteral("build limit: mid2agb not found at %1").arg(mid2agb))))
            return;
    } else {
        mid2agb = projectRoot + QStringLiteral("/tools/mid2agb/mid2agb");
#ifdef Q_OS_WIN
        if (!QFileInfo::exists(mid2agb))
            mid2agb += QStringLiteral(".exe");
#endif
        if (!QFileInfo::exists(mid2agb)) {
            std::printf("markercheck: SKIP the build-limit check: mid2agb not found at %s\n",
                        qUtf8Printable(mid2agb));
            return;
        }
    }
    QTemporaryDir tmp;
    if (!check(tmp.isValid(), "build limit: no temp dir"))
        return;
    DecompProject project;
    QString error;
    if (!check(project.open(projectRoot, &error), "build limit: the project did not open"))
        return;
    const auto compile = [&](const QString &dir, const QString &name, const QByteArray &mid,
                             const QStringList &flags) {
        QDir(tmp.path()).mkpath(dir);
        // Same basename in every dir, so the derived asm labels match.
        const QString midPath = tmp.path() + QLatin1Char('/') + dir + QLatin1Char('/') + name;
        const QString sPath = midPath.left(midPath.size() - 4) + QStringLiteral(".s");
        {
            QFile f(midPath);
            if (!f.open(QIODevice::WriteOnly) || f.write(mid) != mid.size())
                return QByteArray();
        }
        QProcess proc;
        proc.start(mid2agb, QStringList() << flags << midPath << sPath);
        if (!proc.waitForFinished(30000) || proc.exitStatus() != QProcess::NormalExit ||
            proc.exitCode() != 0)
            return QByteArray();
        QFile out(sPath);
        return out.open(QIODevice::ReadOnly) ? out.readAll() : QByteArray();
    };
    const QStringList labels = {
        QStringLiteral("mus_cable_car"),  QStringLiteral("mus_rayquaza_appears"),
        QStringLiteral("mus_rg_credits"), QStringLiteral("mus_awaken_legend"),
        QStringLiteral("mus_route101"),   QStringLiteral("mus_littleroot"),
    };
    QByteArray stretchBase;
    SongInfo stretchInfo;
    QStringList stretchFlags;
    for (const QString &label : labels) {
        const SongInfo *song = nullptr;
        for (const SongInfo &s : project.songs()) {
            if (s.label == label && s.isPlayable())
                song = &s;
        }
        const auto expect = [&](bool ok, const char *what) {
            return check(
                ok, qPrintable(
                        QStringLiteral("build limit %1: %2").arg(label, QString::fromUtf8(what))));
        };
        if (!expect(song != nullptr, "the song is missing"))
            continue;
        QFile in(song->midPath);
        const QByteArray orig = in.open(QIODevice::ReadOnly) ? in.readAll() : QByteArray();
        SongDocument doc;
        if (!expect(!orig.isEmpty() && doc.load(*song, &error), "the song did not load"))
            continue;
        const uint64_t limit = doc.markerTickLimit();
        const uint64_t end0 = doc.smf().tracks[0].endTick;
        // A moded key: its 3-byte payload must not change the build either.
        const SongKey key{doc.keyAt(limit).value_or(SongKey{}).sf == 3 ? 4 : 3, true,
                          KeyMode::Dorian};
        expect(!doc.findMarker(limit, nullptr) &&
                   doc.setMarker(limit, QStringLiteral("At the limit")) && doc.setKey(limit, key),
               "a marker or key at the limit was refused");
        expect(!doc.setMarker(limit + 1, QStringLiteral("Past")) &&
                   !doc.setKey(limit + 1, SongKey{-2, false}) && !doc.moveMarker(limit, limit + 1),
               "a marker or key one tick past the limit was not refused");
        if (!expect(doc.save(&error), "the save failed"))
            continue;
        QFile saved(song->midPath);
        const QByteArray edited = saved.open(QIODevice::ReadOnly) ? saved.readAll() : QByteArray();
        const QString name = QFileInfo(song->midPath).fileName();
        const QStringList flags = doc.cfg().rawFlags;
        const QByteArray origS = compile(QStringLiteral("orig"), name, orig, flags);
        const QByteArray editedS = compile(QStringLiteral("edited"), name, edited, flags);
        expect(edited != orig && !origS.isEmpty() && origS == editedS,
               "the .s built with a marker and key at the limit differs (or mid2agb "
               "failed, or nothing was saved)");
        // The control: a raw marker one beat past the limit, past the rule.
        doc.insertRawEvent(0, textMeta(limit + uint64_t(doc.smf().division), 0x06, "Late"));
        const QByteArray lateS = compile(QStringLiteral("late"), name, doc.smf().write(), flags);
        expect(!lateS.isEmpty() && lateS != origS,
               "a marker a beat past the limit left the .s unchanged");
        std::printf("markercheck: build limit %s: chunk 0 ends at %llu, limit %llu\n",
                    qUtf8Printable(label), (unsigned long long)end0, (unsigned long long)limit);
        if (label == QStringLiteral("mus_cable_car")) {
            stretchBase = orig;
            stretchInfo = *song;
            stretchFlags = flags;
        }
    }

    // Chunks with notes that end at different ticks (no vanilla song has
    // them): the limit is the earliest of their ends, not the latest.
    // mus_cable_car with its last chunk with notes a bar longer: a marker and
    // a key at the limit build the stretched file's .s; a beat further
    // lengthens the shorter tracks.
    SmfFile smf;
    if (!check(!stretchBase.isEmpty() && SmfFile::read(stretchBase, &smf, &error),
               "build limit stretched: mus_cable_car did not read"))
        return;
    int last = -1;
    for (size_t t = 0; t < smf.tracks.size(); t++) {
        for (const SmfEvent &ev : smf.tracks[t].events)
            last = ev.isNoteOn() ? int(t) : last;
    }
    if (!check(last > 0, "build limit stretched: mus_cable_car has no notes past chunk 0"))
        return;
    const uint64_t shortEnd = std::max(smf.tracks[0].endTick, smf.tracks[size_t(last)].endTick);
    smf.tracks[size_t(last)].endTick += 4 * uint64_t(smf.division);
    stretchInfo.hasCfg = false;
    SongDocument doc;
    if (!check(doc.loadDraft(smf, stretchInfo, &error),
               "build limit stretched: the stretched song did not load"))
        return;
    const QByteArray base = doc.smf().write();
    const uint64_t limit = doc.markerTickLimit();
    check(limit == shortEnd, "build limit stretched: the limit is not the earlier end");
    check(doc.setMarker(limit, QStringLiteral("At the limit")) &&
              doc.setKey(limit, SongKey{3, true}) && !doc.setMarker(limit + 1, QStringLiteral("P")),
          "build limit stretched: placing at the limit failed, or past it was not refused");
    const QString name = QFileInfo(stretchInfo.midPath).fileName();
    const QByteArray baseS = compile(QStringLiteral("sbase"), name, base, stretchFlags);
    const QByteArray editedS =
        compile(QStringLiteral("sedited"), name, doc.smf().write(), stretchFlags);
    check(!baseS.isEmpty() && baseS == editedS,
          "build limit stretched: a marker and key at the limit changed the .s");
    doc.insertRawEvent(0, textMeta(limit + uint64_t(doc.smf().division), 0x06, "Late"));
    const QByteArray lateS =
        compile(QStringLiteral("slate"), name, doc.smf().write(), stretchFlags);
    check(!lateS.isEmpty() && lateS != baseS,
          "build limit stretched: a marker a beat past the limit left the .s unchanged");
}
} // namespace

bool MainWindow::runMarkerCheck(const QString &projectRoot, const QString &songLabel)
{
    check(!QSettings().contains(QStringLiteral("markerStrip")),
          "the fresh settings store already holds markerStrip");
    check(!QSettings().contains(QStringLiteral("chordGuide")),
          "the fresh settings store already holds chordGuide");
    check(m_chordGuideAction && m_chordGuideAction->isCheckable() &&
              m_chordGuideAction->isChecked(),
          "View → Chord Guide is missing or not on by default");
    check(keymap::Registry::instance().command(QStringLiteral("view.chord_guide")).id ==
                  QStringLiteral("view.chord_guide") &&
              keymap::Registry::instance().bindings(QStringLiteral("view.chord_guide")).isEmpty(),
          "view.chord_guide is not a command, or is bound by default");
    check(m_markersAction && m_markersAction->isCheckable() && !m_markersAction->isChecked(),
          "View → Markers is missing or not off by default");
    const QList<QKeySequence> bound =
        keymap::Registry::instance().bindings(QStringLiteral("markers.add_at_cursor"));
    check(bound.size() == 1 && bound.front() == QKeySequence(QStringLiteral("Shift+M")),
          "markers.add_at_cursor is not bound to Shift+M");
    if (m_audioOk)
        m_audio.holdDeviceForTest(true);
    resize(1400, 900);
    if (!check(openProjectDir(projectRoot, /*interactive=*/false), "the project failed to open"))
        return false;
    loadSongByLabel(songLabel);
    if (!check(m_active && m_active->doc.label() == songLabel, "the song did not load"))
        return false;
    SongView &view = *m_active->view;
    QWidget *strip = view.findChild<QWidget *>(QStringLiteral("markerStrip"));
    if (!check(strip != nullptr, "the window's song view has no marker strip"))
        return false;
    QCoreApplication::processEvents();
    check(!view.markersVisible() && !strip->isVisible(), "the strip is not hidden by default");
    check(!QSettings().contains(QStringLiteral("markerStrip")),
          "opening a song wrote the markerStrip setting");
    m_markersAction->trigger();
    QCoreApplication::processEvents();
    check(view.markersVisible() && strip->isVisible() &&
              QSettings().value(QStringLiteral("markerStrip"), false).toBool(),
          "View → Markers did not show the strip, or did not persist");
    m_markersAction->trigger();
    QCoreApplication::processEvents();
    check(!view.markersVisible() && !strip->isVisible() &&
              !QSettings().value(QStringLiteral("markerStrip"), true).toBool(),
          "View → Markers did not hide the strip, or did not persist");

    // Shift+M from the roll with the strip hidden (the default) shows it
    // through View → Markers, so the choice persists, and opens the editor.
    {
        QWidget &roll = view.timelineSurfaces().roll.widget;
        const auto editor = [&] {
            return strip->findChild<QLineEdit *>(QStringLiteral("markerEditor"));
        };
        const int undoBefore = m_active->doc.undoStack()->index();
        view.setEditCursorTick(uint64_t(m_active->doc.smf().division) * 4);
        key(&roll, Qt::Key_M, Qt::ShiftModifier, QStringLiteral("M"));
        QCoreApplication::processEvents();
        check(m_markersAction->isChecked() && view.markersVisible() && strip->isVisible() &&
                  QSettings().value(QStringLiteral("markerStrip"), false).toBool(),
              "Shift+M on a hidden strip did not check View → Markers, or did not persist");
        check(editor() && !editor()->isHidden(), "Shift+M did not open the marker editor");
        if (editor() && !editor()->isHidden())
            key(editor(), Qt::Key_Escape);
        QCoreApplication::processEvents();
        check((!editor() || editor()->isHidden()) &&
                  m_active->doc.undoStack()->index() == undoBefore,
              "Escape did not close the marker editor, or it left an edit");
        m_markersAction->trigger();
        QCoreApplication::processEvents();
    }
    emit view.markersVisibilityRequested(true);
    QCoreApplication::processEvents();
    check(m_markersAction->isChecked() && view.markersVisible() &&
              QSettings().value(QStringLiteral("markerStrip"), false).toBool(),
          "a show request from the strip did not check View → Markers");
    emit view.markersVisibilityRequested(false);
    QCoreApplication::processEvents();
    check(!m_markersAction->isChecked() && !view.markersVisible(),
          "the strip's own Hide did not uncheck View → Markers");

    // View → Chord Guide (docs/markers/PLAN.md M12) reaches the view and
    // persists; with the strip hidden (as here) the guide still shows. A
    // drum kit track's guide is empty, a pitched track's marks the chord.
    {
        SongDocument &doc = m_active->doc;
        const uint64_t bar = uint64_t(doc.smf().division) * 4;
        check(view.chordGuideEnabled(), "the window's view did not get the chord guide on");
        m_chordGuideAction->trigger();
        QCoreApplication::processEvents();
        check(!view.chordGuideEnabled() &&
                  !QSettings().value(QStringLiteral("chordGuide"), true).toBool(),
              "View → Chord Guide did not turn the guide off, or did not persist");
        m_chordGuideAction->trigger();
        QCoreApplication::processEvents();
        check(view.chordGuideEnabled() &&
                  QSettings().value(QStringLiteral("chordGuide"), false).toBool(),
              "View → Chord Guide did not turn the guide back on, or did not persist");
        check(doc.setMarker(bar, QStringLiteral("Am")), "guide: the window's Am was not added");
        view.commitEditCursor(bar);
        const int selected = view.selectedTrack();
        int drums = 0, pitched = 0;
        bool ok = !view.markersVisible();
        for (int t = 0; t < 16; t++) {
            if (!m_active->timeline->tracks[t].used)
                continue;
            view.selectTrack(t);
            const SongView::VoiceContext ctx = view.voiceContext(bar);
            if (!ctx.voice)
                continue;
            const bool drum = ctx.voice->type & VOICE_KEYSPLIT_ALL;
            const bool single = !(ctx.voice->type & (VOICE_KEYSPLIT | VOICE_KEYSPLIT_ALL));
            const int cgb = ctx.voice->type & VOICE_TYPE_CGB_MASK;
            const bool noise =
                single && (cgb == VOICE_NOISE || (cgb == 0 && (ctx.voice->type & VOICE_TYPE_FIX)));
            const songview::ChordGuide guide = view.chordGuide();
            if (drum || noise) {
                drums += drum;
                ok = ok && guide.empty();
            } else {
                pitched++;
                ok = ok && guide.chordTones == ((1u << 9) | (1u << 0) | (1u << 4)) &&
                     guide.root == 9;
            }
        }
        std::printf("markercheck: chord guide over %d drum-kit and %d pitched tracks\n", drums,
                    pitched);
        check(ok && drums > 0 && pitched > 0,
              "guide: a drum kit showed the guide, a pitched track did not, or the strip's "
              "visibility mattered");
        view.selectTrack(selected);
        doc.undoStack()->undo();
    }
    m_markersAction->trigger();
    QCoreApplication::processEvents();

    // Song Settings' Key row (M16): the tick-0 key, written with the flags
    // as one undo step; None removes it; a locked song's row is disabled.
    {
        SongDocument &doc = m_active->doc;
        QUndoStack *undo = doc.undoStack();
        const int before = undo->index();
        const QByteArray bytes = doc.smf().write();
        const SongCfg cfg = doc.cfg();
        const auto answer = [&](const QString &choose, QString *shown, bool *enabled) {
            bool seen = false;
            DialogAnswerer answer8(
                [&, choose, shown, enabled](QDialog *d) {
                    auto *combo = d->findChild<QComboBox *>(QStringLiteral("songKey"));
                    if (!qobject_cast<SongSettingsDialog *>(d) || !combo)
                        return false;
                    *shown = combo->currentText();
                    *enabled = combo->isEnabled();
                    combo->setCurrentIndex(combo->findText(choose));
                    return combo->currentText() == choose;
                },
                &seen);
            openSongSettings();
            return seen;
        };
        QString shown;
        bool enabled = false;
        check(answer(QStringLiteral("E minor"), &shown, &enabled) &&
                  shown == QStringLiteral("None") && enabled,
              "Song Settings did not show a keyless song's key as None");
        DocKeySig start;
        check(doc.findKeySig(0, &start) && start.key == SongKey{1, true} &&
                  undo->index() == before + 1 && doc.cfg().rawFlags == cfg.rawFlags,
              "Song Settings did not set the tick-0 key as one step");
        check(answer(QStringLiteral("None"), &shown, &enabled) &&
                  shown == QStringLiteral("E minor") && !doc.findKeySig(0, nullptr) &&
                  undo->index() == before + 2,
              "Song Settings did not show the song key, or None did not remove it");
        undo->undo();
        check(doc.keyAt(0) == SongKey{1, true}, "undoing Song Settings' key removal failed");
        undo->undo();
        check(doc.smf().write() == bytes && undo->index() == before,
              "undoing Song Settings' key did not restore the file");
        // Unchanged: nothing pushed.
        check(answer(QStringLiteral("None"), &shown, &enabled) && undo->index() == before,
              "an unchanged Song Settings pushed a command");
        doc.setLocked(true);
        answer(QStringLiteral("A minor"), &shown, &enabled);
        check(!enabled && !doc.findKeySig(0, nullptr) && undo->index() == before,
              "a locked song's Key row was editable or wrote a key");
        doc.setLocked(false);

        // The Key row's mode list: the chosen key's quality's modes, the
        // default first, disabled for None; refilled (back to the default)
        // when the quality changes, kept across a same-quality key; preset
        // from a moded key and never dropped by an unrelated OK.
        const auto settings = [&](const std::function<bool(QComboBox *, QComboBox *)> &fn) {
            bool seen = false;
            DialogAnswerer answerMode(
                [&](QDialog *d) {
                    auto *key = d->findChild<QComboBox *>(QStringLiteral("songKey"));
                    auto *mode = d->findChild<QComboBox *>(QStringLiteral("songKeyMode"));
                    if (!qobject_cast<SongSettingsDialog *>(d) || !key || !mode)
                        return false;
                    return fn(key, mode);
                },
                &seen);
            openSongSettings();
            return seen;
        };
        const auto items = [](QComboBox *combo) {
            QStringList out;
            for (int i = 0; i < combo->count(); i++)
                out << combo->itemText(i);
            return out;
        };
        const QStringList wantMajor{QStringLiteral("Ionian (major)"), QStringLiteral("Lydian"),
                                    QStringLiteral("Mixolydian")};
        const QStringList wantMinor{QStringLiteral("Aeolian (natural minor)"),
                                    QStringLiteral("Dorian"), QStringLiteral("Phrygian"),
                                    QStringLiteral("Locrian")};
        bool noneDisabled = false, majorList = false, keyBuddy = false;
        check(settings([&](QComboBox *key, QComboBox *mode) {
                  noneDisabled = !mode->isEnabled() && mode->count() == 0;
                  for (const QLabel *label : key->window()->findChildren<QLabel *>())
                      keyBuddy = keyBuddy || label->buddy() == key;
                  key->setCurrentIndex(key->findText(QStringLiteral("F major")));
                  majorList =
                      mode->isEnabled() && items(mode) == wantMajor && mode->currentIndex() == 0;
                  mode->setCurrentIndex(mode->findData(int(KeyMode::Lydian)));
                  return true;
              }) &&
                  noneDisabled && majorList,
              "Song Settings' mode list is not disabled for None, or not the major modes");
        check(keyBuddy, "Song Settings' Key label lost its buddy (Alt+K) to the mode row");
        check(doc.keyAt(0) == SongKey{-1, false, KeyMode::Lydian} && undo->index() == before + 1,
              "Song Settings did not set F Lydian");
        bool kept = false, refilled = false, reset = false, sameQuality = false;
        check(settings([&](QComboBox *key, QComboBox *mode) {
                  kept = key->currentText() == QStringLiteral("F major") &&
                         mode->currentText() == QStringLiteral("Lydian");
                  key->setCurrentIndex(key->findText(QStringLiteral("G major")));
                  sameQuality = mode->currentText() == QStringLiteral("Lydian");
                  key->setCurrentIndex(key->findText(QStringLiteral("D minor")));
                  refilled = items(mode) == wantMinor && mode->currentIndex() == 0;
                  key->setCurrentIndex(key->findText(QStringLiteral("F major")));
                  reset = items(mode) == wantMajor && mode->currentIndex() == 0;
                  return false;
              }) &&
                  kept && sameQuality && refilled && reset,
              "Song Settings' mode list did not preset, keep or refill as the key changed");
        check(settings([](QComboBox *, QComboBox *) { return true; }) &&
                  doc.keyAt(0) == SongKey{-1, false, KeyMode::Lydian} &&
                  undo->index() == before + 1,
              "an unchanged Song Settings dropped the key's mode or pushed a command");
        check(settings([](QComboBox *, QComboBox *mode) {
                  mode->setCurrentIndex(mode->findData(int(KeyMode::Mixolydian)));
                  return true;
              }) &&
                  doc.keyAt(0) == SongKey{-1, false, KeyMode::Mixolydian} &&
                  undo->index() == before + 2,
              "Song Settings did not write a mode-only change");
        check(settings([](QComboBox *key, QComboBox *mode) {
                  key->setCurrentIndex(key->findText(QStringLiteral("D minor")));
                  mode->setCurrentIndex(mode->findData(int(KeyMode::Dorian)));
                  return true;
              }) &&
                  doc.keyAt(0) == SongKey{-1, true, KeyMode::Dorian} && undo->index() == before + 3,
              "Song Settings did not set D Dorian");
        doc.setLocked(true);
        bool lockedMode = true;
        settings([&](QComboBox *, QComboBox *mode) {
            lockedMode = mode->isEnabled();
            return false;
        });
        check(!lockedMode, "a locked song's mode list was editable");
        doc.setLocked(false);
        undo->undo();
        undo->undo();
        undo->undo();
        check(doc.smf().write() == bytes && undo->index() == before,
              "undoing Song Settings' mode edits did not restore the file");
    }

    // Typing in the marker editor (usability fixes 2026-12-21): through the
    // window's real key path, Shift+M (markers.add_at_cursor) and M (the
    // roll's mute) are text, not commands, and the editor stays open.
    {
        SongDocument &doc = m_active->doc;
        const uint64_t bar = uint64_t(doc.smf().division) * 4;
        activateWindow();
        QCoreApplication::processEvents();
        view.commitEditCursor(bar + bar / 2);
        const auto markersBefore = markerList(doc);
        const uint32_t mute = view.muteMask();
        const int before = doc.undoStack()->index();
        view.addMarkerAtEditCursor();
        auto *ed = strip->findChild<QLineEdit *>(QStringLiteral("markerEditor"));
        if (check(ed && !ed->isHidden() && QApplication::focusWidget() == ed,
                  "typing: the window's marker editor did not take the keyboard")) {
            realType(ed, QStringLiteral("Mm"));
            check(!ed->isHidden() && QApplication::focusWidget() == ed &&
                      ed->text() == QStringLiteral("Mm") && view.muteMask() == mute &&
                      markerList(doc) == markersBefore && doc.undoStack()->index() == before,
                  "typing: Shift+M or M in the marker editor ran a command");
            realClick(ed, Qt::Key_Escape);
            check(ed->isHidden() && markerList(doc) == markersBefore,
                  "typing: Escape did not close the window's marker editor");
        }
    }

    // Chord audition on the live engine (docs/markers/PLAN.md M10, M11): a
    // DirectSound track sounds the whole chord at once; a CGB track plays
    // it as an upward arpeggio, one note at a time; the Audio page's
    // preference reaches the view; an arpeggio stops on a song swap, a
    // document reset and the view's destruction.
    if (m_audioOk) {
        SongDocument &doc = m_active->doc;
        const uint64_t bar = uint64_t(doc.smf().division) * 4;
        const M4AEngine *engine = m_audio.liveEngineForTest();
        const double rate = m_audio.sampleRate();
        const auto pumpMs = [&](int ms) { m_audio.pumpForTest(uint32_t(rate * ms / 1000.0)); };
        const auto keyed = [&](int track) {
            std::vector<int> keys;
            for (int i = 0; i < MAX_PCM_CHANNELS; i++) {
                const M4APCMChannel &ch = engine->pcmChannels[i];
                if ((ch.status & CHN_ON) && !(ch.status & (CHN_STOP | CHN_IEC)) &&
                    ch.trackIndex == track)
                    keys.push_back(ch.midiKey);
            }
            for (int i = 0; i < MAX_CGB_CHANNELS; i++) {
                const M4ACGBChannel &ch = engine->cgbChannels[i];
                if ((ch.status & CHN_ON) && !(ch.status & (CHN_STOP | CHN_IEC)) &&
                    ch.trackIndex == track)
                    keys.push_back(ch.midiKey);
            }
            std::sort(keys.begin(), keys.end());
            return keys;
        };
        check(doc.setMarker(bar, QStringLiteral("Am")), "audition: the Am marker was not added");
        const std::vector<int> am{57, 60, 64};
        // A track per kind at the marker: a plain DirectSound voice (every
        // chord key on PCM) and a CGB one.
        int poly = -1, mono = -1;
        const int selected = view.selectedTrack();
        for (int t = 0; t < 16; t++) {
            if (!m_active->timeline->tracks[t].used)
                continue;
            view.selectTrack(t);
            const SongView::VoiceContext ctx = view.voiceContext(bar);
            if (!ctx.voice)
                continue;
            int psg = 0;
            for (const int key : am)
                psg += VelocityMap::resolve(ctx.voice, uint8_t(key), ctx.trackVolume, ctx.trackPan)
                           .isPsg();
            if (psg == 3 && mono < 0)
                mono = t;
            else if (psg == 0 && poly < 0 && (ctx.voice->type & 0xC7) == 0 && ctx.voice->wav)
                poly = t;
        }
        if (check(poly >= 0 && mono >= 0, "audition: no DirectSound and CGB track to play on")) {
            std::printf("markercheck: chord audition on tracks %d (DirectSound) and %d (CGB)\n",
                        poly, mono);
            const auto band = [&] {
                const std::vector<MarkerBand> bands = view.markerBands();
                const MarkerBand *b = bandAt(bands, bar);
                return b ? QPointF((b->labelRect.right() + b->x1) / 2, strip->height() / 2.0)
                         : QPointF();
            };
            view.selectTrack(poly);
            pumpMs(1500);
            // The audition's clock stands still, but for the run-out jump
            // below.
            view.setChordAuditionClockForTest(0);
            click(strip, band());
            pumpMs(30);
            check(keyed(poly) == am, "audition: a DirectSound track did not sound the chord");
            pumpMs(1500);
            check(keyed(poly).empty(), "audition: the chord did not stop after its length");

            // The CGB track: one note at a time, upward. The chord before
            // has run out (1.2 s at most): none of its keys is released.
            view.setChordAuditionClockForTest(1300);
            view.selectTrack(mono);
            EmitRecorder rec(&view);
            click(strip, band());
            pumpMs(10);
            std::vector<std::vector<int>> heard{keyed(mono)};
            for (size_t n = 1; n < am.size(); n++) {
                QElapsedTimer wait;
                wait.start();
                while (rec.keys().size() <= n && wait.elapsed() < 2000)
                    QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents, 5);
                pumpMs(10);
                heard.push_back(keyed(mono));
            }
            check(heard == std::vector<std::vector<int>>{{57}, {60}, {64}},
                  "audition: a CGB track did not play the chord one note at a time, upward");
            check(rec.keys(true).empty(),
                  "audition: a run-out chord's keys were released by the next one");
            // In order, one timer tick apart (a loose bound: a loaded
            // machine's ticks run late, never early), its notes' lengths
            // adding up to the chord's.
            bool spaced = rec.keys() == am;
            quint64 total = 0;
            qint64 last = -1000;
            for (const Emitted &e : rec.list) {
                total += e.samples;
                spaced = spaced && e.ms - last >= 20;
                last = e.ms;
            }
            check(spaced && total == chordAuditionSamples(*m_active->timeline, bar),
                  "audition: the arpeggio is not spaced, or overruns the chord's length");
            pumpMs(1500);

            // M11: a DirectSound chord fits the Audio page's polyphony: a
            // thirteenth sounds five notes at the default, three at three.
            check(doc.setMarker(bar, QStringLiteral("Am13")), "audition: Am13 was not set");
            view.selectTrack(poly);
            const auto playAt = [&](int maxPcm) {
                EngineSettings settings = m_engineSettings;
                settings.maxPcmChannels = maxPcm;
                m_settingsDialog->audioPage()->setEngineSettings(settings);
                QElapsedTimer wait; // the page's change applies once it settles
                wait.start();
                while ((view.chordAuditionMaxNotes() != std::min(maxPcm, 6) ||
                        m_audio.maxPcmChannels() != maxPcm) &&
                       wait.elapsed() < 3000)
                    QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents, 5);
                view.setChordAuditionClockForTest(100000 + maxPcm * 10000);
                click(strip, band());
                pumpMs(30);
                const std::vector<int> heard = keyed(poly);
                pumpMs(1500);
                return heard;
            };
            const int defaultPcm = m_engineSettings.maxPcmChannels;
            const std::vector<int> five = playAt(5);
            const std::vector<int> three = playAt(3);
            check(five == std::vector<int>{57, 60, 67, 71, 78},
                  "audition: Am13 did not sound five notes at five PCM channels");
            check(three == std::vector<int>{57, 60, 67},
                  "audition: Am13 did not sound three notes at three PCM channels");
            playAt(defaultPcm);
            doc.undoStack()->undo();
            view.setChordAuditionClockForTest(-1);

            // The Audio page's preference reaches the view.
            m_settingsDialog->audioPage()->setChordAudition(false);
            rec.list.clear();
            view.selectTrack(poly);
            click(strip, band());
            check(!view.chordAuditionEnabled() && rec.list.empty(),
                  "audition: turning the preference off did not reach the view");
            m_settingsDialog->audioPage()->setChordAudition(true);
            check(view.chordAuditionEnabled(), "audition: the preference did not come back");
            pumpMs(1500);

            // A standalone view on the same song and voicegroup: song swap,
            // document reset and destruction stop an arpeggio mid-way.
            const auto midArp = [&](const std::function<void(SongView &)> &cut, bool stops,
                                    const char *what) {
                auto sv = std::make_unique<SongView>();
                sv->setSong(m_active->timeline.get(), m_active->voicegroup);
                sv->setDocument(&doc);
                sv->selectTrack(mono);
                EmitRecorder r(sv.get());
                check(sv->auditionChordMarker(bar) && r.list.size() == 1, what);
                cut(*sv);
                const size_t after = r.list.size();
                if (stops) {
                    waitMs(400);
                    check(r.list.size() == after, what);
                }
                sv.reset();
                waitMs(400); // a dangling timer would fire into the dead view
            };
            midArp(
                [&](SongView &sv) { sv.setSong(m_active->timeline.get(), m_active->voicegroup); },
                true, "audition: a song swap did not stop the arpeggio");
            midArp([&](SongView &sv) { sv.setDocument(nullptr); }, true,
                   "audition: a document reset did not stop the arpeggio");
            midArp([&](SongView &) {}, false, "audition: destroying the view mid-arpeggio");
        }
        view.selectTrack(selected);
        doc.undoStack()->undo();
    } else {
        std::printf("markercheck: chord audition on the live engine skipped: no audio device\n");
    }

    if (m_audioOk)
        m_audio.holdDeviceForTest(false);
    return g_failures == 0;
}

int runMarkerCheck(const QString &projectRoot, const QString &songLabel, const QString &mid2agbPath)
{
    QTemporaryDir settingsDir;
    if (!settingsDir.isValid()) {
        std::fprintf(stderr, "markercheck: no temp dir for settings\n");
        return 1;
    }
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, settingsDir.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QStandardPaths::setTestModeEnabled(true);

    DecompProject project;
    QString error;
    if (!project.open(projectRoot, &error)) {
        std::fprintf(stderr, "markercheck: %s\n", qUtf8Printable(error));
        return 1;
    }
    const SongInfo *info = nullptr;
    for (const SongInfo &song : project.songs()) {
        if (song.label == songLabel && song.isPlayable())
            info = &song;
    }
    if (!info) {
        std::fprintf(stderr, "markercheck: no playable song %s\n", qUtf8Printable(songLabel));
        return 1;
    }

    // The song with foreign markers written in: chunk 0 Marker metas, a
    // Text meta and a ":" (neither a marker), an over-long and a
    // control-character label, one in chunk 1, two sharing a tick.
    SmfFile smf;
    if (!SmfFile::readFile(info->midPath, &smf, &error) || smf.tracks.size() < 2) {
        std::fprintf(stderr, "markercheck: %s needs two chunks: %s\n", qUtf8Printable(songLabel),
                     qUtf8Printable(error));
        return 1;
    }
    const uint64_t bar = uint64_t(smf.division) * 4;
    insertEvent(smf.tracks[0], textMeta(0, 0x06, "Intro"));
    insertEvent(smf.tracks[0], textMeta(2 * bar, 0x06, "Verse A"));
    insertEvent(smf.tracks[0], textMeta(2 * bar, 0x01, "not a marker"));
    insertEvent(smf.tracks[0], textMeta(3 * bar, 0x06, ":"));
    insertEvent(smf.tracks[0], textMeta(4 * bar, 0x06, "Bridge" + QByteArray(66, 'x')));
    insertEvent(smf.tracks[0], textMeta(5 * bar, 0x06, QByteArray("Ch\x01orus")));
    insertEvent(smf.tracks[1], textMeta(6 * bar, 0x06, "Other chunk"));
    insertEvent(smf.tracks[0], textMeta(7 * bar, 0x06, "Dup first"));
    insertEvent(smf.tracks[1], textMeta(7 * bar, 0x06, "Dup second"));
    const QByteArray bytes = smf.write();
    {
        QFile out(info->midPath);
        if (!out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size()) {
            std::fprintf(stderr, "markercheck: cannot write %s\n", qUtf8Printable(info->midPath));
            return 1;
        }
    }
    SmfFile reread;
    SmfFile::read(bytes, &reread, &error);

    // A modal dialog with nobody to answer it would hang the harness (an
    // answerer that expired first on a slow machine, or a dialog that should
    // never have opened): after 2 s it is rejected and the run fails.
    QTimer watchdog;
    int strayPolls = 0;
    watchdog.setInterval(100);
    QObject::connect(&watchdog, &QTimer::timeout, [&strayPolls] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog || g_liveAnswerers > 0) {
            strayPolls = 0;
            return;
        }
        if (++strayPolls < 20)
            return;
        strayPolls = 0;
        std::fprintf(stderr, "  stray dialog \"%s\"\n", qUtf8Printable(dialog->windowTitle()));
        check(false, "a modal dialog opened with no harness answer waiting");
        dialog->reject();
    });
    watchdog.start();

    QElapsedTimer timer;
    timer.start();
    checkDocument(*info, reread, bytes, bar);
    checkTrackOps(*info);
    checkDeleteTrackClamp(*info);
    checkKeyType();
    checkKeyDocument(*info, reread, bar);
    // The strip runs on the file as injected (checkDocument saved one more
    // marker; put the original back).
    {
        QFile out(info->midPath);
        if (out.open(QIODevice::WriteOnly))
            out.write(bytes);
    }
    checkStrip(*info, bar);
    checkNavigation(*info, bar);
    checkKeyStrip(*info, bar);
    checkUsability(*info, bar);
    checkChordStrip(*info, bar);
    checkChordGuide(*info, bar);
    checkFromSelection(*info, bar);
    checkLimitAndStaleEditor(*info);
    checkBuildLimit(projectRoot, mid2agbPath);
    {
        MainWindow window;
        window.show();
        window.runMarkerCheck(projectRoot, songLabel);
    }
    if (g_failures == 0)
        std::printf("markercheck: OK (%lld ms)\n", (long long)timer.elapsed());
    return g_failures ? 1 : 0;
}
