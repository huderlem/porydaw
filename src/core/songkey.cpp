#include "songkey.h"

#include <cstdint>
#include <cstdlib>

namespace {

// Position on the line of fifths (C = 0, G = 1, F = -1, ...) of the tonic:
// a major key's tonic sits sf fifths from C, its relative minor three
// fifths further sharp.
int tonicFifths(const SongKey &key)
{
    return key.sf + (key.minor ? 3 : 0);
}

int floorDiv(int a, int b)
{
    return a >= 0 ? a / b : -((-a + b - 1) / b);
}

} // namespace

int SongKey::tonicPc() const
{
    return ((tonicFifths(*this) * 7) % 12 + 12) % 12;
}

QString SongKey::tonicName() const
{
    // F C G D A E B, then the same letters with one more sharp (or, going
    // down, one more flat) every seven fifths.
    static const char kLetters[] = "FCGDAEB";
    const int p = tonicFifths(*this) + 1; // F = 0
    const int accidentals = floorDiv(p, 7);
    QString out{QLatin1Char(kLetters[((p % 7) + 7) % 7])};
    for (int i = 0; i < std::abs(accidentals); i++)
        out += QLatin1Char(accidentals > 0 ? '#' : 'b');
    return out;
}

QString SongKey::name() const
{
    if (mode != KeyMode::Natural)
        return tonicName() + QLatin1Char(' ') + modeName(mode, minor);
    return tonicName() + (minor ? QStringLiteral(" minor") : QStringLiteral(" major"));
}

QString SongKey::shortName() const
{
    const QString base = minor ? tonicName() + QLatin1Char('m') : tonicName();
    if (mode == KeyMode::Natural)
        return base;
    return base + QLatin1Char(' ') + modeAbbreviation(mode, minor);
}

bool SongKey::modeFits(KeyMode mode, bool minor)
{
    switch (mode) {
    case KeyMode::Natural:
        return true;
    case KeyMode::Lydian:
    case KeyMode::Mixolydian:
        return !minor;
    case KeyMode::Dorian:
    case KeyMode::Phrygian:
    case KeyMode::Locrian:
        return minor;
    }
    return false;
}

std::vector<KeyMode> SongKey::modesFor(bool minor)
{
    if (minor)
        return {KeyMode::Natural, KeyMode::Dorian, KeyMode::Phrygian, KeyMode::Locrian};
    return {KeyMode::Natural, KeyMode::Lydian, KeyMode::Mixolydian};
}

QString SongKey::modeName(KeyMode mode, bool minor)
{
    switch (mode) {
    case KeyMode::Natural:
        return minor ? QStringLiteral("Aeolian") : QStringLiteral("Ionian");
    case KeyMode::Lydian:
        return QStringLiteral("Lydian");
    case KeyMode::Mixolydian:
        return QStringLiteral("Mixolydian");
    case KeyMode::Dorian:
        return QStringLiteral("Dorian");
    case KeyMode::Phrygian:
        return QStringLiteral("Phrygian");
    case KeyMode::Locrian:
        return QStringLiteral("Locrian");
    }
    return QString();
}

QString SongKey::modeAbbreviation(KeyMode mode, bool minor)
{
    return modeName(mode, minor).left(3);
}

std::array<int, 7> SongKey::scalePitchClasses() const
{
    static constexpr int kMajor[7] = {0, 2, 4, 5, 7, 9, 11};
    static constexpr int kMinor[7] = {0, 2, 3, 5, 7, 8, 10};
    static constexpr int kLydian[7] = {0, 2, 4, 6, 7, 9, 11};
    static constexpr int kMixolydian[7] = {0, 2, 4, 5, 7, 9, 10};
    static constexpr int kDorian[7] = {0, 2, 3, 5, 7, 9, 10};
    static constexpr int kPhrygian[7] = {0, 1, 3, 5, 7, 8, 10};
    static constexpr int kLocrian[7] = {0, 1, 3, 5, 6, 8, 10};
    const int *steps = minor ? kMinor : kMajor;
    switch (mode) {
    case KeyMode::Natural:
        break;
    case KeyMode::Lydian:
        steps = kLydian;
        break;
    case KeyMode::Mixolydian:
        steps = kMixolydian;
        break;
    case KeyMode::Dorian:
        steps = kDorian;
        break;
    case KeyMode::Phrygian:
        steps = kPhrygian;
        break;
    case KeyMode::Locrian:
        steps = kLocrian;
        break;
    }
    std::array<int, 7> out{};
    for (int i = 0; i < 7; i++)
        out[size_t(i)] = (tonicPc() + steps[i]) % 12;
    return out;
}

QByteArray SongKey::metaPayload() const
{
    QByteArray out(mode == KeyMode::Natural ? 2 : 3, '\0');
    out[0] = char(int8_t(sf));
    out[1] = char(minor ? 1 : 0);
    if (mode != KeyMode::Natural)
        out[2] = char(int(mode));
    return out;
}

std::optional<SongKey> SongKey::fromMetaPayload(const QByteArray &payload)
{
    if (payload.size() != 2 && payload.size() != 3)
        return std::nullopt;
    const int sf = int8_t(payload[0]);
    const int mi = uint8_t(payload[1]);
    if (sf < -7 || sf > 7 || mi > 1)
        return std::nullopt;
    // The third byte is a non-default mode that fits the quality. Mode 0
    // there is malformed too: every key has exactly one payload.
    const int mode = payload.size() == 3 ? uint8_t(payload[2]) : 0;
    if ((payload.size() == 3 && mode == 0) || mode > int(KeyMode::Locrian) ||
        !modeFits(KeyMode(mode), mi == 1))
        return std::nullopt;
    return SongKey{sf, mi == 1, KeyMode(mode)};
}

std::vector<SongKey> SongKey::forTonic(int pc, bool minor)
{
    std::vector<SongKey> out;
    for (int sf = 7; sf >= -7; sf--) {
        const SongKey key{sf, minor};
        if (key.tonicPc() == ((pc % 12) + 12) % 12)
            out.push_back(key);
    }
    return out;
}

std::vector<SongKey> SongKey::all(bool minor)
{
    std::vector<SongKey> out;
    for (int pc = 0; pc < 12; pc++) {
        for (const SongKey &key : forTonic(pc, minor))
            out.push_back(key);
    }
    return out;
}
