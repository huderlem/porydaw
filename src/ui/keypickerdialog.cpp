#include "keypickerdialog.h"

#include <QButtonGroup>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QRadioButton>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <algorithm>
#include <cstdlib>

KeyPickerDialog::KeyPickerDialog(const QString &title, const SongKey &initial, QWidget *parent)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("keyPickerDialog")); // harnesses find it by name
    setWindowTitle(title);

    auto *form = new QFormLayout;
    m_tonic = new QComboBox(this);
    m_tonic->setObjectName(QStringLiteral("keyTonic"));
    form->addRow(tr("&Tonic:"), m_tonic);

    m_major = new QRadioButton(tr("&Major"), this);
    m_major->setObjectName(QStringLiteral("keyMajor"));
    m_minor = new QRadioButton(tr("M&inor"), this);
    m_minor->setObjectName(QStringLiteral("keyMinor"));
    auto *group = new QButtonGroup(this);
    group->addButton(m_major);
    group->addButton(m_minor);
    auto *modes = new QHBoxLayout;
    modes->addWidget(m_major);
    modes->addWidget(m_minor);
    modes->addStretch(1);
    form->addRow(tr("Mode:"), modes);

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(form);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    setKey(initial);
    connect(m_minor, &QRadioButton::toggled, this, [this] { modeChanged(); });
}

QString KeyPickerDialog::signatureText(const SongKey &key)
{
    if (key.sf == 0)
        return tr("%1 (no sharps or flats)").arg(key.tonicName());
    const int n = std::abs(key.sf);
    if (key.sf > 0)
        return n == 1 ? tr("%1 (1 sharp)").arg(key.tonicName())
                      : tr("%1 (%2 sharps)").arg(key.tonicName()).arg(n);
    return n == 1 ? tr("%1 (1 flat)").arg(key.tonicName())
                  : tr("%1 (%2 flats)").arg(key.tonicName()).arg(n);
}

void KeyPickerDialog::fillTonics(bool minor)
{
    const QSignalBlocker block(m_tonic);
    m_tonic->clear();
    for (const SongKey &key : SongKey::all(minor))
        m_tonic->addItem(signatureText(key), key.sf);
    m_listMinor = minor;
}

SongKey KeyPickerDialog::key() const
{
    return SongKey{m_tonic->currentData().toInt(), m_listMinor};
}

void KeyPickerDialog::setKey(const SongKey &key)
{
    {
        const QSignalBlocker blockMajor(m_major);
        const QSignalBlocker blockMinor(m_minor);
        (key.minor ? m_minor : m_major)->setChecked(true);
    }
    fillTonics(key.minor);
    m_tonic->setCurrentIndex(std::max(0, m_tonic->findData(key.sf)));
}

void KeyPickerDialog::modeChanged()
{
    const bool minor = m_minor->isChecked();
    if (minor == m_listMinor)
        return;
    // Same tonic in the other mode; where it has two spellings, the one on
    // the old key's side (flats stay flats).
    const SongKey old = key();
    const std::vector<SongKey> same = SongKey::forTonic(old.tonicPc(), minor);
    SongKey next = same.front();
    for (const SongKey &candidate : same) {
        if ((candidate.sf < 0) == (old.sf < 0))
            next = candidate;
    }
    fillTonics(minor);
    m_tonic->setCurrentIndex(std::max(0, m_tonic->findData(next.sf)));
}
