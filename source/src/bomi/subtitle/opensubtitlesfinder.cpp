#include "opensubtitlesfinder.hpp"
#include "opensubtitleskey.hpp"
#include "player/app.hpp"
#include "player/mrl.hpp"
#include "misc/job.hpp"
#include "misc/log.hpp"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

DECLARE_LOG_CONTEXT(OpenSubtitles)

namespace {

const char *const Api = "https://api.opensubtitles.com/api/v1/";
constexpr int MaxPages = 4; // of 50 subtitles

using Params = QMap<QString, QString>; // sorted, the server wants it so

struct Result {
    QMap<QString, QString> languages;
    QVector<SubtitleLink> links;
    QByteArray data;
    int remaining = -1;
    bool exact = false, download = false, limit = false;
    QDateTime renewal;
};

// the name can come from anybody and becomes a file name
auto toFileName(QString name) -> QString
{
    static const QRegularExpression bad(QStringLiteral("[\\\\/:*?\"<>|\\x00-\\x1f]"));
    static const QRegularExpression ext(QStringLiteral("\\.(srt|sub|ass|ssa|smi|vtt|txt)$"),
                                        QRegularExpression::CaseInsensitiveOption);
    name.replace(bad, u"_"_q);
    name.remove(ext);
    name = name.trimmed().left(150);
    return (name.isEmpty() ? u"subtitle"_q : name) % ".srt"_a;
}

// ---- in the job's thread ----

auto call(Job &job, const QString &path, const QByteArray &post, QJsonObject *json) -> QString
{
    QStringList args{ u"-H"_q, QString::fromLatin1("Api-Key: " OPENSUBTITLES_KEY),
                      u"-H"_q, u"Accept: application/json"_q,
                      u"-A"_q, "Bomi v"_a % QString::fromLatin1(cApp.version()) };
    if (!post.isEmpty())
        args << u"-H"_q << u"Content-Type: application/json"_q << u"--data-binary"_q << QString::fromLatin1(post);
    args << QString::fromLatin1(Api) % path;
    QByteArray body;
    int status = 0;
    const auto error = request(job, args, &body, &status);
    if (!error.isEmpty() || job.canceled)
        return error;
    *json = QJsonDocument::fromJson(body).object();
    if (status == 200 && !json->isEmpty())
        return QString();
    auto message = json->value(u"message"_q).toString().simplified();
    if (message.isEmpty())
        message = json->value(u"errors"_q).toArray().first().toString().simplified();
    _Error("The server answered %%: %%", status, message);
    if (status == 401 || status == 403)
        return OpenSubtitlesFinder::tr("OpenSubtitles.com did not accept this version of Bomi");
    if (status == 429)
        return OpenSubtitlesFinder::tr("Too many requests, try again in a moment");
    if (!message.isEmpty()) // 406: no downloads left today, and when there are new ones
        return OpenSubtitlesFinder::tr("OpenSubtitles.com says: %1").arg(message.left(300));
    return OpenSubtitlesFinder::tr("OpenSubtitles.com has a problem (%1), try again later").arg(status);
}

auto findLanguages(Job &job, Result *result) -> void // not important enough to fail
{
    QJsonObject json;
    if (!call(job, u"infos/languages"_q, QByteArray(), &json).isEmpty())
        return;
    for (const auto &it : json[u"data"_q].toArray()) {
        const auto lang = it.toObject();
        const auto code = lang[u"language_code"_q].toString().toLower();
        if (!code.isEmpty())
            result->languages[code] = lang[u"language_name"_q].toString();
    }
}

auto findSubtitles(Job &job, Params params, Result *result) -> QString
{
    QVector<SubtitleLink> exact;
    for (int page = 1; page <= MaxPages && !job.canceled; ++page) {
        if (page > 1)
            params[u"page"_q] = QString::number(page);
        QString path = u"subtitles"_q;
        for (auto it = params.cbegin(); it != params.cend(); ++it)
            path += (it == params.cbegin() ? '?'_q : '&'_q) % it.key() % '='_q
                    % QString::fromLatin1(QUrl::toPercentEncoding(it.value(), ","));
        QJsonObject json;
        const auto error = call(job, path, QByteArray(), &json);
        if (!error.isEmpty()) {
            if (page == 1)
                return error;
            break; // show what is there
        }
        for (const auto &it : json[u"data"_q].toArray()) {
            const auto attr = it.toObject()[u"attributes"_q].toObject();
            for (const auto &f : attr[u"files"_q].toArray()) {
                const auto file = f.toObject();
                SubtitleLink link;
                link.fileId = qint64(file[u"file_id"_q].toDouble());
                if (link.fileId <= 0)
                    continue;
                auto name = file[u"file_name"_q].toString();
                if (name.isEmpty())
                    name = attr[u"release"_q].toString();
                link.fileName = toFileName(name);
                link.date = attr[u"upload_date"_q].toString().left(10);
                link.langCode = attr[u"language"_q].toString().toLower();
                const QUrl page(attr[u"url"_q].toString());
                if (page.scheme() == "https"_a && page.host() == "www.opensubtitles.com"_a)
                    link.page = page;
                result->links.push_back(link);
                if (attr[u"moviehash_match"_q].toBool())
                    exact.push_back(link);
            }
        }
        if (page >= json[u"total_pages"_q].toInt())
            break;
    }
    if (!exact.isEmpty()) {
        result->links = exact;
        result->exact = true;
    }
    return QString();
}

auto downloadSubtitle(Job &job, qint64 fileId, Result *result) -> QString
{
    QJsonObject json;
    const QByteArray post = "{\"file_id\":" + QByteArray::number(fileId) + ",\"sub_format\":\"srt\"}";
    auto error = call(job, u"download"_q, post, &json);
    // a refusal because of the limit has the same fields as a download, other refusals don't
    if (!error.isEmpty() && json.contains(u"remaining"_q)) {
        result->limit = true;
        result->renewal = QDateTime::fromString(json[u"reset_time_utc"_q].toString(), Qt::ISODateWithMs).toLocalTime();
    }
    if (!error.isEmpty() || job.canceled)
        return error;
    const auto link = json[u"link"_q].toString();
    if (!link.startsWith("https://"_a))
        return OpenSubtitlesFinder::tr("OpenSubtitles.com sent no subtitle");
    result->remaining = json[u"remaining"_q].toInt(-1);
    int status = 0;
    error = request(job, { link }, &result->data, &status);
    if (error.isEmpty() && !job.canceled && (status != 200 || result->data.isEmpty()))
        return OpenSubtitlesFinder::tr("OpenSubtitles.com has a problem (%1), try again later").arg(status);
    return error;
}

}

