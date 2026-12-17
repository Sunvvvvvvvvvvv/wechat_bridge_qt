#include "config.h"

#include "storage.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonObject>

namespace
{
// 把 JSON 中的配置覆盖到 cfg 上；缺失的键保留 cfg 当前值（默认来自 :/config.json）
void ApplyConfigObject(const QJsonObject &obj, Config *cfg)
{
    if (obj.isEmpty())
        return;
    cfg->interval = obj.value(QStringLiteral("interval")).toDouble(cfg->interval);
    const QString title = obj.value(QStringLiteral("window_title")).toString();
    if (!title.isEmpty())
        cfg->windowTitle = title;
    if (obj.contains(QStringLiteral("window_process"))) {
        cfg->windowProcesses.clear();
        const QJsonArray arr = obj.value(QStringLiteral("window_process")).toArray();
        for (int i = 0; i < arr.size(); ++i) {
            const QString item = arr.at(i).toString().trimmed();
            if (!item.isEmpty())
                cfg->windowProcesses.append(item);
        }
    }
    if (obj.contains(QStringLiteral("allowed_chats"))) {
        cfg->allowedChats.clear();
        const QJsonArray arr = obj.value(QStringLiteral("allowed_chats")).toArray();
        for (int i = 0; i < arr.size(); ++i) {
            const QString item = arr.at(i).toString();
            if (!item.isEmpty())
                cfg->allowedChats.append(item);
        }
    }

    cfg->confirmDelayMs = obj.value(QStringLiteral("confirm_delay_ms")).toInt(cfg->confirmDelayMs);
    cfg->coveredPercent = obj.value(QStringLiteral("covered_percent")).toInt(cfg->coveredPercent);
    cfg->headSimilarityPercent = obj.value(QStringLiteral("head_similarity_percent"))
                                     .toInt(cfg->headSimilarityPercent);
    cfg->echoMinutes = obj.value(QStringLiteral("echo_minutes")).toInt(cfg->echoMinutes);
    cfg->recentSentLimit = obj.value(QStringLiteral("recent_sent_limit")).toInt(cfg->recentSentLimit);
    cfg->sendTickMs = obj.value(QStringLiteral("send_tick_ms")).toInt(cfg->sendTickMs);
    cfg->sendWaitMs = obj.value(QStringLiteral("send_wait_ms")).toInt(cfg->sendWaitMs);
    cfg->userIdleMs = obj.value(QStringLiteral("user_idle_ms")).toInt(cfg->userIdleMs);
    cfg->idleSlowSeconds = obj.value(QStringLiteral("idle_slow_seconds")).toInt(cfg->idleSlowSeconds);
    cfg->idleSlowFactor = obj.value(QStringLiteral("idle_slow_factor")).toInt(cfg->idleSlowFactor);
    cfg->idleDeepSeconds = obj.value(QStringLiteral("idle_deep_seconds")).toInt(cfg->idleDeepSeconds);
    cfg->idleDeepFactor = obj.value(QStringLiteral("idle_deep_factor")).toInt(cfg->idleDeepFactor);

    cfg->modelEnabled = obj.value(QStringLiteral("model_enabled")).toBool(cfg->modelEnabled);
    const QString base = obj.value(QStringLiteral("api_base")).toString();
    if (!base.isEmpty())
        cfg->apiBase = base;
    const QString model = obj.value(QStringLiteral("model_name")).toString();
    if (!model.isEmpty())
        cfg->modelName = model;
    // 允许显式清空以禁用思考模型，所以不用“非空才覆盖”的写法
    cfg->reasoningModel = obj.value(QStringLiteral("reasoning_model"))
                              .toString(cfg->reasoningModel);
    cfg->apiKey = obj.value(QStringLiteral("api_key")).toString();
    cfg->temperature = obj.value(QStringLiteral("temperature")).toDouble(cfg->temperature);
    cfg->historyLimit = obj.value(QStringLiteral("history_limit")).toInt(cfg->historyLimit);
    cfg->maxReplyChars = obj.value(QStringLiteral("max_reply_chars")).toInt(cfg->maxReplyChars);
    cfg->modelPollMs = obj.value(QStringLiteral("model_poll_ms")).toInt(cfg->modelPollMs);
    cfg->requestTimeoutMs = obj.value(QStringLiteral("request_timeout_ms"))
                                .toInt(cfg->requestTimeoutMs);
    cfg->replyDelayMinMs = obj.value(QStringLiteral("reply_delay_min_ms")).toInt(cfg->replyDelayMinMs);
    cfg->replyDelayMaxMs = obj.value(QStringLiteral("reply_delay_max_ms")).toInt(cfg->replyDelayMaxMs);
    const QString bot = obj.value(QStringLiteral("bot_name")).toString();
    if (!bot.isEmpty())
        cfg->botName = bot;
    cfg->ownerName = obj.value(QStringLiteral("owner_name")).toString();
    cfg->memoryEnabled = obj.value(QStringLiteral("memory_enabled")).toBool(cfg->memoryEnabled);
    cfg->modelLog = obj.value(QStringLiteral("model_log")).toBool(cfg->modelLog);
    cfg->memoryMaxFacts = obj.value(QStringLiteral("memory_max_facts")).toInt(cfg->memoryMaxFacts);
    cfg->memoryFactChars = obj.value(QStringLiteral("memory_fact_chars"))
                               .toInt(cfg->memoryFactChars);
    cfg->diaryInjectCount = obj.value(QStringLiteral("diary_inject_count"))
                                .toInt(cfg->diaryInjectCount);
    const QString prompt = obj.value(QStringLiteral("system_prompt")).toString();
    if (!prompt.isEmpty())
        cfg->systemPrompt = prompt;
    const QString rules = obj.value(QStringLiteral("system_rules")).toString();
    if (!rules.isEmpty())
        cfg->systemRules = rules;

    const QJsonObject adv = obj.value(QStringLiteral("advanced")).toObject();
    AdvancedConfig &a = cfg->advanced;
    a.scanIntervalMs = adv.value(QStringLiteral("scan_interval_ms")).toInt(a.scanIntervalMs);
    a.switchSettleMs = adv.value(QStringLiteral("switch_settle_ms")).toInt(a.switchSettleMs);
    a.clickDelayMs = adv.value(QStringLiteral("click_delay_ms")).toInt(a.clickDelayMs);
    a.echoGuardMs = adv.value(QStringLiteral("echo_guard_ms")).toInt(a.echoGuardMs);
    a.retryBaseMs = adv.value(QStringLiteral("retry_base_ms")).toInt(a.retryBaseMs);
    a.retryMaxMs = adv.value(QStringLiteral("retry_max_ms")).toInt(a.retryMaxMs);
    a.watchdogMs = adv.value(QStringLiteral("watchdog_ms")).toInt(a.watchdogMs);
    a.hwndCacheMs = adv.value(QStringLiteral("hwnd_cache_ms")).toInt(a.hwndCacheMs);
    a.diagLogMs = adv.value(QStringLiteral("diag_log_ms")).toInt(a.diagLogMs);
    a.pendingMaxPerChat = adv.value(QStringLiteral("pending_max_per_chat")).toInt(a.pendingMaxPerChat);
    a.pendingMaxChats = adv.value(QStringLiteral("pending_max_chats")).toInt(a.pendingMaxChats);
    a.introCooldownMs = adv.value(QStringLiteral("intro_cooldown_ms")).toInt(a.introCooldownMs);
    a.modelRetryMs = adv.value(QStringLiteral("model_retry_ms")).toInt(a.modelRetryMs);
    a.compactEveryMsgs = adv.value(QStringLiteral("compact_every_msgs")).toInt(a.compactEveryMsgs);
    a.compactFactsMax = adv.value(QStringLiteral("compact_facts_max")).toInt(a.compactFactsMax);
    a.compactLongMemoryMax = adv.value(QStringLiteral("compact_long_memory_max"))
                                 .toInt(a.compactLongMemoryMax);
    a.compactSelfEveryMsgs = adv.value(QStringLiteral("compact_self_every_msgs"))
                                 .toInt(a.compactSelfEveryMsgs);
    a.compactSelfOwnerMax = adv.value(QStringLiteral("compact_self_owner_max"))
                                .toInt(a.compactSelfOwnerMax);
    a.compactPatrolMinutes = adv.value(QStringLiteral("compact_patrol_minutes"))
                                 .toInt(a.compactPatrolMinutes);
    a.compactIdleDays =
        adv.value(QStringLiteral("compact_idle_days")).toInt(a.compactIdleDays);
    a.compactPatrolIdleMinutes = adv.value(QStringLiteral("compact_patrol_idle_minutes"))
                                     .toInt(a.compactPatrolIdleMinutes);
    a.replyDecisionEnabled =
        adv.value(QStringLiteral("reply_decision_enabled")).toBool(a.replyDecisionEnabled);
    a.skipEmojiOnly = adv.value(QStringLiteral("skip_emoji_only")).toBool(a.skipEmojiOnly);
    a.skipSystemNotices =
        adv.value(QStringLiteral("skip_system_notices")).toBool(a.skipSystemNotices);
    a.logMaxBytes = qint64(adv.value(QStringLiteral("log_max_bytes")).toDouble(a.logMaxBytes));
    a.inboxMaxBytes = qint64(adv.value(QStringLiteral("inbox_max_bytes")).toDouble(a.inboxMaxBytes));
    a.rotateCheckLines = adv.value(QStringLiteral("rotate_check_lines")).toInt(a.rotateCheckLines);
    a.ownerMaxLines = adv.value(QStringLiteral("owner_max_lines")).toInt(a.ownerMaxLines);
    a.diaryMaxLines = adv.value(QStringLiteral("diary_max_lines")).toInt(a.diaryMaxLines);
    a.ownerAllMemorySessions =
        adv.value(QStringLiteral("owner_all_memory_sessions")).toInt(a.ownerAllMemorySessions);
    a.ownerAllMemoryFacts =
        adv.value(QStringLiteral("owner_all_memory_facts")).toInt(a.ownerAllMemoryFacts);
    a.ownerAllMemoryLong =
        adv.value(QStringLiteral("owner_all_memory_long")).toInt(a.ownerAllMemoryLong);
    a.recallBudget = adv.value(QStringLiteral("recall_budget")).toInt(a.recallBudget);
    a.moodLifeSecs = adv.value(QStringLiteral("mood_life_secs")).toInt(a.moodLifeSecs);
    a.transcriptKeepLines =
        adv.value(QStringLiteral("transcript_keep_lines")).toInt(a.transcriptKeepLines);
    a.sentKeepLines = adv.value(QStringLiteral("sent_keep_lines")).toInt(a.sentKeepLines);
    a.tombstoneDays = adv.value(QStringLiteral("tombstone_days")).toInt(a.tombstoneDays);
    a.dedupWindowMs = adv.value(QStringLiteral("dedup_window_ms")).toInt(a.dedupWindowMs);
    a.directiveExpireMs =
        adv.value(QStringLiteral("directive_expire_ms")).toInt(a.directiveExpireMs);
    a.echoSimilarityPercent = adv.value(QStringLiteral("echo_similarity_percent"))
                                  .toInt(a.echoSimilarityPercent);
    a.leftEdgePercent = adv.value(QStringLiteral("left_edge_percent")).toInt(a.leftEdgePercent);
    a.rightEdgePercent = adv.value(QStringLiteral("right_edge_percent")).toInt(a.rightEdgePercent);
    a.rowMinPercent = adv.value(QStringLiteral("row_min_percent")).toInt(a.rowMinPercent);
    a.rowMaxPercent = adv.value(QStringLiteral("row_max_percent")).toInt(a.rowMaxPercent);
    a.nicknameMaxPercent =
        adv.value(QStringLiteral("nickname_max_percent")).toInt(a.nicknameMaxPercent);
    a.nicknameGapPercent =
        adv.value(QStringLiteral("nickname_gap_percent")).toInt(a.nicknameGapPercent);
    a.nicknameBelowPercent =
        adv.value(QStringLiteral("nickname_below_percent")).toInt(a.nicknameBelowPercent);
    a.sessionEnglishFontPercent =
        adv.value(QStringLiteral("session_english_font_percent")).toInt(a.sessionEnglishFontPercent);
    a.maxReplyRetries = adv.value(QStringLiteral("max_reply_retries")).toInt(a.maxReplyRetries);
    a.sendRetryLimit = adv.value(QStringLiteral("send_retry_limit")).toInt(a.sendRetryLimit);
    a.mergeWaitMarginMs =
        adv.value(QStringLiteral("merge_wait_margin_ms")).toInt(a.mergeWaitMarginMs);
    a.mergeWaitMinMs = adv.value(QStringLiteral("merge_wait_min_ms")).toInt(a.mergeWaitMinMs);
    a.mergeWaitMaxMs = adv.value(QStringLiteral("merge_wait_max_ms")).toInt(a.mergeWaitMaxMs);
    a.proactiveChatEnabled =
        adv.value(QStringLiteral("proactive_chat_enabled")).toBool(a.proactiveChatEnabled);
    a.proactiveIdleMinMinutes =
        adv.value(QStringLiteral("proactive_idle_min_minutes")).toInt(a.proactiveIdleMinMinutes);
    a.proactiveIdleMaxMinutes =
        adv.value(QStringLiteral("proactive_idle_max_minutes")).toInt(a.proactiveIdleMaxMinutes);
    a.proactiveMaxPerDay =
        adv.value(QStringLiteral("proactive_max_per_day")).toInt(a.proactiveMaxPerDay);
    a.proactiveQuietStartHour =
        adv.value(QStringLiteral("proactive_quiet_start_hour")).toInt(a.proactiveQuietStartHour);
    a.proactiveQuietEndHour =
        adv.value(QStringLiteral("proactive_quiet_end_hour")).toInt(a.proactiveQuietEndHour);
    a.proactiveCheckSeconds =
        adv.value(QStringLiteral("proactive_check_seconds")).toInt(a.proactiveCheckSeconds);
}
}

