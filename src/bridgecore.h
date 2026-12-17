#pragma once

#include <QObject>
#include <QImage>
#include <QHash>
#include <QMap>
#include <QSet>
#include <QStringList>
#include <QList>
#include <QPair>
#include <QJsonObject>
#include <atomic>

#include "config.h"
#include "memorystore.h"
#include "screenlayout.h"
#include "ocrengine.h"

class QTimer;

// 监控主循环：截图 OCR 读取、待回复排队、队列发送
class BridgeCore : public QObject
{
    Q_OBJECT

public:
    explicit BridgeCore(QObject *parent = nullptr);
    ~BridgeCore() override;

    // 可从 UI 线程直接调用：打断正在进行的截图/OCR/发送，让 Stop 尽快生效
    void RequestAbort();

public slots:
    void Start(double interval);
    void Stop();
    void ScanChatList();
    void SendTextNow(const QString &text);
    void SendTextNowConfirmed(const QString &text);
    void ReceiveReply(const QString &chat, const QString &text, int consumed);
    // 主人在界面私聊下的即时传话：入发送队列，等目标会话窗口被打开时自动发出
    void ReceiveDirective(const QString &chat, const QString &text);
    void OnIntroFailed(const QString &chat);
    // 模型线程回执记忆整理结果：失败时解除“已尝试”标记，下次巡检重试
    void OnCompactFinished(const QString &chat);
    // 模型判断这轮不需要回复：只扣减在途计数并记日志，不发消息
    void ReceiveSkipped(const QString &chat, int consumed, const QString &reason);
    // 窗口、区域、OCR、模型配置的一次性检查
    void SelfCheck();
    // 清空日志文件与内存缓冲（在采集线程执行，保证顺序）
    void ClearLog();

signals:
    void LogLine(const QString &line);
    void StatsChanged(int unread, int pending, const QString &lastChange);
    void ViewChanged(const QString &chat, const QString &view);
    // 当前会话名称或群聊/私聊类型变化，供界面顶部展示
    void ChatInfoChanged(const QString &chat, bool group);
    void ChatListScanned(const QStringList &names, const QString &error);
    void SendDone(bool ok, const QString &text, const QString &error);
    void RunningChanged(bool running);
    void MessageForModel(const QString &chat, const QString &text, bool oneByOne);
    void SendConfirmRequired(const QString &chat, const QString &text);
    void IntroRequested(const QString &chat, bool group);
    // 需要立刻提醒用户的原因，如“不在白名单”
    void Notice(const QString &text);
    // 私聊传话没有发出去（目标不在白名单、监控未运行或排队超时），回执给私聊界面
    void DirectiveFailed(const QString &target, const QString &reason);
    // 模型回复的最终发送结果：模型线程据此决定是否落记忆与写日志
    void ReplyOutcome(const QString &chat, const QString &text, bool sent);
    // 自检结果（一句话汇总）
    void SelfCheckDone(const QString &summary, const QString &detail, bool allOk);
    // 巡检发现长期未活跃的会话，请求模型线程空闲时整理一次记忆
    void CompactIdleRequested(const QString &chat);

private slots:
    void Tick();
    // 定期挑一个长期没动过的会话做记忆整理
    void PatrolIdleMemory();

private:
    void EmitLog(const QString &line);
    void EmitSkipLog(const QString &line);
    // 把 config.json 的解析参数注入 MessageParser
    void ApplyParserTuning();
    // 可中断的等待：收到中止请求时立即返回 false
    bool Pause(int ms);
    // 记录新消息并按开关交给模型；返回是否真正发起请求；force 用于补发重试，跳过去重
    // accepted 返回实际派发的行（去重命中的旧行已剔除）
    bool DispatchMessage(const QString &tail, bool force = false,
                         QStringList *accepted = nullptr);
    void ScheduleNext(bool skipped);
    void ReloadLayoutIfNeeded();
    void LoadState();
    void SaveState(const QString &view);
    void EmitStats();
    bool ChatAllowed(const QString &chat);
    // 微信窗口句柄缓存：EnumWindows 较贵，几秒内复用
    WId CachedWechatWindow();
    // 会话文本基线按白名单里的统一写法存
    QString ChatStoreKey(const QString &chat);
    bool SendOne(const QString &text, const QString &autoName, bool manual);
    bool SameChat(const QString &chat);
    QString ResolveChatName(bool refresh = false);
    QStringList RecentSentTexts();
    void RecordOwnMessage(const QString &chat, const QString &text);
    void MaybeSendIntro();
    void MaybeSwitchToUnread();
    // 扫会话列表并切到有未读的白名单会话，切到了返回 true
    bool TrySwitchToUnread();
    // 待发回复属于别的会话时，尝试从列表切回目标会话
    bool TrySwitchToChat(const QString &target);
    // 已确认点击切换到目标会话后，统一重置会话状态
    void CommitChatSwitch(const QString &canonical);
    // 统计界面末尾连续“对方发来、还没回”的消息条数
    int CountUnreplied(const QString &view);
    QStringList TrailingUnreplied(const QString &view);
    // 格式化视图行转模型文本：单人去“对方：”前缀，群聊保留“昵称：”
    QString ViewLineBody(const QString &line) const;
    // 当前这批待回消息已有结论（模型 ignore / 未开启自动发送），避免无限重试
    void AddPendingLines(const QStringList &lines);
    void ClearPendingReplies();
    // 只清理当前会话最前面的若干批待回复，避免旧回复发送成功误清后来才到的新消息
    void ConsumePendingBatches(const QString &chat, int batches);

    // 明明还有没回的消息却没有回复动作时，重新交给模型（带冷却）
    void MaybeRetryUnreplied();
    // 我在聊天里的称呼（用于识别引用回复）
    QStringList OwnerNames();

