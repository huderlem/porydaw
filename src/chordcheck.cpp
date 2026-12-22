#include <QString>
#include <QStringList>
#include <algorithm>
#include <cstdio>
#include <iterator>
#include <optional>
#include <utility>
#include <vector>

#include "core/chord.h"
#include "core/songkey.h"

// --chordcheck: the chord-symbol core (docs/markers/PLAN.md §3, M9-M11,
// M17-M19), self-contained. Literal symbols: an accept table (symbol →
// root, bass and pitch classes, canonical name), a reject table of section
// words, near-misses and malformed symbols, and parse(chordName(c)) == c.
// Numerals: C major, A minor (the M18 table: III = bIII = C, V = E, bII =
// Bb, #vi° = F#dim, #vii° = G#dim), F major, Bb minor and D major; refused
// without a key, refused with a numeral after the slash. Derivation:
// literal chord → numeral in a table of keys; and in every one of the 30
// keys, for every root and a broad set of qualities, with and without a
// slash bass, parseNumeral(numeralName(c)) == c. Spelling: scale tones as
// the key spells them, out-of-key notes as their numeral would, the
// fallbacks, no key. Tone names. Voicing: ranges, close position, slash
// bass, the 6-note reduction. Detection (M13): a keys → name table
// (inversions as slash chords, C6 vs Am7 by the bass, a missing 5th under
// a 7th, power chords, dyads and clusters as nothing, symmetric sets,
// key-aware spelling), every voiced chord detecting back to its root and
// pitch classes, and every detecting key set naming a chord that parses
// back.

