#ifndef ADDONWIDGET_HPP
#define ADDONWIDGET_HPP

// Preferences > Downloads: the folder and one row per add-on. Everything here takes effect at once.
class AddonWidget : public QWidget {
    Q_OBJECT
public:
    AddonWidget(QWidget *parent = nullptr);
    ~AddonWidget();
private:
    auto refresh() -> void;
    auto changeFolder() -> void;
    auto removeAddon(int id) -> void;
    struct Data;
    Data *d;
};

#endif // ADDONWIDGET_HPP
