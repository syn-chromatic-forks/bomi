#ifndef ADVANCEDCOLORDIALOG_HPP
#define ADVANCEDCOLORDIALOG_HPP

class PlayEngine;

// Tabbed colour/detail editor: builds mpv user shaders (tone/colour/effects before
// upscaling, sharpening after it). Settings are global, saved in advanced-color.ini.
class AdvancedColorDialog : public QDialog {
public:
    AdvancedColorDialog(PlayEngine *engine, QWidget *parent = nullptr);
    ~AdvancedColorDialog();
private:
    auto apply() -> void;
    struct Data;
    Data *d;
};

#endif
