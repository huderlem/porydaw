#include "noteends.h"

#include <QString>
#include <algorithm>

namespace {

constexpr size_t kSlots = 16 * 256; // channel x raw key byte (notesForTrack's slots)

size_t slotOf(const SmfEvent &ev)
{
    return size_t(ev.channel()) * 256 + ev.data0;
}

// Index of each slot's last note end in the chunk (SIZE_MAX: none). A
// note-on after it has no end — the pairing rule looks only forward.
void lastEnds(const std::vector<SmfEvent> &evs, std::vector<size_t> *lastEnd)
{
    lastEnd->assign(kSlots, SIZE_MAX);
    for (size_t i = 0; i < evs.size(); i++) {
        if (evs[i].isChannel() && evs[i].isNoteEnd())
            (*lastEnd)[slotOf(evs[i])] = i;
    }
}

bool unterminatedAt(const std::vector<SmfEvent> &evs, size_t i, const std::vector<size_t> &lastEnd)
{
    if (!evs[i].isChannel() || !evs[i].isNoteOn())
        return false;
    const size_t last = lastEnd[slotOf(evs[i])];
    return last == SIZE_MAX || last < i;
}

// textIsLoopMarker in miditimeline.cpp: exactly the marker character after
// trimming ASCII whitespace, within the first 32 payload bytes.
bool loopMarkerText(const QByteArray &blob, char marker)
{
    const int len = std::min<int>(blob.size(), 32);
    int s = 0, e = len;
    const auto space = [&blob](int i) {
        const char c = blob[i];
        return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    };
    while (s < e && space(s))
        s++;
    while (e > s && space(e - 1))
        e--;
    return e - s == 1 && blob[s] == marker;
}

// The loop end tick exactly as MidiTimeline::build finds it (UINT64_MAX when
// the song has none): the first ']' text meta (0x01-0x07) in chunk/event
// order, skipping what that walk reads as names — each chunk's unprefixed
// 0x03 while the chunk has no name yet, and channel-scoped (prefixed) 0x03s
// whose text is not a marker. A '[' is never the end, even when it comes
// first.
uint64_t loopEndTick(const SmfFile &smf)
{
    for (const SmfTrack &track : smf.tracks) {
        SmfChannelPrefix prefix;
        bool named = false;
        for (const SmfEvent &ev : track.events) {
            prefix.observe(ev);
            if (!ev.isMeta() || ev.metaType < 0x01 || ev.metaType > 0x07)
                continue;
            if (ev.metaType == 0x03 && prefix.channel >= 0 && !smfMetaIsMarker(ev))
                continue;
            if (ev.metaType == 0x03 && prefix.channel < 0 && !named) {
                // MidiTimeline keeps looking for a name while the one it
                // read trims to nothing.
                const int len = std::min<int>(ev.blob.size(), 64);
                named = !QString::fromLatin1(ev.blob.constData(), len).trimmed().isEmpty();
                continue;
            }
            if (loopMarkerText(ev.blob, ']'))
                return ev.tick;
        }
    }
    return UINT64_MAX;
}

} // namespace

int countUnterminatedNotes(const SmfFile &smf)
{
    int count = 0;
    std::vector<size_t> lastEnd;
    for (const SmfTrack &track : smf.tracks) {
        lastEnds(track.events, &lastEnd);
        for (size_t i = 0; i < track.events.size(); i++)
            count += unterminatedAt(track.events, i, lastEnd) ? 1 : 0;
    }
    return count;
}

