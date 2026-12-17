#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QList>
#include <QObject>
#include <QStringList>

#include "config.h"
#include "memorystore.h"

class QNetworkAccessManager;
class QNetworkReply;
class QTimer;

// 同一会话连续的多条待回复消息
struct PendingGroup
{
    QString chat;
    QStringList texts;
    // 群聊：一批消息可能有多个人发言，由模型判断哪些需要回应
    bool group = false;
};

// 一次模型请求的业务类型：解析与落盘按此分发，杜绝布尔标志的非法组合
enum class RequestKind
{
    GroupChat,      // 群聊/微信私聊自动回复
    OwnerChat,      // 界面私聊（本体）
    Intro,          // 自我介绍
    CompactSession, // 单会话记忆整理
    CompactSoul,    // 共享大脑整理
    Test            // 连接测试
};

// 延迟发送的回复：生成成功后先挂起，按拟人节奏发出时统一落盘
struct DelayedReply
{
    QString chat;
    QString text;
    QString mood;
    QStringList facts;
    QStringList selfFacts;
    QString diary;
    bool group = false;
    int consumed = 0;
};

// 模型工作器：进程内消息 -> 大模型 -> 回复信号
class ModelWorker : public QObject
{
    Q_OBJECT

public:
    explicit ModelWorker(QObject *parent = nullptr);

    void ApplyConfig(const Config &cfg);
    void Start();
    void Stop();
    // 用临时配置测试连接，测试结束自动恢复原配置，不影响正在排队的聊天消息
    void TestConnection(const Config &testCfg);

public slots:
    void OnMessage(const QString &chat, const QString &text, bool oneByOne);
    void RequestIntro(const QString &chat, bool group);
    // 界面里直接和角色对话（不经过微信）
    void SendOwnerChat(const QString &text);
    // 切到界面私聊页：如果已经冷场很久，可以让角色主动找话题
    void OnOwnerChatEntered();
    // 巡检或空闲时整理某个会话的记忆（被打断/忙碌时自行放弃）
    void RequestCompact(const QString &chat);
    // 采集侧回执某条回复是否真正发出，据此决定写记忆与写日志
    void OnReplyDelivered(const QString &chat, const QString &text, bool sent);

signals:
    void LogLine(const QString &line);
    void StatusChanged(const QString &text);
    void ReplyReady(const QString &chat, const QString &text, int consumed);
    // 判断这轮不需要回复：只回执消费数量，不产生消息
    void ReplySkipped(const QString &chat, int consumed, const QString &reason);
    // 主人在界面私聊下的即时传话：交给发送队列，等切到目标会话自动发出
    void DirectiveReady(const QString &chat, const QString &text);
    void IntroFailed(const QString &chat);
    void OwnerChatReply(const QString &text, bool ok, const QString &error);
    // 界面私聊里角色主动找本人说话
    void OwnerChatProactive(const QString &text);
    // 完整的一次模型交互（开启 modelLog 时才发出）
    void ModelExchange(const QString &text);
    // 记忆整理结束：失败时采集侧会把该会话从“本轮已尝试”里移除，下次巡检再试
    void CompactFinished(const QString &chat);

private slots:
    void FlushPending();
    void OnReplyFinished(QNetworkReply *reply);
    void OnDelayElapsed();
    void CheckProactive();

private:
    void ProcessNext();
    void FinishGroup();
    void DropCurrent();
    void DropQueue();
    // 真正发起一次私聊回复请求
    void StartOwnerChat(const QString &text);
    // 主动找本人聊一句（不依赖用户先发消息）
    void StartOwnerProactive();
    void ScheduleProactive(qint64 now);
    qint64 OwnerLastActivityMs() const;
    bool HasUnansweredProactive() const;
    int ProactiveCountToday() const;
    bool IsQuietHour() const;
    QString BuildOwnerProactivePrompt(QJsonArray *context) const;
    // 本地硬规则：明显的表情/符号、系统提示，不调用模型直接不回复
    bool ShouldIgnoreLocally(const PendingGroup &group, QString *reason) const;
    void SendRequest(const QString &userPrompt, RequestKind kind,
                     const QJsonArray &context = QJsonArray(),
                     const QString &systemExtra = QString());
    void PostBody();
    void RetryRequest();
    void EndTestConfig();
    QString BuildSystemPrompt() const;
    // 外置提示词模板（data/prompts/<name>.md），缺失时返回空串
    QString PromptTemplate(const QString &name) const;
    QString BuildUserPrompt(const PendingGroup &group, QJsonArray *context,
                            QString *systemExtra);
    QString BuildIntroPrompt() const;
    QString BuildOwnerPrompt(const QString &text, QJsonArray *context) const;
    QString OwnerContextMessages(QJsonArray *context) const;
    bool ParseReply(const QString &raw, QString *reply, QString *mood, QStringList *facts,
                    QStringList *selfFacts, QString *diary,
                    QStringList *owner = nullptr,
                    QList<RuleDraft> *rules = nullptr,
                    QStringList *forget = nullptr,
                    SendDraft *send = nullptr) const;
    QString CleanReply(const QString &raw) const;
    QString ApiKey() const;
    // 看门狗：模型在忙、却没有在途请求也没有待发送内容，说明卡住了
    void CheckStuck();
    // 记忆提纯：事实/累计消息达到阈值后，空闲时调用一次模型压缩
    void MaybeCompactMemory(const QString &chat);
    bool ApplyCompactResult(const QString &content);
    QString BuildCompactPrompt(const QString &chat) const;
    // 共享大脑（_self.json）提纯：阈值更宽松，避免主人记忆无限累加
    void MaybeCompactSelfMemory();
    void RequestCompactSelf();
    bool ApplySelfCompactResult(const QString &content);
    QString BuildSelfCompactPrompt() const;