    QImage m_inputEmpty;
    // 窗口句柄与时间戳，避免每轮 Tick/扫描都枚举一次窗口
    WId m_hwnd = 0;
    qint64 m_hwndAt = 0;
    // 上一次发给界面的统计值，值没变就不重复发信号
    int m_statsUnreplied = -1;
    int m_statsOutstanding = -1;
    QString m_statsChange;
    // 配置按文件修改时间缓存，避免每轮 Tick 反复读盘解析
    Config &CachedConfig();
    qint64 m_cfgMtime = -1;
    Config m_cachedCfg;
    // 日志/收件箱按大小轮转，避免长期运行后无限增长
    int m_logWrites = 0;
    int m_inboxWrites = 0;
    // 日志内存缓冲：Tick 周期统一落盘
    QStringList m_logBuffer;
    void FlushLogBuffer();
    // 共享的记忆实例：不再每次构造临时对象（临时实例会绕过缓存、各读各的）
    MemoryStore m_memory;
    // 所有发送路径统一的放行判断（白名单优先级最高）
    bool CanSend(const QString &chat);
    // 离开会话时把没回的消息记下来，回来时补上
    void RememberUnreplied(const QString &chat, const QString &view);
    void ReplayPendingReplies(const QString &view);
    // 各会话没来得及回复的消息，key 为 ChatStoreKey
    QMap<QString, QStringList> m_pendingReplies;
    // 每个会话最近一次写入待回消息的时间，超限时按时间淘汰最旧的会话
    QMap<QString, qint64> m_pendingRepliesAt;
    // 回复先进队列，等你不用键鼠了再真正发送，避免抢焦点打断你
    struct Outgoing
    {
        QString chat;
        QString text;
        int consumed = 0;
        qint64 since = 0;
        // 连续发送失败次数，避免每 400ms 反复清空输入框粘贴
        int tries = 0;
        // 主人在界面私聊下的即时传话：不走自我介绍/普通回复的特殊逻辑
        bool directive = false;
    };
    void QueueReply(const QString &chat, const QString &text, int consumed);
    void FlushOutbox();
    // 用户最近有键鼠操作就返回 true
    bool UserBusy();
    QList<Outgoing> m_outbox;
    QTimer *m_outboxTimer = nullptr;
    // 会话暂时核对不上时的下次重试时间，避免 250ms 定时器每次都跑一遍标题 OCR
    qint64 m_outboxRetryAt = 0;
    // 会话列表扫描独立于消息识别，保证未读能尽快被发现
    QTimer *m_scanTimer = nullptr;
    // 记忆巡检定时器：整理长期未活跃的会话
    QTimer *m_patrolTimer = nullptr;
    QSet<QString> m_patrolRequested;
    QString m_lastListHash;
    int m_lastScanUnread = 0;
    // 上次扫描时的白名单，白名单变化后即使列表画面没变也要重新扫描
    QStringList m_lastScanAllowed;
    // 启动后的第一次读取只建立基线，不当作新消息回复
    bool m_baselinePending = false;
    // 切换后画面还没稳定（空帧）的重读次数，避免把“待读”状态提前消耗掉
    int m_baselineEmptyCount = 0;
    // 启动时的首次读取：如果最新一条不是我发的，要回复它
    bool m_startupBaseline = false;
    QString m_pendingIntroChat;
    // 当前会话是否群聊（群聊合并刷屏消息，单人聊天逐条回复）
    bool m_chatGroup = false;
    // 本轮会话标题是否可靠：标题没识别出来时不允许把消息交给模型，
    // 否则会拿上一个（可能不在白名单的）会话名继续回复
    bool m_titleTrusted = false;
    // 界面上还没回复的消息条数（给对方看的状态，不是模型在途请求数）
    int m_unreplied = 0;
    // 已派发但还没有结论的消息与开始时间，只在收到新消息/回复成功时变化
    QStringList m_pendingLines;
    // 每次成功派发模型对应的一批消息，按先后顺序保存，用于按批次清理
    QList<QStringList> m_pendingBatches;
    qint64 m_pendingSince = 0;
    qint64 m_retryAt = 0;
    int m_retryCount = 0;
    // 会话列表扫描与切换的日志限流时间戳
    qint64 m_lastSwitchLog = 0;
    qint64 m_lastScanLog = 0;
    QString m_introTriedChat;
    qint64 m_introTriedAt = 0;

    Config m_config;
    // 内部调参快照：只在启动监控时读取，改配置文件后重启生效
    AdvancedConfig m_adv;
    ScreenLayout m_layout;
    OcrEngine m_ocr;
    QTimer *m_watchTimer;
    bool m_running;
    double m_interval;
    qint64 m_layoutMtime;
    QJsonObject m_state;
    QString m_lastHash;
    QString m_lastText;
    // 上一帧的格式化视图：带“我：/对方：/昵称：”前缀，差分后按角色一次判定归属
    QString m_lastView;
    QString m_headHash;
    QString m_chat;
    QString m_view;
    QString m_lastChange;
    qint64 m_lastListScan = 0;
    QList<QPair<qint64, QString> > m_recentSent;
    // 最近派发过的单行正文指纹（会话键+正文指纹 → 时间），防止同一条消息被反复回复
    QHash<QString, qint64> m_recentDispatch;
    qint64 m_idleSince;
    int m_outstanding = 0;
    // 在途请求的起始时间，用于兜底清理卡死的计数（否则补发和切会话会被永久挡住）
    qint64 m_outstandingSince = 0;
    qint64 m_lastWindowDiag = 0;
    // 自我介绍请求是否在途，避免同一会话重复生成
    bool m_introInFlight = false;
    qint64 m_introInFlightAt = 0;
    std::atomic_bool m_abort{false};
};
