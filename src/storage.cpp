#include "storage.h"

#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QMutexLocker>
#include <QSaveFile>

QRecursiveMutex &Storage::Lock()
{
    static QRecursiveMutex mutex;
    return mutex;
}

namespace
{
// 写失败不再静默：磁盘满、目录只读这类问题必须留下痕迹，否则记忆会悄悄丢
void Warn(const char *what, const QString &path)
{
    qWarning() << "[storage]" << what << "failed:" << path;
}

// 只读缓存：一轮回复里会话 JSON 会被完整解析 4~5 次（recall/sent/save/compact/intro），
// 按 path 缓存并用 mtime 校验新鲜度；所有写路径先失效缓存，宁可重读也不冒读旧值的风险
struct Entry
{
    QJsonObject obj;
    QDateTime mtime;
};

QHash<QString, Entry> &CacheMap()
{
    static QHash<QString, Entry> map;
    return map;
}

// 调用方必须已持有 Lock()
QJsonObject LoadCachedLocked(const QString &path)
{
    const QDateTime mtime = QFileInfo(path).lastModified();
    if (mtime.isValid()) {
        const auto it = CacheMap().constFind(path);
        if (it != CacheMap().constEnd() && it.value().mtime == mtime)
            return it.value().obj;
    }
    QJsonObject obj;
    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) {
        obj = QJsonDocument::fromJson(file.readAll()).object();
        file.close();
        CacheMap().insert(path, {obj, mtime});
    } else {
        // 文件不存在或不可读时清掉旧缓存，避免拿到失效内容
        CacheMap().remove(path);
    }
    return obj;
}

// 轮转按“行数”配置，但检查按“文件尺寸”触发：日常追加只做 O(1) 的尺寸判断，
// 超过 keep 行的估算尺寸（每行约 1KB）才做一次全量读，避免高频追加反复全量重写
void RotateIfNeeded(const QString &path, int keep)
{
    if (keep <= 0)
        return;
    const qint64 size = QFileInfo(path).size();
    if (size <= qint64(keep) * 1024)
        return;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return;
    const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    file.close();
    if (lines.size() <= keep * 2)
        return;
    QStringList tail;
    for (int i = lines.size() - keep; i < lines.size(); ++i)
        tail.append(lines.at(i));
    Storage::WriteText(path, tail.join(QLatin1Char('\n')) + QLatin1Char('\n'));
}
}

QJsonObject Storage::LoadObject(const QString &path)
{
    QMutexLocker locker(&Lock());
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return QJsonObject();
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    file.close();
    return doc.object();
}

QJsonObject Storage::LoadObjectCached(const QString &path)
{
    QMutexLocker locker(&Lock());
    return LoadCachedLocked(path);
}

void Storage::SaveObject(const QString &path, const QJsonObject &obj)
{
    QMutexLocker locker(&Lock());
    CacheMap().remove(path);
    // QSaveFile 先写临时文件再原子替换，进程被杀或磁盘写满都不会留下半截 JSON
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        Warn("save", path);
        return;
    }
    file.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    if (!file.commit())
        Warn("save", path);
}

QJsonObject Storage::UpdateObject(const QString &path, const std::function<void(QJsonObject &)> &fn)
{
    QMutexLocker locker(&Lock());
    QJsonObject obj = LoadCachedLocked(path);
    if (fn)
        fn(obj);
    CacheMap().remove(path);
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly)) {
        Warn("update", path);
        return obj;
    }
    out.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    if (!out.commit())
        Warn("update", path);
    return obj;
}

QList<QJsonObject> Storage::ReadLines(const QString &path)
{
    QMutexLocker locker(&Lock());
    QList<QJsonObject> out;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return out;
    const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    file.close();
    for (int i = 0; i < lines.size(); ++i) {
        const QString line = lines.at(i).trimmed();
        if (line.isEmpty())
            continue;
        const QJsonDocument doc = QJsonDocument::fromJson(line.toUtf8());
        if (doc.isObject())
            out.append(doc.object());
    }
    return out;
}

void Storage::AppendLine(const QString &path, const QJsonObject &rec, int keep)
{
    QMutexLocker locker(&Lock());
    RotateIfNeeded(path, keep);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append)) {
        Warn("append", path);
        return;
    }
    file.write(QJsonDocument(rec).toJson(QJsonDocument::Compact));
    file.write("\n");
    file.close();
}

QString Storage::ReadText(const QString &path)
{
    QMutexLocker locker(&Lock());
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return QString();
    const QString text = QString::fromUtf8(file.readAll());
    file.close();
    return text;
}

void Storage::WriteText(const QString &path, const QString &text)
{
    QMutexLocker locker(&Lock());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        Warn("write", path);
        return;
    }
    file.write(text.toUtf8());
    if (!file.commit())
        Warn("write", path);
}

void Storage::AppendText(const QString &path, const QString &text)
{
    QMutexLocker locker(&Lock());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append)) {
        Warn("append", path);
        return;
    }
    file.write(text.toUtf8());
    file.close();

    // 日志超过 2 MB 时只保留最近 5000 行，避免长期挂机无限增长
    if (QFileInfo(path).size() > 2 * 1024 * 1024) {
        QFile in(path);
        if (!in.open(QIODevice::ReadOnly))
            return;
        const QStringList lines = QString::fromUtf8(in.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        in.close();
        QStringList tail;
        const int start = qMax(0, lines.size() - 5000);
        for (int i = start; i < lines.size(); ++i)
            tail.append(lines.at(i));
        WriteText(path, tail.join(QLatin1Char('\n')) + QLatin1Char('\n'));
    }
}
