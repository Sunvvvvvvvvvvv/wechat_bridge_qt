#pragma once

#include <QString>
#include <QList>
#include <QJsonObject>
#include <QJsonArray>
#include <QMutex>
#include <functional>

// JSON / JSONL 文件读写
namespace Storage
{
// 跨线程文件读写锁
QRecursiveMutex &Lock();

QJsonObject LoadObject(const QString &path);
// 带进程内缓存的读取：按 mtime 校验新鲜度，热路径（记忆召回等）避免反复全量解析
QJsonObject LoadObjectCached(const QString &path);
void SaveObject(const QString &path, const QJsonObject &obj);
// 加锁完成“读出→修改→写回”，避免两个线程各自读改写时互相覆盖
QJsonObject UpdateObject(const QString &path, const std::function<void(QJsonObject &)> &fn);

QList<QJsonObject> ReadLines(const QString &path);
void AppendLine(const QString &path, const QJsonObject &rec, int keep = 200);

QString ReadText(const QString &path);
void WriteText(const QString &path, const QString &text);
void AppendText(const QString &path, const QString &text);
}
