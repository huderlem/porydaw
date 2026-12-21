#include "chord.h"

#include <QStringView>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <utility>
#include <vector>

namespace chord {

namespace {

constexpr int kLetterPc[7] = {0, 2, 4, 5, 7, 9, 11};
constexpr int kMajorSteps[7] = {0, 2, 4, 5, 7, 9, 11};
constexpr int kMinorSteps[7] = {0, 2, 3, 5, 7, 8, 10};
constexpr char16_t kDegreeSign = 0x00B0;  // °, Latin-1
constexpr char16_t kHalfDimSign = 0x00F8; // ø, Latin-1

int mod12(int v)
{
    return ((v % 12) + 12) % 12;
}

// pc - letter's natural pitch class as a signed step, -6..5.
int accidentalFor(int pc, int letter)
{
    int d = mod12(pc - kLetterPc[letter]);
    return d > 5 ? d - 12 : d;
}

// The scale degree (0..6) and accidental naming a semitone offset above
// the tonic (M17): major keys relative to the major scale, minor keys to
// the natural minor (M18). parseNumeral reads each back to the offset.
struct DegreeName {
    int degree;
    int accidental;
};
constexpr DegreeName kMajorDegrees[12] = {{0, 0}, {1, -1}, {1, 0},  {2, -1}, {2, 0},  {3, 0},
                                          {3, 1}, {4, 0},  {5, -1}, {5, 0},  {6, -1}, {6, 0}};
constexpr DegreeName kMinorDegrees[12] = {{0, 0}, {1, -1}, {1, 0}, {2, 0}, {2, 1}, {3, 0},
                                          {3, 1}, {4, 0},  {5, 0}, {5, 1}, {6, 0}, {6, 1}};

DegreeName degreeName(int pc, const SongKey &key)
{
    const int offset = mod12(pc - key.tonicPc());
    return key.minor ? kMinorDegrees[offset] : kMajorDegrees[offset];
}

int tonicLetter(const SongKey &key)
{
    static const char kLetters[] = "CDEFGAB";
    const char c = char(key.tonicName().at(0).unicode());
    return int(std::strchr(kLetters, c) - kLetters);
}

SpelledNote fallbackSpelling(int pc, int sf)
{
    // Sharps (or flats) by the side of the signature; neither: sharps
    // except Bb, Eb and Ab.
    static constexpr SpelledNote kSharps[12] = {{0, 0}, {0, 1}, {1, 0}, {1, 1}, {2, 0}, {3, 0},
                                                {3, 1}, {4, 0}, {4, 1}, {5, 0}, {5, 1}, {6, 0}};
    static constexpr SpelledNote kFlats[12] = {{0, 0},  {1, -1}, {1, 0},  {2, -1}, {2, 0},  {3, 0},
                                               {4, -1}, {4, 0},  {5, -1}, {5, 0},  {6, -1}, {6, 0}};
    static constexpr SpelledNote kNeutral[12] = {{0, 0}, {0, 1}, {1, 0},  {2, -1}, {2, 0},  {3, 0},
                                                 {3, 1}, {4, 0}, {5, -1}, {5, 0},  {6, -1}, {6, 0}};
    const int i = mod12(pc);
    return sf > 0 ? kSharps[i] : sf < 0 ? kFlats[i] : kNeutral[i];
}

} // namespace

bool readNote(QStringView text, qsizetype *pos, SpelledNote *out)
{
    static const char kLetters[] = "CDEFGAB";
    if (*pos >= text.size())
        return false;
    const char16_t c = text[*pos].unicode();
    if (c == 0 || c > 127)
        return false;
    const char *hit = std::strchr(kLetters, char(c));
    if (!hit)
        return false;
    out->letter = int(hit - kLetters);
    out->accidental = 0;
    qsizetype i = *pos + 1;
    if (i < text.size() && (text[i] == u'#' || text[i] == u'b')) {
        out->accidental = text[i] == u'#' ? 1 : -1;
        i++;
    }
    *pos = i;
    return true;
}

namespace {

// Splits a trailing "/" + note name (to the end) off text. False when the
// text has a "/" bass that is not a whole note name (a numeral bass, or
// garbage), unless the slash is 6/9's.
bool splitBass(QStringView text, QStringView *head, std::optional<SpelledNote> *bass)
{
    *head = text;
    bass->reset();
    const qsizetype slash = text.lastIndexOf(u'/');
    if (slash < 0)
        return true;
    qsizetype pos = slash + 1;
    SpelledNote note;
    if (readNote(text, &pos, &note) && pos == text.size()) {
        *head = text.left(slash);
        *bass = note;
        return true;
    }
    // Not a note: left in the tail, where only "6/9" reads it.
    return true;
}

// Removes balanced, non-nested, non-empty parentheses (and commas between
// items inside them). False on anything malformed.
bool stripParens(QStringView tail, QString *out)
{
    out->clear();
    bool inParen = false;
    bool content = false;
    for (const QChar c : tail) {
        if (c == u'(') {
            if (inParen)
                return false;
            inParen = true;
            content = false;
            continue;
        }
        if (c == u')') {
            if (!inParen || !content)
                return false;
            inParen = false;
            continue;
        }
        if (c == u',') {
            if (!inParen || !content)
                return false;
            content = false;
            continue;
        }
        if (inParen)
            content = true;
        *out += c;
    }
    return !inParen;
}

enum class Start { Literal, Major, Minor, Dim, HalfDim, Aug };

class TailParser
{
  public:
    explicit TailParser(QStringView s) : m_s(s) {}

