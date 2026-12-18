#include <cstdio>

#include <QApplication>
#include <QIcon>
#include <QStyleHints>

#include "mainwindow.h"
#include "ui/applicationstartup.h"

// viewcheck.cpp; the optional song label + path save one song's rendered view.
int runViewCheck(const QString &projectRoot, const QString &screenshotSong = QString(),
                 const QString &screenshotPath = QString());
// roundtrip.cpp; M2 save-fidelity check through the project's real mid2agb.
int runRoundTrip(const QString &projectRoot, const QString &mid2agbPath = QString());
// editcheck.cpp; M2 undo-integrity check over every edit-operation type.
int runEditCheck(const QString &projectRoot);
// noteidcheck.cpp; NoteId parse/serialize/projection boundary check.
int runNoteIdCheck(const QString &scratchDir);
// savecheck.cpp; M2 edited-save check (writes into the project: use a copy).
int runSaveCheck(const QString &projectRoot, const QString &songLabel,
                 const QString &mid2agbPath = QString());
// onboardcheck.cpp; M3 New Song + import check (writes into the project: use a copy).
int runOnboardCheck(const QString &projectRoot, const QString &mid2agbPath = QString());
// vgcheck.cpp; voicegroup edit/save/create check (writes into the project: use a copy).
int runVgCheck(const QString &projectRoot, const QString &songLabel);
// vgsavecheck.cpp; unified song+voicegroup undo/save check through MainWindow,
// against redirected QSettings (writes into the project: use a copy).
int runVgSaveCheck(const QString &projectRoot, const QString &songLabel,
                   const QString &screenshotPath = QString());
// exportcheck.cpp; WAV export check (writes a .wav into the project: use a copy).
int runExportCheck(const QString &projectRoot, const QString &songLabel);
// mkcheck.cpp; songs.mk-fallback parse/write check for projects with no
// midi.cfg (writes into the project: use a copy).
int runMkCheck(const QString &projectRoot, const QString &songLabel);
// sessioncheck.cpp; session restore/persistence check against redirected
// QSettings (writes view sidecars into the project: use a copy).
int runSessionCheck(const QString &projectRoot, const QString &songLabel);
// tabcheck.cpp; multi-tab check against redirected QSettings (writes view
// sidecars into the project: use a copy).
int runTabCheck(const QString &projectRoot, const QString &songA, const QString &songB);
// draftcheck.cpp; draft songs (Import MIDI / New Song) against redirected
// QSettings (the commit writes into the project: use a copy).
int runDraftCheck(const QString &projectRoot);
// rollcheck.cpp; piano-roll gesture check (pencil draw + velocity latch +
// header-drag track reorder); the optional path saves the rendered view
// after the gestures.
int runRollCheck(const QString &projectRoot, const QString &songLabel,
                 const QString &screenshotPath = QString());
// loopcheck.cpp; loop-wrap playback check (self-contained, no project needed).
int runLoopCheck();
// polycheck.cpp; polyphony-overflow debugger check: engine counters/tick
// stamps/invert audibility + offscreen PolyphonyPanel (self-contained, no
// project needed); the optional path saves the rendered panel.
int runPolyCheck(const QString &screenshotPath = QString());
// primecheck.cpp; audition voice-priming check (self-contained, no project needed).
int runPrimeCheck();
// xcmdcheck.cpp; pseudo-echo XCMD playback check (self-contained; an optional
// directory of .mid + mid2agb -N .s pairs adds a corpus comparison).
int runXcmdCheck(const QString &corpusDir);
// smfcheck.cpp; SMF parse-validation + note-pairing check (self-contained,
// no project needed).
int runSmfCheck();
// metrocheck.cpp; metronome click grid + engine mix (self-contained, no
// project needed).
int runMetroCheck();
// transportcheck.cpp; playback-start halts ringing auditions (self-contained,
// no project needed; SKIPs without an audio device).
int runTransportCheck();
// audiocheck.cpp; prints the resolved audio backend and whether the silent
// null-device fallback is in effect (self-contained, no project needed).
int runAudioCheck();
// samplecheck.cpp; Sample Editor check (phases 1-6): registrar/import
// refusals, the headless pipeline (decode, resample, quantize, normalize,
// write, engine-loader parity), the phase-3 editor (pitch detection,
// loop suggestion, crossfade bake, audition slots, offscreen waveform/undo
// driving), the phase-4 compressed decoders (embedded MP3/FLAC/Ogg
// fixtures), the phase-5 SoundFont reader + zone picker (synthesized
// .sf2, offscreen driving), and the phase-6 engine loop-wrap integration +
// provenance sidecar / edit-in-place pipeline, in fully-fresh fake decomp
// projects under the given (nonexistent) scratch dir. The optional second
// argument points at a wav2agb decomp checkout (e.g. pokeemerald) whose
// sound/direct_sound_samples corpus gates the corpus-conditional sections.
// The optional third argument saves editor-dialog screenshots there (plus
// a -oneshot variant with the loop frame hidden).
int runSampleCheck(const QString &scratchDir, const QString &corpusRoot = QString(),
                   const QString &screenshotPath = QString());
