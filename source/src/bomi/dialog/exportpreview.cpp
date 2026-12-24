#include "exportpreview.hpp"
#include <QMouseEvent>
#include <QWheelEvent>

static const QColor Accent(0xd9, 0x77, 0x2e), AccentLight(0xf0, 0x91, 0x3f);

ExportPreview::ExportPreview(QWidget *parent)
    : QWidget(parent)
{
    setMouseTracking(true);
    setMinimumSize(320, 200);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

auto ExportPreview::setImages(const QImage &original, const QImage &processed) -> void
{
    if (!original.isNull())
        m_original = original;
    if (!processed.isNull())
        m_processed = processed;
    limit();
    update();
}

auto ExportPreview::setLabels(const QString &original, const QString &processed) -> void
{
    m_left = original;
    m_right = processed;
    update();
}

auto ExportPreview::setMessage(const QString &message) -> void
{
    if (_Change(m_message, message))
        update();
}

auto ExportPreview::fit() const -> double
{
    if (m_processed.isNull())
        return 1;
    return qMin(width() / double(m_processed.width()), height() / double(m_processed.height()));
}

auto ExportPreview::target() const -> QRectF
{
    const double z = m_zoom > 0 ? m_zoom : fit();
    const QSizeF size(m_processed.width() * z, m_processed.height() * z);
    return QRectF(QPointF(width() * 0.5 - m_center.x() * size.width(), height() * 0.5 - m_center.y() * size.height()), size);
}

auto ExportPreview::limit() -> void // no empty space beside the picture unless it is smaller than the view
{
    const double z = m_zoom > 0 ? m_zoom : fit();
    const auto one = [] (double center, double view, double picture) {
        const double half = picture > 0 ? view / picture / 2 : 1;
        return half >= 0.5 ? 0.5 : qBound(half, center, 1 - half);
    };
    m_center = { one(m_center.x(), width(), m_processed.width() * z), one(m_center.y(), height(), m_processed.height() * z) };
}

auto ExportPreview::setZoom(double zoom, const QPointF &at) -> void
{
    if (m_processed.isNull())
        return;
    const auto before = target();
    const QPointF part((at.x() - before.left()) / before.width(), (at.y() - before.top()) / before.height());
    const double smallest = fit();
    m_zoom = zoom <= smallest * 1.001 ? 0 : qMin(zoom, 16.0);
    // the point under the cursor stays there
    const double z = m_zoom > 0 ? m_zoom : smallest;
    m_center = { part.x() - (at.x() - width() * 0.5) / (m_processed.width() * z),
                 part.y() - (at.y() - height() * 0.5) / (m_processed.height() * z) };
    limit();
    update();
}

auto ExportPreview::paintEvent(QPaintEvent *) -> void
{
    QPainter p(this);
    p.fillRect(rect(), Qt::black);
    const auto r = target();
    const double x = width() * m_split;
    if (!m_processed.isNull()) {
        const double z = m_zoom > 0 ? m_zoom : fit();
        p.setRenderHint(QPainter::SmoothPixmapTransform, z < 3); // single pixels when zoomed in far
        if (!m_original.isNull()) {
            p.setRenderHint(QPainter::SmoothPixmapTransform, true);
            p.setClipRect(QRectF(0, 0, x, height()));
            p.drawImage(r, m_original);
            p.setRenderHint(QPainter::SmoothPixmapTransform, z < 3);
        }
        p.setClipRect(QRectF(m_original.isNull() ? 0 : x, 0, width(), height()));
        p.drawImage(r, m_processed);
        p.setClipping(false);
    }
    p.setRenderHint(QPainter::Antialiasing);
    const auto box = [&] (const QString &text, bool right, bool bottom) {
        if (text.isEmpty())
            return;
        const auto size = p.fontMetrics().size(Qt::TextSingleLine, text) + QSize(14, 8);
        const QRect at(QPoint(right ? width() - size.width() - 8 : 8, bottom ? height() - size.height() - 8 : 8), size);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, 170));
        p.drawRoundedRect(at, 4, 4);
        p.setPen(Qt::white);
        p.drawText(at, Qt::AlignCenter, text);
    };
    if (!m_processed.isNull() && !m_original.isNull()) {
        p.setPen(QPen(AccentLight, 2));
        p.drawLine(QPointF(x, 0), QPointF(x, height()));
        p.setPen(Qt::NoPen);
        p.setBrush(AccentLight);
        p.drawEllipse(QPointF(x, height() * 0.5), 9, 9);
        p.setPen(QPen(QColor(0x14, 0x0c, 0x04), 1.6));
        for (double s : { -1.0, 1.0 }) {
            p.drawLine(QPointF(x + s * 5, height() * 0.5), QPointF(x + s * 2, height() * 0.5 - 3));
            p.drawLine(QPointF(x + s * 5, height() * 0.5), QPointF(x + s * 2, height() * 0.5 + 3));
        }
        box(m_left, false, true);
        box(m_right, true, true);
        box(QString::number(qRound((m_zoom > 0 ? m_zoom : fit()) * 100)) % '%'_q, true, false);
    }
    if (!m_message.isEmpty())
        box(m_message, false, false);
}