struct OpenSubtitlesFinder::Data {
    OpenSubtitlesFinder *p = nullptr;
    State state = Available;
    QString error;
    QStringList languages;
    bool hasLanguages = false;
    Job job;
    Result result;

    auto setState(State s, const QString &e = QString()) -> void
    {
        error = e;
        state = s;
        emit p->stateChanged();
    }
    auto find(Params params) -> bool
    {
        if (!p->isAvailable())
            return false;
        if (!languages.isEmpty())
            params[u"languages"_q] = languages.join(','_q);
        const bool langs = !hasLanguages;
        result = Result();
        job.work = [=] (Job &job) {
            if (langs)
                findLanguages(job, &result);
            return findSubtitles(job, params, &result);
        };
        setState(Finding);
        job.start();
        return true;
    }
    auto finish() -> void
    {
        job.wait();
        const auto r = result;
        if (!r.languages.isEmpty()) {
            hasLanguages = true;
            emit p->languagesFound(r.languages);
        }
        if (r.limit) {
            setState(Available);
            emit p->limitReached(r.renewal);
            return;
        }
        if (!job.error.isEmpty())
            return setState(Error, job.error);
        setState(Available);
        if (r.download)
            emit p->downloaded(r.data, r.remaining);
        else
            emit p->found(r.links, r.exact);
    }
};

OpenSubtitlesFinder::OpenSubtitlesFinder(QObject *parent)
    : QObject(parent), d(new Data)
{
    d->p = this;
    if (sizeof(OPENSUBTITLES_KEY) <= 1) {
        d->state = Unavailable;
        d->error = tr("This version of Bomi was built without a key for OpenSubtitles.com");
    }
    connect(&d->job, &QThread::finished, this, [this] () { d->finish(); });
}

OpenSubtitlesFinder::~OpenSubtitlesFinder()
{
    d->job.canceled = true;
    d->job.wait();
    delete d;
}

auto OpenSubtitlesFinder::setLanguages(const QStringList &codes) -> void
{
    d->languages = codes;
    d->languages.sort();
}

auto OpenSubtitlesFinder::find(const QString &name) -> bool
{
    const auto query = name.simplified().toLower();
    if (query.isEmpty())
        return false;
    return d->find({ { u"query"_q, query } });
}

auto OpenSubtitlesFinder::find(const QString &query, int season, int episode) -> bool
{
    const auto text = query.simplified().toLower();
    if (text.isEmpty())
        return false;
    Params params{ { u"query"_q, text } };
    if (season >= 0)
        params[u"season_number"_q] = QString::number(season);
    if (episode >= 0)
        params[u"episode_number"_q] = QString::number(episode);
    return d->find(params);
}

auto OpenSubtitlesFinder::find(const Mrl &mrl) -> bool
{
    const auto fileName = mrl.toLocalFile();
    if (fileName.isEmpty())
        return false;
    QFile file(fileName);
    if (!file.open(QFile::ReadOnly))
        return false;
    Params params{ { u"query"_q, QFileInfo(fileName).completeBaseName().simplified().toLower() } };
    const auto bytes = file.size();
    constexpr int len = 64*1024;
    if (bytes >= len) {
        QDataStream in(&file);
        in.setByteOrder(QDataStream::LittleEndian);
        auto sum = [&] (qint64 offset) {
            file.seek(offset);
            quint64 hash = 0, chunk = 0;
            for (int i = 0; i < int(len/sizeof(quint64)); ++i) {
                in >> chunk;
                hash += chunk;
            }
            return hash;
        };
        const quint64 hash = bytes + sum(0) + sum(bytes - len);
        params[u"moviehash"_q] = QString::number(hash, 16).rightJustified(16, '0'_q);
    }
    return d->find(params);
}

auto OpenSubtitlesFinder::download(qint64 fileId) -> bool
{
    if (!isAvailable())
        return false;
    d->result = Result();
    d->result.download = true;
    auto result = &d->result;
    d->job.work = [=] (Job &job) { return downloadSubtitle(job, fileId, result); };
    d->setState(Downloading);
    d->job.start();
    return true;
}

auto OpenSubtitlesFinder::state() const -> State
{
    return d->state;
}

auto OpenSubtitlesFinder::error() const -> QString
{
    return d->error;
}
