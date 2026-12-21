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
    return tonicName() + (minor ? QStringLiteral(" minor") : QStringLiteral(" major"));
}

QString SongKey::shortName() const
{
    return minor ? tonicName() + QLatin1Char('m') : tonicName();
}

std::array<int, 7> SongKey::scalePitchClasses() const
{
    static constexpr int kMajor[7] = {0, 2, 4, 5, 7, 9, 11};
    static constexpr int kMinor[7] = {0, 2, 3, 5, 7, 8, 10};
    const int *steps = minor ? kMinor : kMajor;
    std::array<int, 7> out{};
    for (int i = 0; i < 7; i++)
        out[size_t(i)] = (tonicPc() + steps[i]) % 12;
    return out;
}

QByteArray SongKey::metaPayload() const
{
    QByteArray out(2, '\0');
    out[0] = char(int8_t(sf));
    out[1] = char(minor ? 1 : 0);
    return out;
}

std::optional<SongKey> SongKey::fromMetaPayload(const QByteArray &payload)
{
    if (payload.size() != 2)
        return std::nullopt;
    const int sf = int8_t(payload[0]);
    const int mi = uint8_t(payload[1]);
    if (sf < -7 || sf > 7 || mi > 1)
        return std::nullopt;
    return SongKey{sf, mi == 1};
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