Config Config::Defaults()
{
    Config cfg;
    // 默认配置统一维护在 data/config.json，构建时以资源 :/config.json 嵌入
    ApplyConfigObject(Storage::LoadObject(QStringLiteral(":/config.json")), &cfg);
    return cfg;
}

Config Config::Load(const QString &path)
{
    Config cfg = Defaults();
    if (!QFile::exists(path)) {
        cfg.Save(path);
        return cfg;
    }
    const QJsonObject obj = Storage::LoadObject(path);
    ApplyConfigObject(obj, &cfg);
    // 旧版默认规则把记忆 schema 写死在规则里，升级为精简版，由程序按记忆开关动态拼接
    if (cfg.systemRules.contains(QStringLiteral("没有新内容时对应数组用空数组"))
        && cfg.systemRules.contains(QStringLiteral("关于对方的长期记忆")))
        cfg.systemRules = Defaults().systemRules;
    return cfg;
}

bool Config::Save(const QString &path) const
{
    QJsonObject obj;
    obj.insert(QStringLiteral("interval"), interval);
    obj.insert(QStringLiteral("window_title"), windowTitle);
    QJsonArray processes;
    for (int i = 0; i < windowProcesses.size(); ++i)
        processes.append(windowProcesses.at(i));
    obj.insert(QStringLiteral("window_process"), processes);
    QJsonArray chats;
    for (int i = 0; i < allowedChats.size(); ++i)
        chats.append(allowedChats.at(i));
    obj.insert(QStringLiteral("allowed_chats"), chats);

    obj.insert(QStringLiteral("confirm_delay_ms"), confirmDelayMs);
    obj.insert(QStringLiteral("covered_percent"), coveredPercent);
    obj.insert(QStringLiteral("head_similarity_percent"), headSimilarityPercent);
    obj.insert(QStringLiteral("echo_minutes"), echoMinutes);
    obj.insert(QStringLiteral("recent_sent_limit"), recentSentLimit);
    obj.insert(QStringLiteral("send_tick_ms"), sendTickMs);
    obj.insert(QStringLiteral("send_wait_ms"), sendWaitMs);
    obj.insert(QStringLiteral("user_idle_ms"), userIdleMs);
    obj.insert(QStringLiteral("idle_slow_seconds"), idleSlowSeconds);
    obj.insert(QStringLiteral("idle_slow_factor"), idleSlowFactor);
    obj.insert(QStringLiteral("idle_deep_seconds"), idleDeepSeconds);
    obj.insert(QStringLiteral("idle_deep_factor"), idleDeepFactor);

    obj.insert(QStringLiteral("model_enabled"), modelEnabled);
    obj.insert(QStringLiteral("api_base"), apiBase);
    obj.insert(QStringLiteral("model_name"), modelName);
    obj.insert(QStringLiteral("reasoning_model"), reasoningModel);
    obj.insert(QStringLiteral("api_key"), apiKey);
    obj.insert(QStringLiteral("temperature"), temperature);
    obj.insert(QStringLiteral("history_limit"), historyLimit);
    obj.insert(QStringLiteral("max_reply_chars"), maxReplyChars);
    obj.insert(QStringLiteral("model_poll_ms"), modelPollMs);
    obj.insert(QStringLiteral("request_timeout_ms"), requestTimeoutMs);
    obj.insert(QStringLiteral("reply_delay_min_ms"), replyDelayMinMs);
    obj.insert(QStringLiteral("reply_delay_max_ms"), replyDelayMaxMs);
    obj.insert(QStringLiteral("bot_name"), botName);
    obj.insert(QStringLiteral("owner_name"), ownerName);
    obj.insert(QStringLiteral("memory_enabled"), memoryEnabled);
    obj.insert(QStringLiteral("model_log"), modelLog);
    obj.insert(QStringLiteral("memory_max_facts"), memoryMaxFacts);
    obj.insert(QStringLiteral("memory_fact_chars"), memoryFactChars);
    obj.insert(QStringLiteral("diary_inject_count"), diaryInjectCount);
    obj.insert(QStringLiteral("system_prompt"), systemPrompt);
    obj.insert(QStringLiteral("system_rules"), systemRules);

    // 内部调参项，界面上不显示，需要手动改这里
    QJsonObject adv;
    adv.insert(QStringLiteral("scan_interval_ms"), advanced.scanIntervalMs);
    adv.insert(QStringLiteral("switch_settle_ms"), advanced.switchSettleMs);
    adv.insert(QStringLiteral("click_delay_ms"), advanced.clickDelayMs);
    adv.insert(QStringLiteral("echo_guard_ms"), advanced.echoGuardMs);
    adv.insert(QStringLiteral("retry_base_ms"), advanced.retryBaseMs);
    adv.insert(QStringLiteral("retry_max_ms"), advanced.retryMaxMs);
    adv.insert(QStringLiteral("watchdog_ms"), advanced.watchdogMs);
    adv.insert(QStringLiteral("hwnd_cache_ms"), advanced.hwndCacheMs);
    adv.insert(QStringLiteral("diag_log_ms"), advanced.diagLogMs);
    adv.insert(QStringLiteral("pending_max_per_chat"), advanced.pendingMaxPerChat);
    adv.insert(QStringLiteral("pending_max_chats"), advanced.pendingMaxChats);
    adv.insert(QStringLiteral("intro_cooldown_ms"), advanced.introCooldownMs);
    adv.insert(QStringLiteral("model_retry_ms"), advanced.modelRetryMs);
    adv.insert(QStringLiteral("compact_every_msgs"), advanced.compactEveryMsgs);
    adv.insert(QStringLiteral("compact_facts_max"), advanced.compactFactsMax);
    adv.insert(QStringLiteral("compact_long_memory_max"), advanced.compactLongMemoryMax);
    adv.insert(QStringLiteral("compact_self_every_msgs"), advanced.compactSelfEveryMsgs);
    adv.insert(QStringLiteral("compact_self_owner_max"), advanced.compactSelfOwnerMax);
    adv.insert(QStringLiteral("compact_patrol_minutes"), advanced.compactPatrolMinutes);
    adv.insert(QStringLiteral("compact_idle_days"), advanced.compactIdleDays);
    adv.insert(QStringLiteral("compact_patrol_idle_minutes"), advanced.compactPatrolIdleMinutes);
    adv.insert(QStringLiteral("reply_decision_enabled"), advanced.replyDecisionEnabled);
    adv.insert(QStringLiteral("skip_emoji_only"), advanced.skipEmojiOnly);
    adv.insert(QStringLiteral("skip_system_notices"), advanced.skipSystemNotices);
    adv.insert(QStringLiteral("log_max_bytes"), double(advanced.logMaxBytes));
    adv.insert(QStringLiteral("inbox_max_bytes"), double(advanced.inboxMaxBytes));
    adv.insert(QStringLiteral("rotate_check_lines"), advanced.rotateCheckLines);
    adv.insert(QStringLiteral("owner_max_lines"), advanced.ownerMaxLines);
    adv.insert(QStringLiteral("diary_max_lines"), advanced.diaryMaxLines);
    adv.insert(QStringLiteral("owner_all_memory_sessions"), advanced.ownerAllMemorySessions);
    adv.insert(QStringLiteral("owner_all_memory_facts"), advanced.ownerAllMemoryFacts);
    adv.insert(QStringLiteral("owner_all_memory_long"), advanced.ownerAllMemoryLong);
    adv.insert(QStringLiteral("recall_budget"), advanced.recallBudget);
    adv.insert(QStringLiteral("mood_life_secs"), advanced.moodLifeSecs);
    adv.insert(QStringLiteral("transcript_keep_lines"), advanced.transcriptKeepLines);
    adv.insert(QStringLiteral("sent_keep_lines"), advanced.sentKeepLines);
    adv.insert(QStringLiteral("tombstone_days"), advanced.tombstoneDays);
    adv.insert(QStringLiteral("dedup_window_ms"), advanced.dedupWindowMs);
    adv.insert(QStringLiteral("directive_expire_ms"), advanced.directiveExpireMs);
    adv.insert(QStringLiteral("echo_similarity_percent"), advanced.echoSimilarityPercent);
    adv.insert(QStringLiteral("left_edge_percent"), advanced.leftEdgePercent);
    adv.insert(QStringLiteral("right_edge_percent"), advanced.rightEdgePercent);
    adv.insert(QStringLiteral("row_min_percent"), advanced.rowMinPercent);
    adv.insert(QStringLiteral("row_max_percent"), advanced.rowMaxPercent);
    adv.insert(QStringLiteral("nickname_max_percent"), advanced.nicknameMaxPercent);
    adv.insert(QStringLiteral("nickname_gap_percent"), advanced.nicknameGapPercent);
    adv.insert(QStringLiteral("nickname_below_percent"), advanced.nicknameBelowPercent);
    adv.insert(QStringLiteral("session_english_font_percent"), advanced.sessionEnglishFontPercent);
    adv.insert(QStringLiteral("max_reply_retries"), advanced.maxReplyRetries);
    adv.insert(QStringLiteral("send_retry_limit"), advanced.sendRetryLimit);
    adv.insert(QStringLiteral("merge_wait_margin_ms"), advanced.mergeWaitMarginMs);
    adv.insert(QStringLiteral("merge_wait_min_ms"), advanced.mergeWaitMinMs);
    adv.insert(QStringLiteral("merge_wait_max_ms"), advanced.mergeWaitMaxMs);
    adv.insert(QStringLiteral("proactive_chat_enabled"), advanced.proactiveChatEnabled);
    adv.insert(QStringLiteral("proactive_idle_min_minutes"), advanced.proactiveIdleMinMinutes);
    adv.insert(QStringLiteral("proactive_idle_max_minutes"), advanced.proactiveIdleMaxMinutes);
    adv.insert(QStringLiteral("proactive_max_per_day"), advanced.proactiveMaxPerDay);
    adv.insert(QStringLiteral("proactive_quiet_start_hour"), advanced.proactiveQuietStartHour);
    adv.insert(QStringLiteral("proactive_quiet_end_hour"), advanced.proactiveQuietEndHour);
    adv.insert(QStringLiteral("proactive_check_seconds"), advanced.proactiveCheckSeconds);
    obj.insert(QStringLiteral("advanced"), adv);
    Storage::SaveObject(path, obj);
    return true;
}
