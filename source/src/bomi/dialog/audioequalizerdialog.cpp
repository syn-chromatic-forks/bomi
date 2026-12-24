#include "audioequalizerdialog.hpp"
#include "audio/equalizerstate.hpp"
#include "dialog/mbox.hpp"
#include "widget/switchbutton.hpp"
#include <QInputDialog>
#include <QListWidget>
#include <QSlider>

static constexpr int Factor = 10;
static constexpr int KeyRole = Qt::UserRole;

using Eq = AudioEqualizer;

struct AudioEqualizerDialog::Data {
    AudioEqualizerDialog *p = nullptr;
    EqualizerState *state = nullptr;
    std::array<QSlider*, Eq::bands()> sliders;
    SwitchButton *enabled = nullptr, *autoGain = nullptr;
    QLabel *gain = nullptr;
    QListWidget *list = nullptr;
    QLabel *title = nullptr;
    QPushButton *save = nullptr, *revert = nullptr, *rename = nullptr, *remove = nullptr;
    QStringList shown; // user presets in the list
    bool filling = false;

    auto addHeader(const QString &text, bool divider) -> void
    {
        auto header = new QWidget;
        auto layout = new QVBoxLayout(header);
        layout->setContentsMargins(0, divider ? 8 : 2, 0, 2);
        layout->setSpacing(10);
        if (divider) {
            auto line = new QFrame;
            line->setFixedHeight(1);
            line->setStyleSheet(u"background: palette(mid);"_q);
            layout->addWidget(line);
        }
        // a widget, because the style draws items that can't be selected in light gray
        auto label = new QLabel("<b>"_a % text.toHtmlEscaped() % "</b>"_a);
        label->setForegroundRole(QPalette::Text);
        layout->addWidget(label);
        auto item = new QListWidgetItem(list);
        item->setFlags(Qt::NoItemFlags);
        // the rows' padding (see the style sheet) is taken off the widget's height, so add it here
        const int text_h = label->fontMetrics().height() + 4;
        label->setFixedHeight(text_h);
        item->setSizeHint({ 10, text_h + (divider ? 8 + 1 + 10 : 2) + 2 + 8 });
        list->setItemWidget(item, header);
    }
    auto addPreset(const QString &key) -> void
    {
        auto item = new QListWidgetItem(EqualizerState::name(key), list);
        item->setData(KeyRole, key);
    }
    // shows the state; does not change it
    auto refresh() -> void
    {
        filling = true;
        const auto names = state->userPresets();
        if (list->count() == 0 || shown != names) {
            shown = names;
            list->clear();
            addHeader(tr("My presets"), false);
            for (auto &name : names)
                addPreset(EqualizerState::userKey(name));
            if (names.isEmpty())
                (new QListWidgetItem(tr("  none yet"), list))->setFlags(Qt::NoItemFlags);
            addHeader(tr("Built-in"), true);
            for (int i = 0; i < Eq::MaxPreset; ++i)
                addPreset(EqualizerState::builtinKey(i));
        }
        const auto preset = state->preset();
        const bool modified = state->isModified(), user = EqualizerState::isUser(preset);
        QListWidgetItem *current = nullptr;
        for (int i = 0; i < list->count(); ++i) {
            auto item = list->item(i);
            const auto key = item->data(KeyRole).toString();
            if (key.isEmpty())
                continue;
            const bool selected = key == preset;
            const QString text = EqualizerState::name(key) % (selected && modified ? " *"_a : ""_a);
            if (item->text() != text)
                item->setText(text);
            if (selected)
                current = item;
        }
        if (list->currentItem() != current) {
            list->setCurrentItem(current);
            if (current)
                list->scrollToItem(current);
        }
        for (int i = 0; i < Eq::bands(); ++i)
            sliders[i]->setValue(qRound(state->current()[i] * Factor));
        enabled->setChecked(state->isEnabled());
        autoGain->setChecked(state->autoGain());
        const auto peak = state->current().peak();
        gain->setText(!state->autoGain() || peak < 0.05 ? QString()
                      : tr("Volume lowered by %1 dB").arg(peak, 0, 'f', 1));
        title->setText(preset.isEmpty() ? tr("Not saved") : modified ? tr("%1 (changed)").arg(EqualizerState::name(preset))
                                                                     : EqualizerState::name(preset));
        save->setEnabled(modified);
        revert->setEnabled(modified && !preset.isEmpty());
        rename->setEnabled(user);
        remove->setEnabled(user);
        filling = false;
    }
    // asks until the name is usable; empty when canceled
    auto askName(const QString &title, QString name, bool replace) -> QString
    {
        const auto old = name;
        for (;;) {
            bool ok = false;
            name = QInputDialog::getText(p, title, tr("Name"), QLineEdit::Normal, name, &ok).trimmed();
            if (!ok)
                return QString();
            if (name.isEmpty())
                continue;
            if (name == old || !state->userPresets().contains(name))
                return name;
            if (!replace)
                MBox::warn(p, title, tr("There is already a preset with this name."), {BBox::Ok});
            else if (MBox::ask(p, title, tr("Replace the preset \"%1\"?").arg(name), {BBox::Yes, BBox::No}, BBox::No) == BBox::Yes)
                return name;
        }
    }
    auto create() -> bool
    {
        QString name = tr("My preset");
        for (int i = 2; state->userPresets().contains(name); ++i)
            name = tr("My preset %1").arg(i);
        name = askName(tr("New preset"), name, true);
        if (!name.isEmpty())
            state->save(name);
        return !name.isEmpty();
    }
    // built-in presets can't be changed, so saving one makes a new preset
    auto saveCurrent() -> bool
    {
        const auto preset = state->preset();
        if (!EqualizerState::isUser(preset))
            return create();
        state->save(EqualizerState::name(preset));
        return true;
    }
    auto select(const QString &key) -> void
    {
        if (key.isEmpty() || key == state->preset())
            return;
        if (state->isModified()) {
            const auto answer = MBox::ask(p, tr("Audio Equalizer"), tr("Save your changes to the equalizer?"),
                                          {BBox::Save, BBox::Discard, BBox::Cancel}, BBox::Save);
            if (answer != BBox::Discard && (answer != BBox::Save || !saveCurrent())) {
                refresh(); // stay with the old one
                return;
            }
        }
        state->select(key);
        refresh();
    }
};

