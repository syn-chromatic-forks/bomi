#include "switchbutton.hpp"

SwitchButton::SwitchButton(const QString &text, QWidget *parent)
    : QAbstractButton(parent)
{
    setText(text);
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

auto SwitchButton::sizeHint() const -> QSize
{
    const int h = fontMetrics().height() + 6;
    return { h * 2 + 8 + fontMetrics().horizontalAdvance(text()) + 4, h + 4 };
}

auto SwitchButton::paintEvent(QPaintEvent */*event*/) -> void
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const qreal h = fontMetrics().height() + 4, w = h * 1.9;
    const QRectF track(2, (height() - h) / 2, w, h);
    QColor color = isChecked() ? QColor(217, 119, 46) : palette().color(QPalette::Mid);
    if (!isEnabled())
        color.setAlphaF(0.4);
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawRoundedRect(track, h / 2, h / 2);
    p.setBrush(Qt::white);
    const qreal r = h - 6;
    p.drawEllipse(QRectF(isChecked() ? track.right() - r - 3 : track.left() + 3, track.top() + 3, r, r));
    if (hasFocus()) {
        p.setBrush(Qt::NoBrush);
        p.setPen(palette().color(QPalette::WindowText));
        p.drawRoundedRect(track.adjusted(-1, -1, 1, 1), h / 2 + 1, h / 2 + 1);
    }
    p.setPen(palette().color(QPalette::WindowText));
    p.drawText(QRectF(track.right() + 8, 0, width(), height()), Qt::AlignVCenter | Qt::AlignLeft, text());
}
