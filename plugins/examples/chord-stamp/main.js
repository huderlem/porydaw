// Chord Stamp: turns the marker strip's chord progression into notes.
//
// Every chord marker ("Am7", "C/E", or "IV" once the song has a key) is a
// region running to the next marker. This plugin writes each region's
// chord into the selected track as one block chord lasting the whole
// region: a quick backing track to check the progression by ear, or a
// starting point to arpeggiate (see the arpeggiate example). Plain labels
// and "N.C." regions stay silent. With a time selection, only the chord
// regions that start inside it are stamped, each still whole (to the next
// marker, even past the selection's end).
//
// Shows porydaw.song.markers(): each marker's `chord` is null for a plain
// label, or the resolved chord with its pitch classes and `keys`, the
// voicing the strip plays when you click the band.

function stamp() {
    if (!porydaw.song.loaded) {
        porydaw.ui.statusMessage("Open a song first.");
        return;
    }
    var markers = porydaw.song.markers();
    var range = porydaw.selection.time();
    var track = porydaw.selection.track;
    var notes = [];
    var chords = 0;
    markers.forEach(function (m, i) {
        var end = i + 1 < markers.length ? markers[i + 1].tick : porydaw.song.endTick;
        if (!m.chord || m.chord.noChord || end <= m.tick)
            return;
        if (range && (m.tick < range.start || m.tick >= range.end))
            return;
        chords++;
        m.chord.keys.forEach(function (key) {
            notes.push({ tick: m.tick, key: key, len: end - m.tick, vel: 100 });
        });
    });
    if (!notes.length) {
        porydaw.ui.statusMessage(range ? "Nothing stamped: no chord markers start in the time selection."
                                       : "Nothing stamped: this song has no chord markers.");
        return;
    }
    var ids = porydaw.edit.transaction("Stamp chords", function () {
        return porydaw.edit.addNotes(track, notes);
    });
    ids = ids.filter(function (id) { return id !== 0; });
    porydaw.selection.setNotes(ids);
    porydaw.ui.statusMessage(ids.length
        ? "Stamped " + chords + (chords === 1 ? " chord" : " chords") + " (" + ids.length +
          " notes) onto track " + (track + 1) + "."
        : "Nothing stamped.");
}

export function activate() {
    var id = porydaw.actions.register({
        id: "stamp",
        name: "Stamp chords from markers",
        context: "global",
        run: stamp
    });
    porydaw.ui.menu().addItem({ label: "Stamp chords from markers", action: id });
}

export function deactivate() {}