AudioEqualizerDialog::AudioEqualizerDialog(EqualizerState *state, QWidget *parent)
    : QDialog(parent), d(new Data)
{
    d->p = this;
    d->state = state;

    auto vbox = new QVBoxLayout(this);
    auto top = new QHBoxLayout;
    d->enabled = new SwitchButton(tr("Equalizer on"));
    d->enabled->setToolTip(tr("Switch off to hear the original sound. Your settings stay as they are."));
    d->title = new QLabel;
    d->title->setAlignment(Qt::AlignCenter);
    d->revert = new QPushButton(tr("Undo changes"));
    d->revert->setToolTip(tr("Back to the preset as it was saved"));
    d->save = new QPushButton(tr("Save"));
    top->addWidget(d->enabled);
    top->addWidget(d->title, 1);
    top->addWidget(d->revert);
    top->addWidget(d->save);
    vbox->addLayout(top);

    auto body = new QHBoxLayout;
    auto left = new QVBoxLayout;
    d->list = new QListWidget;
    d->list->setMinimumWidth(fontMetrics().averageCharWidth() * 32);
    // the style's own selection is hardly visible while the sliders have the focus
    d->list->setStyleSheet(u"QListWidget::item { padding: 2px 4px; }"
                            "QListWidget::item:selected { background: #d9772e; color: white; }"_q);
    auto add = new QPushButton(tr("New..."));
    add->setToolTip(tr("Save the current sliders as a new preset"));
    d->rename = new QPushButton(tr("Rename..."));
    d->remove = new QPushButton(tr("Delete"));
    auto buttons = new QHBoxLayout;
    for (auto button : { add, d->rename, d->remove }) {
        button->setMinimumWidth(button->fontMetrics().horizontalAdvance(button->text()) + 24);
        buttons->addWidget(button);
    }
    for (auto button : { add, d->rename, d->remove, d->save, d->revert })
        button->setAutoDefault(false); // Enter must not save or delete
    left->addWidget(d->list);
    left->addLayout(buttons);
    body->addLayout(left, 1);
    body->addSpacing(8);

    auto font = this->font();
    font.setPointSizeF(font.pointSizeF()*0.8);
    const int w = QFontMetrics(font).horizontalAdvance(u"+20.0dB"_q) + 2;
    for (int i = 0; i < Eq::bands(); ++i) {
        auto s = d->sliders[i] = new QSlider(Qt::Vertical);
        s->setRange(Eq::min() * Factor, Eq::max() * Factor);
        s->setFixedWidth(w);
        s->setMinimumHeight(300);
        const auto f = Eq::freqeuncy(i);
        const QString fq = f < 999.9 ? QString(QString::number(f) % "Hz"_a)
                                     : QString(QString::number(f/1000.0) % "kHz"_a);
        auto label = new QLabel(fq);
        label->setFont(font);
        label->setAlignment(Qt::AlignCenter);
        auto dB = new QLabel("0.0dB"_a);
        dB->setFont(font);
        dB->setAlignment(Qt::AlignCenter);
        auto column = new QVBoxLayout;
        column->addWidget(label);
        column->addWidget(s);
        column->addWidget(dB);
        body->addLayout(column);
        connect(s, &QSlider::valueChanged, this, [=] () {
            const auto v = s->value()/(double)Factor;
            dB->setText((v > 0 ? "+"_a : ""_a) % QString::number(v, 'f', 1) % "dB"_a);
            if (!d->filling)
                d->state->setGain(i, v);
        });
    }
    vbox->addLayout(body);

    auto bottom = new QHBoxLayout;
    d->autoGain = new SwitchButton(tr("Prevent clipping"));
    d->autoGain->setToolTip(tr("Lowers the volume by as much as the equalizer boosts the sound."));
    d->gain = new QLabel;
    bottom->addWidget(d->autoGain);
    bottom->addSpacing(12);
    bottom->addWidget(d->gain, 1);
    vbox->addLayout(bottom);
    connect(d->autoGain, &QAbstractButton::toggled, this, [=] (bool on) { if (!d->filling) state->setAutoGain(on); });

    connect(d->enabled, &QAbstractButton::toggled, this, [=] (bool on) { if (!d->filling) state->setEnabled(on); });
    connect(d->list, &QListWidget::currentItemChanged, this, [=] (QListWidgetItem *item) {
        if (d->filling || !item)
            return;
        // the list is still busy with the click; a question has to wait until it is done
        const auto key = item->data(KeyRole).toString();
        QTimer::singleShot(0, this, [=] () { d->select(key); });
    });
    connect(d->save, &QPushButton::clicked, this, [=] () { d->saveCurrent(); });
    connect(d->revert, &QPushButton::clicked, this, [=] () { state->revert(); });
    connect(add, &QPushButton::clicked, this, [=] () { d->create(); });
    connect(d->rename, &QPushButton::clicked, this, [=] () {
        const auto from = EqualizerState::name(state->preset());
        const auto to = d->askName(tr("Rename preset"), from, false);
        if (!to.isEmpty())
            state->rename(from, to);
    });
    connect(d->remove, &QPushButton::clicked, this, [=] () {
        const auto name = EqualizerState::name(state->preset());
        if (MBox::ask(this, tr("Delete preset"), tr("Delete the preset \"%1\"?").arg(name),
                      {BBox::Yes, BBox::No}, BBox::No) == BBox::Yes)
            state->remove(name);
    });
    connect(state, &EqualizerState::changed, this, [=] () { d->refresh(); });
    d->refresh();

    _SetWindowTitle(this, tr("Audio Equalizer"));
}

AudioEqualizerDialog::~AudioEqualizerDialog()
{
    delete d;
}
