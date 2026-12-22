#pragma once

#include <QDialog>
#include <QString>

#include "core/songkey.h"

class QComboBox;
class QRadioButton;

// The key picker (docs/markers/PLAN.md M16): a tonic, a quality (Major /
// Minor) and a mode, OK / Cancel. The tonic list holds the quality's 15
// signatures by pitch class, each spelled as its signature spells it, so an
// enharmonic pair offers both (F# major and Gb major). The mode list holds
// the quality's modes, the default first (Ionian; Aeolian for minor).
// Switching the quality keeps the tonic's pitch class (and its sharp or flat
// side where the quality has both) and resets the mode to the default.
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
    // "Ionian (major)", "Aeolian (natural minor)", "Lydian", ...: a mode
    // list entry, shared with Song Settings' mode list.
    static QString modeText(KeyMode mode, bool minor);

  private:
    void fillTonics(bool minor);
    void fillModes(bool minor);
    void qualityChanged();

    QComboBox *m_tonic = nullptr;
    QComboBox *m_mode = nullptr;
    QRadioButton *m_major = nullptr;
    QRadioButton *m_minor = nullptr;
    bool m_listMinor = false; // the quality m_tonic's and m_mode's entries are for
};
