#ifndef ADDONS_HPP
#define ADDONS_HPP

// Optional downloads: RIFE frame generation, TensorRT and its models. They live in a folder of the user's choice,
// in <folder>/frame-generation, and are only downloaded when the user asks for it.
// Use it from the GUI thread; isInstalled(), folder() and runtimeDir() only read and are safe anywhere.
class Addons : public QObject {
    Q_OBJECT
public:
    enum Id { Rife, TensorRt, ModelV422Lite, ModelV425Lite, ModelV425, ModelV426, Count };
    enum State { NotInstalled, Queued, Downloading, Checking, Installing, Paused, Failed, Installed, Moving };
    struct Status {
        State state = NotInstalled;
        qint64 done = 0, total = 0;
        double rate = 0; // bytes per second
        QString error;
    };
    ~Addons();
    static auto instance() -> Addons*;
    static auto name(Id id) -> QString;
    static auto description(Id id) -> QString;
    static auto downloadSize(Id id) -> qint64;
    static auto sizeText(qint64 bytes) -> QString;

    auto folder() const -> QString;
    auto runtimeDir() const -> QString; // <folder>/frame-generation, native separators
    auto isInstalled(Id id) const -> bool;
    auto status(Id id) const -> Status;
    auto statusText(Id id) const -> QString; // one line for the statistics
    // what a frame generation setup needs and is not there; model is the index of video_frame_gen_trt_model
    auto missingFor(int backend, int model) const -> QVector<Id>;

    auto download(Id id) -> void;           // also resumes and retries; gets what it depends on first
    auto pause(Id id) -> void;              // keeps what is downloaded so far
    auto discard(Id id) -> void;            // deletes an unfinished download
    auto dependents(Id id) const -> QVector<Id>;
    auto remove(Id id) -> QString;          // and its dependents; returns an error or an empty string

    static auto hasFiles(const QString &folder) -> bool;
    static auto checkFolder(const QString &folder) -> QString; // error or empty
    // returns false if it can only happen at the next start, because the files are in use
    auto setFolder(const QString &folder, bool move) -> bool;
    auto pendingFolder() const -> QString;
    auto isBusy() const -> bool;
    // the first use of the runtime loads it into this process; its files can't be changed after that
    auto activate() -> void;
    static auto isLoaded() -> bool;
signals:
    void changed();
    void installed(int id);
    void failed(int id);
private:
    Addons();
    struct Data;
    Data *d;
};

#endif // ADDONS_HPP
