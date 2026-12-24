#ifndef EXPORTPREVIEW_HPP
#define EXPORTPREVIEW_HPP

// The picture before and after, with a line between them that can be moved. Wheel: zoom, drag: move,
// double click: whole picture or 100%.
class ExportPreview : public QWidget {
    Q_DECLARE_TR_FUNCTIONS(ExportPreview)
public:
    ExportPreview(QWidget *parent = nullptr);
    auto setImages(const QImage &original, const QImage &processed) -> void; // null: keep the old one
    auto setLabels(const QString &original, const QString &processed) -> void;
    auto setMessage(const QString &message) -> void; // shown in the middle; empty: none
    auto sizeHint() const -> QSize final { return { 640, 400 }; }
protected:
    auto paintEvent(QPaintEvent *event) -> void final;
    auto wheelEvent(QWheelEvent *event) -> void final;
    auto mousePressEvent(QMouseEvent *event) -> void final;
    auto mouseMoveEvent(QMouseEvent *event) -> void final;
    auto mouseReleaseEvent(QMouseEvent *event) -> void final;
    auto mouseDoubleClickEvent(QMouseEvent *event) -> void final;
    auto resizeEvent(QResizeEvent *event) -> void final;
private:
    auto fit() const -> double;         // zoom that shows the whole picture
    auto target() const -> QRectF;      // where the picture is
    auto setZoom(double zoom, const QPointF &at) -> void;
    auto limit() -> void;
    QImage m_original, m_processed;
    QString m_left, m_right, m_message;
    double m_zoom = 0;                  // screen pixels per exported pixel, 0: fit
    QPointF m_center{0.5, 0.5};         // of the view, in parts of the picture
    double m_split = 0.5;               // in parts of the widget
    QPointF m_last;
    enum { None, Move, Split } m_drag = None;
};

// Bar for the position and the part that is exported
class ExportTimeline : public QWidget {
public:
    ExportTimeline(QWidget *parent = nullptr);
    auto setDuration(double seconds) -> void;
    auto setRange(double start, double end) -> void;
    auto setPosition(double seconds) -> void;
    auto start() const -> double { return m_start; }
    auto end() const -> double { return m_end; }
    auto duration() const -> double { return m_duration; }
    auto position() const -> double { return m_position; }
    std::function<void()> onMoved, onRange;
    auto sizeHint() const -> QSize final { return { 400, 30 }; }
protected:
    auto paintEvent(QPaintEvent *event) -> void final;
    auto mousePressEvent(QMouseEvent *event) -> void final;
    auto mouseMoveEvent(QMouseEvent *event) -> void final;
private:
    auto x(double seconds) const -> double;
    auto drag(double x) -> void;
    double m_duration = 0, m_start = 0, m_end = 0, m_position = 0;
    enum { Position, Start, End } m_drag = Position;
};

#endif // EXPORTPREVIEW_HPP
