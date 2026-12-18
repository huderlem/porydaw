#include "keymap.h"

#include <QAction>
#include <QKeyEvent>
#include <QSettings>

#include <algorithm>
#include <string>

namespace keymap {

struct Def {
    const char *id;
    Context context;
    const char *category;
    const char *name;
    // Platform-adaptive default; UnknownKey means use `keys` instead.
    QKeySequence::StandardKey standard;
    // Portable-text alternates separated by ';' ("Delete;Backspace"). For a
    // modifier command this holds the default modifier chord ("Ctrl").
    const char *keys;
    // Mouse-gesture modifier command ("hold X and drag"): bound to a bare
    // modifier chord, never a key sequence.
    bool modifier;
    // Mouse-wheel command ("scroll with X held"): a modifier chord where
    // "None" in `keys` means the bare wheel — a real binding, unlike the
    // modifier commands' NoModifier-means-unbound.
    bool wheel;
};

// Owned storage behind a dynamic command's Def: the Def's const char*
// fields point into these, which never move (each entry is heap-allocated
// and held by unique_ptr for its whole registration).
struct DynamicEntry {
    std::string id;
    std::string category;
    std::string name;
    std::string keys;
    Def def;
};

namespace {

// Stable order: the settings UI lists commands exactly as they appear here.
const Def kDefs[] = {
    // File
    {"file.open_project", Context::Global, QT_TR_NOOP("File"), QT_TR_NOOP("Open Project"),
     QKeySequence::Open, ""},
    {"file.open_bundle", Context::Global, QT_TR_NOOP("File"), QT_TR_NOOP("Open Song Bundle"),
     QKeySequence::UnknownKey, ""},
    {"file.new_song", Context::Global, QT_TR_NOOP("File"), QT_TR_NOOP("New Song"),
     QKeySequence::New, ""},
    {"file.import_midi", Context::Global, QT_TR_NOOP("File"), QT_TR_NOOP("Import MIDI"),
     QKeySequence::UnknownKey, ""},
    {"file.save_song", Context::Global, QT_TR_NOOP("File"), QT_TR_NOOP("Save Song"),
     QKeySequence::Save, ""},
    {"file.register_song", Context::Global, QT_TR_NOOP("File"), QT_TR_NOOP("Register Song"),
     QKeySequence::UnknownKey, ""},
    {"file.close_tab", Context::Global, QT_TR_NOOP("File"), QT_TR_NOOP("Close Tab"),
     QKeySequence::Close, ""},
    {"file.export_wav", Context::Global, QT_TR_NOOP("File"), QT_TR_NOOP("Export WAV"),
     QKeySequence::UnknownKey, ""},
    {"file.export_bundle", Context::Global, QT_TR_NOOP("File"), QT_TR_NOOP("Export Song Bundle"),
     QKeySequence::UnknownKey, ""},
    {"file.quit", Context::Global, QT_TR_NOOP("File"), QT_TR_NOOP("Quit"), QKeySequence::Quit, ""},
    // Edit
    {"edit.undo", Context::Global, QT_TR_NOOP("Edit"), QT_TR_NOOP("Undo"), QKeySequence::Undo, ""},
    {"edit.redo", Context::Global, QT_TR_NOOP("Edit"), QT_TR_NOOP("Redo"), QKeySequence::Redo, ""},
    {"edit.song_settings", Context::Global, QT_TR_NOOP("Edit"), QT_TR_NOOP("Song Settings"),
     QKeySequence::UnknownKey, ""},
    {"edit.end_unterminated_notes", Context::Global, QT_TR_NOOP("Edit"),
     QT_TR_NOOP("End Unterminated Notes"), QKeySequence::UnknownKey, ""},
    // The platform Preferences key where there is one (⌘, on macOS);
    // Ctrl+, everywhere the platform leaves it unbound.
    {"edit.settings", Context::Global, QT_TR_NOOP("Edit"), QT_TR_NOOP("Settings"),
     QKeySequence::Preferences, "Ctrl+,"},
    // View
    {"view.event_list", Context::Global, QT_TR_NOOP("View"), QT_TR_NOOP("MIDI Event List"),
     QKeySequence::UnknownKey, "Ctrl+Shift+E"},
    {"view.script_console", Context::Global, QT_TR_NOOP("View"), QT_TR_NOOP("Script Console"),
     QKeySequence::UnknownKey, "Ctrl+Shift+J"},
    {"view.velocity_colors", Context::Global, QT_TR_NOOP("View"),
     QT_TR_NOOP("Color Notes by Velocity"), QKeySequence::UnknownKey, ""},
    {"view.note_names", Context::Global, QT_TR_NOOP("View"), QT_TR_NOOP("Show Note Names"),
     QKeySequence::UnknownKey, ""},
    // docs/markers/PLAN.md M12: the keyboard column's chord and scale guide.
    {"view.chord_guide", Context::Global, QT_TR_NOOP("View"), QT_TR_NOOP("Chord Guide"),
     QKeySequence::UnknownKey, ""},
    {"view.companion", Context::Global, QT_TR_NOOP("View"), QT_TR_NOOP("Show Beat Companion"),
     QKeySequence::UnknownKey, ""},
    // docs/virtual-keyboard/PLAN.md D1: Reaper's chord for its virtual
    // keyboard. A window shortcut on the main window (WindowShortcut), so a
    // text field there never sees Alt+B, and the menu bar has no &B.
    {"view.virtual_keyboard", Context::Global, QT_TR_NOOP("View"),
     QT_TR_NOOP("Virtual MIDI Keyboard"), QKeySequence::UnknownKey, "Alt+B"},
    // Tools
    {"midi.panic", Context::Global, QT_TR_NOOP("Tools"), QT_TR_NOOP("MIDI: All Notes Off"),
     QKeySequence::UnknownKey, ""},
    {"tools.import_sample", Context::Global, QT_TR_NOOP("Tools"), QT_TR_NOOP("Import Sample"),
     QKeySequence::UnknownKey, ""},
    // Transport
    {"transport.go_to_start", Context::Global, QT_TR_NOOP("Transport"), QT_TR_NOOP("Go to Start"),
     QKeySequence::UnknownKey, "Home"},
    {"transport.play", Context::Global, QT_TR_NOOP("Transport"), QT_TR_NOOP("Play"),
     QKeySequence::UnknownKey, ""},
    {"transport.play_pause", Context::Global, QT_TR_NOOP("Transport"), QT_TR_NOOP("Play/Stop"),
     QKeySequence::UnknownKey, "Space"},
    {"transport.pause", Context::Global, QT_TR_NOOP("Transport"), QT_TR_NOOP("Pause"),
     QKeySequence::UnknownKey, ""},
    {"transport.stop", Context::Global, QT_TR_NOOP("Transport"), QT_TR_NOOP("Stop"),
     QKeySequence::UnknownKey, ""},
    {"transport.loop", Context::Global, QT_TR_NOOP("Transport"), QT_TR_NOOP("Toggle Loop"),
     QKeySequence::UnknownKey, ""},
    // A bare letter, so like M/S/V/A/B it dispatches through handleEditKey
    // from the focused roll/lanes surface, never as a window shortcut: one
    // would fire in place of the type-ahead of the song list, the voicegroup
    // tree, the event list and combo boxes, which don't claim plain letters.
    {"transport.record", Context::PianoRoll, QT_TR_NOOP("Transport"), QT_TR_NOOP("Record"),
     QKeySequence::UnknownKey, "R"},
    // Bare like Record's, for the same reason.
    {"transport.metronome", Context::PianoRoll, QT_TR_NOOP("Transport"),
     QT_TR_NOOP("Toggle Metronome"), QKeySequence::UnknownKey, "C"},
    // Punch recording (docs/punch/PLAN.md P1): no default key.
    {"transport.punch", Context::Global, QT_TR_NOOP("Transport"), QT_TR_NOOP("Toggle Punch"),
     QKeySequence::UnknownKey, ""},
    {"transport.follow_playhead", Context::Global, QT_TR_NOOP("Transport"),
     QT_TR_NOOP("Follow Playhead"), QKeySequence::UnknownKey, ""},
    // Songs dock
    {"songs.find", Context::Global, QT_TR_NOOP("Songs"), QT_TR_NOOP("Find Song"),
     QKeySequence::Find, ""},
    // Help
    {"help.about", Context::Global, QT_TR_NOOP("Help"), QT_TR_NOOP("About porydaw"),
     QKeySequence::UnknownKey, ""},
    // Piano roll. The old modifier-changes-the-step families (Ctrl+Up, with
    // Shift meaning an octave) are split into explicit commands so each step
    // is independently rebindable.
    {"roll.copy", Context::PianoRoll, QT_TR_NOOP("Piano Roll"), QT_TR_NOOP("Copy Selection"),
     QKeySequence::Copy, ""},
    {"roll.cut", Context::PianoRoll, QT_TR_NOOP("Piano Roll"), QT_TR_NOOP("Cut Selection"),
     QKeySequence::Cut, ""},
    {"roll.paste", Context::PianoRoll, QT_TR_NOOP("Piano Roll"), QT_TR_NOOP("Paste at Edit Cursor"),
     QKeySequence::Paste, ""},
    {"roll.select_all", Context::PianoRoll, QT_TR_NOOP("Piano Roll"),
     QT_TR_NOOP("Select All Notes"), QKeySequence::SelectAll, ""},
    {"roll.delete", Context::PianoRoll, QT_TR_NOOP("Piano Roll"), QT_TR_NOOP("Delete Selection"),
     QKeySequence::UnknownKey, "Delete;Backspace"},
    {"roll.transpose_up", Context::PianoRoll, QT_TR_NOOP("Piano Roll"),
     QT_TR_NOOP("Transpose Up (Semitone)"), QKeySequence::UnknownKey, "Ctrl+Up"},
    {"roll.transpose_down", Context::PianoRoll, QT_TR_NOOP("Piano Roll"),
     QT_TR_NOOP("Transpose Down (Semitone)"), QKeySequence::UnknownKey, "Ctrl+Down"},
    {"roll.transpose_up_octave", Context::PianoRoll, QT_TR_NOOP("Piano Roll"),
     QT_TR_NOOP("Transpose Up (Octave)"), QKeySequence::UnknownKey, "Ctrl+Shift+Up"},
    {"roll.transpose_down_octave", Context::PianoRoll, QT_TR_NOOP("Piano Roll"),
     QT_TR_NOOP("Transpose Down (Octave)"), QKeySequence::UnknownKey, "Ctrl+Shift+Down"},
    {"roll.nudge_left", Context::PianoRoll, QT_TR_NOOP("Piano Roll"), QT_TR_NOOP("Nudge Left"),
     QKeySequence::UnknownKey, "Ctrl+Left"},
    {"roll.nudge_right", Context::PianoRoll, QT_TR_NOOP("Piano Roll"), QT_TR_NOOP("Nudge Right"),
     QKeySequence::UnknownKey, "Ctrl+Right"},
    // Toggle the header buttons from the keyboard, over the whole
    // multi-track scope (the selected track plus Ctrl/Shift-scoped rows).
    {"roll.mute_tracks", Context::PianoRoll, QT_TR_NOOP("Piano Roll"),
     QT_TR_NOOP("Mute Selected Tracks"), QKeySequence::UnknownKey, "M"},
    {"roll.solo_tracks", Context::PianoRoll, QT_TR_NOOP("Piano Roll"),
     QT_TR_NOOP("Solo Selected Tracks"), QKeySequence::UnknownKey, "S"},
    // The velocity lane's pane toggle. A bare letter, so it dispatches
    // through handleEditKey from the focused roll/lanes surface like M/S/B
    // — never as a window shortcut, which would eat the key in text fields.
    {"view.velocity_lane", Context::PianoRoll, QT_TR_NOOP("Piano Roll"),
     QT_TR_NOOP("Toggle Velocity Lane"), QKeySequence::UnknownKey, "V"},
    // The automation lanes' pane toggle, V's sibling. Bare A is free —
    // "select all" is Ctrl+A — and it dispatches the same way, never as a
    // window shortcut.
    {"view.automation_lanes", Context::PianoRoll, QT_TR_NOOP("Piano Roll"),
     QT_TR_NOOP("Toggle Automation Lanes"), QKeySequence::UnknownKey, "A"},
    // Ableton-style pencil for the automation lanes ("B is for Bencil" —
    // reachable without taking the right hand off the mouse). Dispatched
    // through handleEditKey like M/S, so text inputs keep the letter.
    {"automation.pencil_mode", Context::PianoRoll, QT_TR_NOOP("Piano Roll"),
     QT_TR_NOOP("Toggle Automation Pencil Mode"), QKeySequence::UnknownKey, "B"},
    // Ableton-style: hold the modifier and drag vertically anywhere on a
    // note to adjust its velocity. Qt maps Ctrl to Cmd on macOS.
    {"roll.velocity_drag", Context::PianoRoll, QT_TR_NOOP("Piano Roll"),
     QT_TR_NOOP("Adjust Velocity (Hold + Drag Note)"), QKeySequence::UnknownKey, "Ctrl", true},
    // Markers (docs/markers/PLAN.md M5): add a marker at the edit cursor (or
    // rename the one there) through the strip's inline editor. Dispatched
    // through handleEditKey like M/S, so a text field keeps Shift+M.
    {"markers.add_at_cursor", Context::PianoRoll, QT_TR_NOOP("Markers"),
     QT_TR_NOOP("Add Marker at Edit Cursor"), QKeySequence::UnknownKey, "Shift+M"},
    // M13: a marker at the selection's first note, named after the chord
    // the selected notes spell. No default key: none is both free in the
    // roll and natural.
    {"markers.add_from_selection", Context::PianoRoll, QT_TR_NOOP("Markers"),
     QT_TR_NOOP("Add Marker from Selection"), QKeySequence::UnknownKey, ""},
    // M6: the edit cursor to the previous / next marker. No default: the
    // natural Ctrl+Left/Right are the roll's Nudge in the same context.
    {"markers.previous", Context::PianoRoll, QT_TR_NOOP("Markers"),
     QT_TR_NOOP("Go to Previous Marker"), QKeySequence::UnknownKey, ""},
    {"markers.next", Context::PianoRoll, QT_TR_NOOP("Markers"), QT_TR_NOOP("Go to Next Marker"),
     QKeySequence::UnknownKey, ""},
    // Velocity lane: hold the modifier while starting a gesture to write
    // exact velocities on a PSG track instead of the voice's own detents.
    // Captured at the press, so the values a drag lands on cannot change
    // under it; a Shift ramp adds its Shift to whatever this is bound to.
    {"velocity.detent_unlock", Context::Velocity, QT_TR_NOOP("Velocity Lane"),
     QT_TR_NOOP("Unlock Detents (Hold)"), QKeySequence::UnknownKey, "Ctrl", true},
    // Time selection: hold the chord and drag anywhere inside the band (roll,
    // lanes or ruler) to slide its contents horizontally; the duplicate
    // chord leaves the originals and drops a copy where the drag lands.
    // Alt rather than Ctrl: inside the band the range chord pre-empts the
    // roll's own Ctrl gestures (velocity drag, click-to-toggle selection),
    // so sharing Ctrl would silently shadow them.
    {"range.move", Context::TimeSelection, QT_TR_NOOP("Time Selection"),
     QT_TR_NOOP("Move Contents (Hold + Drag Band)"), QKeySequence::UnknownKey, "Alt", true},
    {"range.duplicate", Context::TimeSelection, QT_TR_NOOP("Time Selection"),
     QT_TR_NOOP("Duplicate Contents (Hold + Drag Band)"), QKeySequence::UnknownKey, "Ctrl+Alt",
     true},
    // Insert empty space: no band needed — hold the chord and drag right
    // from anywhere on the ruler (whole song), the roll (the selected tracks)
    // or a lane row (that row) to open a gap there; everything after it
    // shifts right. Shift+Alt keeps it in the Alt family with the two band
    // chords and clear of Alt alone (fine snap) and Ctrl (velocity drag,
    // axis lock) on the surfaces it starts from.
    {"range.insert_space", Context::TimeSelection, QT_TR_NOOP("Time Selection"),
     QT_TR_NOOP("Insert Empty Space (Hold + Drag)"), QKeySequence::UnknownKey, "Shift+Alt", true},
    // MIDI event list: same-tick reorder nudges (the keyboard face of the
    // row drag).
    {"eventlist.move_up", Context::EventList, QT_TR_NOOP("MIDI Event List"),
     QT_TR_NOOP("Move Event Up (Same Tick)"), QKeySequence::UnknownKey, "Alt+Up"},
    {"eventlist.move_down", Context::EventList, QT_TR_NOOP("MIDI Event List"),
     QT_TR_NOOP("Move Event Down (Same Tick)"), QKeySequence::UnknownKey, "Alt+Down"},
    // Voicegroup dock: one voice at a time through the system clipboard, as
    // its macro line. Its own context, so the roll's Copy/Paste keep the
    // same keys.
    {"voicegroup.copy", Context::Voicegroup, QT_TR_NOOP("Voicegroup"), QT_TR_NOOP("Copy Voice"),
     QKeySequence::Copy, ""},
    {"voicegroup.paste", Context::Voicegroup, QT_TR_NOOP("Voicegroup"), QT_TR_NOOP("Paste Voice"),
     QKeySequence::Paste, ""},
    // Mouse wheel: which held chord makes scrolling zoom or pan the song
    // view. Every DAW picks these differently, so all four are rebindable;
    // the defaults keep porydaw's REAPER-style feel. Each surface maps the
    // vertical pair to its own axis (key height in the roll, lane-row
    // height in the automation lanes) and falls back where it has none.
    {"wheel.zoom_timeline", Context::Wheel, QT_TR_NOOP("Mouse Wheel"),
     QT_TR_NOOP("Zoom In/Out (Timeline)"), QKeySequence::UnknownKey, "None", false, true},
    {"wheel.zoom_vertical", Context::Wheel, QT_TR_NOOP("Mouse Wheel"),
     QT_TR_NOOP("Zoom In/Out (Key/Lane Height)"), QKeySequence::UnknownKey, "Ctrl", false, true},
    {"wheel.pan_horizontal", Context::Wheel, QT_TR_NOOP("Mouse Wheel"),
     QT_TR_NOOP("Pan Left/Right"), QKeySequence::UnknownKey, "Shift", false, true},
    {"wheel.pan_vertical", Context::Wheel, QT_TR_NOOP("Mouse Wheel"), QT_TR_NOOP("Pan Up/Down"),
     QKeySequence::UnknownKey, "Alt", false, true},
};

QList<QKeySequence> defaultBindings(const Def &def)
{
    if (def.modifier || def.wheel) // chords are not key sequences
        return {};
    if (def.standard != QKeySequence::UnknownKey) {
        // A standard key with no binding on this platform (Preferences on
        // Windows/X11) falls through to the literal fallback.
        const QList<QKeySequence> platform = QKeySequence::keyBindings(def.standard);
        if (!platform.isEmpty())
            return platform;
    }
    QList<QKeySequence> out;
    const QString keys = QLatin1String(def.keys);
    // ';' separates alternates; QKeySequence's own multi-stroke separator is
    // ", " so the two never collide.
    for (const QString &part : keys.split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
        const QKeySequence seq = QKeySequence::fromString(part, QKeySequence::PortableText);
        if (!seq.isEmpty())
            out.append(seq);
    }
    return out;
}

QString settingsKey(const QString &id)
{
    return QStringLiteral("keymap/") + id;
}

// Wheel chord text: "None" is the bare wheel; anything else must parse as
// a chord, and garbage reports nullopt so callers can fall back.
std::optional<Qt::KeyboardModifiers> wheelFromText(const QString &text)
{
    if (text.compare(QLatin1String("None"), Qt::CaseInsensitive) == 0)
        return Qt::KeyboardModifiers(Qt::NoModifier);
    const Qt::KeyboardModifiers mods = Registry::modifierFromText(text);
    if (mods == Qt::NoModifier)
        return std::nullopt;
    return mods;
}

// The active time selection is an overlay on the roll and the lanes, not a
// focus scope of its own: inside the band its chord fires on the same press
// the surface's own gestures would take, so the two must not share one.
bool bandOverlays(Context c)
{
    return c == Context::PianoRoll || c == Context::Velocity;
}

// Global shortcuts stay live while any local context has focus.
bool contextsOverlap(Context a, Context b)
{
    if (a == b || a == Context::Global || b == Context::Global)
        return true;
    return (a == Context::TimeSelection && bandOverlays(b)) ||
           (b == Context::TimeSelection && bandOverlays(a));
}

Qt::KeyboardModifiers shortcutModifiers(Qt::KeyboardModifiers modifiers)
{
    return modifiers &
           (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier);
}

// Wheel chords never bind Meta (the picker does not offer it), so it is
// masked rather than mismatching: on macOS the physical Ctrl key arrives
// as Meta, and a resting Ctrl must not kill the wheel.
Qt::KeyboardModifiers wheelModifiers(Qt::KeyboardModifiers modifiers)
{
    return shortcutModifiers(modifiers) & ~Qt::MetaModifier;
}

// Wheel command id per WheelAction, indexed by int(action) - 1.
constexpr const char *kWheelActionIds[kWheelActionCount] = {
    "wheel.zoom_timeline",
    "wheel.zoom_vertical",
    "wheel.pan_horizontal",
    "wheel.pan_vertical",
};

} // namespace

Registry::Registry() = default;
Registry::~Registry() = default;

const Def *Registry::findDef(const QString &id) const
{
    for (const Def &def : kDefs) {
        if (id == QLatin1String(def.id))
            return &def;
    }
    for (const auto &entry : m_dynamic) {
        if (id == QLatin1String(entry->def.id))
            return &entry->def;
    }
    return nullptr;
}

std::vector<const Def *> Registry::allDefs() const
{
    std::vector<const Def *> out;
    out.reserve(std::size(kDefs) + m_dynamic.size());
    for (const Def &def : kDefs)
        out.push_back(&def);
    for (const auto &entry : m_dynamic)
        out.push_back(&entry->def);
    return out;
}

bool Registry::registerDynamic(const DynamicCommand &command)
{
    if (command.id.isEmpty() || command.context == Context::Wheel || findDef(command.id))
        return false;
    auto entry = std::make_unique<DynamicEntry>();
    entry->id = command.id.toStdString();
    entry->category = command.category.toStdString();
    entry->name = command.name.toStdString();
    entry->keys = command.defaultKeys.toStdString();
    entry->def = Def{entry->id.c_str(),
                     command.context,
                     entry->category.c_str(),
                     entry->name.c_str(),
                     QKeySequence::UnknownKey,
                     entry->keys.c_str(),
                     false,
                     false};
    m_dynamic.push_back(std::move(entry));
    applyToActions();
    emit commandsChanged();
    return true;
}

void Registry::unregisterDynamic(const QString &id)
{
    const auto it = std::find_if(m_dynamic.begin(), m_dynamic.end(), [&](const auto &entry) {
        return id == QLatin1String(entry->def.id);
    });
    if (it == m_dynamic.end())
        return;
    // Actions attached to the command die with their plugin; drop the
    // entries now so applyToActions never resolves a vanished id.
    m_actions.removeIf([&](const Attached &a) { return a.id == id; });
    m_dynamic.erase(it);
    emit commandsChanged();
}

bool Registry::isDynamic(const QString &id) const
{
    return std::any_of(m_dynamic.begin(), m_dynamic.end(),
                       [&](const auto &entry) { return id == QLatin1String(entry->def.id); });
}

Registry &Registry::instance()
{
    static Registry registry;
    return registry;
}

QList<CommandInfo> Registry::commands() const
{
    QList<CommandInfo> out;
    out.reserve(int(std::size(kDefs) + m_dynamic.size()));
    for (const Def &def : kDefs) {
        out.append({QLatin1String(def.id), def.context, tr(def.category), tr(def.name),
                    defaultBindings(def), def.modifier, def.wheel});
    }
    // Dynamic names/categories are plugin-provided text, already user-facing.
    for (const auto &entry : m_dynamic) {
        const Def &def = entry->def;
        out.append({QLatin1String(def.id), def.context, QString::fromStdString(entry->category),
                    QString::fromStdString(entry->name), defaultBindings(def), false, false});
    }
    return out;
}

CommandInfo Registry::command(const QString &id) const
{
    const Def *def = findDef(id);
    if (!def)
        return {};
    return {QLatin1String(def->id), def->context,  tr(def->category), tr(def->name),
            defaultBindings(*def),  def->modifier, def->wheel};
}

QList<QKeySequence> Registry::bindings(const QString &id) const
{
    const Def *def = findDef(id);
    Q_ASSERT(def);
    if (!def || def->modifier || def->wheel)
        return {};
    const QSettings settings;
    const QString key = settingsKey(id);
    if (!settings.contains(key))
        return defaultBindings(*def);
    const QString stored = settings.value(key).toString();
    if (stored.isEmpty()) // explicitly unbound
        return {};
    const QKeySequence seq = QKeySequence::fromString(stored, QKeySequence::PortableText);
    if (seq.isEmpty()) // unparseable hand-edited value: fall back
        return defaultBindings(*def);
    return {seq};
}

bool Registry::isOverridden(const QString &id) const
{
    const QSettings settings;
    return settings.contains(settingsKey(id));
}

void Registry::setBinding(const QString &id, const QKeySequence &sequence)
{
    const Def *def = findDef(id);
    Q_ASSERT(def && !def->modifier && !def->wheel);
    if (!def || def->modifier || def->wheel)
        return;
    QSettings settings;
    // Setting a command back to its (sole) default is a reset, keeping the
    // store delta-only.
    const QList<QKeySequence> defaults = defaultBindings(*def);
    if (!sequence.isEmpty() && defaults.size() == 1 && defaults[0] == sequence)
        settings.remove(settingsKey(id));
    else
        settings.setValue(settingsKey(id), sequence.toString(QKeySequence::PortableText));
    applyToActions();
    storeChanged();
}

Qt::KeyboardModifiers Registry::modifierBinding(const QString &id) const
{
    const Def *def = findDef(id);
    Q_ASSERT(def && def->modifier);
    if (!def || !def->modifier)
        return Qt::NoModifier;
    const auto cached = m_modifierChords.constFind(id);
    if (cached != m_modifierChords.constEnd())
        return *cached;
    const auto resolve = [&]() -> Qt::KeyboardModifiers {
        const QSettings settings;
        const QString key = settingsKey(id);
        if (!settings.contains(key))
            return modifierFromText(QLatin1String(def->keys));
        const QString stored = settings.value(key).toString();
        if (stored.isEmpty()) // explicitly unbound: the gesture is off
            return Qt::NoModifier;
        const Qt::KeyboardModifiers mods = modifierFromText(stored);
        if (mods == Qt::NoModifier) // unparseable hand-edited value: fall back
            return modifierFromText(QLatin1String(def->keys));
        return mods;
    };
    const Qt::KeyboardModifiers mods = resolve();
    m_modifierChords.insert(id, mods);
    return mods;
}

bool Registry::matchesModifier(Qt::KeyboardModifiers mods, const QString &id) const
{
    const auto binding = modifierBinding(id);
    return binding != Qt::NoModifier && shortcutModifiers(mods) == binding;
}

bool Registry::isModifierKey(int key)
{
    return key == Qt::Key_Control || key == Qt::Key_Shift || key == Qt::Key_Alt ||
           key == Qt::Key_Meta;
}

void Registry::setModifierBinding(const QString &id, Qt::KeyboardModifiers mods)
{
    const Def *def = findDef(id);
    Q_ASSERT(def && def->modifier);
    if (!def || !def->modifier)
        return;
    QSettings settings;
    // Same delta-only store as setBinding: the default is a reset, and
    // NoModifier persists as the empty "explicitly unbound" marker.
    if (mods != Qt::NoModifier && mods == modifierFromText(QLatin1String(def->keys)))
        settings.remove(settingsKey(id));
    else
        settings.setValue(settingsKey(id), mods == Qt::NoModifier ? QString() : modifierText(mods));
    storeChanged();
}

std::optional<Qt::KeyboardModifiers> Registry::wheelBinding(const QString &id) const
{
    const Def *def = findDef(id);
    Q_ASSERT(def && def->wheel);
    if (!def || !def->wheel)
        return std::nullopt;
    const QSettings settings;
    const QString key = settingsKey(id);
    if (!settings.contains(key))
        return wheelFromText(QLatin1String(def->keys));
    const QString stored = settings.value(key).toString();
    if (stored.isEmpty()) // explicitly unbound: the wheel action is off
        return std::nullopt;
    const auto mods = wheelFromText(stored);
    if (!mods) // unparseable hand-edited value: fall back
        return wheelFromText(QLatin1String(def->keys));
    return mods;
}

void Registry::setWheelBinding(const QString &id, std::optional<Qt::KeyboardModifiers> mods)
{
    const Def *def = findDef(id);
    Q_ASSERT(def && def->wheel);
    if (!def || !def->wheel)
        return;
    QSettings settings;
    // Same delta-only store as the other kinds: the default is a reset,
    // unbound persists as the empty marker, and the bare wheel as "None".
    const QString text = !mods                     ? QString()
                         : *mods == Qt::NoModifier ? QStringLiteral("None")
                                                   : modifierText(*mods);
    if (mods && mods == wheelFromText(QLatin1String(def->keys)))
        settings.remove(settingsKey(id));
    else
        settings.setValue(settingsKey(id), text);
    storeChanged();
}

bool Registry::matchesWheel(Qt::KeyboardModifiers mods, const QString &id) const
{
    const auto binding = wheelBinding(id);
    return binding && *binding == wheelModifiers(mods);
}

const std::array<std::optional<Qt::KeyboardModifiers>, kWheelActionCount> &
Registry::wheelChords() const
{
    if (!m_wheelChords) {
        std::array<std::optional<Qt::KeyboardModifiers>, kWheelActionCount> chords;
        for (int i = 0; i < kWheelActionCount; ++i)
            chords[i] = wheelBinding(QLatin1String(kWheelActionIds[i]));
        m_wheelChords = chords;
    }
    return *m_wheelChords;
}

WheelAction Registry::wheelAction(Qt::KeyboardModifiers mods) const
{
    const Qt::KeyboardModifiers chord = wheelModifiers(mods);
    const auto &chords = wheelChords();
    for (int i = 0; i < kWheelActionCount; ++i) {
        if (chords[i] && *chords[i] == chord)
            return WheelAction(i + 1);
    }
    return WheelAction::None;
}

void Registry::storeChanged()
{
    m_wheelChords.reset();
    m_modifierChords.clear();
    emit bindingsChanged();
}

QStringList Registry::wheelConflicts(const QString &excludeId, Qt::KeyboardModifiers mods) const
{
    QStringList out;
    for (const Def *defp : allDefs()) {
        const Def &def = *defp;
        const QString id = QLatin1String(def.id);
        if (!def.wheel || id == excludeId)
            continue;
        const auto binding = wheelBinding(id);
        if (binding && *binding == wheelModifiers(mods))
            out.append(id);
    }
    return out;
}

QString Registry::modifierText(Qt::KeyboardModifiers mods)
{
    // Portable text on purpose (it is also the storage form); Qt's own
    // portable sequence text spells modifiers the same way.
    QStringList parts;
    if (mods & Qt::ControlModifier)
        parts.append(QStringLiteral("Ctrl"));
    if (mods & Qt::ShiftModifier)
        parts.append(QStringLiteral("Shift"));
    if (mods & Qt::AltModifier)
        parts.append(QStringLiteral("Alt"));
    if (mods & Qt::MetaModifier)
        parts.append(QStringLiteral("Meta"));
    return parts.join(QLatin1Char('+'));
}

Qt::KeyboardModifiers Registry::modifierFromText(const QString &text)
{
    Qt::KeyboardModifiers mods = Qt::NoModifier;
    const QStringList parts = text.split(QLatin1Char('+'), Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        const QString token = part.trimmed();
        if (token.compare(QLatin1String("Ctrl"), Qt::CaseInsensitive) == 0)
            mods |= Qt::ControlModifier;
        else if (token.compare(QLatin1String("Shift"), Qt::CaseInsensitive) == 0)
            mods |= Qt::ShiftModifier;
        else if (token.compare(QLatin1String("Alt"), Qt::CaseInsensitive) == 0)
            mods |= Qt::AltModifier;
        else if (token.compare(QLatin1String("Meta"), Qt::CaseInsensitive) == 0)
            mods |= Qt::MetaModifier;
        else
            return Qt::NoModifier;
    }
    return mods;
}

void Registry::resetBinding(const QString &id)
{
    QSettings settings;
    settings.remove(settingsKey(id));
    applyToActions();
    storeChanged();
}

void Registry::resetAll()
{
    QSettings settings;
    settings.remove(QStringLiteral("keymap"));
    applyToActions();
    storeChanged();
}

QStringList Registry::conflicts(const QString &excludeId, Context context,
                                const QKeySequence &sequence) const
{
    QStringList out;
    if (sequence.isEmpty())
        return out;
    for (const Def *defp : allDefs()) {
        const Def &def = *defp;
        const QString id = QLatin1String(def.id);
        if (id == excludeId || !contextsOverlap(context, def.context))
            continue;
        if (bindings(id).contains(sequence))
            out.append(id);
    }
    return out;
}

QStringList Registry::defaultConflicts(const QString &excludeId, Context context,
                                       const QKeySequence &sequence) const
{
    QStringList out;
    if (sequence.isEmpty())
        return out;
    for (const Def *defp : allDefs()) {
        const Def &def = *defp;
        const QString id = QLatin1String(def.id);
        if (id == excludeId || !contextsOverlap(context, def.context))
            continue;
        if (defaultBindings(def).contains(sequence))
            out.append(id);
    }
    return out;
}

QStringList Registry::modifierConflicts(const QString &excludeId, Context context,
                                        Qt::KeyboardModifiers mods) const
{
    QStringList out;
    if (mods == Qt::NoModifier)
        return out;
    for (const Def *defp : allDefs()) {
        const Def &def = *defp;
        const QString id = QLatin1String(def.id);
        if (!def.modifier || id == excludeId || !contextsOverlap(context, def.context))
            continue;
        if (modifierBinding(id) == mods)
            out.append(id);
    }
    return out;
}

bool Registry::matches(const QKeyEvent *event, const QString &id) const
{
    const int key = event->key();
    if (key == 0 || key == Qt::Key_unknown || isModifierKey(key))
        return false;
    // Keypad arrows arrive with KeypadModifier set; bindings never carry it.
    const auto mods = shortcutModifiers(event->modifiers());
    const int combined = key | int(mods.toInt());
    for (const QKeySequence &seq : bindings(id)) {
        if (seq.count() == 1 && seq[0].toCombined() == combined)
            return true;
    }
    return false;
}

void Registry::attach(const QString &id, QAction *action)
{
    Q_ASSERT(findDef(id) && !findDef(id)->modifier && !findDef(id)->wheel);
    m_actions.append({id, QPointer<QAction>(action)});
    action->setShortcuts(bindings(id));
}

QList<QAction *> Registry::attachedActions() const
{
    QList<QAction *> out;
    for (const Attached &a : m_actions) {
        if (a.action)
            out.append(a.action.data());
    }
    return out;
}

void Registry::applyToActions()
{
    m_actions.removeIf([](const Attached &a) { return a.action.isNull(); });
    for (const Attached &a : m_actions)
        a.action->setShortcuts(bindings(a.id));
}

} // namespace keymap
