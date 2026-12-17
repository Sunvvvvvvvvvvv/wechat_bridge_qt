#pragma once

#include <QString>
#include <QStringList>
#include <QtGlobal>

// 所有配置项默认值都放在 data/config.json（运行时嵌入为 :/config.json），
// 这里只保留字段定义，避免在代码里散落硬编码默认值
struct AdvancedConfig
{
    // 采集与发送节奏（毫秒）
    int scanIntervalMs = 0;
    int switchSettleMs = 0;
    int clickDelayMs = 0;
    int echoGuardMs = 0;
    int retryBaseMs = 0;
    int retryMaxMs = 0;
    int watchdogMs = 0;
    int hwndCacheMs = 0;
    int diagLogMs = 0;
    int pendingMaxPerChat = 0;
    int pendingMaxChats = 0;
    int introCooldownMs = 0;
    int modelRetryMs = 0;

    // 记忆整理
    int compactEveryMsgs = 0;
    int compactFactsMax = 0;
    int compactLongMemoryMax = 0;
    int compactSelfEveryMsgs = 0;
    int compactSelfOwnerMax = 0;
    int compactPatrolMinutes = 0;
    int compactIdleDays = 0;
    int compactPatrolIdleMinutes = 0;

    // 回复决策
    bool replyDecisionEnabled = false;
    bool skipEmojiOnly = false;
    bool skipSystemNotices = false;

    // 日志与收件箱轮转
    qint64 logMaxBytes = 0;
    qint64 inboxMaxBytes = 0;
    int rotateCheckLines = 0;

    // 模型上下文规模
    int ownerMaxLines = 0;
    int diaryMaxLines = 0;
    int ownerAllMemorySessions = 0;
    int ownerAllMemoryFacts = 0;
    int ownerAllMemoryLong = 0;

    // 记忆注入与清理
    int recallBudget = 0;
    int moodLifeSecs = 0;
    int transcriptKeepLines = 0;
    int sentKeepLines = 0;
    int tombstoneDays = 0;
    int dedupWindowMs = 0;
    int directiveExpireMs = 0;

    // OCR 判定（百分比）
    int echoSimilarityPercent = 0;
    int leftEdgePercent = 0;
    int rightEdgePercent = 0;
    int rowMinPercent = 0;
    int rowMaxPercent = 0;
    int nicknameMaxPercent = 0;
    int nicknameGapPercent = 0;
    int nicknameBelowPercent = 0;
    int sessionEnglishFontPercent = 0;

    // 回复重试与消息合并
    int maxReplyRetries = 0;
    int sendRetryLimit = 0;
    int mergeWaitMarginMs = 0;
    int mergeWaitMinMs = 0;
    int mergeWaitMaxMs = 0;

    // 界面私聊主动找话题
    bool proactiveChatEnabled = false;
    int proactiveIdleMinMinutes = 0;
    int proactiveIdleMaxMinutes = 0;
    int proactiveMaxPerDay = 0;
    int proactiveQuietStartHour = 0;
    int proactiveQuietEndHour = 0;
    int proactiveCheckSeconds = 0;
};

// 运行配置（config.json）
struct Config
{
    double interval = 0;
    QString windowTitle;
    QStringList windowProcesses;
    QStringList allowedChats;

    // 采集与判定
    int confirmDelayMs = 0;
    int coveredPercent = 0;
    int headSimilarityPercent = 0;
    int echoMinutes = 0;
    int recentSentLimit = 0;
    int sendTickMs = 0;
    int sendWaitMs = 0;
    // 检测到用户正在用键鼠时，自动回复先排队；0 表示不等
    int userIdleMs = 0;
    int idleSlowSeconds = 0;
    int idleSlowFactor = 0;
    int idleDeepSeconds = 0;
    int idleDeepFactor = 0;

    // 模型
    bool modelEnabled = false;
    QString apiBase;
    QString modelName;
    // 私聊与记忆整理使用的思考模型（响应慢但判断更稳）；留空表示这些环节也用普通模型
    QString reasoningModel;
    QString apiKey;
    double temperature = 0;
    int historyLimit = 0;
    int maxReplyChars = 0;
    int modelPollMs = 0;
    int requestTimeoutMs = 0;
    int replyDelayMinMs = 0;
    int replyDelayMaxMs = 0;
    QString botName;
    // 账号本人在微信里的称呼，模型需要知道自己在代替谁聊天
    QString ownerName;
    bool memoryEnabled = false;
    // 记录完整模型交互，默认关闭以避免额外内存和格式化开销
    bool modelLog = false;
    int memoryMaxFacts = 0;
    int memoryFactChars = 0;
    // 私聊提示词里注入多少条群聊事件
    int diaryInjectCount = 0;
    QString systemPrompt;
    QString systemRules;

    // 只在配置文件里改，界面上不显示
    AdvancedConfig advanced;

    static Config Defaults();
    static Config Load(const QString &path);
    bool Save(const QString &path) const;
};