    bool eat(const char *token)
    {
        const QLatin1String t(token);
        if (!m_s.mid(m_pos).startsWith(t))
            return false;
        m_pos += t.size();
        return true;
    }
    bool eatChar(char16_t c)
    {
        if (m_pos >= m_s.size() || m_s[m_pos].unicode() != c)
            return false;
        m_pos++;
        return true;
    }
    bool atEnd() const { return m_pos == m_s.size(); }

    bool parse(Start start, Quality *out)
    {
        using namespace tension;
        Quality q;
        enum class Kind { Plain, Minor, Dim, HalfDim, Aug } kind = Kind::Plain;
        bool maj = false;   // a pending maj / M
        bool bareM = false; // ... written "M": a seventh number must follow
        bool leadingSus = false;
        switch (start) {
        case Start::Literal:
            if (eat("maj") || eat("Maj")) {
                maj = true;
            } else if (eat("M")) {
                maj = true;
                bareM = true;
            } else if (eat("min") || eat("mi") || eat("m") || eat("-")) {
                kind = Kind::Minor;
            } else if (eat("dim") || eatChar(kDegreeSign)) {
                kind = Kind::Dim;
            } else if (eat("aug") || eat("+")) {
                kind = Kind::Aug;
            } else if (eatChar(kHalfDimSign)) {
                kind = Kind::HalfDim;
            } else if (eat("sus2")) {
                q.third = Third::Sus2;
                leadingSus = true;
            } else if (eat("sus4") || eat("sus")) {
                q.third = Third::Sus4;
                leadingSus = true;
            }
            break;
        case Start::Major:
            break;
        case Start::Minor:
            kind = Kind::Minor;
            break;
        case Start::Dim:
            kind = Kind::Dim;
            break;
        case Start::HalfDim:
            kind = Kind::HalfDim;
            break;
        case Start::Aug:
            kind = Kind::Aug;
            break;
        }
        // Minor-major and augmented-major sevenths ("Cm(maj7)", "C+maj7"),
        // and the numerals' "IVmaj7".
        if (!maj && (kind == Kind::Minor || kind == Kind::Aug ||
                     (kind == Kind::Plain && start == Start::Major))) {
            maj = eat("maj") || eat("Maj");
            if (!maj && eat("M"))
                maj = bareM = true;
        }

        int number = 0;
        if (eat("13"))
            number = 13;
        else if (eat("11"))
            number = 11;
        else if (eat("9"))
            number = 9;
        else if (eat("7"))
            number = 7;
        else if (eat("6"))
            number = 6;
        else if (eat("5"))
            number = 5;
        const bool seventhNumber = number == 7 || number == 9 || number == 11 || number == 13;

        if (maj && !seventhNumber) {
            // "Cmaj" alone: the plain major triad. Never "CM": that is
            // "AM", "FM", "DM" and friends, ordinary words.
            if (number == 0 && atEnd() && kind == Kind::Plain && !bareM) {
                *out = q;
                return true;
            }
            return false;
        }
        if (leadingSus && number != 0)
            return false; // "Csus7": write it C7sus4

        const auto applySeventh = [&](Seventh seventh) {
            q.seventh = seventh;
            if (number == 9)
                q.tensions |= kNine;
            else if (number == 11)
                q.tensions |= kNine | kEleven;
            else if (number == 13)
                q.tensions |= kNine | kThirteen;
        };

        switch (kind) {
        case Kind::Dim:
            q.third = Third::Minor;
            q.fifth = Fifth::Flat;
            if (number == 7)
                q.seventh = Seventh::Diminished;
            else if (number != 0)
                return false;
            *out = q;
            return atEnd(); // dim and dim7 take nothing more
        case Kind::HalfDim:
            q.third = Third::Minor;
            q.fifth = Fifth::Flat;
            if (number == 0)
                number = 7;
            if (!seventhNumber && number != 7)
                return false;
            applySeventh(Seventh::Minor);
            break;
        case Kind::Aug:
            q.fifth = Fifth::Sharp;
            if (number == 5 || number == 6)
                return false;
            if (number != 0)
                applySeventh(maj ? Seventh::Major : Seventh::Minor);
            break;
        case Kind::Minor:
            q.third = Third::Minor;
            if (number == 5)
                return false;
            if (number == 6)
                q.sixth = true;
            else if (number != 0)
                applySeventh(maj ? Seventh::Major : Seventh::Minor);
            break;
        case Kind::Plain:
            if (number == 5) {
                q.third = Third::None; // a power chord takes nothing more
                *out = q;
                return atEnd();
            }
            if (number == 6)
                q.sixth = true;
            else if (number != 0)
                applySeventh(maj ? Seventh::Major : Seventh::Minor);
            break;
        }
        if (q.sixth && (eat("/9") || eat("add9")))
            q.tensions |= kNine; // 6/9

        bool fifthAltered = kind == Kind::Aug || kind == Kind::HalfDim;
        bool sawSus = leadingSus;
        bool sawAdd = false;
        const bool hasSeventh = q.seventh == Seventh::Minor || q.seventh == Seventh::Major;
        while (!atEnd()) {
            if (eat("b5") || eat("#5")) {
                const bool flat = m_s[m_pos - 2] == u'b';
                if (fifthAltered || sawSus || q.third == Third::Sus2 || q.third == Third::Sus4)
                    return false;
                q.fifth = flat ? Fifth::Flat : Fifth::Sharp;
                fifthAltered = true;
            } else if (eat("b9") || eat("#9")) {
                const uint8_t bit = m_s[m_pos - 2] == u'b' ? kFlatNine : kSharpNine;
                if (!hasSeventh || (q.tensions & bit) || number == 9)
                    return false;
                q.tensions &= uint8_t(~kNine); // replaces the 9th 11 or 13 implies
                q.tensions |= bit;
            } else if (eat("#11")) {
                if (!hasSeventh || (q.tensions & (kEleven | kSharpEleven)))
                    return false;
                q.tensions |= kSharpEleven;
            } else if (eat("b13")) {
                if (!hasSeventh || (q.tensions & (kThirteen | kFlatThirteen)))
                    return false;
                q.tensions |= kFlatThirteen;
            } else if (eat("sus2") || eat("sus4") || eat("sus")) {
                const bool two = m_s.mid(0, m_pos).endsWith(QLatin1String("sus2"));
                if (sawSus || kind != Kind::Plain || q.third != Third::Major ||
                    q.fifth != Fifth::Perfect || q.sixth || (q.tensions & kEleven) ||
                    (two && q.seventh == Seventh::None && (q.tensions & kNine)))
                    return false;
                q.third = two ? Third::Sus2 : Third::Sus4;
                sawSus = true;
            } else if (eat("add9") || eat("add11")) {
                const bool nine = m_s.mid(0, m_pos).endsWith(QLatin1String("add9"));
                if (sawAdd || q.seventh != Seventh::None || q.sixth || q.fifth == Fifth::Flat ||
                    kind == Kind::Dim || kind == Kind::HalfDim)
                    return false;
                const uint8_t bit = nine ? kNine : kEleven;
                if ((q.tensions & bit) || (nine && q.third == Third::Sus2) ||
                    (!nine && q.third == Third::Sus4))
                    return false;
                q.tensions |= bit;
                sawAdd = true;
            } else {
                return false;
            }
        }
        *out = q;
        return true;
    }

