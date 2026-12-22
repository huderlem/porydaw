#include "mainwindow.h"

#include <QApplication>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QDebug>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QEvent>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPainter>
#include <QProgressDialog>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QSaveFile>
#include <QScopedValueRollback>
#include <QSet>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyle>
#include <QTabBar>
#include <QTabWidget>
#include <QTextStream>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QUndoGroup>
#include <QUuid>

#include <QChildEvent>
#include <QCloseEvent>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFrame>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMimeData>
#include <QTemporaryDir>
#include <QUrl>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <dwmapi.h>
#include <windows.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>

#include "audio/cpuprofile.h"
#include "audio/mcu.h"
#include "audio/midiinput.h"
#include "audio/sampleimport.h"
#include "audio/sf2reader.h"
#include "audio/wavexport.h"
#include "core/miditimeline.h"
#include "project/bundlearchive.h"
#include "project/bundleexport.h"
#include "project/bundleimport.h"
#include "project/samplereg.h"
#include "project/sidecar.h"
#include "project/songregistry.h"
#include "project/songsmk.h"
#include "ui/audiosettingspage.h"
#include "ui/bundleimportdialog.h"
#include "ui/companionwidget.h"
#include "ui/cpupanel.h"
#include "ui/keymap.h"
#include "ui/layout.h"
#include "ui/midisettingspage.h"
#include "ui/newsongwizard.h"
#include "ui/polyphonypanel.h"
#include "ui/sampleeditordialog.h"
#include "ui/settingsdialog.h"
#include "ui/sf2zonepicker.h"
#include "ui/songlistpanel.h"
#include "ui/songsettingsdialog.h"
#include "ui/songview.h"
#include "ui/theme/themecontroller.h"
#include "ui/theme/themeruntime.h"
#include "ui/typography.h"
#include "ui/viewsidecar.h"
#include "ui/virtualkeyboardwindow.h"
#include "ui/voicegroupbrowser.h"
#ifdef PORYDAW_SCRIPTING
#include "scripting/pluginspage.h"
#include "scripting/scriptconsole.h"
#include "scripting/scripthost.h"
#endif

#include <QUndoCommand>

namespace {
constexpr int kVoiceEditCommandId = 0x7661; // 'va': voice-edit merge id
constexpr int kIdleUiIntervalMs = 500;
constexpr int kPlaybackUiIntervalMs = 100;
// The longest the playhead timer waits for the engine to apply a Pause or
// Stop: one callback (two at most) even at the largest audio period. Past it
// the device has stalled and the playhead is as final as it will get.
constexpr qint64 kTransportSettleTimeoutMs = 1000;

const QString kLastOpenSongsKey = QStringLiteral("lastOpenSongs");
const QString kLastSongLabelKey = QStringLiteral("lastSongLabel");
const QString kVelocityColorsKey = QStringLiteral("velocityNoteColors");
const QString kNoteNamesKey = QStringLiteral("noteNames");
const QString kVelocityLaneKey = QStringLiteral("velocityLane");
// A warning box for an error whose first line is the explanation and whose
// other lines list what it is about: unindented lines name a place, indented
// ones quote source text (set in a fixed font, unwrapped). The error itself
// stays plain text because scripts and the harnesses read it too.
void showListedWarning(QWidget *parent, const QString &title, const QString &error)
{
    const qsizetype split = error.indexOf(QLatin1Char('\n'));
    if (split < 0) {
        QMessageBox::warning(parent, title, error);
        return;
    }
    const QString fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont).family();
    // A long list would push the box's buttons off a laptop screen (a
    // Modern Emerald song once listed 40+ .aif samples), so the box shows
    // the first few entries and keeps the whole list behind Show Details,
    // which scrolls. An entry is an unindented line plus the indented lines
    // quoting it, so a cut never separates a place from its source text.
    constexpr int kShownEntries = 8;
    const QStringList lines = error.mid(split + 1).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    int entries = 0;
    qsizetype shownLines = lines.size();
    for (qsizetype i = 0; i < lines.size(); i++) {
        if (i > 0 && lines.at(i).startsWith(QLatin1Char(' ')))
            continue;
        if (entries++ == kShownEntries)
            shownLines = i;
    }
    const bool truncated = entries > kShownEntries + 2;
    QString list;
    for (const QString &line : truncated ? lines.first(shownLines) : lines) {
        if (line.startsWith(QLatin1Char(' ')))
            list += QStringLiteral("<div style=\"margin-left:16px; "
                                   "font-family:'%1'; white-space:pre\">%2</div>")
                        .arg(fixed, line.trimmed().toHtmlEscaped());
        else {
            // Bold up to a parenthesised aside, so a long one stays readable.
            const qsizetype aside = line.indexOf(QStringLiteral(" ("));
            const QString name = aside < 0 ? line : line.left(aside);
            list += QStringLiteral("<div style=\"margin-top:8px\"><b>%1</b>%2</div>")
                        .arg(name.toHtmlEscaped(),
                             aside < 0 ? QString() : line.mid(aside).toHtmlEscaped());
        }
    }
    if (truncated)
        list += QStringLiteral("<div style=\"margin-top:8px\">%1</div>")
                    .arg(QObject::tr("…and %n more (see Details)", nullptr, entries - kShownEntries)
                             .toHtmlEscaped());
    QMessageBox box(QMessageBox::Warning, title, error.left(split), QMessageBox::Ok, parent);
    box.setTextFormat(Qt::PlainText);
    box.setInformativeText(list);
    if (truncated)
        box.setDetailedText(lines.join(QLatin1Char('\n')));
    box.exec();
}

// Records a plugin dock's close button (see MainWindow::addPluginDock).
class PluginDockCloseRecorder : public QObject
{
  public:
    PluginDockCloseRecorder(QString key, QObject *parent) : QObject(parent), m_key(std::move(key))
    {}
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::Close) {
            QSettings settings;
            settings.setValue(m_key, true);
        }
        return QObject::eventFilter(watched, event);
    }

  private:
    QString m_key;
};

const QString kCompanionKey = QStringLiteral("showCompanion");
const QString kCompanionPlaceKey = QStringLiteral("companionPlacement");
const QString kCompanionScaleKey = QStringLiteral("companionScale");
const QString kCompanionImageKey = QStringLiteral("companionImage");
const QString kAutomationLanesKey = QStringLiteral("automationLanes");
const QString kSystemFontKey = QStringLiteral("systemFont");
const QString kFollowPlayheadKey = QStringLiteral("followPlayhead");
// Output level in percent of unity (0–200). App-wide, like Follow Playhead:
// it's the user's listening level, not a property of any song or project.
const QString kOutputLevelKey = QStringLiteral("outputLevel");
// The metronome (docs/metronome/PLAN.md M4, M7): on/off and volume in
// percent, app-wide like Follow Playhead.
const QString kMetronomeKey = QStringLiteral("metronome");
const QString kMetronomeVolumeKey = QStringLiteral("metronomeVolume");
const QString kCountInBarsKey = QStringLiteral("countInBars");
// The CPU readout's budget in GBA cycles per frame (docs/cpu-meter/PLAN.md
// D1, amended 2026-10-29), app-wide like the engine knobs beside it. The
// first release stored percent of the VBlank window under the legacy key;
// loadCpuBudgetCycles converts it once.
const QString kCpuBudgetKey = QStringLiteral("engine/cpuBudgetCycles");
const QString kChordAuditionKey = QStringLiteral("chordMarkerAudition");
const QString kCpuBudgetLegacyPercentKey = QStringLiteral("engine/cpuBudgetPercent");
// The CPU profile strip under the ruler (docs/cpu-meter/PLAN.md D3), on by
// default: a thin band, it costs the roll little height.
const QString kCpuProfileKey = QStringLiteral("cpuProfileStrip");
// View → Markers (docs/markers/PLAN.md M4): app-wide, shown by default.
const QString kMarkersKey = QStringLiteral("markerStrip");
// The keyboard column's chord and scale guide (docs/markers/PLAN.md M12).
const QString kChordGuideKey = QStringLiteral("chordGuide");
// Edits recompute the profile once they have paused this long.
constexpr int kCpuProfileDebounceMs = 500;
// Punch recording on/off (docs/punch/PLAN.md P1), app-wide like the
// metronome.
const QString kPunchKey = QStringLiteral("punch");
// Whether the Virtual MIDI Keyboard window shows (docs/virtual-keyboard/
// PLAN.md D1); the window persists its own octave, velocity and geometry.
const QString kVirtualKeyboardVisibleKey = QStringLiteral("virtualKeyboard/visible");
// The output device's buffering (Settings → Audio → Output device):
// buffer size in ms (0 = the backend's default) and WASAPI exclusive mode.
const QString kAudioPeriodMsKey = QStringLiteral("audio/periodMs");
const QString kAudioExclusiveKey = QStringLiteral("audio/exclusive");

#ifdef Q_OS_WIN
// These names and values come from the current Windows SDK. The bundled
// MinGW header stops at DWMWA_PASSIVE_UPDATE_MODE, so keep the compatibility
// values strongly typed until its dwmapi.h catches up. Both attributes exist
// since Windows 11; on Windows 10 DwmSetWindowAttribute rejects them and the
// stock title bar stays, which is the intended graceful fallback.
enum class DwmWindowAttribute : DWORD {
    CaptionColor = 35, // DWMWA_CAPTION_COLOR
    TextColor = 36,    // DWMWA_TEXT_COLOR
};
#endif

QIcon tintedStandardIcon(QWidget &widget, QStyle::StandardPixmap icon, const QSize &size)
{
    const auto tinted = [&](themes::Role role) {
        auto pixmap = widget.style()->standardIcon(icon).pixmap(size, widget.devicePixelRatioF());
        QPainter painter(&pixmap);
        painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
        painter.fillRect(pixmap.rect(), themes::color(role));
        painter.end();
        return pixmap;
    };
    // Transport glyphs use their own role so toolbar-label changes cannot
    // silently retint playback controls. The hover (Active) and checked (On)
    // variants follow the button ramp's paired text colors, so the glyph
    // stays readable on the hover and checked fills the theme sheet paints.
    // Disabled gets an explicit theme tint: Qt's generated gray-out barely
    // shifts a light glyph on a dark toolbar.
    QIcon result(tinted(themes::Role::transport_text));
    result.addPixmap(tinted(themes::Role::button_hover_text), QIcon::Active, QIcon::Off);
    result.addPixmap(tinted(themes::Role::button_pressed_text), QIcon::Normal, QIcon::On);
    result.addPixmap(tinted(themes::Role::button_pressed_text), QIcon::Active, QIcon::On);
    result.addPixmap(tinted(themes::Role::disabled_text), QIcon::Disabled, QIcon::Off);
    result.addPixmap(tinted(themes::Role::disabled_text), QIcon::Disabled, QIcon::On);
    return result;
}
// Record's glyph, painted (no style has a record pixmap): a dot in the
// playhead's fixed identity red, every theme alike, as on any recorder.
// Checked (recording) it fills the whole glyph area brighter; disabled it
// takes the same theme tint as the other transport glyphs.
QIcon recordIcon(QWidget &widget, const QSize &size)
{
    const qreal dpr = widget.devicePixelRatioF();
    const auto dot = [&](const QColor &color, qreal scale) {
        QPixmap pixmap(size * dpr);
        pixmap.setDevicePixelRatio(dpr);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        const qreal d = std::min(size.width(), size.height()) * scale;
        painter.drawEllipse(QRectF((size.width() - d) / 2, (size.height() - d) / 2, d, d));
        painter.end();
        return pixmap;
    };
    const QColor red = themes::color(themes::Role::song_view_playhead);
    QIcon result(dot(red, 0.55));
    result.addPixmap(dot(red.lighter(115), 0.55), QIcon::Active, QIcon::Off);
    result.addPixmap(dot(red.lighter(125), 0.65), QIcon::Normal, QIcon::On);
    result.addPixmap(dot(red.lighter(125), 0.65), QIcon::Active, QIcon::On);
    result.addPixmap(dot(themes::color(themes::Role::disabled_text), 0.55), QIcon::Disabled,
                     QIcon::Off);
    result.addPixmap(dot(themes::color(themes::Role::disabled_text), 0.55), QIcon::Disabled,
                     QIcon::On);
    return result;
}
// The metronome's glyph, painted (no style has one): a tapered body with a
// pendulum leaning off center, tinted like the other transport glyphs.
QIcon metronomeIcon(QWidget &widget, const QSize &size)
{
    const qreal dpr = widget.devicePixelRatioF();
    const auto glyph = [&](themes::Role role) {
        QPixmap pixmap(size * dpr);
        pixmap.setDevicePixelRatio(dpr);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        const QColor color = themes::color(role);
        const qreal s = std::min(size.width(), size.height());
        const qreal x0 = (size.width() - s) / 2, y0 = (size.height() - s) / 2;
        const auto at = [&](qreal fx, qreal fy) { return QPointF(x0 + fx * s, y0 + fy * s); };
        QPen pen(color, std::max<qreal>(1.0, s * 0.09));
        pen.setJoinStyle(Qt::RoundJoin);
        pen.setCapStyle(Qt::RoundCap);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        const QPointF body[] = {at(0.38, 0.14), at(0.62, 0.14), at(0.80, 0.86), at(0.20, 0.86)};
        painter.drawPolygon(body, 4);
        painter.drawLine(at(0.24, 0.70), at(0.76, 0.70));
        painter.drawLine(at(0.50, 0.70), at(0.70, 0.26));
        painter.end();
        return pixmap;
    };
    QIcon result(glyph(themes::Role::transport_text));
    result.addPixmap(glyph(themes::Role::button_hover_text), QIcon::Active, QIcon::Off);
    result.addPixmap(glyph(themes::Role::button_pressed_text), QIcon::Normal, QIcon::On);
    result.addPixmap(glyph(themes::Role::button_pressed_text), QIcon::Active, QIcon::On);
    result.addPixmap(glyph(themes::Role::disabled_text), QIcon::Disabled, QIcon::Off);
    result.addPixmap(glyph(themes::Role::disabled_text), QIcon::Disabled, QIcon::On);
    return result;
}
// Punch's glyph, painted (no style has one): a pair of brackets, the punch
// range, around a small dot, tinted like the other transport glyphs.
QIcon punchIcon(QWidget &widget, const QSize &size)
{
    const qreal dpr = widget.devicePixelRatioF();
    const auto glyph = [&](themes::Role role) {
        QPixmap pixmap(size * dpr);
        pixmap.setDevicePixelRatio(dpr);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        const QColor color = themes::color(role);
        const qreal s = std::min(size.width(), size.height());
        const qreal x0 = (size.width() - s) / 2, y0 = (size.height() - s) / 2;
        const auto at = [&](qreal fx, qreal fy) { return QPointF(x0 + fx * s, y0 + fy * s); };
        QPen pen(color, std::max<qreal>(1.0, s * 0.09));
        pen.setJoinStyle(Qt::MiterJoin);
        pen.setCapStyle(Qt::FlatCap);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        const QPointF left[] = {at(0.34, 0.18), at(0.16, 0.18), at(0.16, 0.82), at(0.34, 0.82)};
        const QPointF right[] = {at(0.66, 0.18), at(0.84, 0.18), at(0.84, 0.82), at(0.66, 0.82)};
        painter.drawPolyline(left, 4);
        painter.drawPolyline(right, 4);
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        const qreal d = s * 0.26;
        painter.drawEllipse(QRectF(at(0.5, 0.5) - QPointF(d / 2, d / 2), QSizeF(d, d)));
        painter.end();
        return pixmap;
    };
    QIcon result(glyph(themes::Role::transport_text));
    result.addPixmap(glyph(themes::Role::button_hover_text), QIcon::Active, QIcon::Off);
    result.addPixmap(glyph(themes::Role::button_pressed_text), QIcon::Normal, QIcon::On);
    result.addPixmap(glyph(themes::Role::button_pressed_text), QIcon::Active, QIcon::On);
    result.addPixmap(glyph(themes::Role::disabled_text), QIcon::Disabled, QIcon::Off);
    result.addPixmap(glyph(themes::Role::disabled_text), QIcon::Disabled, QIcon::On);
    return result;
}
} // namespace

// A voicegroup voice edit, on its tab's undo stack: song and voicegroup
// share one undo/save pipeline, so Ctrl+Z walks both kinds of edit in order.
// Value-based (before/after per slot): it applies through whichever source
// the session has open, which keeps undo/redo correct even after a -G
// voicegroup switch reopened the file from disk (see
// MainWindow::replayVoiceEdits). The session pointer is safe to hold: the
// command lives in that session's own undo stack, so they die together.
// A non-empty text names a whole-voice replacement (the dock's Paste /
// Clear): a standalone entry that never merges with its neighbours.
class VoiceEditCommand : public QUndoCommand
{
  public:
    VoiceEditCommand(MainWindow *window, SongSession *session, const QString &loadName, int slot,
                     const VgVoice &before, const VgVoice &after, bool structural,
                     const QString &text = QString())
        : QUndoCommand(text.isEmpty() ? QObject::tr("edit voice %1").arg(slot) : text)
        , m_window(window)
        , m_session(session)
        , m_loadName(loadName)
        , m_slot(slot)
        , m_before(before)
        , m_after(after)
        , m_structural(structural)
        , m_standalone(!text.isEmpty())
    {}

    const QString &loadName() const { return m_loadName; }
    // A draft's unwritten voicegroup was renamed (MainWindow::
    // renameDraftVoicegroup): its edits follow it to the new name.
    void retarget(const QString &loadName) { m_loadName = loadName; }
    int slot() const { return m_slot; }
    const VgVoice &after() const { return m_after; }

    int id() const override { return kVoiceEditCommandId; }

    // Spin boxes commit every step of a click-and-hold gesture; steps that
    // keep changing the same fields of the same voice collapse into one undo
    // entry. A run that lands back on its starting value vanishes entirely.
    // A standalone replacement takes no part in a run on either side: a
    // scalar-only paste would otherwise fold into an earlier ADSR drag.
    bool mergeWith(const QUndoCommand *other) override
    {
        auto *o = static_cast<const VoiceEditCommand *>(other);
        if (m_standalone || o->m_standalone || o->m_loadName != m_loadName || o->m_slot != m_slot ||
            m_structural || o->m_structural ||
            changedFields(o->m_before, o->m_after) != changedFields(m_before, m_after))
            return false;
        m_after = o->m_after;
        if (m_after == m_before)
            setObsolete(true);
        return true;
    }

    void redo() override
    {
        m_window->applyVoiceEdit(*m_session, m_loadName, m_slot, m_after, m_structural);
    }
    void undo() override
    {
        m_window->applyVoiceEdit(*m_session, m_loadName, m_slot, m_before, m_structural);
    }

  private:
    static uint changedFields(const VgVoice &a, const VgVoice &b)
    {
        uint mask = 0;
        mask |= uint(a.macro != b.macro) << 0;
        mask |= uint(a.key != b.key) << 1;
        mask |= uint(a.pan != b.pan) << 2;
        mask |= uint(a.symbol != b.symbol) << 3;
        mask |= uint(a.keysplitTable != b.keysplitTable) << 4;
        mask |= uint(a.sweep != b.sweep) << 5;
        mask |= uint(a.duty != b.duty) << 6;
        mask |= uint(a.period != b.period) << 7;
        mask |= uint(a.attack != b.attack) << 8;
        mask |= uint(a.decay != b.decay) << 9;
        mask |= uint(a.sustain != b.sustain) << 10;
        mask |= uint(a.release != b.release) << 11;
        return mask;
    }

    MainWindow *m_window;
    SongSession *m_session;
    QString m_loadName;
    int m_slot;
    VgVoice m_before;
    VgVoice m_after;
    bool m_structural;
    bool m_standalone;
};

// The lane menus' MIDI section as midi has it (MainWindow::syncMidiControls).
static SongView::MidiControls midiControlsOf(const MidiInput &midi)
{
    SongView::MidiControls controls;
    controls.keyboard = !midi.openKeyboardPorts().isEmpty();
    controls.routes = midi.routes();
    controls.learning = midi.learnLane();
    return controls;
}

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent)
{
    setAcceptDrops(true); // song bundles (dragEnterEvent/dropEvent)
    setWindowTitle(QStringLiteral("porydaw"));
    resize(::layout::fontPx(92), ::layout::fontPx(57));
    m_engineSettings = EngineSettings::load();
    m_themeSettings = std::make_unique<QSettings>();
    m_themeController = std::make_unique<themes::ThemeController>(*qApp, *m_themeSettings);
    // Before restore(): the theme apply installs the Body font, so the
    // system-font preference must already be in force for the first paint.
    typography::setUseSystemFont(m_themeSettings->value(kSystemFontKey, false).toBool());
    m_themeController->restore();
    updateWindowFrameTheme();
    // Before buildUi: the transport's Record action and the Settings
    // window's MIDI page bind to it. Opens every enabled port right away.
    m_midiInput = std::make_unique<MidiInput>();
#ifdef PORYDAW_SCRIPTING
    // Before buildUi: the Script Console dock and the Plugins page bind to
    // the host. Nothing loads until loadPlugins().
    m_scriptHost = std::make_unique<scripting::ScriptHost>(this);
    {
        scripting::HostBindings bindings;
        bindings.play = [this] { startPlayback(); };
        bindings.pause = [this] { pausePlayback(); };
        bindings.stop = [this] { stopPlayback(); };
        // The edit cursor is the seek target: moving it seeks while
        // playing/paused (the editCursorMoved connect), and the next Play
        // starts there while stopped.
        bindings.seekTick = [this](uint64_t tick) {
            if (m_active)
                m_active->view->commitEditCursor(tick);
        };
        bindings.statusMessage = [this](const QString &text) {
            statusBar()->showMessage(text, 6000);
        };
        bindings.addGlobalAction = [this](QAction *action) { addAction(action); };
        bindings.addDock = [this](QDockWidget *dock, Qt::DockWidgetArea area) {
            addPluginDock(dock, area);
        };
        bindings.pluginsMenu = [this]() -> QMenu * { return m_pluginsMenu; };
        bindings.openSong = [this](const QString &label, bool newTab) {
            // A draft is in no song list yet: its tab is the song.
            if (SongSession *open = draftHolding(label)) {
                m_tabs->setCurrentWidget(open->view);
                return m_active == open;
            }
            for (const SongInfo &song : m_project.songs()) {
                if (song.label == label && song.isPlayable()) {
                    loadSong(song, newTab);
                    return m_active && m_active->doc.label() == label;
                }
            }
            return false;
        };
        bindings.renderWav = [this](const QString &path, const WavExportOptions &opts,
                                    double *seconds, QString *error) {
            return renderActiveSongWav(path, opts, seconds, error);
        };
        bindings.registerSong = [this](const QString &label, const QString &constant,
                                       const QString &player, int *songId, QString *error) {
            return registerSongByLabel(label, constant, player, songId, error);
        };
        bindings.unregisterSong = [this](const QString &label, QString *error) {
            return unregisterSongByLabel(label, error);
        };
        bindings.reloadProject = [this](QString *error) { return reloadProject(error); };
        bindings.saveSong = [this](QString *error) {
            if (!m_active) {
                *error = tr("no song is open");
                return false;
            }
            if (!saveSession(*m_active)) {
                *error = tr("the song could not be saved");
                return false;
            }
            return true;
        };
        bindings.engineSettings = [this] { return m_engineSettings; };
        bindings.setEngineSettings = [this](const EngineSettings &settings, QString *error) {
            if (!m_settingsDialog) {
                *error = tr("the Settings window is not available");
                return false;
            }
            // The page reports only a real change, and its report is what
            // persists, applies and announces the settings (buildSettingsDialog).
            m_settingsDialog->audioPage()->setEngineSettings(settings);
            return true;
        };
        bindings.cpuBudgetCycles = [this] { return m_cpuBudgetCycles; };
        bindings.cpuPeakShown = [this] { return cpuPeakShown(); };
        bindings.cpuProfile = [this]() -> std::shared_ptr<const CpuProfile> {
            // Only a profile of the song as it stands, and only while the
            // strip is shown (hidden, a kept profile is not reported).
            if (!m_active || m_active->cpuProfileStale || !m_cpuProfileAction ||
                !m_cpuProfileAction->isChecked())
                return nullptr;
            return m_active->cpuProfile;
        };
        bindings.createVoicegroup = [this](const QString &name, const QString &copyFromArg,
                                           QString *error) {
            return createVoicegroupNamed(name, copyFromArg, error);
        };
        bindings.exportBundle = [this](const QString &label, const QString &path, int *samples,
                                       QString *error) {
            return exportBundleByLabel(label, path, samples, error);
        };
        bindings.importBundle = [this](const QString &path,
                                       const scripting::BundleImportRequest &request,
                                       scripting::BundleImportResult *result, QString *error) {
            SongBundle::ImportPlan plan;
            if (!importBundleFile(path, {request.label, request.constant, request.player}, &plan,
                                  error))
                return false;
            result->label = plan.label;
            result->constant = plan.constant;
            result->player = plan.player;
            result->voicegroupArg = DecompProject::cfgFromFlags(plan.flags).voicegroupArg;
            result->warnings = plan.warnings;
            return true;
        };
        bindings.voicegroupCatalog = [this]() {
            scripting::VoicegroupCatalog out;
            if (!m_project.isOpen())
                return out;
            const VgCatalog &c = vgCatalog(m_project.root());
            out.groupArgs = c.groupArgs;
            out.directSound = c.directSound;
            out.cries = c.cries;
            out.voiceMacroWords = c.voiceMacroWords;
            out.progWave = c.progWave;
            out.drumkits = c.drumkits;
            out.keysplits = c.keysplits;
            for (const auto &def : c.synths.defs)
                out.synths.append(def.first);
            return out;
        };
        bindings.voicegroupChoices = [this]() {
            // The active draft's own new voicegroup counts, as in the dock.
            if (m_active && !m_active->bundle)
                return voicegroupChoices(*m_active);
            return m_project.isOpen() ? vgCatalog(m_project.root()).groupArgs : QStringList();
        };
        bindings.typicalAdsr = [this](VgMacro macro, const QString &symbol, VgAdsr *out) {
            *out = m_project.isOpen()
                       ? vgDefaultAdsr(vgCatalog(m_project.root()).typicalAdsr, macro, symbol)
                       : vgDefaultAdsr(VgAdsrDefaults(), macro, symbol);
        };
        bindings.editVoice = [this](SongSession &session, int slot, const VgVoice &voice,
                                    QString *error) {
            return pushVoiceEdit(session, slot, voice, error);
        };
        bindings.audio = &m_audio;
        bindings.project = &m_project;
        bindings.midi = m_midiInput.get();
        m_scriptHost->setBindings(std::move(bindings));
    }
#endif
    buildUi();
    buildSettingsDialog();

    QSettings settings;
    restoreGeometry(settings.value(QStringLiteral("windowGeometry")).toByteArray());
    restoreState(settings.value(QStringLiteral("windowState")).toByteArray());
    updateDockTabFonts();
    m_songList->restoreFilters(settings.value(QStringLiteral("songFilterText")).toString(),
                               settings.value(QStringLiteral("songFilterSort")).toInt(),
                               settings.value(QStringLiteral("songFilterCategory")).toString());

    QString audioError;
    // Before init: the audio thread drains the MIDI input from its first
    // callback. MidiInput outlives the audio thread (~MainWindow shuts the
    // engine down first).
    m_audio.setMidiInputRing(&m_midiInput->ring());
    syncLiveSettings();
    connect(m_midiInput.get(), &MidiInput::settingsChanged, this, &MainWindow::syncLiveSettings);
    m_audioOk = m_audio.init(&audioError);
    if (m_audioOk && m_audio.deviceConfig() != m_settingsDialog->audioPage()->deviceConfig()) {
        // init fell back to the defaults: the saved settings don't open.
        saveDeviceConfig(m_audio.deviceConfig());
        m_settingsDialog->audioPage()->setDeviceConfig(m_audio.deviceConfig());
    }
    refreshDeviceStatus();
    if (!m_audioOk) {
        QMessageBox::warning(this, tr("Audio Error"),
                             tr("%1\n\nPlayback will be unavailable.").arg(audioError));
    } else if (m_audio.usingNullBackend()) {
        // Non-modal: harnesses construct MainWindow offscreen and must not
        // block on a dialog (CI runs without a real audio server).
        auto *box = new QMessageBox(QMessageBox::Warning, tr("No Audio Output"),
                                    tr("No working audio backend was found, so playback will be "
                                       "silent.\n\nOn WSL this usually means the Linux distro is "
                                       "missing the PulseAudio client library (sudo apt install "
                                       "libpulse0) or WSLg is out of date (run \"wsl --update\" "
                                       "from Windows, then restart WSL)."),
                                    QMessageBox::Ok, this);
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->show();
    }
    statusBar()->showMessage(
        !m_audioOk                           ? tr("No audio device.")
        : !m_audio.deviceWarning().isEmpty() ? m_audio.deviceWarning()
        : m_audio.usingNullBackend()
            ? tr("No audio output: silent null device.")
            : tr("Audio ready (%1 Hz, %2). Open a decomp project to get started.")
                  .arg(int(m_audio.sampleRate()))
                  .arg(m_audio.backendName()));

    m_uiTimer = new QTimer(this);
    m_playheadTimer = new QTimer(this);

    m_uiTimer->setInterval(kIdleUiIntervalMs);
    connect(m_uiTimer, &QTimer::timeout, this, &MainWindow::uiTick);
    m_uiTimer->start();
    m_playheadTimer->setTimerType(Qt::PreciseTimer);
    // 60hz is 16.6 ms; Qt can tick faster than this, making the playhead move
    // faster than 60hz and wasting time.
    m_playheadTimer->setInterval(17);
    connect(m_playheadTimer, &QTimer::timeout, this, &MainWindow::synchronizePlayhead);
    updateTimeLabel();
    updatePolyStatus();

    updateTransportActions();
}

MainWindow::~MainWindow()
{
    // The profile job borrows a session's voicegroup: done before any goes.
    if (m_cpuProfiler)
        m_cpuProfiler->cancel();
    m_cpuProfileSession = nullptr;
    // The sessions delete their views below; the tab widget notices the
    // pages vanishing and would fire currentChanged into handlers that walk
    // the half-destroyed session list.
    if (m_tabs)
        disconnect(m_tabs, nullptr, this, nullptr);
    // Likewise a session's document and undo stack: a dirty stack emits
    // cleanChanged from its destructor, into a slot that walks the session
    // list mid-destruction.
    for (const auto &session : m_sessions) {
        disconnect(&session->doc, nullptr, this, nullptr);
        disconnect(session->doc.undoStack(), nullptr, this, nullptr);
    }
    if (m_uiTimer)
        m_uiTimer->stop();
    if (m_playheadTimer)
        m_playheadTimer->stop();
    // The Virtual Keyboard window first, while MidiInput (destroyed before
    // the Qt children) is still here: it releases what it holds and closes
    // its port (docs/virtual-keyboard/PLAN.md §4.1 hand-off i). Blocked, so
    // the port closing reaches no slot of this window on its way out.
    if (m_virtualKeyboard) {
        const QSignalBlocker blocker(m_midiInput.get());
        delete m_virtualKeyboard;
        m_virtualKeyboard = nullptr;
    }
    // No more MIDI input (quietly: no slot of a half-destroyed window may
    // run), then stop the audio thread before the sessions free the
    // timeline and voicegroup it borrows.
    m_midiInput->closeAll(/*quietly=*/true);
    m_audio.shutdown();
    voicegroup_free_samples(m_sampleSet);
}

void MainWindow::buildUi()
{
    // Every user-facing action registers with the keymap so its shortcut is
    // rebindable; the registry owns defaults and re-applies user changes.
    auto &keys = keymap::Registry::instance();

    // Menu
    QMenu *fileMenu = menuBar()->addMenu(tr("&File"));
    QAction *openAction =
        fileMenu->addAction(tr("&Open Project..."), this, &MainWindow::openProject);
    keys.attach(QStringLiteral("file.open_project"), openAction);
    QAction *openBundleAction =
        fileMenu->addAction(tr("Open Song B&undle..."), this, &MainWindow::openBundleDialog);
    keys.attach(QStringLiteral("file.open_bundle"), openBundleAction);
    m_newSongAction = fileMenu->addAction(tr("&New Song..."), this, &MainWindow::newSong);
    keys.attach(QStringLiteral("file.new_song"), m_newSongAction);
    m_newSongAction->setEnabled(false);
    m_importAction = fileMenu->addAction(tr("&Import MIDI..."), this, &MainWindow::importMidi);
    keys.attach(QStringLiteral("file.import_midi"), m_importAction);
    m_importAction->setEnabled(false);
    m_saveAction = fileMenu->addAction(tr("&Save Song"), this, &MainWindow::saveSong);
    keys.attach(QStringLiteral("file.save_song"), m_saveAction);
    m_saveAction->setEnabled(false);
    m_registerAction =
        fileMenu->addAction(tr("Re&gister Song"), this, &MainWindow::registerLoadedSong);
    keys.attach(QStringLiteral("file.register_song"), m_registerAction);
    m_registerAction->setEnabled(false);
    m_closeTabAction = fileMenu->addAction(tr("&Close Tab"), this, [this] {
        if (m_tabs->currentIndex() >= 0)
            closeTab(m_tabs->currentIndex());
    });
    keys.attach(QStringLiteral("file.close_tab"), m_closeTabAction);
    m_closeTabAction->setEnabled(false);
    fileMenu->addSeparator();
    m_exportWavAction = fileMenu->addAction(tr("Export &WAV..."), this, &MainWindow::exportWav);
    keys.attach(QStringLiteral("file.export_wav"), m_exportWavAction);
    m_exportWavAction->setEnabled(false);
    m_exportBundleAction =
        fileMenu->addAction(tr("Export Song &Bundle..."), this, &MainWindow::exportBundle);
    keys.attach(QStringLiteral("file.export_bundle"), m_exportBundleAction);
    m_exportBundleAction->setEnabled(false);
    fileMenu->addSeparator();
    QAction *quitAction = fileMenu->addAction(tr("&Quit"), this, &QWidget::close);
    keys.attach(QStringLiteral("file.quit"), quitAction);

    // Edit menu: undo/redo route to the active tab's stack.
    QMenu *editMenu = menuBar()->addMenu(tr("&Edit"));
    m_undoGroup = new QUndoGroup(this);
    QAction *undoAction = m_undoAction = m_undoGroup->createUndoAction(this, tr("&Undo"));
    keys.attach(QStringLiteral("edit.undo"), undoAction);
    editMenu->addAction(undoAction);
    QAction *redoAction = m_undoGroup->createRedoAction(this, tr("&Redo"));
    keys.attach(QStringLiteral("edit.redo"), redoAction);
    editMenu->addAction(redoAction);
    editMenu->addSeparator();
    m_settingsAction =
        editMenu->addAction(tr("Song Se&ttings..."), this, &MainWindow::openSongSettings);
    keys.attach(QStringLiteral("edit.song_settings"), m_settingsAction);
    m_settingsAction->setEnabled(false);
    // mid2agb refuses a note-on with no end; enabled while the active song
    // has one (syncNoteEndAction), next to the tab's warning banner.
    m_endNotesAction = editMenu->addAction(tr("End &Unterminated Notes"), this, [this] {
        if (m_active)
            endUnterminatedNotes(*m_active);
    });
    m_endNotesAction->setObjectName(QStringLiteral("editEndUnterminatedNotesAction"));
    keys.attach(QStringLiteral("edit.end_unterminated_notes"), m_endNotesAction);
    m_endNotesAction->setEnabled(false);
    editMenu->addSeparator();
    // App-wide preferences (output level, GBA engine, theme, font,
    // shortcuts) live in one window; not song-scoped, so always enabled.
    // PreferencesRole files it under the application menu on macOS.
    QAction *settingsAction =
        editMenu->addAction(tr("&Settings..."), this, &MainWindow::openSettings);
    settingsAction->setObjectName(QStringLiteral("editSettingsAction"));
    settingsAction->setMenuRole(QAction::PreferencesRole);
    keys.attach(QStringLiteral("edit.settings"), settingsAction);
    auto *viewMenu = menuBar()->addMenu(tr("&View"));
    // View menu: piano roll vs raw MIDI event list, per tab.
    m_eventListAction = viewMenu->addAction(tr("MIDI &Event List"));
    m_eventListAction->setCheckable(true);
    keys.attach(QStringLiteral("view.event_list"), m_eventListAction);
    m_eventListAction->setEnabled(false);
    connect(m_eventListAction, &QAction::toggled, this, [this](bool on) {
        if (m_active)
            m_active->view->setEventListVisible(on);
    });

    // Tools menu: project-level utilities that aren't song-scoped.
    QMenu *toolsMenu = menuBar()->addMenu(tr("&Tools"));
    m_importSampleAction =
        toolsMenu->addAction(tr("Import &Sample..."), this, &MainWindow::importSample);
    keys.attach(QStringLiteral("tools.import_sample"), m_importSampleAction);
    m_importSampleAction->setEnabled(false);
    toolsMenu->addSeparator();
    // Releases every note a MIDI keyboard holds (stuck after a cable pull,
    // a lost note-off).
    m_midiPanicAction = toolsMenu->addAction(tr("MIDI: All &Notes Off"), this, [this] {
        if (m_audioOk)
            m_audio.liveAllNotesOff();
    });
    keys.attach(QStringLiteral("midi.panic"), m_midiPanicAction);

#ifdef PORYDAW_SCRIPTING
    // Plugins menu: one submenu per plugin that asks for one
    // (porydaw.ui.menu); hidden while empty, like View → Plugin Panels.
    m_pluginsMenu = menuBar()->addMenu(tr("&Plugins"));
    m_pluginsMenu->setObjectName(QStringLiteral("pluginsMenu"));
    m_pluginsMenu->menuAction()->setVisible(false);
#endif

    QMenu *helpMenu = menuBar()->addMenu(tr("&Help"));
    QAction *aboutAction = helpMenu->addAction(tr("&About porydaw"), this, [this] {
        QMessageBox::about(this, tr("About porydaw"),
                           tr("<h3>porydaw %1</h3>"
                              "<p>A music editor for the Pokémon generation 3 "
                              "decompilation projects "
                              "(<a href=\"https://github.com/pret/pokeruby\">pokeruby</a>, "
                              "<a href=\"https://github.com/pret/pokeemerald\">pokeemerald</a>, "
                              "and <a href=\"https://github.com/pret/pokefirered\">"
                              "pokefirered</a>).</p>"
                              "<p>In Porydaw, load your decomp project directory to load "
                              "the music-related project data. Then, play, edit, and "
                              "create music. It sounds just like it does in-game. When "
                              "saving, Porydaw writes and creates the necessary files "
                              "directly into the decomp project. It also supports "
                              "importing MIDI files, making it easy to whip up songs and "
                              "voicegroups for brand new songs.</p>"
                              "<p>Porydaw is designed for both music beginners and power "
                              "users who are familiar with DAW programs. If you've used "
                              "Sappy or Anvil Studio for your musical needs in the past, "
                              "then Porydaw is for you! If you're a power user who loves "
                              "your existing DAW (FL Studio, Reaper, etc.), give Porydaw "
                              "a try&mdash;but if you can't be pulled away, the "
                              "<a href=\"https://github.com/huderlem/poryaaaa\">poryaaaa "
                              "CLAP plugin</a> helps serve that power-user workflow.</p>"
                              "<p>Running on Qt %2.</p>"
                              "<p><a href=\"https://github.com/huderlem/porydaw\">"
                              "github.com/huderlem/porydaw</a></p>")
                               .arg(QStringLiteral(PORYDAW_VERSION), QLatin1String(qVersion())));
    });
    // Qt recognizes the "About" text and relocates this into the application
    // menu on macOS.
    aboutAction->setMenuRole(QAction::AboutRole);
    keys.attach(QStringLiteral("help.about"), aboutAction);

    // Transport toolbar
    QToolBar *transport = m_transportToolbar = addToolBar(tr("Transport"));
    // saveState() persists dock/toolbar layout by objectName only.
    transport->setObjectName(QStringLiteral("transportToolbar"));
    transport->setMovable(false);
    transport->setToolButtonStyle(Qt::ToolButtonIconOnly);
    transport->setIconSize(transport->iconSize());

    m_goToStartAction = new QAction(tr("Go to Start"), this);
    keys.attach(QStringLiteral("transport.go_to_start"), m_goToStartAction);
    connect(m_goToStartAction, &QAction::triggered, this, [this] {
        if (m_active)
            m_active->view->goToStart();
    });
    transport->addAction(m_goToStartAction);

    m_playAction = new QAction(tr("Play"), this);
    keys.attach(QStringLiteral("transport.play"), m_playAction);
    connect(m_playAction, &QAction::triggered, this, [this] { startPlayback(); });
    transport->addAction(m_playAction);

    // Space toggles play/stop (Reaper-style); a window-level action so it
    // works wherever focus is, like the old Space=Play binding did. Starting
    // (or unpausing) with Space always restarts from the edit cursor, and
    // stopping returns the playhead there; the Pause/Play buttons are the
    // hold-position path. The keymap id keeps its historical name so saved
    // bindings survive.
    m_playPauseAction = new QAction(tr("Play/Stop"), this);
    keys.attach(QStringLiteral("transport.play_pause"), m_playPauseAction);
    connect(m_playPauseAction, &QAction::triggered, this, [this] {
        if (m_audio.transport() == Transport::Playing)
            stopPlayback();
        else
            startPlayback(/*fromEditCursor=*/true);
    });
    addAction(m_playPauseAction);

    m_pauseAction = new QAction(tr("Pause"), this);
    keys.attach(QStringLiteral("transport.pause"), m_pauseAction);
    connect(m_pauseAction, &QAction::triggered, this, [this] { pausePlayback(); });
    transport->addAction(m_pauseAction);

    m_stopAction = new QAction(tr("Stop"), this);
    keys.attach(QStringLiteral("transport.stop"), m_stopAction);
    connect(m_stopAction, &QAction::triggered, this, [this] { stopPlayback(); });
    transport->addAction(m_stopAction);

    // MIDI recording (docs/midi-input/PLAN.md D5). Checked while a take
    // records; triggered, not toggled, so syncing the check state from the
    // take never re-enters it.
    // Its key (transport.record) is a bare letter, dispatched from the roll
    // like M/S (SongView::recordRequested), so it carries no shortcut.
    m_recordAction = new QAction(tr("Record"), this);
    m_recordAction->setCheckable(true);
    connect(m_recordAction, &QAction::triggered, this, [this] { toggleRecord(); });
    transport->addAction(m_recordAction);

    // Punch recording (docs/punch/PLAN.md P1): Record then records into the
    // time selection's span and replaces the track's notes there. App-wide
    // and persisted like the metronome; a take already recording keeps the
    // mode it started in.
    m_punchAction = new QAction(tr("Punch"), this);
    keys.attach(QStringLiteral("transport.punch"), m_punchAction);
    m_punchAction->setCheckable(true);
    m_punchAction->setToolTip(
        tr("Punch recording: Record replaces the selected track's notes in the time selection"));
    m_punchAction->setChecked(QSettings().value(kPunchKey, false).toBool());
    connect(m_punchAction, &QAction::toggled, this, [this](bool on) {
        if (m_persistSession)
            QSettings().setValue(kPunchKey, on);
        for (int i = 0; i < m_tabs->count(); i++) {
            if (SongSession *s = sessionForWidget(m_tabs->widget(i)))
                s->view->setPunchMode(on);
        }
        syncRecordAction();
    });
    transport->addAction(m_punchAction);

    m_loopAction = new QAction(tr("Loop"), this);
    keys.attach(QStringLiteral("transport.loop"), m_loopAction);
    m_loopAction->setCheckable(true);
    m_loopAction->setChecked(true);
    connect(m_loopAction, &QAction::toggled, this, [this](bool on) { m_audio.setLoopEnabled(on); });
    transport->addAction(m_loopAction);

    // The metronome (docs/metronome/PLAN.md M4). Its key
    // (transport.metronome) is a bare letter, dispatched from the roll like
    // Record's (SongView::metronomeRequested), so it carries no shortcut.
    m_metronomeAction = new QAction(tr("Metronome"), this);
    m_metronomeAction->setCheckable(true);
    m_metronomeAction->setToolTip(tr("Click every beat during playback"));
    m_metronomeAction->setChecked(QSettings().value(kMetronomeKey, false).toBool());
    m_audio.setMetronomeEnabled(m_metronomeAction->isChecked());
    connect(m_metronomeAction, &QAction::toggled, this, [this](bool on) {
        m_audio.setMetronomeEnabled(on);
        if (m_persistSession)
            QSettings().setValue(kMetronomeKey, on);
    });
    transport->addAction(m_metronomeAction);

    // Whether playback drags the view along. Off, the playhead runs
    // offscreen and the camera stays where the user put it — zoomed in on a
    // phrase, playback must not yank the view away. App-wide and persisted;
    // the checked state restores before the connect so the toggle handler
    // (which walks m_tabs, not built yet) never runs during setup.
    m_followPlayheadAction = new QAction(tr("&Follow Playhead"), this);
    keys.attach(QStringLiteral("transport.follow_playhead"), m_followPlayheadAction);
    m_followPlayheadAction->setCheckable(true);
    // The toolbar glyph must not leak into the View menu: a checkable
    // action with a visible icon renders the icon INSTEAD of the check
    // indicator there, hiding the on/off state.
    m_followPlayheadAction->setIconVisibleInMenu(false);
    m_followPlayheadAction->setToolTip(
        tr("Scroll the view to keep the playhead visible during playback"));
    {
        QSettings settings;
        m_followPlayheadAction->setChecked(settings.value(kFollowPlayheadKey, true).toBool());
    }
    connect(m_followPlayheadAction, &QAction::toggled, this, [this](bool on) {
        QSettings settings;
        settings.setValue(kFollowPlayheadKey, on);
        for (int i = 0; i < m_tabs->count(); i++) {
            if (SongSession *s = sessionForWidget(m_tabs->widget(i)))
                s->view->setFollowPlayhead(on);
        }
    });
    transport->addAction(m_followPlayheadAction);
    refreshTransportIcons();

    // Record shows only while a keyboard is connected.
    connect(m_midiInput.get(), &MidiInput::portsChanged, this, &MainWindow::syncRecordAction);
    syncRecordAction();
    // So do the lane menus' Learn items.
    connect(m_midiInput.get(), &MidiInput::portsChanged, this, &MainWindow::syncMidiControls);
    connect(m_midiInput.get(), &MidiInput::settingsChanged, this, &MainWindow::syncMidiControls);
    connect(m_midiInput.get(), &MidiInput::learnStarted, this, &MainWindow::syncMidiControls);
    connect(m_midiInput.get(), &MidiInput::learnStarted, this, &MainWindow::syncLearnEscFilter);
    connect(m_midiInput.get(), &MidiInput::learnFinished, this,
            [this](int lane, int cc, int movedFrom) {
                syncMidiControls();
                syncLearnEscFilter();
                for (const auto &session : m_sessions)
                    session->view->showMidiLearned(lane, cc);
                if (!m_laneLearn)
                    return; // the Settings page's: it says so itself
                m_laneLearn = false;
                const QString name = MidiRoutes::laneName(lane);
                showLaneLearnResult(movedFrom == MidiRoutes::kNone
                                        ? tr("CC %1 now drives %2.").arg(cc).arg(name)
                                        : tr("CC %1 now drives %2 instead of %3.")
                                              .arg(cc)
                                              .arg(name, MidiRoutes::laneName(movedFrom)));
            });
    connect(m_midiInput.get(), &MidiInput::learnCancelled, this, [this](int, bool timedOut) {
        syncMidiControls();
        syncLearnEscFilter();
        if (!m_laneLearn)
            return;
        m_laneLearn = false;
        showLaneLearnResult(timedOut ? tr("Nothing was moved on the keyboard, so nothing changed.")
                                     : QString());
    });
    // The last keyboard gone (a control surface is never learned from, so
    // it doesn't count): nothing can answer a lane menu's learn, so
    // it stops now rather than at the timeout (the Settings page's keeps).
    connect(m_midiInput.get(), &MidiInput::portsChanged, this, [this] {
        if (m_laneLearn && m_midiInput->openKeyboardPorts().isEmpty())
            m_midiInput->cancelLearn();
    });
    // A port closing (unplugged, disabled, reopened) can never send the
    // note-offs, or the pedal-up, for what it held.
    connect(m_midiInput.get(), &MidiInput::portsClosed, this, [this] {
        if (m_audioOk)
            m_audio.liveAllNotesOff();
        // Nor the release that ends a Rewind/FF hold (a role change lands
        // here too). What it sent before closing is handled first, so a
        // press still queued can't start a hold after this ends it.
        drainSurface();
        stopSurfaceRepeat();
        // Nor Punch's releases: a press after a reconnect toggles again.
        m_surfacePunchHeld = 0;
    });
    // A control surface's MCU transport buttons (docs/control-surface/
    // PLAN.md §3.3), and Rewind/FF's hold-to-repeat.
    m_surfaceRepeat = new QTimer(this);
    connect(m_surfaceRepeat, &QTimer::timeout, this, &MainWindow::surfaceRepeatTick);
    connect(m_midiInput.get(), &MidiInput::surfaceReady, this, &MainWindow::drainSurface);
    // Live keys light the roll's keyboard: polled while input is arriving
    // and until the held set has stayed empty for a moment.
    m_liveKeysTimer = new QTimer(this);
    m_liveKeysTimer->setInterval(17);
    connect(m_liveKeysTimer, &QTimer::timeout, this, &MainWindow::pollLiveKeys);
    connect(m_midiInput.get(), &MidiInput::activity, this, [this] {
        m_liveKeysIdleTicks = 0;
        if (!m_liveKeysTimer->isActive())
            m_liveKeysTimer->start();
    });

    m_timeLabel = new QLabel(QStringLiteral("--:--.- / --:--.-"), this);
    m_timeLabel->setContentsMargins(::layout::space(::layout::Space::Three), 0,
                                    ::layout::space(::layout::Space::Three), 0);
    transport->addWidget(m_timeLabel);
    m_songLabel = new QLabel(this);
    transport->addWidget(m_songLabel);

    // The song's master volume (mid2agb -V), also in Song Settings — close
    // at hand because it's the knob reached for while auditioning. The
    // spinbox drives the same undoable cfg edit as the dialog, so it marks
    // the song dirty, applies to playback live, and follows undo/redo.
    transport->addSeparator();
    const QString volTip = tr("Master volume (mid2agb -V): scales every track "
                              "volume (VOL × master ÷ 127). Saved with the "
                              "song's settings, and part of what the velocity "
                              "lane's PSG detents are computed from.");
    m_masterVolCaption = new QLabel(tr("Volume"), this);
    m_masterVolCaption->setContentsMargins(::layout::space(::layout::Space::Two), 0,
                                           ::layout::space(::layout::Space::One), 0);
    m_masterVolCaption->setToolTip(volTip);
    m_masterVolCaption->setEnabled(false);
    transport->addWidget(m_masterVolCaption);
    m_masterVolSpin = new QSpinBox(this);
    m_masterVolSpin->setObjectName(QStringLiteral("transportMasterVolume"));
    m_masterVolSpin->setRange(0, 127);
    m_masterVolSpin->setValue(SongCfg().masterVolume);
    m_masterVolSpin->setToolTip(volTip);
    m_masterVolSpin->setEnabled(false);
    // Typed values land once on commit (Enter/focus-out), not per keystroke,
    // so a typed "100" is one undo entry — arrow steps are one each.
    m_masterVolSpin->setKeyboardTracking(false);
    // Focused, the spinbox's line edit claims every typable key's
    // ShortcutOverride — including Space, which is transport play/pause.
    // A space can never be part of a number, so refuse it (eventFilter)
    // and the window shortcut keeps working mid-tweak. The line edit is
    // the focus proxy that actually sees the key events.
    m_masterVolSpin->installEventFilter(this);
    if (auto *volEdit = m_masterVolSpin->findChild<QLineEdit *>())
        volEdit->installEventFilter(this);
    connect(m_masterVolSpin, &QSpinBox::valueChanged, this, [this](int value) {
        if (!m_active || m_active->doc.cfg().masterVolume == value)
            return;
        SongCfg cfg = m_active->doc.cfg();
        cfg.masterVolume = value;
        m_active->doc.setCfg(cfg);
    });
    transport->addWidget(m_masterVolSpin);

    // The song's starting tempo. A song's tempo is usually one number, so
    // it lives up here beside Volume and the Tempo automation lane stays
    // hidden by default; the spinbox edits the tick-0 tempo meta through
    // the same undoable document path as the lane (dirties the song,
    // applies to playback live, follows undo/redo). When the song changes
    // tempo later on, a warning appears beside the spinbox — the number is
    // only where the song starts — and clicking it shows the Tempo lane.
    transport->addSeparator();
    const QString tempoTip = tr("Tempo at the start of the song (BPM). Tempo changes "
                                "later in the song are edited in the Tempo automation "
                                "lane.");
    m_tempoCaption = new QLabel(tr("Tempo"), this);
    m_tempoCaption->setContentsMargins(::layout::space(::layout::Space::Two), 0,
                                       ::layout::space(::layout::Space::One), 0);
    m_tempoCaption->setToolTip(tempoTip);
    m_tempoCaption->setEnabled(false);
    transport->addWidget(m_tempoCaption);
    m_tempoSpin = new QSpinBox(this);
    m_tempoSpin->setObjectName(QStringLiteral("transportTempo"));
    m_tempoSpin->setRange(SongDocument::kTempoMin, SongDocument::kTempoMax);
    m_tempoSpin->setSuffix(tr(" BPM"));
    m_tempoSpin->setValue(SongDocument::kTempoDefault);
    m_tempoSpin->setToolTip(tempoTip);
    m_tempoSpin->setEnabled(false);
    m_tempoSpin->setKeyboardTracking(false); // one undo entry per typed value
    m_tempoSpin->installEventFilter(this);   // Space stays play/pause (eventFilter)
    if (auto *tempoEdit = m_tempoSpin->findChild<QLineEdit *>())
        tempoEdit->installEventFilter(this);
    connect(m_tempoSpin, &QSpinBox::valueChanged, this, [this](int value) {
        // setStartTempo owns the no-op rule: it clamps and pushes nothing
        // when the song already starts at the value.
        if (m_active)
            m_active->doc.setStartTempo(value);
    });
    transport->addWidget(m_tempoSpin);
    m_tempoWarning = new QToolButton(this);
    m_tempoWarning->setObjectName(QStringLiteral("transportTempoWarning"));
    m_tempoWarning->setAutoRaise(true);
    // The style's own warning glyph, untinted: unlike the transport
    // controls this one is meant to stand out from the toolbar.
    m_tempoWarning->setIcon(style()->standardIcon(QStyle::SP_MessageBoxWarning));
    m_tempoWarning->setIconSize(transport->iconSize());
    m_tempoWarning->setFocusPolicy(Qt::TabFocus);
    m_tempoWarning->setAccessibleName(tr("Tempo changes after the start"));
    connect(m_tempoWarning, &QToolButton::clicked, this, [this] {
        if (m_active)
            m_active->view->setTempoLaneVisible(true);
    });
    // Shown and hidden through the wrapper action, never the button: a
    // widget hidden before addWidget makes its QWidgetAction invisible
    // (and the toolbar disables it), and the toolbar re-syncs the widget
    // from the action on every relayout anyway.
    m_tempoWarningAction = transport->addWidget(m_tempoWarning);
    m_tempoWarningAction->setObjectName(QStringLiteral("transportTempoWarningAction"));
    m_tempoWarningAction->setVisible(false);

    // The beat companion: a little dancing logo floating over the window, sized
    // like a toolbar button. It starts at the top-right (the transport bar's
    // free end) and can be dragged anywhere; the spot persists as a fraction
    // of the window so a resize keeps it on screen. Parented to the window
    // itself (not a layout), and re-raised whenever a child is added so
    // docks and the central widget never cover it.
    {
        const int cell =
            transport->iconSize().height() + 2 * ::layout::space(::layout::Space::Half) + 2;
        m_companion = new CompanionWidget(cell, this);
        m_companion->setObjectName(QStringLiteral("beatCompanion"));
        m_companion->setToolTip(tr("Your beat companion — drag to move, right-click to resize"));
        QSettings settings;
        m_companion->setScale(settings.value(kCompanionScaleKey, 100).toInt());
        m_companion->setPlacement(settings.value(kCompanionPlaceKey, QPointF(1.0, 0.0)).toPointF());
        connect(m_companion, &CompanionWidget::placementChanged, this, [](QPointF fraction) {
            QSettings settings;
            settings.setValue(kCompanionPlaceKey, fraction);
        });
        connect(m_companion, &CompanionWidget::scaleChanged, this, [](int percent) {
            QSettings settings;
            settings.setValue(kCompanionScaleKey, percent);
        });
        // A saved image that no longer loads is dropped quietly; the
        // built-in sprite stands in.
        const QString savedImage = settings.value(kCompanionImageKey).toString();
        if (!savedImage.isEmpty() && !m_companion->setCustomImage(savedImage))
            settings.remove(kCompanionImageKey);
        connect(m_companion, &CompanionWidget::chooseImageRequested, this,
                &MainWindow::chooseCompanionImage);
        connect(m_companion, &CompanionWidget::defaultImageRequested, this, [this] {
            m_companion->setCustomImage(QString());
            QSettings settings;
            settings.remove(kCompanionImageKey);
        });
    }

    // Dock titles and the tab strip share this metric-derived outer height so
    // neither clips when the platform font or small-icon metric changes.
    const auto chromeHeight =
        layout::chromeRowHeight(font(), style()->pixelMetric(QStyle::PM_SmallIconSize));
    const auto installDockTitle = [chromeHeight](QDockWidget *target) {
        auto *title = new QLabel(target->windowTitle(), target);
        title->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        title->setContentsMargins(::layout::space(::layout::Space::Two), 0,
                                  ::layout::space(::layout::Space::Two), 0);
        title->setFixedHeight(chromeHeight);
        title->setAttribute(Qt::WA_TransparentForMouseEvents);
        QObject::connect(target, &QDockWidget::windowTitleChanged, title, &QLabel::setText);
        target->setTitleBarWidget(title);
    };

    // Song browser dock
    auto *dock = new QDockWidget(tr("Songs"), this);
    dock->setObjectName(QStringLiteral("songsDock"));
    dock->setFeatures(QDockWidget::DockWidgetMovable);
    installDockTitle(dock);
    m_songList = new SongListPanel(dock);
    connect(m_songList, &SongListPanel::songActivated, this, &MainWindow::songActivated);
    connect(m_songList, &SongListPanel::songOpenInNewTabRequested, this,
            &MainWindow::songOpenInNewTab);
    connect(m_songList, &SongListPanel::songRegisterRequested, this, &MainWindow::registerSongById);
    connect(m_songList, &SongListPanel::songDeleteRequested, this, &MainWindow::deleteSongById);
    dock->setWidget(m_songList);
    addDockWidget(Qt::LeftDockWidgetArea, dock);

    auto *findAction = new QAction(tr("Find Song"), this);
    keys.attach(QStringLiteral("songs.find"), findAction);
    connect(findAction, &QAction::triggered, this, [this] { m_songList->focusSearch(); });
    addAction(findAction);

    // Voicegroup browser dock (SPEC §6.1): the active tab's instruments,
    // click-and-hold to audition through the preview engine instance, with
    // an editor panel for the selected voice.
    m_vgDock = new QDockWidget(tr("Voicegroup"), this);
    m_vgDock->setObjectName(QStringLiteral("voicegroupDock"));
    m_vgDock->setFeatures(QDockWidget::DockWidgetMovable);
    installDockTitle(m_vgDock);
    m_vgBrowser = new VoicegroupBrowser(m_vgDock);
    connect(m_vgBrowser, &VoicegroupBrowser::auditionVoice, this,
            [this](int voice, int key, int velocity) {
                if (m_audioOk)
                    m_audio.previewVoice(uint8_t(voice), uint8_t(key), uint8_t(velocity));
            });
    connect(m_vgBrowser, &VoicegroupBrowser::voiceEditRequested, this,
            &MainWindow::onVoiceEditRequested);
    connect(m_vgBrowser, &VoicegroupBrowser::statusMessage, this,
            [this](const QString &text) { statusBar()->showMessage(text, 6000); });
    connect(m_vgBrowser, &VoicegroupBrowser::newVoicegroupRequested, this,
            &MainWindow::newVoicegroup);
    connect(m_vgBrowser, &VoicegroupBrowser::newSampleRequested, this,
            &MainWindow::importSampleForSlot);
    connect(m_vgBrowser, &VoicegroupBrowser::editSampleRequested, this,
            &MainWindow::editSampleForSlot);
    // The sample picker: loop badges and browse audition both read the
    // committed sample data the engine would play, loaded lazily in one
    // batch per catalog generation.
    m_vgBrowser->setSampleInfoProvider([this](const QString &symbol) {
        SamplePickInfo info;
        const WaveData *wd = sampleWaveFor(symbol);
        if (!wd || !wd->data || wd->size == 0)
            return info;
        info.known = true;
        info.looped = (wd->status & 0x4000) != 0;
        info.rateHz = int(wd->freq / 1024);
        info.seconds = info.rateHz > 0 ? double(wd->size) / info.rateHz : 0.0;
        return info;
    });
    connect(
        m_vgBrowser, &VoicegroupBrowser::sampleAuditionRequested, this,
        [this](const QString &symbol, VgAuditionKind kind, const AuditionSlots::Adsr &adsr) {
            if (!m_audioOk)
                return;
            if (kind == VgAuditionKind::Keysplit) {
                auditionKeysplit(symbol);
                return;
            }
            if (kind == VgAuditionKind::Wave) {
                ensureSampleSet(activeRoot());
                const uint32_t *pw = m_progWaves.value(symbol, nullptr);
                if (pw)
                    m_audio.auditionWave(
                        QByteArray::fromRawData(reinterpret_cast<const char *>(pw), 16), 60, adsr);
                return;
            }
            const WaveData *wd = sampleWaveFor(symbol);
            // type != 0 is DPCM data: size counts samples, not bytes.
            if (!wd || !wd->data || wd->size == 0 || wd->type != 0)
                return;
            m_audio.auditionSample(
                QByteArray::fromRawData(reinterpret_cast<const char *>(wd->data), int(wd->size)),
                wd->freq, wd->loopStart, (wd->status & 0x4000) != 0, 60, adsr);
        });
    connect(m_vgBrowser, &VoicegroupBrowser::sampleAuditionStopRequested, this, [this] {
        if (m_audioOk)
            m_audio.auditionSampleOff();
    });
    // The dock's voicegroup selector: same undoable cfg edit as Song
    // Settings; onDocumentChanged does the actual swap (and, on a
    // not-found arg, keeps the old voicegroup with a status message).
    connect(m_vgBrowser, &VoicegroupBrowser::voicegroupChangeRequested, this,
            [this](const QString &arg) {
                if (!m_active)
                    return;
                SongCfg cfg = m_active->doc.cfg();
                // "_dummy" IS the empty arg's meaning; don't write it out.
                if (arg == cfg.voicegroupArg ||
                    (cfg.voicegroupArg.isEmpty() && arg == QLatin1String("_dummy")))
                    return;
                cfg.voicegroupArg = arg;
                m_active->doc.setCfg(cfg);
            });
    m_vgDock->setWidget(m_vgBrowser);
    addDockWidget(Qt::LeftDockWidgetArea, m_vgDock);

    // Polyphony overflow debugger dock (SPEC §6.1): hidden by default (it's
    // a diagnostic tool); closable, with a View-menu toggle. The saved
    // window state restores visibility/placement on later runs.
    m_polyDock = new QDockWidget(tr("Polyphony"), this);
    m_polyDock->setObjectName(QStringLiteral("polyphonyDock"));
    m_polyDock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetClosable);
    m_polyPanel = new PolyphonyPanel(m_polyDock);
    // Solo-overflow only inverts the audio while the dock is on screen: with
    // the checkbox out of sight there is nothing to explain the weird
    // playback, so hiding the dock suspends the mode and re-showing it
    // (checkbox still checked) resumes it.
    const auto applyPolyInvert = [this] {
        if (m_audioOk)
            m_audio.setPolyDebugInvert(m_polyPanel->invertChecked() && m_polyDock->isVisible());
    };
    connect(m_polyPanel, &PolyphonyPanel::invertToggled, this, applyPolyInvert);
    connect(m_polyDock, &QDockWidget::visibilityChanged, this, applyPolyInvert);
    connect(m_polyPanel, &PolyphonyPanel::resetRequested, this, [this] {
        if (m_audioOk)
            m_audio.resetPolyStats();
    });
    connect(m_polyPanel, &PolyphonyPanel::jumpToEvent, this,
            [this](uint64_t tick, int track, int midiKey) {
                // commitEditCursor's editCursorMoved connect already seeks
                // the engine while playing/paused; when stopped, playback
                // starts from the edit cursor. revealNote selects the losing
                // track and the lost note itself.
                if (!m_active)
                    return;
                m_active->view->revealNote(track, uint8_t(midiKey), tick);
                m_active->view->commitEditCursor(tick);
                m_active->view->ensureTickVisible(tick);
            });
    m_polyDock->setWidget(m_polyPanel);
    addDockWidget(Qt::RightDockWidgetArea, m_polyDock);
    m_polyDock->hide();
    QAction *polyDockAction = m_polyDock->toggleViewAction();
    polyDockAction->setText(tr("&Polyphony Debugger"));
    polyDockAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+P")));
    viewMenu->addAction(polyDockAction);

    // The CPU dock (docs/cpu-meter/PLAN.md D2), the Polyphony dock's
    // sibling: hidden by default, closable, a View-menu toggle, placement
    // and visibility restored with the saved window state. uiTick feeds it
    // the status bar's reading while it is shown.
    m_cpuDock = new QDockWidget(tr("CPU"), this);
    m_cpuDock->setObjectName(QStringLiteral("cpuDock"));
    m_cpuDock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetClosable);
    m_cpuPanel = new CpuPanel(m_cpuDock);
    connect(m_cpuPanel, &CpuPanel::resetRequested, this, [this] {
        if (!m_audioOk)
            return;
        m_audio.resetCpuPeak();
        // Not playing, the engine's next peak would be an idle frame's: show
        // none until the song plays again (D8).
        disarmCpuPeak();
        updatePolyStatus();
        updateCpuPanel();
    });
    connect(m_cpuDock, &QDockWidget::visibilityChanged, this, [this](bool visible) {
        if (visible)
            updateCpuPanel();
    });
    m_cpuDock->setWidget(m_cpuPanel);
    addDockWidget(Qt::RightDockWidgetArea, m_cpuDock);
    m_cpuDock->hide();
    QAction *cpuDockAction = m_cpuDock->toggleViewAction();
    cpuDockAction->setText(tr("CP&U"));
    cpuDockAction->setObjectName(QStringLiteral("viewCpuDockAction"));
    viewMenu->addAction(cpuDockAction);

#ifdef PORYDAW_SCRIPTING
    // Script Console dock (SPEC §6.1): plugin log/errors + a REPL. Hidden
    // by default like the Polyphony dock; saved window state restores it.
    m_consoleDock = new QDockWidget(tr("Script Console"), this);
    m_consoleDock->setObjectName(QStringLiteral("scriptConsoleDock"));
    m_consoleDock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetClosable);
    auto *console = new scripting::ScriptConsole(*m_scriptHost, m_consoleDock);
    installDockTitle(m_consoleDock);
    m_consoleDock->setWidget(console);
    addDockWidget(Qt::BottomDockWidgetArea, m_consoleDock);
    m_consoleDock->hide();
    QAction *consoleDockAction = m_consoleDock->toggleViewAction();
    consoleDockAction->setText(tr("Script &Console"));
    keys.attach(QStringLiteral("view.script_console"), consoleDockAction);
    viewMenu->addAction(consoleDockAction);
    m_pluginPanelsMenu = viewMenu->addMenu(tr("Plugin &Panels"));
    m_pluginPanelsMenu->setObjectName(QStringLiteral("viewPluginPanelsMenu"));
    m_pluginPanelsMenu->menuAction()->setVisible(false);
#endif

    // The Virtual MIDI Keyboard (docs/virtual-keyboard/PLAN.md D1): a tool
    // window over this one. Shown, its port is open, so Record and lane
    // Learn appear with no MIDI device. Visibility persists here; startup
    // restores it after this window shows (restoreVirtualKeyboard).
    m_virtualKeyboard = new VirtualKeyboardWindow(m_midiInput.get(), this);
    m_virtualKeyboardAction = viewMenu->addAction(tr("Virtual MIDI &Keyboard"));
    m_virtualKeyboardAction->setObjectName(QStringLiteral("viewVirtualKeyboardAction"));
    m_virtualKeyboardAction->setCheckable(true);
    keys.attach(QStringLiteral("view.virtual_keyboard"), m_virtualKeyboardAction);
    connect(m_virtualKeyboardAction, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue(kVirtualKeyboardVisibleKey, on);
        if (on) {
            updateVirtualKeyboardTarget();
            // The user's toggle hands it the keys (for typing); the
            // startup restore leaves them with this window.
            const bool activate = !m_restoringVirtualKeyboard;
            m_virtualKeyboard->setAttribute(Qt::WA_ShowWithoutActivating, !activate);
            m_virtualKeyboard->show();
            m_virtualKeyboard->raise();
            if (activate) {
                m_virtualKeyboard->activateWindow();
                m_virtualKeyboardActivations++;
            }
        } else {
            m_virtualKeyboard->hide();
        }
    });
    connect(m_virtualKeyboard, &VirtualKeyboardWindow::closeRequested, m_virtualKeyboardAction,
            [this] { m_virtualKeyboardAction->setChecked(false); });

    // App-wide view preferences, set off by a separator from the per-song
    // view state above: these persist in QSettings and apply to every open
    // tab at once. (The theme and typeface live in Edit → Settings.)
    viewMenu->addSeparator();
    m_velocityColorsAction = viewMenu->addAction(tr("Color Notes by &Velocity"));
    m_velocityColorsAction->setCheckable(true);
    keys.attach(QStringLiteral("view.velocity_colors"), m_velocityColorsAction);
    {
        QSettings settings;
        m_velocityColorsAction->setChecked(settings.value(kVelocityColorsKey, false).toBool());
    }
    connect(m_velocityColorsAction, &QAction::toggled, this, [this](bool on) {
        QSettings settings;
        settings.setValue(kVelocityColorsKey, on);
        for (int i = 0; i < m_tabs->count(); i++) {
            if (SongSession *s = sessionForWidget(m_tabs->widget(i)))
                s->view->setVelocityColorMode(on);
        }
    });

    m_noteNamesAction = viewMenu->addAction(tr("Show Note &Names"));
    m_noteNamesAction->setCheckable(true);
    keys.attach(QStringLiteral("view.note_names"), m_noteNamesAction);
    {
        QSettings settings;
        m_noteNamesAction->setChecked(settings.value(kNoteNamesKey, false).toBool());
    }
    connect(m_noteNamesAction, &QAction::toggled, this, [this](bool on) {
        QSettings settings;
        settings.setValue(kNoteNamesKey, on);
        for (int i = 0; i < m_tabs->count(); i++) {
            if (SongSession *s = sessionForWidget(m_tabs->widget(i)))
                s->view->setNoteNameMode(on);
        }
    });

    // The velocity lane's pane. The V shortcut lives in the keymap registry
    // and is dispatched from the focused roll/lanes surface (a bare letter
    // must not become a window shortcut), so this action carries no key of
    // its own; toggling either way mirrors into the other.
    m_velocityLaneAction = viewMenu->addAction(tr("&Velocity Lane"));
    m_velocityLaneAction->setCheckable(true);
    m_velocityLaneAction->setObjectName(QStringLiteral("viewVelocityLaneAction"));
    {
        QSettings settings;
        m_velocityLaneAction->setChecked(settings.value(kVelocityLaneKey, false).toBool());
    }
    connect(m_velocityLaneAction, &QAction::toggled, this, [this](bool on) {
        QSettings settings;
        settings.setValue(kVelocityLaneKey, on);
        for (int i = 0; i < m_tabs->count(); i++) {
            if (SongSession *s = sessionForWidget(m_tabs->widget(i)))
                s->view->setVelocityLaneVisible(on);
        }
    });

    // The automation lanes' pane, V's sibling on A. Same arrangement: the
    // key lives in the keymap registry and dispatches from the focused
    // surface, so this action carries no shortcut of its own. Shown by
    // default — the lanes predate the toggle.
    m_automationLanesAction = viewMenu->addAction(tr("&Automation Lanes"));
    m_automationLanesAction->setCheckable(true);
    m_automationLanesAction->setObjectName(QStringLiteral("viewAutomationLanesAction"));
    {
        QSettings settings;
        m_automationLanesAction->setChecked(settings.value(kAutomationLanesKey, true).toBool());
    }
    connect(m_automationLanesAction, &QAction::toggled, this, [this](bool on) {
        QSettings settings;
        settings.setValue(kAutomationLanesKey, on);
        for (int i = 0; i < m_tabs->count(); i++) {
            if (SongSession *s = sessionForWidget(m_tabs->widget(i)))
                s->view->setAutomationLanesVisible(on);
        }
    });

    // The marker strip under the ruler (docs/markers/PLAN.md M4): app-wide,
    // persisted, hidden by default.
    m_markersAction = viewMenu->addAction(tr("&Markers"));
    m_markersAction->setCheckable(true);
    m_markersAction->setObjectName(QStringLiteral("viewMarkersAction"));
    m_markersAction->setChecked(QSettings().value(kMarkersKey, false).toBool());
    connect(m_markersAction, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue(kMarkersKey, on);
        for (const auto &session : m_sessions)
            session->view->setMarkersVisible(on);
    });

    // The keyboard column's chord and scale guide (docs/markers/PLAN.md
    // M12, M19): app-wide, persisted, on by default. It follows the
    // markers, so hiding the strip leaves it alone.
    m_chordGuideAction = viewMenu->addAction(tr("C&hord Guide"));
    m_chordGuideAction->setCheckable(true);
    m_chordGuideAction->setObjectName(QStringLiteral("viewChordGuideAction"));
    keys.attach(QStringLiteral("view.chord_guide"), m_chordGuideAction);
    m_chordGuideAction->setChecked(QSettings().value(kChordGuideKey, true).toBool());
    connect(m_chordGuideAction, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue(kChordGuideKey, on);
        for (const auto &session : m_sessions)
            session->view->setChordGuideEnabled(on);
    });

    // The CPU profile strip under the ruler (docs/cpu-meter/PLAN.md D3):
    // app-wide, persisted, hidden by default. Hidden, no profile is made.
    m_cpuProfiler = new CpuProfiler(this);
    m_cpuProfileTimer = new QTimer(this);
    m_cpuProfileTimer->setSingleShot(true);
    connect(m_cpuProfileTimer, &QTimer::timeout, this, &MainWindow::startCpuProfile);
    connect(m_cpuProfiler, &CpuProfiler::finished, this,
            [this](std::shared_ptr<const CpuProfile> profile, uint64_t generation) {
                if (generation != m_cpuProfileGeneration || !m_cpuProfileSession)
                    return;
                SongSession &session = *m_cpuProfileSession;
                m_cpuProfileSession = nullptr;
                session.cpuProfile = std::move(profile);
                session.cpuProfileStale = false;
                showCpuProfile(session);
            });
    m_cpuProfileAction = viewMenu->addAction(tr("CPU &Profile"));
    m_cpuProfileAction->setCheckable(true);
    m_cpuProfileAction->setObjectName(QStringLiteral("viewCpuProfileAction"));
    m_cpuProfileAction->setChecked(QSettings().value(kCpuProfileKey, false).toBool());
    connect(m_cpuProfileAction, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue(kCpuProfileKey, on);
        if (!on) {
            m_cpuProfileTimer->stop();
            if (m_cpuProfileSession)
                releaseCpuProfileJob(*m_cpuProfileSession);
        }
        for (const auto &session : m_sessions) {
            session->view->setCpuProfileVisible(on);
            showCpuProfile(*session);
        }
        if (on && m_active && (m_active->cpuProfileStale || !m_active->cpuProfile))
            scheduleCpuProfile(0);
    });

    // The transport bar's follow toggle, findable here too: an app-wide
    // persisted preference like the rest of this group.
    viewMenu->addAction(m_followPlayheadAction);

    // The floating beat companion, set apart at the end: it's a toy, not a
    // view setting. App-wide and persisted; hiding it also stops its frame
    // timer.
    viewMenu->addSeparator();
    m_companionAction = viewMenu->addAction(tr("Show Beat &Companion"));
    m_companionAction->setCheckable(true);
    keys.attach(QStringLiteral("view.companion"), m_companionAction);
    {
        QSettings settings;
        m_companionAction->setChecked(settings.value(kCompanionKey, true).toBool());
    }
    m_companion->setVisible(m_companionAction->isChecked());
    connect(m_companion, &CompanionWidget::hideRequested, m_companionAction,
            [this] { m_companionAction->setChecked(false); });
    connect(m_companionAction, &QAction::toggled, this, [this](bool on) {
        QSettings settings;
        settings.setValue(kCompanionKey, on);
        m_companion->setVisible(on);
    });

    // Song tabs: each open song lives in its own tab with its own view,
    // document, and undo stack.
    m_tabs = new QTabWidget(this);
    m_tabs->setTabsClosable(true);
    m_tabs->setMovable(true);
    m_tabs->setDocumentMode(true);
    m_tabs->tabBar()->setFixedHeight(chromeHeight);
    connect(m_tabs, &QTabWidget::currentChanged, this, &MainWindow::tabChanged);
    connect(m_tabs, &QTabWidget::tabCloseRequested, this, &MainWindow::closeTab);
    connect(m_tabs->tabBar(), &QTabBar::tabMoved, this, [this](int, int) { persistOpenTabs(); });
    setCentralWidget(m_tabs);

    // Status bar: polyphony meter
    m_polyMeter = new QWidget(this);
    auto *polyLayout = new QHBoxLayout(m_polyMeter);
    polyLayout->setContentsMargins(0, 0, 0, 0);
    polyLayout->setSpacing(::layout::space(::layout::Space::Half));
    const auto fieldInset = ::layout::space(::layout::Space::Half);
    auto *pcmCaption = new QLabel(tr("PCM"), m_polyMeter);
    m_pcmValueLabel = new QLabel(m_polyMeter);
    m_pcmValueLabel->setObjectName(QStringLiteral("polyphonyPcmValue"));
    m_pcmValueLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_pcmValueLabel->setAttribute(Qt::WA_StyledBackground);
    m_pcmValueLabel->setContentsMargins(fieldInset, 0, fieldInset, 0);
    auto *separator = new QLabel(QStringLiteral("·"), m_polyMeter);
    auto *cgbCaption = new QLabel(tr("CGB"), m_polyMeter);
    m_cgbValueLabel = new QLabel(m_polyMeter);
    m_cgbValueLabel->setObjectName(QStringLiteral("polyphonyCgbValue"));
    m_cgbValueLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_cgbValueLabel->setAttribute(Qt::WA_StyledBackground);
    m_cgbValueLabel->setContentsMargins(fieldInset, 0, fieldInset, 0);
    m_polyLostSeparator = new QLabel(QStringLiteral("·"), m_polyMeter);
    m_polyLostLabel = new QLabel(m_polyMeter);
    m_polyLostLabel->setObjectName(QStringLiteral("polyphonyLostValue"));
    m_polyLostLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_polyLostLabel->setAttribute(Qt::WA_StyledBackground);
    m_polyLostLabel->setContentsMargins(fieldInset, 0, fieldInset, 0);
    m_polyLostCaption = new QLabel(tr("notes lost"), m_polyMeter);
    m_polyLostCaption->setObjectName(QStringLiteral("polyphonyLostCaption"));
    auto *cpuSeparator = new QLabel(QStringLiteral("·"), m_polyMeter);
    m_cpuCaption = new QLabel(tr("CPU"), m_polyMeter);
    m_cpuCaption->setObjectName(QStringLiteral("polyphonyCpuCaption"));
    m_cpuValueLabel = new QLabel(m_polyMeter);
    m_cpuValueLabel->setObjectName(QStringLiteral("polyphonyCpuValue"));
    m_cpuValueLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_cpuValueLabel->setAttribute(Qt::WA_StyledBackground);
    m_cpuValueLabel->setContentsMargins(fieldInset, 0, fieldInset, 0);
    m_polyLostSeparator->hide();
    m_polyLostLabel->hide();
    m_polyLostCaption->hide();
    polyLayout->addWidget(pcmCaption);
    polyLayout->addWidget(m_pcmValueLabel);
    polyLayout->addWidget(separator);
    polyLayout->addWidget(cgbCaption);
    polyLayout->addWidget(m_cgbValueLabel);
    polyLayout->addWidget(cpuSeparator);
    polyLayout->addWidget(m_cpuCaption);
    polyLayout->addWidget(m_cpuValueLabel);
    polyLayout->addWidget(m_polyLostSeparator);
    polyLayout->addWidget(m_polyLostLabel);
    polyLayout->addWidget(m_polyLostCaption);
    statusBar()->addPermanentWidget(m_polyMeter);
    m_polyMeter->hide();
    refreshDerivedFonts();

    // Initial focus goes to the song list (via the panel's focus proxy), not
    // its filter box — first in tab order, which otherwise wins on show and
    // swallowed the first keystrokes into the search field.
    m_songList->setFocus();
}

// Fonts derived from typography at build time (not inherited from the
// application font) need explicit re-derivation when the typeface preference
// changes; the value labels also size themselves from the derived metrics.
void MainWindow::refreshDerivedFonts()
{
    const auto fieldInset = ::layout::space(::layout::Space::Half);
    const auto valueFont = typography::bodyMono(font());
    m_timeLabel->setFont(valueFont);
    m_pcmValueLabel->setFont(valueFont);
    m_pcmValueLabel->setFixedWidth(
        QFontMetrics(valueFont).horizontalAdvance(QStringLiteral("15/15")) + 2 * fieldInset);
    m_cgbValueLabel->setFont(valueFont);
    m_cgbValueLabel->setFixedWidth(
        QFontMetrics(valueFont).horizontalAdvance(QStringLiteral("4/4")) + 2 * fieldInset);
    m_polyLostLabel->setFont(valueFont);
    m_cpuValueLabel->setFont(valueFont);
    m_cpuValueLabel->setFixedWidth(
        QFontMetrics(valueFont).horizontalAdvance(QStringLiteral("999%")) + 2 * fieldInset);
    updateDockTabFonts();
}

void MainWindow::refreshTransportIcons()
{
    const auto size = m_transportToolbar->iconSize();
    m_goToStartAction->setIcon(tintedStandardIcon(*this, QStyle::SP_MediaSkipBackward, size));
    m_playAction->setIcon(tintedStandardIcon(*this, QStyle::SP_MediaPlay, size));
    m_pauseAction->setIcon(tintedStandardIcon(*this, QStyle::SP_MediaPause, size));
    m_stopAction->setIcon(tintedStandardIcon(*this, QStyle::SP_MediaStop, size));
    m_recordAction->setIcon(recordIcon(*this, size));
    m_punchAction->setIcon(punchIcon(*this, size));
    m_loopAction->setIcon(tintedStandardIcon(*this, QStyle::SP_BrowserReload, size));
    m_metronomeAction->setIcon(metronomeIcon(*this, size));
    m_followPlayheadAction->setIcon(tintedStandardIcon(*this, QStyle::SP_MediaSeekForward, size));
}

void MainWindow::updateDockTabFonts()
{
    const auto dockTabFont = typography::bold(font());
    for (auto *tabBar : findChildren<QTabBar *>(QString(), Qt::FindDirectChildrenOnly))
        tabBar->setFont(dockTabFont);
}

void MainWindow::updateWindowFrameTheme()
{
#ifdef Q_OS_WIN
    const auto caption = themes::color(themes::Role::toolbar_background);
    const auto text = themes::color(themes::Role::toolbar_text);
    const COLORREF captionColor = RGB(caption.red(), caption.green(), caption.blue());
    const COLORREF textColor = RGB(text.red(), text.green(), text.blue());
    const HWND hwnd = reinterpret_cast<HWND>(winId());
    const auto setColor = [hwnd](DwmWindowAttribute attribute, const COLORREF &color) {
        DwmSetWindowAttribute(hwnd, static_cast<DWORD>(attribute), &color, sizeof(color));
    };
    setColor(DwmWindowAttribute::CaptionColor, captionColor);
    setColor(DwmWindowAttribute::TextColor, textColor);
#endif
}

void MainWindow::childEvent(QChildEvent *event)
{
    QMainWindow::childEvent(event);
    if (event->added()) {
        QTimer::singleShot(0, this, &MainWindow::updateDockTabFonts);
        if (m_companion && event->child() != m_companion)
            m_companion->raise();
    }
}

void MainWindow::changeEvent(QEvent *event)
{
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::ApplicationPaletteChange || event->type() == QEvent::StyleChange) {
        updateWindowFrameTheme();
        if (m_goToStartAction)
            refreshTransportIcons();
    }
}

SongSession *MainWindow::sessionForWidget(QWidget *widget) const
{
    for (const auto &session : m_sessions) {
        if (session->view == widget)
            return session.get();
    }
    return nullptr;
}

SongSession *MainWindow::draftHolding(const QString &label) const
{
    SongSession *open = sessionForLabel(label);
    return open && open->draft ? open : nullptr;
}

SongSession *MainWindow::sessionForLabel(const QString &label) const
{
    // Project songs only: a bundle tab may carry the same label as a song
    // of the open project and is a different song.
    for (const auto &session : m_sessions) {
        if (!session->bundle && session->doc.label() == label)
            return session.get();
    }
    return nullptr;
}

ReservedSongNames MainWindow::reservedSongNames(const SongSession *except) const
{
    ReservedSongNames reserved;
    for (const auto &session : m_sessions) {
        if (session->bundle || session.get() == except)
            continue;
        // Committed tabs too: their labels are in the song list already,
        // but a stale list must not let a draft claim one.
        reserved.labels.append(session->doc.label());
        if (const SongDraft *draft = session->draft.get()) {
            reserved.constants.append(draft->constant);
            if (!draft->newVoicegroup.isEmpty())
                reserved.voicegroups.append(draft->newVoicegroup);
        }
    }
    return reserved;
}

SongSession *MainWindow::sessionForBundlePath(const QString &canonicalPath) const
{
    for (const auto &session : m_sessions) {
        if (session->bundle && session->bundlePath == canonicalPath)
            return session.get();
    }
    return nullptr;
}

SongSession *MainWindow::createSession()
{
    auto owned = std::make_unique<SongSession>();
    SongSession *s = owned.get();
    s->root = m_project.root();
    s->view = new SongView;
    s->view->setVelocityColorMode(m_velocityColorsAction->isChecked());
    s->view->setNoteNameMode(m_noteNamesAction->isChecked());
    s->view->setFollowPlayhead(m_followPlayheadAction->isChecked());
    s->view->setPunchMode(m_punchAction->isChecked());
    s->view->setMidiControls(midiControlsOf(*m_midiInput));
    s->view->setVelocityLaneVisible(m_velocityLaneAction->isChecked());
    s->view->setAutomationLanesVisible(m_automationLanesAction->isChecked());
    s->view->setMarkersVisible(m_markersAction->isChecked());
    s->view->setChordGuideEnabled(m_chordGuideAction->isChecked());
    connect(s->view, &SongView::markersVisibilityRequested, m_markersAction, &QAction::setChecked);
    s->view->setCpuProfileVisible(m_cpuProfileAction->isChecked());
    s->view->setCpuBudgetCycles(m_cpuBudgetCycles);
    s->view->setChordAuditionEnabled(m_chordAudition);
    s->view->setChordAuditionMaxNotes(m_engineSettings.maxPcmChannels);
    connect(s->view, &SongView::cpuProfileVisibilityRequested, m_cpuProfileAction,
            &QAction::setChecked);
    connect(s->view, &SongView::muteMaskChanged, this, [this, s](uint32_t mask) {
        if (s == m_active)
            m_audio.setMuteMask(mask);
    });
    connect(s->view, &SongView::soloMaskChanged, this, [this, s](uint32_t mask) {
        if (s == m_active)
            m_audio.setSoloMask(mask);
    });
    connect(s->view, &SongView::auditionNote, this,
            [this, s](int track, int key, int velocity, int rawVolume, int pan) {
                if (s == m_active && m_audioOk && m_audio.songLoaded())
                    m_audio.previewNote(uint8_t(track), uint8_t(key), uint8_t(velocity), rawVolume,
                                        pan);
            });
    connect(s->view, &SongView::auditionNoteTimed, this,
            [this, s](int track, int key, int velocity, quint32 durationSamples, int rawVolume,
                      int pan) {
                if (s == m_active && m_audioOk && m_audio.songLoaded())
                    m_audio.previewNoteTimed(uint8_t(track), uint8_t(key), uint8_t(velocity),
                                             durationSamples, rawVolume, pan);
            });
    connect(s->view, &SongView::selectedTrackChanged, this, [this, s] {
        if (s == m_active)
            publishLiveTarget();
    });
    // Punch recording needs a time selection (P3).
    connect(s->view, &SongView::timeSelectionChanged, this, [this, s] {
        if (s == m_active)
            syncRecordAction();
    });
    connect(s->view, &SongView::laneRangesChanged, this, [this, s] {
        if (s == m_active)
            publishLiveTarget();
    });
    connect(s->view, &SongView::auditionVoice, this, [this, s](int voice, int key, int velocity) {
        if (s == m_active && m_audioOk)
            m_audio.previewVoice(uint8_t(voice), uint8_t(key), uint8_t(velocity));
    });
    connect(s->view, &SongView::statusMessage, this,
            [this](const QString &text) { statusBar()->showMessage(text, 6000); });
    // Jump-from-context voice navigation (header voice line, event list):
    // raise the dock and select the slot. No keyboard focus moves — Space
    // and the roll's shortcuts keep working.
    connect(s->view, &SongView::revealVoiceRequested, this, [this, s](int program) {
        if (s != m_active)
            return;
        m_vgDock->show();
        m_vgDock->raise();
        m_vgBrowser->revealSlot(program);
    });
    // A sidecar restore (applyViewState) can flip the view under the menu.
    // The V shortcut toggles the lane in the focused view; the menu action
    // owns the persisted preference, so route the change back through it.
    connect(s->view, &SongView::velocityLaneVisibilityChanged, this,
            [this](bool on) { m_velocityLaneAction->setChecked(on); });
    connect(s->view, &SongView::automationLanesVisibilityChanged, this,
            [this](bool on) { m_automationLanesAction->setChecked(on); });
    connect(s->view, &SongView::eventListVisibilityChanged, this, [this, s](bool on) {
        if (s == m_active) {
            QSignalBlocker blocker(m_eventListAction);
            m_eventListAction->setChecked(on);
        }
    });
    // Moving the edit cursor while playing (or paused) seeks playback there,
    // chasing controller state to the landing position.
    connect(s->view, &SongView::editCursorMoved, this, [this, s](uint64_t tick) {
        // The header's voice follows the edit cursor; so does the keyboard's.
        if (s == m_active)
            updateVirtualKeyboardTarget();
        if (s == m_active && m_audioOk && m_audio.songLoaded() &&
            m_audio.transport() != Transport::Stopped) {
            const uint64_t targetSample = m_audio.timeline()->sampleForTick(tick);
            m_audio.seek(targetSample);
            // The seek lands within one audio period; show its target now
            // rather than the stale engine playhead (while playing, the
            // playhead timer takes over from the next real position).
            s->view->setPlayheadSample(targetSample, m_audio.transport() == Transport::Playing);
        }
    });
    connect(s->view, &SongView::midiLearnRequested, this, &MainWindow::startLaneLearn);
    connect(s->view, &SongView::midiLearnCancelRequested, m_midiInput.get(),
            &MidiInput::cancelLearn);
    connect(s->view, &SongView::recordRequested, this, [this, s] {
        // As the button: none (no keyboard), no key. Shown but unavailable,
        // the key says why, as a click on it would in its tooltip.
        if (s != m_active || !m_recordAction->isVisible())
            return;
        if (m_recordAction->isEnabled())
            m_recordAction->trigger();
        else
            explainRecordUnavailable();
    });
    connect(s->view, &SongView::metronomeRequested, this, [this, s] {
        if (s == m_active)
            m_metronomeAction->trigger();
    });
    connect(&s->doc, &SongDocument::tracksRemapped, this,
            [this, s](const TrackRemap &remap) { followTakeTrack(*s, remap); });
    connect(&s->doc, &SongDocument::documentChanged, this, [this, s] { onDocumentChanged(*s); });
    connect(s->doc.undoStack(), &QUndoStack::cleanChanged, this, [this, s](bool) {
        updateTabTitle(*s);
        if (s == m_active)
            updateWindowTitle();
    });
    m_undoGroup->addStack(s->doc.undoStack());
    m_sessions.push_back(std::move(owned));
    return s;
}

void MainWindow::destroySession(SongSession *session)
{
    if (session == m_takeSession)
        finishRecording();
    // A draft going away unsaved (its tab closed, a project switch) takes
    // back what a failed save wrote. (Delete Song refuses a draft's label.)
    if (session->draft)
        removeDraftLeftovers(*session);
    const int index = m_tabs->indexOf(session->view);
    if (index >= 0)
        m_tabs->removeTab(index); // fires currentChanged → activateSession
    // Removing the current tab re-activated a neighbor (rebinding the audio
    // engine) through currentChanged; this only fires if that didn't happen.
    if (m_active == session)
        activateSession(nullptr);
    releaseCpuProfileJob(*session);
    for (auto it = m_sessions.begin(); it != m_sessions.end(); ++it) {
        if (it->get() == session) {
            m_sessions.erase(it);
            break;
        }
    }
}

bool MainWindow::promptToSaveAllSessions()
{
    for (const auto &session : m_sessions) {
        if (!maybeSaveSession(*session))
            return false;
    }
    return true;
}

void MainWindow::teardownSessions()
{
    m_tearingDown = true;
    // One engine/dock detach up front; the guarded currentChanged handler
    // then lets the tabs vanish without rebinding each doomed neighbor.
    activateSession(nullptr, /*force=*/true);
    // Bundle tabs belong to no project and survive the switch.
    for (;;) {
        SongSession *doomed = nullptr;
        for (auto it = m_sessions.rbegin(); it != m_sessions.rend() && !doomed; ++it) {
            if (!(*it)->bundle)
                doomed = it->get();
        }
        if (!doomed)
            break;
        destroySession(doomed);
    }
    m_tearingDown = false;
}

void MainWindow::activateSession(SongSession *session, bool force)
{
    if (session == m_active && !force)
        return;
    // A take commits to its own tab before the engine lets go of it.
    finishRecording();
    const SongSession *previous = m_active;
    // A Rewind/FF hold belongs to the song it was moving through, and so
    // does Rewind's chain (surfaceStep).
    stopSurfaceRepeat();
    m_surfaceLastSession = nullptr;
    // Switching tabs stops playback in the tab being left, and lets go of
    // what the MIDI keyboard holds there.
    if (m_audioOk) {
        m_audio.stop();
        m_audio.liveReleaseNotes();
    }
    if (previous)
        previous->view->setLiveHeldKeys(0, 0);
    m_active = session;
    m_undoGroup->setActiveStack(session ? session->doc.undoStack() : nullptr);
    syncMasterVolumeControl();
    syncTempoControl();

    const bool loaded = session != nullptr;
    // A bundle tab is read-only: listening (transport, Export WAV) stays,
    // everything that writes the song goes. The document lock backs this.
    const bool editable = loaded && !session->bundle;
    m_saveAction->setEnabled(editable);
    m_exportWavAction->setEnabled(loaded);
    m_exportBundleAction->setEnabled(editable);
    m_settingsAction->setEnabled(editable);
    syncNoteEndAction();
    m_closeTabAction->setEnabled(loaded);
    m_eventListAction->setEnabled(loaded);
    {
        // Reflect the incoming tab's roll/event-list state without the
        // checkbox driving a redundant toggle.
        QSignalBlocker blocker(m_eventListAction);
        m_eventListAction->setChecked(session && session->view->eventListVisible());
    }

    if (!session) {
        if (m_audioOk)
            m_audio.unloadSong();
        m_cpuPeakArmed = false;
#ifdef PORYDAW_SCRIPTING
        // After the engine let go of the old song, so a song.activated
        // handler that plays sees a consistent engine/session pair.
        m_scriptHost->setSession(nullptr);
#endif
        m_polyPanel->clearSession();
        m_vgBrowser->setVoicegroup(nullptr);
        updateVgDockTitle();
        m_registerAction->setEnabled(false);
        m_songLabel->clear();
        updateTimeLabel();
        updatePolyStatus();
        m_songList->setCurrentSong(-1);
        updateWindowTitle();
        updateTransportActions();
        persistOpenTabs();
        synchronizePlayhead();
        publishLiveTarget();
        return;
    }

    // Only on a genuine switch: while re-binding the same session (force),
    // the engine may still borrow this session's voicegroup, which the
    // refresh would free.
    if (session != previous)
        maybeRefreshVoicegroup(*session);
    if (m_audioOk)
        attachEngine(*session);
    // The CPU profile: one job at a time, for the active song only.
    if (m_cpuProfileSession && m_cpuProfileSession != session)
        releaseCpuProfileJob(*m_cpuProfileSession);
    if (session->cpuProfileStale || !session->cpuProfile)
        scheduleCpuProfile(0);
    else
        showCpuProfile(*session);
#ifdef PORYDAW_SCRIPTING
    m_scriptHost->setSession(session); // engine now holds this session's song
#endif
    synchronizePlayhead();
    updateVoicegroupBrowser();
    updatePolyPanelContext(session);
    updateTimeLabel();
    updatePolyStatus();

    // Register Song stays available while ANY registration file lacks (or
    // mis-states) the song's line — not only for unregistered strays. A song
    // registered before porydaw wrote charmap.txt entries reads as registered
    // from the song table, but still needs a re-register to backfill.
    refreshRegisterAction();
    m_songLabel->setText(QStringLiteral("  %1").arg(session->doc.label()));
    m_songList->setCurrentSong(session->songId);
    updateWindowTitle();
    updateTransportActions();
    persistOpenTabs();
    publishLiveTarget();
}

void MainWindow::attachEngine(SongSession &session)
{
    m_audio.loadSong(session.timeline.get(), session.voicegroup, songSettingsFor(session));
    m_cpuPeakArmed = false; // a fresh engine: nothing played yet
    // loadSong resets the engine's masks; the view remembers the tab's.
    m_audio.setMuteMask(session.view->muteMask());
    m_audio.setSoloMask(session.view->soloMask());
}

void MainWindow::updatePolyPanelContext(SongSession *session)
{
    if (!session) {
        m_polyPanel->clearSession();
        return;
    }
    m_polyPanel->setTimeline(session->timeline.get());
    QStringList trackNames;
    for (int t = 0; t < MAX_TRACKS; t++)
        trackNames.append(session->doc.trackName(t));
    m_polyPanel->setTrackNames(trackNames);
    // Copied out so a voicegroup swap can't leave the panel with a dangling
    // pointer.
    QStringList voiceNames;
    if (session->voicegroup) {
        for (int v = 0; v < VOICEGROUP_SIZE; v++)
            voiceNames.append(QString::fromLatin1(session->voicegroup->voiceNames[v]));
    }
    m_polyPanel->setVoiceNames(voiceNames);
}

void MainWindow::maybeRefreshVoicegroup(SongSession &session)
{
    // Another tab may have saved this session's voicegroup since it was
    // opened; a clean session silently follows the disk. A dirty one keeps
    // its unsaved edits — last save wins, as with any two-editor overlap.
    if (!session.vgSource || session.vgSource->dirty())
        return;
    // A draft's unwritten voicegroup has no file of its own yet: a project
    // file created under its name meanwhile (the dock's New Voicegroup, a
    // script, a bundle import) is someone else's, and the commit's name
    // check catches it.
    if (session.editsDraftVoicegroup())
        return;
    const QDateTime onDisk = QFileInfo(session.vgSource->filePath()).lastModified();
    if (!onDisk.isValid() || onDisk == session.vgFileTime)
        return;
    QString tried;
    LoadedVoiceGroup *vg = loadVoicegroupForSession(session, session.doc.cfg(), &tried);
    if (!vg)
        return; // keep the previous sound
    session.view->setVoicegroup(nullptr);
    releaseCpuProfileJob(session);
    session.cpuProfileStale = true;
    if (session.voicegroup)
        voicegroup_free(session.voicegroup);
    session.voicegroup = vg;
    session.view->setVoicegroup(vg);
    // Fresh parse of the saved file (also re-records its mtime).
    openVoicegroupSource(session, session.doc.cfg());
}

void MainWindow::refreshSessionsAfterVgSave(const QString &filePath, SongSession *except)
{
    for (const auto &owned : m_sessions) {
        SongSession *session = owned.get();
        if (session == except || !session->vgSource || session->vgSource->filePath() != filePath)
            continue;
        if (session->editsDraftVoicegroup())
            continue; // not this file's: see maybeRefreshVoicegroup

        if (session->vgSource->dirty())
            continue; // unsaved edits stay; last save wins, as documented
        QString tried;
        LoadedVoiceGroup *vg = loadVoicegroupForSession(*session, session->doc.cfg(), &tried);
        if (!vg)
            continue; // keep the previous sound
        const int keepSlot = session == m_active ? m_vgBrowser->currentSlot() : 0;
        swapVoicegroup(*session, vg, keepSlot);
        // Fresh parse of the saved file (also re-records its mtime), then
        // re-point the browser at it — swapVoicegroup bound the old one.
        openVoicegroupSource(*session, session->doc.cfg());
        if (session == m_active)
            updateVoicegroupBrowser();
    }
}

void MainWindow::persistOpenTabs()
{
    // Never persist mid-teardown: during a project switch the settings
    // already point at the NEW project, and the dying tabs' labels would
    // be recorded against it if a crash landed in this window.
    if (m_tearingDown || !m_persistSession || !m_project.isOpen())
        return;
    QSettings settings;
    QStringList labels;
    for (int i = 0; i < m_tabs->count(); i++) {
        SongSession *s = sessionForWidget(m_tabs->widget(i));
        if (s && !s->bundle && !s->draft) // bundle tabs and drafts are never restored
            labels << s->doc.label();
    }
    if (labels.isEmpty()) {
        settings.remove(kLastOpenSongsKey);
        settings.remove(kLastSongLabelKey);
        return;
    }
    settings.setValue(kLastOpenSongsKey, labels);
    settings.setValue(kLastSongLabelKey, m_active && !m_active->bundle && !m_active->draft
                                             ? m_active->doc.label()
                                             : labels.first());
}

void MainWindow::refreshSessionSongIds()
{
    for (const auto &session : m_sessions) {
        session->songId = -1;
        if (session->bundle || session->draft)
            continue; // not a project song (yet), whatever its label
        for (const SongInfo &song : m_project.songs()) {
            if (song.label == session->doc.label()) {
                session->songId = song.id;
                break;
            }
        }
    }
    if (m_active)
        m_songList->setCurrentSong(m_active->songId);
}

void MainWindow::updateTabTitle(SongSession &session)
{
    const int index = m_tabs->indexOf(session.view);
    if (index < 0)
        return;
    if (session.bundle) {
        m_tabs->setTabText(index, bundleTabTitle(session.doc.label()));
        return;
    }
    if (session.draft) {
        // The asterisk stays: a draft is unsaved by definition (isDirty).
        m_tabs->setTabText(index, draftTabTitle(session.doc.label()) + QLatin1Char('*'));
        return;
    }
    m_tabs->setTabText(index, session.isDirty() ? session.doc.label() + QLatin1Char('*')
                                                : session.doc.label());
}

void MainWindow::tabChanged(int index)
{
    if (m_tearingDown || m_restoringSession)
        return;
    activateSession(index >= 0 ? sessionForWidget(m_tabs->widget(index)) : nullptr);
}

void MainWindow::closeTab(int index)
{
    SongSession *session = sessionForWidget(m_tabs->widget(index));
    if (!session)
        return;
    if (!maybeSaveSession(*session))
        return;
    saveViewState(*session);
    destroySession(session);
    persistOpenTabs();
}

void MainWindow::openProject()
{
    QSettings settings;
    const QString startDir =
        settings.value(QStringLiteral("lastProjectDir"), QDir::homePath()).toString();
    const QString dir =
        QFileDialog::getExistingDirectory(this, tr("Open Decomp Project"), startDir);
    if (dir.isEmpty())
        return;
    openProjectDir(dir);
}

#ifdef PORYDAW_SCRIPTING
void MainWindow::loadPlugins()
{
    m_scriptHost->loadAll();
}

void MainWindow::addPluginDock(QDockWidget *dock, Qt::DockWidgetArea area)
{
    dock->setParent(this);
    // The same flat title strip the built-in docks wear.
    auto *title = new QLabel(dock->windowTitle(), dock);
    title->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    title->setContentsMargins(::layout::space(::layout::Space::Two), 0,
                              ::layout::space(::layout::Space::Two), 0);
    title->setFixedHeight(
        layout::chromeRowHeight(font(), style()->pixelMetric(QStyle::PM_SmallIconSize)));
    title->setAttribute(Qt::WA_TransparentForMouseEvents);
    connect(dock, &QDockWidget::windowTitleChanged, title, &QLabel::setText);
    dock->setTitleBarWidget(title);
    // A dock the user placed last session comes back in the same spot:
    // restoreDockWidget matches the saved windowState on objectName, and
    // must run before addDockWidget (a dock already in the layout is left
    // where it is). Visibility is remembered separately — Qt leaves a
    // restored dock hidden — so a plugin dock the user closed stays
    // closed across restarts and reloads, and any other one shows.
    if (!restoreDockWidget(dock))
        addDockWidget(area, dock);
    const QString closedKey =
        QStringLiteral("plugins/docks/") + dock->objectName() + QStringLiteral("/closed");
    {
        QSettings settings;
        dock->setVisible(!settings.value(closedKey, false).toBool());
    }
    QAction *toggle = dock->toggleViewAction();
    // Only the user's own closes/reopens are remembered: the menu action's
    // triggered (never emitted by setChecked) and the dock's close button
    // (a Close event). A script's hide()/close(), or the plugin unloading,
    // must not count as "the user closed it".
    connect(toggle, &QAction::triggered, dock, [closedKey](bool on) {
        QSettings settings;
        settings.setValue(closedKey, !on);
    });
    auto *closeRecorder = new PluginDockCloseRecorder(closedKey, dock);
    dock->installEventFilter(closeRecorder);
    m_pluginPanelsMenu->addAction(toggle);
    m_pluginPanelsMenu->menuAction()->setVisible(true);
    // On the action's destroyed, not the dock's: a dying dock emits
    // destroyed before its children go, so the action would still be in
    // the menu at that point.
    connect(toggle, &QObject::destroyed, this, [this] {
        if (m_pluginPanelsMenu && m_pluginPanelsMenu->actions().isEmpty())
            m_pluginPanelsMenu->menuAction()->setVisible(false);
    });
    updateDockTabFonts();
}
#endif

void MainWindow::restoreSession()
{
    QSettings settings;
    const QString dir = settings.value(QStringLiteral("lastProjectDir")).toString();
    if (dir.isEmpty() || !QDir(dir).exists())
        return;
    // Read before openProjectDir clears them for the fresh project.
    QStringList labels = settings.value(kLastOpenSongsKey).toStringList();
    const QString activeLabel = settings.value(kLastSongLabelKey).toString();
    if (labels.isEmpty() && !activeLabel.isEmpty())
        labels << activeLabel; // session recorded before tabs existed
    if (!openProjectDir(dir, /*interactive=*/false))
        return;
    // Load the tabs without activating each in turn — the per-activation
    // work (engine rebind, voicegroup-dock rebuild, tab persistence) would
    // run N times with all but the last discarded. One activation at the
    // end, for the remembered active tab.
    m_restoringSession = true;
    for (const QString &label : labels)
        loadSongByLabel(label, /*newTab=*/true);
    m_restoringSession = false;
    SongSession *toActivate = sessionForLabel(activeLabel);
    if (!toActivate && m_tabs->count() > 0)
        toActivate = sessionForWidget(m_tabs->currentWidget());
    if (toActivate) {
        m_tabs->setCurrentWidget(toActivate->view);
        if (m_active != toActivate)
            activateSession(toActivate);
    }
}

bool MainWindow::openProjectDir(const QString &dir, bool interactive)
{
    QElapsedTimer timer;
    timer.start();

    // Every prompt before the project (or any tab) changes: a Cancel
    // aborts the switch, though Saves answered before it have already
    // written — standard save-all behavior, not a transaction.
    if (!promptToSaveAllSessions())
        return false;

    // The new project is read before anything of the old one changes, so a
    // failed open leaves every tab (a Discarded draft's leftovers included)
    // as it was. Known limitation (docs/draft-songs/PLAN.md step 6, C): a
    // failed re-read after the rollback below (the same root reopened)
    // leaves the tabs open with the Discarded drafts' leftovers already
    // removed — a draft whose written voicegroup went still names it in its
    // -G, so a later save would commit a song naming a deleted
    // voicegroup.
    QString error;
    DecompProject next;
    const auto openFailed = [&] {
        if (interactive)
            QMessageBox::warning(this, tr("Open Project"), error);
        else
            statusBar()->showMessage(tr("Couldn't reopen last project %1: %2").arg(dir, error));
        return false;
    };
    if (!next.open(dir, &error))
        return openFailed();
    // Drafts answered Discard: what a failed save of theirs wrote goes now,
    // while the old project (and every other tab) can still tell whether
    // something uses it — as closeEvent does. The teardown below then has
    // nothing left to take back.
    bool rolledBack = false;
    for (const auto &session : m_sessions) {
        if (session->draft && removeDraftLeftovers(*session))
            rolledBack = true;
    }
    // Reopening the same project: the rollback changed what it lists.
    if (rolledBack && QDir(next.root()) == QDir(m_project.root()) && !next.reload(&error))
        return openFailed();
    for (const auto &session : m_sessions)
        saveViewState(*session); // against the old project root
    cleanupVgPreview();
    m_project = std::move(next);
    QSettings settings;
    settings.setValue(QStringLiteral("lastProjectDir"), dir);
    // The new project starts with no tabs; loadSong re-records them.
    settings.remove(kLastSongLabelKey);
    settings.remove(kLastOpenSongsKey);

    // Sessions were prompted above; closing them now needs no questions.
    teardownSessions();
    // Drafts a crash left behind (their own tabs clean up after themselves).
    sweepStaleDraftFolders(m_project.root());
    invalidateVgCatalog();
    m_pendingSynths.clear(); // unsaved synth definitions die with the project
    // Surviving bundle tabs: currentChanged was suppressed during the
    // teardown, so re-bind the one left showing, and their Import buttons
    // now have a project to import into.
    if (m_tabs->count() > 0)
        activateSession(sessionForWidget(m_tabs->currentWidget()), /*force=*/true);
    refreshBundleBanners();

    m_newSongAction->setEnabled(true);
    m_importAction->setEnabled(true);
    m_importSampleAction->setEnabled(true);
    updateWindowTitle();
    populateSongList();
    m_songList->setCurrentSong(-1);

    int playable = 0;
    for (const SongInfo &song : m_project.songs()) {
        if (song.isPlayable())
            playable++;
    }
    statusBar()->showMessage(tr("Opened %1 — %2 songs, %3 with MIDI sources (%4 ms)")
                                 .arg(QDir(dir).dirName())
                                 .arg(m_project.songs().size())
                                 .arg(playable)
                                 .arg(timer.elapsed()));
    updateTransportActions();
    return true;
}

void MainWindow::populateSongList()
{
    m_songList->setSongs(m_project.songs());
}

void MainWindow::songActivated(int songId)
{
    if (songId < 0 || songId >= m_project.songs().size())
        return;
    loadSong(m_project.songs().at(songId));
}

void MainWindow::songOpenInNewTab(int songId)
{
    if (songId < 0 || songId >= m_project.songs().size())
        return;
    loadSong(m_project.songs().at(songId), /*newTab=*/true);
}

LoadedVoiceGroup *MainWindow::loadVoicegroupFor(const QString &root, const SongCfg &cfg,
                                                QString *tried, const SongDraft *draft)
{
    const QStringList candidates = DecompProject::voicegroupCandidates(cfg);
    if (tried)
        *tried = candidates.join(QStringLiteral(", "));
    // A draft's unwritten voicegroup lives only in its folder, searched
    // first the way reloadVoicegroupPreview's preview folder is.
    VoicegroupLoaderConfig config;
    const VoicegroupLoaderConfig *useConfig = nullptr;
    if (draft && draft->voicegroupPending() && !draft->folderRelative.isEmpty()) {
        std::memset(&config, 0, sizeof(config));
        std::strncpy(config.voicegroupPaths[0], draft->folderRelative.toLocal8Bit().constData(),
                     VG_MAX_PATH_LEN - 1);
        config.voicegroupPathCount = 1;
        useConfig = &config;
    }
    const QByteArray rootUtf8 = root.toLocal8Bit();
    for (const QString &name : candidates) {
        LoadedVoiceGroup *vg =
            voicegroup_load(rootUtf8.constData(), name.toLocal8Bit().constData(), useConfig);
        if (vg)
            return vg;
    }
    return nullptr;
}

LoadedVoiceGroup *MainWindow::loadVoicegroupForSession(const SongSession &session,
                                                       const SongCfg &cfg, QString *tried)
{
    return loadVoicegroupFor(session.root, cfg, tried, session.draft.get());
}

QStringList MainWindow::voicegroupChoices(const SongSession &session)
{
    QStringList choices = vgCatalog(session.root).groupArgs;
    // The draft's own voicegroup stays choosable while the draft lives, so
    // a song switched away from it can switch back.
    if (session.draft && session.draft->voicegroupPending()) {
        const QString arg = session.draft->voicegroupArg();
        if (!choices.contains(arg))
            choices.insert(std::lower_bound(choices.begin(), choices.end(), arg) - choices.begin(),
                           arg);
    }
    return choices;
}

QList<QPair<QString, VgSynthDesc>>
MainWindow::pendingSynthsReferencedBy(const SongSession &session) const
{
    QList<QPair<QString, VgSynthDesc>> defs;
    if (!session.vgSource)
        return defs;
    for (int slot = 0; slot < VOICEGROUP_SIZE; slot++) {
        const VgVoice *v = session.vgSource->voiceAt(slot);
        if (!v)
            continue;
        const auto it = m_pendingSynths.constFind(v->symbol);
        if (it == m_pendingSynths.constEnd())
            continue;
        const QPair<QString, VgSynthDesc> def{it.key(), it.value()};
        if (!defs.contains(def))
            defs.append(def);
    }
    return defs;
}

SongSession *MainWindow::populateSession(
    SongSession *session, const SongInfo &song, std::unique_ptr<SongDraft> draft,
    const std::function<bool(SongDocument &, QString *)> &readDocument, QString *error)
{
    if (session && session == m_takeSession)
        finishRecording();
    // The session may not exist yet, and the draft isn't installed until the
    // document is read: load against the incoming draft directly.
    QString tried;
    LoadedVoiceGroup *vg = loadVoicegroupFor(m_project.root(), song.cfg, &tried, draft.get());
    if (!vg) {
        *error = tr("Could not load the voicegroup for %1 (tried: %2).").arg(song.label, tried);
        return nullptr;
    }

    const bool created = !session;
    if (created)
        session = createSession();
    session->doc.setTrackBudget(m_project.trackBudgetFor(song));
    if (!readDocument(session->doc, error)) {
        voicegroup_free(vg);
        if (created)
            destroySession(session); // not in the tab bar yet
        return nullptr;
    }
    // A draft replaced in place was answered Discard (or committed) by the
    // caller's prompt; the session now holds whatever was just read.
    session->draft = std::move(draft);

    auto timeline = session->doc.buildTimeline(m_audio.sampleRate());

    // The view (and, when replacing the active tab in place, the engine)
    // must let go of the old timeline/voicegroup before they are freed.
    session->view->setDocument(nullptr);
    session->view->setSong(nullptr, nullptr);
    if (session == m_active) {
        m_vgBrowser->setVoicegroup(nullptr);
        m_audio.unloadSong();
        m_cpuPeakArmed = false;
    }
    // Another song: the old one's profile goes with it.
    releaseCpuProfileJob(*session);
    session->cpuProfile.reset();
    session->cpuProfileStale = true;
    if (session->voicegroup)
        voicegroup_free(session->voicegroup);
    session->voicegroup = vg;
    session->timeline = std::move(timeline);
    openVoicegroupSource(*session, song.cfg);
    session->songId = song.id;
    session->appliedVoicegroupArg = song.cfg.voicegroupArg;
    session->appliedVolume = song.cfg.masterVolume;
    session->appliedReverb = song.cfg.reverb;

    session->view->setSong(session->timeline.get(), session->voicegroup);
    session->view->setDocument(&session->doc);
    // Before the view state: a draft replaced in place loses its banner
    // here, and the restored splitter sizes and scroll must fit the view
    // without it.
    updateDraftBanner(*session);
    // load() doesn't publish: a song replaced in place needs its warning
    // re-read here.
    updateNoteEndBanner(*session);

    // A draft has no view state of its own (a sidecar under its label
    // belongs to some earlier song of that name).
    SongView::ViewState viewState;
    if (!session->draft && ViewSidecar::load(session->root, song.label, &viewState))
        session->view->applyViewState(viewState);

    if (created) {
        const int index = m_tabs->addTab(session->view, song.label);
        m_tabs->setTabToolTip(index, sessionTabToolTip(*session));
        updateTabTitle(*session);
        if (!m_restoringSession) {
            // The first tab activates inside addTab; later ones here.
            m_tabs->setCurrentIndex(index);
            if (m_active != session)
                activateSession(session);
        }
    } else {
        m_tabs->setTabToolTip(m_tabs->indexOf(session->view), sessionTabToolTip(*session));
        updateTabTitle(*session);
        activateSession(session, /*force=*/true);
    }
    return session;
}

void MainWindow::loadSong(const SongInfo &requested, bool newTab)
{
    if (!m_audioOk)
        return;
    // A copy: the save prompt below may commit a draft, and the commit's
    // project reload replaces the song list a caller's reference points
    // into (ids included — see the re-resolve after the prompt).
    SongInfo song = requested;
    // Already open somewhere? Focus that tab: two documents over one .mid
    // would fight over the file on save. Except the song already in the
    // CURRENT tab — re-activating it falls through to an in-place reload
    // from disk (the pre-tabs behavior, and the only reload path for a
    // .mid changed externally).
    if (SongSession *open = sessionForLabel(song.label)) {
        // An open draft is never reloaded from disk: nothing of it is there
        // except a .mid its failed save left (listed by a reload), which its
        // Discard would then remove under the replacing load.
        if (newTab || open != m_active || open->draft) {
            m_tabs->setCurrentWidget(open->view);
            return;
        }
    }

    // A bundle tab is never replaced in place: its session is rooted in the
    // bundle, and it should outlive browsing the project.
    const bool created = newTab || !m_active || m_active->bundle;
    SongSession *session = created ? nullptr : m_active;
    if (session) {
        if (!maybeSaveSession(*session))
            return;
        // A draft answered Discard: what a failed save of it wrote goes now,
        // before the load (a warning box must not show a half-replaced tab).
        // Its project reload renews the song list re-read below.
        if (session->draft)
            removeDraftLeftovers(*session);
        saveViewState(*session); // the outgoing song's, while its view is up
        for (const SongInfo &current : m_project.songs()) {
            if (current.label == song.label) {
                song = current;
                break;
            }
        }
    }
    cleanupVgPreview();

    QApplication::setOverrideCursor(Qt::WaitCursor);
    QElapsedTimer timer;
    timer.start();

    QString error;
    session = populateSession(
        session, song, nullptr,
        [&song](SongDocument &doc, QString *err) { return doc.load(song, err); }, &error);
    if (!session) {
        QApplication::restoreOverrideCursor();
        QMessageBox::warning(this, tr("Load Song"), error);
        return;
    }

    const MidiTimeline *tl = session->timeline.get();
    QString loopNote = tl->hasLoop() ? tr(", loops") : tr(", no loop markers");
    QString dropNote;
    if (tl->droppedTracks > 0)
        dropNote = tr(", %1 tracks beyond 16 ignored").arg(tl->droppedTracks);
    statusBar()->showMessage(tr("Loaded %1 in %2 ms — %3 events%4%5")
                                 .arg(song.label)
                                 .arg(timer.elapsed())
                                 .arg(tl->events.size())
                                 .arg(loopNote, dropNote));

    QApplication::restoreOverrideCursor();
    updateTransportActions();
}

bool MainWindow::isBundlePath(const QString &path)
{
    const QFileInfo info(path);
    if (info.isDir())
        return SongBundle::isBundleDir(info.absoluteFilePath());
    return info.isFile() &&
           info.suffix().compare(QLatin1String("porysong"), Qt::CaseInsensitive) == 0;
}

QString MainWindow::bundleTabTitle(const QString &label)
{
    return tr("[bundle] %1").arg(label);
}

QString MainWindow::draftTabTitle(const QString &label)
{
    return tr("[draft] %1").arg(label);
}

QString MainWindow::sessionTabToolTip(const SongSession &session) const
{
    if (!session.draft)
        return session.doc.midPath();
    return tr("Draft: not in the project yet. Saving writes %1 and registers the song; "
              "closing the tab discards it.")
        .arg(QDir::toNativeSeparators(QDir(session.root).relativeFilePath(session.doc.midPath())));
}

bool MainWindow::resolveBundleRoot(const QFileInfo &info, std::unique_ptr<QTemporaryDir> *tempDir,
                                   QString *root, QString *error)
{
    if (info.isDir()) {
        *root = info.canonicalFilePath();
        return true;
    }
    *tempDir =
        std::make_unique<QTemporaryDir>(QDir::tempPath() + QStringLiteral("/porysong-XXXXXX"));
    if (!(*tempDir)->isValid()) {
        *error = tr("Could not create a temporary folder for the bundle.");
        return false;
    }
    *root = (*tempDir)->filePath(QStringLiteral("bundle"));
    return BundleArchive::extractBundle(info.canonicalFilePath(), *root, error);
}

bool MainWindow::openBundle(const QString &path, QString *errorOut)
{
    const auto fail = [&](const QString &message) {
        if (errorOut)
            *errorOut = message;
        else
            QMessageBox::warning(this, tr("Open Song Bundle"), message);
        return false;
    };
    if (!m_audioOk)
        return fail(tr("No audio device is available."));
    const QFileInfo info(path);
    if (!info.exists())
        return fail(tr("%1 does not exist.").arg(QDir::toNativeSeparators(path)));
    // One tab per bundle: opening it again focuses the tab it already has.
    const QString canonical = info.canonicalFilePath();
    if (SongSession *open = sessionForBundlePath(canonical)) {
        m_tabs->setCurrentWidget(open->view);
        return true;
    }

    QApplication::setOverrideCursor(Qt::WaitCursor);
    struct CursorGuard {
        ~CursorGuard() { QApplication::restoreOverrideCursor(); }
    } cursorGuard;
    QElapsedTimer timer;
    timer.start();

    // A .porysong is extracted to a temp dir the session owns (stance 7:
    // opening writes nothing anywhere else); a bundle folder is read where
    // it is — the tab writes nothing under its root.
    std::unique_ptr<QTemporaryDir> tempDir;
    QString root;
    QString error;
    if (!resolveBundleRoot(info, &tempDir, &root, &error))
        return fail(error);
    BundleManifest manifest;
    SongInfo song;
    if (!SongBundle::readSong(root, &manifest, &song, &error))
        return fail(error);

    QString tried;
    LoadedVoiceGroup *vg = loadVoicegroupFor(root, song.cfg, &tried);
    if (!vg) {
        return fail(tr("Could not load the bundle's voicegroup for %1 (tried: %2).")
                        .arg(song.label, tried));
    }

    // Always its own tab: a bundle never replaces a project song in place.
    SongSession *session = createSession();
    session->root = root;
    session->bundle = true;
    session->bundlePath = canonical;
    session->bundleDir = std::move(tempDir);
    session->manifest = manifest;
    if (!session->doc.load(song, &error)) {
        voicegroup_free(vg);
        destroySession(session); // not in the tab bar yet
        return fail(error);
    }
    session->doc.setLocked(true);

    session->voicegroup = vg;
    session->timeline = session->doc.buildTimeline(m_audio.sampleRate());
    // The source is opened so the (view-only) dock shows each voice's
    // values; the lock keeps every edit out.
    openVoicegroupSource(*session, song.cfg);
    session->appliedVoicegroupArg = song.cfg.voicegroupArg;
    session->appliedVolume = song.cfg.masterVolume;
    session->appliedReverb = song.cfg.reverb;
    session->view->setSong(session->timeline.get(), session->voicegroup);
    session->view->setDocument(&session->doc);
    session->view->setTopBanner(createBundleBanner(*session));
    refreshBundleBanners();
    updateNoteEndBanner(*session);

    const int index = m_tabs->addTab(session->view, bundleTabTitle(song.label));
    m_tabs->setTabToolTip(index, QDir::toNativeSeparators(canonical));
    if (!m_restoringSession) {
        // The first tab activates inside addTab; later ones here.
        m_tabs->setCurrentIndex(index);
        if (m_active != session)
            activateSession(session);
    }
    statusBar()->showMessage(
        tr("Opened song bundle %1 in %2 ms").arg(info.fileName()).arg(timer.elapsed()), 8000);
    updateTransportActions();
    return true;
}

QWidget *MainWindow::createBundleBanner(SongSession &session)
{
    auto *banner = new QFrame;
    banner->setObjectName(QStringLiteral("bundleBanner"));
    // Colored by the theme stylesheet (bundleBannerStyleSheet).
    banner->setFrameShape(QFrame::NoFrame);
    auto *row = new QHBoxLayout(banner);
    row->setContentsMargins(8, 4, 8, 4);
    auto *text = new QLabel(tr("Song bundle %1. Viewing in read-only mode.")
                                .arg(QFileInfo(session.bundlePath).fileName()),
                            banner);
    text->setObjectName(QStringLiteral("bundleBannerText"));
    row->addWidget(text);
    row->addStretch(1);
    auto *import = new QPushButton(tr("Import into project…"), banner);
    import->setObjectName(QStringLiteral("bundleImportButton"));
    // No keyboard focus: Space must keep toggling playback in the tab.
    import->setFocusPolicy(Qt::NoFocus);
    SongSession *s = &session;
    // Queued: a successful import closes this tab, and the button with it,
    // which must not happen inside its own click.
    connect(
        import, &QPushButton::clicked, this,
        [this, s] {
            for (const auto &session : m_sessions) {
                if (session.get() == s) {
                    importBundle(*s);
                    return;
                }
            }
        },
        Qt::QueuedConnection);
    row->addWidget(import);
    session.bundleImportButton = import;
    return banner;
}

void MainWindow::updateDraftBanner(SongSession &session)
{
    if (!session.draft) {
        // The layout lets go of a deleted child. Never from inside the
        // banner's own click: its button's save is queued.
        delete session.draftBanner;
        session.draftBanner = nullptr;
        return;
    }
    if (!session.draftBanner) {
        auto *banner = new QFrame;
        banner->setObjectName(QStringLiteral("draftBanner"));
        // Colored by the theme stylesheet, like the bundle banner.
        banner->setFrameShape(QFrame::NoFrame);
        auto *row = new QHBoxLayout(banner);
        row->setContentsMargins(8, 4, 8, 4);
        auto *text = new QLabel(banner);
        text->setObjectName(QStringLiteral("draftBannerText"));
        text->setTextFormat(Qt::RichText);
        row->addWidget(text);
        row->addStretch(1);
        auto *save = new QPushButton(tr("Save to project"), banner);
        save->setObjectName(QStringLiteral("draftSaveButton"));
        // No keyboard focus: Space must keep toggling playback in the tab.
        save->setFocusPolicy(Qt::NoFocus);
        SongSession *s = &session;
        // Queued: the commit removes this banner, and the button with it,
        // which must not happen inside its own click.
        connect(
            save, &QPushButton::clicked, this,
            [this, s] {
                for (const auto &session : m_sessions) {
                    if (session.get() == s) {
                        saveSession(*s);
                        return;
                    }
                }
            },
            Qt::QueuedConnection);
        row->addWidget(save);
        session.view->setTopBanner(banner);
        session.draftBanner = banner;
    }
    if (auto *text = session.draftBanner->findChild<QLabel *>(QStringLiteral("draftBannerText"))) {
        text->setText(tr("<i>%1</i> isn't saved to your project yet.")
                          .arg(session.doc.label().toHtmlEscaped()));
    }
    if (auto *save =
            session.draftBanner->findChild<QPushButton *>(QStringLiteral("draftSaveButton"))) {
        save->setToolTip(tr("Write the song's .mid into %1 and register it (the same as Save).")
                             .arg(QDir(session.root).dirName()));
    }
}

void MainWindow::updateNoteEndBanner(SongSession &session)
{
    const int count = session.doc.unterminatedNoteCount();
    if (count == 0 && !session.noteEndBanner)
        return;
    if (!session.noteEndBanner) {
        auto *banner = new QFrame;
        banner->setObjectName(QStringLiteral("noteEndBanner"));
        // Colored by the theme stylesheet, like the draft and bundle banners.
        banner->setFrameShape(QFrame::NoFrame);
        auto *row = new QHBoxLayout(banner);
        row->setContentsMargins(8, 4, 8, 4);
        auto *icon = new QLabel(banner);
        const int iconSize = banner->style()->pixelMetric(QStyle::PM_SmallIconSize);
        icon->setPixmap(
            banner->style()->standardIcon(QStyle::SP_MessageBoxWarning).pixmap(iconSize, iconSize));
        row->addWidget(icon);
        auto *text = new QLabel(banner);
        text->setObjectName(QStringLiteral("noteEndBannerText"));
        row->addWidget(text);
        row->addStretch(1);
        auto *fix = new QPushButton(tr("End unterminated notes"), banner);
        fix->setObjectName(QStringLiteral("noteEndButton"));
        // No keyboard focus: Space must keep toggling playback in the tab.
        fix->setFocusPolicy(Qt::NoFocus);
        SongSession *s = &session;
        // Queued: the edit hides this banner, which must not happen inside
        // its own click.
        connect(
            fix, &QPushButton::clicked, this,
            [this, s] {
                for (const auto &session : m_sessions) {
                    if (session.get() == s) {
                        endUnterminatedNotes(*s);
                        return;
                    }
                }
            },
            Qt::QueuedConnection);
        row->addWidget(fix);
        session.view->setTopBanner(banner);
        session.noteEndBanner = banner;
    }
    if (auto *text =
            session.noteEndBanner->findChild<QLabel *>(QStringLiteral("noteEndBannerText"))) {
        text->setText(count == 1
                          ? tr("1 note has no end and will fail the ROM build.")
                          : tr("%1 notes have no end and will fail the ROM build.").arg(count));
    }
    if (auto *fix =
            session.noteEndBanner->findChild<QPushButton *>(QStringLiteral("noteEndButton"))) {
        const bool locked = session.doc.isLocked(); // a bundle tab is read-only
        fix->setEnabled(!locked);
        fix->setToolTip(locked ? tr("This song is read-only.")
                               : tr("Give each note an end: at the next note on the same key, "
                                    "otherwise at the end of the song, never past the loop end. "
                                    "Undoable."));
    }
    session.noteEndBanner->setVisible(count > 0);
}

void MainWindow::endUnterminatedNotes(SongSession &session)
{
    if (session.doc.isLocked())
        return;
    session.doc.endUnterminatedNotes();
}

void MainWindow::syncNoteEndAction()
{
    m_endNotesAction->setEnabled(m_active && !m_active->doc.isLocked() &&
                                 m_active->doc.unterminatedNoteCount() > 0);
}

void MainWindow::refreshBundleBanners()
{
    const bool open = m_project.isOpen();
    for (const auto &session : m_sessions) {
        if (!session->bundleImportButton)
            continue;
        session->bundleImportButton->setEnabled(open);
        session->bundleImportButton->setToolTip(
            open ? tr("Copy this song, its voicegroup and its samples into %1.")
                       .arg(QDir(m_project.root()).dirName())
                 : tr("Open a decomp project first"));
    }
}

void MainWindow::importBundle(SongSession &session)
{
    if (!session.bundle || !m_project.isOpen())
        return;
    QStringList players;
    for (const MusicPlayer &player : m_project.musicPlayers())
        players.append(player.name);
    BundleImportDialog dialog(session.root, m_project.root(), players, reservedSongNames(), this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    QString error;
    if (!applyBundleImport(dialog.plan(), &error, &session)) {
        QMessageBox::warning(this, tr("Import Song Bundle"), error);
        return;
    }
    // session may be gone by now (applyBundleImport closed its tab).
    QMessageBox::information(this, tr("Import Song Bundle"),
                             tr("The song was successfully imported and saved to the project!"));
}

bool MainWindow::applyBundleImport(const SongBundle::ImportPlan &plan, QString *error,
                                   SongSession *bundleTab)
{
    if (!m_project.isOpen() ||
        QDir(plan.projectRoot).absolutePath() != QDir(m_project.root()).absolutePath()) {
        if (error)
            *error = tr("The import was planned for a different project.");
        return false;
    }
    QStringList written;
    const bool ok = SongBundle::applyImportPlan(plan, error, &written);
    if (!ok && written.isEmpty())
        return false;
    // Whatever landed is part of the project now: new songs, voicegroups and
    // samples must show up (a half-applied import leaves them selectable).
    // A failed reload is the caller's to report (a plugin call must not
    // block on a dialog), and the import has not succeeded without it: the
    // project model would not contain the song.
    QString reloadError;
    if (!reloadProject(&reloadError)) {
        if (error) {
            *error = ok ? tr("The files were imported, but the project did not reload: %1")
                              .arg(reloadError)
                        : tr("%1 The project did not reload either: %2").arg(*error, reloadError);
        }
        return false;
    }
    if (!ok)
        return false;
    statusBar()->showMessage(
        tr("Imported %1 as %2 (voicegroup %3)")
            .arg(plan.manifest.label, plan.label, plan.voicegroup.projectSymbol),
        8000);
    // The imported song opens in its own editable tab, which replaces the
    // bundle tab it was imported from: two tabs for one song only confuse.
    // The bundle tab stays if the song did not open, so something is left.
    loadSongByLabel(plan.label, /*newTab=*/true);
    if (bundleTab && m_active && m_active != bundleTab && !m_active->bundle &&
        m_active->doc.label() == plan.label) {
        destroySession(bundleTab);
        persistOpenTabs();
    }
    return true;
}

bool MainWindow::importBundleFile(const QString &path, const SongBundle::ImportOptions &options,
                                  SongBundle::ImportPlan *applied, QString *error)
{
    if (!m_project.isOpen()) {
        *error = tr("no project is open");
        return false;
    }
    const QFileInfo info(path);
    if (!info.exists()) {
        *error = tr("%1 does not exist").arg(QDir::toNativeSeparators(path));
        return false;
    }
    if (!isBundlePath(path)) {
        *error = tr("%1 is not a song bundle (.porysong file or bundle folder)")
                     .arg(QDir::toNativeSeparators(path));
        return false;
    }
    // Like openBundle, but the temp extraction of a .porysong lives only
    // for this call.
    std::unique_ptr<QTemporaryDir> tempDir;
    QString root;
    if (!resolveBundleRoot(info, &tempDir, &root, error))
        return false;
    // makeImportPlan validates the root through SongBundle::readSong.
    // Never a name an open draft holds (it would collide at the draft's
    // commit): the plan picks the next free one, or refuses a given one.
    SongBundle::ImportOptions reservedOptions = options;
    reservedOptions.reserved = reservedSongNames();
    const SongBundle::ImportPlan plan =
        SongBundle::makeImportPlan(root, m_project.root(), reservedOptions);
    if (!plan.ok()) {
        *error = plan.refusals.join(QLatin1Char(' '));
        return false;
    }
    if (!applyBundleImport(plan, error))
        return false;
    if (applied)
        *applied = plan;
    return true;
}

void MainWindow::openBundleDialog()
{
    QSettings settings;
    const QString startDir =
        settings.value(QStringLiteral("lastBundleDir"), QDir::homePath()).toString();
    const QString path = QFileDialog::getOpenFileName(this, tr("Open Song Bundle"), startDir,
                                                      tr("Song bundles (*.porysong)"));
    if (path.isEmpty())
        return;
    settings.setValue(QStringLiteral("lastBundleDir"), QFileInfo(path).path());
    openBundle(path);
}

int MainWindow::openCommandLinePaths(const QStringList &arguments)
{
    int opened = 0;
    for (const QString &arg : arguments) {
        if (arg.startsWith(QLatin1Char('-')) || !isBundlePath(arg))
            continue;
        if (openBundle(arg))
            opened++;
    }
    return opened;
}

static QStringList droppedBundlePaths(const QMimeData *mime)
{
    QStringList paths;
    if (!mime || !mime->hasUrls())
        return paths;
    const QList<QUrl> urls = mime->urls();
    for (const QUrl &url : urls) {
        if (url.isLocalFile() && MainWindow::isBundlePath(url.toLocalFile()))
            paths << url.toLocalFile();
    }
    return paths;
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event)
{
    if (!droppedBundlePaths(event->mimeData()).isEmpty())
        event->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent *event)
{
    const QStringList paths = droppedBundlePaths(event->mimeData());
    if (paths.isEmpty())
        return;
    event->acceptProposedAction();
    // After the drop returns: a failure's message box must not run inside
    // the source application's drag.
    QTimer::singleShot(0, this, [this, paths] {
        for (const QString &path : paths)
            openBundle(path);
    });
}

void MainWindow::scheduleCpuProfile(int delayMs)
{
    if (!m_active)
        return;
    m_active->cpuProfileStale = true;
    // A job on the song as it was is wasted work now.
    if (m_cpuProfileSession == m_active) {
        m_cpuProfiler->cancel();
        m_cpuProfileSession = nullptr;
    }
    showCpuProfile(*m_active);
    if (!m_audioOk || !m_cpuProfileAction->isChecked())
        return;
    m_cpuProfileTimer->start(delayMs);
}

void MainWindow::startCpuProfile()
{
    SongSession *session = m_active;
    if (!session || !session->timeline || !m_audioOk || !m_cpuProfileAction->isChecked())
        return;
    if (!session->cpuProfileStale && session->cpuProfile)
        return;
    // The worker renders its own copy of the timeline (the session's is
    // replaced on every edit) and borrows the voicegroup, which
    // releaseCpuProfileJob guards; playback's settings, so it costs what
    // the CPU readout measures.
    m_cpuProfileSession = session;
    m_cpuProfiler->start(std::make_unique<MidiTimeline>(*session->timeline), session->voicegroup,
                         songSettingsFor(*session), ++m_cpuProfileGeneration);
    showCpuProfile(*session);
}

void MainWindow::releaseCpuProfileJob(SongSession &session)
{
    if (m_cpuProfileSession != &session)
        return;
    m_cpuProfiler->cancel();
    m_cpuProfileSession = nullptr;
    session.cpuProfileStale = true;
    if (&session == m_active)
        scheduleCpuProfile(kCpuProfileDebounceMs);
}

void MainWindow::showCpuProfile(SongSession &session)
{
    // "Profiling" while the shown profile is out of date and a new one is
    // on its way (scheduled or rendering): the active song, strip shown.
    const bool profiling = &session == m_active && session.cpuProfileStale && m_audioOk &&
                           m_cpuProfileAction->isChecked();
    session.view->setCpuProfile(session.cpuProfile, profiling);
}

void MainWindow::onDocumentChanged(SongSession &session)
{
    // Ahead of the audio gate: the warning is about the file, not playback.
    updateNoteEndBanner(session);
    if (&session == m_active)
        syncNoteEndAction();
    if (!m_audioOk)
        return;
    const bool active = &session == m_active;

    const SongCfg &cfg = session.doc.cfg();
    if (cfg.voicegroupArg != session.appliedVoicegroupArg) {
        // The -G switch (or its undo/redo) swaps the voicegroup. Unsaved
        // voice edits need no prompt: they live in the undo history, and
        // replayVoiceEdits restores them whenever their voicegroup is the
        // open one again.
        cleanupVgPreview();
        QString tried;
        if (LoadedVoiceGroup *vg = loadVoicegroupForSession(session, cfg, &tried)) {
            session.view->setVoicegroup(nullptr);
            if (active) {
                m_vgBrowser->setVoicegroup(nullptr);
                m_audio.updateVoicegroup(vg);
                disarmCpuPeak();
            }
            releaseCpuProfileJob(session);
            if (session.voicegroup)
                voicegroup_free(session.voicegroup);
            session.voicegroup = vg;
            openVoicegroupSource(session, cfg);
            replayVoiceEdits(session);
            // Normally a no-op rewrite: every edit applied to the draft's
            // voicegroup already synced its folder copy (onVoiceEdited),
            // and replay can't apply one the folder lacks. Kept as the one
            // place that re-asserts folder == source after replayVoiceEdits
            // (which changes the source without syncing) — it also retries
            // an earlier sync whose write failed — so later loads (a save's
            // reload, the next switch) read what the source holds.
            syncDraftVoicegroupFile(session);
            session.view->setVoicegroup(session.voicegroup);
            if (active)
                updateVoicegroupBrowser();
            session.appliedVoicegroupArg = cfg.voicegroupArg;
            // Replayed edits aren't in the disk file just loaded; audition
            // them through the preview shadow like any unsaved edit.
            if (session.vgSource && session.vgSource->dirty())
                reloadVoicegroupPreview(session, active ? m_vgBrowser->currentSlot() : 0);
        } else {
            statusBar()->showMessage(
                tr("Voicegroup not found (tried: %1) — keeping the previous one until save.")
                    .arg(tried),
                8000);
        }
    }
    if (cfg.masterVolume != session.appliedVolume || cfg.reverb != session.appliedReverb) {
        if (active && m_audio.songLoaded())
            m_audio.updateSettings(songSettingsFor(session));
        session.appliedVolume = cfg.masterVolume;
        session.appliedReverb = cfg.reverb;
    }

    auto timeline = session.doc.buildTimeline(m_audio.sampleRate());
    // The engine keeps the old timeline until its callback has let go of it
    // (the swap is applied there, without stopping the device).
    if (active && m_audio.songLoaded())
        m_audio.updateTimeline(timeline.get(), std::move(session.timeline));
    session.timeline = std::move(timeline);
    session.view->updateSong(session.timeline.get());
    updateTabTitle(session);
    // Every edit can move the cost (notes, voices, tempo, the cfg's -V/-R):
    // the profile follows once the edits pause.
    session.cpuProfileStale = true;
    if (active)
        scheduleCpuProfile(kCpuProfileDebounceMs);
    if (active) {
        // updateSong may have moved the selection off a track that emptied,
        // without a selectedTrackChanged.
        publishLiveTarget();
        // The timeline was rebuilt, track names may have changed, and the
        // voicegroup may have been swapped above.
        updatePolyPanelContext(&session);
        updateWindowTitle();
        // Keep the dock's voicegroup selector on the cfg even when no swap
        // ran (the arg's voicegroup wasn't found, or its change was undone).
        m_vgBrowser->setCurrentVoicegroupArg(cfg.voicegroupArg.isEmpty() ? QStringLiteral("_dummy")
                                                                         : cfg.voicegroupArg);
        // Program changes may have been added/removed; refresh the dock's
        // used-voice marks (no-op when the set is unchanged).
        m_vgBrowser->setUsedVoices(session.view->usedVoices());
        // Cfg may have changed from any source (Song Settings, undo/redo);
        // the toolbar spinbox mirrors it.
        syncMasterVolumeControl();
        // Tempo metas may have changed from any edit (lane, event list,
        // undo/redo); the spinbox and its warning follow the document.
        syncTempoControl();
    }
}

void MainWindow::saveSong()
{
    if (m_active)
        saveSession(*m_active);
}

bool MainWindow::saveSession(SongSession &session)
{
    if (session.doc.midPath().isEmpty() || session.bundle || m_saveInProgress)
        return false;
    const QScopedValueRollback<bool> saving(m_saveInProgress, true);

    // A draft's names before anything is written, the voicegroup below
    // included: one taken since the wizard would overwrite another song's
    // file or registration, and a Rename cancelled here must leave the
    // project exactly as it was (docs/draft-songs/PLAN.md step 4 item 5).
    if (session.draft && !resolveDraftNameConflicts(session))
        return false;

    // The voicegroup first: the document save below marks the undo stack
    // clean, and a failed voicegroup write must leave the session dirty so
    // the user can retry.
    // A draft's unwritten new voicegroup is not saved here: it reaches the
    // project with the commit (commitDraftVoicegroup), or never.
    const bool vgWasDirty =
        session.vgSource && session.vgSource->dirty() && !session.editsDraftVoicegroup();
    if (vgWasDirty) {
        QString error;
        // Golden Sun synth definitions this voicegroup references that only
        // exist in memory (minted by param edits) must land on disk first —
        // the saved file's symbols have to resolve. Only what the SAVED
        // state references is written; abandoned tweaks never persist.
        const QList<QPair<QString, VgSynthDesc>> newDefs = pendingSynthsReferencedBy(session);
        if (!newDefs.isEmpty()) {
            if (!VoicegroupSource::writeSynthDefinitions(session.root, newDefs, &error)) {
                QMessageBox::warning(this, tr("Save Voicegroup"), error);
                return false;
            }
            // The definitions are on disk now whatever the voicegroup save
            // below does; the catalog must rescan or a failed save would
            // leave them invisible to lookups, dedupe, and the dropdown.
            invalidateVgCatalog();
        }
        if (!session.vgSource->save(&error)) {
            QMessageBox::warning(this, tr("Save Voicegroup"), error);
            return false;
        }
        // Written definitions graduate from pending to on-disk only once the
        // voicegroup save landed: a failed save keeps them pending so synth
        // lookups still resolve them (the writer skips value-equal defs, so
        // the retry save stays a no-op for them).
        for (const auto &def : newDefs)
            m_pendingSynths.remove(def.first);
        cleanupVgPreview();
        // Invalidate before the reload below repopulates the browser: the
        // rebuilt catalog must include any synth definitions written above.
        invalidateVgCatalog();
        // Reload from the project: verifies the saved file parses and
        // replaces any preview-loaded state.
        const int slot = &session == m_active ? m_vgBrowser->currentSlot() : 0;
        QString tried;
        if (LoadedVoiceGroup *vg = loadVoicegroupForSession(session, session.doc.cfg(), &tried))
            swapVoicegroup(session, vg, slot);
        updateVgDockTitle();
        // Only a real write may refresh the stamp: recording the mtime on a
        // doc-only save would silently absorb another tab's voicegroup save
        // and defeat the staleness reload for good.
        session.vgFileTime = QFileInfo(session.vgSource->filePath()).lastModified();
        // Sibling tabs on this voicegroup can't wait for their next
        // activation: the ACTIVE tab never gets one, and a stale parse
        // there would revert this save on its own next voicegroup write.
        refreshSessionsAfterVgSave(session.vgSource->filePath(), &session);
    }

    QString error;
    if (session.draft) {
        // A draft's first save is its commit into the project; it reports
        // the result itself.
        if (!commitDraft(session, &error)) {
            // Every failure says why (a written .inc/.mid stays tracked for
            // the retry or a Discard's rollback).
            Q_ASSERT(!error.isEmpty());
            QMessageBox::warning(this, tr("Save Song"), error);
            return false;
        }
        return true;
    }
    if (!session.doc.save(&error)) {
        QMessageBox::warning(this, tr("Save Song"), error);
        return false;
    }
    if (session.songId >= 0)
        m_project.setSongCfg(session.songId, session.doc.cfg());
    statusBar()->showMessage(
        vgWasDirty ? tr("Saved %1 and %2").arg(session.doc.midPath(), session.vgSource->filePath())
                   : tr("Saved %1").arg(session.doc.midPath()),
        5000);
    updateTabTitle(session);
    if (&session == m_active)
        updateWindowTitle();
    return true;
}

void MainWindow::exportBundle()
{
    SongSession *session = m_active;
    if (!session || session->bundle)
        return;

    QSettings appSettings;
    const QString startDir =
        appSettings.value(QStringLiteral("lastBundleDir"), QFileInfo(session->doc.midPath()).path())
            .toString();
    QString path = QFileDialog::getSaveFileName(this, tr("Export Song Bundle"),
                                                startDir + QLatin1Char('/') + session->doc.label() +
                                                    QStringLiteral(".porysong"),
                                                tr("Song bundles (*.porysong)"));
    if (path.isEmpty())
        return;
    if (QFileInfo(path).suffix().isEmpty())
        path += QStringLiteral(".porysong");
    appSettings.setValue(QStringLiteral("lastBundleDir"), QFileInfo(path).path());

    // Like Export WAV, the bundle carries the song as it is in memory:
    // unsaved note, voice and synth edits included.
    int samples = 0;
    QString error;
    if (!exportBundleByLabel(session->doc.label(), path, &samples, &error)) {
        showListedWarning(this, tr("Export Song Bundle"), error);
        return;
    }
    statusBar()->showMessage(
        tr("Exported %1 (%n sample(s))", nullptr, samples).arg(QDir::toNativeSeparators(path)),
        8000);
}

bool MainWindow::exportBundleByLabel(const QString &label, const QString &path, int *samples,
                                     QString *error)
{
    if (!m_project.isOpen()) {
        *error = tr("no project is open");
        return false;
    }
    // The first match, like loadSongByLabel.
    const SongInfo *info = nullptr;
    for (const SongInfo &song : m_project.songs()) {
        if (song.label == label && song.isPlayable()) {
            info = &song;
            break;
        }
    }
    // An open tab exports as it is in memory (unsaved edits included, even
    // when a reload has since lost the song); any other song is read from
    // disk for the length of this call.
    const SongSession *open = sessionForLabel(label);
    if (!info && !open) {
        *error = tr("no song named %1 (with a .mid) in the project").arg(label);
        return false;
    }
    SongDocument diskDoc;
    VoicegroupSource diskVg;
    const SongDocument *doc = nullptr;
    const VoicegroupSource *vg = nullptr;
    if (open) {
        doc = &open->doc;
        vg = open->vgSource.get();
    } else {
        if (!diskDoc.load(*info, error) ||
            !diskVg.open(m_project.root(), info->cfg.voicegroupArg, error))
            return false;
        doc = &diskDoc;
        vg = &diskVg;
    }
    SongBundle::Exporter exporter(m_project.root(), *doc, vg);
    // A draft's hints are the names its commit would register (a reload
    // may list its leftover .mid as an unregistered song without them).
    if (open && open->draft)
        exporter.setRegistrationHints(open->draft->constant, open->draft->player);
    else if (info)
        exporter.setRegistrationHints(info->constant, info->player);
    exporter.setPendingSynths(m_pendingSynths);
    if (!exporter.exportTo(path, error))
        return false;
    if (samples)
        *samples = int(exporter.manifest().samples.size());
    return true;
}

void MainWindow::exportWav()
{
    SongSession *session = m_active;
    if (!session || !m_audio.songLoaded())
        return;
    const bool hasLoop = m_audio.timeline()->hasLoop();

    // Options: loop count + fadeout for looping songs, ring-out tail
    // otherwise (SPEC §7 — poryaaaa_render parity), with a live duration
    // preview. The timeline is rebuilt per rate change only for that
    // preview math; the real render builds its own below.
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Export WAV"));
    auto *form = new QFormLayout(&dialog);

    auto *rateBox = new QComboBox(&dialog);
    for (int rate : {32000, 44100, 48000})
        rateBox->addItem(tr("%1 Hz").arg(rate), rate);
    rateBox->setCurrentIndex(2);
    form->addRow(tr("Sample rate:"), rateBox);

    QSpinBox *loopCountBox = nullptr;
    QDoubleSpinBox *fadeoutBox = nullptr;
    QDoubleSpinBox *tailBox = nullptr;
    if (hasLoop) {
        loopCountBox = new QSpinBox(&dialog);
        loopCountBox->setRange(1, 99);
        loopCountBox->setValue(2);
        form->addRow(tr("Loop count:"), loopCountBox);
        fadeoutBox = new QDoubleSpinBox(&dialog);
        fadeoutBox->setRange(0.0, 60.0);
        fadeoutBox->setDecimals(1);
        fadeoutBox->setValue(5.0);
        fadeoutBox->setSuffix(tr(" s"));
        form->addRow(tr("Fadeout:"), fadeoutBox);
    } else {
        tailBox = new QDoubleSpinBox(&dialog);
        tailBox->setRange(0.0, 60.0);
        tailBox->setDecimals(1);
        tailBox->setValue(3.0);
        tailBox->setSuffix(tr(" s"));
        form->addRow(tr("Tail (no loop markers):"), tailBox);
    }

    auto *durationLabel = new QLabel(&dialog);
    form->addRow(tr("Duration:"), durationLabel);

    auto currentOptions = [&] {
        WavExportOptions opts;
        opts.sampleRate = rateBox->currentData().toInt();
        if (loopCountBox)
            opts.loopCount = loopCountBox->value();
        if (fadeoutBox)
            opts.fadeoutSeconds = fadeoutBox->value();
        if (tailBox)
            opts.tailSeconds = tailBox->value();
        return opts;
    };
    auto updateDuration = [&] {
        const WavExportOptions opts = currentOptions();
        // Loop/length sample positions scale exactly with the rate, so the
        // loaded timeline's positions can be rescaled for the preview
        // instead of rebuilding the timeline on every spin.
        const double scale = double(opts.sampleRate) / m_audio.timeline()->sampleRate;
        MidiTimeline scaled;
        scaled.lengthSamples = uint64_t(double(m_audio.timeline()->lengthSamples) * scale);
        if (hasLoop) {
            scaled.loopStartSample = uint64_t(double(m_audio.timeline()->loopStartSample) * scale);
            scaled.loopEndSample = uint64_t(double(m_audio.timeline()->loopEndSample) * scale);
        }
        const uint64_t total = wavExportTotals(scaled, opts).totalSamples;
        const int seconds = int(double(total) / opts.sampleRate + 0.5);
        durationLabel->setText(
            QStringLiteral("%1:%2").arg(seconds / 60).arg(seconds % 60, 2, 10, QLatin1Char('0')));
    };
    connect(rateBox, &QComboBox::currentIndexChanged, &dialog, updateDuration);
    if (loopCountBox)
        connect(loopCountBox, &QSpinBox::valueChanged, &dialog, updateDuration);
    if (fadeoutBox)
        connect(fadeoutBox, &QDoubleSpinBox::valueChanged, &dialog, updateDuration);
    if (tailBox)
        connect(tailBox, &QDoubleSpinBox::valueChanged, &dialog, updateDuration);
    updateDuration();

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form->addRow(buttons);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const WavExportOptions opts = currentOptions();

    QSettings appSettings;
    const QString startDir =
        appSettings
            .value(QStringLiteral("lastWavExportDir"), QFileInfo(session->doc.midPath()).path())
            .toString();
    const QString path = QFileDialog::getSaveFileName(
        this, tr("Export WAV"), startDir + QLatin1Char('/') + session->doc.label() + ".wav",
        tr("WAV files (*.wav)"));
    if (path.isEmpty())
        return;
    appSettings.setValue(QStringLiteral("lastWavExportDir"), QFileInfo(path).path());

    stopPlayback();

    QProgressDialog progress(tr("Rendering %1...").arg(session->doc.label()), tr("Cancel"), 0, 1000,
                             this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);

    // The render reads the same voicegroup the audio engine borrows (the
    // engine only reads it too), against a fresh timeline at the export
    // rate — so unsaved document and voice edits export as heard.
    auto timeline = session->doc.buildTimeline(double(opts.sampleRate));
    QString error;
    const bool ok = ::exportWav(
        path, *timeline, session->voicegroup, songSettingsFor(*session), opts,
        [&](double fraction) {
            progress.setValue(int(fraction * 1000));
            return !progress.wasCanceled();
        },
        &error);
    progress.setValue(1000);
    if (!ok) {
        if (!error.isEmpty())
            QMessageBox::warning(this, tr("Export WAV"), error);
        else
            statusBar()->showMessage(tr("Export cancelled."), 5000);
        return;
    }
    const uint64_t total = wavExportTotals(*timeline, opts).totalSamples;
    statusBar()->showMessage(tr("Exported %1 (%2 @ %3 Hz)")
                                 .arg(path, QStringLiteral("%1:%2")
                                                .arg(int(total / uint64_t(opts.sampleRate)) / 60)
                                                .arg(int(total / uint64_t(opts.sampleRate)) % 60, 2,
                                                     10, QLatin1Char('0')))
                                 .arg(opts.sampleRate),
                             8000);
}

#ifdef PORYDAW_SCRIPTING
bool MainWindow::renderActiveSongWav(const QString &path, const WavExportOptions &opts,
                                     double *seconds, QString *error)
{
    SongSession *session = m_active;
    if (!session || !m_audio.songLoaded()) {
        *error = tr("no song is loaded");
        return false;
    }
    stopPlayback();
    // Same path as Export WAV: a fresh timeline at the render rate, the
    // voicegroup the engine borrows, so unsaved edits render as heard.
    auto timeline = session->doc.buildTimeline(double(opts.sampleRate));
    if (!::exportWav(path, *timeline, session->voicegroup, songSettingsFor(*session), opts, nullptr,
                     error)) {
        if (error->isEmpty())
            *error = tr("the render was cancelled");
        return false;
    }
    *seconds = double(wavExportTotals(*timeline, opts).totalSamples) / double(opts.sampleRate);
    return true;
}
#endif

void MainWindow::openSongSettings()
{
    if (!m_active || m_active->bundle)
        return;
    SongDocument &doc = m_active->doc;
    SongSettingsDialog dialog(doc.cfg(), doc.label(), voicegroupChoices(*m_active), this);
    DocKeySig startKey;
    const std::optional<SongKey> key =
        doc.findKeySig(0, &startKey) ? std::optional<SongKey>(startKey.key) : std::nullopt;
    dialog.setSongKey(key, !doc.isLocked());
    if (dialog.exec() != QDialog::Accepted || !m_active || &m_active->doc != &doc)
        return;
    // One undo step for the dialog, the flags and the key together.
    doc.beginEditGroup(tr("song settings"));
    doc.setCfg(dialog.cfg());
    const std::optional<SongKey> chosen = dialog.songKey();
    if (!doc.isLocked() && chosen != key) {
        if (chosen)
            doc.setKey(0, *chosen);
        else
            doc.deleteKey(0);
    }
    doc.endEditGroup();
}

void MainWindow::openSettings()
{
    refreshDeviceStatus();
    m_settingsDialog->present();
}

// The Audio page's output device settings, applied: the device reopens
// with them (or, without an engine, they wait for the next launch).
void MainWindow::applyDeviceConfig()
{
    const AudioDeviceConfig wanted = m_settingsDialog->audioPage()->deviceConfig();
    if (!m_audioOk) {
        // No engine to reopen: the next launch tries the new settings.
        saveDeviceConfig(wanted);
        return;
    }
    // Already in effect (the page was just put back to it).
    if (wanted == m_audio.deviceConfig() && m_audio.deviceOpen())
        return;
    QString error;
    if (!m_audio.reopenDevice(wanted, &error) && error.isEmpty())
        error = tr("The audio output device could not be restarted.");
    // Only what took effect is kept: settings the device rejected put the
    // page back, so the next launch never opens with them.
    saveDeviceConfig(m_audio.deviceConfig());
    m_settingsDialog->audioPage()->setDeviceConfig(m_audio.deviceConfig());
    refreshDeviceStatus();
    statusBar()->showMessage(
        !error.isEmpty() ? error
        : !m_audio.deviceWarning().isEmpty()
            ? m_audio.deviceWarning()
            : tr("Audio device reopened (%1).")
                  .arg(m_audio.exclusiveMode() ? tr("exclusive mode") : tr("shared mode")),
        5000);
}

void MainWindow::saveDeviceConfig(const AudioDeviceConfig &config)
{
    if (!m_persistSession)
        return;
    QSettings settings;
    settings.setValue(kAudioPeriodMsKey, config.periodMs);
    settings.setValue(kAudioExclusiveKey, config.exclusive);
}

// What the output device actually opened with, on the Audio page, and what
// MIDI's Auto recording offset stands for on it, so a manual offset can be
// judged against it.
void MainWindow::refreshDeviceStatus()
{
    if (!m_settingsDialog)
        return;
    const double rate = m_audio.sampleRate();
    QString status;
    if (!m_audioOk) {
        status = tr("No audio device.");
    } else if (!m_audio.deviceOpen()) {
        status = tr("No audio device: reopening it failed, so playback is silent. Choose "
                    "another setting to try again.");
    } else {
        const double bufferedMs =
            rate > 0 ? double(m_audio.outputLatencySamples()) * 1000.0 / rate : 0.0;
        status = tr("Now: %1%2, %3 Hz, %4 × %5 frames (about %6 ms buffered).")
                     .arg(m_audio.backendName())
                     .arg(m_audio.exclusiveMode() ? tr(" exclusive") : QString())
                     .arg(int(rate))
                     .arg(m_audio.periodCount())
                     .arg(m_audio.periodSizeFrames())
                     .arg(bufferedMs, 0, 'f', bufferedMs < 10.0 ? 1 : 0);
        if (qEnvironmentVariableIsSet("PORYDAW_AUDIO_PERIOD_MS"))
            status += QLatin1Char(' ') +
                      tr("PORYDAW_AUDIO_PERIOD_MS is set and overrides the buffer size.");
    }
    m_settingsDialog->audioPage()->setDeviceStatus(status,
                                                   m_audioOk ? m_audio.deviceWarning() : QString());
    m_settingsDialog->midiPage()->setAutoLatencyMs(
        m_audioOk ? int(std::llround(double(m_audio.recordingAutoLatencySamples()) * 1000.0 / rate))
                  : -1);
}

// The settings were read at construction, before a harness turned
// m_persistSession off. One that runs against the user's own QSettings
// (--selftest; the rest redirect them to a temp dir) starts from the
// metronome defaults instead, so the user's click and count-in don't change
// what it hears. Nothing is written back: m_persistSession is off.
void MainWindow::useDefaultMetronomeSettings()
{
    // The output device too: the user's exclusive mode or tiny buffer
    // mustn't decide whether the selftest plays cleanly.
    m_settingsDialog->audioPage()->setDeviceConfig(AudioDeviceConfig());
    m_deviceApplyTimer->stop();
    applyDeviceConfig(); // now, before the selftest plays
    m_metronomeAction->setChecked(false);
    m_settingsDialog->audioPage()->setMetronomeVolume(AudioSettingsPage::kMetronomeVolumeDefault);
    m_settingsDialog->audioPage()->setCountInBars(AudioSettingsPage::kCountInBarsDefault);
}

// The Settings window is built once and kept; each page applies as it
// changes, so this is where those changes land and persist.
void MainWindow::buildSettingsDialog()
{
    int outputLevel = AudioSettingsPage::kOutputLevelDefault;
    {
        QSettings settings;
        outputLevel = std::clamp(settings.value(kOutputLevelKey, outputLevel).toInt(), 0,
                                 AudioSettingsPage::kOutputLevelMax);
    }
    m_audio.setOutputGain(float(outputLevel) / 100.0f);
    QWidget *pluginsPage = nullptr;
#ifdef PORYDAW_SCRIPTING
    pluginsPage = new scripting::PluginsPage(*m_scriptHost);
#endif
    m_settingsDialog = std::make_unique<SettingsDialog>(
        *m_themeController, outputLevel, m_engineSettings,
        m_themeSettings->value(kSystemFontKey, false).toBool(), *m_midiInput, pluginsPage, this);
    {
        const int volume =
            std::clamp(QSettings()
                           .value(kMetronomeVolumeKey, AudioSettingsPage::kMetronomeVolumeDefault)
                           .toInt(),
                       0, 100);
        m_audio.setMetronomeVolume(float(volume) / 100.0f);
        m_settingsDialog->audioPage()->setMetronomeVolume(volume);
    }
    m_countInBars = std::clamp(
        QSettings().value(kCountInBarsKey, AudioSettingsPage::kCountInBarsDefault).toInt(), 0,
        AudioSettingsPage::kCountInBarsMax);
    m_settingsDialog->audioPage()->setCountInBars(m_countInBars);
    m_cpuBudgetCycles = loadCpuBudgetCycles();
    m_settingsDialog->audioPage()->setCpuBudget(m_cpuBudgetCycles);
    m_chordAudition =
        QSettings().value(kChordAuditionKey, AudioSettingsPage::kChordAuditionDefault).toBool();
    m_settingsDialog->audioPage()->setChordAudition(m_chordAudition);
    for (const auto &session : m_sessions)
        session->view->setChordAuditionEnabled(m_chordAudition);
    for (const auto &session : m_sessions)
        session->view->setCpuBudgetCycles(m_cpuBudgetCycles);
    {
        // Before init (the caller opens the device after this): the device
        // first opens with the user's buffering.
        QSettings settings;
        AudioDeviceConfig device;
        device.periodMs = std::clamp(settings.value(kAudioPeriodMsKey, 0).toInt(), 0, 500);
        device.exclusive = settings.value(kAudioExclusiveKey, false).toBool();
        m_audio.setDeviceConfig(device);
        m_settingsDialog->audioPage()->setDeviceConfig(device);
    }
    // Reopening the device is a brief gap in the sound, so a combo scrolled
    // through by wheel or arrow keys reopens once, where it comes to rest.
    m_deviceApplyTimer = new QTimer(this);
    m_deviceApplyTimer->setSingleShot(true);
    m_deviceApplyTimer->setInterval(200);
    connect(m_deviceApplyTimer, &QTimer::timeout, this, &MainWindow::applyDeviceConfig);
    connect(m_settingsDialog->audioPage(), &AudioSettingsPage::deviceConfigChanged,
            m_deviceApplyTimer, qOverload<>(&QTimer::start));
    connect(m_settingsDialog->audioPage(), &AudioSettingsPage::countInBarsChanged, this,
            [this](int bars) {
                m_countInBars = bars;
                if (m_persistSession)
                    QSettings().setValue(kCountInBarsKey, bars);
            });
    connect(m_settingsDialog->audioPage(), &AudioSettingsPage::chordAuditionChanged, this,
            [this](bool on) {
                m_chordAudition = on;
                if (m_persistSession)
                    QSettings().setValue(kChordAuditionKey, on);
                for (const auto &session : m_sessions)
                    session->view->setChordAuditionEnabled(on);
            });
    // Only the readout's colour depends on it: the next status tick
    // recolours it.
    connect(m_settingsDialog->audioPage(), &AudioSettingsPage::cpuBudgetChanged, this,
            [this](int cycles) {
                m_cpuBudgetCycles = cycles;
                if (m_persistSession)
                    QSettings().setValue(kCpuBudgetKey, cycles);
                // The profile strip's colours too (a repaint, no recompute).
                for (const auto &session : m_sessions)
                    session->view->setCpuBudgetCycles(cycles);
            });
    connect(m_settingsDialog->audioPage(), &AudioSettingsPage::metronomeVolumeChanged, this,
            [this](int percent) {
                m_audio.setMetronomeVolume(float(percent) / 100.0f);
                if (m_persistSession)
                    QSettings().setValue(kMetronomeVolumeKey, percent);
            });
    connect(m_settingsDialog.get(), &SettingsDialog::outputLevelChanged, this, [this](int percent) {
        m_audio.setOutputGain(float(percent) / 100.0f);
        if (m_persistSession)
            QSettings().setValue(kOutputLevelKey, percent);
    });
    // Applying engine settings stops and restarts the audio device (and
    // drops any sounding audition), so a held spinbox arrow or wheel must
    // coalesce into one restart once the knob comes to rest. Persisting is
    // cheap and stays immediate.
    m_engineApplyTimer = new QTimer(this);
    m_engineApplyTimer->setSingleShot(true);
    m_engineApplyTimer->setInterval(200);
    connect(m_engineApplyTimer, &QTimer::timeout, this, [this] {
        if (m_audioOk && m_active && m_audio.songLoaded())
            m_audio.updateSettings(songSettingsFor(*m_active));
        // A chord marker's audition fits the new polyphony (M11).
        for (const auto &session : m_sessions)
            session->view->setChordAuditionMaxNotes(m_engineSettings.maxPcmChannels);
        disarmCpuPeak(); // the engine cleared its peak on a rate or mixer change
        // The mix rate, polyphony and mixer are the profile's too.
        for (const auto &session : m_sessions)
            session->cpuProfileStale = true;
        scheduleCpuProfile(0);
#ifdef PORYDAW_SCRIPTING
        // Once settled (whoever changed them: the page or a script), so a
        // script's own setEngine never re-enters it mid-call.
        m_scriptHost->emitEventAll(QStringLiteral("audio.engine"),
                                   scripting::engineSettingsMap(m_engineSettings));
#endif
    });
    connect(m_settingsDialog.get(), &SettingsDialog::engineSettingsChanged, this,
            [this](const EngineSettings &settings) {
                m_engineSettings = settings;
                m_engineSettings.save();
                m_engineApplyTimer->start();
            });
    connect(m_settingsDialog.get(), &SettingsDialog::useSystemFontChanged, this, [this](bool on) {
        QSettings settings;
        settings.setValue(kSystemFontKey, on);
        // Never a theme reapply: repolishing the stylesheet is unsafe while
        // playback is painting on Windows.
        typography::applyUseSystemFont(on);
        refreshDerivedFonts();
    });
}

SongSettings MainWindow::songSettingsFor(const SongSession &session) const
{
    const SongCfg &cfg = session.doc.cfg();
    SongSettings settings;
    settings.songVolume = uint8_t(cfg.masterVolume);
    settings.reverb = uint8_t(cfg.reverb >= 0 ? cfg.reverb : SongCfg::kDefaultReverb);
    settings.maxPcmChannels = uint8_t(m_engineSettings.maxPcmChannels);
    settings.trackBudget = uint8_t(session.doc.trackBudget());
    settings.pcmMixRate = m_engineSettings.pcmMixRate;
    settings.hqMixer = m_engineSettings.hqMixer;
    return settings;
}

void MainWindow::newSong()
{
    if (!m_project.isOpen())
        return;
    NewSongWizard wizard(&m_project, vgCatalog(m_project.root()).groupArgs, reservedSongNames(),
                         this);
    if (wizard.exec() != QDialog::Accepted)
        return;
    createSongFromWizard(wizard, /*imported=*/false);
}

void MainWindow::importMidi()
{
    if (!m_project.isOpen())
        return;
    QSettings settings;
    const QString startDir =
        settings.value(QStringLiteral("lastImportDir"), QDir::homePath()).toString();
    const QString path = QFileDialog::getOpenFileName(this, tr("Import MIDI"), startDir,
                                                      tr("MIDI files (*.mid *.midi)"));
    if (path.isEmpty())
        return;
    settings.setValue(QStringLiteral("lastImportDir"), QFileInfo(path).path());

    SmfFile smf;
    QString error;
    if (!SmfFile::readFile(path, &smf, &error)) {
        QMessageBox::warning(this, tr("Import MIDI"), error);
        return;
    }
    NewSongWizard wizard(&m_project, std::move(smf), path, vgCatalog(m_project.root()).groupArgs,
                         reservedSongNames(), this);
    if (wizard.exec() != QDialog::Accepted)
        return;
    createSongFromWizard(wizard, /*imported=*/true);
}

void MainWindow::importSample()
{
    importSampleForSlot(-1);
}

void MainWindow::importSampleForSlot(int slot)
{
    // A bundle tab's voices can't take the new sample (slot >= 0 is the
    // dock's "New sample…"); Tools → Import Sample stays project-scoped.
    if (!m_project.isOpen() || (slot >= 0 && m_active && m_active->bundle))
        return;
    // Refuse before the file dialog: a legacy-aif or unwired project can't
    // take samples no matter which file is picked.
    const SampleFormatProbe probe = SampleRegistrar::probeSampleFormat(m_project.root());
    if (!probe.ok()) {
        QMessageBox::warning(this, tr("Import Sample"), probe.refusal);
        return;
    }
    QSettings settings;
    const QString startDir =
        settings.value(QStringLiteral("lastSampleDir"), QDir::homePath()).toString();
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Import Sample"), startDir,
        tr("Audio files (*.wav *.aif *.aiff *.mp3 *.flac *.ogg *.sf2);;"
           "All files (*)"));
    if (path.isEmpty())
        return;
    settings.setValue(QStringLiteral("lastSampleDir"), QFileInfo(path).path());

    QFile sourceFile(path);
    if (!sourceFile.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, tr("Import Sample"), tr("Cannot read %1.").arg(path));
        return;
    }
    const QByteArray sourceBytes = sourceFile.readAll();
    sourceFile.close();

    ImportedSample sample;
    QString error;
    // Decode choices beyond the source bytes, recorded in the provenance
    // sidecar so "Edit sample…" can re-decode identically.
    bool leftOnly = false;
    int sf2Zone = -1;
    if (sf2Magic(sourceBytes)) {
        // SoundFonts hold many samples: pick a zone first (FORMATS.md §5);
        // the chosen zone then rides the ordinary editor pipeline.
        Sf2File font;
        if (!readSf2Bytes(sourceBytes, path, &font, &error)) {
            QMessageBox::warning(this, tr("Import Sample"),
                                 tr("%1: %2").arg(QFileInfo(path).fileName(), error));
            return;
        }
        Sf2ZonePicker picker(font, this);
        if (picker.exec() != QDialog::Accepted)
            return;
        if (!extractSf2Zone(font, picker.selectedZone(), &sample, &error)) {
            QMessageBox::warning(this, tr("Import Sample"),
                                 tr("%1: %2").arg(QFileInfo(path).fileName(), error));
            return;
        }
        sf2Zone = picker.selectedZone();
    } else {
        if (!importAudioBytes(sourceBytes, path, &sample, &error)) {
            QMessageBox::warning(this, tr("Import Sample"),
                                 tr("%1: %2").arg(QFileInfo(path).fileName(), error));
            return;
        }
        if (sample.phaseCancelStereo &&
            QMessageBox::question(this, tr("Import Sample"),
                                  tr("The left and right channels of %1 are "
                                     "phase-cancelling — the mono mix may sound hollow.\n\n"
                                     "Import the left channel only instead?")
                                      .arg(QFileInfo(path).fileName())) == QMessageBox::Yes) {
            if (!importAudioBytes(sourceBytes, path, &sample, &error, true)) {
                QMessageBox::warning(this, tr("Import Sample"),
                                     tr("%1: %2").arg(QFileInfo(path).fileName(), error));
                return;
            }
            leftOnly = true;
        }
    }

    const QString root = m_project.root();
    const QStringList symbols = vgCatalog(m_project.root()).directSound;
    // Browser-initiated: audition with the destination voice's envelope
    // when that slot already holds a DirectSound-family voice.
    AuditionSlots::Adsr destAdsr;
    bool hasDestAdsr = false;
    if (slot >= 0 && m_active && m_active->vgSource) {
        const VgVoice *dest = m_active->vgSource->voiceAt(slot);
        if (dest && !vgMacroIsCgb(dest->macro)) {
            destAdsr = {uint8_t(dest->attack), uint8_t(dest->decay), uint8_t(dest->sustain),
                        uint8_t(dest->release)};
            hasDestAdsr = true;
        }
    }
    SampleEditorDialog dialog(
        std::move(sample),
        [root, symbols](const QString &name, QString *validationError) {
            return SampleRegistrar::validateSampleName(root, name, symbols, validationError);
        },
        m_audioOk ? &m_audio : nullptr, hasDestAdsr ? &destAdsr : nullptr, this);
    if (dialog.exec() != QDialog::Accepted)
        return;

    // Write-through commit (not undoable, like song registration): the
    // rendered .wav (FORMATS.md §1) plus its direct_sound_data.inc block.
    if (!SampleRegistrar::registerSample(root, dialog.sampleName(), dialog.wavBytes(), &error)) {
        QMessageBox::warning(this, tr("Import Sample"), error);
        return;
    }
    // Provenance sidecar (PLAN.md §3): source identity + the edit params, so
    // "Edit sample…" reopens from the hi-res source. Auxiliary — a failed
    // write never fails the commit that just landed.
    SampleSidecar sidecar;
    sidecar.sourcePath = QFileInfo(path).absoluteFilePath();
    sidecar.sourceSha256 = SampleRegistrar::sourceHashHex(sourceBytes);
    sidecar.leftOnly = leftOnly;
    sidecar.sf2Zone = sf2Zone;
    sidecar.params = dialog.document()->params();
    QString sidecarError;
    if (!SampleRegistrar::writeSampleSidecar(root, dialog.sampleName(), sidecar, &sidecarError))
        statusBar()->showMessage(
            tr("Sample imported, but saving its edit history failed: %1").arg(sidecarError), 8000);
    invalidateVgCatalog();
    updateVoicegroupBrowser();

    // Browser-initiated: point the requesting slot's voice at the new sample
    // via the session undo stack — the file creation above is write-through,
    // but the voice assignment stays undoable (PLAN.md §3).
    if (slot >= 0 && m_active && m_active->vgSource) {
        // A DirectSound-family slot keeps its voice and only swaps the
        // sample: the dialog auditioned with that voice's envelope, so
        // replacing its ADSR (or key/pan/macro variant) would commit
        // something other than what was heard.
        const VgVoice *dest = m_active->vgSource->voiceAt(slot);
        // (A compressed voice doesn't qualify: the import is a plain sample.)
        const bool keepDest =
            dest && vgMacroIsDirectSound(dest->macro) && !vgMacroIsCompressed(dest->macro);
        VgVoice voice;
        if (keepDest) {
            voice = *dest;
        } else {
            voice.macro = VgMacro::DirectSound;
            voice.key = 60;
            voice.pan = 0;
            const VgAdsr adsr =
                vgDefaultAdsr(vgCatalog(m_project.root()).typicalAdsr, voice.macro,
                              QStringLiteral("DirectSoundWaveData_") + dialog.sampleName());
            voice.attack = adsr.attack;
            voice.decay = adsr.decay;
            voice.sustain = adsr.sustain;
            voice.release = adsr.release;
        }
        voice.symbol = QStringLiteral("DirectSoundWaveData_") + dialog.sampleName();
        onVoiceEditRequested(slot, voice, true);
        m_vgBrowser->revealSlot(slot);
    }
    statusBar()->showMessage(tr("Imported %1 — DirectSoundWaveData_%1 is now available to "
                                "voicegroups")
                                 .arg(dialog.sampleName()),
                             8000);
}

void MainWindow::editSampleForSlot(int slot)
{
    if (!m_project.isOpen() || !m_active || !m_active->vgSource || m_active->bundle)
        return;
    const QString prefix = QStringLiteral("DirectSoundWaveData_");
    const VgVoice *voice = m_active->vgSource->voiceAt(slot);
    if (!voice || !voice->symbol.startsWith(prefix)) {
        QMessageBox::warning(this, tr("Edit Sample"),
                             tr("This voice does not reference a DirectSound sample."));
        return;
    }
    const QString name = voice->symbol.mid(prefix.size());
    const QString root = m_project.root();
    const SampleFormatProbe probe = SampleRegistrar::probeSampleFormat(root);
    if (!probe.ok()) {
        QMessageBox::warning(this, tr("Edit Sample"), probe.refusal);
        return;
    }
    const QString wavPath = probe.samplesDir + QStringLiteral("/%1.wav").arg(name);
    if (!QFile::exists(wavPath)) {
        QMessageBox::warning(this, tr("Edit Sample"),
                             tr("%1.wav does not exist in sound/direct_sound_samples — only "
                                "samples with a .wav source can be edited here.")
                                 .arg(name));
        return;
    }

    // Provenance: reopen from the sidecar's hi-res source while it still
    // checks out; otherwise the committed 8-bit .wav (the project is
    // canonical without the sidecar — still crop/loop-editable).
    ImportedSample sample;
    SampleSidecar sidecar;
    bool fromSource = false; // decoding the original hi-res source
    bool haveParams = false; // sidecar params apply to that source
    QString error;
    if (SampleRegistrar::readSampleSidecar(root, name, &sidecar)) {
        const auto decodeSource = [&](const QByteArray &bytes, ImportedSample *out, QString *err) {
            if (sidecar.sf2Zone >= 0) {
                Sf2File font;
                return readSf2Bytes(bytes, sidecar.sourcePath, &font, err) &&
                       extractSf2Zone(font, sidecar.sf2Zone, out, err);
            }
            return importAudioBytes(bytes, sidecar.sourcePath, out, err, sidecar.leftOnly);
        };
        QFile sourceFile(sidecar.sourcePath);
        QByteArray sourceBytes;
        if (sourceFile.open(QIODevice::ReadOnly))
            sourceBytes = sourceFile.readAll();
        if (sourceBytes.isEmpty()) {
            QMessageBox::information(this, tr("Edit Sample"),
                                     tr("The original source (%1) is no longer readable; editing "
                                        "the committed 8-bit sample instead.")
                                         .arg(sidecar.sourcePath));
        } else if (SampleRegistrar::sourceHashHex(sourceBytes) != sidecar.sourceSha256) {
            const QMessageBox::StandardButton pick =
                QMessageBox::question(this, tr("Edit Sample"),
                                      tr("%1 has changed since this sample was created, so the "
                                         "saved edit settings no longer apply to it.\n\n"
                                         "Re-import the changed file with fresh settings? "
                                         "(\"No\" edits the committed 8-bit sample instead.)")
                                          .arg(sidecar.sourcePath),
                                      QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel);
            if (pick == QMessageBox::Cancel)
                return;
            if (pick == QMessageBox::Yes) {
                if (!decodeSource(sourceBytes, &sample, &error)) {
                    QMessageBox::warning(this, tr("Edit Sample"),
                                         tr("%1: %2").arg(sidecar.sourcePath, error));
                    return;
                }
                sidecar.sourceSha256 = SampleRegistrar::sourceHashHex(sourceBytes);
                fromSource = true;
            }
        } else if (decodeSource(sourceBytes, &sample, &error)) {
            fromSource = true;
            haveParams = true;
        } else {
            QMessageBox::information(this, tr("Edit Sample"),
                                     tr("The original source (%1) no longer decodes (%2); editing "
                                        "the committed 8-bit sample instead.")
                                         .arg(sidecar.sourcePath, error));
        }
    }
    if (!fromSource) {
        QFile wavFile(wavPath);
        if (!wavFile.open(QIODevice::ReadOnly) ||
            !importAudioBytes(wavFile.readAll(), wavPath, &sample, &error)) {
            QMessageBox::warning(this, tr("Edit Sample"), tr("%1: %2").arg(wavPath, error));
            return;
        }
    }

    AuditionSlots::Adsr destAdsr;
    bool hasDestAdsr = false;
    if (!vgMacroIsCgb(voice->macro)) {
        destAdsr = {uint8_t(voice->attack), uint8_t(voice->decay), uint8_t(voice->sustain),
                    uint8_t(voice->release)};
        hasDestAdsr = true;
    }
    SampleEditorDialog dialog(
        std::move(sample),
        [name](const QString &candidate, QString *validationError) {
            if (candidate == name)
                return true;
            if (validationError)
                *validationError = tr("the sample keeps its registered name (%1).").arg(name);
            return false;
        },
        m_audioOk ? &m_audio : nullptr, hasDestAdsr ? &destAdsr : nullptr, this);
    dialog.setEditTarget(name);
    if (haveParams)
        dialog.applyParamsExternal(sidecar.params);
    if (dialog.exec() != QDialog::Accepted)
        return;

    // Write-through commit: overwrite the .wav in place; the registration
    // block already exists and stays untouched.
    if (!SampleRegistrar::updateSample(root, name, dialog.wavBytes(), &error)) {
        QMessageBox::warning(this, tr("Edit Sample"), error);
        return;
    }
    if (fromSource) {
        sidecar.params = dialog.document()->params();
        QString sidecarError;
        if (!SampleRegistrar::writeSampleSidecar(root, name, sidecar, &sidecarError))
            statusBar()->showMessage(
                tr("Sample saved, but saving its edit history failed: %1").arg(sidecarError), 8000);
    } else {
        // The session came from the committed bytes, which were just
        // replaced — a stale sidecar would misdescribe them on the next
        // reopen (the committed .wav is its own provenance now).
        SampleRegistrar::removeSampleSidecar(root, name);
    }
    invalidateVgCatalog();
    updateVoicegroupBrowser();
    // The loaded voicegroup decoded the old .wav at load time; reload so the
    // edit is audible without reopening the song.
    if (m_active && m_active->vgSource)
        reloadVoicegroupPreview(*m_active, slot);
    statusBar()->showMessage(tr("Saved %1 — the ROM's .bin recompiles on the next build").arg(name),
                             8000);
}

void MainWindow::createSongFromWizard(const NewSongWizard &wizard, bool imported)
{
    QString error;
    const QString label = wizard.label();
    if (!openDraftSong(wizard.songFile(), label, wizard.constant(), wizard.player(), wizard.cfg(),
                       wizard.newVoicegroupName(), &error)) {
        QMessageBox::warning(this, imported ? tr("Import MIDI") : tr("New Song"), error);
        return;
    }
    statusBar()->showMessage(
        imported ? tr("Imported %1 as a draft — Save to add it to the project.").arg(label)
                 : tr("Created %1 as a draft — Save to add it to the project.").arg(label),
        8000);
}

bool MainWindow::openDraftSong(const SmfFile &smf, const QString &label, const QString &constant,
                               const QString &player, const SongCfg &cfg,
                               const QString &newVoicegroup, QString *error)
{
    if (!m_audioOk || !m_project.isOpen()) {
        *error = tr("No project is open.");
        return false;
    }
    // Two tabs under one label would commit over each other's .mid (and the
    // second commit would find the label already registered). The wizard
    // already rejects open tabs' labels (reservedSongNames); this is the
    // last line of defense for other callers.
    if (sessionForLabel(label)) {
        *error = tr("A song named %1 is already open in another tab. Save or close it first, "
                    "or choose a different name.")
                     .arg(label);
        return false;
    }
    // The song as the project will know it once committed: the same .mid
    // path and cfg the write-through path wrote, with no flags line yet
    // (so the first save writes one) and no song ID.
    SongInfo song;
    song.label = label;
    song.constant = constant;
    song.player = player;
    song.midPath = SongRegistry::midPathFor(m_project.root(), label);
    song.hasMid = true;
    song.hasCfg = false;
    song.registered = false;
    song.cfg = cfg;

    auto draft = std::make_unique<SongDraft>();
    draft->constant = constant;
    draft->player = player;
    draft->newVoicegroup = newVoicegroup;
    if (!newVoicegroup.isEmpty()) {
        // The new voicegroup exactly as createVoicegroup would write it, in
        // memory; the loader reads it from the draft's own folder.
        draft->voicegroupBytes = VoicegroupSource::renderNewVoicegroup(
            m_project.root(), newVoicegroup, QString(), QString(), error);
        if (draft->voicegroupBytes.isEmpty())
            return false;
        draft->voicegroupTarget =
            VoicegroupSource::newVoicegroupPath(m_project.root(), newVoicegroup);
        if (!createDraftFolder(*draft, error))
            return false;
        QFile out(draft->folderFile(newVoicegroup));
        if (!out.open(QIODevice::WriteOnly) ||
            out.write(draft->voicegroupBytes) != draft->voicegroupBytes.size()) {
            *error = tr("Cannot write the draft's voicegroup to %1.")
                         .arg(QDir::toNativeSeparators(out.fileName()));
            return false; // the draft's destructor removes its folder
        }
    }

    cleanupVgPreview();
    QApplication::setOverrideCursor(Qt::WaitCursor);
    SongSession *session = populateSession(
        nullptr, song, std::move(draft),
        [&smf, &song](SongDocument &doc, QString *err) { return doc.loadDraft(smf, song, err); },
        error);
    QApplication::restoreOverrideCursor();
    if (!session)
        return false;
    updateTransportActions();
    return true;
}

namespace {
// Whether doc's undo history (macros included) holds a voice edit on the
// voicegroup loaded as loadName.
bool historyEditsVoicegroup(SongDocument &doc, const QString &loadName)
{
    const std::function<bool(const QUndoCommand *)> edits = [&](const QUndoCommand *cmd) {
        if (cmd->id() == kVoiceEditCommandId)
            return static_cast<const VoiceEditCommand *>(cmd)->loadName() == loadName;
        for (int c = 0; c < cmd->childCount(); c++) {
            if (edits(cmd->child(c)))
                return true;
        }
        return false;
    };
    const QUndoStack *stack = doc.undoStack();
    for (int i = 0; i < stack->count(); i++) {
        if (edits(stack->command(i)))
            return true;
    }
    return false;
}
} // namespace

bool MainWindow::commitDraft(SongSession &session, QString *error)
{
    SongDraft *draft = session.draft.get();
    if (!draft)
        return true;
    // The names were settled by saveSession's resolveDraftNameConflicts,
    // before its dirty-voicegroup save: nothing since writes a name.
    const QString root = m_project.root();
    const QString label = session.doc.label();

    // Edited while a draft (unsaved edits on its source, or voice edits in
    // the history — a retry after it was written): the status message
    // needn't send the user to configure it.
    const bool voicegroupEdited = !draft->newVoicegroup.isEmpty() &&
                                  ((session.editsDraftVoicegroup() && session.vgSource->dirty()) ||
                                   historyEditsVoicegroup(session.doc, draft->newVoicegroup));
    // The new voicegroup before the .mid: the song's -G names it.
    if (!commitDraftVoicegroup(session, error))
        return false;
    // Written by this commit or an earlier attempt's (empty when the draft
    // has none, or abandoned it): the status message points the user at it.
    const QString createdVoicegroup = draft->voicegroupWritten ? draft->newVoicegroup : QString();

    // The .mid and, since the document has no flags line yet, the song's
    // midi.cfg/songs.mk flags. Rewriting both on a retry is harmless.
    const bool midExisted = QFileInfo::exists(session.doc.midPath());
    if (!session.doc.save(error)) {
        if (!midExisted && QFileInfo::exists(session.doc.midPath()))
            draft->wroteMidPath = session.doc.midPath();
        return false;
    }

    int songId = -1;
    if (!SongRegistry::registerSong(root, label, draft->constant, draft->player, error, &songId)) {
        // Keep the chosen constant/player so Register Song can retry later;
        // the song shows a badge in the browser until then. The song itself
        // is on disk, so the draft is committed regardless.
        SongRegistry::saveRegistrationMeta(root, label, draft->constant, draft->player);
        QMessageBox::warning(this, tr("Save Song"),
                             tr("Wrote %1, but registering it failed: %2\n"
                                "Use File → Register Song to retry.")
                                 .arg(session.doc.midPath(), *error));
        error->clear();
    } else {
        SongRegistry::clearRegistrationMeta(root, label);
        // From the registration itself: the reload below re-resolves it by
        // label (ids may shift), but a failed reload must not leave the
        // committed song without one.
        session.songId = songId;
        QString message = tr("Created and registered %1 as %2 (song ID %3)")
                              .arg(label, draft->constant)
                              .arg(songId);
        if (!createdVoicegroup.isEmpty() && !voicegroupEdited)
            message += tr(" — configure its new voicegroup in the Voicegroup dock");
        statusBar()->showMessage(message, 8000);
    }

    // Plugins' song storage, held in memory while a draft, lands under the
    // final label (the names were settled before any write).
    flushDraftPluginStore(session);
    // An ordinary project song from here: the reload's refreshSessionSongIds
    // finds it by label, and the tab is persisted like any other.
    session.draft.reset();
    reloadProjectOrWarn();
    persistOpenTabs();
    refreshRegisterAction();
    refreshSessionIdentity(session);
    if (&session == m_active)
        m_songList->setCurrentSong(session.songId);
    return true;
}

namespace {
// A project file as the draft dialogs show it: relative to the root, native
// separators.
QString displayPath(const QString &root, const QString &path)
{
    return QDir::toNativeSeparators(QDir(root).relativeFilePath(path));
}
} // namespace

bool MainWindow::resolveDraftNameConflicts(SongSession &session)
{
    SongDraft *draft = session.draft.get();
    const QString root = m_project.root();
    const ReservedSongNames reserved = reservedSongNames(&session);
    // The new voicegroup counts only while the commit would write it: not
    // once written (a retry), nor when the cfg switched to another one.
    const QString newVoicegroup =
        draft->voicegroupPending() && session.doc.cfg().voicegroupArg == draft->voicegroupArg()
            ? draft->newVoicegroup
            : QString();
    // A .mid an earlier attempt wrote is this draft's own: the check waives
    // it, and the song list's unregistered entry for it after a reload
    // (song_table.inc still decides the label). The same for a voicegroup
    // file an earlier attempt created but failed to finish. A rename leaves
    // the old .mid behind only when the project claims it by now
    // (draftMidLeftover, as a Discard decides): when in doubt, keep.
    const bool midKept = draftMidLeftover(session) == DraftLeftover::Kept;
    const QString ownMid = draft->wroteMidPath;
    const QString ownVg = draft->voicegroupFileCreated && !draft->voicegroupWritten
                              ? draft->voicegroupTarget
                              : QString();
    const SongNameConflicts conflicts =
        SongRegistry::checkNewSongNames(root, m_project.songs(), reserved, session.doc.label(),
                                        draft->constant, newVoicegroup, ownMid, nullptr, ownVg);
    if (conflicts.isEmpty())
        return true;

    // What an earlier, partly failed commit left in the project: the
    // dialog must not claim the song is unwritten.
    QStringList alreadyWritten;
    if (draft->voicegroupWritten && !draft->voicegroupTarget.isEmpty())
        alreadyWritten.append(
            tr("%1 (and its include line)").arg(displayPath(root, draft->voicegroupTarget)));
    else if (!ownVg.isEmpty() && QFileInfo::exists(ownVg))
        alreadyWritten.append(tr("%1 (partly)").arg(displayPath(root, ownVg)));
    if (midKept)
        alreadyWritten.append(tr("%1 (the project uses it by now, so a rename keeps it)")
                                  .arg(displayPath(root, draft->wroteMidPath)));
    else if (!draft->wroteMidPath.isEmpty())
        alreadyWritten.append(displayPath(root, draft->wroteMidPath));
    SongRenameDialog dialog(&m_project, reserved, session.doc.label(), draft->constant,
                            !newVoicegroup.isEmpty(), conflicts.messages(), ownMid, ownVg,
                            alreadyWritten, this);
    if (dialog.exec() != QDialog::Accepted)
        return false;

    const QString label = dialog.label();
    const QString midPath = SongRegistry::midPathFor(root, label);
    // A partly written voicegroup file under the old name: removed with the
    // rename when nothing uses it (as a Discard would), else left be.
    const QString oldVgFile = !ownVg.isEmpty() && label != newVoicegroup ? ownVg : QString();
    const bool removeOldVg =
        !oldVgFile.isEmpty() && draftVoicegroupLeftover(session) == DraftLeftover::Removed;
    // The voicegroup is named after the song. First, so a failure leaves the
    // draft exactly as it was.
    if (!newVoicegroup.isEmpty() && label != newVoicegroup) {
        QString error;
        if (!renameDraftVoicegroup(session, label, &error)) {
            QMessageBox::warning(this, tr("Save Song"), error);
            return false;
        }
    }
    if (!oldVgFile.isEmpty()) {
        // Not the renamed draft's file either way.
        draft->voicegroupFileCreated = false;
        if (removeOldVg && !QFile::remove(oldVgFile) && QFileInfo::exists(oldVgFile)) {
            QMessageBox::warning(this, tr("Save Song"),
                                 tr("Could not delete %1, written partly by an earlier attempt to "
                                    "save this song. It is not part of the renamed song; delete it "
                                    "yourself.")
                                     .arg(QDir::toNativeSeparators(oldVgFile)));
        }
        invalidateVgCatalog();
    }
    // The draft's own earlier .mid would be left behind under the old name.
    // One the project claims by now stays, and is no longer the draft's.
    if (!draft->wroteMidPath.isEmpty() &&
        QDir::cleanPath(draft->wroteMidPath) != QDir::cleanPath(midPath)) {
        if (midKept || QFile::remove(draft->wroteMidPath) ||
            !QFileInfo::exists(draft->wroteMidPath)) {
            draft->wroteMidPath.clear();
        } else {
            // Still the draft's (a rename back waives it again); say so
            // rather than leave a stray song file behind silently.
            QMessageBox::warning(this, tr("Save Song"),
                                 tr("Could not delete %1, written by an earlier attempt to save "
                                    "this song. It is not part of the renamed song; delete it "
                                    "yourself.")
                                     .arg(QDir::toNativeSeparators(draft->wroteMidPath)));
        }
    }
    session.doc.setDraftIdentity(label, midPath);
    draft->constant = dialog.constant();
    refreshSessionIdentity(session);
    return true;
}

bool MainWindow::renameDraftVoicegroup(SongSession &session, const QString &newName, QString *error)
{
    SongDraft *draft = session.draft.get();
    if (!draft || !draft->voicegroupPending())
        return true;
    const QString root = m_project.root();
    const QString oldName = draft->newVoicegroup;
    const QString oldArg = draft->voicegroupArg();
    const QByteArray bytes =
        VoicegroupSource::renderNewVoicegroup(root, newName, QString(), QString(), error);
    if (bytes.isEmpty())
        return false;
    const QString target = VoicegroupSource::newVoicegroupPath(root, newName);

    // The open source, if it is the draft's, carries its edits over: the new
    // file differs only in its header's name.
    std::unique_ptr<VoicegroupSource> source;
    if (session.editsDraftVoicegroup()) {
        source = std::make_unique<VoicegroupSource>();
        if (!source->openDraft(root, newName, bytes, target, error))
            return false;
        for (int slot = 0; slot < VOICEGROUP_SIZE; slot++) {
            const VgVoice *voice = session.vgSource->voiceAt(slot);
            const VgVoice *fresh = source->voiceAt(slot);
            if (voice && fresh && session.vgSource->isEditable(slot) && *voice != *fresh)
                source->setVoice(slot, *voice);
        }
    }
    const QString oldFile = draft->folderFile(oldName);
    const QString newFile = draft->folderFile(newName);
    {
        QFile out(newFile);
        const QByteArray content = source ? source->renderPreview() : bytes;
        if (!out.open(QIODevice::WriteOnly) || out.write(content) != content.size()) {
            *error = tr("Cannot write the draft's voicegroup to %1.")
                         .arg(QDir::toNativeSeparators(newFile));
            QFile::remove(newFile);
            return false;
        }
    }
    // Never the same file on a case-insensitive file system: the names are
    // song labels, which the name fields hold to [a-z_][a-z0-9_]*, so two
    // different names never differ only by case.
    QFile::remove(oldFile);

    draft->newVoicegroup = newName;
    draft->voicegroupBytes = bytes;
    draft->voicegroupTarget = target;
    if (source)
        session.vgSource = std::move(source);
    // Voice edits find their voicegroup by load name; the cfg (and every
    // settings edit in the history) by -G arg.
    const QUndoStack *stack = session.doc.undoStack();
    const std::function<void(const QUndoCommand *)> retarget = [&](const QUndoCommand *cmd) {
        if (cmd->id() == kVoiceEditCommandId) {
            auto *edit = static_cast<VoiceEditCommand *>(const_cast<QUndoCommand *>(cmd));
            if (edit->loadName() == oldName)
                edit->retarget(newName);
            return;
        }
        for (int c = 0; c < cmd->childCount(); c++)
            retarget(cmd->child(c));
    };
    for (int i = 0; i < stack->count(); i++)
        retarget(stack->command(i));
    session.doc.renameDraftVoicegroupArg(oldArg, draft->voicegroupArg());
    if (session.appliedVoicegroupArg == oldArg)
        session.appliedVoicegroupArg = draft->voicegroupArg();
    if (&session == m_active)
        updateVoicegroupBrowser();
    return true;
}

bool MainWindow::commitDraftVoicegroup(SongSession &session, QString *error)
{
    SongDraft *draft = session.draft.get();
    if (draft->newVoicegroup.isEmpty())
        return true;
    const QString root = m_project.root();
    if (!draft->voicegroupWritten) {
        // Switched to another voicegroup since: nothing of this one is
        // written, ever — it is dropped from the draft now.
        if (session.doc.cfg().voicegroupArg != draft->voicegroupArg()) {
            abandonDraftVoicegroup(session);
            return true;
        }
        if (!session.editsDraftVoicegroup()) {
            *error = tr("The new voicegroup %1 could not be opened for saving.")
                         .arg(draft->newVoicegroup);
            return false;
        }
        // Its synth definitions first, as saveSession does for any
        // voicegroup; they graduate once the file itself is written.
        const QList<QPair<QString, VgSynthDesc>> newDefs = pendingSynthsReferencedBy(session);
        if (!newDefs.isEmpty()) {
            if (!VoicegroupSource::writeSynthDefinitions(root, newDefs, error))
                return false;
            invalidateVgCatalog();
        }
        // Through the source, so the voice edits are in it; the name check
        // before this made sure the file doesn't exist (or is the draft's
        // own, from an earlier attempt). save() creates it before writing,
        // so a failed save can leave it behind: the draft's, like a .mid
        // (wroteMidPath), whatever the result.
        const QString target = session.vgSource->filePath();
        const bool existed = QFileInfo::exists(target);
        const bool saved = session.vgSource->save(error);
        if (!existed && QFileInfo::exists(target))
            draft->voicegroupFileCreated = true;
        if (!saved)
            return false;
        for (const auto &def : newDefs)
            m_pendingSynths.remove(def.first);
        // An ordinary project voicegroup from here: loads find the project
        // copy, the folder goes, and the staleness check has an mtime. Its
        // pristine bytes are never parsed again.
        draft->voicegroupWritten = true;
        draft->voicegroupBytes.clear();
        draft->removeFolder();
        session.vgFileTime = QFileInfo(session.vgSource->filePath()).lastModified();
        invalidateVgCatalog();
        if (&session == m_active)
            updateVoicegroupBrowser();
    }
    // Idempotent: a retry after a failure here adds the line once. A line
    // the hub already had is the user's: a Discard's rollback keeps it.
    bool added = false;
    if (!VoicegroupSource::appendIncludeLine(root, draft->newVoicegroup, error, &added))
        return false;
    if (added)
        draft->includeLineAdded = true;
    return true;
}

void MainWindow::abandonDraftVoicegroup(SongSession &session)
{
    SongDraft *draft = session.draft.get();
    // Undoing a settings edit must not bring back the -G of a voicegroup
    // that will never be written: the song would fail to load and its next
    // save would put an undefined symbol into midi.cfg. The settings edits
    // in the history name the committed voicegroup instead (a switch to or
    // from the abandoned one becomes a -G no-op); the voice edits made on
    // it stay behind as inert entries (no voicegroup has their load name).
    session.doc.renameDraftVoicegroupArg(draft->voicegroupArg(), session.doc.cfg().voicegroupArg);
    // A file an earlier attempt created but failed to finish: nothing will
    // complete it now. Removed unless something uses it (as a Discard would).
    if (draft->voicegroupFileCreated) {
        if (draftVoicegroupLeftover(session) == DraftLeftover::Removed &&
            !QFile::remove(draft->voicegroupTarget) && QFileInfo::exists(draft->voicegroupTarget)) {
            statusBar()->showMessage(
                tr("Could not delete %1, written partly by an earlier attempt to save this song")
                    .arg(QDir::toNativeSeparators(draft->voicegroupTarget)),
                10000);
        }
        draft->voicegroupFileCreated = false;
        invalidateVgCatalog();
    }
    // No longer choosable, reserved, or searched by the loader.
    draft->newVoicegroup.clear();
    draft->voicegroupTarget.clear();
    draft->voicegroupBytes.clear();
    draft->removeFolder();
    if (&session == m_active)
        updateVoicegroupBrowser();
}

// When in doubt, keep: a stray file is recoverable, a deleted one isn't.
bool MainWindow::draftVoicegroupUsedElsewhere(
    const SongSession &session, const SongDraft &draft,
    const std::vector<std::unique_ptr<SongSession>> &sessions, const DecompProject &project)
{
    const QString arg = draft.voicegroupArg();
    // Another tab's -G, now or after an undo/redo of a settings edit.
    for (const auto &other : sessions) {
        if (other.get() != &session && !other->bundle &&
            (other->doc.cfg().voicegroupArg == arg || other->doc.historyNamesVoicegroupArg(arg)))
            return true;
    }
    // The project's songs can only be checked in the draft's own project:
    // with none open, or another one (a project switch), keep it.
    if (!project.isOpen() || QDir(project.root()) != QDir(session.root))
        return true;
    for (const SongInfo &song : project.songs()) {
        if (song.cfg.voicegroupArg == arg)
            return true;
    }
    // Another voicegroup's keysplit/drumkit sub-group (read from disk, as
    // Delete Song's SongRegistry::deletableVoicegroup does): deleting it
    // would leave that reference dangling and break the build. The drumkit
    // list also holds drumsets/ voicegroups nothing uses yet; keeping those
    // errs safe.
    const QString symbol = QStringLiteral("voicegroup") + arg;
    const VgCatalogScan catalog = VoicegroupSource::catalogScan(session.root);
    for (const auto &keysplit : catalog.keysplits) {
        if (keysplit.first == symbol)
            return true;
    }
    return catalog.drumkits.contains(symbol);
}

namespace {
// Whether the .mid a partly committed draft wrote belongs to the project by
// now: song_table.inc lists its label (a Register Song since — the reload
// after the failed commit listed it as an unregistered song), songs.h
// defines the draft's or the label's default constant, or midi.cfg/songs.mk
// has a flags line for it. Read from disk, not the (possibly stale) project
// model, with checkNewSongNames' own scans. A file that can't be read
// counts as claiming it.
bool draftMidClaimed(const QString &root, const QString &midPath, const QString &draftConstant)
{
    const QString label = QFileInfo(midPath).completeBaseName();
    const auto unreadable = [](const QString &path) {
        QFile file(path);
        return file.exists() && !file.open(QIODevice::ReadOnly);
    };
    const QString songTable = root + QStringLiteral("/sound/song_table.inc");
    const QString songsH = root + QStringLiteral("/include/constants/songs.h");
    const QString midiCfg = root + QStringLiteral("/sound/songs/midi/midi.cfg");
    const QString songsMk = SongsMk::path(root);
    if (unreadable(songTable) || unreadable(songsH) || unreadable(midiCfg) || unreadable(songsMk))
        return true;
    const ReservedSongNames none;
    if (!SongRegistry::checkNewSongNames(root, {}, none, label, QString(), QString(), midPath)
             .label.isEmpty())
        return true;
    for (const QString &constant : {draftConstant, SongRegistry::constantForLabel(label)}) {
        if (!constant.isEmpty() &&
            !SongRegistry::checkNewSongNames(root, {}, none, QString(), constant, QString())
                 .constant.isEmpty())
            return true;
    }
    QFile cfg(midiCfg);
    if (cfg.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QTextStream in(&cfg);
        while (!in.atEnd()) {
            QString name;
            SongCfg parsed;
            if (DecompProject::parseMidiCfgLine(in.readLine(), &name, &parsed) && name == label)
                return true;
        }
    }
    return SongsMk::parseFlags(songsMk).contains(label);
}
} // namespace

MainWindow::DraftLeftover MainWindow::draftMidLeftover(const SongSession &session) const
{
    const SongDraft *draft = session.draft.get();
    if (!draft || draft->wroteMidPath.isEmpty() || !QFileInfo::exists(draft->wroteMidPath))
        return DraftLeftover::None;
    // Registered (or given flags) since, or open in another tab (a draft
    // renamed away from it leaves the old name loadable from the browser).
    const SongSession *open = sessionForLabel(QFileInfo(draft->wroteMidPath).completeBaseName());
    if ((open && open != &session) ||
        draftMidClaimed(session.root, draft->wroteMidPath, draft->constant))
        return DraftLeftover::Kept;
    return DraftLeftover::Removed;
}

MainWindow::DraftLeftover MainWindow::draftVoicegroupLeftover(const SongSession &session) const
{
    const SongDraft *draft = session.draft.get();
    if (!draft || !(draft->voicegroupWritten || draft->voicegroupFileCreated) ||
        draft->newVoicegroup.isEmpty())
        return DraftLeftover::None;
    // Gone already, and no include line of the commit's left to take back.
    if (!draft->includeLineAdded &&
        !QFileInfo::exists(VoicegroupSource::newVoicegroupPath(session.root, draft->newVoicegroup)))
        return DraftLeftover::None;
    return draftVoicegroupUsedElsewhere(session, *draft, m_sessions, m_project)
               ? DraftLeftover::Kept
               : DraftLeftover::Removed;
}

QStringList MainWindow::draftLeftovers(const SongSession &session, QStringList *kept) const
{
    QStringList leftovers;
    const SongDraft *draft = session.draft.get();
    if (!draft)
        return leftovers;
    const auto shown = [&session](const QString &path) { return displayPath(session.root, path); };
    const DraftLeftover mid = draftMidLeftover(session);
    if (mid == DraftLeftover::Removed)
        leftovers.append(shown(draft->wroteMidPath));
    else if (mid == DraftLeftover::Kept && kept)
        kept->append(shown(draft->wroteMidPath));
    const DraftLeftover vg = draftVoicegroupLeftover(session);
    if (vg != DraftLeftover::None) {
        const QString path =
            shown(VoicegroupSource::newVoicegroupPath(session.root, draft->newVoicegroup));
        if (vg == DraftLeftover::Kept) {
            if (kept)
                kept->append(path);
        } else {
            leftovers.append(draft->includeLineAdded ? tr("%1 (and its include line)").arg(path)
                                                     : path);
        }
    }
    return leftovers;
}

bool MainWindow::removeDraftLeftovers(SongSession &session)
{
    SongDraft *draft = session.draft.get();
    if (!draft)
        return false;
    // A .mid the draft wrote itself (only ever one that did not exist
    // before the commit) and nothing else of the song reached the project:
    // the flags write that failed after it wrote nothing. Kept when the
    // project claims it by now (draftMidLeftover).
    QStringList failed;
    bool removed = false;
    if (draftMidLeftover(session) == DraftLeftover::Removed) {
        if (QFile::remove(draft->wroteMidPath))
            removed = true;
        else if (QFileInfo::exists(draft->wroteMidPath))
            failed.append(QDir::toNativeSeparators(draft->wroteMidPath));
    }
    if (draftVoicegroupLeftover(session) == DraftLeftover::Removed) {
        // The include line first (only one this commit added), then the
        // file: a hub that still includes a missing file would break the
        // build.
        QString error;
        const QString path =
            VoicegroupSource::newVoicegroupPath(session.root, draft->newVoicegroup);
        bool ok = !draft->includeLineAdded ||
                  VoicegroupSource::removeIncludeLine(session.root, draft->newVoicegroup, &error);
        if (ok && QFile::exists(path) && !QFile::remove(path))
            ok = false;
        if (ok) {
            removed = true;
            invalidateVgCatalog();
        } else {
            failed.append(
                draft->includeLineAdded
                    ? tr("%1 (and its include line in %2)")
                          .arg(QDir::toNativeSeparators(path),
                               QDir::toNativeSeparators(QStringLiteral("sound/voice_groups.inc")))
                    : QDir::toNativeSeparators(path));
        }
    }
    // The draft lets go of all of it — removed, kept, or left to the user —
    // so a repeat (the teardown after a project switch's rollback) is a
    // no-op, and nothing it kept stays reserved.
    draft->wroteMidPath.clear();
    draft->voicegroupFileCreated = false;
    if (draft->voicegroupWritten) {
        draft->voicegroupWritten = false;
        draft->includeLineAdded = false;
        draft->newVoicegroup.clear();
        draft->voicegroupTarget.clear();
    }
    if (!failed.isEmpty()) {
        QMessageBox::warning(this, tr("Discard Draft"),
                             tr("Could not remove what an earlier attempt to save the discarded "
                                "draft wrote into the project; delete it yourself:\n%1")
                                 .arg(failed.join(QLatin1Char('\n'))));
    }
    // A reload may have listed the removed .mid as an unregistered song (or
    // the voicegroup in the catalog): the browser must not offer them.
    if (removed && m_project.isOpen() && QDir(m_project.root()) == QDir(session.root))
        reloadProjectOrWarn();
    return removed;
}

void MainWindow::flushDraftPluginStore(SongSession &session)
{
    const SongDraft *draft = session.draft.get();
    if (!draft)
        return;
    // Merged into whatever the sidecar holds (registration metadata, or a
    // stale file of an earlier song of the same name), but the plugins'
    // part is the draft's alone: what the draft's plugins read is what
    // they read after the commit.
    const QString path = ViewSidecar::pathFor(session.root, session.doc.label());
    QJsonObject root;
    {
        QFile in(path);
        if (in.open(QIODevice::ReadOnly))
            root = QJsonDocument::fromJson(in.readAll()).object();
    }
    if (draft->pluginStore.isEmpty() && !root.contains(QLatin1String("plugins")))
        return;
    if (draft->pluginStore.isEmpty())
        root.remove(QLatin1String("plugins"));
    else
        root.insert(QLatin1String("plugins"), draft->pluginStore);
    QSaveFile out(path);
    if (!Sidecar::ensureDir(session.root) || !out.open(QIODevice::WriteOnly) ||
        out.write(QJsonDocument(root).toJson(QJsonDocument::Indented)) < 0 || !out.commit()) {
        // The song itself is committed; only plugin data is lost.
        statusBar()->showMessage(tr("Saved %1, but its plugin data could not be written to %2")
                                     .arg(session.doc.label(), QDir::toNativeSeparators(path)),
                                 10000);
    }
}

bool MainWindow::createDraftFolder(SongDraft &draft, QString *error)
{
    const QString root = m_project.root();
    const QString relative =
        QStringLiteral(".porydaw/drafts/") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QString folder = root + QLatin1Char('/') + relative;
    // Plain mkpath, as for vgpreview: Sidecar::ensureDir would add .porydaw/
    // to the project's .gitignore — a project write before the commit.
    if (!QDir().mkpath(folder)) {
        *error = tr("Cannot create %1.").arg(QDir::toNativeSeparators(folder));
        return false;
    }
    draft.folder = folder;
    draft.folderRelative = relative;
    draft.lock = std::make_unique<QLockFile>(folder + QStringLiteral("/.lock"));
    // Held for the draft's lifetime: never stale by age, only when this
    // process is gone.
    draft.lock->setStaleLockTime(0);
    if (!draft.lock->tryLock(0)) {
        *error = tr("Cannot lock %1.").arg(QDir::toNativeSeparators(folder));
        return false; // the draft's destructor removes the folder
    }
    return true;
}

void MainWindow::syncDraftVoicegroupFile(SongSession &session)
{
    if (!session.editsDraftVoicegroup() || session.draft->folder.isEmpty())
        return;
    QFile out(session.draft->folderFile(session.draft->newVoicegroup));
    if (!out.open(QIODevice::WriteOnly) || out.write(session.vgSource->renderPreview()) < 0)
        statusBar()->showMessage(tr("Cannot write the draft's voicegroup file."), 8000);
}

void MainWindow::sweepStaleDraftFolders(const QString &root)
{
    const QDir drafts(root + QStringLiteral("/.porydaw/drafts"));
    if (!drafts.exists())
        return;
    for (const QString &name : drafts.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden)) {
        const QString folder = drafts.filePath(name);
        // A lock a live Porydaw holds (this one's or another instance's)
        // keeps the folder; one whose process is gone, or none, doesn't.
        QLockFile lock(folder + QStringLiteral("/.lock"));
        lock.setStaleLockTime(0);
        if (!lock.tryLock(0))
            continue;
        lock.unlock();
        QDir(folder).removeRecursively();
    }
    // drafts/ itself when nothing is left in it (rmdir refuses otherwise).
    QDir().rmdir(drafts.path());
}

void MainWindow::refreshSessionIdentity(SongSession &session)
{
    updateTabTitle(session);
    const int index = m_tabs->indexOf(session.view);
    if (index >= 0)
        m_tabs->setTabToolTip(index, sessionTabToolTip(session));
    updateDraftBanner(session);
    if (&session != m_active)
        return;
    // What activateSession shows or hands out by label, minus the engine
    // rebind: the song under the same session is the same song.
    updateWindowTitle();
    m_songLabel->setText(QStringLiteral("  %1").arg(session.doc.label()));
#ifdef PORYDAW_SCRIPTING
    // A no-op unless the label or the draft state changed (a rename, the
    // commit); then the plugins get song.activated for the song as it is
    // now and song.changed keeps flowing for this session.
    m_scriptHost->setSession(&session);
#endif
}

void MainWindow::registerLoadedSong()
{
    if (m_active && m_active->songId >= 0 && m_active->songId < m_project.songs().size())
        registerSongById(m_active->songId);
}

void MainWindow::registerSongById(int songId)
{
    if (songId < 0 || songId >= m_project.songs().size())
        return;
    const SongInfo song = m_project.songs().at(songId);
    const QString constant =
        song.constant.isEmpty() ? SongRegistry::constantForLabel(song.label) : song.constant;
    QString error;
    int newId = -1;
    if (!registerSongByLabel(song.label, QString(), QString(), &newId, &error)) {
        QMessageBox::warning(this, tr("Register Song"), error);
        return;
    }
    statusBar()->showMessage(
        tr("Registered %1 as %2 (song ID %3)").arg(song.label, constant).arg(newId), 8000);
}

void MainWindow::refreshRegisterAction()
{
    // Register Song stays available while ANY registration file lacks (or
    // mis-states) the song's line — not only for unregistered strays. A song
    // registered before porydaw wrote charmap.txt entries reads as registered
    // from the song table, but still needs a re-register to backfill.
    bool complete = true;
    if (m_active && m_active->songId >= 0 && m_active->songId < m_project.songs().size())
        complete = m_project.songs().at(m_active->songId).registrationGaps.isEmpty();
    m_registerAction->setEnabled(m_active && !m_active->bundle && !complete);
}

bool MainWindow::registerSongByLabel(const QString &label, const QString &constant,
                                     const QString &player, int *songId, QString *error)
{
    // A draft's label: the project may list a .mid its failed save left,
    // but the song is the draft's until its Save (which registers it).
    if (draftHolding(label)) {
        *error = tr("%1 is an unsaved draft; save it (Ctrl+S or the banner's Save to project "
                    "button, which registers it) or close its tab first")
                     .arg(label);
        return false;
    }
    const SongInfo *info = nullptr;
    for (const SongInfo &song : m_project.songs()) {
        if (song.label == label)
            info = &song;
    }
    if (!info) {
        *error = tr("no song named %1 in the project").arg(label);
        return false;
    }
    const QString useConstant = !constant.isEmpty()        ? constant
                                : info->constant.isEmpty() ? SongRegistry::constantForLabel(label)
                                                           : info->constant;
    static const QRegularExpression kIdentifier(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]*$"));
    if (!kIdentifier.match(useConstant).hasMatch()) {
        *error = tr("%1 is not a valid song constant").arg(useConstant);
        return false;
    }
    const QString usePlayer = !player.isEmpty()        ? player
                              : info->player.isEmpty() ? QStringLiteral("MUSIC_PLAYER_BGM")
                                                       : info->player;
    // A player chosen here must be one the song table defines; the song's
    // own (already tabled) player is trusted as it stands, so a re-register
    // that backfills a gap never fails on an exotic player layout.
    if (usePlayer != info->player) {
        const QVector<MusicPlayer> &players = m_project.musicPlayers();
        if (std::none_of(players.begin(), players.end(),
                         [&](const MusicPlayer &p) { return p.name == usePlayer; })) {
            *error = tr("%1 is not a music player of this project").arg(usePlayer);
            return false;
        }
    }
    int newId = -1;
    if (!SongRegistry::registerSong(m_project.root(), label, useConstant, usePlayer, error, &newId))
        return false;
    SongRegistry::clearRegistrationMeta(m_project.root(), label);
    if (songId)
        *songId = newId;
    // The open tab keeps its document; only the registry-derived state
    // (badge, song ids) needs refreshing. Ids may shift in the reload, so
    // the action refresh matches by label (refreshSessionSongIds). The
    // files are written either way: a reload failure is reported on its
    // own, not as a failed registration.
    reloadProjectOrWarn();
    refreshRegisterAction();
    return true;
}

void MainWindow::reloadProjectOrWarn()
{
    QString error;
    if (!reloadProject(&error))
        statusBar()->showMessage(tr("Reloading the project failed: %1").arg(error), 10000);
}

bool MainWindow::unregisterSongByLabel(const QString &label, QString *error)
{
    const SongInfo *info = nullptr;
    for (const SongInfo &song : m_project.songs()) {
        if (song.label == label)
            info = &song;
    }
    if (!info) {
        *error = tr("no song named %1 in the project").arg(label);
        return false;
    }
    const QString constant =
        info->constant.isEmpty() ? SongRegistry::constantForLabel(label) : info->constant;
    if (!SongRegistry::unregisterSong(m_project.root(), label, constant, error))
        return false;
    reloadProjectOrWarn();
    refreshRegisterAction();
    return true;
}

bool MainWindow::createVoicegroupNamed(const QString &name, const QString &copyFromArg,
                                       QString *error)
{
    if (!m_project.isOpen()) {
        *error = tr("no project is open");
        return false;
    }
    if (!QDir(m_project.root() + QStringLiteral("/sound/voicegroups")).exists()) {
        *error = tr("this project keeps all voicegroups in one file; per-file voicegroups can't "
                    "be created for that layout");
        return false;
    }
    static const QRegularExpression kName(QStringLiteral("^[A-Za-z][A-Za-z0-9_]*$"));
    if (!kName.match(name).hasMatch()) {
        *error = tr("%1 is not a valid voicegroup name").arg(name);
        return false;
    }
    if (vgCatalog(m_project.root()).groupArgs.contains(QStringLiteral("_") + name)) {
        *error = tr("a voicegroup named %1 already exists").arg(name);
        return false;
    }
    // An open draft's new voicegroup (not written until its commit), or a
    // file or symbol the cached catalog hasn't seen: the wizard's check.
    const SongNameConflicts conflicts = SongRegistry::checkNewSongNames(
        m_project.root(), m_project.songs(), reservedSongNames(), QString(), QString(), name);
    if (!conflicts.voicegroup.isEmpty()) {
        *error = conflicts.voicegroup;
        return false;
    }
    QString copyFrom;
    QString sectionLabel;
    if (!copyFromArg.isEmpty()) {
        VoicegroupSource source;
        if (!source.open(m_project.root(), copyFromArg, error))
            return false;
        copyFrom = source.filePath();
        sectionLabel = source.sectionLabel();
    }
    if (!VoicegroupSource::createVoicegroup(m_project.root(), name, copyFrom, sectionLabel,
                                            error) ||
        !VoicegroupSource::appendIncludeLine(m_project.root(), name, error)) {
        return false;
    }
    invalidateVgCatalog();
    updateVoicegroupBrowser(); // the selector's choices now include it
    return true;
}

bool MainWindow::pushVoiceEdit(SongSession &session, int slot, const VgVoice &voice, QString *error)
{
    if (session.doc.isLocked()) {
        *error = tr("the song is read-only (a song bundle)");
        return false;
    }
    if (!session.vgSource) {
        *error = tr("the song's voicegroup source is not open for editing");
        return false;
    }
    const VgVoice *before = session.vgSource->voiceAt(slot);
    if (!before) {
        *error = tr("voice slot %1 is not an editable voice").arg(slot);
        return false;
    }
    if (*before == voice)
        return true;
    // pushCommand (not the stack directly): an open edit group — a script
    // transaction — takes the edit into its macro, so it undoes and rolls
    // back with the transaction's own edits.
    session.doc.pushCommand(new VoiceEditCommand(this, &session, session.vgSource->loadName(), slot,
                                                 *before, voice,
                                                 vgVoiceStructuralChange(*before, voice)));
    return true;
}

void MainWindow::deleteSongById(int songId)
{
    if (songId < 0 || songId >= m_project.songs().size())
        return;
    const SongInfo song = m_project.songs().at(songId);
    if (draftHolding(song.label)) {
        QMessageBox::warning(this, tr("Delete Song"), draftDeletionRefusal(song.label));
        return;
    }
    const QString constant =
        song.constant.isEmpty() ? SongRegistry::constantForLabel(song.label) : song.constant;
    const RemovalPlan plan = SongRegistry::makeRemovalPlan(m_project.root(), song.label, constant);
    if (plan.tableIndex == 0) {
        QMessageBox::warning(this, tr("Delete Song"),
                             tr("%1 is the first song_table.inc entry (song ID 0), the engine's "
                                "fallback song — it cannot be deleted.")
                                 .arg(song.label));
        return;
    }
    const QString vgName =
        SongRegistry::deletableVoicegroup(m_project.root(), m_project.songs(), song.label);

    QMessageBox box(this);
    box.setWindowTitle(tr("Delete Song"));
    box.setIcon(QMessageBox::Warning);
    box.setText(tr("Delete %1?").arg(song.label));
    QStringList details;
    details << tr("• Its .mid moves to .porydaw/trash/ (recoverable)");
    QStringList files;
    if (plan.tableIndex >= 0)
        files << QStringLiteral("song_table.inc");
    if (plan.inSongsH)
        files << QStringLiteral("songs.h");
    if (plan.inLdScript)
        files << QStringLiteral("ld_script.ld");
    if (plan.inCharmap)
        files << QStringLiteral("charmap.txt");
    if (plan.inDebugMenu)
        files << QStringLiteral("src/debug.c");
    if (song.hasCfg)
        files << QStringLiteral("midi.cfg / songs.mk");
    if (!files.isEmpty())
        details << tr("• Its lines are removed from %1").arg(files.join(QStringLiteral(", ")));
    if (plan.tableIndex > 0 && !plan.lastEntry)
        details << tr("• Its song_table.inc entry becomes a reusable free slot, "
                      "so no other song's ID changes");
    box.setInformativeText(details.join(QLatin1Char('\n')));
    QCheckBox *vgBox = nullptr;
    if (!vgName.isEmpty()) {
        vgBox = new QCheckBox(tr("Also delete voicegroup %1 (used only by this song)")
                                  .arg(SongRegistry::voicegroupDisplayName(song.cfg.voicegroupArg)),
                              &box);
        vgBox->setChecked(true);
        box.setCheckBox(vgBox);
    }
    QPushButton *del = box.addButton(tr("Delete"), QMessageBox::DestructiveRole);
    box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(QMessageBox::Cancel);
    box.exec();
    if (box.clickedButton() != del)
        return;

    QString error;
    if (!performSongDeletion(song, vgBox && vgBox->isChecked() ? vgName : QString(), &error)) {
        QMessageBox::warning(this, tr("Delete Song"), error);
        return;
    }
    statusBar()->showMessage(
        tr("Deleted %1 — its .mid is recoverable from .porydaw/trash/").arg(song.label), 8000);
}

QString MainWindow::draftDeletionRefusal(const QString &label) const
{
    return tr("%1 is open as an unsaved draft. Close the draft tab first (Discard removes "
              "what an earlier failed save of it wrote).")
        .arg(label);
}

bool MainWindow::performSongDeletion(const SongInfo &song, const QString &deleteVoicegroupName,
                                     QString *error)
{
    const QString root = m_project.root();
    // An open draft holds the label (the song listed is a .mid its failed
    // save left): its Discard owns that file, not the trash.
    if (draftHolding(song.label)) {
        if (error)
            *error = draftDeletionRefusal(song.label);
        return false;
    }
    const QString constant =
        song.constant.isEmpty() ? SongRegistry::constantForLabel(song.label) : song.constant;
    // Re-checked here so the harness path can't slip past the dialog's guard.
    const RemovalPlan plan = SongRegistry::makeRemovalPlan(root, song.label, constant);
    if (plan.tableIndex == 0) {
        if (error)
            *error = tr("%1 is the engine's fallback song (song ID 0) and cannot "
                        "be deleted.")
                         .arg(song.label);
        return false;
    }

    // The song's tab goes first: unsaved edits belong to the song being
    // deleted, and closing re-binds (or unloads) the audio engine before the
    // files disappear underneath it.
    if (SongSession *session = sessionForLabel(song.label)) {
        destroySession(session);
        persistOpenTabs();
    }

    QStringList problems;
    QString err;
    const QString midiDir = root + QStringLiteral("/sound/songs/midi");
    const QString midPath = midiDir + QStringLiteral("/%1.mid").arg(song.label);
    if (QFile::exists(midPath)) {
        Sidecar::ensureDir(root, QStringLiteral("trash"));
        QString target = root + QStringLiteral("/.porydaw/trash/%1.mid").arg(song.label);
        for (int n = 2; QFile::exists(target); n++)
            target = root + QStringLiteral("/.porydaw/trash/%1-%2.mid").arg(song.label).arg(n);
        if (!QFile::rename(midPath, target))
            problems << tr("Could not move %1 to %2").arg(midPath, target);
    }
    // mid2agb's generated assembly, stale once the .mid is gone.
    QFile::remove(midiDir + QStringLiteral("/%1.s").arg(song.label));

    if (!SongRegistry::removeSongFlags(midiDir, song.label, &err))
        problems << err;
    if (!SongRegistry::unregisterSong(root, song.label, constant, &err))
        problems << err;
    SongRegistry::removeSongSidecar(root, song.label);
    if (!deleteVoicegroupName.isEmpty() &&
        !VoicegroupSource::deleteVoicegroup(root, deleteVoicegroupName, &err))
        problems << err;

    reloadProject(); // also rebuilds the browser and drops the vg catalog
    if (!problems.isEmpty()) {
        if (error)
            *error = problems.join(QLatin1Char('\n'));
        return false;
    }
    return true;
}

bool MainWindow::reloadProject(QString *error)
{
    QString err;
    if (!m_project.reload(&err)) {
        if (error)
            *error = err;
        else
            QMessageBox::warning(this, tr("Reload Project"), err);
        return false;
    }
    populateSongList();
    refreshSessionSongIds();
    invalidateVgCatalog();
    return true;
}

void MainWindow::loadSongByLabel(const QString &label, bool newTab)
{
    for (const SongInfo &song : m_project.songs()) {
        if (song.label == label && song.isPlayable()) {
            loadSong(song, newTab);
            return;
        }
    }
}

void MainWindow::updateVoicegroupBrowser()
{
    SongSession *session = m_active;
    if (!session || !session->voicegroup) {
        m_vgBrowser->setVoicegroup(nullptr);
        updateVgDockTitle();
        return;
    }
    const QString arg = session->doc.cfg().voicegroupArg.isEmpty()
                            ? QStringLiteral("_dummy")
                            : session->doc.cfg().voicegroupArg;
    m_vgBrowser->setViewOnly(session->bundle);
    m_vgBrowser->setVoicegroup(session->voicegroup);
    m_vgBrowser->setUsedVoices(session->view->usedVoices());
    m_vgBrowser->setVoicegroupChoices(voicegroupChoices(*session));
    const VgCatalog &catalog = vgCatalog(session->root);
    m_vgBrowser->setCurrentVoicegroupArg(arg);
    m_vgBrowser->setSampleVariants(catalog.voiceMacroWords, catalog.cries);
    m_vgBrowser->setSource(
        session->vgSource.get(), catalog.directSound, catalog.progWave, catalog.keysplits,
        catalog.drumkits, catalog.typicalAdsr, catalog.synths, m_pendingSynths,
        [this](const VgSynthDesc &desc) -> QString {
            // Mint a pending symbol for the descriptor — nothing is written;
            // the definition reaches disk when a voicegroup referencing it
            // saves. Value-equal definitions (on disk or pending) are reused.
            const VgSynthCatalog &synths = vgCatalog(activeRoot()).synths;
            QString symbol = synths.symbolFor(desc);
            if (!symbol.isEmpty())
                return symbol;
            for (auto it = m_pendingSynths.constBegin(); it != m_pendingSynths.constEnd(); ++it) {
                if (it.value() == desc)
                    return it.key();
            }
            if (!synths.creatable()) {
                statusBar()->showMessage(tr("Cannot create synth instrument: this project doesn't "
                                            "define the set_synth_* macros (Golden Sun synths need "
                                            "ipatix's improved mixer)."),
                                         8000);
                return QString();
            }
            // Param-named; a hand-written symbol with the same name but
            // different bytes (or a plain sample) forces a suffix.
            symbol = vgSynthSymbolName(desc);
            const QString base = symbol;
            for (int i = 2;
                 synths.find(symbol) || vgCatalog(activeRoot()).directSound.contains(symbol); i++)
                symbol = base + QStringLiteral("_%1").arg(i);
            m_pendingSynths.insert(symbol, desc);
            return symbol;
        });
    updateVgDockTitle();
}

QString MainWindow::activeRoot() const
{
    return m_active ? m_active->root : m_project.root();
}

const MainWindow::VgCatalog &MainWindow::vgCatalog(const QString &root)
{
    // One cache, keyed by the root it was scanned from: a tab rooted
    // elsewhere than the last caller rescans (and drops the sample batch).
    if (m_vgCatalog.valid && m_vgCatalog.root != root)
        invalidateVgCatalog();
    if (!m_vgCatalog.valid) {
        m_vgCatalog.root = root;
        // One read of each voicegroup file and of the sound data files; the
        // per-dataset accessors would redo the same full scan per call.
        const VgCatalogScan scan = VoicegroupSource::catalogScan(root);
        m_vgCatalog.groupArgs = scan.groupArgs;
        m_vgCatalog.keysplits = scan.keysplits;
        m_vgCatalog.drumkits = scan.drumkits;
        m_vgCatalog.typicalAdsr = scan.typicalAdsr;
        const VgDirectSoundScan sound = VoicegroupSource::directSoundCatalog(root);
        m_vgCatalog.directSound = sound.directSound;
        m_vgCatalog.cries = sound.cries;
        m_vgCatalog.voiceMacroWords = sound.voiceMacroWords;
        m_vgCatalog.synths = sound.synths;
        m_vgCatalog.progWave = VoicegroupSource::progWaveSymbols(root);
        m_vgCatalog.valid = true;
    }
    return m_vgCatalog;
}

void MainWindow::invalidateVgCatalog()
{
    m_vgCatalog.valid = false;
    // The loaded instrument batch is derived from the catalog's symbol
    // lists; audition is safe across the free because AuditionSlots copies
    // the bytes into its own slot at publish time.
    m_sampleWaves.clear();
    m_progWaves.clear();
    m_keysplits.clear();
    voicegroup_free_samples(m_sampleSet);
    m_sampleSet = nullptr;
}

void MainWindow::ensureSampleSet(const QString &root)
{
    if (root.isEmpty())
        return;
    // Before the m_sampleSet test: a catalog scanned from another root is
    // invalidated here, which frees the batch loaded from it.
    const VgCatalog &catalog = vgCatalog(root);
    if (m_sampleSet)
        return;
    QList<QByteArray> storage;
    const auto utf8 = [&storage](const QString &s) {
        storage.append(s.toUtf8());
        return storage.last().constData();
    };
    std::vector<const char *> samples, waves, keysplits, tables;
    for (const QString &s : catalog.directSound)
        samples.push_back(utf8(s));
    for (const QString &s : catalog.progWave)
        waves.push_back(utf8(s));
    for (const auto &pair : catalog.keysplits) {
        keysplits.push_back(utf8(pair.first));
        tables.push_back(utf8(pair.second));
    }
    m_sampleSet = voicegroup_load_samples(
        root.toLocal8Bit().constData(), samples.data(), int(samples.size()), waves.data(),
        int(waves.size()), keysplits.data(), tables.data(), int(keysplits.size()), nullptr);
    if (!m_sampleSet)
        return;
    for (int i = 0; i < catalog.directSound.size() && i < m_sampleSet->count; i++) {
        if (m_sampleSet->waves[i])
            m_sampleWaves.insert(catalog.directSound.at(i), m_sampleSet->waves[i]);
    }
    for (int i = 0; i < catalog.progWave.size() && i < m_sampleSet->progWaveCount; i++) {
        if (m_sampleSet->progWaves[i])
            m_progWaves.insert(catalog.progWave.at(i), m_sampleSet->progWaves[i]);
    }
    for (int i = 0; i < catalog.keysplits.size() && i < m_sampleSet->keysplitCount; i++) {
        const LoadedKeysplit &ks = m_sampleSet->keysplits[i];
        if (ks.subGroup && ks.table)
            m_keysplits.insert(catalog.keysplits.at(i).first, ks);
    }
}

const WaveData *MainWindow::sampleWaveFor(const QString &symbol)
{
    ensureSampleSet(activeRoot());
    return m_sampleWaves.value(symbol, nullptr);
}

// Browse-audition a keysplit instrument: play whatever sub-voice the
// audition key (middle C) resolves to, with that sub-voice's own envelope —
// the same resolution the engine does per note (resolve_voice).
void MainWindow::auditionKeysplit(const QString &symbol)
{
    ensureSampleSet(activeRoot());
    const auto it = m_keysplits.constFind(symbol);
    if (it == m_keysplits.constEnd())
        return;
    const uint8_t idx = it->table[60];
    if (idx >= VOICEGROUP_SIZE)
        return; // old-style overflow index: nothing loaded to play
    const ToneData &sub = it->subGroup[idx];
    if (sub.type & (VOICE_KEYSPLIT | VOICE_KEYSPLIT_ALL))
        return; // nested split: the engine refuses these too
    const AuditionSlots::Adsr adsr{sub.attack, sub.decay, sub.sustain, sub.release};
    const int cgbType = sub.type & 0x07;
    // type != 0 is DPCM data: size counts samples, not the bytes behind data.
    if (cgbType == 0 && sub.wav && sub.wav->data && sub.wav->size > 0 && sub.wav->type == 0) {
        m_audio.auditionSample(
            QByteArray::fromRawData(reinterpret_cast<const char *>(sub.wav->data),
                                    int(sub.wav->size)),
            sub.wav->freq, sub.wav->loopStart, (sub.wav->status & 0x4000) != 0, 60, adsr, sub.key);
    } else if (cgbType == VOICE_PROGRAMMABLE_WAVE && sub.wavePointer) {
        m_audio.auditionWave(
            QByteArray::fromRawData(reinterpret_cast<const char *>(sub.wavePointer), 16), 60, adsr);
    }
    // Square/noise sub-voices: rare, and their audition would need CGB
    // square plumbing — silently skipped.
}

void MainWindow::openVoicegroupSource(SongSession &session, const SongCfg &cfg)
{
    session.vgSource = std::make_unique<VoicegroupSource>();
    QString error;
    // A draft's unwritten voicegroup: parsed from its bytes as created; the
    // edits are replayed on top by the caller when there are any. No file,
    // so no mtime — the staleness reload never fires on it.
    if (const SongDraft *draft = session.draft.get();
        draft && draft->voicegroupPending() && cfg.voicegroupArg == draft->voicegroupArg()) {
        if (!session.vgSource->openDraft(session.root, draft->newVoicegroup, draft->voicegroupBytes,
                                         draft->voicegroupTarget, &error)) {
            session.vgSource.reset();
            statusBar()->showMessage(tr("Voicegroup editing unavailable: %1").arg(error), 8000);
        }
        session.vgFileTime = QDateTime();
        return;
    }
    if (!session.vgSource->open(session.root, cfg.voicegroupArg, &error)) {
        session.vgSource.reset();
        session.vgFileTime = QDateTime();
        statusBar()->showMessage(tr("Voicegroup editing unavailable: %1").arg(error), 8000);
        return;
    }
    session.vgFileTime = QFileInfo(session.vgSource->filePath()).lastModified();
}

void MainWindow::onVoiceEditRequested(int slot, const VgVoice &voice, bool structural,
                                      const QString &undoText)
{
    SongSession *session = m_active;
    if (!session || !session->vgSource || session->bundle)
        return;
    const VgVoice *before = session->vgSource->voiceAt(slot);
    if (!before || *before == voice)
        return;
    // pushCommand applies the edit (redo) via applyVoiceEdit.
    session->doc.pushCommand(new VoiceEditCommand(this, session, session->vgSource->loadName(),
                                                  slot, *before, voice, structural, undoText));
}

void MainWindow::applyVoiceEdit(SongSession &session, const QString &loadName, int slot,
                                const VgVoice &voice, bool structural)
{
    if (!session.vgSource || session.vgSource->loadName() != loadName)
        return; // stale target; replayVoiceEdits re-syncs when it reopens
    session.vgSource->setVoice(slot, voice);
    onVoiceEdited(session, slot, structural);
    if (!structural && &session == m_active)
        m_vgBrowser->voiceChanged(slot);
    updateTabTitle(session);
    if (&session == m_active)
        updateWindowTitle();
}

void MainWindow::replayVoiceEdits(SongSession &session)
{
    if (!session.vgSource)
        return;
    // Every command below the current index is applied; poke the ones that
    // target the just-reopened voicegroup back into it. Called from inside a
    // cfg command's undo()/redo(), where QUndoStack::index() still counts
    // that cfg command as applied — it isn't a voice edit, so it's skipped.
    // A plugin transaction groups its voice edits under a macro: walk the
    // children too (a macro's own id is -1).
    const QUndoStack *stack = session.doc.undoStack();
    const std::function<void(const QUndoCommand *)> replay = [&](const QUndoCommand *cmd) {
        if (cmd->id() == kVoiceEditCommandId) {
            auto *edit = static_cast<const VoiceEditCommand *>(cmd);
            if (edit->loadName() == session.vgSource->loadName())
                session.vgSource->setVoice(edit->slot(), edit->after());
            return;
        }
        for (int c = 0; c < cmd->childCount(); c++)
            replay(cmd->child(c));
    };
    for (int i = 0; i < stack->index(); i++)
        replay(stack->command(i));
    // An open transaction macro is applied too but not counted by index()
    // yet (a setVoice before a -G switch in the same transaction).
    if (session.doc.editGroupMacroOpen() && stack->index() < stack->count())
        replay(stack->command(stack->index()));
}

void MainWindow::onVoiceEdited(SongSession &session, int slot, bool structural)
{
    if (!session.vgSource)
        return;
    // A draft's voicegroup: its folder copy follows every edit, before any
    // reload below, so later loads (a -G switch back, a save's reload)
    // hear it too.
    syncDraftVoicegroupFile(session);
    // The profile job reads this voicegroup: stop it before the edit
    // rewrites a tone (or swaps the group) under it; it is rescheduled below.
    releaseCpuProfileJob(session);
    if (structural) {
        reloadVoicegroupPreview(session, slot);
    } else {
        ToneData *tone = nullptr;
        if (session.voicegroup && slot >= 0 && slot < VOICEGROUP_SIZE)
            tone = &session.voicegroup->voices[slot];
        session.vgSource->applyScalarsToToneData(slot, tone);
        // Synth param edits are scalar pokes too: the descriptor bytes are
        // patched straight into the loaded tone (pending definitions have
        // nothing on disk to reload from). The poke can rename the voice
        // (param-named symbols), which track headers display — repaint.
        if (applyPendingSynthTones(session, session.voicegroup))
            session.view->update();
        // Playing tracks hold a copy of their instrument; refresh so the
        // edit is heard from the next note without a pause/play cycle.
        if (&session == m_active && m_audioOk)
            m_audio.refreshVoices();
    }
    // A voice's type, sample or envelope moves the cost.
    session.cpuProfileStale = true;
    if (&session == m_active)
        scheduleCpuProfile(kCpuProfileDebounceMs);
    updateVgDockTitle();
    updateTabTitle(session);
    // The Virtual Keyboard's line names the voice too (a rename, a type).
    if (&session == m_active)
        updateVirtualKeyboardTarget();
}

void MainWindow::reloadVoicegroupPreview(SongSession &session, int keepSlot)
{
    const QString previewDir = session.root + QStringLiteral("/.porydaw/vgpreview");
    QDir().mkpath(previewDir);
    {
        QFile out(previewDir + QLatin1Char('/') + session.vgSource->loadName() +
                  QStringLiteral(".inc"));
        if (!out.open(QIODevice::WriteOnly)) {
            statusBar()->showMessage(tr("Cannot write voicegroup preview file."), 8000);
            return;
        }
        out.write(session.vgSource->renderPreview());
    }
    // The config's voicegroup paths are searched before the project's own
    // (voicegroup_loader.c discovery), so the preview file shadows the real
    // one while samples and keysplits still resolve from the project.
    VoicegroupLoaderConfig config;
    std::memset(&config, 0, sizeof(config));
    std::strncpy(config.voicegroupPaths[0], ".porydaw/vgpreview", VG_MAX_PATH_LEN - 1);
    config.voicegroupPathCount = 1;
    LoadedVoiceGroup *vg =
        voicegroup_load(session.root.toLocal8Bit().constData(),
                        session.vgSource->loadName().toLocal8Bit().constData(), &config);
    if (!vg) {
        statusBar()->showMessage(
            tr("Edited voicegroup failed to load — keeping the previous sound."), 8000);
        return;
    }
    swapVoicegroup(session, vg, keepSlot);
}

const VgSynthDesc *MainWindow::synthDescForSymbol(const QString &root, const QString &symbol)
{
    const auto pending = m_pendingSynths.constFind(symbol);
    if (pending != m_pendingSynths.constEnd())
        return &pending.value();
    return vgCatalog(root).synths.find(symbol);
}

bool MainWindow::applyPendingSynthTones(SongSession &session, LoadedVoiceGroup *vg)
{
    if (!session.vgSource || !vg)
        return false;
    bool changed = false;
    for (int slot = 0; slot < VOICEGROUP_SIZE; slot++) {
        const VgVoice *v = session.vgSource->voiceAt(slot);
        if (!v || !vgMacroIsDirectSound(v->macro))
            continue;
        const VgSynthDesc *desc = synthDescForSymbol(session.root, v->symbol);
        if (!desc)
            continue;
        // A synth param edit rides the scalar path, so the reload that would
        // rebuild voiceNames never runs — sync the slot's name here or track
        // labels and the browser tree keep showing the pre-edit symbol.
        const QByteArray name = v->symbol.toUtf8();
        if (qstrncmp(vg->voiceNames[slot], name.constData(), VG_VOICE_NAME_LEN - 1) != 0) {
            std::strncpy(vg->voiceNames[slot], name.constData(), VG_VOICE_NAME_LEN - 1);
            vg->voiceNames[slot][VG_VOICE_NAME_LEN - 1] = '\0';
            changed = true;
        }
        ToneData &td = vg->voices[slot];
        // Already sounding these bytes (the loader resolved an on-disk
        // definition, or an earlier patch)? Leave the tone alone.
        if (td.wav && td.wav->size == 0 && td.wav->data) {
            const auto *d = reinterpret_cast<const uint8_t *>(td.wav->data);
            const VgSynthDesc current{d[1] > 2 ? 2 : d[1], d[2], d[3], d[4], d[5]};
            if (current == *desc)
                continue;
        }
        // Never mutate a loader-owned WaveData (shared across voices via its
        // cache): point the tone at a session-owned descriptor instead.
        // Re-patching an installed buffer pokes its bytes in place, which the
        // engine reads every tick — live tweaks sound without a reload.
        std::unique_ptr<SynthToneBuf> &tone = session.synthTones[slot];
        if (!tone) {
            tone = std::make_unique<SynthToneBuf>();
            std::memset(tone.get(), 0, sizeof(SynthToneBuf));
            tone->wd.status = 0x4000;   // loop flag, as the synth header sets
            tone->wd.freq = 0x01058920; // 64-sample period lands on middle C
            tone->wd.size = 0;          // size 0 = synth descriptor
            tone->wd.data = reinterpret_cast<int8_t *>(tone->bytes);
        }
        tone->bytes[0] = 0x80;
        tone->bytes[1] = uint8_t(desc->waveform);
        tone->bytes[2] = uint8_t(desc->baseDuty);
        tone->bytes[3] = uint8_t(desc->dutyStep);
        tone->bytes[4] = uint8_t(desc->modDepth);
        tone->bytes[5] = uint8_t(desc->phase);
        td.wav = &tone->wd;
        changed = true;
    }
    return changed;
}

void MainWindow::swapVoicegroup(SongSession &session, LoadedVoiceGroup *vg, int keepSlot)
{
    // Pending synth definitions aren't on disk, so a fresh load can't have
    // resolved them; patch before anything (views, engine) sees the group.
    applyPendingSynthTones(session, vg);
    session.view->setVoicegroup(nullptr);
    if (&session == m_active) {
        m_vgBrowser->setVoicegroup(nullptr);
        if (m_audioOk)
            m_audio.updateVoicegroup(vg);
        disarmCpuPeak();
    }
    releaseCpuProfileJob(session);
    if (session.voicegroup)
        voicegroup_free(session.voicegroup);
    session.voicegroup = vg;
    session.view->setVoicegroup(vg);
    if (&session == m_active) {
        updateVoicegroupBrowser();
        m_vgBrowser->selectSlot(keepSlot);
    }
}

void MainWindow::cleanupVgPreview()
{
    // Previews are written under the root of the session that made them.
    QSet<QString> roots;
    if (m_project.isOpen())
        roots.insert(m_project.root());
    for (const auto &session : m_sessions) {
        if (!session->root.isEmpty())
            roots.insert(session->root);
    }
    for (const QString &root : roots)
        QDir(root + QStringLiteral("/.porydaw/vgpreview")).removeRecursively();
}

void MainWindow::updateVgDockTitle()
{
    const bool dirty = m_active && m_active->vgSource && m_active->vgSource->dirty();
    m_vgDock->setWindowTitle(dirty ? tr("Voicegroup*") : tr("Voicegroup"));
}

void MainWindow::newVoicegroup()
{
    if (!m_project.isOpen() || (m_active && m_active->bundle))
        return;
    if (!QDir(m_project.root() + QStringLiteral("/sound/voicegroups")).exists()) {
        QMessageBox::information(this, tr("New Voicegroup"),
                                 tr("This project keeps all voicegroups in one file; creating new "
                                    "per-file voicegroups isn't supported for that layout."));
        return;
    }
    VoicegroupSource *activeSource = m_active ? m_active->vgSource.get() : nullptr;

    QDialog dialog(this);
    dialog.setWindowTitle(tr("New Voicegroup"));
    auto *form = new QFormLayout(&dialog);
    auto *nameEdit = new QLineEdit(&dialog);
    nameEdit->setValidator(new QRegularExpressionValidator(
        QRegularExpression(QStringLiteral("[A-Za-z][A-Za-z0-9_]*")), nameEdit));
    form->addRow(tr("Name"), nameEdit);
    auto *sourceCombo = new QComboBox(&dialog);
    if (activeSource)
        sourceCombo->addItem(tr("Copy of %1").arg(QFileInfo(activeSource->filePath()).fileName()),
                             activeSource->filePath());
    sourceCombo->addItem(tr("Empty (dummy template)"), QString());
    form->addRow(tr("Start from"), sourceCombo);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form->addRow(buttons);
    if (dialog.exec() != QDialog::Accepted)
        return;

    const QString name = nameEdit->text().trimmed();
    if (name.isEmpty())
        return;
    // "Copy of" is the active song's own voicegroup, by its -G arg (the
    // helper resolves the file and section; duplicates are refused there).
    const QString copyFromArg = sourceCombo->currentData().toString().isEmpty() || !m_active
                                    ? QString()
                                    : m_active->doc.cfg().voicegroupArg;
    QString error;
    if (!createVoicegroupNamed(name, copyFromArg, &error)) {
        QMessageBox::warning(this, tr("New Voicegroup"), error);
        return;
    }
    if (m_active) {
        // Assign it to the current song right away — the same undoable cfg
        // edit the selector makes; onDocumentChanged performs the swap.
        SongCfg cfg = m_active->doc.cfg();
        cfg.voicegroupArg = QStringLiteral("_") + name;
        m_active->doc.setCfg(cfg);
        statusBar()->showMessage(tr("Created sound/voicegroups/%1.inc and assigned it to %2 "
                                    "(voicegroup_%1).")
                                     .arg(name, m_active->doc.label()),
                                 10000);
    } else {
        statusBar()->showMessage(
            tr("Created sound/voicegroups/%1.inc — assign it with the voicegroup "
               "selector above the instrument list (voicegroup_%1).")
                .arg(name),
            10000);
    }
}

bool MainWindow::maybeSaveSession(SongSession &session)
{
    // Closing or replacing the take's tab: the take commits first, so the
    // tab is dirty when the prompt asks. (Another tab's prompt leaves it be;
    // a dirty one is switched to first, which commits it then.)
    if (&session == m_takeSession)
        finishRecording();
    // Voicegroup edits count as the song's unsaved changes: to the user the
    // song and its voicegroup are one document (a normally-clean undo stack
    // can still leave the voicegroup dirty when a save was refused mid-way).
    if (!session.isDirty())
        return true;
    const bool vgDirty = session.vgSource && session.vgSource->dirty();
    // Show the tab being asked about: Save/Discard for edits the user
    // can't see is a data-loss trap.
    if (&session != m_active && m_tabs->indexOf(session.view) >= 0)
        m_tabs->setCurrentWidget(session.view);
    if (session.draft) {
        // Nothing of a draft is in the project yet: Discard loses the whole
        // song, not just the latest edits. The prompt only confirms the
        // discard; to keep a draft the user cancels and saves it (Ctrl+S or
        // the banner's Save to project).
        QMessageBox box(
            QMessageBox::Question, tr("Unsaved Draft"),
            tr("Are you sure you want to discard this draft of %1?").arg(session.doc.label()),
            QMessageBox::Discard | QMessageBox::Cancel, this);
        // An existing voicegroup the draft edited is shared with other songs:
        // Discard drops those edits too, so say which. (The draft's own new
        // voicegroup is part of the song, like its notes.)
        const bool sharedVgDirty = vgDirty && !session.editsDraftVoicegroup();
        if (sharedVgDirty) {
            // A per-file voicegroup loads by its file name, a section of a
            // monolithic file by its voicegroup_ symbol.
            QString name = session.vgSource->loadName();
            if (name.startsWith(QStringLiteral("voicegroup_")))
                name = name.mid(int(qstrlen("voicegroup_")));
            box.setInformativeText(
                tr("It has unsaved edits to voicegroup %1, which other songs may use; "
                   "discarding drops those edits too.")
                    .arg(name));
        } else {
            box.setInformativeText(tr("It isn't saved to your project yet. Discarding it closes "
                                      "the song for good."));
        }
        // An earlier save that failed partway left files in the project:
        // Discard takes them back (removeDraftLeftovers), so say which.
        // What the project has taken over since (registered, used by
        // another song) stays, and the prompt says that too.
        QStringList kept;
        const QStringList leftovers = draftLeftovers(session, &kept);
        if (!leftovers.isEmpty() || !kept.isEmpty()) {
            QString text = tr("An earlier save that failed partway already wrote into the "
                              "project: %1.")
                               .arg((leftovers + kept).join(QStringLiteral(", ")));
            if (kept.isEmpty())
                text += QLatin1Char(' ') + tr("Discard removes what it wrote.");
            else if (leftovers.isEmpty())
                text += QLatin1Char(' ') + tr("The project uses it by now, so Discard keeps it.");
            else
                text += QLatin1Char(' ') +
                        tr("The project uses %1 by now, so Discard keeps that and removes the "
                           "rest.")
                            .arg(kept.join(QStringLiteral(", ")));
            box.setInformativeText(box.informativeText() + QStringLiteral("\n\n") + text);
        }
        box.setDefaultButton(QMessageBox::Cancel);
        box.setEscapeButton(QMessageBox::Cancel);
        box.exec();
        return box.standardButton(box.clickedButton()) == QMessageBox::Discard;
    }
    const auto choice = QMessageBox::question(
        this, tr("Unsaved Changes"),
        vgDirty ? tr("%1 has unsaved changes (including voicegroup edits). Save them?")
                      .arg(session.doc.label())
                : tr("%1 has unsaved changes. Save them?").arg(session.doc.label()),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (choice == QMessageBox::Cancel)
        return false;
    if (choice == QMessageBox::Save)
        return saveSession(session);
    return true;
}

void MainWindow::saveViewState(SongSession &session)
{
    // Nothing is written for a bundle tab: its root is a throwaway
    // extraction dir, or a bundle folder that opening must not touch.
    // Nor for a draft: nothing outside its tab exists until it is saved.
    if (session.doc.label().isEmpty() || session.bundle || session.draft)
        return;
    ViewSidecar::save(session.root, session.doc.label(), session.view->viewState());
}

void MainWindow::updateWindowTitle()
{
    const QString project = m_project.isOpen() ? QDir(m_project.root()).dirName() : QString();
    if (m_active && m_active->bundle) {
        setWindowTitle(QStringLiteral("%1 — %2 — porydaw")
                           .arg(m_active->doc.label(), QFileInfo(m_active->bundlePath).fileName()));
        setWindowModified(false);
    } else if (m_active && m_active->draft) {
        setWindowTitle(QStringLiteral("%1[*] — %2 — porydaw")
                           .arg(draftTabTitle(m_active->doc.label()), project));
        setWindowModified(true);
    } else if (m_active) {
        setWindowTitle(QStringLiteral("%1[*] — %2 — porydaw").arg(m_active->doc.label(), project));
        setWindowModified(m_active->isDirty());
    } else {
        setWindowTitle(project.isEmpty() ? QStringLiteral("porydaw")
                                         : QStringLiteral("%1 — porydaw").arg(project));
        setWindowModified(false);
    }
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    // Every dirty tab gets its prompt; a Cancel keeps the window open
    // (Saves answered before it have already written, as with any
    // save-all).
    if (!promptToSaveAllSessions()) {
        event->ignore();
        return;
    }
    // Drafts answered Discard: what a failed save of theirs wrote goes.
    for (const auto &session : m_sessions) {
        if (session->draft)
            removeDraftLeftovers(*session);
    }
    for (const auto &session : m_sessions)
        saveViewState(*session);
    cleanupVgPreview();
    if (m_persistSession) {
        QSettings settings;
        settings.setValue(QStringLiteral("windowGeometry"), saveGeometry());
        settings.setValue(QStringLiteral("windowState"), saveState());
        settings.setValue(QStringLiteral("songFilterText"), m_songList->searchText());
        settings.setValue(QStringLiteral("songFilterSort"), m_songList->sortIndex());
        settings.setValue(QStringLiteral("songFilterCategory"), m_songList->categoryPrefix());
    }
    event->accept();
}

// QLabel::setText repaints even for identical text, so both status
// updaters compare against the last applied value and only touch the
// widgets on change. Nothing else writes these labels, so the caches
// cannot go stale.
void MainWindow::updateTimeLabel()
{
    const bool loaded = m_audioOk && m_active && m_audio.songLoaded();
    const QString text =
        loaded ? QStringLiteral("%1 / %2").arg(formatTime(m_audio.targetPlayheadSamples()),
                                               formatTime(m_audio.timeline()->lengthSamples))
               : QStringLiteral("--:--.- / --:--.-");
    if (text == m_lastTimeText)
        return;
    m_lastTimeText = text;
    m_timeLabel->setText(text);
}

void MainWindow::updatePolyStatus()
{
    PolyStatusSnapshot status;
    status.loaded = m_audioOk && m_active && m_audio.songLoaded();
    if (status.loaded) {
        status.activePcm = m_audio.activePcmChannels();
        status.maxPcm = m_audio.maxPcmChannels();
        status.activeCgb = m_audio.activeCgbChannels();
        status.lostTotal = m_audio.polyLostTotal();
        status.cpuPlaying = m_audio.transport() == Transport::Playing;
        status.cpu = m_audio.cpuSnapshot();
        // Stopped or paused there is no reading: the idle frames' cost must
        // not make every tick a change.
        if (!status.cpuPlaying) {
            status.cpu.valid = false;
            std::fill(std::begin(status.cpu.last), std::end(status.cpu.last), 0);
        }
        // No peak until the song has played (D8): before the first play,
        // after a Reset while stopped, or after a change that cleared it.
        if (!cpuPeakShown()) {
            status.cpu.peakValid = false;
            status.cpu.peakAtSeconds = -1.0;
            std::fill(std::begin(status.cpu.peak), std::end(status.cpu.peak), 0);
        }
        status.cpuBudget = m_cpuBudgetCycles;
        status.mixRate = int(m_engineSettings.pcmMixRate + 0.5f);
        status.hqMixer = m_engineSettings.hqMixer;
    }
    if (m_lastPolyStatus && *m_lastPolyStatus == status)
        return;
    m_lastPolyStatus = status;

    if (!status.loaded) {
        m_pcmValueLabel->clear();
        m_cgbValueLabel->clear();
        m_polyLostLabel->clear();
        m_polyLostSeparator->hide();
        m_polyLostLabel->hide();
        m_polyLostCaption->hide();
        m_cpuValueLabel->clear();
        m_polyMeter->hide();
        return;
    }

    // The CPU readout: percent of the VBlank window (D1), "--" with no
    // reading (stopped, paused, or no full frame costed yet).
    const bool cpuReading = status.cpuPlaying && status.cpu.valid;
    const int32_t cpuTotal = status.cpu.last[AudioEngine::CpuTotal];
    m_cpuValueLabel->setText(cpuReading
                                 ? QStringLiteral("%1%").arg(std::lround(
                                       double(cpuTotal) * 100.0 / double(status.cpu.vblankCycles)))
                                 : QStringLiteral("--"));
    const int level = cpuReading ? cpuLevel(cpuTotal, status.cpuBudget) : 0;
    const QString levelName = level == 2   ? QStringLiteral("over")
                              : level == 1 ? QStringLiteral("warn")
                                           : QString();
    if (m_cpuValueLabel->property("cpuLevel").toString() != levelName) {
        m_cpuValueLabel->setProperty("cpuLevel", levelName);
        // Property selectors are matched at polish time.
        m_cpuValueLabel->style()->unpolish(m_cpuValueLabel);
        m_cpuValueLabel->style()->polish(m_cpuValueLabel);
    }
    const QString cpuTip = cpuToolTip(status);
    m_cpuCaption->setToolTip(cpuTip);
    m_cpuValueLabel->setToolTip(cpuTip);

    m_pcmValueLabel->setText(QStringLiteral("%1/%2").arg(status.activePcm).arg(status.maxPcm));
    m_cgbValueLabel->setText(QStringLiteral("%1/4").arg(status.activeCgb));
    const bool hasLost = status.lostTotal > 0;
    m_polyLostLabel->setText(hasLost ? QString::number(status.lostTotal) : QString());
    m_polyLostSeparator->setVisible(hasLost);
    m_polyLostLabel->setVisible(hasLost);
    m_polyLostCaption->setVisible(hasLost);
    m_polyMeter->show();
}

bool MainWindow::cpuPeakShown()
{
    if (m_audioOk && m_audio.transport() == Transport::Playing)
        m_cpuPeakArmed = true;
    return m_cpuPeakArmed;
}

void MainWindow::disarmCpuPeak()
{
    if (!m_audioOk || m_audio.transport() != Transport::Playing)
        m_cpuPeakArmed = false;
}

int MainWindow::cpuLevel(int32_t total, int32_t budgetCycles)
{
    return CpuPanel::level(total, budgetCycles);
}

int32_t MainWindow::loadCpuBudgetCycles()
{
    QSettings settings;
    if (!settings.contains(kCpuBudgetKey) && settings.contains(kCpuBudgetLegacyPercentKey)) {
        // The one migration: percent of the VBlank window, rounded to the
        // nearest cycle. 100 was the old default (and what its Restore
        // Defaults wrote), so it means "at the default": the new default
        // stands, nothing written. An unreadable value is dropped likewise.
        bool ok = false;
        const int64_t percent = settings.value(kCpuBudgetLegacyPercentKey).toInt(&ok);
        if (ok && percent != 100) {
            const int64_t cycles = (percent * M4A_VBLANK_CYCLES + 50) / 100;
            settings.setValue(kCpuBudgetKey,
                              int(std::clamp<int64_t>(cycles, AudioSettingsPage::kCpuBudgetMin,
                                                      AudioSettingsPage::kCpuBudgetMax)));
        }
        settings.remove(kCpuBudgetLegacyPercentKey);
    }
    return std::clamp(settings.value(kCpuBudgetKey, AudioSettingsPage::kCpuBudgetDefault).toInt(),
                      AudioSettingsPage::kCpuBudgetMin, AudioSettingsPage::kCpuBudgetMax);
}

void MainWindow::updateCpuPanel()
{
    if (!m_cpuPanel)
        return;
    CpuPanel::Reading reading;
    if (m_lastPolyStatus && m_lastPolyStatus->loaded) {
        const PolyStatusSnapshot &status = *m_lastPolyStatus;
        reading.loaded = true;
        reading.playing = status.cpuPlaying;
        reading.cpu = status.cpu;
        reading.budgetCycles = status.cpuBudget;
        reading.mixRate = status.mixRate;
        reading.maxPcm = status.maxPcm;
        reading.hqMixer = status.hqMixer;
        // The last ten seconds of playback; kept while stopped, until the
        // next play from stop clears it with the peak, and hidden with the
        // peak (a Reset or a Settings change while stopped).
        if (status.cpuPlaying || cpuPeakShown())
            m_audio.cpuHistory(reading.history);
    } else {
        reading.budgetCycles = m_cpuBudgetCycles;
    }
    m_cpuPanel->setReading(reading);
}

QString MainWindow::cpuToolTip(const PolyStatusSnapshot &status) const
{
    const AudioEngine::CpuSnapshot &cpu = status.cpu;
    const QLocale locale;
    const auto cycles = [&](int32_t n) { return tr("%1 cycles").arg(locale.toString(n)); };
    const auto percent = [&](int64_t n) {
        return tr("%1%").arg(std::lround(double(n) * 100.0 / double(cpu.vblankCycles)));
    };
    QStringList lines;
    lines << tr("Estimated GBA CPU time of the sound driver (m4aSoundMain) per frame");
    if (status.cpuPlaying && cpu.valid) {
        lines << tr("Last frame: %1, %2 of the VBlank window")
                     .arg(cycles(cpu.last[AudioEngine::CpuTotal]),
                          percent(cpu.last[AudioEngine::CpuTotal]));
        lines << tr("  Sequencer: %1%2")
                     .arg(cycles(cpu.last[AudioEngine::CpuSequencer]),
                          cpu.estimated ? tr(" (estimated)") : QString());
        lines << tr("  CGB: %1").arg(cycles(cpu.last[AudioEngine::CpuCgb]));
        lines << tr("  Mixer: %1").arg(cycles(cpu.last[AudioEngine::CpuMixer]));
    } else {
        lines << (status.cpuPlaying ? tr("No reading yet.") : tr("Shown while the song plays."));
    }
    if (cpu.peakValid)
        lines << tr("Peak since playback started: %1, %2%3 (a change of mix rate, mixer or "
                    "voicegroup starts it over)")
                     .arg(cycles(cpu.peak[AudioEngine::CpuTotal]),
                          percent(cpu.peak[AudioEngine::CpuTotal]),
                          cpu.peakAtSeconds >= 0.0
                              ? tr(" at %1").arg(CpuPanel::songTime(cpu.peakAtSeconds))
                              : QString());
    lines << tr("Budget: %1, %2 of the VBlank window, set in Settings → Audio; amber above it")
                 .arg(cycles(status.cpuBudget), percent(status.cpuBudget));
    lines << tr("VBlank window: %1 = 100%; red past it, where the sound driver eats into the "
                "frame")
                 .arg(cycles(cpu.vblankCycles));
    lines << tr("Whole frame: %1 = %2, for scale")
                 .arg(cycles(cpu.frameCycles), percent(cpu.frameCycles));
    lines << tr("%1 Hz mix rate, %2 PCM channels, %3")
                 .arg(status.mixRate)
                 .arg(status.maxPcm)
                 .arg(status.hqMixer ? tr("HQ mixer") : tr("stock mixer"));
    return lines.join(QLatin1Char('\n'));
}

void MainWindow::uiTick()
{
    updateTimeLabel();
    updatePolyStatus();
#ifdef PORYDAW_SCRIPTING
    m_scriptHost->tick();
#endif

    if (m_audioOk && m_active && m_audio.songLoaded() && m_polyDock->isVisible()) {
        AudioEngine::PolySnapshot snap;
        m_audio.polySnapshot(&snap);
        m_polyPanel->updateSnapshot(snap);
    }
    if (m_cpuDock->isVisible())
        updateCpuPanel();
    // Safety net for transport transitions no handler observed (the engine
    // stopping on its own while the playhead timer is idle): cheap no-op
    // setEnabled calls at the status cadence.
    updateTransportActions();
}

void MainWindow::publishLiveTarget()
{
    const bool songLoaded = m_audioOk && m_active && m_audio.songLoaded();
    int track = songLoaded ? m_active->view->selectedTrack() : -1;
    // A take keeps the keyboard on the track it records into: a selection
    // change mid-take neither moves the sound nor ends the held notes.
    if (songLoaded && m_takeSession == m_active)
        track = m_take.track();
    if (track >= 0)
        m_audio.setLiveModMax(m_active->view->laneDisplayMax(track, 0x01));
    // A program change past the voicegroup's last voice line is ignored
    // (J3). Without a parsed source every slot counts: the engine's table
    // always has 128.
    m_audio.setLiveVoiceCount(songLoaded && m_active->vgSource ? m_active->vgSource->voiceCount()
                                                               : VOICEGROUP_SIZE);
    m_audio.setLiveTarget(track);
    // Whether Record can start depends on the selection too.
    syncRecordAction();
    updateVirtualKeyboardTarget();
}

void MainWindow::updateVirtualKeyboardTarget()
{
    if (!m_virtualKeyboard)
        return;
    // What the keyboard plays into (D9): the take's track while recording,
    // else the selected one, with its voice at the edit cursor. Not the
    // header's instrumentLabel: that follows the playhead while playing,
    // which this line would only catch on the next selection or cursor
    // move, and then keep after the stop.
    const MidiTimeline *timeline = m_active ? m_active->view->timeline() : nullptr;
    if (!timeline) {
        m_virtualKeyboard->setTarget(tr("No song open"));
        return;
    }
    int track = m_active->view->selectedTrack();
    if (m_takeSession == m_active)
        track = m_take.track();
    if (track < 0 || track >= 16) {
        m_virtualKeyboard->setTarget(tr("No track selected"));
        return;
    }
    QString name = timeline->tracks[track].name;
    if (name.isEmpty())
        name = tr("Track %1").arg(track + 1);
    m_virtualKeyboard->setTarget(
        QStringLiteral("%1 · %2 — %3")
            .arg(track + 1)
            .arg(name, m_active->view->instrumentLabelAt(track, m_active->view->editCursorTick())));
}

void MainWindow::restoreVirtualKeyboard()
{
    if (QSettings().value(kVirtualKeyboardVisibleKey, false).toBool()) {
        m_restoringVirtualKeyboard = true;
        m_virtualKeyboardAction->setChecked(true);
        m_restoringVirtualKeyboard = false;
    }
}

void MainWindow::syncLiveSettings()
{
    m_audio.setLivePlay(m_midiInput->livePlay());
    m_audio.setLiveFixedVelocity(m_midiInput->fixedVelocity());
    m_audio.setLiveRoutes(m_midiInput->routes().packed());
}

void MainWindow::syncMidiControls()
{
    const SongView::MidiControls controls = midiControlsOf(*m_midiInput);
    for (const auto &session : m_sessions)
        session->view->setMidiControls(controls);
}

void MainWindow::syncLearnEscFilter()
{
    // Any learn, the Settings page's too (the gutter's caption says Esc
    // cancels): Esc in this window or a floating dock cancels it while it
    // runs (see eventFilter). Installing again only moves it to the front.
    if (m_midiInput->learnLane() != MidiRoutes::kNone)
        qApp->installEventFilter(this);
    else
        qApp->removeEventFilter(this);
}

void MainWindow::startLaneLearn(int lane)
{
    m_midiInput->startLearn(lane);
    // Set after the start: the learn it replaced (another lane's, or the
    // Settings page's) was cancelled on the way, and that isn't this one.
    m_laneLearn = m_midiInput->learnLane() == lane;
    if (!m_laneLearn)
        return;
    statusBar()->showMessage(
        tr("Move the knob, slider or button that should drive %1. Esc cancels.")
            .arg(MidiRoutes::laneName(lane)),
        MidiInput::kLearnTimeoutMs);
}

void MainWindow::showLaneLearnResult(const QString &message)
{
    const int serial = ++m_laneLearnResultSerial;
    if (message.isEmpty()) {
        if (m_takeSession)
            showRecordingStatus();
        else
            statusBar()->clearMessage();
        return;
    }
    statusBar()->showMessage(message, kLaneLearnResultMs);
    if (!m_takeSession)
        return;
    // Only if the take still runs and nothing newer has replaced the
    // message (it may have timed out already, or be about to).
    QTimer::singleShot(kLaneLearnResultMs, this, [this, serial, message] {
        const QString now = statusBar()->currentMessage();
        if (m_takeSession && serial == m_laneLearnResultSerial && (now.isEmpty() || now == message))
            showRecordingStatus();
    });
}

void MainWindow::pollLiveKeys()
{
    uint64_t lo = 0, hi = 0;
    if (m_audioOk)
        m_audio.liveHeldKeys(&lo, &hi);
    if (m_active)
        m_active->view->setLiveHeldKeys(lo, hi);
    // One report per poll, however many arrived since the last.
    const uint32_t ignored = m_audioOk ? m_audio.liveIgnoredProgram() : 0;
    if (ignored != m_liveIgnoredSeen) {
        m_liveIgnoredSeen = ignored;
        m_liveIgnoredReports++;
        const int voices = int(ignored >> 8 & 0xFF); // the count it was ignored against
        statusBar()->showMessage(
            voices > 0 ? tr("Program change %1 ignored: this voicegroup's voices are 0–%2.")
                             .arg(ignored & 0x7F)
                             .arg(voices - 1)
                       : tr("Program change %1 ignored: this voicegroup has no voices.")
                             .arg(ignored & 0x7F),
            5000);
    }
    // About half a second of nothing held and no input: stop polling until
    // the next activity.
    if (lo || hi)
        m_liveKeysIdleTicks = 0;
    else if (++m_liveKeysIdleTicks >= 30)
        m_liveKeysTimer->stop();
}

void MainWindow::synchronizePlayhead()
{
    const bool songLoaded = m_audioOk && m_active && m_audio.songLoaded();
    const bool playing = songLoaded && m_audio.transport() == Transport::Playing;
    const int uiInterval = playing ? kPlaybackUiIntervalMs : kIdleUiIntervalMs;
    if (m_uiTimer->interval() != uiInterval)
        m_uiTimer->setInterval(uiInterval);

    // After a Pause or Stop, a callback already rendering when it landed
    // still plays its block and moves the playhead after the read below:
    // keep syncing until the engine has applied it (or has stalled), or the
    // playhead stays a block behind the engine until the next play or seek.
    bool settling = songLoaded && !playing && m_audio.transportPending();
    if (settling && !m_transportSettleClock.isValid())
        m_transportSettleClock.start();
    else if (settling && m_transportSettleClock.hasExpired(kTransportSettleTimeoutMs)) {
        qWarning("playhead: the audio device did not apply a Pause or Stop within %lld ms "
                 "(stalled?); showing the playhead as it stands",
                 static_cast<long long>(kTransportSettleTimeoutMs));
        settling = false;
    }
    if (!settling)
        m_transportSettleClock.invalidate();

    if (!songLoaded) {
        // This also runs synchronously from activateSession(nullptr).
        m_playheadTimer->stop();
        m_companion->setPlaying(false);
        return;
    }

    if (m_takeSession) {
        // The engine stopped under the take (a punch take past its out
        // point's tail, a device error, an unload): the take ends with it.
        if (!playing)
            finishRecording();
        else
            drainCapture();
        // The count-in is over: the song (and the take) started. Only over
        // the count-in's own line: another message (a lane Learn's prompt)
        // stays, and brings the recording status back itself.
        if (m_countInShown && !m_audio.countingIn()) {
            if (statusBar()->currentMessage() == m_countInText)
                showRecordingStatus();
            else
                m_countInShown = false;
        }
    }
    const bool playheadTimerWasActive = m_playheadTimer->isActive();
    // A seek still pending (it lands within an audio period) shows its
    // target: the editCursorMoved connect already put the view there.
    const uint64_t playhead = m_audio.targetPlayheadSamples();
    m_active->view->setPlayheadSample(playhead, playing);
    syncRecordingPreview();
    syncCompanion(playhead, playing);
#ifdef PORYDAW_SCRIPTING
    m_scriptHost->tick();
#endif
    if (playing || settling) {
        if (!m_playheadTimer->isActive())
            m_playheadTimer->start();
    } else {
        m_playheadTimer->stop();
        if (playheadTimerWasActive)
            updateTransportActions();
    }
}

void MainWindow::chooseCompanionImage()
{
    QSettings settings;
    QString startDir = QFileInfo(settings.value(kCompanionImageKey).toString()).absolutePath();
    if (startDir.isEmpty() || !QDir(startDir).exists())
        startDir = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    QStringList patterns;
    for (const QByteArray &format : QImageReader::supportedImageFormats())
        patterns << QStringLiteral("*.") + QString::fromLatin1(format);
    const QString filter = tr("Images (%1)").arg(patterns.join(QLatin1Char(' ')));
    const QString path =
        QFileDialog::getOpenFileName(this, tr("Choose Companion Image"), startDir, filter);
    if (path.isEmpty())
        return;
    if (!m_companion->setCustomImage(path)) {
        QMessageBox::warning(
            this, tr("Companion Image"),
            tr("Couldn't read %1 as an image.").arg(QDir::toNativeSeparators(path)));
        return;
    }
    settings.setValue(kCompanionImageKey, path);
}

void MainWindow::syncCompanion(uint64_t playhead, bool playing)
{
    m_companion->setPlaying(playing);
    if (!playing)
        return;
    // A loop wrap (the playhead jumping backwards) earns a Spin. A user
    // seek backwards lands here too, which is fine — it's a party trick,
    // not a metric.
    if (m_companionLastSample != UINT64_MAX && playhead < m_companionLastSample)
        m_companion->cueSpin();
    m_companionLastSample = playhead;

    const MidiTimeline *timeline = m_audio.timeline();
    const double tick = timeline->tickForSample(playhead);
    double bpm = SongDocument::kTempoDefault;
    for (const TempoPoint &p : timeline->tempoMap) {
        if (double(p.tick) > tick)
            break;
        bpm = p.bpm;
    }
    // bpm counts quarter notes; the companion dances to the meter's beat.
    const MidiTimeline::BarPosition pos = timeline->barPositionForTick(tick);
    const double beatsPerMinute =
        bpm * double(std::max<uint32_t>(timeline->ticksPerBeat, 1)) / double(pos.beatTicks);
    m_companion->sync(pos.bar, pos.beatsPerBar, beatsPerMinute, m_audio.activePcmChannels(),
                      m_audio.maxPcmChannels(), m_audio.activeCgbChannels());
}

void MainWindow::startPlayback(bool fromEditCursor, int countInBars, int64_t startTick)
{
    if (!m_audioOk || !m_active || !m_audio.songLoaded())
        return;
    const bool stopped = m_audio.transport() == Transport::Stopped;
    const bool seekToCursor = fromEditCursor || stopped;
    uint64_t target = 0;
    if (seekToCursor) {
        const MidiTimeline *timeline = m_audio.timeline();
        uint64_t cursor =
            stopped && startTick >= 0 ? uint64_t(startTick) : m_active->view->editCursorTick();
        target = timeline->sampleForTick(cursor);
        if (stopped && countInBars > 0) {
            // A start at or past the loop end wraps to the loop start at
            // once (TimelinePlayer::settleWrap), so the song really starts
            // there: count in to that, at its tempo and meter.
            if (m_audio.loopEnabled() && timeline->hasLoop() && target >= timeline->loopEndSample) {
                cursor = timeline->loopStartTick;
                target = timeline->loopStartSample;
            }
            m_audio.playWithCountIn(target, timeline->clickGrid.countIn(cursor, countInBars));
        } else {
            m_audio.seek(target);
            m_audio.play();
        }
    } else {
        m_audio.play();
    }
    // The companion greets every Play with a Spin on the first downbeat.
    m_companion->cueSpin();
    updateTransportActions();
    synchronizePlayhead();
    // The seek lands within one audio period; show its target now rather
    // than the stale engine playhead synchronizePlayhead just read.
    if (seekToCursor)
        m_active->view->setPlayheadSample(target, true);
}

void MainWindow::pausePlayback()
{
    finishRecording();
    m_audio.pause();
    updateTransportActions();
    synchronizePlayhead();
}

void MainWindow::stopPlayback()
{
    // The take commits first, while the engine still holds its song.
    finishRecording();
    m_audio.stop();
    updateTransportActions();
    synchronizePlayhead();
    // Stop rewinds the engine to 0, but the playhead belongs back at the
    // edit cursor (the next Play starts there anyway). Seek the engine so
    // its reported position agrees, and show the target now: the seek lands
    // within one audio period and the playhead timer is no longer running
    // to pick it up.
    if (m_audioOk && m_active && m_audio.songLoaded()) {
        const uint64_t target = m_audio.timeline()->sampleForTick(m_active->view->editCursorTick());
        m_audio.seek(target);
        m_active->view->setPlayheadSample(target, false);
    }
}

void MainWindow::updateTransportActions()
{
    const bool loaded = m_audioOk && m_audio.songLoaded();
    const Transport t = m_audio.transport();
    m_goToStartAction->setEnabled(loaded);
    m_playAction->setEnabled(loaded && t != Transport::Playing);
    m_playPauseAction->setEnabled(loaded);
    m_pauseAction->setEnabled(loaded && t == Transport::Playing);
    m_stopAction->setEnabled(loaded && t != Transport::Stopped);
    m_loopAction->setEnabled(loaded);
    syncRecordAction();
}

void MainWindow::drainSurface()
{
    MidiTapMsg msg;
    while (m_midiInput->popSurface(&msg)) {
        if (const std::optional<SurfaceEvent> event = mcu::decode(msg))
            onSurfaceEvent(*event);
    }
}

void MainWindow::onSurfaceEvent(const SurfaceEvent &event)
{
    // Only a release ends a hold (J3), and it always may, even under a
    // modal dialog that opened while the button was down.
    if (!event.pressed) {
        if ((event.kind == SurfaceEvent::Rewind && m_surfaceRepeatDir < 0) ||
            (event.kind == SurfaceEvent::FastForward && m_surfaceRepeatDir > 0))
            stopSurfaceRepeat();
        if (event.kind == SurfaceEvent::Punch)
            m_surfacePunchHeld &= ~surfacePunchBit(event.note);
        return;
    }
    // One press of the KeyLab's Punch button sends two notes (docs/punch/
    // PLAN.md §3): only the first of a press toggles, while the other is
    // still held the second does nothing. Counted even under a modal
    // dialog, so a partner arriving after it closes doesn't toggle either.
    if (event.kind == SurfaceEvent::Punch) {
        const uint8_t wasHeld = m_surfacePunchHeld;
        m_surfacePunchHeld |= surfacePunchBit(event.note);
        if (wasHeld)
            return;
    }
    // As the keyboard's shortcuts are (J5). The window being in the
    // background doesn't matter: that's what a hardware transport is for.
    if (QApplication::activeModalWidget())
        return;
    // Each goes through the toolbar's own action, so its enabled state
    // decides (J4): trigger() does nothing on a disabled action.
    const auto press = [](QAction *action) {
        if (action && action->isEnabled())
            action->trigger();
    };
    switch (event.kind) {
    case SurfaceEvent::Play:
        // Play/Pause: Play when stopped (from the edit cursor) or paused
        // (resuming), Pause while playing.
        press(m_audio.transport() == Transport::Playing ? m_pauseAction : m_playAction);
        break;
    case SurfaceEvent::Stop:
        // Stop while already stopped goes to the start (Stop is disabled
        // then).
        press(m_audio.transport() == Transport::Stopped ? m_goToStartAction : m_stopAction);
        break;
    case SurfaceEvent::Record:
        // Hidden (no keyboard port) it is disabled too (syncRecordAction),
        // so a surface alone never records. Unavailable, the press says
        // why: the button on the keyboard has no tooltip.
        if (m_recordAction->isEnabled())
            m_recordAction->trigger();
        else
            explainRecordUnavailable();
        break;
    case SurfaceEvent::Cycle:
        press(m_loopAction);
        break;
    case SurfaceEvent::Click:
        // The metronome (docs/metronome/PLAN.md M10). Its LED stays dark:
        // porydaw sends nothing back to a surface.
        press(m_metronomeAction);
        break;
    case SurfaceEvent::Punch:
        // As the toolbar's toggle: a take already recording keeps the mode
        // it started in. Hidden with Record (no keyboard port), it is
        // disabled too and says why, as Record does.
        if (m_punchAction->isEnabled())
            m_punchAction->trigger();
        else
            explainRecordUnavailable();
        break;
    case SurfaceEvent::Save:
        press(m_saveAction);
        break;
    case SurfaceEvent::Undo:
        // Not while a text field has focus: Ctrl+Z there undoes its text,
        // and the document mustn't change under an open editor. With
        // porydaw in the background the app has no focus widget, but each
        // window keeps the one it will give focus back to.
        if (const QWidgetList windows = QApplication::topLevelWidgets();
            std::any_of(windows.begin(), windows.end(), [](QWidget *window) {
                QWidget *focus = window->isVisible() ? window->focusWidget() : nullptr;
                return qobject_cast<QLineEdit *>(focus) || qobject_cast<QAbstractSpinBox *>(focus);
            }))
            break;
        press(m_undoAction);
        break;
    case SurfaceEvent::Rewind:
    case SurfaceEvent::FastForward:
        if (!m_active)
            break;
        m_surfaceRepeatDir = event.kind == SurfaceEvent::Rewind ? -1 : 1;
        m_surfaceRepeats = 0;
        surfaceStep(m_surfaceRepeatDir, /*bars=*/true);
        m_surfaceRepeat->start(kSurfaceRepeatDelayMs);
        break;
    case SurfaceEvent::Jog:
        surfaceStep(event.delta, /*bars=*/false);
        break;
    }
}

void MainWindow::surfaceStep(int steps, bool bars)
{
    if (!m_active || !m_active->view->timeline())
        return;
    SongView *view = m_active->view;
    const bool stopped =
        !m_audioOk || !m_audio.songLoaded() || m_audio.transport() == Transport::Stopped;
    // While playing or paused the edit cursor is where playback started, so
    // stepping from it would jump back; the view's playhead already shows a
    // seek's target before the engine lands there, so held repeats chain.
    uint64_t from = stopped ? view->editCursorTick()
                            : uint64_t(std::max<long long>(0, std::llround(view->playheadTick())));
    // Back while playing: the playhead has moved on from where the last step
    // landed, and stepping back from it would land on that same line again
    // (a held Rewind replaying one bar's start). Soon after a step, go back
    // from where it landed. Only while the playhead is still within a bar
    // of it: a seek made some other way (a ruler click) since isn't undone.
    if (!stopped && steps < 0 && m_surfaceLastSession == m_active && m_surfaceLastStep.isValid() &&
        m_surfaceLastStep.elapsed() < kSurfaceChainMs &&
        from <= view->timeline()->stepGridLines(m_surfaceLastTo, 1, /*bars=*/true))
        from = std::min(from, m_surfaceLastTo);
    uint64_t to = view->timeline()->stepGridLines(from, steps, bars);
    // Forward stops at the song's end (or where the cursor already is past
    // it): beyond is silence, off the scrollable view.
    if (steps > 0)
        to = std::min(to, std::max(from, view->timeline()->lengthTicks));
    m_surfaceLastTo = to;
    m_surfaceLastSession = m_active;
    m_surfaceLastStep.start();
    // Seeks playback when it isn't stopped (the editCursorMoved connect),
    // which a take sees as a Boundary.
    view->commitEditCursor(to);
    // Playing, the view follows the playhead (or stays put by choice).
    if (m_audio.transport() != Transport::Playing)
        view->ensureTickVisible(to);
}

void MainWindow::surfaceRepeatTick()
{
    if (m_surfaceRepeatDir == 0) {
        m_surfaceRepeat->stop();
        return;
    }
    m_surfaceRepeats++;
    m_surfaceRepeat->setInterval(kSurfaceRepeatIntervalMs);
    // Held under a modal dialog: wait (its release still ends the hold).
    if (QApplication::activeModalWidget())
        return;
    const int bars = m_surfaceRepeats >= kSurfaceRepeatFastAfter ? 2 : 1;
    surfaceStep(m_surfaceRepeatDir * bars, /*bars=*/true);
}

uint8_t MainWindow::surfacePunchBit(uint8_t note)
{
    return note == mcu::kPunchReplace ? 2 : 1;
}

void MainWindow::stopSurfaceRepeat()
{
    m_surfaceRepeatDir = 0;
    m_surfaceRepeats = 0;
    if (m_surfaceRepeat)
        m_surfaceRepeat->stop();
}

QString MainWindow::recordUnavailableReason() const
{
    if (m_midiInput->openKeyboardPorts().isEmpty())
        return tr("Connect a MIDI keyboard to record.");
    if (!m_audioOk)
        return tr("Recording needs an audio device.");
    if (!m_active || !m_audio.songLoaded())
        return tr("Open a song to record into.");
    if (m_active->doc.isLocked())
        return tr("This song is read-only. Import the bundle to record into it.");
    // A selection on a track the song doesn't have (a song with no used
    // tracks falls back to track 1) has nowhere to put notes.
    const int track = m_active->view->selectedTrack();
    if (track < 0 || m_active->doc.smfTrackFor(track) < 0)
        return tr("Select one of the song's tracks to record into.");
    // No silent fallback to overdub (P3): the range is the selection.
    if (m_punchAction->isChecked() && !m_active->view->timeSelection().active())
        return tr("Punch recording needs a time selection.");
    return QString();
}

void MainWindow::syncRecordAction()
{
    if (!m_recordAction)
        return;
    const bool recording = m_takeSession != nullptr;
    const QString why = recording ? QString() : recordUnavailableReason();
    m_recordAction->setChecked(recording);
    m_recordAction->setEnabled(recording || why.isEmpty());
    // No keyboard port, no button: there is nothing it could record (a
    // control surface's notes never reach a take). (A hidden action's
    // shortcut is off too.) A take whose keyboard went away
    // keeps it, so the take can still be stopped from it.
    m_recordAction->setVisible(recording || !m_midiInput->openKeyboardPorts().isEmpty());
    // The reason shows on hover, in the tooltip and the status bar.
    const QString tip =
        !why.isEmpty() ? tr("Record\n%1").arg(why)
        : m_punchAction->isChecked()
            ? tr("Punch record from the MIDI keyboard into the selected track's time selection")
            : tr("Record from the MIDI keyboard into the selected track");
    if (m_recordAction->toolTip() != tip) {
        m_recordAction->setToolTip(tip);
        m_recordAction->setStatusTip(why);
    }
    // Punch only matters to Record: shown with it (a take whose keyboard
    // went away keeps both). A hidden action is disabled too (Qt), as
    // Record is, so a control surface's Punch button does nothing without a
    // keyboard.
    if (m_punchAction)
        m_punchAction->setVisible(m_recordAction->isVisible());
}

void MainWindow::explainRecordUnavailable()
{
    syncRecordAction();
    const QString why = recordUnavailableReason();
    if (!why.isEmpty())
        statusBar()->showMessage(why, 6000);
}

uint64_t MainWindow::recordingLatencySamples() const
{
    const int ms = m_midiInput->latencyMs();
    if (ms == MidiInput::kLatencyAuto)
        return m_audioOk ? m_audio.recordingAutoLatencySamples() : 0;
    return uint64_t(std::llround(double(std::max(ms, 0)) * m_audio.sampleRate() / 1000.0));
}

void MainWindow::toggleRecord()
{
    // Record again during the count-in cancels it, as Stop does: there is
    // nothing to punch out of yet.
    if (m_takeSession && m_audio.countingIn())
        stopPlayback();
    else if (m_takeSession)
        finishRecording();
    else
        beginRecording();
}

void MainWindow::beginRecording()
{
    const QString why = recordUnavailableReason();
    if (!why.isEmpty()) {
        statusBar()->showMessage(why, 6000);
        syncRecordAction();
        return;
    }
    const int track = m_active->view->selectedTrack();
    // A fresh generation, so a late event from an earlier take (a callback
    // still in flight at its punch-out) is told apart.
    if (++m_captureGeneration == 0)
        m_captureGeneration = 1;
    m_take.begin(track, m_captureGeneration);
    if (m_punchAction->isChecked()) {
        // The punch range is latched now (P2): moving the selection
        // mid-take moves nothing. Its scope is ignored; the take goes to
        // the selected track.
        const SongView::TimeSelection &sel = m_active->view->timeSelection();
        m_take.setPunchWindow(sel.startTick, sel.endTick);
        m_active->view->setPunchLatch(sel.startTick, sel.endTick);
        // The track's old part there goes silent while the take records
        // (P9), from where the take begins: before the arm, which it rides.
        m_audio.setPunchMask(m_captureGeneration, track, sel.startTick, sel.endTick);
    } else {
        // An overdub: no punch tint while it records, whatever the toggle.
        m_active->view->setOverdubLatch();
    }
    m_takeSession = m_active;
    m_takeLaneBefore = TakeLaneBefore(); // another document may sit at the same address
    m_takeDropsAtStart = m_audio.captureDropped();
    drainCapture(); // leftovers: stale, the take ignores them
    // Armed before play(), so the first notes after the start are caught.
    m_audio.armCapture(m_captureGeneration);
    publishLiveTarget();
    // From the edit cursor when stopped, after the count-in (M5); resumes a
    // pause at once. While playing it records at once, or for a punch take
    // arms: only the window is kept (P10), so a take armed past it records
    // on a later loop pass or not at all. A punch take from Stopped starts
    // the count-in's bars before punch-in instead, as its pre-roll with the
    // song audible and no clicks (P4); from a pause it resumes there, as any
    // take does.
    if (m_audio.transport() == Transport::Stopped && m_take.punching())
        startPlayback(
            false, 0,
            int64_t(m_audio.timeline()->preRollStartTick(m_take.punchWindowIn(), m_countInBars)));
    else if (m_audio.transport() != Transport::Playing)
        startPlayback(false, m_take.punching() ? 0 : m_countInBars);
    showRecordingStatus();
    syncRecordAction();
}

void MainWindow::showRecordingStatus()
{
    m_countInShown = false;
    if (!m_takeSession)
        return;
    const int track = m_take.track();
    const QString name = m_takeSession->doc.trackName(track);
    const QString target = name.isEmpty() ? tr("Track %1").arg(track + 1)
                                          : QStringLiteral("%1: %2").arg(track + 1).arg(name);
    m_countInShown = m_audio.countingIn();
    const bool punch = m_take.punching();
    // A punch take never counts in: its count-in bars are the pre-roll.
    m_countInText =
        m_countInShown ? tr("Counting in… then recording into %1").arg(target) : QString();
    statusBar()->showMessage(m_countInShown ? m_countInText
                             : punch        ? tr("Punch recording into %1…").arg(target)
                                            : tr("Recording into %1…").arg(target));
}

void MainWindow::drainCapture()
{
    CaptureEvent ev;
    while (m_audioOk && m_audio.popCapture(&ev))
        m_take.push(ev);
}

namespace {

// The take's moved lanes as the view shows them (RecordingPreview::lanes):
// each curve as a commit now would leave it. before(cc) is the lane's points
// as the song has them now.
template <typename Before>
std::vector<RecordingPreview::Lane> takeLanes(const std::vector<RecordingTake::LaneWrite> &writes,
                                              Before &&before)
{
    // Every lane the writes touch, by cc (the voice, 0xFD, then BEND, 0xFF,
    // last).
    std::vector<uint8_t> ccs;
    for (const RecordingTake::LaneWrite &w : writes)
        ccs.push_back(w.cc);
    std::sort(ccs.begin(), ccs.end());
    ccs.erase(std::unique(ccs.begin(), ccs.end()), ccs.end());
    std::vector<RecordingPreview::Lane> lanes;
    for (const uint8_t cc : ccs) {
        RecordingPreview::Lane lane;
        lane.cc = cc;
        for (const RecordingTake::LaneWrite &w : writes) {
            if (w.cc == cc)
                lane.ranges.push_back({w.tickBegin, w.tickEnd});
        }
        for (const SongDocument::LanePointValue &pt :
             RecordingTake::applyLaneWrites(before(cc), writes, cc))
            lane.points.push_back({uint32_t(std::min<uint64_t>(pt.tick, UINT32_MAX)), pt.value});
        lanes.push_back(std::move(lane));
    }
    return lanes;
}

std::vector<RecordingPreview::Lane> takeLanes(const SongDocument &doc, int track,
                                              const std::vector<RecordingTake::LaneWrite> &writes)
{
    return takeLanes(writes, [&](uint8_t cc) { return doc.lanePoints(track, cc); });
}

// A punch take's replace (docs/punch/PLAN.md P7), inside the commit's edit
// group: on the track, notes starting inside a replaced span go, and a note
// starting before one and sounding into it ends where the span begins (an
// unterminated note-on, with no end to move, stays). The removals use the
// first read (nothing has moved yet); each resize moves the others'
// indices, so the shortened notes are re-read by id once per resize.
void replacePunchedNotes(SongDocument &doc, int track,
                         const std::vector<std::pair<uint64_t, uint64_t>> &spans)
{
    std::vector<DocNote> removed;
    // By how much each shortened note's duration changes (negative): one
    // resize per distinct change.
    std::map<int64_t, std::vector<NoteId>> shortened;
    for (const DocNote &n : doc.notesForTrack(track)) {
        bool inside = false;
        uint64_t cut = UINT64_MAX;
        for (const auto &[start, end] : spans) {
            if (n.tick >= start && n.tick < end)
                inside = true;
            else if (n.tick < start && !n.unterminated() && n.tick + n.duration > start)
                cut = std::min(cut, start);
        }
        if (inside)
            removed.push_back(n);
        else if (cut != UINT64_MAX)
            shortened[int64_t(cut - n.tick) - int64_t(n.duration)].push_back(n.noteId);
    }
    if (!removed.empty())
        doc.deleteNotes(removed);
    for (const auto &[delta, ids] : shortened) {
        std::vector<DocNote> notes;
        for (const DocNote &n : doc.notesForTrack(track)) {
            if (std::find(ids.begin(), ids.end(), n.noteId) != ids.end())
                notes.push_back(n);
        }
        doc.resizeNotes(notes, delta);
    }
}

} // namespace

QString MainWindow::takeLanesText(const std::vector<RecordingTake::LaneWrite> &writes)
{
    std::vector<uint8_t> ccs;
    for (const RecordingTake::LaneWrite &w : writes)
        ccs.push_back(w.cc);
    // Pitch bend first, the voice last, the CC lanes between in ascending
    // CC.
    const auto rank = [](uint8_t cc) {
        return cc == DOC_CC_BEND ? -1 : cc == DOC_CC_VOICE ? 256 : int(cc);
    };
    std::sort(ccs.begin(), ccs.end(), [&](uint8_t a, uint8_t b) { return rank(a) < rank(b); });
    ccs.erase(std::unique(ccs.begin(), ccs.end()), ccs.end());
    QStringList names;
    for (const uint8_t cc : ccs) {
        switch (cc) {
        case DOC_CC_BEND:
            names << tr("pitch bend");
            break;
        case 0x01:
            names << tr("mod");
            break;
        case 0x07:
            names << tr("volume");
            break;
        case 0x0A:
            names << tr("pan");
            break;
        case 0x14:
            names << tr("bend range");
            break;
        case 0x15:
            names << tr("LFO speed");
            break;
        case 0x16:
            names << tr("LFO type");
            break;
        case 0x18:
            names << tr("tune");
            break;
        case 0x1A:
            names << tr("LFO delay");
            break;
        case DOC_CC_VOICE:
            names << tr("voice");
            break;
        default:
            // A lane this list doesn't know yet still shows.
            names << tr("CC %1").arg(cc);
            break;
        }
    }
    if (names.isEmpty())
        return {};
    // Joined from the end, each separator its own translation: "a, b and
    // c". (QLocale::createSeparatedList would follow the user's locale
    // instead of the UI's language, and its C locale has no "and".)
    QString text = names.takeLast();
    if (!names.isEmpty())
        text = tr("%1 and %2", "the last two recorded lanes").arg(names.takeLast(), text);
    while (!names.isEmpty())
        text = tr("%1, %2", "recorded lanes: one, then the rest").arg(names.takeLast(), text);
    return text;
}

const std::vector<DocLanePoint> &MainWindow::takeLaneBefore(const SongDocument &doc, int track,
                                                            uint8_t cc)
{
    TakeLaneBefore &cache = m_takeLaneBefore;
    if (cache.doc != &doc || cache.revision != doc.revision() || cache.track != track) {
        cache.doc = &doc;
        cache.revision = doc.revision();
        cache.track = track;
        cache.lanes.clear();
    }
    auto it = cache.lanes.find(cc);
    if (it == cache.lanes.end())
        it = cache.lanes.emplace(cc, doc.lanePoints(track, cc)).first;
    return it->second;
}

void MainWindow::syncRecordingPreview()
{
    if (!m_takeSession || !m_take.started())
        return;
    uint64_t pos = 0;
    uint32_t segment = 0;
    const auto sameSegment = [&] {
        return (segment & RecordingTake::kSegmentMask) ==
               (m_take.segment() & RecordingTake::kSegmentMask);
    };
    m_audio.captureClock(&pos, &segment);
    if (!sameSegment()) {
        // A callback crossed a wrap or seek since the drain: the engine
        // pushes the Boundary before it publishes the clock, so it is in the
        // ring now. Read in a segment the take hasn't seen, the clock would
        // end held notes and the current span at the last position seen
        // (a frame snapping back).
        drainCapture();
        m_audio.captureClock(&pos, &segment);
        if (!sameSegment())
            return; // another one crossed (or its Boundary was lost): keep the last frame
    }
    const MidiTimeline &timeline = *m_takeSession->timeline;
    RecordingPreview preview;
    preview.track = m_take.track();
    preview.take = m_take.generation();
    preview.notes = m_take.toNotes(timeline, pos, segment, recordingLatencySamples());
    preview.lanes =
        takeLanes(m_take.toLaneWrites(timeline, pos, segment, recordingLatencySamples()),
                  [&](uint8_t cc) -> const std::vector<DocLanePoint> & {
                      return takeLaneBefore(m_takeSession->doc, m_take.track(), cc);
                  });
    // The REC tint: where the take recorded; a punch take's clipped to its
    // window, what it will replace (P7).
    preview.spans = m_take.recordedTickSpans(timeline, pos, segment);
    // The track's notes the engine is silencing (P9, AudioEngine::
    // setPunchMask), dimmed: what the commit replaces so far and the rest
    // of this pass's window.
    preview.silenced = m_take.silencedTickSpans(timeline, pos, segment);
    m_takeSession->view->setRecordingPreview(std::move(preview));
}

void MainWindow::finishRecording()
{
    if (!m_takeSession)
        return;
    SongSession *session = m_takeSession;
    m_takeSession = nullptr;
    // Disarm, then read where the player is, then drain: everything stamped
    // before the stop position is in the ring by now. A callback still in
    // flight may add an event or two of this generation after the drain;
    // they are a period late and the next take ignores them.
    m_audio.armCapture(0);
    uint64_t stopSample = 0;
    uint32_t stopSegment = 0;
    m_audio.captureClock(&stopSample, &stopSegment);
    drainCapture();
    std::vector<SongDocument::NewNote> notes;
    std::vector<RecordingTake::LaneWrite> lanes;
    // A punch take's replaced span (P7); empty for an overdub.
    TakePunch punch;
    punch.on = m_take.punching();
    if (m_take.started()) {
        notes =
            m_take.toNotes(*session->timeline, stopSample, stopSegment, recordingLatencySamples());
        lanes = m_take.toLaneWrites(*session->timeline, stopSample, stopSegment,
                                    recordingLatencySamples());
        punch.spans = m_take.punchedSpans(*session->timeline, stopSample, stopSegment);
    }
    session->view->clearPunchLatch();
    const int track = m_take.track();
    const uint32_t take = m_take.generation();
    m_take.clear();
    // The ghosts hold still at what is being written (the REC tint goes:
    // the take has ended) until commitTake swaps them for the real notes.
    RecordingPreview ghosts;
    ghosts.track = track;
    ghosts.take = take;
    ghosts.notes = notes;
    ghosts.lanes = takeLanes(session->doc, track, lanes);
    // The engine keeps the old part silent until the commit lands (P9), but
    // only where the commit replaces it: a take ended inside its window
    // lets the rest play on. One span narrows the mask; none clears it, and
    // so do several (rare: a take armed inside the window that wrapped, or
    // a seek inside it), which let the old part sound until the commit.
    if (punch.spans.size() == 1) {
        m_audio.narrowPunchMask(take, punch.spans.front().first, punch.spans.front().second);
        ghosts.silenced = punch.spans;
    } else {
        m_audio.clearPunchMask(take);
    }
    session->view->setRecordingPreview(std::move(ghosts));
    // Against the timeline as it is now: an edit made mid-take (an undo,
    // say) moved nothing the take recorded, which is in sample time.
    commitTake(&session->doc, session->view, take, track, notes, lanes, punch,
               m_audio.captureDropped() != m_takeDropsAtStart);
    if (session == m_active)
        publishLiveTarget();
    syncRecordAction();
}

void MainWindow::commitTake(const QPointer<SongDocument> &doc, const QPointer<SongView> &view,
                            uint32_t take, int track,
                            const std::vector<SongDocument::NewNote> &notes,
                            const std::vector<RecordingTake::LaneWrite> &lanes,
                            const TakePunch &punch, bool inputLost)
{
    // A punch take that replaced a span writes even with nothing recorded:
    // it blanks that span (P7).
    const bool empty = notes.empty() && lanes.empty() && punch.spans.empty();
    // The view keeps a shown take on its track through track adds,
    // deletes, and moves (SongView::onTracksRemapped); the write follows
    // it there. -1: the track is gone, nothing is written.
    const bool shown = view && view->recordingPreview().take == take;
    if (shown)
        track = view->recordingPreview().track;
    if (doc && doc->editGroupDepth() > 0 && !empty) {
        // The frozen ghosts were read against the song at Stop; an edit
        // since (the group's own) moves what the commit will restore and
        // keep.
        if (shown && track >= 0 && !lanes.empty()) {
            RecordingPreview ghosts = view->recordingPreview();
            ghosts.lanes = takeLanes(*doc, track, lanes);
            view->setRecordingPreview(std::move(ghosts));
        }
        // Something holds an edit group open (a script transaction that
        // stopped the transport, say): written now, the take would join
        // that group's step under its name, and go if it is rolled back.
        // It lands as its own step once the group has closed.
        QTimer::singleShot(kTakeCommitRetryMs, this,
                           [this, doc, view, take, track, notes, lanes, punch, inputLost] {
                               commitTake(doc, view, take, track, notes, lanes, punch, inputLost);
                           });
        return;
    }
    // A newer take on the same view (recording, or itself waiting to land)
    // owns its preview now.
    if (view && view->recordingPreview().take == take)
        view->clearRecordingPreview();
    // What the take moved besides notes ("pitch bend", "mod and volume",
    // "pitch bend, mod, volume and pan", ...).
    const QString moved = takeLanesText(lanes);
    const int count = int(notes.size());
    const bool recorded = !notes.empty() || !lanes.empty();
    // Whether the document could take the write at all (not locked, the
    // track still there).
    const bool writable = doc && !doc->isLocked() && track >= 0;
    bool written = false;
    // A punch take that replaced notes but recorded none and moved no lane.
    bool cleared = false;
    if (writable && !empty) {
        // The old part's mask (P9) goes with the edit's own rebuild: never
        // a moment of the old notes before the new ones replace them.
        m_audio.endPunchMaskAtRebuild(take);
        const uint64_t revision = doc->revision();
        doc->beginEditGroup(
            punch.on && !recorded       ? tr("Punch record (cleared)")
            : punch.on && lanes.empty() ? tr("Punch record %n note(s)", nullptr, count)
            : punch.on && notes.empty() ? tr("Punch record %1").arg(moved)
            : punch.on      ? tr("Punch record %n note(s) with %1", nullptr, count).arg(moved)
            : lanes.empty() ? tr("Record %n note(s)", nullptr, count)
            : notes.empty() ? tr("Record %1").arg(moved)
                            : tr("Record %n note(s) with %1", nullptr, count).arg(moved));
        // Each write's end goes back to what the song had there, read before
        // any of the take lands: a later pass's write must not restore an
        // earlier pass's value. Read before a punch take's replace too: its
        // deletes can seed a keep-alive program change at tick 0
        // (appendTrackKeepAliveOps), which isn't the song before the take.
        std::vector<RecordingTake::LaneWrite> writes = lanes;
        for (RecordingTake::LaneWrite &w : writes) {
            SongDocument::LanePointValue restore;
            if (w.restorePoint(doc->lanePoints(track, w.cc), &restore))
                w.points.push_back(restore);
        }
        // A take that would become the track's first voice moves the
        // song's first one to tick 0, so the stretch before it still plays
        // what it did (RecordingTake::voiceLeadPoint).
        std::vector<SongDocument::LanePointValue> lead;
        uint64_t leadEnd = 0;
        const bool leads = RecordingTake::voiceLeadPoint(doc->lanePoints(track, DOC_CC_VOICE),
                                                         lanes, &lead, &leadEnd);
        if (!punch.spans.empty())
            replacePunchedNotes(*doc, track, punch.spans);
        cleared = !recorded && doc->revision() != revision;
        if (!notes.empty())
            doc->addNotes(track, notes);
        if (leads)
            doc->writeLanePoints(track, DOC_CC_VOICE, 0, leadEnd, lead);
        // In segment order: a later loop pass replaces what an earlier one
        // wrote where they overlap.
        for (const RecordingTake::LaneWrite &w : writes)
            doc->writeLanePoints(track, w.cc, w.tickBegin, w.tickEnd, w.points);
        doc->endEditGroup();
        written = doc->revision() != revision;
    }
    // A punch take with nothing recorded wrote only if it cleared notes; if
    // it couldn't write at all, its replace was lost too.
    QString text =
        cleared                                          ? tr("Punch recording cleared the range.")
        : !recorded && (punch.spans.empty() || writable) ? tr("Nothing was recorded.")
        : !written && lanes.empty() && !notes.empty()
            ? tr("The %n recorded note(s) could not be added to the song.", nullptr, count)
        : !written                  ? tr("The recording could not be added to the song.")
        : punch.on && lanes.empty() ? tr("Punch recorded %n note(s).", nullptr, count)
        : punch.on && notes.empty() ? tr("Punch recorded %1.").arg(moved)
        : punch.on      ? tr("Punch recorded %n note(s) with %1.", nullptr, count).arg(moved)
        : lanes.empty() ? tr("Recorded %n note(s).", nullptr, count)
        : notes.empty() ? tr("Recorded %1.").arg(moved)
                        : tr("Recorded %n note(s) with %1.", nullptr, count).arg(moved);
    if (inputLost)
        text += QLatin1Char(' ') + tr("Some MIDI input was lost while recording.");
    statusBar()->showMessage(text, 6000);
    // Landed or given up: the mask goes, if the rebuild hasn't taken it
    // (nothing written). A newer take's mask is never this one's.
    m_audio.clearPunchMask(take);
}

void MainWindow::followTakeTrack(SongSession &session, const TrackRemap &remap)
{
    if (&session != m_takeSession)
        return;
    const int old = m_take.track();
    const int now = old >= 0 && size_t(old) < remap.engineTrackMap.size()
                        ? remap.engineTrackMap[size_t(old)]
                        : -1;
    if (now >= 0) {
        // Another track was added, deleted, or moved (an undo or redo
        // included): the take follows its track to the new slot. The
        // documentChanged that follows republishes the live target; the
        // engine moves it, and the take's latch, with the rebuilt timeline.
        if (now != old) {
            if (m_audioOk) {
                m_audio.followLiveTrack(m_captureGeneration, old, now);
                // A take whose Begin hasn't read its mask yet reads it here.
                m_audio.setPunchMaskTrack(now);
            }
            m_take.setTrack(now);
            showRecordingStatus();
        }
        return;
    }
    // The take's own track is gone: there is nowhere to put the take, so the
    // recording stops (playback goes on) and the take is dropped.
    m_takeSession = nullptr;
    m_audio.armCapture(0);
    m_audio.clearPunchMask(m_take.generation());
    drainCapture();
    m_take.clear();
    session.view->clearRecordingPreview();
    session.view->clearPunchLatch();
    statusBar()->showMessage(tr("Recording stopped: its track was deleted."), 6000);
    syncRecordAction();
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    // A learn, from a lane menu or the Settings page (the application filter
    // is installed only while one runs, syncLearnEscFilter): Esc in this
    // window, or in one of its floating docks, cancels it. Not in a dialog
    // (the Settings page's own filter takes Esc there).
    if ((event->type() == QEvent::KeyPress || event->type() == QEvent::ShortcutOverride) &&
        static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) {
        auto *widget = qobject_cast<QWidget *>(watched);
        QWidget *top = widget ? widget->window() : nullptr;
        auto *dock = qobject_cast<QDockWidget *>(top);
        if (top && (top == this || (dock && dock->parentWidget() == this)) &&
            m_midiInput->learnLane() != MidiRoutes::kNone) {
            // Claimed at the override, so no Esc shortcut takes it.
            event->accept();
            if (event->type() == QEvent::KeyPress)
                m_midiInput->cancelLearn();
            return true;
        }
    }
    const auto isSpinOrEdit = [watched](QSpinBox *spin) {
        return watched == spin || watched->parent() == spin;
    };
    if ((isSpinOrEdit(m_masterVolSpin) || isSpinOrEdit(m_tempoSpin)) &&
        event->type() == QEvent::ShortcutOverride &&
        static_cast<QKeyEvent *>(event)->key() == Qt::Key_Space) {
        event->ignore();
        return true;
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::syncMasterVolumeControl()
{
    const bool loaded = m_active != nullptr;
    const bool editable = loaded && !m_active->bundle;
    m_masterVolCaption->setEnabled(editable);
    m_masterVolSpin->setEnabled(editable);
    QSignalBlocker blocker(m_masterVolSpin);
    m_masterVolSpin->setValue(loaded ? m_active->doc.cfg().masterVolume : SongCfg().masterVolume);
}

void MainWindow::syncTempoControl()
{
    const bool loaded = m_active != nullptr;
    const bool editable = loaded && !m_active->bundle;
    m_tempoCaption->setEnabled(editable);
    m_tempoSpin->setEnabled(editable);
    {
        QSignalBlocker blocker(m_tempoSpin);
        m_tempoSpin->setValue(loaded ? m_active->doc.startTempo() : SongDocument::kTempoDefault);
    }
    const int later = loaded ? m_active->doc.tempoChangesAfterStart() : 0;
    const int stray = loaded ? m_active->doc.tempoMetasOutsideFirstChunk() : 0;
    m_tempoWarningAction->setVisible(later > 0 || stray > 0);
    QStringList tips;
    if (later > 0) {
        tips << tr("The tempo is not constant: it changes %n more time(s) after the start. "
                   "Click to show the Tempo lane, where those changes are edited.",
                   nullptr, later);
    }
    if (stray > 0) {
        tips << tr("%n tempo event(s) sit outside the first track. The game reads tempo "
                   "from the first track only, so they will not play. Importing the song "
                   "as a new song moves them into the first track.",
                   nullptr, stray);
    }
    if (!tips.isEmpty())
        m_tempoWarning->setToolTip(tips.join(QStringLiteral("\n\n")));
}

bool MainWindow::runSelfTest(const QString &projectRoot, const QString &songLabel)
{
    m_persistSession = false;
    useDefaultMetronomeSettings();
    if (!m_audioOk) {
        qWarning("selftest: no audio device available");
        return false;
    }
    QString error;
    if (!m_project.open(projectRoot, &error)) {
        qWarning("selftest: %s", qUtf8Printable(error));
        return false;
    }
    const SongInfo *target = nullptr;
    for (const SongInfo &song : m_project.songs()) {
        if (song.label == songLabel) {
            target = &song;
            break;
        }
    }
    if (!target || !target->isPlayable()) {
        qWarning("selftest: song '%s' not found or has no MIDI source", qUtf8Printable(songLabel));
        return false;
    }
    qInfo("selftest: project opened, %lld songs", (long long)m_project.songs().size());

    loadSong(*target);
    SongSession *tab = m_active;
    if (!tab || !m_audio.songLoaded()) {
        qWarning("selftest: song failed to load");
        return false;
    }
    qInfo("selftest: loaded %s (%zu events, %d tracks)", qUtf8Printable(target->label),
          m_audio.timeline()->events.size(), m_audio.timeline()->usedTrackCount);
    // Realize the shown window before timed playback, especially under
    // profilers where deferred widget setup may otherwise consume the run.
    QApplication::processEvents();

    startPlayback();
    QEventLoop loop;
    QTimer::singleShot(1500, &loop, &QEventLoop::quit);
    loop.exec();

    // M2: edit during playback — exercises the documentChanged plumbing
    // (timeline rebuild, playhead-preserving audio swap, view refresh).
    const uint64_t posBeforeEdit = m_audio.playheadSamples();
    tab->doc.addNote(tab->view->selectedTrack(), 0, 60, 24, 100);
    tab->doc.addLanePoint(tab->view->selectedTrack(), 7, 0, 100);
    if (!tab->doc.isDirty()) {
        qWarning("selftest: document not dirty after edits");
        return false;
    }
    QTimer::singleShot(1500, &loop, &QEventLoop::quit);
    loop.exec();
    tab->doc.undoStack()->undo();
    tab->doc.undoStack()->undo();
    if (tab->doc.isDirty()) {
        qWarning("selftest: document still dirty after undoing all edits");
        return false;
    }
    qInfo("selftest: edit + undo during playback OK (playhead %.2fs at edit)",
          double(posBeforeEdit) / m_audio.sampleRate());

    // M3: audition a voicegroup entry mid-playback — exercises the preview
    // engine instance (program change + note on a separate engine).
    m_audio.previewVoice(0, 60, 112);
    QTimer::singleShot(300, &loop, &QEventLoop::quit);
    loop.exec();
    m_audio.previewVoice(0, 60, 0);
    qInfo("selftest: voice audition through the preview engine OK");

    // Voicegroup editing through the unified pipeline: a scalar edit pokes
    // the live ToneData, a sample swap goes through the .porydaw/vgpreview
    // shadow reload — both land on the song's undo stack, and undoing them
    // restores the on-disk state — all without changing project files.
    bool vgEditOk = true;
    if (tab->vgSource) {
        int dsSlot = -1, donorSlot = -1;
        for (int i = 0; i < VOICEGROUP_SIZE; i++) {
            const VgVoice *v = tab->vgSource->voiceAt(i);
            // DirectSound family only: keysplit/drumkit voices are non-CGB
            // too, but have no scalar fields and take sub-voicegroup symbols,
            // not samples.
            if (!v || !vgMacroIsDirectSound(v->macro))
                continue;
            if (dsSlot < 0)
                dsSlot = i;
            else if (donorSlot < 0 && v->symbol != tab->vgSource->voiceAt(dsSlot)->symbol)
                donorSlot = i;
        }
        if (dsSlot >= 0) {
            m_vgBrowser->selectSlot(dsSlot); // exercises the editor panel too
            QByteArray fileBefore;
            {
                QFile in(tab->vgSource->filePath());
                in.open(QIODevice::ReadOnly);
                fileBefore = in.readAll();
            }
            const VgVoice original = *tab->vgSource->voiceAt(dsSlot);
            const QByteArray originalName(m_audio.voicegroup()->voiceNames[dsSlot]);
            int undosNeeded = 1;
            VgVoice v = original;
            v.release = v.release == 25 ? 26 : 25;
            onVoiceEditRequested(dsSlot, v, false);
            vgEditOk = tab->vgSource->dirty() && tab->doc.isDirty() &&
                       m_audio.voicegroup()->voices[dsSlot].release == uint8_t(v.release);
            if (donorSlot >= 0) {
                undosNeeded = 2; // structural edits never merge with scalar ones
                const QByteArray donorName(m_audio.voicegroup()->voiceNames[donorSlot]);
                v.symbol = tab->vgSource->voiceAt(donorSlot)->symbol;
                onVoiceEditRequested(dsSlot, v, true);
                vgEditOk = vgEditOk &&
                           QByteArray(m_audio.voicegroup()->voiceNames[dsSlot]) == donorName &&
                           m_audio.transport() == Transport::Playing;
            }
            // Voice edits ride the song's undo stack; undoing them all must
            // land back on the exact on-disk state (clean, nothing written).
            for (int i = 0; i < undosNeeded; i++)
                tab->doc.undoStack()->undo();
            QByteArray fileAfter;
            {
                QFile in(tab->vgSource->filePath());
                in.open(QIODevice::ReadOnly);
                fileAfter = in.readAll();
            }
            vgEditOk = vgEditOk && !tab->vgSource->dirty() && !tab->doc.isDirty() &&
                       fileAfter == fileBefore && *tab->vgSource->voiceAt(dsSlot) == original &&
                       m_audio.voicegroup()->voices[dsSlot].release == uint8_t(original.release) &&
                       QByteArray(m_audio.voicegroup()->voiceNames[dsSlot]) == originalName;
            if (vgEditOk)
                qInfo("selftest: voicegroup edit + preview reload + undo OK "
                      "(slot %d, donor %d)",
                      dsSlot, donorSlot);
            else
                qWarning("selftest: voicegroup edit FAILED (slot %d, donor %d)", dsSlot, donorSlot);
        } else {
            qInfo("selftest: voicegroup edit skipped (no sample voices)");
        }
    } else {
        qInfo("selftest: voicegroup edit skipped (no editable source)");
    }

    // App settings: the global engine knobs (SPEC §7) re-applied mid-playback
    // through updateSettings — polyphony clamp, mix-rate reprogram (PCM ring
    // restart), mixer swap — must keep the transport running.
    {
        SongSettings tweaked = songSettingsFor(*tab);
        tweaked.maxPcmChannels = 8;
        tweaked.pcmMixRate = 21024.0f;
        tweaked.hqMixer = !tweaked.hqMixer;
        m_audio.updateSettings(tweaked);
        const uint64_t before = m_audio.playheadSamples();
        QTimer::singleShot(300, &loop, &QEventLoop::quit);
        loop.exec();
        const bool engineOk = m_audio.maxPcmChannels() == 8 &&
                              m_audio.playheadSamples() != before &&
                              m_audio.transport() == Transport::Playing;
        m_audio.updateSettings(songSettingsFor(*tab));
        if (!engineOk) {
            qWarning("selftest: engine-settings update mid-playback FAILED "
                     "(maxPcm %d, transport %d)",
                     m_audio.maxPcmChannels(), int(m_audio.transport()));
            return false;
        }
        qInfo("selftest: engine-settings update mid-playback OK");
    }

    // M3: the onboarding UI must at least construct against a live project
    // (wizard pages enumerate voicegroups/players). Registration itself is
    // write-through now, exercised by --onboardcheck against a scratch copy.
    {
        NewSongWizard wizard(&m_project, vgCatalog(m_project.root()).groupArgs, {}, this);
        qInfo("selftest: New Song wizard constructed (Settings window built with the main window)");
    }

    const double playedSeconds = double(m_audio.playheadSamples()) / m_audio.sampleRate();
    qInfo("selftest: after 3s wall clock — playhead %.2fs, transport %d, PCM %d/%d active",
          playedSeconds, int(m_audio.transport()), m_audio.activePcmChannels(),
          m_audio.maxPcmChannels());

    bool ok = m_audio.transport() == Transport::Playing && playedSeconds > 1.0 &&
              m_audio.playheadSamples() >= posBeforeEdit && vgEditOk;
    if (ok) {
        pausePlayback();
        QTimer::singleShot(150, &loop, &QEventLoop::quit);
        loop.exec();
        const uint64_t pausedSample = m_audio.playheadSamples();
        const double pausedViewTick = tab->view->playheadTick();
        const double pausedEngineTick = m_audio.timeline()->tickForSample(pausedSample);
        constexpr double kPausedPlayheadToleranceTicks = 0.25;
        ok = std::abs(pausedViewTick - pausedEngineTick) <= kPausedPlayheadToleranceTicks;
        if (!ok) {
            qWarning("selftest: paused playhead reconciliation FAILED "
                     "(view %.3f ticks, engine %.3f ticks at %llu samples)",
                     pausedViewTick, pausedEngineTick,
                     static_cast<unsigned long long>(pausedSample));
        }

        if (ok) {
            const MidiTimeline *tl = m_audio.timeline();
            const uint64_t maxTick = (tl && tl->lengthTicks > 0) ? tl->lengthTicks - 1 : 9600;
            const uint64_t pausedTargetTick =
                (pausedViewTick >= 960.0)
                    ? static_cast<uint64_t>(pausedViewTick - 480.0)
                    : std::min<uint64_t>(static_cast<uint64_t>(pausedViewTick + 960.0), maxTick);

            tab->view->commitEditCursor(pausedTargetTick);
            const double immediateViewTick = tab->view->playheadTick();
            const bool pausedViewOk = std::abs(immediateViewTick - double(pausedTargetTick)) <=
                                      kPausedPlayheadToleranceTicks;
            if (!pausedViewOk) {
                qWarning("selftest: paused edit-cursor visible playhead FAILED "
                         "(target %llu ticks, view %.3f ticks)",
                         static_cast<unsigned long long>(pausedTargetTick), immediateViewTick);
            }

            QTimer::singleShot(200, &loop, &QEventLoop::quit);
            loop.exec();
            const uint64_t afterPausedSeekSample = m_audio.playheadSamples();
            const double afterPausedSeekEngineTick =
                m_audio.timeline()->tickForSample(afterPausedSeekSample);
            const bool pausedEngineOk =
                std::abs(afterPausedSeekEngineTick - double(pausedTargetTick)) <=
                kPausedPlayheadToleranceTicks;
            if (!pausedEngineOk) {
                qWarning("selftest: paused edit-cursor engine seek FAILED "
                         "(target %llu ticks, engine %.3f ticks at %llu samples)",
                         static_cast<unsigned long long>(pausedTargetTick),
                         afterPausedSeekEngineTick,
                         static_cast<unsigned long long>(afterPausedSeekSample));
            }

            ok = pausedViewOk && pausedEngineOk;
            if (ok) {
                qInfo("selftest: paused edit-cursor seek OK "
                      "(target %llu ticks, view %.3f ticks, engine %.3f ticks)",
                      static_cast<unsigned long long>(pausedTargetTick), immediateViewTick,
                      afterPausedSeekEngineTick);
            }
        }

        if (ok)
            startPlayback();
    }

    // M2 polish: edit-cursor seek mid-playback, then play-from-cursor out of
    // Stopped (both go through AudioEngine::seek + chase). Loop disabled so
    // a wrap can't drop the playhead below the seek target.
    if (ok) {
        m_audio.setLoopEnabled(false);
        const MidiTimeline *tl = m_audio.timeline();
        const uint64_t seekTick =
            std::min<uint64_t>(tl->lengthTicks / 2, uint64_t(tl->ticksPerBeat) * 16);
        const uint64_t seekSample = tl->sampleForTick(seekTick);
        tab->view->commitEditCursor(seekTick); // transport is Playing: seeks
        QTimer::singleShot(300, &loop, &QEventLoop::quit);
        loop.exec();
        const uint64_t afterSeek = m_audio.playheadSamples();
        stopPlayback();
        // Stop returns the playhead to the edit cursor: visibly at once, and
        // in the engine once the seek lands on top of the stop-time rewind.
        const double stoppedViewTick = tab->view->playheadTick();
        QTimer::singleShot(200, &loop, &QEventLoop::quit);
        loop.exec();
        const uint64_t stoppedSample = m_audio.playheadSamples();
        const bool stopOk = std::abs(stoppedViewTick - double(seekTick)) <= 0.25 &&
                            stoppedSample == seekSample &&
                            m_audio.transport() == Transport::Stopped;
        if (stopOk)
            qInfo("selftest: stop returned playhead to edit cursor OK (%.2fs)",
                  double(stoppedSample) / m_audio.sampleRate());
        else
            qWarning("selftest: stop-to-edit-cursor FAILED (cursor %llu ticks, view %.3f ticks, "
                     "engine %.2fs)",
                     static_cast<unsigned long long>(seekTick), stoppedViewTick,
                     double(stoppedSample) / m_audio.sampleRate());
        startPlayback(); // Stopped: must seek back to the edit cursor
        QTimer::singleShot(300, &loop, &QEventLoop::quit);
        loop.exec();
        const uint64_t afterRestart = m_audio.playheadSamples();
        ok = stopOk && afterSeek >= seekSample && m_audio.transport() == Transport::Playing &&
             afterRestart >= seekSample;
        if (ok)
            qInfo("selftest: edit-cursor seek + play-from-cursor OK (cursor %.2fs)",
                  double(seekSample) / m_audio.sampleRate());
        else
            qWarning("selftest: edit-cursor seek FAILED (cursor %.2fs, playhead %.2fs "
                     "after seek, %.2fs after restart)",
                     double(seekSample) / m_audio.sampleRate(),
                     double(afterSeek) / m_audio.sampleRate(),
                     double(afterRestart) / m_audio.sampleRate());

        // M2 polish: Space out of Paused restarts at the edit cursor rather
        // than resuming from the pause point (the Play button resumes). The
        // playhead had ~300ms past the cursor before the pause; a 150ms
        // check after the restart must land back inside that window.
        if (ok) {
            pausePlayback();
            QTimer::singleShot(200, &loop, &QEventLoop::quit);
            loop.exec();
            const uint64_t pausedAt = m_audio.playheadSamples();
            startPlayback(/*fromEditCursor=*/true); // the Space binding's path
            QTimer::singleShot(150, &loop, &QEventLoop::quit);
            loop.exec();
            const uint64_t afterSpace = m_audio.playheadSamples();
            ok = m_audio.transport() == Transport::Playing && afterSpace >= seekSample &&
                 afterSpace < pausedAt;
            if (ok)
                qInfo("selftest: Space-from-pause restarted at edit cursor OK "
                      "(paused %.2fs, restarted to %.2fs)",
                      double(pausedAt) / m_audio.sampleRate(),
                      double(afterSpace) / m_audio.sampleRate());
            else
                qWarning("selftest: Space-from-pause FAILED (cursor %.2fs, paused "
                         "%.2fs, playhead %.2fs after restart)",
                         double(seekSample) / m_audio.sampleRate(),
                         double(pausedAt) / m_audio.sampleRate(),
                         double(afterSpace) / m_audio.sampleRate());
        }
        m_audio.setLoopEnabled(true);
    }
    // Pause and Stop landing while an audio callback is mid-flight, staged
    // with the device held: the hook runs inside a pumped callback that has
    // already read the transport as Playing, so the block still renders and
    // moves the playhead after the UI read it. The playhead timer must keep
    // syncing until the engine applies the Pause (the view ends where the
    // engine is), and Stop's return to the edit cursor must survive the
    // callback (not be rewound to 0 by the Stop applied after it).
    if (ok) {
        const MidiTimeline *tl = m_audio.timeline();
        // Off 0, or "rewound to 0" would pass as "returned to the cursor".
        const uint64_t cursorTick = std::min<uint64_t>(
            uint64_t(std::max<uint32_t>(tl->ticksPerBeat, 1)) * 8, tl->lengthTicks / 2);
        const uint64_t cursorSample = tl->sampleForTick(cursorTick);
        constexpr uint32_t kBlock = 2048; // a few ticks: well past the tolerance
        const auto runEvents = [&] {
            QTimer::singleShot(100, &loop, &QEventLoop::quit);
            loop.exec();
        };
        m_audio.setLoopEnabled(false); // no wrap inside the blocks
        m_audio.holdDeviceForTest(true);
        tab->view->setEditCursorTick(cursorTick);
        stopPlayback();
        m_audio.pumpForTest(512);
        startPlayback();
        m_audio.pumpForTest(8192);
        const uint64_t beforePause = m_audio.playheadSamples();
        m_audio.setMidCallbackForTest([this] { pausePlayback(); });
        m_audio.pumpForTest(kBlock, nullptr, kBlock);
        const uint64_t pausedSample = m_audio.playheadSamples();
        const double pausedTick = tl->tickForSample(pausedSample);
        const double stagedViewTick = tab->view->playheadTick();
        // The engine's own account, unmasked by the pump ending: the callback
        // the Pause landed in did not apply it; the next one does, and the
        // playhead it publishes is the one the in-flight callback left.
        const bool pendingAfterHook = !m_audio.transportAppliedForTest();
        runEvents();
        const double pausedViewTick = tab->view->playheadTick();
        m_audio.pumpForTest(512);
        const bool appliedAfterNext =
            m_audio.transportAppliedForTest() && m_audio.playheadSamples() == pausedSample;
        const bool pauseOk =
            m_audio.transport() == Transport::Paused && pausedSample == beforePause + kBlock &&
            pendingAfterHook && appliedAfterNext && stagedViewTick < pausedTick - 0.25 &&
            std::abs(pausedViewTick - pausedTick) <= 0.25 && !m_playheadTimer->isActive();
        if (pauseOk)
            qInfo("selftest: mid-callback pause reconciled OK (view %.3f ticks, engine %.3f)",
                  pausedViewTick, pausedTick);
        else
            qWarning("selftest: mid-callback pause FAILED (transport %d, engine %llu samples "
                     "from %llu, view %.3f ticks staged, %.3f after, engine %.3f ticks, "
                     "playhead timer %s, pending after the hooked callback %d, applied "
                     "after the next %d)",
                     int(m_audio.transport()), static_cast<unsigned long long>(pausedSample),
                     static_cast<unsigned long long>(beforePause), stagedViewTick, pausedViewTick,
                     pausedTick, m_playheadTimer->isActive() ? "running" : "stopped",
                     int(pendingAfterHook), int(appliedAfterNext));

        startPlayback(); // resumes from the pause
        m_audio.pumpForTest(4096);
        m_audio.setMidCallbackForTest([this] { stopPlayback(); });
        m_audio.pumpForTest(kBlock, nullptr, kBlock); // the callback Stop lands in
        m_audio.pumpForTest(512);                     // applies the Stop, then the seek
        runEvents();
        const uint64_t stoppedSample = m_audio.playheadSamples();
        const double stoppedViewTick = tab->view->playheadTick();
        const bool stopOk = m_audio.transport() == Transport::Stopped && cursorSample != 0 &&
                            stoppedSample == cursorSample &&
                            std::abs(stoppedViewTick - double(cursorTick)) <= 0.25 &&
                            !m_playheadTimer->isActive();
        if (stopOk)
            qInfo("selftest: mid-callback stop returned to the edit cursor OK");
        else
            qWarning("selftest: mid-callback stop FAILED (cursor %llu ticks = %llu samples, "
                     "engine %llu samples, view %.3f ticks, playhead timer %s)",
                     static_cast<unsigned long long>(cursorTick),
                     static_cast<unsigned long long>(cursorSample),
                     static_cast<unsigned long long>(stoppedSample), stoppedViewTick,
                     m_playheadTimer->isActive() ? "running" : "stopped");
        m_audio.holdDeviceForTest(false);
        m_audio.setLoopEnabled(true);
        ok = pauseOk && stopOk;
    }
    // M2 polish: sidecar view-state round trip (SPEC §4.4). Save the live
    // view, mutate it, then confirm applying the loaded state restores it —
    // and that SongRegistry's registration key coexists in the same file.
    if (ok) {
        SongRegistry::saveRegistrationMeta(m_project.root(), target->label,
                                           QStringLiteral("MUS_SELFTEST"),
                                           QStringLiteral("MUSIC_PLAYER_BGM"));
        tab->view->setGridMinDenom(8); // non-default grid must round-trip too
        tab->view->setGridFeel(SongView::GridFeel::Triplet);
        tab->view->setLaneDisplayRange(0, 0x01, 16); // MOD axis zoom, ditto
        {
            // A hidden lane, ditto (applyViewState is its only setter here).
            SongView::ViewState hide = tab->view->viewState();
            hide.hiddenLanes.insert(QStringLiteral("cc:0:1"));
            tab->view->applyViewState(hide);
        }
        // setTempoLaneVisible force-opens the automation pane, whose signal
        // flips the View-menu action and, through it, the user's persisted
        // preference (the selftest runs on the real QSettings). Snapshot the
        // pane here and restore it below so no trace leaks into real runs.
        const bool lanesWereVisible = tab->view->automationLanesVisible();
        tab->view->setTempoLaneVisible(true); // the opt-in tempo row, ditto
        const SongView::ViewState saved = tab->view->viewState();
        ok = ViewSidecar::save(m_project.root(), target->label, saved);
        tab->view->zoomAroundContentX(2.0, 0); // knock the view off the state
        tab->view->setGridMinDenom(0);
        tab->view->setGridFeel(SongView::GridFeel::Straight);
        tab->view->setLaneDisplayRange(0, 0x01, 0); // back to the MOD default
        {
            SongView::ViewState unhide = tab->view->viewState();
            unhide.hiddenLanes.clear();
            tab->view->applyViewState(unhide);
        }
        tab->view->setTempoLaneVisible(false);
        SongView::ViewState loaded;
        ok = ok && ViewSidecar::load(m_project.root(), target->label, &loaded);
        if (ok) {
            tab->view->applyViewState(loaded);
            const SongView::ViewState restored = tab->view->viewState();
            QString constant, player;
            ok = std::abs(restored.pxPerBeat - saved.pxPerBeat) < 0.001 &&
                 std::abs(restored.keyHeight - saved.keyHeight) < 0.001 &&
                 std::abs(restored.scrollPx - saved.scrollPx) < 0.001 &&
                 std::abs(restored.scrollY - saved.scrollY) < 0.001 &&
                 restored.selectedTrack == saved.selectedTrack &&
                 restored.editCursorTick == saved.editCursorTick &&
                 restored.laneHeight == saved.laneHeight && restored.gridMinDenom == 8 &&
                 restored.gridTriplet &&
                 restored.laneRanges.value(QStringLiteral("cc:0:1"), -1) == 16 &&
                 restored.hiddenLanes.contains(QStringLiteral("cc:0:1")) && restored.tempoLane &&
                 tab->view->tempoLaneVisible() &&
                 SongRegistry::loadRegistrationMeta(m_project.root(), target->label, &constant,
                                                    &player) &&
                 constant == QLatin1String("MUS_SELFTEST");
        }
        // Legacy sidecar shape: with nothing hidden the key is omitted —
        // byte-wise the file an older build writes — and loading such a
        // file must come back with nothing hidden. The tempo row is the
        // other way around (opt-in), so a file without its key — every
        // sidecar from before the row could hide — loads with it hidden.
        if (ok) {
            SongView::ViewState legacy = saved;
            legacy.hiddenLanes.clear();
            ok = ViewSidecar::save(m_project.root(), target->label, legacy);
            QFile sidecar(ViewSidecar::pathFor(m_project.root(), target->label));
            ok = ok && sidecar.open(QIODevice::ReadOnly) &&
                 !sidecar.readAll().contains("hiddenLanes");
            SongView::ViewState reloaded;
            ok = ok && ViewSidecar::load(m_project.root(), target->label, &reloaded) &&
                 reloaded.hiddenLanes.isEmpty();
            if (ok) {
                sidecar.close();
                QJsonObject root;
                if (sidecar.open(QIODevice::ReadOnly)) {
                    root = QJsonDocument::fromJson(sidecar.readAll()).object();
                    sidecar.close();
                }
                QJsonObject view = root.value(QLatin1String("view")).toObject();
                ok = view.value(QLatin1String("tempoLane")).toBool(false);
                view.remove(QLatin1String("tempoLane"));
                root.insert(QLatin1String("view"), view);
                ok = ok && sidecar.open(QIODevice::WriteOnly | QIODevice::Truncate);
                if (ok) {
                    sidecar.write(QJsonDocument(root).toJson());
                    sidecar.close();
                    SongView::ViewState pre;
                    ok = ViewSidecar::load(m_project.root(), target->label, &pre) && !pre.tempoLane;
                }
            }
        }
        QFile::remove(ViewSidecar::pathFor(m_project.root(), target->label));
        tab->view->setGridMinDenom(0);                        // don't leak the test grid into a
        tab->view->setGridFeel(SongView::GridFeel::Straight); // shutdown save
        tab->view->setLaneDisplayRange(0, 0x01, 0);           // nor the MOD axis zoom
        {
            SongView::ViewState reset = tab->view->viewState(); // nor the hidden lane
            reset.hiddenLanes.clear();
            tab->view->applyViewState(reset);
        }
        tab->view->setTempoLaneVisible(false); // nor the shown tempo row
        // Nor the forced-open pane: this walks the same signal path back, so
        // the action and the persisted preference return to their old state.
        tab->view->setAutomationLanesVisible(lanesWereVisible);
        if (ok)
            qInfo("selftest: sidecar view-state round trip OK");
        else
            qWarning("selftest: sidecar view-state round trip FAILED");
    }
    if (ok) {
        destroySession(tab);
        ok = !m_playheadTimer->isActive();
        if (ok)
            qInfo("selftest: closing final tab stopped playhead timer");
        else
            qWarning("selftest: closing final tab left playhead timer active");
    }
    stopPlayback();
    qInfo("selftest: %s", ok ? "PASS" : "FAIL");
    return ok;
}

QString MainWindow::formatTime(uint64_t samples) const
{
    const double seconds = double(samples) / m_audio.sampleRate();
    const int mins = int(seconds) / 60;
    const int secs = int(seconds) % 60;
    const int tenths = int(seconds * 10) % 10;
    return QStringLiteral("%1:%2.%3").arg(mins).arg(secs, 2, 10, QLatin1Char('0')).arg(tenths);
}
