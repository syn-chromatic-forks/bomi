#include "fontcombobox.hpp"
#include "misc/simplelistmodel.hpp"
#include <QFontDatabase>
#include <QElapsedTimer>
#include <QListView>

static QFontDatabase::WritingSystem writingSystemFromScript(QLocale::Script script)
{
    switch (script) {
    case QLocale::ArabicScript:
        return QFontDatabase::Arabic;
    case QLocale::CyrillicScript:
        return QFontDatabase::Cyrillic;
    case QLocale::GurmukhiScript:
        return QFontDatabase::Gurmukhi;
    case QLocale::SimplifiedHanScript:
        return QFontDatabase::SimplifiedChinese;
    case QLocale::TraditionalHanScript:
        return QFontDatabase::TraditionalChinese;
    case QLocale::LatinScript:
        return QFontDatabase::Latin;
    case QLocale::ArmenianScript:
        return QFontDatabase::Armenian;
    case QLocale::BengaliScript:
        return QFontDatabase::Bengali;
    case QLocale::DevanagariScript:
        return QFontDatabase::Devanagari;
    case QLocale::GeorgianScript:
        return QFontDatabase::Georgian;
    case QLocale::GreekScript:
        return QFontDatabase::Greek;
    case QLocale::GujaratiScript:
        return QFontDatabase::Gujarati;
    case QLocale::HebrewScript:
        return QFontDatabase::Hebrew;
    case QLocale::JapaneseScript:
        return QFontDatabase::Japanese;
    case QLocale::KhmerScript:
        return QFontDatabase::Khmer;
    case QLocale::KannadaScript:
        return QFontDatabase::Kannada;
    case QLocale::KoreanScript:
        return QFontDatabase::Korean;
    case QLocale::LaoScript:
        return QFontDatabase::Lao;
    case QLocale::MalayalamScript:
        return QFontDatabase::Malayalam;
    case QLocale::MyanmarScript:
        return QFontDatabase::Myanmar;
    case QLocale::TamilScript:
        return QFontDatabase::Tamil;
    case QLocale::TeluguScript:
        return QFontDatabase::Telugu;
    case QLocale::ThaanaScript:
        return QFontDatabase::Thaana;
    case QLocale::ThaiScript:
        return QFontDatabase::Thai;
    case QLocale::TibetanScript:
        return QFontDatabase::Tibetan;
    case QLocale::SinhalaScript:
        return QFontDatabase::Sinhala;
    case QLocale::SyriacScript:
        return QFontDatabase::Syriac;
    case QLocale::OriyaScript:
        return QFontDatabase::Oriya;
    case QLocale::OghamScript:
        return QFontDatabase::Ogham;
    case QLocale::RunicScript:
        return QFontDatabase::Runic;
    case QLocale::NkoScript:
        return QFontDatabase::Nko;
    default:
        return QFontDatabase::Any;
    }
}

static QFontDatabase::WritingSystem writingSystemFromLocaleImpl();
static QFontDatabase::WritingSystem writingSystemFromLocale()
{   // Bomi: computed once instead of once per installed font
    static const auto ws = writingSystemFromLocaleImpl();
    return ws;
}

static QFontDatabase::WritingSystem writingSystemFromLocaleImpl()
{
    QStringList uiLanguages = QLocale::system().uiLanguages();
    QLocale::Script script;
    if (!uiLanguages.isEmpty())
        script = QLocale(uiLanguages.at(0)).script();
    else
        script = QLocale::system().script();

    return writingSystemFromScript(script);
}

static QFontDatabase::WritingSystem writingSystemForFont(QFontDatabase *db, const QFont &font, bool *hasLatin)
{
    QList<QFontDatabase::WritingSystem> writingSystems = db->writingSystems(font.family());

    // this just confuses the algorithm below. Vietnamese is Latin with lots of special chars
    writingSystems.removeOne(QFontDatabase::Vietnamese);
    *hasLatin = writingSystems.removeOne(QFontDatabase::Latin);

    if (writingSystems.isEmpty())
        return QFontDatabase::Any;

    QFontDatabase::WritingSystem system = writingSystemFromLocale();

    if (writingSystems.contains(system))
        return system;

    if (system == QFontDatabase::TraditionalChinese
            && writingSystems.contains(QFontDatabase::SimplifiedChinese)) {
        return QFontDatabase::SimplifiedChinese;
    }

    if (system == QFontDatabase::SimplifiedChinese
            && writingSystems.contains(QFontDatabase::TraditionalChinese)) {
        return QFontDatabase::TraditionalChinese;
    }

    system = writingSystems.last();

    if (!*hasLatin) {
        // we need to show something
        return system;
    }

    if (writingSystems.count() == 1 && system > QFontDatabase::Cyrillic)
        return system;

    if (writingSystems.count() <= 2 && system > QFontDatabase::Armenian && system < QFontDatabase::Vietnamese)
        return system;

    if (writingSystems.count() <= 5 && system >= QFontDatabase::SimplifiedChinese && system <= QFontDatabase::Korean)
        return system;

    return QFontDatabase::Any;
}

