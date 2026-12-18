#pragma once

#include "core/songkey.h"

#include <QString>
#include <cstdint>
#include <optional>
#include <vector>

// Chord symbols in marker labels (docs/markers/PLAN.md §3, M9, M17-M19):
// literal symbols ("Am7", "C/E", "N.C.") and Roman numerals ("IV", "V7",
// "bVII", "vii°") resolved against a key. No Qt UI dependency: the marker
// strip, the chord guide (step 5) and the script API (step 6) share it.
//
// A label is a chord only when its WHOLE trimmed text parses; anything else
// is a plain label. The grammar is strict so ordinary section words never
// read as chords ("Fade", "Bass", "Coda", "Add", "Dim", "Ebb", "Badd" are
// plain), with one known cost: a bare letter A-G is a chord.
//
// Literal:  root quality? number? modifier* ("/" bass)?   or "N.C."
//   root     [A-G] then "#" or "b" (case-sensitive: "am" is not a chord)
//   quality  m min | maj Maj M | dim ° | aug + | ø | sus2 sus4 sus
//   number   5 (power chord, nothing else) 6 7 9 11 13; "6/9" or "6add9"
//   modifier b5 #5 b9 #9 #11 b13 | sus2 sus4 sus | add9 add11
//   After m or + a maj/Maj/M must lead a 7/9/11/13 (minor-major: "Cm(maj7)",
//   "CmM7"). Parentheses around modifiers are ignored ("C7(b9,#11)").
//   9, 11 and 13 imply the 7th (and 11/13 the 9th; an explicit b9 or #9
//   replaces that implied 9th: "C13b9"). Tension modifiers need a 7th;
//   dim takes only a 7 (dim7); ø is m7b5 (ø7, ø9 ...).
//   "C6/9" is the 6/9 chord: a slash bass must be a note name.
// Numeral: ("b"|"#")? I..VII or i..vii, then "°"/"o"/"ø" (lower case only)
//   or "+" (upper case only), then the literal tail without a quality token
//   (case is the quality: "IVmaj7", "ii7", "V7sus4", "vii°7", "iiø7"),
//   then an optional "/" + NOTE NAME bass ("I/E"). A numeral after the
//   slash is refused: "V/V" reads as a secondary dominant elsewhere, and
//   secondary-dominant semantics are out of scope.
//   Major keys: the major-scale degrees. Minor keys (M18): the NATURAL MINOR
//   degrees (A minor: III = C, VI = F, VII = G; V is the E major chord by
//   case); a "b" on III, VI or VII is the same chord (bIII = III: the
//   major-referenced spelling); any other accidental moves the natural-minor
//   degree a semitone (A minor: bII = Bb, #vi° = F#dim, #vii° = G#dim).
namespace chord {

// A note name: letter 0 C, 1 D, 2 E, 3 F, 4 G, 5 A, 6 B, and accidentals
// (sharps positive, flats negative).
struct SpelledNote {
    int letter = 0;
    int accidental = 0;
    int pitchClass() const;
    QString name() const; // "C", "F#", "Bb"
    bool operator==(const SpelledNote &o) const
    {
        return letter == o.letter && accidental == o.accidental;
    }
    bool operator!=(const SpelledNote &o) const { return !(*this == o); }
};

enum class Third : uint8_t { Major, Minor, Sus2, Sus4, None }; // None: a power chord
enum class Fifth : uint8_t { Perfect, Flat, Sharp };
enum class Seventh : uint8_t { None, Minor, Major, Diminished };
namespace tension {
constexpr uint8_t kFlatNine = 1 << 0;
constexpr uint8_t kNine = 1 << 1;
constexpr uint8_t kSharpNine = 1 << 2;
constexpr uint8_t kEleven = 1 << 3;
constexpr uint8_t kSharpEleven = 1 << 4;
constexpr uint8_t kFlatThirteen = 1 << 5;
constexpr uint8_t kThirteen = 1 << 6;
} // namespace tension

// What a chord is above its root, independent of how it was written:
// "Cm7b5" and "Cø" are one quality, "C7#5" and "C+7" another.
struct Quality {
    Third third = Third::Major;
    Fifth fifth = Fifth::Perfect;
    Seventh seventh = Seventh::None;
    bool sixth = false;
    uint8_t tensions = 0; // tension:: bits
    bool operator==(const Quality &o) const
    {
        return third == o.third && fifth == o.fifth && seventh == o.seventh && sixth == o.sixth &&
               tensions == o.tensions;
    }
    bool operator!=(const Quality &o) const { return !(*this == o); }
};

struct Chord {
    bool noChord = false; // "N.C.": a chord marker with no pitches
    int root = 0;         // pitch class 0 C .. 11 B
    int bass = -1;        // slash bass pitch class, -1 for none
    SpelledNote rootName; // as typed, or (numeral) as the key spells it
    SpelledNote bassName; // valid when bass >= 0
    Quality quality;
    bool numeral = false; // written as a Roman numeral (not part of ==)

