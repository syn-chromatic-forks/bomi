#ifndef EXPORTDIALOG_HPP
#define EXPORTDIALOG_HPP

class EqualizerState;                   class Pref;
class VideoColor;

// Export a video with upscaling, frame generation, color and sound settings of its own. The work is done by other
// processes (export/worker.cpp): one for the preview, one for the export.
class ExportDialog : public QDialog {
    Q_DECLARE_TR_FUNCTIONS(ExportDialog)
public:
    struct Player {
        std::function<void(bool)> setBusy;          // true: free the graphics card, false: come back
        std::function<void(const QString&)> play;
        std::function<void()> openDownloads;
        std::function<void(const QString&)> open;   // only without the player: opens another video
    };
    ExportDialog(EqualizerState *eq, const Player &player, QWidget *parent = nullptr);
    ~ExportDialog();
    // takes the settings of the player the first time
    auto setSource(const QString &file, double time, int audioTrack, const VideoColor &color, const Pref &pref) -> void;
    auto isExporting() const -> bool;
private:
    auto reject() -> void override;
    auto dragEnterEvent(QDragEnterEvent *event) -> void override;
    auto dropEvent(QDropEvent *event) -> void override;
    struct Data;
    Data *d;
};

#endif // EXPORTDIALOG_HPP
