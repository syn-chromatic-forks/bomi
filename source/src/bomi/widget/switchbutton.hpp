#ifndef SWITCHBUTTON_HPP
#define SWITCHBUTTON_HPP

#include <QAbstractButton>

// A sliding on/off switch with its text on the right.
class SwitchButton : public QAbstractButton {
public:
    SwitchButton(const QString &text, QWidget *parent = nullptr);
    auto sizeHint() const -> QSize final;
protected:
    auto paintEvent(QPaintEvent *event) -> void final;
};

#endif // SWITCHBUTTON_HPP