// ignorecheck.cpp; sidecar-dir .gitignore check (self-contained, builds its
// own scratch projects; the scratch dir must not exist).
int runIgnoreCheck(const QString &scratchDir);
// bundlecheck.cpp; song-bundle container + manifest check: zip round-trip,
// extraction guards, manifest round-trip, format refusal, and the export
// sections of bundleexportcheck.cpp (scratch projects exported and re-loaded
// through voicegroup_load; PORYDAW_SAMPLE_CORPUS, when set, adds real songs).
// Self-contained; the scratch dir must not exist.
int runBundleCheck(const QString &scratchDir);
// keymapcheck.cpp; user-configurable shortcut check: registry table/matching/
// persistence + offscreen shortcuts-page driving (self-contained, no
// project needed; redirects QSettings itself).
int runKeymapCheck();
// scriptcheck.cpp; scripting check: the QJSEngine link (evaluate, bridge,
// error line numbers, watchdog interrupt) and the plugin host through
// MainWindow (fixture plugins written to a temp dir). The optional project
// root + song label add the read API's song half; QSettings is redirected
// inside.
int runScriptCheck(const QString &projectRoot, const QString &songLabel);
// settingscheck.cpp; Settings window check: sections, remembered page,
// immediate apply + persistence of every page (self-contained, no project
// needed; redirects QSettings itself).
int runSettingsCheck(const QString &shotPath);
// velcheck.cpp; PSG velocity model check: voice classification and the CGB
// channels' loudness detents (self-contained, no project needed).
int runVelocityModelCheck();
// velcheck.cpp; velocity-lane check (offscreen UI driving); the scratch
// project is read only, so a copy is not strictly required.
int runVelocityLaneCheck(const QString &projectRoot, const QString &songLabel,
                         const QString &screenshotPath = QString());
// eventviewcheck.cpp; raw MIDI event list check (model API + offscreen UI);
// the optional song label + path save that song's rendered event list.
int runEventViewCheck(const QString &projectRoot, const QString &screenshotSong = QString(),
                      const QString &screenshotPath = QString());

// midicheck.cpp; MIDI keyboard input check (docs/midi-input/PLAN.md): parse
// table, input ring, port plumbing without assuming devices, the test
// injector, Settings → MIDI persistence and live play in the window, with
// the song open; the optional path saves screenshots. Redirects QSettings
// itself.
int runMidiCheck(const QString &projectRoot, const QString &songLabel,
                 const QString &shotPath = QString());
// reccheck.cpp; MIDI recording check (docs/midi-input/PLAN.md step 3): the
// RecordingTake rules on fabricated stamps, then Record end to end in the
// window with the audio device parked. Writes into the project (a bundle
// export): scratch copy only. Redirects QSettings itself.
int runRecordCheck(const QString &projectRoot, const QString &songLabel);
// vkeycheck.cpp; Virtual MIDI Keyboard check (docs/virtual-keyboard/PLAN.md
// steps 2–3): the window driven offscreen with the song open, its notes read
// from the input ring with the audio device parked. Redirects QSettings
// itself; a voice edit writes the voicegroup preview under .porydaw/:
// scratch copy only.
int runVirtualKeyboardCheck(const QString &projectRoot, const QString &songLabel);
// cpucheck.cpp; GBA CPU readout check (docs/cpu-meter/PLAN.md steps 5-6): the
// song engine's published cost, the status bar's CPU item and the CPU dock,
// the song playing through the parked audio device. Redirects QSettings
// itself.
int runCpuCheck(const QString &projectRoot, const QString &songLabel);
// cpuprofilecheck.cpp; the offline CPU profile strip (docs/cpu-meter/PLAN.md
// step 7): the background render, its triggers, the strip and its toggle.
// Redirects QSettings itself.
int runCpuProfileCheck(const QString &projectRoot, const QString &songLabel);
// markercheck.cpp; the marker strip (docs/markers/PLAN.md steps 1-4): marker
// and key reading, edits, undo, text rules and ripples in the document, the
// strip and its key chips driven offscreen, View → Markers, Song Settings'
// Key row; with mid2agb (an explicit path, else the project's built one),
// that a marker and a key at markerTickLimit leave the built .s unchanged.
// Writes the song's .mid into the project: scratch copy only. Redirects
// QSettings itself.
int runMarkerCheck(const QString &projectRoot, const QString &songLabel,
                   const QString &mid2agbPath = QString());
