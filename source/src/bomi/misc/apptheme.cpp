#include "apptheme.hpp"
#include "player/app.hpp"
#include <QAbstractNativeEventFilter>
#include <QOperatingSystemVersion>
#include <QPlatformSurfaceEvent>
#include <QProxyStyle>
#include <QSettings>
#include <QStyleFactory>
#include <QStyleOption>
#include <QToolTip>
#include <QWindow>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

const QColor Accent(0xd9, 0x77, 0x2e), AccentLight(0xf0, 0x91, 0x3f), Line(0x46, 0x46, 0x46), Field(0x2c, 0x2c, 0x2c);

auto darkPalette() -> QPalette
{
    const QColor window(0x1f, 0x1f, 0x1f), base(0x18, 0x18, 0x18), text(0xe8, 0xe8, 0xe8), dim(0x78, 0x78, 0x78);
    QPalette p(Field, window);
    p.setColor(QPalette::Window, window);
    p.setColor(QPalette::Base, base);
    p.setColor(QPalette::AlternateBase, QColor(0x22, 0x22, 0x22));
    p.setColor(QPalette::Button, Field);
    p.setColor(QPalette::ToolTipBase, Field);
    for (auto role : { QPalette::WindowText, QPalette::Text, QPalette::ButtonText, QPalette::ToolTipText })
        p.setColor(role, text);
    p.setColor(QPalette::BrightText, Qt::white);
    p.setColor(QPalette::PlaceholderText, dim);
    p.setColor(QPalette::Light, QColor(0x4a, 0x4a, 0x4a));
    p.setColor(QPalette::Midlight, QColor(0x3a, 0x3a, 0x3a));
    p.setColor(QPalette::Mid, QColor(0x55, 0x55, 0x55));
    p.setColor(QPalette::Dark, QColor(0x12, 0x12, 0x12));
    p.setColor(QPalette::Shadow, Qt::black);
    p.setColor(QPalette::Highlight, Accent);
    p.setColor(QPalette::HighlightedText, QColor(0x14, 0x0c, 0x04));
    p.setColor(QPalette::Link, AccentLight);
    p.setColor(QPalette::LinkVisited, Accent);
    for (auto role : { QPalette::WindowText, QPalette::Text, QPalette::ButtonText })
        p.setColor(QPalette::Disabled, role, dim);
    p.setColor(QPalette::Disabled, QPalette::Highlight, QColor(0x50, 0x50, 0x50));
    p.setColor(QPalette::Disabled, QPalette::HighlightedText, QColor(0xb0, 0xb0, 0xb0));
    return p;
}