    Config m_config;
    // 所有记忆读写、检索、压缩都走这里，便于整体移植
    MemoryStore m_memory;
    QNetworkAccessManager *m_net;
    QNetworkReply *m_reply;
    QTimer *m_timer;
    QTimer *m_delayTimer;
    QTimer *m_watchdog;
    QTimer *m_retryTimer;
    QTimer *m_proactiveTimer;
    qint64 m_busySince = 0;
    // 当前 OwnerChat 请求是否属于主动聊天
    bool m_ownerProactive = false;
    qint64 m_ownerLastActivity = 0;
    qint64 m_proactiveNextAt = 0;
    QList<PendingGroup> m_queue;
    PendingGroup m_current;
    QString m_bufferChat;
    QStringList m_bufferTexts;
    bool m_bufferGroup = false;
    qint64 m_bufferSince;
    // 每个会话历史窗口的起始消息标识：窗口未满或批量裁剪前保持起点不变，
    // 让相邻请求尽量共享同一段前缀
    QHash<QString, QString> m_historyAnchor;
    // 延迟发送的回复（拟人节奏），整体作为一个单元清空与落盘
    DelayedReply m_delay;
    // 等采集侧确认发送成功的附带记忆内容（按生成顺序匹配）
    struct PendingSave
    {
        QString chat;
        QString text;
        QString mood;
        QStringList facts;
        QStringList selfFacts;
        QString diary;
        bool group = false;
    };
    QList<PendingSave> m_pendingSaves;

    bool m_running;
    bool m_busy;
    // 当前在途请求的类型；空闲时恢复为 GroupChat
    RequestKind m_kind = RequestKind::GroupChat;
    QString m_introChat;
    bool m_introGroup = false;
    QString m_compactChat;
    // 模型正忙（例如正在整理记忆）时，主人新发的私聊先排队，忙完依次处理
    QStringList m_ownerQueue;
    // 刚发出的主动消息还没等到本人回应时不再连发
    bool m_proactivePendingReply = false;
    // 重试时恢复 m_kind 用
    RequestKind m_retryKind = RequestKind::GroupChat;
    bool m_warnedKey;

    QByteArray m_lastBody;
    // 仅开启 modelLog 时保存当前请求的快照，关闭时始终为空
    QString m_pendingExchange;
    qint64 m_requestAt = 0;
    // 测试连接期间临时覆盖配置，结束后恢复
    bool m_inTest = false;
    Config m_testSavedConfig;
    // 本次请求用的是思考模型：超时放宽，且不发采样参数
    bool m_reasoningRequest = false;
    int m_retryLeft;
};
