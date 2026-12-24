#include "advancedcolordialog.hpp"
#include "player/playengine.hpp"
#include "player/mrlstate.hpp"
#include "widget/switchbutton.hpp"
#include <QTabWidget>
#include <QSlider>
#include <QSettings>
#include <QPushButton>

namespace {
struct Spec { const char *key, *tab, *label; int min, max, def; };
// value / 100 is used in the shader unless noted
const Spec s_specs[] = {
    {"exposure",   "Tone",    QT_TR_NOOP("Exposure"),          -200, 200, 0},
    {"shadows",    "Tone",    QT_TR_NOOP("Shadows"),           -100, 100, 0},
    {"highlights", "Tone",    QT_TR_NOOP("Highlights"),        -100, 100, 0},
    {"blacks",     "Tone",    QT_TR_NOOP("Blacks"),            -100, 100, 0},
    {"whites",     "Tone",    QT_TR_NOOP("Whites"),            -100, 100, 0},
    {"gamma",      "Tone",    QT_TR_NOOP("Gamma"),             -100, 100, 0},
    {"temp",       "Color",  QT_TR_NOOP("Temperature"),       -100, 100, 0},
    {"tint",       "Color",  QT_TR_NOOP("Tint"),              -100, 100, 0},
    {"vibrance",   "Color",  QT_TR_NOOP("Vibrance"),          -100, 100, 0},
    {"shtint",     "Color",  QT_TR_NOOP("Shadows cool/warm"), -100, 100, 0},
    {"hltint",     "Color",  QT_TR_NOOP("Highlights cool/warm"), -100, 100, 0},
    {"sharp",      "Detail",  QT_TR_NOOP("Sharpness"),            0, 100, 0},
    {"edges",      "Detail",  QT_TR_NOOP("Edge definition"),      0, 100, 0},
    {"clarity",    "Detail",  QT_TR_NOOP("Clarity"),           -100, 100, 0},
    {"deband",     "Detail",  QT_TR_NOOP("Deband (0 = off)"),     0,   4, 0},
    {"vignette",   "Effects", QT_TR_NOOP("Vignette"),             0, 100, 0},
    {"grain",      "Effects", QT_TR_NOOP("Film grain"),           0, 100, 0},
    {"sepia",      "Effects", QT_TR_NOOP("Sepia"),                0, 100, 0},
    {"bw",         "Effects", QT_TR_NOOP("Black & white"),        0, 100, 0},
};
}