  private:
    QStringView m_s;
    qsizetype m_pos = 0;
};

bool parseTail(QStringView tail, Start start, Quality *out)
{
    QString flat;
    if (!stripParens(tail, &flat))
        return false;
    return TailParser(flat).parse(start, out);
}

} // namespace

int SpelledNote::pitchClass() const
{
    return mod12(kLetterPc[letter] + accidental);
}

QString SpelledNote::name() const
{
    QString out(QLatin1Char("CDEFGAB"[letter]));
    for (int i = 0; i < std::abs(accidental); i++)
        out += QLatin1Char(accidental > 0 ? '#' : 'b');
    return out;
}

bool Chord::operator==(const Chord &o) const
{
    if (noChord || o.noChord)
        return noChord == o.noChord;
    return root == o.root && bass == o.bass && quality == o.quality;
}

std::vector<int> Chord::intervals() const
{
    using namespace tension;
    std::vector<int> out;
    if (noChord)
        return out;
    out.push_back(0);
    switch (quality.third) {
    case Third::Major:
        out.push_back(4);
        break;
    case Third::Minor:
        out.push_back(3);
        break;
    case Third::Sus2:
        out.push_back(2);
        break;
    case Third::Sus4:
        out.push_back(5);
        break;
    case Third::None:
        break;
    }
    out.push_back(quality.fifth == Fifth::Flat ? 6 : quality.fifth == Fifth::Sharp ? 8 : 7);
    if (quality.sixth)
        out.push_back(9);
    if (quality.seventh == Seventh::Minor)
        out.push_back(10);
    else if (quality.seventh == Seventh::Major)
        out.push_back(11);
    else if (quality.seventh == Seventh::Diminished)
        out.push_back(9);
    const std::pair<uint8_t, int> kTensions[] = {
        {kFlatNine, 13},    {kNine, 14},         {kSharpNine, 15}, {kEleven, 17},
        {kSharpEleven, 18}, {kFlatThirteen, 20}, {kThirteen, 21},
    };
    for (const auto &[bit, semis] : kTensions) {
        if (quality.tensions & bit)
            out.push_back(semis);
    }
    return out;
}

std::vector<int> Chord::pitchClasses() const
{
    std::vector<int> out;
    if (noChord)
        return out;
    for (const int i : intervals())
        out.push_back(mod12(root + i));
    if (bass >= 0)
        out.push_back(bass);
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::optional<Chord> parseChord(const QString &text)
{
    const QString t = text.trimmed();
    if (t == QLatin1String("N.C.")) {
        Chord c;
        c.noChord = true;
        return c;
    }
    QStringView head;
    std::optional<SpelledNote> bass;
    splitBass(t, &head, &bass);
    qsizetype pos = 0;
    SpelledNote root;
    if (!readNote(head, &pos, &root))
        return std::nullopt;
    Chord c;
    if (!parseTail(head.mid(pos), Start::Literal, &c.quality))
        return std::nullopt;
    c.rootName = root;
    c.root = root.pitchClass();
    if (bass) {
        c.bassName = *bass;
        c.bass = bass->pitchClass();
    }
    return c;
}

namespace {

// The numeral's head: accidental, degree (0..6), case, and the quality
// symbol after it. False when text does not start with one.
bool readNumeral(QStringView t, qsizetype *pos, int *accidental, int *degree, Start *start)
{
    *accidental = 0;
    qsizetype i = 0;
    if (i < t.size() && (t[i] == u'b' || t[i] == u'#')) {
        *accidental = t[i] == u'#' ? 1 : -1;
        i++;
    }
    // Longest first, so VII is not V + "II".
    static const char *const kUpper[] = {"VII", "III", "IV", "VI", "II", "V", "I"};
    static const char *const kLower[] = {"vii", "iii", "iv", "vi", "ii", "v", "i"};
    static constexpr int kDegrees[] = {6, 2, 3, 5, 1, 4, 0};
    bool lower = false;
    int found = -1;
    qsizetype len = 0;
    for (int k = 0; k < 7 && found < 0; k++) {
        for (const bool lo : {false, true}) {
            const QLatin1String d(lo ? kLower[k] : kUpper[k]);
            if (t.mid(i).startsWith(d)) {
                found = kDegrees[k];
                lower = lo;
                len = d.size();
                break;
            }
        }
    }
    if (found < 0)
        return false;
    i += len;
    *degree = found;
    *start = lower ? Start::Minor : Start::Major;
    if (i < t.size()) {
        const char16_t c = t[i].unicode();
        if (lower && (c == kDegreeSign || c == u'o')) {
            *start = Start::Dim;
            i++;
        } else if (lower && c == kHalfDimSign) {
            *start = Start::HalfDim;
            i++;
        } else if (!lower && c == u'+') {
            *start = Start::Aug;
            i++;
        }
    }
    // "iim7", "vimi7", "ii-7b5": a minor mark the lowercase numeral already
    // says, ignored before a number. Never after an uppercase one: "Im7"
    // is no chord.
    if (*start == Start::Minor) {
        for (const char *mark : {"min", "mi", "m", "-"}) {
            const QLatin1String m(mark);
            const qsizetype after = i + m.size();
            if (t.mid(i).startsWith(m) && after < t.size() && t[after].isDigit()) {
                i = after;
                break;
            }
        }
    }
    *pos = i;
    return true;
}

} // namespace

std::optional<Chord> parseNumeral(const QString &text, const SongKey &key)
{
    const QString t = text.trimmed();
    QStringView head;
    std::optional<SpelledNote> bass;
    splitBass(t, &head, &bass);
    qsizetype pos = 0;
    int accidental = 0;
    int degree = 0;
    Start start = Start::Major;
    if (!readNumeral(head, &pos, &accidental, &degree, &start))
        return std::nullopt;
    Chord c;
    if (!parseTail(head.mid(pos), start, &c.quality))
        return std::nullopt;
    int offset;
    if (!key.minor)
        offset = kMajorSteps[degree] + accidental;
    else if (accidental < 0 && (degree == 2 || degree == 5 || degree == 6))
        offset = kMinorSteps[degree]; // bIII / bVI / bVII: the natural-minor degree
    else
        offset = kMinorSteps[degree] + accidental;
    c.numeral = true;
    c.root = mod12(key.tonicPc() + offset);
    c.rootName = spell(c.root, key);
    if (bass) {
        c.bassName = *bass;
        c.bass = bass->pitchClass();
    }
    return c;
}

bool isNumeral(const QString &text)
{
    return parseNumeral(text, SongKey{}).has_value();
}

std::optional<Chord> parseLabel(const QString &text, const std::optional<SongKey> &key)
{
    if (std::optional<Chord> literal = parseChord(text))
        return literal;
    if (key)
        return parseNumeral(text, *key);
    return std::nullopt;
}

QString qualitySuffix(const Quality &q, bool numeral)
{
    using namespace tension;
    if (q.third == Third::None)
        return QStringLiteral("5");
    const QString degree{QChar(kDegreeSign)};
    if (q.seventh == Seventh::Diminished)
        return numeral ? degree + QLatin1Char('7') : QStringLiteral("dim7");
    const bool minor = q.third == Third::Minor;
    const bool halfDim = minor && q.fifth == Fifth::Flat && q.seventh == Seventh::Minor;
    if (minor && q.fifth == Fifth::Flat && q.seventh == Seventh::None && !q.sixth && !q.tensions)
        return numeral ? degree : QStringLiteral("dim");
    QString s;
    if (halfDim && numeral)
        s = QChar(kHalfDimSign);
    else if (minor && !numeral)
        s = QStringLiteral("m");
    if (q.third == Third::Major && q.fifth == Fifth::Sharp)
        s += QLatin1Char('+');
    if (q.seventh != Seventh::None) {
        int n = 7;
        if (q.tensions & kThirteen)
            n = 13;
        else if (q.tensions & kEleven)
            n = 11;
        else if (q.tensions & kNine)
            n = 9;
        const QString number = QString::number(n);
        if (q.seventh == Seventh::Major)
            s += minor ? QStringLiteral("(maj%1)").arg(number) : QStringLiteral("maj") + number;
        else
            s += number;
    } else if (q.sixth) {
        s += (q.tensions & kNine) ? QStringLiteral("6/9") : QStringLiteral("6");
    }
    QString alts;
    if (q.fifth == Fifth::Flat && !(halfDim && numeral))
        alts += QStringLiteral("b5");
    if (q.fifth == Fifth::Sharp && q.third != Third::Major)
        alts += QStringLiteral("#5");
    if (q.seventh != Seventh::None) {
        if (q.tensions & kFlatNine)
            alts += QStringLiteral("b9");
        if (q.tensions & kSharpNine)
            alts += QStringLiteral("#9");
        if (q.tensions & kSharpEleven)
            alts += QStringLiteral("#11");
        if (q.tensions & kFlatThirteen)
            alts += QStringLiteral("b13");
    }
    // "C(b5)", never "Cb5" (the Cb power chord).
    if (!alts.isEmpty())
        s += s.isEmpty() ? QStringLiteral("(") + alts + QStringLiteral(")") : alts;
    if (q.third == Third::Sus4)
        s += QStringLiteral("sus4");
    else if (q.third == Third::Sus2)
        s += QStringLiteral("sus2");
    if (q.seventh == Seventh::None && !q.sixth) {
        if (q.tensions & kNine)
            s += QStringLiteral("add9");
        if (q.tensions & kEleven)
            s += QStringLiteral("add11");
    }
    return s;
}

QString chordName(const Chord &c)
{
    if (c.noChord)
        return QStringLiteral("N.C.");
    QString out = c.rootName.name() + qualitySuffix(c.quality);
    if (c.bass >= 0)
        out += QStringLiteral("/") + c.bassName.name();
    return out;
}

QString numeralName(const Chord &c, const SongKey &key)
{
    if (c.noChord)
        return QString();
    static const char *const kUpper[] = {"I", "II", "III", "IV", "V", "VI", "VII"};
    const DegreeName d = degreeName(c.root, key);
    QString out;
    if (d.accidental)
        out += QLatin1Char(d.accidental > 0 ? '#' : 'b');
    QString roman = QLatin1String(kUpper[d.degree]);
    if (c.quality.third == Third::Minor)
        roman = roman.toLower();
    out += roman + qualitySuffix(c.quality, true);
    if (c.bass >= 0)
        out += QStringLiteral("/") + spell(c.bass, key).name();
    return out;
}

SpelledNote spell(int pitchClass, const std::optional<SongKey> &key)
{
    const int pc = mod12(pitchClass);
    if (!key)
        return fallbackSpelling(pc, 0);
    const DegreeName d = degreeName(pc, *key);
    SpelledNote note;
    note.letter = (tonicLetter(*key) + d.degree) % 7;
    note.accidental = accidentalFor(pc, note.letter);
    // E#, B#, Cb and Fb only where the scale itself spells them.
    const bool inScale = d.accidental == 0;
    const bool odd = (note.accidental > 0 && (note.letter == 2 || note.letter == 6)) ||
                     (note.accidental < 0 && (note.letter == 0 || note.letter == 3));
    if (std::abs(note.accidental) > 1 || (odd && !inScale))
        return fallbackSpelling(pc, key->sf);
    return note;
}

std::vector<SpelledNote> toneNames(const Chord &c, const std::optional<SongKey> &key)
{
    using namespace tension;
    std::vector<SpelledNote> out;
    if (c.noChord)
        return out;
    // Letter steps above the root, in intervals() order.
    std::vector<int> steps{0};
    switch (c.quality.third) {
    case Third::Major:
    case Third::Minor:
        steps.push_back(2);
        break;
    case Third::Sus2:
        steps.push_back(1);
        break;
    case Third::Sus4:
        steps.push_back(3);
        break;
    case Third::None:
        break;
    }
    steps.push_back(4);
    if (c.quality.sixth)
        steps.push_back(5);
    if (c.quality.seventh != Seventh::None)
        steps.push_back(6);
    const std::pair<uint8_t, int> kTensions[] = {
        {kFlatNine, 1},    {kNine, 1},         {kSharpNine, 1}, {kEleven, 3},
        {kSharpEleven, 3}, {kFlatThirteen, 5}, {kThirteen, 5},
    };
    for (const auto &[bit, step] : kTensions) {
        if (c.quality.tensions & bit)
            steps.push_back(step);
    }
    const std::vector<int> iv = c.intervals();
    for (size_t i = 0; i < iv.size() && i < steps.size(); i++) {
        const int pc = mod12(c.root + iv[i]);
        SpelledNote note;
        note.letter = (c.rootName.letter + steps[i]) % 7;
        note.accidental = accidentalFor(pc, note.letter);
        if (i == 0)
            note = c.rootName;
        else if (std::abs(note.accidental) > 1)
            note = spell(pc, key);
        out.push_back(note);
    }
    return out;
}

namespace {

// detectChord's vocabulary: every quality the parser reads back from its
// own canonical suffix, with its tones as a pitch-class mask above the root
// and its cost (lower reads simpler). Built once.
struct DetectQuality {
    Quality quality;
    uint16_t mask = 0;      // bit (interval % 12) for each chord tone
    uint16_t core = 0;      // ... of the root, 3rd/sus, 5th, 6th and 7th
    int tones = 0;          // bits in mask
    int cost = 0;           // detectChord's simplicity rank
    bool omitFifth = false; // a perfect 5th a sounding chord may leave out
    bool triad = false;     // a plain major or minor triad (a pedal's chord)
};

int qualityCost(const Quality &q)
{
    using namespace tension;
    int cost = 0;
    if (q.third == Third::Sus2 || q.third == Third::Sus4)
        cost += q.seventh == Seventh::Major ? 30 : 20; // maj7sus: rare
    const bool minor = q.third == Third::Minor;
    if (q.fifth == Fifth::Flat) {
        // dim, dim7 and m7b5 are everyday chords; other flat 5ths are not.
        const bool dimFamily = minor && !q.sixth &&
                               (q.seventh == Seventh::Diminished || q.seventh == Seventh::Minor ||
                                (q.seventh == Seventh::None && !q.tensions));
        cost += dimFamily ? 10 : 30;
    } else if (q.fifth == Fifth::Sharp) {
        cost += q.third == Third::Major && !q.sixth ? 10 : 30; // aug, aug7
    }
    if (q.sixth)
        cost += 10;
    if (q.seventh != Seventh::None)
        cost += minor && q.seventh == Seventh::Major ? 20 : 10;
    const bool seventhOrSixth = q.seventh != Seventh::None || q.sixth;
    if (q.tensions & kNine)
        cost += seventhOrSixth ? 10 : 15;
    if (q.tensions & kEleven)
        cost += seventhOrSixth ? 15 : 20;
    if (q.tensions & kThirteen)
        cost += 15;
    for (const uint8_t bit : {kFlatNine, kSharpNine, kSharpEleven, kFlatThirteen}) {
        if (q.tensions & bit)
            cost += 25;
    }
    return cost;
}

const std::vector<DetectQuality> &detectVocabulary()
{
    static const std::vector<DetectQuality> vocabulary = [] {
        std::vector<DetectQuality> out;
        const Third thirds[] = {Third::Major, Third::Minor, Third::Sus4, Third::Sus2};
        const Fifth fifths[] = {Fifth::Perfect, Fifth::Flat, Fifth::Sharp};
        const Seventh sevenths[] = {Seventh::None, Seventh::Minor, Seventh::Major,
                                    Seventh::Diminished};
        for (const Third third : thirds) {
            for (const Fifth fifth : fifths) {
                for (const Seventh seventh : sevenths) {
                    for (const bool sixth : {false, true}) {
                        for (int tensions = 0; tensions < 128; tensions++) {
                            Quality q;
                            q.third = third;
                            q.fifth = fifth;
                            q.seventh = seventh;
                            q.sixth = sixth;
                            q.tensions = uint8_t(tensions);
                            const std::optional<Chord> parsed =
                                parseChord(QStringLiteral("C") + qualitySuffix(q));
                            if (!parsed || parsed->bass >= 0 || parsed->quality != q)
                                continue;
                            DetectQuality d;
                            d.quality = q;
                            Chord c;
                            c.quality = q;
                            for (const int semis : c.intervals()) {
                                d.mask |= uint16_t(1u << mod12(semis));
                                if (semis < 12)
                                    d.core |= uint16_t(1u << semis);
                            }
                            for (int pc = 0; pc < 12; pc++)
                                d.tones += (d.mask >> pc) & 1;
                            // Two tones on one pitch class (m#9, #5b13,
                            // 9sus2) is no reading a set should get.
                            if (d.tones != int(c.intervals().size()))
                                continue;
                            d.cost = qualityCost(q);
                            d.triad = (third == Third::Major || third == Third::Minor) &&
                                      fifth == Fifth::Perfect && seventh == Seventh::None &&
                                      !sixth && !tensions;
                            // Without its 5th a sus chord is anyone's, and
                            // a minor-major 7th (C Eb B) reads as nonsense
                            // elsewhere (C#m(maj7)/B# from C C# E).
                            d.omitFifth = fifth == Fifth::Perfect && !sixth &&
                                          ((third == Third::Major && (seventh == Seventh::Minor ||
                                                                      seventh == Seventh::Major)) ||
                                           (third == Third::Minor && seventh == Seventh::Minor));
                            out.push_back(d);
                        }
                    }
                }
            }
        }
        // Cheapest first, then fewer tones: the first match of a cost wins.
        std::stable_sort(out.begin(), out.end(),
                         [](const DetectQuality &a, const DetectQuality &b) {
                             return a.cost != b.cost ? a.cost < b.cost : a.tones < b.tones;
                         });
        return out;
    }();
    return vocabulary;
}

uint16_t rotateMask(uint16_t mask, int root)
{
    uint16_t out = 0;
    for (int i = 0; i < 12; i++) {
        if (mask & (1u << i))
            out |= uint16_t(1u << mod12(i + root));
    }
    return out;
}

// detectChord's extra costs: a slash bass that is the 3rd/sus tone, 5th,
// 6th or 7th (an inversion), one outside the chord or a 9th/11th/13th (F/G,
// not Fadd9/G), a left-out 5th. A reading costing kMaxCost or more (a
// cluster read as a 13th over a stray bass, a maj7 over a stray bass) is
// no chord.
constexpr int kInversionCost = 20;
constexpr int kOutsideBassCost = 40;
// A plain triad over a bass outside it: a pedal (G/C), common enough to
// beat a sus or maj7sus reading of the same set (Cmaj7sus2), yet dearer
// than a 7th chord with its 7th in the bass (Dm7/C, not Dm/C).
constexpr int kPedalCost = 35;
constexpr int kOmittedFifthCost = 10;
constexpr int kMaxCost = 60;

} // namespace

std::optional<Chord> detectChord(const std::vector<int> &keys, const std::optional<SongKey> &key)
{
    if (keys.empty())
        return std::nullopt;
    const int lowestKey = *std::min_element(keys.begin(), keys.end());
    const int lowest = mod12(lowestKey);
    uint16_t set = 0;
    for (const int k : keys)
        set |= uint16_t(1u << mod12(k));
    std::vector<int> roots; // the set's pitch classes, the lowest key's first
    for (int i = 0; i < 12; i++) {
        if (set & (1u << mod12(lowest + i)))
            roots.push_back(mod12(lowest + i));
    }
    if (roots.size() < 2 || roots.size() > 7)
        return std::nullopt;

    Chord best;
    int bestCost = -1;
    if (roots.size() == 2) {
        // Only the power chord, root at the bottom.
        if (roots[1] != mod12(lowest + 7))
            return std::nullopt;
        best.root = lowest;
        best.quality.third = Third::None;
        bestCost = 0;
    } else {
        for (const int root : roots) {
            for (const DetectQuality &d : detectVocabulary()) {
                if (bestCost >= 0 && d.cost >= bestCost)
                    break; // sorted by cost: nothing cheaper follows
                const uint16_t tones = rotateMask(d.mask, root);
                const uint16_t noFifth =
                    d.omitFifth ? uint16_t(tones & ~(1u << mod12(root + 7))) : uint16_t(0);
                const uint16_t lowBit = uint16_t(1u << lowest);
                int cost = -1;
                int bass = -1;
                for (const bool omit : {false, true}) {
                    if (omit && !d.omitFifth)
                        break;
                    const uint16_t want = omit ? noFifth : tones;
                    const int extra = omit ? kOmittedFifthCost : 0;
                    int c = -1;
                    int b = -1;
                    if (want == set) {
                        const bool coreBass = rotateMask(d.core, root) & lowBit;
                        c = d.cost + extra +
                            (root == lowest ? 0
                             : coreBass     ? kInversionCost
                                            : kOutsideBassCost);
                        b = root == lowest ? -1 : lowest;
                    } else if (!(want & lowBit) && (want | lowBit) == set) {
                        c = d.cost + extra + (d.triad ? kPedalCost : kOutsideBassCost);
                        b = lowest;
                    }
                    if (c >= 0 && (cost < 0 || c < cost)) {
                        cost = c;
                        bass = b;
                    }
                }
                if (cost >= 0 && (bestCost < 0 || cost < bestCost)) {
                    bestCost = cost;
                    best = Chord();
                    best.root = root;
                    best.bass = bass;
                    best.quality = d.quality;
                }
            }
        }
    }
    if (bestCost < 0 || bestCost >= kMaxCost)
        return std::nullopt;
    best.rootName = spell(best.root, key);
    if (best.bass >= 0) {
        best.bassName = spell(best.bass, key);
        for (const SpelledNote &tone : toneNames(best, key)) {
            if (tone.pitchClass() == best.bass) {
                best.bassName = tone;
                break;
            }
        }
    }
    return best;
}

std::vector<int> voicing(const Chord &c, int maxNotes)
{
    std::vector<int> out;
    if (c.noChord)
        return out;
    maxNotes = std::clamp(maxNotes, 1, kMaxVoicingNotes);
    const bool hasBass = c.bass >= 0;
    // Each pitch class once, at its first (lowest) chord tone.
    std::vector<int> iv;
    for (const int semis : c.intervals()) {
        if (std::none_of(iv.begin(), iv.end(),
                         [&](int other) { return mod12(other) == mod12(semis); }))
            iv.push_back(semis);
    }
    // How readily a tone goes when the voicing is over budget: highest
    // first (voicing() in chord.h has the order).
    const auto shedRank = [&](int semis) {
        if (hasBass && mod12(c.root + semis) == c.bass)
            return 12; // the bass sounds it already
        switch (semis) {
        case 0:
            return hasBass ? 7 : 1;
        case 2:
        case 3:
        case 4:
        case 5:
            return 2; // 3rd or sus tone
        case 6:
        case 8:
            return 3; // altered 5th
        case 7:
            return c.quality.third == Third::None ? 3 : 10;
        case 9:
        case 10:
        case 11:
            return 4; // 6th or 7th
        case 14:
            return 8;
        case 17:
            return 9;
        case 21:
            return 6;
        default:
            return 5; // b9, #9, #11, b13
        }
    };
    while (int(iv.size()) + (hasBass ? 1 : 0) > maxNotes && !iv.empty()) {
        auto shed = iv.begin();
        for (auto it = iv.begin(); it != iv.end(); ++it) {
            const int rank = shedRank(*it);
            const int best = shedRank(*shed);
            if (rank > best || (rank == best && *it > *shed))
                shed = it;
        }
        iv.erase(shed);
    }
    if (hasBass)
        out.push_back(36 + c.bass);
    const int rootKey = 48 + c.root;
    int prev = rootKey;
    for (const int semis : iv) {
        if (semis == 0) {
            out.push_back(rootKey);
            continue;
        }
        const int pc = mod12(c.root + semis);
        int key = prev + 1;
        while (mod12(key) != pc)
            key++;
        out.push_back(key);
        prev = key;
    }
    return out;
}

} // namespace chord
