#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

#include "config.h"

// 私聊里模型识别出来的一条言行禁忌变更
struct RuleDraft
{
    QString action;  // add / remove
    QString key;     // 规则短标识，同 key 覆盖
    QString scope;   // chat / groups / all
    QString chat;    // scope=chat 时的群名
    QString rule;    // 规则内容
};

// 主人在界面私聊下的即时传话指令：马上去指定会话说这句话
struct SendDraft
{
    QString chat;
    QString text;
};

// 记忆模块：会话记忆、共享大脑、原始观测、检索与压缩全部集中在这里。
// 只依赖 Qt Core、Storage、MessageParser 与 Config，不依赖界面/网络，便于整体移植。
//
// 会话文件 memory/<会话>.json：
//   chat / created / intro / mood / mood_time / msg_count / compact_at / updated
//   facts / self_facts：条目对象 {text, created_at, updated_at, source, trust, status}
//                       trust: owner/private/group；status=retired 表示已忘记
//                       （读取时兼容旧的纯字符串数组）
//   diary：[{text, time, group}]
//   sent：最近自己发过的话，只做回声过滤
//   long_memory：压缩后的长期记忆，字符串数组
// 共享大脑 memory/_self.json：
//   owner_base / owner / rules / owner_chat / self_msg_count / mood / mood_time
class MemoryStore
{
public:
    explicit MemoryStore(const Config &cfg = Config());

    void SetConfig(const Config &cfg);

    // ---- 路径与白名单 ----
    static QString Dir();
    static QString SelfPath();
    // 启动时把共享大脑备份为 _self.json.bak，主人心智的兜底
    static void BackupSoul();
    QString Path(const QString &chat) const;
    bool Allowed(const QString &chat) const;

    // ---- 会话记忆：读取 ----
    QJsonObject Session(const QString &chat) const;
    void EnsureSession(const QString &chat) const;
    QString FreshGlobalMood() const;
    QStringList SentTexts(const QString &chat) const;
    bool IntroSent(const QString &chat) const;
    void MarkIntroSent(const QString &chat) const;

    // ---- 会话记忆：写入 ----
    void AppendSent(const QString &chat, const QString &text, int keep = 20) const;
    // 结构化对话记录：role 在落盘时就确定（other/self），提示词历史与角色区分都用它
    void AppendTranscript(const QString &chat, const QString &role, const QString &text) const;
    QList<QJsonObject> RecentTranscript(const QString &chat, int maxLines) const;
    QString TranscriptPath(const QString &chat) const;
    // 一次回复结束后统一落盘：心情、事实、自身事实、事件
    void SaveReply(const QString &chat, const QString &mood, const QStringList &facts,
                   const QStringList &selfFacts, const QString &event, bool group) const;
    // 清掉某个会话当前生效的心情（界面“重置心情”用）
    void ClearSessionMood(const QString &chat) const;
    // 忘记：软删除命中的事实/事件/长期记忆；chat 为空时扫描所有会话
    // includeSoul=true 时同时处理共享大脑（永远不会动 owner_base）
    int ForgetFacts(const QString &chat, const QStringList &targets, bool includeSoul) const;

    // ---- 提示词里可注入的记忆块 ----
    // budget 为本次记忆注入允许使用的字符上限，<=0 时沿用 advanced.recallBudget
    QString OwnerProfile(int budget = -1) const;
    // 本会话长期记忆：压缩后很少变化，放在提示词前部提高前缀缓存命中
    QString SessionLongMemory(const QString &chat, int budget = -1) const;
    // 本会话动态记忆：心情与近期事实，变化频繁，放在提示词末尾
    QString SessionDynamicRecall(const QString &chat, int budget = -1) const;
    // 私聊跨会话检索：按最近话题/会话名命中，只带相关会话
    QString CrossSessionRecall(const QString &query, int budget = -1) const;
    QJsonArray RecentEvents(int maxLines) const;
    QString RulesFor(const QString &chat, bool isGroup) const;

    // ---- 界面专用的禁忌表操作（UI 只调接口，不直接碰 _self.json 的字段格式）----
    // key 规范化：与记忆层合并/匹配逻辑保持同一套规则
    static QString NormalizeRuleKey(const QString &key);
    static QJsonArray RulesAll();
    // 新增/编辑禁忌；oldKey 非空表示编辑（先移除旧标识再按新标识落位），返回是否成功
    static bool UpsertRule(const QString &oldKey, const QString &key, const QString &scope,
                           const QString &chat, const QString &rule);
    static bool ToggleRule(const QString &key);
    static bool DeleteRule(const QString &key);

    // ---- 共享大脑 ----
    QJsonObject Soul() const;
    QJsonArray RecentOwnerLines(int maxLines) const;
    void AppendOwnerLine(const QString &role, const QString &text, bool proactive = false) const;
    // 返回本次实际落盘的言行禁忌变更描述，供界面日志反馈（空列表 = 没有变化）
    QStringList ApplyOwnerLearning(const QStringList &owner, const QList<RuleDraft> &rules,
                                   const QString &mood) const;
    int OwnerCap() const;
    int OwnerKeep() const;

    // ---- 压缩 ----
    bool ShouldCompactSession(const QString &chat) const;
    QString BuildSessionCompactPrompt(const QString &chat) const;
    bool ApplySessionCompact(const QString &chat, const QString &content,
                             QString *log = nullptr) const;
    bool ShouldCompactSoul() const;
    QString BuildSoulCompactPrompt() const;
    bool ApplySoulCompact(const QString &content, QString *log = nullptr) const;

    // ---- 巡检：返回最久未活跃、需要整理的会话文件名 ----
    QString PickPatrolSession(int idleDays, const QSet<QString> &skip) const;

    // ---- 通用工具 ----
    // 语义事实合并：完全相同的丢弃；开头主语一致且高度相似时保留更完整的一条，
    // 并把条目移到末尾表示“最近更新”。trust 标记来源可信度：owner/private/group/mixed
    static void MergeFact(const QString &fact, const QString &source, const QString &trust,
                          QJsonArray *items);
    static bool IsActive(const QJsonValue &value);
    static QString FactText(const QJsonValue &value);
    static QJsonObject ParseObject(const QString &raw, bool *ok = nullptr);
    static QString Timestamp();
    static QString Squeeze(const QString &text);

private:
    Config m_cfg;
};
