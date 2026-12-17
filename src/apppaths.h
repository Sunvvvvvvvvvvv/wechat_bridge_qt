#pragma once

#include <QString>

// 程序目录与数据文件路径
class AppPaths
{
public:
    static void Init();
    static QString Dir();
    static QString MemoryDir();
    static QString File(const QString &name);

    static QString Config();
    static QString Layout();
    static QString State();
    static QString Inbox();
    static QString ApiKey();
    static QString Log();
    static QString Lock();
    // 提示词模板目录（data/prompts/*.md），缺失时程序使用内置默认
    static QString Prompt(const QString &name);
    // 通用（自身）记忆文件，界面私聊记录也存在这里
    static QString SelfMemory();
};
