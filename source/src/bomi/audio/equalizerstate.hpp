#ifndef EQUALIZERSTATE_HPP
#define EQUALIZERSTATE_HPP

#include "audio/audioequalizer.hpp"

// The equalizer's presets, bypass switch and unsaved changes. Saved in <config>/equalizer.json.
// The gains that are playing belong to MrlState::audio_equalizer, which may be remembered per file.
class EqualizerState : public QObject {
    Q_OBJECT
public:
    EqualizerState(QObject *parent = nullptr);
    ~EqualizerState();
    // A preset's key: "builtin:<number>" or "user:<name>". Empty: gains that no preset has.
    static auto builtinKey(int preset) -> QString;
    static auto userKey(const QString &name) -> QString;
    static auto isUser(const QString &key) -> bool;
    static auto name(const QString &key) -> QString;

    auto current() const -> const AudioEqualizer&;
    auto preset() const -> QString;
    auto isModified() const -> bool;
    auto isEnabled() const -> bool;
    auto gains(const QString &key) const -> AudioEqualizer;
    auto userPresets() const -> QStringList;    // names, sorted

    auto setEnabled(bool on) -> void;
    auto autoGain() const -> bool;              // lower the volume so that boosts can't clip
    auto setAutoGain(bool on) -> void;
    auto setGain(int band, double dB) -> void;
    auto select(const QString &key) -> void;
    auto revert() -> void;                      // back to the preset as it was saved
    auto save(const QString &name) -> void;     // creates or replaces, and selects it
    auto rename(const QString &from, const QString &to) -> void;
    auto remove(const QString &name) -> void;
    auto sync(const AudioEqualizer &eq) -> void; // the player changed the gains (another file)
signals:
    void enabledChanged(bool on);
    void autoGainChanged(bool on);
    void gainsChanged();                        // changed here: has to be sent to the player
    void changed();                             // anything the window shows
private:
    struct Data;
    Data *d;
};

#endif // EQUALIZERSTATE_HPP