struct AdvancedColorDialog::Data {
    PlayEngine *engine = nullptr;
    QMap<QString, QSlider*> sliders;
    SwitchButton *enabled = nullptr;
    VideoColor::Array<QSlider*> basic; // MrlState::video_color, also in the menu
    bool filling = false;
    QString iniPath;
    auto v(const char *k) const -> double { return sliders[_L(k)]->value() / 100.0; }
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
    for (auto &s : s_specs) {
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
        for (auto &s : s_specs) d->sliders[_L(s.key)]->setValue(s.def);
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

static auto num(double v) -> QByteArray { return QByteArray::number(v, 'f', 4); }

auto AdvancedColorDialog::apply() -> void
{
    QSettings ini(d->iniPath, QSettings::IniFormat);
    bool any = false;
    for (auto &s : s_specs) {
        const int x = d->sliders[_L(s.key)]->value();
        ini.setValue(_L(s.key), x);
        any |= x != s.def;
    }
    QByteArray main, scaled;
    if (any) {
        // tone + color + effects on MAIN (RGB, before the upscaler)
        main = "//!HOOK MAIN\n//!BIND HOOKED\n//!DESC bomi advanced color\n"
               "float hash(vec2 p) { return fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453); }\n"
               "vec4 hook() {\n vec4 col = HOOKED_texOff(0);\n vec3 c = col.rgb;\n"
               " const vec3 W = vec3(0.2126, 0.7152, 0.0722);\n"
               " c *= exp2(" + num(d->v("exposure")) + ");\n"
               " float bl = " + num(d->v("blacks") * 0.25) + ", wh = 1.0 - " + num(d->v("whites") * 0.25) + ";\n"
               " c = (c - bl) / max(wh - bl, 0.05);\n"
               " float l = dot(clamp(c, 0.0, 1.0), W);\n"
               " float sw = 1.0 - smoothstep(0.0, 0.5, l), hw = smoothstep(0.5, 1.0, l);\n"
               " c += " + num(d->v("shadows") * 0.3) + " * sw + " + num(d->v("highlights") * 0.3) + " * hw;\n"
               " c = pow(max(c, 0.0), vec3(1.0 / " + num(1.0 + d->v("gamma") * 0.5) + "));\n"
               " c *= vec3(1.0 + " + num(d->v("temp") * 0.15) + ", 1.0 - " + num(d->v("tint") * 0.1) + ", 1.0 - " + num(d->v("temp") * 0.15) + ");\n"
               " c += sw * " + num(d->v("shtint") * 0.08) + " * vec3(1.0, 0.0, -1.0) + hw * " + num(d->v("hltint") * 0.08) + " * vec3(1.0, 0.0, -1.0);\n"
               " l = dot(c, W);\n"
               " float sat = max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b));\n"
               " c = mix(vec3(l), c, 1.0 + " + num(d->v("vibrance")) + " * (1.0 - clamp(sat, 0.0, 1.0)));\n"
               " vec3 sep = vec3(dot(c, vec3(0.393, 0.769, 0.189)), dot(c, vec3(0.349, 0.686, 0.168)), dot(c, vec3(0.272, 0.534, 0.131)));\n"
               " c = mix(c, sep, " + num(d->v("sepia")) + ");\n"
               " c = mix(c, vec3(dot(c, W)), " + num(d->v("bw")) + ");\n"
               " vec2 p = HOOKED_pos - 0.5;\n"
               " c *= 1.0 - " + num(d->v("vignette")) + " * smoothstep(0.25, 0.75, length(p) * 1.414);\n"
               " c += (hash(HOOKED_pos * 1000.0 + float(frame)) - 0.5) * " + num(d->v("grain") * 0.15) + ";\n"
               " return vec4(clamp(c, 0.0, 1.0), col.a);\n}\n";
        const double sharp = d->v("sharp"), edges = d->v("edges"), clarity = d->v("clarity");
        if (sharp > 0 || edges > 0 || clarity != 0)
            // sharpening at output resolution, after the upscaler
            scaled = "//!HOOK SCALED\n//!BIND HOOKED\n//!DESC bomi detail\n"
                     "vec4 hook() {\n vec4 col = HOOKED_texOff(0);\n vec3 c = col.rgb;\n"
                     " vec3 n = HOOKED_texOff(vec2(0,-1)).rgb, s = HOOKED_texOff(vec2(0,1)).rgb;\n"
                     " vec3 e = HOOKED_texOff(vec2(1,0)).rgb, w = HOOKED_texOff(vec2(-1,0)).rgb;\n"
                     " vec3 blur = (n + s + e + w) * 0.25;\n"
                     " float edge = clamp(length(e - w) + length(n - s), 0.0, 1.0);\n"
                     " vec3 wide = (HOOKED_texOff(vec2(4,0)).rgb + HOOKED_texOff(vec2(-4,0)).rgb + HOOKED_texOff(vec2(0,4)).rgb + HOOKED_texOff(vec2(0,-4)).rgb) * 0.25;\n"
                     " c += (c - blur) * (" + num(sharp * 1.5) + " + " + num(edges * 3.0) + " * edge);\n"
                     " float l = dot(c, vec3(0.2126, 0.7152, 0.0722));\n"
                     " c += (c - wide) * " + num(clarity * 0.8) + " * (1.0 - abs(l - 0.5) * 2.0);\n"
                     " return vec4(clamp(c, 0.0, 1.0), col.a);\n}\n";
    }
    d->engine->setAdvancedColor(main, scaled, d->sliders[u"deband"_q]->value(), !d->enabled->isChecked());
}
