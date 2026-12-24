#ifndef OPENSUBTITLESFINDER_HPP
#define OPENSUBTITLESFINDER_HPP

class Mrl;

struct SubtitleLink {
    QString language, fileName, date, langCode; // langCode: en, pt-br, ...
    qint64 fileId = 0;
    QUrl page; // on the website
};

// Searches and downloads with the REST API of OpenSubtitles.com
class OpenSubtitlesFinder : public QObject {
    Q_OBJECT
public:
    enum State {
        Unavailable = 1, Available = 2, Finding = 4, Downloading = 8, Error = 16
    };
    OpenSubtitlesFinder(QObject *parent = nullptr);
    ~OpenSubtitlesFinder();
    // empty: all languages
    auto setLanguages(const QStringList &codes) -> void;
    auto find(const Mrl &mrl) -> bool;
    auto find(const QString &name) -> bool;
    auto find(const QString &query, int season, int episode) -> bool;
    auto download(qint64 fileId) -> bool;
    auto state() const -> State;
    // it can be tried again after an error
    auto isAvailable() const -> bool { return state() == Available || state() == Error; }
    auto error() const -> QString;
signals:
    void stateChanged();
    void languagesFound(const QMap<QString, QString> &names); // code, English name
    // exact: made for this very file
    void found(const QVector<SubtitleLink> &links, bool exact);
    void downloaded(const QByteArray &data, int remaining); // remaining: downloads left today, or -1
    void limitReached(const QDateTime &renewal); // renewal can be invalid
private:
    struct Data;
    Data *d;
};

#endif // OPENSUBTITLESFINDER_HPP
