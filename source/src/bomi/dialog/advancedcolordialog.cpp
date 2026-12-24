#include "advancedcolordialog.hpp"
#include "player/playengine.hpp"
#include "player/mrlstate.hpp"
#include "video/colorgrade.hpp"
#include "widget/switchbutton.hpp"
#include <QTabWidget>
#include <QSlider>
#include <QSettings>
#include <QPushButton>

struct AdvancedColorDialog::Data {
    PlayEngine *engine = nullptr;
    QMap<QString, QSlider*> sliders;
    SwitchButton *enabled = nullptr;
    VideoColor::Array<QSlider*> basic; // MrlState::video_color, also in the menu
    bool filling = false;
    QString iniPath;
};

AdvancedColorDialog::AdvancedColorDialog(PlayEngine *engine, QWidget *parent)
    : QDialog(parent), d(new Data)
{
    d->engine = engine;
    d->iniPath = _WritablePath(Location::Config) % "/advanced-color.ini"_a;
    const QString old = QCoreApplication::applicationDirPath() % "/advanced-color.ini"_a; // until 2.0
    if (!QFile::exists(d->iniPath))
        QFile::rename(old, d->iniPath);
    setWindowTitle(tr("Color Editor"));
    QSettings ini(d->iniPath, QSettings::IniFormat);
    auto tabs = new QTabWidget;
    QMap<QString, QFormLayout*> forms;
    auto addSlider = [=] (QFormLayout *form, const QString &label, int min, int max, int x) {
        auto slider = new QSlider(Qt::Horizontal);
        slider->setRange(min, max);
        slider->setValue(x);
        slider->setMinimumWidth(260);
        auto value = new QLabel(QString::number(x));
        value->setMinimumWidth(32);
        auto row = new QHBoxLayout;
        row->addWidget(slider);
        row->addWidget(value);
        form->addRow(label, row);
        connect(slider, &QSlider::valueChanged, value, [=] (int x) { value->setNum(x); });
        return slider;
    };
    auto basic = new QWidget;
    auto basicForm = new QFormLayout(basic);
    tabs->addTab(basic, tr("Basic"));
    const auto now = engine->params()->video_color();
    VideoColor::for_type([&] (VideoColor::Type type) {
        auto slider = d->basic[type] = addSlider(basicForm, VideoColor::description(type), -100, 100, now[type]);
        connect(slider, &QSlider::valueChanged, this, [=] (int x) {
            if (d->filling)
                return;
            auto color = d->engine->params()->video_color();
            color.set(type, x);
            d->engine->setVideoEqualizer(color);
        });
    });
    // changed with the menu, a shortcut or by another file
    connect(engine->params(), &MrlState::video_color_changed, this, [=] (const VideoColor &color) {
        d->filling = true;
        VideoColor::for_type([=] (VideoColor::Type type) { d->basic[type]->setValue(color[type]); });
        d->filling = false;
    });
    for (auto &s : colorControls()) {
        const auto tab = _L(s.tab);
        if (!forms.contains(tab)) {
            auto w = new QWidget;
            forms[tab] = new QFormLayout(w);
            tabs->addTab(w, tr(s.tab));
        }
        auto slider = addSlider(forms[tab], tr(s.label), s.min, s.max, ini.value(_L(s.key), s.def).toInt());
        d->sliders[_L(s.key)] = slider;
        connect(slider, &QSlider::valueChanged, this, [=] () { apply(); });
    }
    d->enabled = new SwitchButton(tr("Color adjustments on"));
    d->enabled->setToolTip(tr("Switch off to see the original colors. Your settings stay as they are."));
    d->enabled->setChecked(true);
    connect(d->enabled, &QAbstractButton::toggled, this, [=] () { apply(); });
    auto reset = new QPushButton(tr("Reset all"));
    connect(reset, &QPushButton::clicked, this, [=] () {
        for (auto &s : colorControls()) d->sliders[_L(s.key)]->setValue(s.def);
        d->engine->setVideoEqualizer(VideoColor());
    });
    auto close = new QPushButton(tr("Close"));
    connect(close, &QPushButton::clicked, this, &QDialog::hide);
    auto bar = new QHBoxLayout;
    bar->addWidget(reset);
    bar->addStretch();
    bar->addWidget(close);
    auto vbox = new QVBoxLayout(this);
    vbox->addWidget(d->enabled);
    vbox->addWidget(tabs);
    vbox->addLayout(bar);
    apply();
}

AdvancedColorDialog::~AdvancedColorDialog() { delete d; }

auto AdvancedColorDialog::apply() -> void
{
    QSettings ini(d->iniPath, QSettings::IniFormat);
    ColorValues values;
    for (auto &s : colorControls()) {
        const int x = d->sliders[_L(s.key)]->value();
        ini.setValue(_L(s.key), x);
        values[_L(s.key)] = x;
    }
    const auto shaders = makeColorShaders(values);
    d->engine->setAdvancedColor(shaders.main, shaders.scaled, shaders.deband, !d->enabled->isChecked());
}