NoteEndPlan planUnterminatedNoteEnds(const SmfFile &smf)
{
    NoteEndPlan plan;
    plan.ends.resize(smf.tracks.size());
    plan.limits.resize(smf.tracks.size());

    // The song's end: its last event tick in any chunk. Loop markers are
    // events, so a loop end past the last note is already in here — the
    // same end MidiTimeline's lengthTicks reaches.
    uint64_t songEnd = 0;
    for (const SmfTrack &track : smf.tracks) {
        if (!track.events.empty())
            songEnd = std::max(songEnd, track.events.back().tick);
    }
    const uint64_t beat = std::max<uint64_t>(1, smf.division);
    const uint64_t loopEnd = loopEndTick(smf);

    std::vector<size_t> lastEnd;
    struct Open {
        size_t slot;
        uint64_t tick;
        size_t index;
    };
    std::vector<Open> open;
    for (size_t t = 0; t < smf.tracks.size(); t++) {
        const std::vector<SmfEvent> &evs = smf.tracks[t].events;
        lastEnds(evs, &lastEnd);
        open.clear();
        for (size_t i = 0; i < evs.size(); i++) {
            if (unterminatedAt(evs, i, lastEnd))
                open.push_back({slotOf(evs[i]), evs[i].tick, i});
        }
        if (open.empty())
            continue;
        plan.notes += int(open.size());
        // Group by slot; stable, so each slot's note-ons stay in file
        // order (ticks non-decreasing).
        std::stable_sort(open.begin(), open.end(),
                         [](const Open &a, const Open &b) { return a.slot < b.slot; });
        struct End {
            SmfEvent event;
            size_t limit;
        };
        std::vector<End> ends;
        for (size_t k = 0; k < open.size(); k++) {
            const Open &note = open[k];
            // A same-tick twin later in the slot shares this note's end:
            // emit one end per distinct tick, from the group's last member.
            if (k + 1 < open.size() && open[k + 1].slot == note.slot &&
                open[k + 1].tick == note.tick)
                continue;
            uint64_t endTick;
            size_t limit = SIZE_MAX;
            if (k + 1 < open.size() && open[k + 1].slot == note.slot) {
                endTick = open[k + 1].tick; // chain to the next note-on (strictly later)
                limit = open[k + 1].index;  // and land ahead of it
            } else {
                endTick = songEnd > note.tick ? songEnd : note.tick + beat;
            }
            // Never across the loop end: mid2agb would write the note as
            // TIE with its EOT past the GOTO, unreachable — held forever
            // and stacking every pass (TimelinePlayer's crossing-note rule).
            // At the loop end tick itself mid2agb emits note ends before the
            // GOTO, whatever the file order. Notes from the loop end on keep
            // the plain rule.
            if (note.tick < loopEnd && loopEnd < endTick) {
                endTick = loopEnd;
                limit = SIZE_MAX; // before the next note-on's tick: no bound needed
            }
            SmfEvent end;
            end.tick = endTick;
            end.status = uint8_t(0x90 | (note.slot / 256));
            end.data0 = uint8_t(note.slot % 256); // the raw key byte, >= 0x80 included
            end.data1 = 0;
            ends.push_back({end, limit});
        }
        // By tick for the merge; equal ticks keep slot order (deterministic).
        std::stable_sort(ends.begin(), ends.end(),
                         [](const End &a, const End &b) { return a.event.tick < b.event.tick; });
        plan.ends[t].reserve(ends.size());
        plan.limits[t].reserve(ends.size());
        for (const End &end : ends) {
            plan.ends[t].push_back(end.event);
            plan.limits[t].push_back(end.limit);
        }
    }
    return plan;
}

std::vector<size_t> insertEventsCanonical(SmfTrack *track, const std::vector<SmfEvent> &events,
                                          const std::vector<size_t> *limits)
{
    std::vector<SmfEvent> &evs = track->events;
    // Each event's canonical index in the ORIGINAL list. Consecutive events
    // of one tick and kind share it, so a tick group is walked once — the
    // whole pass stays linear even when every event shares one tick.
    std::vector<std::pair<size_t, size_t>> at; // (position, input order)
    at.reserve(events.size());
    size_t canonical = 0;
    const auto kind = [](const SmfEvent &e) {
        return e.isChannel() && e.isNoteEnd() ? 1 : e.isChannel() && e.typeNibble() >= 0xB ? 2 : 0;
    };
    for (size_t k = 0; k < events.size(); k++) {
        const SmfEvent &e = events[k];
        if (k == 0 || events[k - 1].tick != e.tick || kind(events[k - 1]) != kind(e))
            canonical = smfCanonicalInsertIndex(evs, e);
        const size_t limit = limits && k < limits->size() ? (*limits)[k] : SIZE_MAX;
        at.emplace_back(std::min(canonical, limit), k);
    }
    std::stable_sort(at.begin(), at.end(),
                     [](const auto &a, const auto &b) { return a.first < b.first; });

    std::vector<SmfEvent> merged;
    merged.reserve(evs.size() + events.size());
    std::vector<size_t> indices;
    indices.reserve(events.size());
    size_t next = 0;
    for (const auto &[pos, k] : at) {
        while (next < pos)
            merged.push_back(std::move(evs[next++]));
        indices.push_back(merged.size());
        merged.push_back(events[k]);
        track->endTick = std::max(track->endTick, events[k].tick);
    }
    while (next < evs.size())
        merged.push_back(std::move(evs[next++]));
    evs = std::move(merged);
    return indices;
}

int endUnterminatedNotes(SmfFile *smf)
{
    const NoteEndPlan plan = planUnterminatedNoteEnds(*smf);
    for (size_t t = 0; t < plan.ends.size(); t++) {
        if (!plan.ends[t].empty())
            insertEventsCanonical(&smf->tracks[t], plan.ends[t], &plan.limits[t]);
    }
    return plan.notes;
}
