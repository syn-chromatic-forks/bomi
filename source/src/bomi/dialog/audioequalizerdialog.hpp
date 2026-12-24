#ifndef AUDIOEQUALIZERWIDGET_HPP
#define AUDIOEQUALIZERWIDGET_HPP

class EqualizerState;

class AudioEqualizerDialog : public QDialog {
    Q_DECLARE_TR_FUNCTIONS(AudioEqualizerDialog)
public:
    AudioEqualizerDialog(EqualizerState *state, QWidget *parent = nullptr);
    ~AudioEqualizerDialog();
private:
    struct Data;
    Data *d;
};

#endif // AUDIOEQUALIZERWIDGET_HPP
