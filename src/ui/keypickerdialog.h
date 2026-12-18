#pragma once

#include <QDialog>
#include <QString>

#include "core/songkey.h"

class QComboBox;
class QRadioButton;

// The key picker (docs/markers/PLAN.md M16): a tonic and Major / Minor,
// OK / Cancel. The tonic list holds the mode's 15 signatures by pitch
// class, each spelled as its signature spells it, so an enharmonic pair
// offers both (F# major and Gb major). Switching the mode keeps the tonic's
// pitch class (and its sharp or flat side where the mode has both).
class KeyPickerDialog : public QDialog
{
    Q_OBJECT

  public:
    KeyPickerDialog(const QString &title, const SongKey &initial, QWidget *parent = nullptr);

    SongKey key() const;
    void setKey(const SongKey &key);

    // "F# (6 sharps)", "C (no sharps or flats)", "Bb (2 flats)": a tonic
    // list entry. Song Settings' key list shares the wording.
    static QString signatureText(const SongKey &key);

  private:
    void fillTonics(bool minor);
    void modeChanged();

    QComboBox *m_tonic = nullptr;
    QRadioButton *m_major = nullptr;
    QRadioButton *m_minor = nullptr;
    bool m_listMinor = false; // the mode m_tonic's entries are for
};