struct FontData {
    DECL_EQ(FontData, &T::font);
    QFont font;
    QString display, sys;
};

class FontFamilyModel : public SimpleListModel<FontData> {
    auto displayData(int row, int) const -> QVariant
    {
        auto &data = at(row);
        return data.display.isEmpty() ? data.font.family() : data.display;
    }
    // Font preview stays; the popup uses uniform item sizes (set in the
    // constructor) so Qt only loads fonts for rows it actually draws.
    auto fontData(int row, int) const -> QFont { return at(row).font; }
};

static auto generateList(bool fixedOnly) -> QList<FontData>
{
    QList<FontData> list;
    QFontDatabase db;
    const auto type = fixedOnly ? QFontDatabase::FixedFont : QFontDatabase::GeneralFont;
    const auto def = QFontDatabase::systemFont(type);
    for (auto &family : db.families()) {
        if (fixedOnly && !db.isFixedPitch(family))
            continue;
        FontData data;
        data.font = def;
        data.font.setFamily(family);
        // Bomi: no QFontInfo here; it loads every installed font and made
        // opening Preferences take seconds. setCurrentFont() resolves lazily.
        data.sys = family;
        // Bomi: no per-font writing-system sample; querying it loads every
        // font family's styles and made opening Preferences take seconds.
        list.push_back(data);
    }
    return list;
}

static auto getFontDataList(bool fixedOnly) -> QList<FontData>
{
    if (fixedOnly) {
        static const auto list = generateList(true);
        return list;
    } else {
        static const auto all = generateList(false);
        return all;
    }
}

struct FontComboBox::Data {
    FontComboBox *p = nullptr;
    FontFamilyModel *model = nullptr;
    bool fixedOnly = false;
    auto generateList() -> QList<FontData> { return getFontDataList(fixedOnly); }
};

FontComboBox::FontComboBox(QWidget *parent)
    : QComboBox(parent), d(new Data)
{
    d->p = this;
    setSizeAdjustPolicy(AdjustToMinimumContentsLengthWithIcon);
    setMinimumContentsLength(10);
    connect(SIGNAL_VT(this, currentIndexChanged, int), this, [=] (int idx) {
        emit currentFontChanged();
        if (idx < 0)
            return;
        setFont(d->model->at(idx).font);
    });
    d->model = new FontFamilyModel;
    d->model->setList(d->generateList());
    // Bomi: uniform sizes BEFORE the model is set, otherwise Qt measures every
    // entry in its own font and loads all installed fonts (~0.6 s per box).
    if (auto lv = qobject_cast<QListView*>(view()))
        lv->setUniformItemSizes(true);
    setModel(d->model);
    setCurrentIndex(0);
}

FontComboBox::~FontComboBox()
{
    delete d->model;
    delete d;
}

auto FontComboBox::setFixedFontOnly(bool fixed) -> void
{
    if (_Change(d->fixedOnly, fixed)) {
        d->model->setList(d->generateList());
        setCurrentIndex(0);
    }
}

auto FontComboBox::setCurrentFont(const QFont &font) -> void
{
    auto find = [&] (const QString &family) -> bool {
        for (int i = 0; i < d->model->size(); ++i) {
            if (d->model->at(i).sys.compare(family, Qt::CaseInsensitive) == 0) {
                setCurrentIndex(i);
                return true;
            }
        }
        return false;
    };
    if (!find(font.family()))           // exact family name (fast path)
        find(QFontInfo(font).family()); // resolved family (one lookup)
}

auto FontComboBox::currentFont() const -> QFont
{
    return d->model->value(currentIndex()).font;
}
