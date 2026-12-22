#pragma once

#include <QDialog>

#include "core/songkey.h"
#include "project/decompproject.h"

#include <optional>

class QCheckBox;
class QComboBox;
class QSpinBox;

// Song Settings (SPEC.md §6.1): the song's mid2agb flags from its midi.cfg
// line, presented as friendly controls. Committed via SongDocument::setCfg so
// the change is undoable; written back only to the song's midi.cfg line.
class SongSettingsDialog : public QDialog
{
    Q_OBJECT

  public:
    // voicegroupArgs: the project's -G choices (SongRegistry::voicegroupArgs);
    // the combo stays editable so unknown/new symbols still work.
    SongSettingsDialog(const SongCfg &cfg, const QString &songLabel,
                       const QStringList &voicegroupArgs, QWidget *parent = nullptr);

    // The edited settings; rawFlags are carried over untouched (save
    // reconciles them with these values).
    SongCfg cfg() const;

    // The Key row (docs/markers/PLAN.md M16): the song's key at tick 0 (a
    // Key Signature meta in the .mid, not a midi.cfg flag), None or one of
    // the 30 signatures, plus a mode list beside it holding the chosen
    // key's quality's modes (refilled, back to the default, when the
    // quality changes; disabled for None). Disabled when !editable (a
    // locked song). The caller writes songKey() back (SongDocument::setKey
    // / deleteKey at 0) when it differs from what it set.
    void setSongKey(std::optional<SongKey> key, bool editable);
    std::optional<SongKey> songKey() const;

  private:
    void fillKeyModes();

    SongCfg m_original;
    QStringList m_voicegroupArgs;
    QComboBox *m_voicegroup;
    QComboBox *m_key;
    QComboBox *m_keyMode;
    int m_keyModesFor = -1; // the quality m_keyMode lists: -1 none, 0 major, 1 minor
    bool m_keyEditable = true;
    QSpinBox *m_volume;
    QSpinBox *m_reverb;
    QSpinBox *m_priority;
    QCheckBox *m_exactGate;
    QCheckBox *m_extendedClocks;
    QCheckBox *m_noCompression;
};