namespace {

int g_failures = 0;

bool check(bool ok, const QString &what)
{
    if (!ok) {
        std::fprintf(stderr, "chordcheck: FAIL: %s\n", qUtf8Printable(what));
        g_failures++;
    }
    return ok;
}

QString pcsText(const std::vector<int> &pcs)
{
    QStringList out;
    for (const int pc : pcs)
        out << QString::number(pc);
    return out.join(QLatin1Char(' '));
}

const SongKey kCMajor{0, false};
const SongKey kAMinor{0, true};
const SongKey kFMajor{-1, false};
const SongKey kBbMinor{-5, true};
const SongKey kDMajor{2, false};

// ------------------------------------------------------------ literals

struct Accept {
    const char *symbol;
    int root;
    int bass;
    std::vector<int> pcs; // with the bass
    const char *name;     // canonical chordName
};

void checkLiteralAccepts()
{
    const QString deg(QChar(0x00B0));
    const QString hd(QChar(0x00F8));
    const std::vector<Accept> table = {
        {"C", 0, -1, {0, 4, 7}, "C"},
        {"A", 9, -1, {1, 4, 9}, "A"},
        {"G", 7, -1, {2, 7, 11}, "G"},
        {"Am", 9, -1, {0, 4, 9}, "Am"},
        {"Amin", 9, -1, {0, 4, 9}, "Am"},
        {"Em", 4, -1, {4, 7, 11}, "Em"},
        {"Bb", 10, -1, {2, 5, 10}, "Bb"},
        {"F#m7", 6, -1, {1, 4, 6, 9}, "F#m7"},
        {"Cmaj", 0, -1, {0, 4, 7}, "C"},
        {"CMaj", 0, -1, {0, 4, 7}, "C"},
        {"CM9", 0, -1, {0, 2, 4, 7, 11}, "Cmaj9"},
        {"CM13", 0, -1, {0, 2, 4, 7, 9, 11}, "Cmaj13"},
        // "mi" and "-" for minor.
        {"Cmi", 0, -1, {0, 3, 7}, "Cm"},
        {"Cmi7", 0, -1, {0, 3, 7, 10}, "Cm7"},
        {"C-", 0, -1, {0, 3, 7}, "Cm"},
        {"C-7", 0, -1, {0, 3, 7, 10}, "Cm7"},
        {"A-", 9, -1, {0, 4, 9}, "Am"},
        {"B-", 11, -1, {2, 6, 11}, "Bm"},
        {"C-7b5", 0, -1, {0, 3, 6, 10}, "Cm7b5"},
        {"Cmi(maj7)", 0, -1, {0, 3, 7, 11}, "Cm(maj7)"},
        {"F#-9", 6, -1, {1, 4, 6, 8, 9}, "F#m9"},
        {"C9sus2", 0, -1, {0, 2, 7, 10}, "C9sus2"},
        {"Cmaj7", 0, -1, {0, 4, 7, 11}, "Cmaj7"},
        {"CMaj7", 0, -1, {0, 4, 7, 11}, "Cmaj7"},
        {"CM7", 0, -1, {0, 4, 7, 11}, "Cmaj7"},
        {"Cmaj9", 0, -1, {0, 2, 4, 7, 11}, "Cmaj9"},
        {"C7", 0, -1, {0, 4, 7, 10}, "C7"},
        {"A7", 9, -1, {1, 4, 7, 9}, "A7"},
        {"C9", 0, -1, {0, 2, 4, 7, 10}, "C9"},
        {"C11", 0, -1, {0, 2, 4, 5, 7, 10}, "C11"},
        {"C13", 0, -1, {0, 2, 4, 7, 9, 10}, "C13"},
        {"Cm6", 0, -1, {0, 3, 7, 9}, "Cm6"},
        {"C6", 0, -1, {0, 4, 7, 9}, "C6"},
        {"C6/9", 0, -1, {0, 2, 4, 7, 9}, "C6/9"},
        {"C6add9", 0, -1, {0, 2, 4, 7, 9}, "C6/9"},
        {"Cm9", 0, -1, {0, 2, 3, 7, 10}, "Cm9"},
        {"Cm11", 0, -1, {0, 2, 3, 5, 7, 10}, "Cm11"},
        {"Cdim", 0, -1, {0, 3, 6}, "Cdim"},
        {"Edim", 4, -1, {4, 7, 10}, "Edim"},
        {"Cm(b5)", 0, -1, {0, 3, 6}, "Cdim"},
        {"Cdim7", 0, -1, {0, 3, 6, 9}, "Cdim7"},
        {"Caug", 0, -1, {0, 4, 8}, "C+"},
        {"C+", 0, -1, {0, 4, 8}, "C+"},
        {"C(#5)", 0, -1, {0, 4, 8}, "C+"},
        {"C7#5", 0, -1, {0, 4, 8, 10}, "C+7"},
        {"Caug7", 0, -1, {0, 4, 8, 10}, "C+7"},
        {"C+maj7", 0, -1, {0, 4, 8, 11}, "C+maj7"},
        {"Bm7b5", 11, -1, {2, 5, 9, 11}, "Bm7b5"},
        {"Csus2", 0, -1, {0, 2, 7}, "Csus2"},
        {"Csus4", 0, -1, {0, 5, 7}, "Csus4"},
        {"Csus", 0, -1, {0, 5, 7}, "Csus4"},
        {"Gsus", 7, -1, {0, 2, 7}, "Gsus4"},
        {"C7sus4", 0, -1, {0, 5, 7, 10}, "C7sus4"},
        {"C7sus", 0, -1, {0, 5, 7, 10}, "C7sus4"},
        {"C9sus4", 0, -1, {0, 2, 5, 7, 10}, "C9sus4"},
        {"C5", 0, -1, {0, 7}, "C5"},
        {"E5", 4, -1, {4, 11}, "E5"},
        {"Cb5", 11, -1, {6, 11}, "Cb5"},
        {"Cadd9", 0, -1, {0, 2, 4, 7}, "Cadd9"},
        {"Dadd9", 2, -1, {2, 4, 6, 9}, "Dadd9"},
        {"Cadd11", 0, -1, {0, 4, 5, 7}, "Cadd11"},
        {"Cmadd9", 0, -1, {0, 2, 3, 7}, "Cmadd9"},
        {"C(add9)", 0, -1, {0, 2, 4, 7}, "Cadd9"},
        {"C7b9", 0, -1, {0, 1, 4, 7, 10}, "C7b9"},
        {"C7(b9)", 0, -1, {0, 1, 4, 7, 10}, "C7b9"},
        {"C7#9", 0, -1, {0, 3, 4, 7, 10}, "C7#9"},
        {"E7#9", 4, -1, {2, 4, 7, 8, 11}, "E7#9"},
        {"C7(#9,b13)", 0, -1, {0, 3, 4, 7, 8, 10}, "C7#9b13"},
        {"C7b9#9", 0, -1, {0, 1, 3, 4, 7, 10}, "C7b9#9"},
        {"Cmaj7#11", 0, -1, {0, 4, 6, 7, 11}, "Cmaj7#11"},
        {"C9#11", 0, -1, {0, 2, 4, 6, 7, 10}, "C9#11"},
        {"C13#11", 0, -1, {0, 2, 4, 6, 7, 9, 10}, "C13#11"},
        {"C13b9", 0, -1, {0, 1, 4, 7, 9, 10}, "C13b9"},
        {"C7b5", 0, -1, {0, 4, 6, 10}, "C7b5"},
        {"C(b5)", 0, -1, {0, 4, 6}, "C(b5)"},
        {"Cm(maj7)", 0, -1, {0, 3, 7, 11}, "Cm(maj7)"},
        {"CmM7", 0, -1, {0, 3, 7, 11}, "Cm(maj7)"},
        {"Cmmaj7", 0, -1, {0, 3, 7, 11}, "Cm(maj7)"},
        {"Cm(maj9)", 0, -1, {0, 2, 3, 7, 11}, "Cm(maj9)"},
        {"Cm#5", 0, -1, {0, 3, 8}, "Cm#5"},
        {"C/E", 0, 4, {0, 4, 7}, "C/E"},
        {"Am/G", 9, 7, {0, 4, 7, 9}, "Am/G"},
        {"C6/9/E", 0, 4, {0, 2, 4, 7, 9}, "C6/9/E"},
        {"D/F#", 2, 6, {2, 6, 9}, "D/F#"},
        {"C/Bb", 0, 10, {0, 4, 7, 10}, "C/Bb"},
        {"E#", 5, -1, {0, 5, 9}, "E#"},
        {"Fb", 4, -1, {4, 8, 11}, "Fb"},
        {"  Am7  ", 9, -1, {0, 4, 7, 9}, "Am7"},
    };
    for (const Accept &a : table) {
        const std::optional<chord::Chord> c = chord::parseChord(QString::fromLatin1(a.symbol));
        if (!check(c.has_value(), QStringLiteral("\"%1\" did not parse").arg(a.symbol)))
            continue;
        check(!c->noChord && c->root == a.root && c->bass == a.bass && c->pitchClasses() == a.pcs,
              QStringLiteral("\"%1\": root %2 bass %3 pcs [%4]")
                  .arg(a.symbol)
                  .arg(c->root)
                  .arg(c->bass)
                  .arg(pcsText(c->pitchClasses())));
        const QString name = chord::chordName(*c);
        check(name == QLatin1String(a.name),
              QStringLiteral("\"%1\" is named \"%2\", not \"%3\"").arg(a.symbol, name, a.name));
        const std::optional<chord::Chord> back = chord::parseChord(name);
        check(back && *back == *c && chord::chordName(*back) == name,
              QStringLiteral("\"%1\"'s name \"%2\" does not parse back").arg(a.symbol, name));
    }
    // The Latin-1 signs.
    const std::vector<std::pair<QString, QString>> signs = {
        {QStringLiteral("B") + deg, QStringLiteral("Bdim")},
        {QStringLiteral("B") + deg + QLatin1Char('7'), QStringLiteral("Bdim7")},
        {QStringLiteral("B") + hd, QStringLiteral("Bm7b5")},
        {QStringLiteral("B") + hd + QLatin1Char('7'), QStringLiteral("Bm7b5")},
        {QStringLiteral("B") + hd + QLatin1Char('9'), QStringLiteral("Bm9b5")},
    };
    for (const auto &[symbol, name] : signs) {
        const std::optional<chord::Chord> c = chord::parseChord(symbol);
        check(c && chord::chordName(*c) == name,
              QStringLiteral("\"%1\" is not %2").arg(symbol, name));
    }
    // N.C.: a chord marker with no pitches, no voicing.
    const std::optional<chord::Chord> nc = chord::parseChord(QStringLiteral("N.C."));
    check(nc && nc->noChord && nc->pitchClasses().empty() && chord::voicing(*nc).empty() &&
              chord::chordName(*nc) == QLatin1String("N.C.") &&
              chord::numeralName(*nc, kCMajor).isEmpty(),
          QStringLiteral("N.C. is not a pitchless chord"));
    // The same chord however written; spelling is not part of identity.
    check(*chord::parseChord(QStringLiteral("Cm7b5")) ==
                  *chord::parseChord(QStringLiteral("C") + hd) &&
              *chord::parseChord(QStringLiteral("A#m")) ==
                  *chord::parseChord(QStringLiteral("Bbm")) &&
              *chord::parseChord(QStringLiteral("C/E")) !=
                  *chord::parseChord(QStringLiteral("C")) &&
              *chord::parseChord(QStringLiteral("Am7")) != *chord::parseChord(QStringLiteral("C6")),
          QStringLiteral("chord identity"));
}

void checkLiteralRejects()
{
    const char *const rejects[] = {
        // Section words and near-misses (M9).
        "Bridge",
        "Chorus",
        "Ab section",
        "Am7 (x2)",
        "Coda",
        "Break",
        "Drop",
        "End",
        "Fill",
        "Build",
        "Fade",
        "Bass",
        "Dm-ish",
        "Gmaj-ish",
        "A part",
        "",
        " ",
        "Add",
        "Dim",
        "Aug",
        "Ebb",
        "Badd",
        "Cadd",
        "B2",
        "C4",
        "C1",
        "Fine",
        "Intro",
        "Verse",
        "Outro",
        "Bbb",
        "F##",
        "Cmid",
        "Cma",
        "Csu",
        "Cmaj6",
        "Cmaj#11",
        "CmM",
        "Cm5",
        "C+5",
        "C+6",
        "Cdim9",
        "Cdimadd9",
        "Csus7",
        "Csus9",
        "Cmsus4",
        "C7sus2sus4",
        "C11sus4",
        "C69",
        "C/9",
        "C/H",
        "C/",
        "/C",
        "C9b9",
        "C11#11",
        "C13b13",
        "C(b9)",
        "C(#11)",
        "Cb9x",
        "C7b5#5",
        "C#5#5",
        "Csus4b5",
        "C()",
        "C(",
        "C)",
        "C(b9",
        "C7((b9))",
        "C7(,b9)",
        "C7(b9,)",
        "C7,b9",
        "C7 b9",
        "am",
        "c",
        "H",
        "N.C",
        "NC",
        "n.c.",
        "C7add9",
        "C7add13",
        "Cadd9add11",
        "Csus2add9",
        "C6sus4",
        "Cadd2",
        "Cm7b5b5",
        "C5/",
        "C5add9",
        "C5m",
        "CmM6",
        "Cmaj7maj7",
        "C7-9",
        "C--",
        "Cm-7",
        "C#m7 riff",
        "D7 x2",
        // A bare "M" is no major triad: these are words.
        "AM",
        "BM",
        "CM",
        "DM",
        "EM",
        "FM",
        "GM",
        "CM6",
        "CM/E",
        "CM5",
        "CMadd9",
        "CmiM",
        // "-" for minor, but never a hyphenated word.
        "A-B",
        "C-section",
        "E-Piano",
        "D-Day",
        "A-1",
        "C-m",
        "C-dim",
        "C-+",
        "C-/",
        // "o" is a numeral's diminished mark only.
        "Co",
        "Co7",
        "Cmio",
        "Bm7b5 ", // (trailing space trims: accepted below)
    };
    for (const char *r : rejects) {
        const QString text = QString::fromLatin1(r);
        if (text == QLatin1String("Bm7b5 "))
            continue;
        const std::optional<chord::Chord> c = chord::parseChord(text);
        check(!c, QStringLiteral("\"%1\" parsed as a chord (%2)")
                      .arg(text, c ? chord::chordName(*c) : QString()));
        // Not a numeral either, in any key.
        check(!chord::parseLabel(text, kCMajor),
              QStringLiteral("\"%1\" is a chord label in C major").arg(text));
    }
    check(chord::parseChord(QStringLiteral("Bm7b5 ")).has_value(),
          QStringLiteral("a trailing space is not trimmed"));
    // Numerals are not literal chords.
    for (const char *n : {"I", "IV", "V7", "bVII", "vi", "ii7"})
        check(!chord::parseChord(QString::fromLatin1(n)),
              QStringLiteral("\"%1\" parsed as a literal chord").arg(n));
}

// ------------------------------------------------------------ numerals

struct NumeralCase {
    SongKey key;
    const char *numeral;
    const char *name; // the resolved chord's name, the key's spelling
};

void checkNumerals()
{
    const QString deg(QChar(0x00B0));
    const QString hd(QChar(0x00F8));
    const auto n = [&](const char *ascii) {
        QString s = QString::fromLatin1(ascii);
        s.replace(QLatin1Char('@'), deg);
        s.replace(QLatin1Char('%'), hd);
        return s;
    };
    const std::vector<NumeralCase> table = {
        // C major.
        {kCMajor, "I", "C"},
        {kCMajor, "ii", "Dm"},
        {kCMajor, "iii", "Em"},
        {kCMajor, "IV", "F"},
        {kCMajor, "V", "G"},
        {kCMajor, "V7", "G7"},
        {kCMajor, "vi", "Am"},
        {kCMajor, "vii@", "Bdim"},
        {kCMajor, "viio", "Bdim"},
        {kCMajor, "vii%7", "Bm7b5"},
        {kCMajor, "vii%", "Bm7b5"},
        {kCMajor, "vii7b5", "Bm7b5"},
        {kCMajor, "vii@7", "Bdim7"},
        {kCMajor, "IVmaj7", "Fmaj7"},
        {kCMajor, "ii7", "Dm7"},
        {kCMajor, "Vsus4", "Gsus4"},
        {kCMajor, "V7sus4", "G7sus4"},
        {kCMajor, "bVII", "Bb"},
        {kCMajor, "bIII", "Eb"},
        {kCMajor, "bVI", "Ab"},
        {kCMajor, "bII", "Db"},
        {kCMajor, "#iv@", "F#dim"},
        {kCMajor, "III+", "E+"},
        {kCMajor, "V5", "G5"},
        {kCMajor, "I6/9", "C6/9"},
        {kCMajor, "i(maj7)", "Cm(maj7)"},
        {kCMajor, "I/E", "C/E"},
        {kCMajor, "V7/B", "G7/B"},
        {kCMajor, "IV/A", "F/A"},
        // A redundant minor mark after a lowercase numeral is ignored.
        {kCMajor, "iim7", "Dm7"},
        {kCMajor, "iim7b5", "Dm7b5"},
        {kCMajor, "vim7", "Am7"},
        {kCMajor, "iimi7", "Dm7"},
        {kCMajor, "iimin7", "Dm7"},
        {kCMajor, "ii-7", "Dm7"},
        {kCMajor, "iim9", "Dm9"},
        {kCMajor, "im6", "Cm6"},
        {kCMajor, "iiim7/B", "Em7/B"},
        {kCMajor, "IM7", "Cmaj7"},
        // A minor (M18): natural-minor degrees; b on III/VI/VII is the same.
        {kAMinor, "i", "Am"},
        {kAMinor, "ii@", "Bdim"},
        {kAMinor, "III", "C"},
        {kAMinor, "bIII", "C"},
        {kAMinor, "iv", "Dm"},
        {kAMinor, "v", "Em"},
        {kAMinor, "V", "E"},
        {kAMinor, "V7", "E7"},
        {kAMinor, "VI", "F"},
        {kAMinor, "bVI", "F"},
        {kAMinor, "VII", "G"},
        {kAMinor, "bVII", "G"},
        {kAMinor, "bII", "Bb"},
        {kAMinor, "#vi@", "F#dim"},
        {kAMinor, "vii@", "Gdim"},
        {kAMinor, "#vii@", "G#dim"},
        {kAMinor, "#vii@7", "G#dim7"},
        {kAMinor, "V/G#", "E/G#"},
        {kAMinor, "ivm7", "Dm7"},
        // F major (a flat key).
        {kFMajor, "I", "F"},
        {kFMajor, "IV", "Bb"},
        {kFMajor, "V7", "C7"},
        {kFMajor, "vi", "Dm"},
        {kFMajor, "bVII", "Eb"},
        {kFMajor, "vii@", "Edim"},
        {kFMajor, "#IV", "B"},
        // Bb minor (flat minor): Bb C Db Eb F Gb Ab.
        {kBbMinor, "i", "Bbm"},
        {kBbMinor, "III", "Db"},
        {kBbMinor, "bIII", "Db"},
        {kBbMinor, "V", "F"},
        {kBbMinor, "VI", "Gb"},
        {kBbMinor, "VII", "Ab"},
        {kBbMinor, "#vii@", "Adim"},
        {kBbMinor, "bII", "B"},
        // D major (a sharp key): borrowed flats spell as their numerals.
        {kDMajor, "I", "D"},
        {kDMajor, "iii", "F#m"},
        {kDMajor, "vii@", "C#dim"},
        {kDMajor, "bVII", "C"},
        {kDMajor, "bVI", "Bb"},
        {kDMajor, "#IV", "G#"},
    };
    for (const NumeralCase &t : table) {
        const QString text = n(t.numeral);
        const std::optional<chord::Chord> c = chord::parseNumeral(text, t.key);
        if (!check(c.has_value(), QStringLiteral("%1 in %2 did not parse").arg(text, t.key.name())))
            continue;
        const QString name = chord::chordName(*c);
        check(c->numeral && name == QLatin1String(t.name),
              QStringLiteral("%1 in %2 is %3, not %4").arg(text, t.key.name(), name, t.name));
        check(chord::parseLabel(text, t.key) == c && !chord::parseLabel(text, std::nullopt) &&
                  chord::isNumeral(text),
              QStringLiteral("%1 as a label").arg(text));
    }
    const char *const rejects[] = {
        "V/V",
        "V7/vii",
        "ii/IV",
        "Iv",
        "vI",
        "IIII",
        "IIV",
        "VIII",
        "Im",
        "ivm",
        "VIIo",
        "Vo",
        "vi+",
        "I@",
        "bbVII",
        "#",
        "b",
        "x",
        "IX",
        "v i",
        "Isus",
        "iisus4",
        "Vdim",
        "Vaug",
        "IV/",
        "I/H",
        "Ivy",
        "Vamp",
        "I5m",
        "ii6/9/x",
        // A minor mark only after a lowercase numeral, and only before a
        // number.
        "Im7",
        "IVm7",
        "Vmi7",
        "V-7",
        "IM",
        "IM6",
        "vim",
        "iim",
        "ii-",
        "iimi",
        "iim(maj7)",
        "iimm7",
        "ii@m7",
        "iim@7",
    };
    for (const char *r : rejects) {
        const QString text = n(r);
        // "Isus" is fine (I sus4); keep the table honest.
        if (text == QLatin1String("Isus"))
            continue;
        check(!chord::parseNumeral(text, kCMajor),
              QStringLiteral("\"%1\" parsed as a numeral").arg(text));
    }
    check(chord::parseNumeral(QStringLiteral("Isus"), kCMajor).has_value(),
          QStringLiteral("Isus is not I sus4"));
}

// ------------------------------------------------------------ derivation

struct DeriveCase {
    SongKey key;
    const char *symbol;
    const char *numeral;
};

void checkDerivation()
{
    const QString deg(QChar(0x00B0));
    const QString hd(QChar(0x00F8));
    const std::vector<DeriveCase> table = {
        {kCMajor, "C", "I"},           {kCMajor, "Dm7", "ii7"},
        {kCMajor, "G7", "V7"},         {kCMajor, "Fmaj7", "IVmaj7"},
        {kCMajor, "Bdim", "vii@"},     {kCMajor, "Bm7b5", "vii%7"},
        {kCMajor, "Bdim7", "vii@7"},   {kCMajor, "Bb", "bVII"},
        {kCMajor, "Eb", "bIII"},       {kCMajor, "Ab", "bVI"},
        {kCMajor, "Db", "bII"},        {kCMajor, "C#", "bII"},
        {kCMajor, "F#dim", "#iv@"},    {kCMajor, "Gsus4", "Vsus4"},
        {kCMajor, "G7sus4", "V7sus4"}, {kCMajor, "E+", "III+"},
        {kCMajor, "C/E", "I/E"},       {kCMajor, "G5", "V5"},
        {kCMajor, "C6/9", "I6/9"},     {kCMajor, "Cm(maj7)", "i(maj7)"},
        {kCMajor, "G(b5)", "V(b5)"},   {kCMajor, "G13b9", "V13b9"},
        {kCMajor, "Fadd9", "IVadd9"},  {kAMinor, "Am", "i"},
        {kAMinor, "C", "III"},         {kAMinor, "G", "VII"},
        {kAMinor, "E", "V"},           {kAMinor, "Em", "v"},
        {kAMinor, "F", "VI"},          {kAMinor, "Bb", "bII"},
        {kAMinor, "F#dim", "#vi@"},    {kAMinor, "G#dim", "#vii@"},
        {kAMinor, "E7/G#", "V7/G#"},   {kAMinor, "C#", "#III"},
        {kFMajor, "Bb", "IV"},         {kFMajor, "A#", "IV"},
        {kFMajor, "C7", "V7"},         {kFMajor, "Eb", "bVII"},
        {kBbMinor, "Db", "III"},       {kBbMinor, "C#", "III"},
        {kBbMinor, "F7", "V7"},        {kBbMinor, "Adim", "#vii@"},
        {kDMajor, "C", "bVII"},        {kDMajor, "F#m", "iii"},
        {kDMajor, "A/C#", "V/C#"},     {kDMajor, "D/Db", "I/C#"},
    };
    for (const DeriveCase &t : table) {
        QString want = QString::fromLatin1(t.numeral);
        want.replace(QLatin1Char('@'), deg);
        want.replace(QLatin1Char('%'), hd);
        const std::optional<chord::Chord> c = chord::parseChord(QString::fromLatin1(t.symbol));
        if (!check(c.has_value(), QStringLiteral("\"%1\" did not parse").arg(t.symbol)))
            continue;
        const QString got = chord::numeralName(*c, t.key);
        check(got == want,
              QStringLiteral("%1 in %2 derives %3, not %4").arg(t.symbol, t.key.name(), got, want));
    }

    // The round trip, every key: parse(derive(c, key), key) == c.
    const QStringList suffixes = {
        "",      "m",     "7",     "maj7",  "m7",     "dim",   "dim7",     "m7b5",    "+",
        "+7",    "+maj7", "sus2",  "sus4",  "7sus4",  "9sus4", "5",        "6",       "m6",
        "6/9",   "m6/9",  "9",     "m9",    "maj9",   "11",    "m11",      "13",      "m13",
        "maj13", "add9",  "madd9", "add11", "7b9",    "7#9",   "7b9#9",    "9#11",    "13#11",
        "13b9",  "11b9",  "7b13",  "7#5",   "7b5",    "(b5)",  "maj7#11",  "m(maj7)", "m(maj9)",
        "m#5",   "m7#5",  "m9b5",  "m11b5", "7#9b13", "+9",    "sus4add9", "+add9",
    };
    const QStringList roots = {"C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
    int pairs = 0;
    for (const bool minor : {false, true}) {
        for (const SongKey &key : SongKey::all(minor)) {
            for (const QString &root : roots) {
                for (const QString &suffix : suffixes) {
                    for (const QString &bass : {QString(), QStringLiteral("/E"),
                                                QStringLiteral("/Bb"), QStringLiteral("/G#")}) {
                        const QString symbol = root + suffix + bass;
                        const std::optional<chord::Chord> c = chord::parseChord(symbol);
                        if (!check(c.has_value(),
                                   QStringLiteral("\"%1\" did not parse").arg(symbol)))
                            continue;
                        const QString numeral = chord::numeralName(*c, key);
                        const std::optional<chord::Chord> back = chord::parseNumeral(numeral, key);
                        pairs++;
                        if (!check(back && *back == *c,
                                   QStringLiteral("%1 in %2 → %3 → %4")
                                       .arg(symbol, key.name(), numeral,
                                            back ? chord::chordName(*back) : QStringLiteral("-"))))
                            return; // one is enough to see it
                        // Round trip through the canonical literal name too.
                        const std::optional<chord::Chord> named =
                            chord::parseChord(chord::chordName(*back));
                        if (!check(named && *named == *c,
                                   QStringLiteral("%1 in %2: name %3 does not parse back")
                                       .arg(symbol, key.name(), chord::chordName(*back))))
                            return;
                    }
                }
            }
        }
    }
    check(pairs == 30 * 12 * int(suffixes.size()) * 4,
          QStringLiteral("the round trip ran %1 pairs").arg(pairs));
}

// ------------------------------------------------------------ spelling

void checkSpelling()
{
    struct Case {
        std::optional<SongKey> key;
        int pc;
        const char *name;
    };
    const SongKey fSharpMajor{6, false};
    const SongKey gFlatMajor{-6, false};
    const SongKey cSharpMajor{7, false};
    const SongKey cFlatMajor{-7, false};
    const SongKey gMajor{1, false};
    const SongKey eMajor{4, false};
    const SongKey dMinor{-1, true};
    const std::vector<Case> table = {
        // No key: sharps except Bb, Eb, Ab.
        {std::nullopt, 1, "C#"},
        {std::nullopt, 3, "Eb"},
        {std::nullopt, 6, "F#"},
        {std::nullopt, 8, "Ab"},
        {std::nullopt, 10, "Bb"},
        // C major: out-of-key notes as their numerals (bII bIII #IV bVI bVII).
        {kCMajor, 1, "Db"},
        {kCMajor, 3, "Eb"},
        {kCMajor, 6, "F#"},
        {kCMajor, 8, "Ab"},
        {kCMajor, 10, "Bb"},
        // A minor: bII #III #IV #VI #VII.
        {kAMinor, 10, "Bb"},
        {kAMinor, 1, "C#"},
        {kAMinor, 3, "D#"},
        {kAMinor, 6, "F#"},
        {kAMinor, 8, "G#"},
        {kAMinor, 0, "C"},
        // Flat and sharp keys.
        {kFMajor, 10, "Bb"},
        {kFMajor, 11, "B"},
        {kFMajor, 3, "Eb"},
        {gMajor, 6, "F#"},
        {gMajor, 10, "Bb"},
        {gMajor, 3, "Eb"},
        {gMajor, 1, "C#"},
        {eMajor, 10, "A#"},
        {eMajor, 8, "G#"},
        {kDMajor, 10, "Bb"},
        {kDMajor, 0, "C"},
        {dMinor, 1, "C#"},
        {dMinor, 11, "B"},
        {dMinor, 10, "Bb"},
        // The scale's own E#, B#, Cb, Fb; never one the scale lacks.
        {fSharpMajor, 5, "E#"},
        {fSharpMajor, 0, "C"},
        {cSharpMajor, 0, "B#"},
        {cSharpMajor, 5, "E#"},
        {gFlatMajor, 11, "Cb"},
        {gFlatMajor, 7, "G"},
        {gFlatMajor, 9, "A"},
        {cFlatMajor, 4, "Fb"},
        {cFlatMajor, 11, "Cb"},
        // Bb minor's scale has no Cb: its bII spells as a flat key's B.
        {kBbMinor, 11, "B"},
    };
    for (const Case &t : table) {
        const QString got = chord::spell(t.pc, t.key).name();
        check(got == QLatin1String(t.name),
              QStringLiteral("pc %1 in %2 spells %3, not %4")
                  .arg(t.pc)
                  .arg(t.key ? t.key->name() : QStringLiteral("no key"), got, t.name));
    }
    // Every spelling names its pitch class with at most one accidental.
    for (const bool minor : {false, true}) {
        for (const SongKey &key : SongKey::all(minor)) {
            for (int pc = 0; pc < 12; pc++) {
                const chord::SpelledNote s = chord::spell(pc, key);
                check(s.pitchClass() == pc && std::abs(s.accidental) <= 1,
                      QStringLiteral("pc %1 in %2 spells %3").arg(pc).arg(key.name(), s.name()));
            }
        }
    }
    // Tone names: from the root by chord degree.
    struct Tones {
        std::optional<SongKey> key;
        const char *symbol;
        const char *tones;
    };
    const std::vector<Tones> tones = {
        {std::nullopt, "A7", "A C# E G"},
        {std::nullopt, "Am7", "A C E G"},
        {kCMajor, "Ab", "Ab C Eb"},
        {std::nullopt, "Bdim", "B D F"},
        {std::nullopt, "Cdim7", "C Eb Gb A"},
        {std::nullopt, "C13#11", "C E G Bb D F# A"},
        {std::nullopt, "Gsus4", "G C D"},
        {std::nullopt, "F#m7b5", "F# A C E"},
        {std::nullopt, "C6/9", "C E G A D"},
        {std::nullopt, "Bb7b9", "Bb D F Ab Cb"},
        {std::nullopt, "E7#9", "E G# B D F##"}, // past one accidental: falls back
    };
    for (const Tones &t : tones) {
        const std::optional<chord::Chord> c = chord::parseChord(QString::fromLatin1(t.symbol));
        if (!check(c.has_value(), QStringLiteral("\"%1\" did not parse").arg(t.symbol)))
            continue;
        QStringList names;
        for (const chord::SpelledNote &s : chord::toneNames(*c, t.key))
            names << s.name();
        QString want = QString::fromLatin1(t.tones);
        if (want.endsWith(QLatin1String("F##")))
            want = QStringLiteral("E G# B D G");
        check(names.join(QLatin1Char(' ')) == want,
              QStringLiteral("%1 tones %2, not %3")
                  .arg(t.symbol, names.join(QLatin1Char(' ')), want));
    }
    // A numeral's root as the key spells it.
    const std::optional<chord::Chord> iv = chord::parseNumeral(QStringLiteral("IV"), gFlatMajor);
    check(iv && chord::chordName(*iv) == QLatin1String("Cb"),
          QStringLiteral("IV in Gb major is not Cb"));
    const std::optional<chord::Chord> ivSharp =
        chord::parseNumeral(QStringLiteral("IV"), fSharpMajor);
    check(ivSharp && chord::chordName(*ivSharp) == QLatin1String("B"),
          QStringLiteral("IV in F# major is not B"));
}

// ------------------------------------------------------------ voicing

void checkVoicing()
{
    struct Case {
        const char *symbol;
        std::vector<int> keys;
    };
    const std::vector<Case> table = {
        {"C", {48, 52, 55}},
        {"B", {59, 63, 66}},
        {"Am", {57, 60, 64}},
        {"B7", {59, 63, 66, 69}},
        {"Cmaj7", {48, 52, 55, 59}},
        {"G9", {55, 59, 62, 65, 69}},
        {"C5", {48, 55}},
        {"Csus4", {48, 53, 55}},
        {"Csus2", {48, 50, 55}},
        {"C6/9", {48, 52, 55, 57, 62}},
        {"Cadd9", {48, 52, 55, 62}},
        {"Cdim7", {48, 51, 54, 57}},
        {"C/E", {40, 48, 52, 55}},
        {"Am/G", {43, 57, 60, 64}},
        {"C11", {48, 52, 55, 58, 62, 65}},
        {"C13", {48, 52, 55, 58, 62, 69}},
        // 7 tones: the perfect 5th goes.
        {"C13#11", {48, 52, 58, 62, 66, 69}},
        // A pitch class sounds once: C9sus2's 9th is its sus2.
        {"C9sus2", {48, 50, 55, 58}},
        // 6 tones + a bass: the 3rd the bass doubles goes first ...
        {"C13/E", {40, 48, 55, 58, 62, 69}},
        {"C9#11/E", {40, 48, 55, 58, 62, 66}},
        // ... then the perfect 5th ...
        {"C11b13/E", {40, 48, 58, 62, 65, 68}},
        {"C13#11/E", {40, 48, 58, 62, 66, 69}},
        {"C13#11/D", {38, 48, 52, 58, 66, 69}},
        // ... then the root under a slash bass.
        {"C13b9#11/D", {38, 52, 58, 61, 66, 69}},
        // 8 tones, the 5th gone: the highest tone goes next.
        {"C7b9#9#11b13", {48, 52, 58, 61, 63, 66}},
        // An altered 5th stays.
        {"C7#9b13", {48, 52, 55, 58, 63, 68}},
    };
    for (const Case &t : table) {
        const std::optional<chord::Chord> c = chord::parseChord(QString::fromLatin1(t.symbol));
        if (!check(c.has_value(), QStringLiteral("\"%1\" did not parse").arg(t.symbol)))
            continue;
        const std::vector<int> got = chord::voicing(*c);
        check(got == t.keys, QStringLiteral("%1 voices [%2], not [%3]")
                                 .arg(t.symbol, pcsText(got), pcsText(t.keys)));
    }
    // Fewer notes (the engine's PCM channels, M11).
    struct Budget {
        const char *symbol;
        int maxNotes;
        std::vector<int> keys;
    };
    const std::vector<Budget> budgets = {
        {"C13", 9, {48, 52, 55, 58, 62, 69}},
        {"C13", 6, {48, 52, 55, 58, 62, 69}},
        {"C13", 5, {48, 52, 58, 62, 69}},
        {"C13", 4, {48, 52, 58, 69}},
        {"C13", 3, {48, 52, 58}},
        {"C13", 2, {48, 52}},
        {"C13", 1, {48}},
        {"C13", 0, {48}},
        {"C11", 4, {48, 52, 58, 62}},
        {"G7", 3, {55, 59, 65}},
        {"Cm7b5", 3, {48, 51, 54}},
        {"Cdim7", 3, {48, 51, 54}},
        {"C+7", 3, {48, 52, 56}},
        {"C7#9b13", 4, {48, 52, 58, 63}},
        {"C5", 1, {48}},
        {"Csus4", 2, {48, 53}},
        // A slash bass stays to the last; the tone it doubles goes first,
        // the root under it before the 3rd and 7th.
        {"Am9/G", 6, {43, 57, 60, 64, 67, 71}},
        {"Am9/G", 5, {43, 57, 60, 64, 71}},
        {"Am9/G", 4, {43, 57, 60, 71}},
        {"Am9/G", 3, {43, 57, 60}},
        {"Am9/G", 2, {43, 60}},
        {"Am9/G", 1, {43}},
        {"C7/G", 3, {43, 52, 58}},
        {"C7/G", 2, {43, 52}},
        {"C/E", 2, {40, 48}},
    };
    for (const Budget &t : budgets) {
        const std::optional<chord::Chord> c = chord::parseChord(QString::fromLatin1(t.symbol));
        if (!check(c.has_value(), QStringLiteral("\"%1\" did not parse").arg(t.symbol)))
            continue;
        const std::vector<int> got = chord::voicing(*c, t.maxNotes);
        check(got == t.keys, QStringLiteral("%1 in %2 notes voices [%3], not [%4]")
                                 .arg(t.symbol)
                                 .arg(t.maxNotes)
                                 .arg(pcsText(got), pcsText(t.keys)));
    }
    // Every root, every quality: root in 48-59, ascending, at most 6 notes,
    // a bass in 36-47, every voiced key one of the chord's pitch classes.
    const QStringList roots = {"C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
    const QStringList suffixes = {"", "m7", "13#11", "7b9#9#11b13", "dim7", "m6/9", "5", "sus2"};
    for (const QString &root : roots) {
        for (const QString &suffix : suffixes) {
            for (const QString &bass : {QString(), QStringLiteral("/F#")}) {
                const QString symbol = root + suffix + bass;
                const std::optional<chord::Chord> c = chord::parseChord(symbol);
                if (!check(c.has_value(), QStringLiteral("\"%1\" did not parse").arg(symbol)))
                    continue;
                const std::vector<int> keys = chord::voicing(*c);
                const std::vector<int> pcs = c->pitchClasses();
                bool ok = !keys.empty() && int(keys.size()) <= chord::kMaxVoicingNotes &&
                          std::is_sorted(keys.begin(), keys.end()) &&
                          std::adjacent_find(keys.begin(), keys.end()) == keys.end();
                const size_t first = c->bass >= 0 ? 1 : 0;
                if (c->bass >= 0)
                    ok = ok && keys[0] >= 36 && keys[0] <= 47 && keys[0] % 12 == c->bass;
                // The root, unless the reduction dropped it, is the lowest
                // tone above the bass, in 48-59.
                ok = ok && keys.size() > first &&
                     (keys[first] % 12 != c->root || (keys[first] >= 48 && keys[first] <= 59)) &&
                     (keys[first] >= 48 || keys[first] % 12 == c->root);
                for (const int k : keys)
                    ok = ok && std::find(pcs.begin(), pcs.end(), k % 12) != pcs.end();
                check(ok, QStringLiteral("%1 voices [%2]").arg(symbol, pcsText(keys)));
            }
        }
    }
}

// ------------------------------------------------------------ detection

struct DetectCase {
    std::vector<int> keys;
    std::optional<SongKey> key;
    const char *name; // chordName of the detected chord; "" = nothing
};

QString detectText(const std::vector<int> &keys)
{
    return QStringLiteral("[%1]").arg(pcsText(keys));
}

void checkDetection()
{
    const QString deg(QChar(0x00B0));
    const std::optional<SongKey> none;
    const std::vector<DetectCase> table = {
        // Triads, every inversion: the lowest key is the slash bass.
        {{60, 64, 67}, none, "C"},
        {{64, 67, 72}, none, "C/E"},
        {{67, 72, 76}, none, "C/G"},
        {{57, 60, 64}, none, "Am"},
        {{60, 64, 69}, none, "Am/C"},
        {{64, 69, 72}, none, "Am/E"},
        {{59, 62, 65}, none, "Bdim"},
        {{62, 65, 71}, none, "Bdim/D"},
        // Doubled and spread keys count once; order does not matter.
        {{76, 48, 67, 60, 64}, none, "C"},
        {{40, 72, 79}, none, "C/E"},
        // Sevenths and their inversions.
        {{55, 59, 62, 65}, none, "G7"},
        {{59, 62, 65, 67}, none, "G7/B"},
        {{60, 64, 67, 71}, none, "Cmaj7"},
        {{64, 67, 71, 72}, none, "Cmaj7/E"},
        {{62, 65, 69, 72}, none, "Dm7"},
        {{59, 62, 65, 69}, none, "Bm7b5"},
        {{57, 60, 64, 67, 71}, none, "Am9"},
        {{60, 63, 67, 71}, none, "Cm(maj7)"},
        // C6 or Am7: the same four pitch classes, the bass decides.
        {{60, 64, 67, 69}, none, "C6"},
        {{57, 60, 64, 67}, none, "Am7"},
        {{60, 63, 67, 69}, none, "Cm6"},
        // A 7th chord without its 5th.
        {{60, 64, 70}, none, "C7"},
        {{60, 63, 70}, none, "Cm7"},
        {{60, 64, 71}, none, "Cmaj7"},
        {{55, 59, 65}, none, "G7"},
        {{60, 64, 70, 74}, none, "C9"},
        // ... but a triad needs it: C E is no chord, C E A is Am/C.
        {{60, 64}, none, ""},
        {{60, 64, 69}, none, "Am/C"},
        // Power chord: root + 5th, root at the bottom; other dyads nothing.
        {{60, 67}, none, "C5"},
        {{48, 55, 60, 67}, none, "C5"},
        {{55, 60}, none, ""},
        {{60, 63}, none, ""},
        {{60, 66}, none, ""},
        {{60, 72}, none, ""},
        // A single note, nothing at all.
        {{60}, none, ""},
        {{}, none, ""},
        // Symmetric sets: the lowest key is the root.
        {{60, 63, 66, 69}, none, "Cdim7"},
        {{63, 66, 69, 72}, none, "Ebdim7"},
        {{57, 60, 63, 66}, none, "Adim7"},
        {{60, 64, 68}, none, "C+"},
        {{64, 68, 72}, none, "E+"},
        {{56, 60, 64}, none, "Ab+"},
        // Sus chords: the bass picks between Csus2 and Gsus4.
        {{60, 62, 67}, none, "Csus2"},
        {{55, 60, 62}, none, "Gsus4"},
        {{60, 65, 67}, none, "Csus4"},
        {{55, 60, 65, 67}, none, "Csus4/G"},
        {{55, 60, 62, 65}, none, "G7sus4"},
        // add9 and the 9ths.
        {{60, 64, 67, 74}, none, "Cadd9"},
        {{60, 62, 64, 67}, none, "Cadd9"},
        {{57, 60, 64, 71}, none, "Amadd9"},
        {{60, 64, 67, 70, 74}, none, "C9"},
        {{60, 64, 67, 71, 74}, none, "Cmaj9"},
        {{60, 64, 67, 69, 74}, none, "C6/9"},
        {{60, 64, 67, 70, 73}, none, "C7b9"},
        {{60, 64, 70, 74, 81}, none, "C13"},
        // A bass outside an otherwise whole chord.
        {{50, 60, 64, 67}, none, "C/D"},
        {{43, 65, 69, 72}, none, "F/G"},
        // Clusters and > 7 pitch classes: nothing.
        {{60, 61, 62}, none, ""},
        {{60, 61, 62, 63, 64, 65}, none, ""},
        {{60, 61, 62, 63, 64, 65, 66, 67}, none, ""},
        {{60, 62, 64, 65, 67, 69, 71, 72}, none, ""},
        // No reading with two tones on one pitch class: C Eb A Bb is not
        // Cm13#9 (#9 = the minor 3rd).
        {{60, 63, 69, 70}, none, ""},
        // A missing 5th only under a dominant, major or minor 7th (not
        // m(maj7)), and a reading at the cost ceiling is no chord: these
        // read C#m(maj7)/B#, C7/C# and Cmaj7/F# otherwise.
        {{60, 61, 64}, none, ""},
        {{48, 61, 64}, none, ""},
        {{49, 60, 64, 70}, none, ""},
        {{54, 60, 64, 71}, none, ""},
        {{59, 60, 64}, none, "Cmaj7/B"},
        // A pedal: a plain triad over a bass outside it, not a sus chord
        // (G/C, not Cmaj7sus2); a 7th in the bass stays a 7th chord.
        {{36, 55, 59, 62}, none, "G/C"},
        {{36, 57, 61, 64}, none, "A/C"},
        {{48, 62, 65, 69}, none, "Dm7/C"},
        {{38, 57, 60, 64}, none, "D7sus2"},
        // Spelling follows the key: Bb in flat keys and with no key, A# in
        // sharp keys that spell it so; a chord-tone bass from the root.
        {{58, 62, 65}, none, "Bb"},
        {{58, 62, 65}, SongKey{-1, false}, "Bb"},
        {{58, 62, 65}, SongKey{5, false}, "A#"},
        {{61, 65, 68}, SongKey{4, false}, "C#"},
        {{61, 65, 68}, SongKey{-4, false}, "Db"},
        {{65, 68, 73}, SongKey{4, false}, "C#/E#"},
        {{54, 57, 61}, SongKey{-6, false}, "Gbm"},
        {{54, 57, 61}, SongKey{2, false}, "F#m"},
    };
    for (const DetectCase &t : table) {
        const std::optional<chord::Chord> got = chord::detectChord(t.keys, t.key);
        const QString want = QString::fromLatin1(t.name).replace(QLatin1Char('@'), deg);
        const QString gotName = got ? chord::chordName(*got) : QString();
        check(gotName == want,
              QStringLiteral("detect %1 in %2 → \"%3\", not \"%4\"")
                  .arg(detectText(t.keys), t.key ? t.key->name() : QStringLiteral("no key"),
                       gotName, want));
    }

    // The property, over the derivation suffixes and every root: a chord
    // voiced root-first (voicing(), no slash bass) detects as a chord with
    // the voicing's pitch classes and the same root; every detected name
    // parses back to an equal chord, and in a key too. Exceptions, where a
    // set reads as a simpler chord on another root (the set is inherently
    // ambiguous and the cheaper reading wins): none are expected with the
    // root at the bottom; the list below documents any by suffix.
    const QStringList suffixes = {
        "",     "m",    "7",    "maj7",    "m7",  "dim",  "dim7",    "m7b5",     "+",
        "+7",   "sus2", "sus4", "7sus4",   "5",   "6",    "m6",      "6/9",      "9",
        "m9",   "maj9", "11",   "m11",     "13",  "add9", "madd9",   "7b9",      "7#9",
        "9#11", "7b5",  "(b5)", "m(maj7)", "7#5", "13b9", "maj7#11", "sus4add9",
    };
    const QStringList roots = {"C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
    int ran = 0;
    for (const QString &root : roots) {
        for (const QString &suffix : suffixes) {
            const QString symbol = root + suffix;
            const std::optional<chord::Chord> c = chord::parseChord(symbol);
            if (!check(c.has_value(), QStringLiteral("\"%1\" did not parse").arg(symbol)))
                continue;
            const std::vector<int> keys = chord::voicing(*c);
            std::vector<int> pcs;
            for (const int k : keys)
                pcs.push_back(k % 12);
            std::sort(pcs.begin(), pcs.end());
            pcs.erase(std::unique(pcs.begin(), pcs.end()), pcs.end());
            for (const std::optional<SongKey> &key :
                 {std::optional<SongKey>(), std::optional<SongKey>(kFMajor),
                  std::optional<SongKey>(SongKey{4, false})}) {
                const std::optional<chord::Chord> d = chord::detectChord(keys, key);
                ran++;
                if (!check(d && d->pitchClasses() == pcs && d->root == c->root && d->bass < 0,
                           QStringLiteral("%1 voiced %2 detects as %3")
                               .arg(symbol, detectText(keys),
                                    d ? chord::chordName(*d) : QStringLiteral("nothing"))))
                    continue;
                const std::optional<chord::Chord> back = chord::parseChord(chord::chordName(*d));
                check(back && *back == *d,
                      QStringLiteral("detected %1 does not parse back").arg(chord::chordName(*d)));
                check(d->rootName == chord::spell(d->root, key),
                      QStringLiteral("detected %1's root is not spelled as the key spells it")
                          .arg(chord::chordName(*d)));
            }
        }
    }
    check(ran == 12 * int(suffixes.size()) * 3, QStringLiteral("detection ran %1").arg(ran));

    // Every key set of 2-7 pitch classes over C..B (one octave, the
    // lowest key first) that detects at all: the detected name parses back
    // to an equal chord whose pitch classes are the set; deterministic.
    int sets = 0;
    for (int mask = 0; mask < (1 << 12); mask++) {
        std::vector<int> keys;
        for (int pc = 0; pc < 12; pc++) {
            if (mask & (1 << pc))
                keys.push_back(60 + pc);
        }
        if (keys.size() < 2 || keys.size() > 7)
            continue;
        const std::optional<chord::Chord> d = chord::detectChord(keys, std::nullopt);
        if (!d)
            continue;
        sets++;
        std::vector<int> pcs;
        for (const int k : keys)
            pcs.push_back(k % 12);
        const std::optional<chord::Chord> back = chord::parseChord(chord::chordName(*d));
        const std::optional<chord::Chord> again = chord::detectChord(keys, std::nullopt);
        // A 7th chord may leave its 5th out: the chord holds the set and at
        // most that 5th more.
        std::vector<int> extra;
        const std::vector<int> dpcs = d->pitchClasses();
        std::set_difference(dpcs.begin(), dpcs.end(), pcs.begin(), pcs.end(),
                            std::back_inserter(extra));
        const bool covers =
            std::includes(dpcs.begin(), dpcs.end(), pcs.begin(), pcs.end()) &&
            (extra.empty() || (extra.size() == 1 && extra[0] == (d->root + 7) % 12 &&
                               d->quality.seventh != chord::Seventh::None));
        if (!check(back && *back == *d && covers && again &&
                       chord::chordName(*again) == chord::chordName(*d),
                   QStringLiteral("%1 detects %2, which does not round-trip")
                       .arg(detectText(keys), chord::chordName(*d))))
            return;
    }
    check(sets > 300, QStringLiteral("only %1 key sets detect").arg(sets));
}

} // namespace

// ------------------------------------------------------------ modes

// A key's mode (Lydian, Dorian, ...) changes its scale and names only:
// numerals, numeral input, spelling and detection stay relative to the
// major / natural-minor scale of the key's quality.
void checkModesKeepNumerals()
{
    const QStringList suffixes = {"", "m", "7", "maj7", "m7", "dim", "m7b5", "+", "sus4", "9"};
    const std::vector<std::vector<int>> sets = {{60, 64, 67}, {62, 65, 69},     {59, 62, 65},
                                                {66, 70, 73}, {55, 59, 62, 65}, {58, 62, 65, 68}};
    const auto names = [](const std::vector<chord::SpelledNote> &notes) {
        QStringList out;
        for (const chord::SpelledNote &n : notes)
            out << n.name();
        return out.join(QLatin1Char(' '));
    };
    int compared = 0;
    for (const bool minor : {false, true}) {
        for (const SongKey &plain : SongKey::all(minor)) {
            for (const KeyMode mode : SongKey::modesFor(minor)) {
                if (mode == KeyMode::Natural)
                    continue;
                SongKey moded = plain;
                moded.mode = mode;
                for (int pc = 0; pc < 12; pc++) {
                    const QString root = chord::spell(pc, plain).name();
                    if (!check(chord::spell(pc, moded).name() == root,
                               QStringLiteral("pc %1 spells differently in %2 than in %3")
                                   .arg(pc)
                                   .arg(moded.name(), plain.name())))
                        return;
                    for (const QString &suffix : suffixes) {
                        const std::optional<chord::Chord> c = chord::parseChord(root + suffix);
                        if (!c)
                            continue;
                        const QString numeral = chord::numeralName(*c, plain);
                        compared++;
                        if (!check(chord::numeralName(*c, moded) == numeral &&
                                       chord::parseNumeral(numeral, moded) ==
                                           chord::parseNumeral(numeral, plain) &&
                                       chord::parseLabel(numeral, moded) ==
                                           chord::parseLabel(numeral, plain) &&
                                       names(chord::toneNames(*c, moded)) ==
                                           names(chord::toneNames(*c, plain)),
                                   QStringLiteral("%1 reads differently in %2 than in %3")
                                       .arg(root + suffix, moded.name(), plain.name())))
                            return;
                    }
                }
                for (const std::vector<int> &set : sets) {
                    const std::optional<chord::Chord> a = chord::detectChord(set, moded);
                    const std::optional<chord::Chord> b = chord::detectChord(set, plain);
                    if (!check(a == b && (!a || chord::numeralName(*a, moded) ==
                                                    chord::numeralName(*b, plain)),
                               QStringLiteral("detection differs in %1").arg(moded.name())))
                        return;
                }
            }
        }
    }
    check(compared > 0, QStringLiteral("the mode comparison ran nothing"));
    // F Lydian: G is II, B dim is #iv° (relative to F major), as in F major.
    const SongKey fLydian{-1, false, KeyMode::Lydian};
    const auto numeralOf = [&](const char *symbol) {
        const std::optional<chord::Chord> c = chord::parseChord(QString::fromLatin1(symbol));
        return c ? chord::numeralName(*c, fLydian) : QString();
    };
    check(numeralOf("G") == QStringLiteral("II") &&
              numeralOf("Bdim") == QString::fromUtf8("#iv\u00B0"),
          QStringLiteral("F Lydian: G is %1, Bdim is %2").arg(numeralOf("G"), numeralOf("Bdim")));
}

int runChordCheck()
{
    checkLiteralAccepts();
    checkLiteralRejects();
    checkNumerals();
    checkDerivation();
    checkSpelling();
    checkVoicing();
    checkDetection();
    checkModesKeepNumerals();
    if (g_failures == 0)
        std::printf("chordcheck: OK\n");
    return g_failures ? 1 : 0;
}
