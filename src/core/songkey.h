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
// No Qt UI dependency: the chord parser, numeral derivation (step 4), the
// key-column guide (step 5) and the script API (step 6) share it.
struct SongKey {
    int sf = 0; // -7..7
    bool minor = false;

    bool operator==(const SongKey &o) const { return sf == o.sf && minor == o.minor; }
    bool operator!=(const SongKey &o) const { return !(*this == o); }

    // The tonic's pitch class, 0 = C .. 11 = B.
    int tonicPc() const;
    // The tonic spelled as the signature spells it: "C", "F#", "Bb", "Cb".
    QString tonicName() const;
    // "A minor", "Bb major", "F# major", "Gb major".
    QString name() const;
    // The chord-symbol short form the strip's key pill shows: the tonic as
    // name() spells it, "m" after a minor one: "C", "F#", "Bb", "Am",
    // "F#m", "Bbm".
    QString shortName() const;
    // The scale's seven pitch classes from the tonic up: major, or natural
    // minor for a minor key.
    std::array<int, 7> scalePitchClasses() const;
    // Whether the signature spells accidentals as flats (sf < 0); C major
    // and A minor (sf 0) count as neither.
    bool usesFlats() const { return sf < 0; }

    // The meta's two payload bytes.
    QByteArray metaPayload() const;
    // Reads a 0x59 payload: exactly two bytes, sf -7..7, mi 0 or 1.
    // Anything else is malformed (nullopt).
    static std::optional<SongKey> fromMetaPayload(const QByteArray &payload);
    // The signatures whose tonic is pc in the mode: one, or two for an
    // enharmonic pair (sharps first, e.g. F# then Gb major).
    static std::vector<SongKey> forTonic(int pc, bool minor);
    // All 15 signatures of a mode, ordered by tonic pitch class (C up), an
    // enharmonic pair sharps first.
    static std::vector<SongKey> all(bool minor);
};
