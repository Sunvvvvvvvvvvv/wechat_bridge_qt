#include "apppaths.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>

namespace
{
QString g_base;
}

void AppPaths::Init()
{
    g_base = QCoreApplication::applicationDirPath();
    QDir dir(g_base);
    dir.mkpath(QStringLiteral("memory"));
}

QString AppPaths::Dir()
{
    return g_base;
}

QString AppPaths::MemoryDir()
{
    return QDir(g_base).filePath(QStringLiteral("memory"));
}

QString AppPaths::File(const QString &name)
{
    return QDir(g_base).filePath(name);
}

QString AppPaths::Config()
{
    return File(QStringLiteral("config.json"));
}

QString AppPaths::Layout()
{
    return File(QStringLiteral("layout.json"));
}

QString AppPaths::State()
{
    return File(QStringLiteral("state.json"));
}

QString AppPaths::Inbox()
{
    return File(QStringLiteral("inbox.jsonl"));
}

QString AppPaths::ApiKey()
{
    return File(QStringLiteral("api_key.txt"));
}

QString AppPaths::Log()
{
    return File(QStringLiteral("bridge.log"));
}

QString AppPaths::Lock()
{
    return File(QStringLiteral("bridge.lock"));
}

QString AppPaths::Prompt(const QString &name)
{
    return File(QStringLiteral("data/prompts/") + name + QStringLiteral(".md"));
}

QString AppPaths::SelfMemory()
{
    const QString dir = MemoryDir();
    // 界面私聊可能在监控启动前就写入，先确保目录存在
    QDir().mkpath(dir);
    return QDir(dir).filePath(QStringLiteral("_self.json"));
}
