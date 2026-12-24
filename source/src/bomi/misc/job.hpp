#ifndef JOB_HPP
#define JOB_HPP

// Background work with downloads and archives, for Addons and Updater
#include <QProcess>
#include <QThread>
#include <atomic>
#include <functional>

// Runs one piece of work in the background. The work returns an error message, or an empty string.
class Job : public QThread {
public:
    using Report = std::function<void(int, qint64, qint64, double)>; // state, done, total, bytes per second
    std::function<QString(Job&)> work;
    Report report;
    std::atomic<bool> canceled{false};
    QString error;

    // tick is called a few times per second; false: could not start
    auto runProcess(QProcess &proc, const std::function<void()> &tick) -> bool;
protected:
    void run() final { error = work(*this); }
};

// all of these run in the job's thread and return an error message, or an empty string (also when canceled)
// continues an unfinished 'part'
auto download(Job &job, const QString &url, const QString &part, const std::function<void()> &tick) -> QString;
// one answer of a server; args: more arguments for curl, with the address
auto request(Job &job, const QStringList &args, QByteArray *body, int *status) -> QString;
auto unpack(Job &job, const QString &archive, const QString &to, const QStringList &args = QStringList()) -> QString;
auto isIntact(Job &job, const QString &path, qint64 size, const QByteArray &sha256) -> bool;
// size of a file that another process is writing: the directory entry lags behind, an open handle doesn't
auto liveSize(const QString &path) -> qint64;

#endif // JOB_HPP