auto ExportPreview::wheelEvent(QWheelEvent *event) -> void
{
    const double now = m_zoom > 0 ? m_zoom : fit();
    setZoom(now * std::pow(1.0015, event->angleDelta().y()), event->position());
    event->accept();
}

auto ExportPreview::mousePressEvent(QMouseEvent *event) -> void
{
    if (event->button() != Qt::LeftButton)
        return;
    m_last = event->localPos();
    m_drag = qAbs(m_last.x() - width() * m_split) < 10 ? Split : Move;
    if (m_drag == Move && m_zoom > 0)
        setCursor(Qt::ClosedHandCursor);
}

auto ExportPreview::mouseMoveEvent(QMouseEvent *event) -> void
{
    const auto pos = event->localPos();
    if (m_drag == Split) {
        m_split = qBound(0.0, pos.x() / qMax(1, width()), 1.0);
        update();
    } else if (m_drag == Move) {
        const auto r = target();
        if (r.width() > 0 && r.height() > 0)
            m_center -= QPointF((pos.x() - m_last.x()) / r.width(), (pos.y() - m_last.y()) / r.height());
        limit();
        update();
    } else
        setCursor(qAbs(pos.x() - width() * m_split) < 10 ? Qt::SplitHCursor : m_zoom > 0 ? Qt::OpenHandCursor : Qt::ArrowCursor);
    m_last = pos;
}

auto ExportPreview::mouseReleaseEvent(QMouseEvent *event) -> void
{
    m_drag = None;
    mouseMoveEvent(event); // sets the cursor
}

auto ExportPreview::mouseDoubleClickEvent(QMouseEvent *event) -> void
{
    if (qAbs(event->localPos().x() - width() * m_split) < 10)
        m_split = 0.5;
    setZoom(m_zoom > 0 ? 0 : qMax(1.0, fit() * 1.5), event->localPos());
}

auto ExportPreview::resizeEvent(QResizeEvent *) -> void { limit(); }

/******************************************************************************/

static constexpr int Pad = 8;

ExportTimeline::ExportTimeline(QWidget *parent)
    : QWidget(parent)
{
    setFixedHeight(30);
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);
}

auto ExportTimeline::setDuration(double seconds) -> void
{
    m_duration = qMax(0.0, seconds);
    m_start = m_position = 0;
    m_end = m_duration;
    update();
}

auto ExportTimeline::setRange(double start, double end) -> void
{
    m_start = qBound(0.0, start, m_duration);
    m_end = qBound(m_start, end, m_duration);
    update();
}

auto ExportTimeline::setPosition(double seconds) -> void
{
    m_position = qBound(0.0, seconds, m_duration);
    update();
}

auto ExportTimeline::x(double seconds) const -> double
{
    return Pad + (m_duration > 0 ? seconds / m_duration : 0) * (width() - 2 * Pad);
}

auto ExportTimeline::paintEvent(QPaintEvent *) -> void
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF bar(Pad, 9, width() - 2 * Pad, 12);
    p.setPen(Qt::NoPen);
    p.setBrush(palette().color(QPalette::Mid));
    p.drawRoundedRect(bar, 3, 3);
    auto part = Accent;
    part.setAlpha(150);
    p.setBrush(part);
    p.drawRect(QRectF(QPointF(x(m_start), bar.top()), QPointF(x(m_end), bar.bottom())));
    p.setBrush(AccentLight);
    p.drawRoundedRect(QRectF(x(m_start) - 5, 5, 5, 20), 2, 2);
    p.drawRoundedRect(QRectF(x(m_end), 5, 5, 20), 2, 2);
    p.setBrush(palette().color(QPalette::WindowText));
    p.drawRect(QRectF(x(m_position) - 1, 2, 2, 26));
}

auto ExportTimeline::mousePressEvent(QMouseEvent *event) -> void
{
    if (event->button() != Qt::LeftButton)
        return;
    const double at = event->localPos().x();
    if (at < x(m_start) + 2 && at > x(m_start) - 9)
        m_drag = Start;
    else if (at > x(m_end) - 2 && at < x(m_end) + 9)
        m_drag = End;
    else
        m_drag = Position;
    drag(at);
}

auto ExportTimeline::mouseMoveEvent(QMouseEvent *event) -> void
{
    if (event->buttons() & Qt::LeftButton)
        drag(event->localPos().x());
}

auto ExportTimeline::drag(double at) -> void
{
    const double t = qBound(0.0, (at - Pad) / qMax(1, width() - 2 * Pad), 1.0) * m_duration;
    if (m_drag == Start)
        m_start = qMin(t, qMax(0.0, m_end - 0.1));
    else if (m_drag == End)
        m_end = qMax(t, qMin(m_duration, m_start + 0.1));
    if (m_drag != Position && onRange)
        onRange();
    m_position = m_drag == End ? qMax(m_start, m_end - 0.05) : m_drag == Start ? m_start : t;
    update();
    if (onMoved)
        onMoved();
}