// chordcheck.cpp; chord symbols and Roman numerals (docs/markers/PLAN.md §3,
// step 4): parsing, numeral derivation, key-aware spelling, voicing
// (self-contained, no project needed).
int runChordCheck();

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
#if defined(Q_OS_WIN) && QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    // The Windows dark theme renders badly; force light until the widgets are
    // audited for dark palettes. macOS keeps the system appearance.
    app.styleHints()->setColorScheme(Qt::ColorScheme::Light);
#endif
    // Fusion everywhere: the native windows11 style paints item-view
    // selections as low-contrast accent-colored per-cell pills and has
    // sticky-hover repaint bugs. Set after QApplication so it also wins
    // over -style/QT_STYLE_OVERRIDE — released binaries should look the
    // same on every machine.
    QApplication::setStyle(QStringLiteral("fusion"));
    QApplication::setApplicationName("porydaw");
    QApplication::setApplicationVersion(QStringLiteral(PORYDAW_VERSION));
    QApplication::setOrganizationName("huderlem");
    QIcon appIcon;
    for (int size : {16, 32, 48, 128, 256})
        appIcon.addFile(QStringLiteral(":/icons/porydaw-%1.png").arg(size));
    QApplication::setWindowIcon(appIcon);
    // Wayland ignores the window icon; it resolves the icon through the
    // desktop entry instead (Icon=porydaw in resources/porydaw.desktop).
    QGuiApplication::setDesktopFileName(QStringLiteral("porydaw"));
    if (!ui::initializeApplication(app))
        return 1;

    const QStringList args = app.arguments();
    if (args.contains(QStringLiteral("--version"))) {
        std::printf("porydaw %s (Qt %s)\n", PORYDAW_VERSION, qVersion());
        return 0;
    }
    const int selfTest = args.indexOf(QStringLiteral("--selftest"));
    if (selfTest >= 0 && selfTest + 2 < args.size()) {
        MainWindow window;
        window.show();
        return window.runSelfTest(args[selfTest + 1], args[selfTest + 2]) ? 0 : 1;
    }
    const int saveCheck = args.indexOf(QStringLiteral("--savecheck"));
    if (saveCheck >= 0 && saveCheck + 2 < args.size()) {
        const QString mid2agb = saveCheck + 3 < args.size() ? args[saveCheck + 3] : QString();
        return runSaveCheck(args[saveCheck + 1], args[saveCheck + 2], mid2agb);
    }
    const int onboardCheck = args.indexOf(QStringLiteral("--onboardcheck"));
    if (onboardCheck >= 0 && onboardCheck + 1 < args.size()) {
        const QString mid2agb = onboardCheck + 2 < args.size() ? args[onboardCheck + 2] : QString();
        return runOnboardCheck(args[onboardCheck + 1], mid2agb);
    }
    const int vgCheck = args.indexOf(QStringLiteral("--vgcheck"));
    if (vgCheck >= 0 && vgCheck + 2 < args.size())
        return runVgCheck(args[vgCheck + 1], args[vgCheck + 2]);
    const int vgSaveCheck = args.indexOf(QStringLiteral("--vgsavecheck"));
    if (vgSaveCheck >= 0 && vgSaveCheck + 2 < args.size()) {
        const QString shot = vgSaveCheck + 3 < args.size() ? args[vgSaveCheck + 3] : QString();
        return runVgSaveCheck(args[vgSaveCheck + 1], args[vgSaveCheck + 2], shot);
    }
    const int exportCheck = args.indexOf(QStringLiteral("--exportcheck"));
    if (exportCheck >= 0 && exportCheck + 2 < args.size())
        return runExportCheck(args[exportCheck + 1], args[exportCheck + 2]);
    const int mkCheck = args.indexOf(QStringLiteral("--mkcheck"));
    if (mkCheck >= 0 && mkCheck + 2 < args.size())
        return runMkCheck(args[mkCheck + 1], args[mkCheck + 2]);
    const int sessionCheck = args.indexOf(QStringLiteral("--sessioncheck"));
    if (sessionCheck >= 0 && sessionCheck + 2 < args.size())
        return runSessionCheck(args[sessionCheck + 1], args[sessionCheck + 2]);
    const int tabCheck = args.indexOf(QStringLiteral("--tabcheck"));
    if (tabCheck >= 0 && tabCheck + 3 < args.size())
        return runTabCheck(args[tabCheck + 1], args[tabCheck + 2], args[tabCheck + 3]);
    const int draftCheck = args.indexOf(QStringLiteral("--draftcheck"));
    if (draftCheck >= 0 && draftCheck + 1 < args.size())
        return runDraftCheck(args[draftCheck + 1]);
    if (args.contains(QStringLiteral("--loopcheck")))
        return runLoopCheck();
    if (args.contains(QStringLiteral("--chordcheck")))
        return runChordCheck();
    const int polyCheck = args.indexOf(QStringLiteral("--polycheck"));
    if (polyCheck >= 0) {
        const QString path = polyCheck + 1 < args.size() ? args[polyCheck + 1] : QString();
        return runPolyCheck(path);
    }
    const int sampleCheck = args.indexOf(QStringLiteral("--samplecheck"));
    if (sampleCheck >= 0 && sampleCheck + 1 < args.size()) {
        const QString corpus = sampleCheck + 2 < args.size() ? args[sampleCheck + 2] : QString();
        const QString shot = sampleCheck + 3 < args.size() ? args[sampleCheck + 3] : QString();
        return runSampleCheck(args[sampleCheck + 1], corpus, shot);
    }
    if (args.contains(QStringLiteral("--primecheck")))
        return runPrimeCheck();
    const int xcmdCheck = args.indexOf(QStringLiteral("--xcmdcheck"));
    if (xcmdCheck >= 0) {
        const bool hasCorpus =
            xcmdCheck + 1 < args.size() && !args[xcmdCheck + 1].startsWith(QStringLiteral("--"));
        return runXcmdCheck(hasCorpus ? args[xcmdCheck + 1] : QString());
    }
    if (args.contains(QStringLiteral("--smfcheck")))
        return runSmfCheck();
    const int ignoreCheck = args.indexOf(QStringLiteral("--ignorecheck"));
    if (ignoreCheck >= 0 && ignoreCheck + 1 < args.size())
        return runIgnoreCheck(args[ignoreCheck + 1]);
    const int bundleCheck = args.indexOf(QStringLiteral("--bundlecheck"));
    if (bundleCheck >= 0 && bundleCheck + 1 < args.size())
        return runBundleCheck(args[bundleCheck + 1]);
    if (args.contains(QStringLiteral("--metrocheck")))
        return runMetroCheck();
    if (args.contains(QStringLiteral("--transportcheck")))
        return runTransportCheck();
    if (args.contains(QStringLiteral("--audiocheck")))
        return runAudioCheck();
    const int midiCheck = args.indexOf(QStringLiteral("--midicheck"));
    if (midiCheck >= 0 && midiCheck + 2 < args.size()) {
        const QString shot = midiCheck + 3 < args.size() ? args[midiCheck + 3] : QString();
        return runMidiCheck(args[midiCheck + 1], args[midiCheck + 2], shot);
    }
    const int vkeyCheck = args.indexOf(QStringLiteral("--vkeycheck"));
    if (vkeyCheck >= 0 && vkeyCheck + 2 < args.size())
        return runVirtualKeyboardCheck(args[vkeyCheck + 1], args[vkeyCheck + 2]);
    const int cpuCheck = args.indexOf(QStringLiteral("--cpucheck"));
    if (cpuCheck >= 0 && cpuCheck + 2 < args.size())
        return runCpuCheck(args[cpuCheck + 1], args[cpuCheck + 2]);
    const int cpuProfileCheck = args.indexOf(QStringLiteral("--cpuprofilecheck"));
    if (cpuProfileCheck >= 0 && cpuProfileCheck + 2 < args.size())
        return runCpuProfileCheck(args[cpuProfileCheck + 1], args[cpuProfileCheck + 2]);
    const int markerCheck = args.indexOf(QStringLiteral("--markercheck"));
    if (markerCheck >= 0 && markerCheck + 2 < args.size()) {
        const QString mid2agb = markerCheck + 3 < args.size() ? args[markerCheck + 3] : QString();
        return runMarkerCheck(args[markerCheck + 1], args[markerCheck + 2], mid2agb);
    }
    const int recCheck = args.indexOf(QStringLiteral("--reccheck"));
    if (recCheck >= 0 && recCheck + 2 < args.size())
        return runRecordCheck(args[recCheck + 1], args[recCheck + 2]);
    if (args.contains(QStringLiteral("--keymapcheck")))
        return runKeymapCheck();
    const int scriptCheck = args.indexOf(QStringLiteral("--scriptcheck"));
    if (scriptCheck >= 0) {
#ifdef PORYDAW_SCRIPTING
        const auto optional = [&](int i) {
            return i < args.size() && !args[i].startsWith(QStringLiteral("--")) ? args[i]
                                                                                : QString();
        };
        return runScriptCheck(optional(scriptCheck + 1), optional(scriptCheck + 2));
#else
        std::fprintf(stderr, "scriptcheck: built with PORYDAW_SCRIPTING=OFF\n");
        return 1;
#endif
    }
    const int settingsCheck = args.indexOf(QStringLiteral("--settingscheck"));
    if (settingsCheck >= 0) {
        const QString shot = settingsCheck + 1 < args.size() ? args[settingsCheck + 1] : QString();
        return runSettingsCheck(shot);
    }
    if (args.contains(QStringLiteral("--velmodelcheck")))
        return runVelocityModelCheck();
    const int velCheck = args.indexOf(QStringLiteral("--velcheck"));
    if (velCheck >= 0 && velCheck + 2 < args.size()) {
        const QString shot = velCheck + 3 < args.size() ? args[velCheck + 3] : QString();
        return runVelocityLaneCheck(args[velCheck + 1], args[velCheck + 2], shot);
    }
    const int editCheck = args.indexOf(QStringLiteral("--editcheck"));
    if (editCheck >= 0 && editCheck + 1 < args.size())
        return runEditCheck(args[editCheck + 1]);
    const int noteIdCheck = args.indexOf(QStringLiteral("--noteidcheck"));
    if (noteIdCheck >= 0 && noteIdCheck + 1 < args.size())
        return runNoteIdCheck(args[noteIdCheck + 1]);
    const int eventViewCheck = args.indexOf(QStringLiteral("--eventviewcheck"));
    if (eventViewCheck >= 0 && eventViewCheck + 1 < args.size()) {
        const QString song =
            eventViewCheck + 2 < args.size() ? args[eventViewCheck + 2] : QString();
        const QString path =
            eventViewCheck + 3 < args.size() ? args[eventViewCheck + 3] : QString();
        return runEventViewCheck(args[eventViewCheck + 1], song, path);
    }
    const int rollCheck = args.indexOf(QStringLiteral("--rollcheck"));
    if (rollCheck >= 0 && rollCheck + 2 < args.size()) {
        const QString path = rollCheck + 3 < args.size() ? args[rollCheck + 3] : QString();
        return runRollCheck(args[rollCheck + 1], args[rollCheck + 2], path);
    }
    const int roundTrip = args.indexOf(QStringLiteral("--roundtrip"));
    if (roundTrip >= 0 && roundTrip + 1 < args.size()) {
        const QString mid2agb = roundTrip + 2 < args.size() ? args[roundTrip + 2] : QString();
        return runRoundTrip(args[roundTrip + 1], mid2agb);
    }
    const int viewCheck = args.indexOf(QStringLiteral("--viewcheck"));
    if (viewCheck >= 0 && viewCheck + 1 < args.size()) {
        const QString song = viewCheck + 2 < args.size() ? args[viewCheck + 2] : QString();
        const QString path = viewCheck + 3 < args.size() ? args[viewCheck + 3] : QString();
        return runViewCheck(args[viewCheck + 1], song, path);
    }

    MainWindow window;
    ui::showCoveredWhileRestoring(window, [&window, &args] {
        window.restoreSession();
        // `porydaw song.porysong`: positional song bundles open after the
        // restored tabs, so the bundle is what the user lands on.
        window.openCommandLinePaths(args.mid(1));
    });
    // After the main window shows, so the tool window opens over it.
    window.restoreVirtualKeyboard();
#ifdef PORYDAW_SCRIPTING
    // Interactive launches only: harnesses never run the user's plugins.
    window.loadPlugins();
#endif
    return app.exec();
}
