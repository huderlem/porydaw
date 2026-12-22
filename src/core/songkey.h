#pragma once

#include <QByteArray>
#include <QString>
#include <array>
#include <optional>
#include <vector>

// A song key (docs/markers/PLAN.md M15) as a standard MIDI Key Signature
// meta (0xFF 0x59) states it: `sf` sharps (positive) or flats (negative),
// -7..7, and major or minor. The tonic follows from the two; enharmonic
// signatures (sf -6 Gb major and sf 6 F# major) are distinct keys, both
// valid, and spell differently. 15 major and 15 minor signatures in all.
//
// A key may also carry a mode (KeyMode below): F Lydian is the F major
// signature (sf -1, mi 0) plus Lydian. sf and minor keep their standard
// meaning (the parallel major or natural-minor signature), so other tools
// read F Lydian as F major; the mode rides in a third payload byte that
// only a non-default mode writes. The mode changes the scale, the names
// and equality; chord numerals and spelling stay relative to the major or
// natural-minor scale of the key's quality.
//
// No Qt UI dependency: the chord parser, numeral derivation (step 4), the
// key-column guide (step 5) and the script API (step 6) share it.

// A key's mode. The value is the third byte of the key meta's payload:
// FIXED FOREVER, never renumber or reuse one (saved songs hold them).
// Natural is the quality's own scale (Ionian for major, Aeolian for minor)
// and is never written. Lydian and Mixolydian belong to major keys; Dorian,
// Phrygian and Locrian to minor keys.
enum class KeyMode : int {
    Natural = 0,
    Lydian = 1,
    Mixolydian = 2,
    Dorian = 3,
    Phrygian = 4,
    Locrian = 5,
};

struct SongKey {
    int sf = 0; // -7..7
    bool minor = false;
    KeyMode mode = KeyMode::Natural; // must belong to the quality (modeFits)

    bool operator==(const SongKey &o) const
    {
        return sf == o.sf && minor == o.minor && mode == o.mode;
    }
    bool operator!=(const SongKey &o) const { return !(*this == o); }

    // The tonic's pitch class, 0 = C .. 11 = B.
    int tonicPc() const;
    // The tonic spelled as the signature spells it: "C", "F#", "Bb", "Cb".
    QString tonicName() const;
    // "A minor", "Bb major", "F# major", "Gb major"; with a mode "F Lydian",
    // "D Dorian", "B Locrian".
    QString name() const;
    // The chord-symbol short form the strip's key pill shows: the tonic as
    // name() spells it, "m" after a minor one: "C", "F#", "Bb", "Am",
    // "F#m", "Bbm"; with a mode, a space and its abbreviation: "F Lyd",
    // "G Mix", "Dm Dor", "Em Phr", "Bm Loc".
    QString shortName() const;
    // The scale's seven pitch classes from the tonic up: major, or natural
    // minor for a minor key, or the mode's scale.
    std::array<int, 7> scalePitchClasses() const;
    // Whether the mode belongs to the quality (Natural fits both).
    bool modeFits() const { return modeFits(mode, minor); }
    static bool modeFits(KeyMode mode, bool minor);
    // The modes of a quality, the default (Natural) first: major Ionian,
    // Lydian, Mixolydian; minor Aeolian, Dorian, Phrygian, Locrian.
    static std::vector<KeyMode> modesFor(bool minor);
    // The mode's name in a quality: "Ionian", "Aeolian", "Lydian", ...
    static QString modeName(KeyMode mode, bool minor);
    // Its three-letter abbreviation: "Ion", "Aeo", "Lyd", "Mix", "Dor",
    // "Phr", "Loc".
    static QString modeAbbreviation(KeyMode mode, bool minor);
    // Whether the signature spells accidentals as flats (sf < 0); C major
    // and A minor (sf 0) count as neither.
    bool usesFlats() const { return sf < 0; }

    // The meta's payload: the standard two bytes (sf, mi), plus the mode
    // byte only for a non-default mode.
    QByteArray metaPayload() const;
    // Reads a 0x59 payload: two bytes, sf -7..7, mi 0 or 1, or three with a
    // non-Natural KeyMode byte that fits the quality. Anything else is
    // malformed (nullopt), a third byte of 0 included (each key has one
    // payload).
    static std::optional<SongKey> fromMetaPayload(const QByteArray &payload);
    // The signatures whose tonic is pc in the quality: one, or two for an
    // enharmonic pair (sharps first, e.g. F# then Gb major). Natural mode.
    static std::vector<SongKey> forTonic(int pc, bool minor);
    // All 15 signatures of a quality (Natural mode), ordered by tonic pitch class (C up), an
    // enharmonic pair sharps first.
    static std::vector<SongKey> all(bool minor);
};
