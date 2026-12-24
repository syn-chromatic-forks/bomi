#include "equalizerstate.hpp"
#include "misc/log.hpp"
#include <QSaveFile>

DECLARE_LOG_CONTEXT(Equalizer)

// the sliders have steps of 0.1 dB
static auto same(const AudioEqualizer &a, const AudioEqualizer &b) -> bool
{
    for (int i = 0; i < a.size(); ++i) {
        if (qRound(a[i] * 10) != qRound(b[i] * 10))
            return false;
    }
    return true;
}

struct EqualizerState::Data {
    QString path, preset = builtinKey(AudioEqualizer::Flat);
    AudioEqualizer eq;
    QMap<QString, AudioEqualizer> user;
    bool enabled = true, autoGain = true;
    QTimer saver; // dragging a slider changes the gains many times a second

    auto gains(const QString &key, AudioEqualizer *eq) const -> bool
    {
        if (isUser(key)) {
            const auto it = user.find(key.mid(5));
            if (it == user.end())
                return false;
            *eq = *it;
            return true;
        }
        bool ok = false;
        const int i = key.mid(8).toInt(&ok);
        if (!key.startsWith("builtin:"_a) || !ok || i < 0 || i >= AudioEqualizer::MaxPreset)
            return false;
        *eq = AudioEqualizer(static_cast<AudioEqualizer::Preset>(i));
        return true;
    }
    auto find(const AudioEqualizer &eq) const -> QString
    {
        for (auto it = user.begin(); it != user.end(); ++it)
            if (same(*it, eq))
                return userKey(it.key());
        for (int i = 0; i < AudioEqualizer::MaxPreset; ++i)
            if (same(AudioEqualizer(static_cast<AudioEqualizer::Preset>(i)), eq))
                return builtinKey(i);
        return QString();
    }
    auto load() -> void
    {
        QFile file(path);
        if (!file.open(QFile::ReadOnly))
            return;
        QJsonParseError error;
        const auto json = QJsonDocument::fromJson(file.readAll(), &error).object();
        if (error.error != QJsonParseError::NoError) {
            _Error("Could not read %%: %%", path, error.errorString());
            file.close();
            // keep the damaged file, it may be possible to repair it by hand
            QFile::remove(path % ".damaged"_a);
            QFile::rename(path, path % ".damaged"_a);
            return;
        }
        for (auto value : json[u"presets"_q].toArray()) {
            const auto one = value.toObject();
            const auto name = one[u"name"_q].toString().trimmed();
            AudioEqualizer eq;
            if (!name.isEmpty() && eq.setFromJson(one))
                user[name] = eq;
        }
        enabled = json[u"enabled"_q].toBool(true);
        autoGain = json[u"auto_gain"_q].toBool(true);
        eq.setFromJson(json[u"current"_q].toObject());
        preset = json[u"preset"_q].toString();
        AudioEqualizer unused;
        if (!gains(preset, &unused))
            preset = find(eq);
    }
    auto save() -> void
    {
        saver.stop();
        QJsonArray presets;
        for (auto it = user.begin(); it != user.end(); ++it) {
            auto one = it->toJson();
            one[u"name"_q] = it.key();
            presets.push_back(one);
        }
        QJsonObject json;
        json[u"enabled"_q] = enabled;
        json[u"auto_gain"_q] = autoGain;
        json[u"preset"_q] = preset;
        json[u"current"_q] = eq.toJson();
        json[u"presets"_q] = presets;
        QSaveFile file(path); // replaces the old file only when everything is written
        if (!file.open(QFile::WriteOnly) || file.write(QJsonDocument(json).toJson()) < 0 || !file.commit())
            _Error("Could not write %%: %%", path, file.errorString());
    }
};

EqualizerState::EqualizerState(QObject *parent)
    : QObject(parent), d(new Data)
{
    d->path = _WritablePath(Location::Config) % "/equalizer.json"_a;
    d->load();
    d->saver.setSingleShot(true);
    d->saver.setInterval(1000);
    connect(&d->saver, &QTimer::timeout, this, [=] () { d->save(); });
}

EqualizerState::~EqualizerState()
{
    if (d->saver.isActive())
        d->save();
    delete d;
}

auto EqualizerState::builtinKey(int preset) -> QString { return "builtin:"_a % QString::number(preset); }
auto EqualizerState::userKey(const QString &name) -> QString { return "user:"_a % name; }
auto EqualizerState::isUser(const QString &key) -> bool { return key.startsWith("user:"_a); }

auto EqualizerState::name(const QString &key) -> QString
{
    if (isUser(key))
        return key.mid(5);
    return AudioEqualizer::name(static_cast<AudioEqualizer::Preset>(key.isEmpty() ? -1 : key.mid(8).toInt()));
}

auto EqualizerState::current() const -> const AudioEqualizer& { return d->eq; }
auto EqualizerState::preset() const -> QString { return d->preset; }
auto EqualizerState::isEnabled() const -> bool { return d->enabled; }
auto EqualizerState::userPresets() const -> QStringList { return d->user.keys(); }

auto EqualizerState::gains(const QString &key) const -> AudioEqualizer
{
    AudioEqualizer eq;
    d->gains(key, &eq);
    return eq;
}

auto EqualizerState::isModified() const -> bool
{
    AudioEqualizer eq;
    return !d->gains(d->preset, &eq) || !same(eq, d->eq);
}

auto EqualizerState::setEnabled(bool on) -> void
{
    if (!_Change(d->enabled, on))
        return;
    d->saver.start();
    emit enabledChanged(on);
    emit changed();
}

auto EqualizerState::autoGain() const -> bool { return d->autoGain; }

auto EqualizerState::setAutoGain(bool on) -> void
{
    if (!_Change(d->autoGain, on))
        return;
    d->saver.start();
    emit autoGainChanged(on);
    emit changed();
}

auto EqualizerState::setGain(int band, double dB) -> void
{
    if (!_Change(d->eq[band], dB))
        return;
    d->saver.start();
    emit gainsChanged();
    emit changed();
}

auto EqualizerState::select(const QString &key) -> void
{
    AudioEqualizer eq;
    if (!d->gains(key, &eq))
        return;
    d->preset = key;
    d->eq = eq;
    d->saver.start();
    emit gainsChanged();
    emit changed();
}

auto EqualizerState::revert() -> void { select(d->preset); }

auto EqualizerState::save(const QString &name) -> void
{
    d->user[name] = d->eq;
    d->preset = userKey(name);
    d->save();
    emit changed();
}

auto EqualizerState::rename(const QString &from, const QString &to) -> void
{
    if (from == to || !d->user.contains(from))
        return;
    d->user[to] = d->user.take(from);
    if (d->preset == userKey(from))
        d->preset = userKey(to);
    d->save();
    emit changed();
}

auto EqualizerState::remove(const QString &name) -> void
{
    if (!d->user.remove(name))
        return;
    if (d->preset == userKey(name))
        select(builtinKey(AudioEqualizer::Flat));
    d->save();
    emit changed();
}

auto EqualizerState::sync(const AudioEqualizer &eq) -> void
{
    if (same(d->eq, eq))
        return;
    d->eq = eq;
    d->preset = d->find(eq);
    d->saver.start();
    emit changed();
}