// Qt's Fusion with lighter lines, because its own are nearly invisible on dark gray, and orange controls
class DarkStyle : public QProxyStyle {
public:
    DarkStyle(): QProxyStyle(u"fusion"_q) { }
    // group boxes: the title stands above the frame
    QRect subControlRect(ComplexControl cc, const QStyleOptionComplex *o, SubControl sc, const QWidget *w) const final
    {
        const auto g = qstyleoption_cast<const QStyleOptionGroupBox*>(o);
        if (cc != CC_GroupBox || !g)
            return QProxyStyle::subControlRect(cc, o, sc, w);
        const bool checkable = g->subControls & SC_GroupBoxCheckBox, titled = !g->text.isEmpty();
        const int box = checkable ? pixelMetric(PM_IndicatorWidth, o, w) : 0;
        const int height = qMax(titled ? g->fontMetrics.height() : 0, box);
        const QRect frame = o->rect.adjusted(0, height ? height + 6 : 0, 0, 0);
        QRect r;
        switch (sc) {
        case SC_GroupBoxFrame:
            return frame;
        case SC_GroupBoxContents:
            return frame.adjusted(4, 4, -4, -4);
        case SC_GroupBoxCheckBox:
            r = QRect(o->rect.left() + 2, o->rect.top() + (height - box) / 2, box, box);
            break;
        case SC_GroupBoxLabel:
            r = QRect(o->rect.left() + 2 + (box ? box + 6 : 0), o->rect.top(),
                      g->fontMetrics.size(Qt::TextShowMnemonic, g->text).width() + 4, height);
            break;
        default:
            return QProxyStyle::subControlRect(cc, o, sc, w);
        }
        return visualRect(o->direction, o->rect, r);
    }
    void drawPrimitive(PrimitiveElement pe, const QStyleOption *o, QPainter *p, const QWidget *w) const final
    {
        const bool enabled = o->state & State_Enabled;
        const bool on = o->state & State_On;
        const QRectF r = QRectF(o->rect).adjusted(0.5, 0.5, -0.5, -0.5);
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        switch (pe) {
        case PE_FrameGroupBox:
            p->setPen(Line);
            p->setBrush(Qt::NoBrush);
            p->drawRoundedRect(r, 4, 4);
            break;
        case PE_Frame:
            p->setPen(Line);
            p->setBrush(Qt::NoBrush);
            p->drawRect(r);
            break;
        case PE_FrameLineEdit:
            p->setPen(enabled && (o->state & State_HasFocus) ? Accent : Line);
            p->setBrush(Qt::NoBrush);
            p->drawRoundedRect(r, 3, 3);
            break;
        case PE_IndicatorCheckBox: {
            const bool partly = o->state & State_NoChange;
            const bool filled = on || partly;
            p->setPen(filled && enabled ? Accent : QColor(0x60, 0x60, 0x60));
            p->setBrush(!filled ? Field : enabled ? Accent : QColor(0x50, 0x50, 0x50));
            p->drawRoundedRect(r, 3, 3);
            p->setPen(QPen(QColor(0x14, 0x0c, 0x04), qMax(1.6, r.width() / 7), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p->setBrush(Qt::NoBrush);
            const auto at = [&] (qreal x, qreal y) { return QPointF(r.left() + r.width() * x, r.top() + r.height() * y); };
            if (partly)
                p->drawLine(at(0.25, 0.5), at(0.75, 0.5));
            else if (on)
                p->drawPolyline(QPolygonF() << at(0.22, 0.52) << at(0.42, 0.72) << at(0.78, 0.3));
            break;
        } case PE_IndicatorRadioButton:
            p->setPen(on && enabled ? Accent : QColor(0x60, 0x60, 0x60));
            p->setBrush(Field);
            p->drawEllipse(r);
            if (on) {
                p->setPen(Qt::NoPen);
                p->setBrush(enabled ? Accent : QColor(0x70, 0x70, 0x70));
                const auto m = r.width() * 0.25;
                p->drawEllipse(r.adjusted(m, m, -m, -m));
            }
            break;
        default:
            p->restore();
            QProxyStyle::drawPrimitive(pe, o, p, w);
            return;
        }
        p->restore();
    }
    // Fusion's line between menu items is darker than the menu, which can't be seen
    static bool isMenuLine(const QStyleOption *o)
    {
        const auto item = qstyleoption_cast<const QStyleOptionMenuItem*>(o);
        return item && item->menuItemType == QStyleOptionMenuItem::Separator && item->text.isEmpty();
    }
    QSize sizeFromContents(ContentsType ct, const QStyleOption *o, const QSize &size, const QWidget *w) const final
    {
        auto s = QProxyStyle::sizeFromContents(ct, o, size, w);
        if (ct == CT_MenuItem && isMenuLine(o))
            s.setHeight(9);
        return s;
    }
    void drawControl(ControlElement ce, const QStyleOption *o, QPainter *p, const QWidget *w) const final
    {
        if (ce != CE_MenuItem || !isMenuLine(o))
            return QProxyStyle::drawControl(ce, o, p, w);
        p->fillRect(QRect(o->rect.left() + 6, o->rect.center().y(), o->rect.width() - 12, 1), QColor(0x55, 0x55, 0x55));
    }
    void drawComplexControl(ComplexControl cc, const QStyleOptionComplex *o, QPainter *p, const QWidget *w) const final
    {
        const auto s = qstyleoption_cast<const QStyleOptionSlider*>(o);
        if (cc != CC_Slider || !s) {
            QProxyStyle::drawComplexControl(cc, o, p, w);
            return;
        }
        if (s->subControls & SC_SliderTickmarks) {
            auto ticks = *s;
            ticks.subControls = SC_SliderTickmarks;
            QProxyStyle::drawComplexControl(cc, &ticks, p, w);
        }
        const bool hor = s->orientation == Qt::Horizontal, enabled = s->state & State_Enabled;
        const QRectF groove = subControlRect(cc, s, SC_SliderGroove, w), handle = subControlRect(cc, s, SC_SliderHandle, w);
        const auto c = handle.center();
        const qreal size = hor ? handle.width() : handle.height();
        const qreal start = hor ? groove.left() : groove.top(), end = hor ? groove.right() : groove.bottom();
        const auto bar = [&] (qreal a, qreal b) {
            if (a > b)
                std::swap(a, b);
            return hor ? QRectF(a, c.y() - 2, b - a, 4) : QRectF(c.x() - 2, a, 4, b - a);
        };
        // filled from zero if the slider has a middle, else from its start
        const int zero = s->minimum < 0 && s->maximum > 0 ? 0 : s->minimum;
        const qreal from = start + size / 2 + sliderPositionFromValue(s->minimum, s->maximum, zero,
                                                                      qMax(0, int(end - start - size)), s->upsideDown);
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        p->setPen(Qt::NoPen);
        p->setBrush(Line);
        p->drawRoundedRect(bar(start, end), 2, 2);
        p->setBrush(enabled ? Accent : QColor(0x60, 0x60, 0x60));
        p->drawRoundedRect(bar(from, hor ? c.x() : c.y()), 2, 2);
        const bool hot = (s->state & State_HasFocus) || (s->activeSubControls & SC_SliderHandle);
        p->setBrush(!enabled ? QColor(0x70, 0x70, 0x70) : hot ? AccentLight.lighter(115) : AccentLight);
        const qreal d = qMin(14.0, qMin(handle.width(), handle.height())) / 2;
        p->drawEllipse(c, d, d);
        p->restore();
    }
};

class Theme : public QObject, public QAbstractNativeEventFilter {
public:
    Theme(): QObject(qApp), m_light(qApp->palette())
    {
        qApp->installEventFilter(this);
        qApp->installNativeEventFilter(this);
    }
    auto setMode(int mode) -> void { m_mode = mode; update(); }
    auto isDark() const -> bool { return m_dark; }
private:
    static auto isSystemDark() -> bool
    {
#ifdef Q_OS_WIN
        const QSettings reg(u"HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize"_q,
                            QSettings::NativeFormat);
        return !reg.value(u"AppsUseLightTheme"_q, 1).toBool();
#else
        return false;
#endif
    }
    static auto build() -> int { return QOperatingSystemVersion::current().microVersion(); }
    auto update() -> void
    {
        const bool dark = m_mode == AppTheme::Dark || (m_mode == AppTheme::FollowSystem && isSystemDark());
        if (!_Change(m_dark, dark))
            return;
#ifdef Q_OS_WIN
        // makes Windows' own file dialogs dark; not documented, but the only way there is
        if (build() >= 18362) {
            using SetPreferredAppMode = int (WINAPI*)(int);
            static const auto lib = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            static const auto func = lib ? reinterpret_cast<SetPreferredAppMode>(
                                               reinterpret_cast<void*>(GetProcAddress(lib, MAKEINTRESOURCEA(135)))) : nullptr;
            if (func)
                func(dark ? 2 : 0);
        }
#endif
        if (dark)
            qApp->setStyle(new DarkStyle);
        else if (auto style = QStyleFactory::create(cApp.styleName()))
            qApp->setStyle(style);
        const auto palette = dark ? darkPalette() : m_light;
        qApp->setPalette(palette);
        QToolTip::setPalette(palette);
        for (auto window : qApp->allWindows())
            if (window->handle())
                setTitleBar(window, true);
    }
    auto setTitleBar(QWindow *window, bool redraw) const -> void
    {
#ifdef Q_OS_WIN
        using SetAttribute = HRESULT (WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
        static const auto lib = LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        static const auto func = lib ? reinterpret_cast<SetAttribute>(
                                           reinterpret_cast<void*>(GetProcAddress(lib, "DwmSetWindowAttribute"))) : nullptr;
        if (!func || build() < 17763 || window->parent())
            return;
        const auto hwnd = reinterpret_cast<HWND>(window->winId());
        const BOOL on = m_dark;
        func(hwnd, build() >= 18985 ? 20 : 19, &on, sizeof(on)); // DWMWA_USE_IMMERSIVE_DARK_MODE
        if (redraw && window->isVisible())
            SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
#else
        Q_UNUSED(window); Q_UNUSED(redraw);
#endif
    }
    bool eventFilter(QObject *obj, QEvent *event) final
    {
        // a window was just created and is not visible yet
        if (event->type() == QEvent::PlatformSurface && m_dark && obj->isWindowType()
                && static_cast<QPlatformSurfaceEvent*>(event)->surfaceEventType() == QPlatformSurfaceEvent::SurfaceCreated)
            setTitleBar(static_cast<QWindow*>(obj), false);
        return false;
    }
    bool nativeEventFilter(const QByteArray &, void *message, long *) final
    {
#ifdef Q_OS_WIN
        const auto msg = static_cast<MSG*>(message);
        if (msg->message == WM_SETTINGCHANGE && msg->lParam && m_mode == AppTheme::FollowSystem
                && !lstrcmpW(reinterpret_cast<LPCWSTR>(msg->lParam), L"ImmersiveColorSet"))
            QTimer::singleShot(0, this, [=] () { update(); });
#else
        Q_UNUSED(message);
#endif
        return false;
    }
    int m_mode = AppTheme::Light;
    bool m_dark = false;
    const QPalette m_light;
};

Theme *s_theme = nullptr;

} // namespace

auto AppTheme::setMode(int mode) -> void
{
    if (!s_theme)
        s_theme = new Theme;
    s_theme->setMode(mode);
}

auto AppTheme::isDark() -> bool { return s_theme && s_theme->isDark(); }
