#pragma once

#include <QMainWindow>
#include <QHash>
#include <QJsonObject>
#include <QStringList>

#include "screenlayout.h"

class QThread;
class QTabWidget;
class QPlainTextEdit;
class QLabel;
class QPushButton;
class QCheckBox;
class QDoubleSpinBox;
class QSpinBox;
class QLineEdit;
class QComboBox;
class QTimer;
class QTextBrowser;
class QGroupBox;
class QTableWidget;
class QVBoxLayout;
class BridgeCore;
class ModelWorker;

// 微信桥控制台
class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

signals:
    void StartRequested(double interval);
    void StopRequested();
    void ChatListRequested();
    void SendRequested(const QString &text);
    void ConfirmSendRequested(const QString &text);
    // 一键自检：窗口、区域、OCR、模型配置
    void SelfCheckRequested();
    // 界面里直接和角色对话
    void OwnerChatRequested(const QString &text);
    void OwnerChatEntered();

protected:
    void closeEvent(QCloseEvent *event) override;
    // 私聊输入框：Enter 发送，Shift+Enter 换行
    bool eventFilter(QObject *watched, QEvent *event) override;

private slots:
    void OnStart();
    void OnStop();
    void OnAutoReplyToggled(bool checked);
    void OnSelfCheck();
    void OnSelfCheckDone(const QString &summary, const QString &detail, bool allOk);
    void OnSend();
    void OnSendConfirm(const QString &chat, const QString &text);
    void OnSaveCfg();
    void OnPickRegions();
    void OnLayoutConfirmed(const ScreenLayout &layout);
    void OnRegionOverlayClosed();
    void OnScanChatList();
    void OnChatListScanned(const QStringList &names, const QString &error);
    void OnClearLog();
    // 模型完整交互日志（仅在配置开启时才会收到）
    void OnModelExchange(const QString &text);
    void OnTestModel();
    void OnModelStatus(const QString &text);
    void OnNotice(const QString &text);
    void OnDirectiveFailed(const QString &target, const QString &reason);
    void OnOpenMemory();
    void OnResetPrompt();
    // 言行禁忌：增删改与记忆预览
    void OnAddRule();
    void OnEditRule();
    void OnToggleRule();
    void OnDeleteRule();
    void OnShowMemory();
    void RefreshMood();
    void OnResetMood();
    void OnOwnerChatSend();
    void OnOwnerChatReply(const QString &text, bool ok, const QString &error);
    void OnOwnerChatProactive(const QString &text);
    void OnCoreLog(const QString &line);
    void OnModelLog(const QString &line);
    // 日志框滚到最新一行（滚动条范围要等下个事件循环才更新）
    void ScrollLogToEnd();
    void OnCoreStats(int unread, int pending, const QString &lastChange);
    void OnCoreView(const QString &chat, const QString &view);
    void OnCoreChatInfo(const QString &chat, bool group);
    void OnCoreSend(bool ok, const QString &text, const QString &error);
    void OnCoreRunning(bool running);

private:
    void BuildRunTab(QTabWidget *tabs);
    void BuildChatTab(QTabWidget *tabs);
    void BuildConfigSections(QWidget *parent, QVBoxLayout *layout);
    void BuildModelTab(QTabWidget *tabs);
    void BuildLogTab(QTabWidget *tabs);
    void BuildAboutTab(QTabWidget *tabs);
    // 统一状态栏入口：同样的内容不重复写，高频提示按间隔过滤
    void SetStatus(const QString &text, int minIntervalMs = 0);
    void ShowPreview(const QString &text);
    void ShowFindHint(const QRect &screenRect);
    void ShutdownCore();
    // 把 _self.json 里的规则刷到表格；编辑规则弹窗返回是否确认
    void RefreshRuleTable();
    bool EditRuleDialog(QJsonObject *rule, bool isNew);

    QThread *m_thread;
    BridgeCore *m_core;
    // 自动回复模型独立线程：提示词构造和 JSON 解析不阻塞界面
    QThread *m_modelThread;
    ModelWorker *m_model;
    // 界面私聊独立线程，不依赖监控是否启动
    QThread *m_ownerThread;
    ModelWorker *m_ownerModel;
    bool m_building;
    bool m_monitorRunning;
    // 最近一次“为什么不回复”的提示，比如不在白名单
    QString m_notice;
    qint64 m_noticeAt = 0;
    // 状态栏提示的保护期：期间不被周期性统计/模型状态刷新覆盖
    qint64 m_statusHoldUntil = 0;
    // 上一次真正写进状态栏的时间，用于过滤过于频繁的提示
    qint64 m_statusChangeAt = 0;
    QLabel *m_status;
    // 状态栏提示自动清空：记录当前显示文本并定时检查
    QTimer *m_statusTimer;
    QString m_statusLastText;
    QLabel *m_pidLabel;
    QLabel *m_pendingLabel;
    QLabel *m_feedLabel;
    QGroupBox *m_previewBox;
    QPushButton *m_btnStart;
    QPushButton *m_btnStop;

    QPushButton *m_btnSelfCheck;
    // 主标签页与私聊页，保存配置后要刷新私聊页标题
    QTabWidget *m_tabs;
    QWidget *m_chatPage;
    QPlainTextEdit *m_txtSend;
    QCheckBox *m_chkEnter;
    QPlainTextEdit *m_preview;
    QDoubleSpinBox *m_intervalSpin;
    QSpinBox *m_confirmSpin;
    QSpinBox *m_coveredSpin;
    QSpinBox *m_sendWaitSpin;
    QSpinBox *m_userIdleSpin;
    QPlainTextEdit *m_allowedEdit;
    QPlainTextEdit *m_logEdit;
    QPlainTextEdit *m_modelLogEdit;
    QWidget *m_logPage;
    QWidget *m_findHint;
    bool m_testing;
    // 私聊请求失败时用于回填输入框的原文
    QString m_pendingOwnerText;
    QCheckBox *m_chkFollow;
    QCheckBox *m_chkModelFollow;
    QCheckBox *m_chkModelLog;
    QLineEdit *m_botNameEdit;
    QLineEdit *m_ownerNameEdit;
    QCheckBox *m_chkMemory;
    QLineEdit *m_apiBaseEdit;
    QLineEdit *m_modelEdit;
    QLineEdit *m_reasonModelEdit;
    QLineEdit *m_apiKeyEdit;
    QComboBox *m_tempCombo;
    QSpinBox *m_historySpin;
    QSpinBox *m_maxCharsSpin;
    QSpinBox *m_pollMsSpin;
    QSpinBox *m_timeoutSpin;
    QSpinBox *m_delayMinSpin;
    QSpinBox *m_delayMaxSpin;
    QSpinBox *m_memFactsSpin;
    QSpinBox *m_memCharsSpin;
    QSpinBox *m_diarySpin;
    QPlainTextEdit *m_promptEdit;
    QPlainTextEdit *m_rulesEdit;
    QPlainTextEdit *m_ownerBaseEdit;
    QTableWidget *m_ruleTable;
    QLabel *m_moodLabel;
    QPushButton *m_btnResetMood;
    QTextBrowser *m_chatView;
    QPlainTextEdit *m_chatInput;
    QPushButton *m_chatSend;
    // 私聊页两个分组，标题跟随角色名/主人名刷新
    QGroupBox *m_chatBox;
    QGroupBox *m_sendBox;
};