    // The same sound: root, bass and quality (spelling and notation aside).
    bool operator==(const Chord &o) const;
    bool operator!=(const Chord &o) const { return !(*this == o); }
    // Semitones above the root in chord-tone order (root, 3rd, 5th, 6th or
    // 7th, 9th, 11th, 13th), compound for the tensions (a 9th is 14).
    std::vector<int> intervals() const;
    // The chord's pitch classes, the slash bass included, ascending.
    // Empty for N.C.
    std::vector<int> pitchClasses() const;
};

// Reads a note name at *pos: an upper-case letter A-G and an optional "#"
// or "b". On success fills out and moves *pos past it; else false and *pos
// is untouched.
bool readNote(QStringView text, qsizetype *pos, SpelledNote *out);

// A literal chord symbol (the whole trimmed text), or nullopt.
std::optional<Chord> parseChord(const QString &text);
// A Roman numeral chord resolved in key, or nullopt.
std::optional<Chord> parseNumeral(const QString &text, const SongKey &key);
// Whether text is a Roman numeral chord (in any key).
bool isNumeral(const QString &text);
// A marker label as a chord (M9, M19): a literal symbol, or a numeral when
// a key is in force. nullopt = a plain label.
std::optional<Chord> parseLabel(const QString &text, const std::optional<SongKey> &key);

// The quality as a symbol suffix: "m7", "maj7", "dim", "m7b5", "7sus4",
// "6/9", "(b5)"; numeral = the Roman numeral form, where case carries the
// third: "7", "°", "ø7", "+7", "(maj7)".
QString qualitySuffix(const Quality &quality, bool numeral = false);
// "Am7", "C/E", "Bb13#11", "N.C.": the canonical symbol, parseChord's
// inverse (the root and bass spelled as the chord holds them).
QString chordName(const Chord &chord);
// M17: the chord's Roman numeral in key: "i", "V7", "bVII", "#vii°",
// "iiø7", "I/E" (a slash bass as the key spells it). Empty for N.C.
// parseNumeral(numeralName(c, key), key) == c for every chord.
QString numeralName(const Chord &chord, const SongKey &key);

// M19 spelling of a pitch class. In a key: the scale's own note for scale
// tones; others as the numeral naming them would (bIII, #IV, bVI, bVII in
// major; bII, #III, #IV, #VI, #VII in minor) unless that needs a double
// accidental or an E#/B#/Cb/Fb the scale itself lacks, in which case flat
// keys spell flats, sharp keys sharps (C major / A minor: as with no key).
// No key: sharps except Bb, Eb and Ab.
SpelledNote spell(int pitchClass, const std::optional<SongKey> &key);
// The chord tones root up (no slash bass), spelled from the root by chord
// degree (the third of A is C#), falling back to spell() past one
// accidental. Empty for N.C.
std::vector<SpelledNote> toneNames(const Chord &chord, const std::optional<SongKey> &key);

// M13 chord detection, parseChord's reverse: the chord a set of MIDI keys
// spells, or nullopt. Distinct pitch classes decide; the lowest key decides
// the bass. Every reading is tried: each pitch class as the root, against
// every quality the parser accepts (so chordName() of the result parses
// back to an equal chord), a missing perfect 5th allowed under a dominant
// or major 7th with a major third or a minor 7th with a minor third ("C7"
// from C E Bb), and a lowest key that is not the root
// becoming a slash bass (an inversion "C/E", or a bass outside the chord
// "C/D" when the rest is a whole chord; a plain triad over such a bass, a
// pedal, "G/C", is cheaper). The cheapest reading wins: triads
// are cheapest, then sixths, sevenths and add9, then sus chords, extended
// and altered chords; a slash bass, a missing 5th and a bass outside the
// chord each add to the cost, the inversion less than any exotic reading
// with the root lowest (E G C is C/E, not Em#5), so with the root lowest
// the simpler reading wins: C E G A is C6, A C E G Am7. Ties go to the root
// nearer the bottom, then the simpler quality. One pitch class, more than 7,
// or two that are not a root and the 5th above it (the power chord "C5")
// read as nothing. Root and bass are spelled as spell() does in key (a
// chord-tone bass from the root: C#/E#, never C#/F). Deterministic.
std::optional<Chord> detectChord(const std::vector<int> &keys, const std::optional<SongKey> &key);

// M11 audition voicing as MIDI keys, ascending: the root in 48-59, the
// other tones stacked upward in close position in chord-tone order (a pitch
// class sounds once: C9sus2's 9th is its sus2), a slash bass one octave
// below the root's octave (36-47). At most maxNotes, clamped to
// 1..kMaxVoicingNotes, the bass counted. Past that, tones go in this order
// (ties: the higher first): a tone doubling the slash bass, the perfect
// 5th, a natural 11th, a natural 9th, the root (under a slash bass only),
// a natural 13th, the altered 9ths/11ths/13ths, the 6th or 7th, an altered
// 5th (and a power chord's 5th), the 3rd or sus tone, the root; the slash
// bass never goes. Empty for N.C.
constexpr int kMaxVoicingNotes = 6;
std::vector<int> voicing(const Chord &chord, int maxNotes = kMaxVoicingNotes);

} // namespace chord
