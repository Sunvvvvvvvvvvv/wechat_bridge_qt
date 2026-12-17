#include "mainwindow.h"

#include "apppaths.h"
#include "bridgecore.h"
#include "config.h"
#include "messageparser.h"
#include "modelworker.h"
#include "regionoverlay.h"
#include "screenlayout.h"
#include "storage.h"
#include "uihelpers.h"
#include "winutil.h"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonObject>
#include <QJsonArray>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QListWidget>
#include <QListWidgetItem>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QStatusBar>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTabWidget>
#include <QTextBrowser>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , m_thread(nullptr)
    , m_core(nullptr)
    , m_modelThread(nullptr)
    , m_model(nullptr)
    , m_ownerThread(nullptr)
    , m_ownerModel(nullptr)
    , m_building(true)
    , m_monitorRunning(false)
    , m_status(nullptr)
    , m_statusTimer(nullptr)
    , m_pidLabel(nullptr)
    , m_pendingLabel(nullptr)
    , m_feedLabel(nullptr)
    , m_previewBox(nullptr)
    , m_btnStart(nullptr)
    , m_btnStop(nullptr)
    , m_btnSelfCheck(nullptr)
    , m_tabs(nullptr)
    , m_chatPage(nullptr)
    , m_txtSend(nullptr)
    , m_chkEnter(nullptr)
    , m_preview(nullptr)
    , m_intervalSpin(nullptr)
    , m_confirmSpin(nullptr)
    , m_coveredSpin(nullptr)
    , m_sendWaitSpin(nullptr)
    , m_userIdleSpin(nullptr)
    , m_allowedEdit(nullptr)
    , m_logEdit(nullptr)
    , m_modelLogEdit(nullptr)
    , m_logPage(nullptr)
    , m_findHint(nullptr)
    , m_testing(false)
    , m_chkFollow(nullptr)
    , m_chkModelFollow(nullptr)
    , m_chkModelLog(nullptr)
    , m_botNameEdit(nullptr)
    , m_ownerNameEdit(nullptr)
    , m_chkMemory(nullptr)
    , m_apiBaseEdit(nullptr)
    , m_modelEdit(nullptr)
    , m_apiKeyEdit(nullptr)
    , m_tempCombo(nullptr)
    , m_historySpin(nullptr)
    , m_maxCharsSpin(nullptr)
    , m_pollMsSpin(nullptr)
    , m_timeoutSpin(nullptr)
    , m_delayMinSpin(nullptr)
    , m_delayMaxSpin(nullptr)
    , m_memFactsSpin(nullptr)
    , m_memCharsSpin(nullptr)
    , m_diarySpin(nullptr)
    , m_promptEdit(nullptr)
    , m_rulesEdit(nullptr)
    , m_ownerBaseEdit(nullptr)
    , m_ruleTable(nullptr)
    , m_moodLabel(nullptr)
    , m_btnResetMood(nullptr)
    , m_chatView(nullptr)
    , m_chatInput(nullptr)
    , m_chatSend(nullptr)
    , m_chatBox(nullptr)
    , m_sendBox(nullptr)
{
    setWindowTitle(QStringLiteral("微聊搭子"));
    resize(1000, 720);
    setMinimumSize(820, 580);

    m_tabs = new QTabWidget(this);
    setCentralWidget(m_tabs);
    BuildRunTab(m_tabs);
    BuildChatTab(m_tabs);
    BuildModelTab(m_tabs);
    BuildLogTab(m_tabs);
    BuildAboutTab(m_tabs);

    // 所有提示共用左侧这一块状态栏，新提示直接覆盖旧提示
    statusBar()->setSizeGripEnabled(false);  // 去掉最右侧的缩放握柄（看起来像一条竖线）
    m_status = new QLabel(QStringLiteral("就绪"), this);
    statusBar()->addWidget(m_status, 1);

    // 状态栏提示一段时间没有更新后自动清空，避免旧提示一直挂在底部
    m_statusLastText = m_status->text();
    m_statusChangeAt = QDateTime::currentMSecsSinceEpoch();
    m_statusTimer = new QTimer(this);
    m_statusTimer->setInterval(1000);
    connect(m_statusTimer, &QTimer::timeout, this, [this]() {
        if (!m_status)
            return;
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const QString current = m_status->text();
        if (current != m_statusLastText) {
            m_statusLastText = current;
            m_statusChangeAt = now;
            return;
        }
        if (!current.isEmpty() && now >= m_statusHoldUntil
            && now - m_statusChangeAt >= 6000) {
            m_status->clear();
            m_statusLastText.clear();
        }
    });
    m_statusTimer->start();

    m_building = false;

    // 启动即备份共享大脑，本人心智坏掉时还能从 .bak 恢复
    MemoryStore::BackupSoul();

    m_thread = new QThread(this);
    m_core = new BridgeCore();
    m_core->moveToThread(m_thread);
    connect(this, &MainWindow::StartRequested, m_core, &BridgeCore::Start);
    connect(this, &MainWindow::StopRequested, m_core, &BridgeCore::Stop);
    connect(this, &MainWindow::ChatListRequested, m_core, &BridgeCore::ScanChatList);
    connect(this, &MainWindow::SendRequested, m_core, &BridgeCore::SendTextNow);
    connect(this, &MainWindow::SelfCheckRequested, m_core, &BridgeCore::SelfCheck);
    connect(this, &MainWindow::ConfirmSendRequested, m_core, &BridgeCore::SendTextNowConfirmed);
    connect(m_core, &BridgeCore::SendConfirmRequired, this, &MainWindow::OnSendConfirm);
    connect(m_core, &BridgeCore::Notice, this, &MainWindow::OnNotice);
    connect(m_core, &BridgeCore::DirectiveFailed, this, &MainWindow::OnDirectiveFailed);
    connect(m_core, &BridgeCore::SelfCheckDone, this, &MainWindow::OnSelfCheckDone);
    connect(m_core, &BridgeCore::LogLine, this, &MainWindow::OnCoreLog);
    connect(m_core, &BridgeCore::StatsChanged, this, &MainWindow::OnCoreStats);
    connect(m_core, &BridgeCore::ViewChanged, this, &MainWindow::OnCoreView);
    connect(m_core, &BridgeCore::ChatInfoChanged, this, &MainWindow::OnCoreChatInfo);
    connect(m_core, &BridgeCore::ChatListScanned, this, &MainWindow::OnChatListScanned);
    connect(m_core, &BridgeCore::SendDone, this, &MainWindow::OnCoreSend);
    connect(m_core, &BridgeCore::RunningChanged, this, &MainWindow::OnCoreRunning);
    m_thread->start();

    // 自动回复模型也放到独立线程，避免读记忆/构造提示词/解析 JSON 卡住界面
    m_modelThread = new QThread(this);
    m_model = new ModelWorker();
    m_model->moveToThread(m_modelThread);
    connect(m_modelThread, &QThread::finished, m_model, &QObject::deleteLater);
    connect(m_model, &ModelWorker::LogLine, this, &MainWindow::OnModelLog);
    connect(m_model, &ModelWorker::StatusChanged, this, &MainWindow::OnModelStatus);
    connect(m_model, &ModelWorker::ModelExchange, this, &MainWindow::OnModelExchange,
            Qt::QueuedConnection);
    // 采集线程与模型线程直接传消息，不再经过 pending/outbox 文件
    connect(m_core, &BridgeCore::MessageForModel, m_model, &ModelWorker::OnMessage,
            Qt::QueuedConnection);
    connect(m_model, &ModelWorker::ReplyReady, m_core, &BridgeCore::ReceiveReply,
            Qt::QueuedConnection);
    // 采集侧确认回复真正发出后，模型线程再落记忆、写日志
    connect(m_core, &BridgeCore::ReplyOutcome, m_model, &ModelWorker::OnReplyDelivered,
            Qt::QueuedConnection);
    // 私聊里的即时传话指令走独立队列，等切到目标会话自动发出
    connect(m_model, &ModelWorker::DirectiveReady, m_core, &BridgeCore::ReceiveDirective,
            Qt::QueuedConnection);
    // 判断这轮不需要回复时只回执消费数量，不走发送链路
    connect(m_model, &ModelWorker::ReplySkipped, m_core, &BridgeCore::ReceiveSkipped,
            Qt::QueuedConnection);
    // 巡检发现长期未活跃会话时，交给模型线程在空闲时整理
    connect(m_core, &BridgeCore::CompactIdleRequested, m_model, &ModelWorker::RequestCompact,
            Qt::QueuedConnection);
    // 整理失败时解除巡检的“已尝试”标记，下一轮还能重试
    connect(m_model, &ModelWorker::CompactFinished, m_core, &BridgeCore::OnCompactFinished,
            Qt::QueuedConnection);
    // 切到白名单内的新会话时补一次自我介绍
    connect(m_core, &BridgeCore::IntroRequested, m_model, &ModelWorker::RequestIntro,
            Qt::QueuedConnection);
    connect(m_model, &ModelWorker::IntroFailed, m_core, &BridgeCore::OnIntroFailed,
            Qt::QueuedConnection);
    m_modelThread->start();
    QMetaObject::invokeMethod(
        m_model,
        [this]() { m_model->ApplyConfig(Config::Load(AppPaths::Config())); },
        Qt::QueuedConnection);
    // 界面私聊：独立线程 + 独立模型实例，和监控/自动回复完全隔离
    m_ownerThread = new QThread(this);
    m_ownerModel = new ModelWorker();
    m_ownerModel->moveToThread(m_ownerThread);
    connect(m_ownerThread, &QThread::finished, m_ownerModel, &QObject::deleteLater);
    connect(this, &MainWindow::OwnerChatRequested, m_ownerModel, &ModelWorker::SendOwnerChat,
            Qt::QueuedConnection);
    connect(this, &MainWindow::OwnerChatEntered, m_ownerModel, &ModelWorker::OnOwnerChatEntered,
            Qt::QueuedConnection);
    // 私聊里的传话指令要交给采集线程的发送队列，等切到目标会话自动发出
    connect(m_ownerModel, &ModelWorker::DirectiveReady, m_core, &BridgeCore::ReceiveDirective,
            Qt::QueuedConnection);
    connect(m_ownerModel, &ModelWorker::OwnerChatReply, this, &MainWindow::OnOwnerChatReply,
            Qt::QueuedConnection);
    connect(m_ownerModel, &ModelWorker::OwnerChatProactive, this, &MainWindow::OnOwnerChatProactive,
            Qt::QueuedConnection);
    connect(m_ownerModel, &ModelWorker::LogLine, this, &MainWindow::OnModelLog,
            Qt::QueuedConnection);
    connect(m_ownerModel, &ModelWorker::ModelExchange, this, &MainWindow::OnModelExchange,
            Qt::QueuedConnection);
    m_ownerThread->start();
    QMetaObject::invokeMethod(
        m_ownerModel,
        [this]() {
            m_ownerModel->ApplyConfig(Config::Load(AppPaths::Config()));
            m_ownerModel->Start();
        },
        Qt::QueuedConnection);

    const QJsonObject state = Storage::LoadObject(AppPaths::State());
    if (!state.isEmpty()) {
        const QString chat = state.value(QStringLiteral("chat")).toString();
        const QString view = state.value(QStringLiteral("view")).toString();
        if (!view.isEmpty())
            ShowPreview((chat.isEmpty() ? QStringLiteral("当前窗口") : chat) + QStringLiteral("\n\n") + view);
    }
    const QString logText = Storage::ReadText(AppPaths::Log());
    if (!logText.isEmpty()) {
        const QStringList lines = logText.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        QStringList tail;
        const int start = qMax(0, lines.size() - 400);
        for (int i = start; i < lines.size(); ++i)
            tail.append(lines.at(i));
        m_logEdit->setPlainText(tail.join(QLatin1Char('\n')));
    }
}

MainWindow::~MainWindow()
{
    ShutdownCore();
}

void MainWindow::ShutdownCore()
{
    if (m_model && m_modelThread && m_modelThread->isRunning()) {
        QMetaObject::invokeMethod(m_model, [this]() { m_model->Stop(); },
                                  Qt::BlockingQueuedConnection);
        m_modelThread->quit();
        if (m_modelThread->wait(5000)) {
            delete m_modelThread;
        } else {
            // 线程仍未退出：不能销毁运行中的 QThread，交给进程退出回收
            m_modelThread->setParent(nullptr);
        }
        m_modelThread = nullptr;
        m_model = nullptr;
    }
    if (m_ownerModel && m_ownerThread && m_ownerThread->isRunning()) {
        QMetaObject::invokeMethod(m_ownerModel, [this]() { m_ownerModel->Stop(); },
                                  Qt::BlockingQueuedConnection);
        m_ownerThread->quit();
        if (m_ownerThread->wait(5000)) {
            delete m_ownerThread;
        } else {
            m_ownerThread->setParent(nullptr);
        }
        // 已由 finished → deleteLater 释放
        m_ownerThread = nullptr;
        m_ownerModel = nullptr;
    }
    if (!m_core)
        return;
    // 先打断截图/OCR/发送里的等待，再排队执行清理
    m_core->RequestAbort();
    QMetaObject::invokeMethod(m_core, "Stop", Qt::BlockingQueuedConnection);
    bool stopped = true;
    if (m_thread) {
        m_thread->quit();
        stopped = m_thread->wait(10000);
        if (stopped) {
            delete m_thread;
        } else {
            // 解析失败也不能删除运行中的线程，否则 Qt 会直接崩溃
            m_thread->setParent(nullptr);
        }
        m_thread = nullptr;
    }
    if (stopped) {
        delete m_core;
        m_core = nullptr;
    }
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    ShutdownCore();
    event->accept();
}

// 私聊输入框：Enter 发送，Shift+Enter 换行；输入法组合中的回车不拦截
bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_chatInput && event->type() == QEvent::KeyPress) {
        QKeyEvent *key = static_cast<QKeyEvent *>(event);
        const bool enter = key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter;
        if (enter && !(key->modifiers() & Qt::ShiftModifier) && !key->text().isEmpty()) {
            OnOwnerChatSend();
            return true;
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::OnOwnerChatSend()
{
    // 上一条还在生成时，回车不重复提交
    if (!m_chatSend->isEnabled())
        return;
    const QString text = m_chatInput->toPlainText().trimmed();
    if (text.isEmpty())
        return;
    m_chatInput->clear();
    m_pendingOwnerText = text;
    const QString ownerName = Config::Load(AppPaths::Config()).ownerName.trimmed();
    m_chatView->append(QStringLiteral("<p><b>%1：</b>%2</p>")
                           .arg(ownerName.isEmpty() ? QStringLiteral("我") : ownerName,
                                text.toHtmlEscaped()));
    m_chatSend->setEnabled(false);
    m_chatSend->setText(QStringLiteral("思考中…"));
    emit OwnerChatRequested(text);
}

void MainWindow::OnOwnerChatReply(const QString &text, bool ok, const QString &error)
{
    m_chatSend->setEnabled(true);
    m_chatSend->setText(QStringLiteral("发送"));
    if (!ok) {
        m_chatView->append(QStringLiteral("<p style='color:#c0392b'>[未回复] %1</p>")
                               .arg(error.toHtmlEscaped()));
        m_status->setText(QStringLiteral("角色对话失败：") + error);
        // 输入框还是空的就把刚才发失败的原文回填，避免内容丢失
        if (!m_pendingOwnerText.isEmpty() && m_chatInput->toPlainText().trimmed().isEmpty())
            m_chatInput->setPlainText(m_pendingOwnerText);
        m_pendingOwnerText.clear();
        return;
    }
    m_pendingOwnerText.clear();
    const QString roleName = Config::Load(AppPaths::Config()).botName.trimmed();
    m_chatView->append(QStringLiteral("<p><b>%1：</b>%2</p>")
                           .arg(roleName.isEmpty() ? QStringLiteral("角色") : roleName,
                                text.toHtmlEscaped()));
    m_status->setText(QStringLiteral("角色已回复"));
    // 私聊回复可能新增/修改/撤销了言行禁忌，回完立刻同步设置页的禁忌表
    RefreshRuleTable();
    // 私聊回复会更新全局心情，回完立刻刷新展示
    RefreshMood();
    m_chatInput->setFocus();
}

void MainWindow::OnOwnerChatProactive(const QString &text)
{
    if (text.trimmed().isEmpty())
        return;
    const QString roleName = Config::Load(AppPaths::Config()).botName.trimmed();
    m_chatView->append(QStringLiteral("<p><b>%1：</b>%2</p>")
                           .arg(roleName.isEmpty() ? QStringLiteral("角色") : roleName,
                                text.toHtmlEscaped()));
    m_status->setText(QStringLiteral("角色主动发来一条消息"));
    RefreshRuleTable();
    RefreshMood();
}

void MainWindow::OnOpenMemory()
{
    QDesktopServices::openUrl(QUrl::fromLocalFile(AppPaths::MemoryDir()));
}

void MainWindow::OnResetPrompt()
{
    const Config def = Config::Defaults();
    m_promptEdit->setPlainText(def.systemPrompt);
    m_rulesEdit->setPlainText(def.systemRules);
    m_status->setText(QStringLiteral("已填入默认提示词，点“保存全部设置”后生效"));
}

void MainWindow::RefreshRuleTable()
{
    if (!m_ruleTable)
        return;
    const QJsonArray rules = MemoryStore::RulesAll();
    m_ruleTable->setRowCount(0);
    for (int i = 0; i < rules.size(); ++i) {
        const QJsonObject rule = rules.at(i).toObject();
        const int row = m_ruleTable->rowCount();
        m_ruleTable->insertRow(row);
        QTableWidgetItem *text =
            new QTableWidgetItem(rule.value(QStringLiteral("rule")).toString());
        // 列表里存规则标识，编辑/停用/删除都按它定位
        text->setData(Qt::UserRole, rule.value(QStringLiteral("key")).toString());
        text->setToolTip(text->text());
        m_ruleTable->setItem(row, 0, text);
        m_ruleTable->setItem(row, 1, new QTableWidgetItem(RuleScopeText(rule)));
        const bool retired =
            rule.value(QStringLiteral("status")).toString() == QStringLiteral("retired");
        QTableWidgetItem *state =
            new QTableWidgetItem(retired ? QStringLiteral("已停用") : QStringLiteral("生效中"));
        state->setTextAlignment(Qt::AlignCenter);
        m_ruleTable->setItem(row, 2, state);
    }
}

bool MainWindow::EditRuleDialog(QJsonObject *rule, bool isNew)
{
    QDialog dlg(this);
    dlg.setWindowTitle(isNew ? QStringLiteral("新增言行禁忌")
                             : QStringLiteral("编辑言行禁忌"));
    QFormLayout *form = new QFormLayout(&dlg);
    QLineEdit *keyEdit = new QLineEdit(rule->value(QStringLiteral("key")).toString(), &dlg);
    keyEdit->setPlaceholderText(
        QStringLiteral("内容短标识；留空自动取前几个字，相同标识会覆盖旧内容"));
    QComboBox *scopeCombo = new QComboBox(&dlg);
    scopeCombo->addItem(QStringLiteral("所有群聊"), QStringLiteral("groups"));
    scopeCombo->addItem(QStringLiteral("所有聊天（含私聊）"), QStringLiteral("all"));
    scopeCombo->addItem(QStringLiteral("仅指定群"), QStringLiteral("chat"));
    const int scopeIndex = scopeCombo->findData(rule->value(QStringLiteral("scope")).toString());
    if (scopeIndex >= 0)
        scopeCombo->setCurrentIndex(scopeIndex);
    QLineEdit *chatEdit = new QLineEdit(rule->value(QStringLiteral("chat")).toString(), &dlg);
    chatEdit->setPlaceholderText(QStringLiteral("选“仅指定群”时填写白名单里的群名"));
    QPlainTextEdit *ruleEdit = new QPlainTextEdit(&dlg);
    ruleEdit->setPlainText(rule->value(QStringLiteral("rule")).toString());
    ruleEdit->setFixedHeight(90);
    form->addRow(QStringLiteral("标识"), keyEdit);
    form->addRow(QStringLiteral("生效范围"), scopeCombo);
    form->addRow(QStringLiteral("群名"), chatEdit);
    form->addRow(QStringLiteral("禁忌内容"), ruleEdit);

    auto syncChat = [&]() {
        chatEdit->setEnabled(scopeCombo->currentData().toString() == QStringLiteral("chat"));
    };
    connect(scopeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), &dlg,
            [&](int) { syncChat(); });
    syncChat();

    QHBoxLayout *bar = new QHBoxLayout();
    bar->addStretch(1);
    QPushButton *ok = new QPushButton(QStringLiteral("确定"), &dlg);
    QPushButton *cancel = new QPushButton(QStringLiteral("取消"), &dlg);
    bar->addWidget(ok);
    bar->addWidget(cancel);
    form->addRow(bar);
    connect(cancel, &QPushButton::clicked, &dlg, &QDialog::reject);
    connect(ok, &QPushButton::clicked, &dlg, [&]() {
        if (ruleEdit->toPlainText().trimmed().isEmpty()) {
            QMessageBox::warning(&dlg, QStringLiteral("内容为空"),
                                 QStringLiteral("请填写禁忌内容"));
            return;
        }
        if (scopeCombo->currentData().toString() == QStringLiteral("chat")) {
            const QString chatName = chatEdit->text().trimmed();
            if (chatName.isEmpty()) {
                QMessageBox::warning(&dlg, QStringLiteral("缺少群名"),
                                     QStringLiteral("选择“仅指定群”时需要填写群名"));
                return;
            }
            const Config cfg = Config::Load(AppPaths::Config());
            if (!cfg.allowedChats.contains(chatName)
                && QMessageBox::question(
                       &dlg, QStringLiteral("群名不在白名单"),
                       QStringLiteral("“%1”不在当前白名单里，这条规则可能不会生效，仍要保存吗？")
                           .arg(chatName),
                       QMessageBox::Yes | QMessageBox::No)
                       != QMessageBox::Yes)
                return;
        }
        dlg.accept();
    });
    if (dlg.exec() != QDialog::Accepted)
        return false;

    const QString scope = scopeCombo->currentData().toString();
    QString chat = chatEdit->text().trimmed();
    if (scope != QStringLiteral("chat"))
        chat.clear();
    rule->insert(QStringLiteral("key"), keyEdit->text().trimmed());
    rule->insert(QStringLiteral("scope"), scope);
    rule->insert(QStringLiteral("chat"), chat);
    rule->insert(QStringLiteral("rule"), ruleEdit->toPlainText().trimmed());
    return true;
}

void MainWindow::OnAddRule()
{
    QJsonObject draft;
    draft.insert(QStringLiteral("scope"), QStringLiteral("groups"));
    draft.insert(QStringLiteral("status"), QStringLiteral("active"));
    if (!EditRuleDialog(&draft, true))
        return;
    const QString ruleText = draft.value(QStringLiteral("rule")).toString().trimmed();
    QString key = draft.value(QStringLiteral("key")).toString().trimmed();
    if (key.isEmpty())
        key = ruleText.left(24);
    MemoryStore::UpsertRule(QString(), key, draft.value(QStringLiteral("scope")).toString(),
                            draft.value(QStringLiteral("chat")).toString(), ruleText);
    RefreshRuleTable();
    m_status->setText(QStringLiteral("已新增"));
}

void MainWindow::OnEditRule()
{
    if (!m_ruleTable || m_ruleTable->currentRow() < 0) {
        m_status->setText(QStringLiteral("先在列表里选中一条"));
        return;
    }
    QTableWidgetItem *cell = m_ruleTable->item(m_ruleTable->currentRow(), 0);
    const QString oldKey = cell ? cell->data(Qt::UserRole).toString() : QString();
    if (oldKey.isEmpty())
        return;
    const QJsonArray current = MemoryStore::RulesAll();
    QJsonObject draft;
    for (int i = 0; i < current.size(); ++i) {
        const QJsonObject item = current.at(i).toObject();
        if (NormalizedRuleKey(item.value(QStringLiteral("key")).toString())
            == NormalizedRuleKey(oldKey)) {
            draft = item;
            break;
        }
    }
    if (draft.isEmpty()) {
        RefreshRuleTable();
        return;
    }
    if (!EditRuleDialog(&draft, false))
        return;
    const QString ruleText = draft.value(QStringLiteral("rule")).toString().trimmed();
    QString newKey = draft.value(QStringLiteral("key")).toString().trimmed();
    if (newKey.isEmpty())
        newKey = ruleText.left(24);
    MemoryStore::UpsertRule(oldKey, newKey, draft.value(QStringLiteral("scope")).toString(),
                            draft.value(QStringLiteral("chat")).toString(), ruleText);
    RefreshRuleTable();
    m_status->setText(QStringLiteral("已保存"));
}

void MainWindow::OnToggleRule()
{
    if (!m_ruleTable || m_ruleTable->currentRow() < 0) {
        m_status->setText(QStringLiteral("先在列表里选中一条"));
        return;
    }
    QTableWidgetItem *cell = m_ruleTable->item(m_ruleTable->currentRow(), 0);
    const QString key = cell ? cell->data(Qt::UserRole).toString() : QString();
    if (key.isEmpty())
        return;
    MemoryStore::ToggleRule(key);
    RefreshRuleTable();
}

void MainWindow::OnDeleteRule()
{
    if (!m_ruleTable || m_ruleTable->currentRow() < 0) {
        m_status->setText(QStringLiteral("先在列表里选中一条"));
        return;
    }
    QTableWidgetItem *cell = m_ruleTable->item(m_ruleTable->currentRow(), 0);
    const QString key = cell ? cell->data(Qt::UserRole).toString() : QString();
    if (key.isEmpty())
        return;
    if (QMessageBox::question(this, QStringLiteral("删除"),
                              QStringLiteral("确定删除这条吗？") + QLatin1Char('\n') + cell->text(),
                              QMessageBox::Yes | QMessageBox::No)
        != QMessageBox::Yes)
        return;
    MemoryStore::DeleteRule(key);
    RefreshRuleTable();
    m_status->setText(QStringLiteral("已删除"));
}

// 展示全局心情：与群聊读取的逻辑一致，超过 12 小时视为失效
void MainWindow::RefreshMood()
{
    if (!m_moodLabel)
        return;
    const QJsonObject self = Storage::LoadObject(AppPaths::SelfMemory());
    const QString mood = self.value(QStringLiteral("mood")).toString().trimmed();
    const QDateTime at = QDateTime::fromString(
        self.value(QStringLiteral("mood_time")).toString(),
        QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    const bool fresh = !mood.isEmpty()
                       && (!at.isValid()
                           || at.secsTo(QDateTime::currentDateTime()) <= 12 * 3600);
    if (!fresh) {
        m_moodLabel->setText(QStringLiteral("当前心情：未设置"));
        return;
    }
    m_moodLabel->setText(QStringLiteral("当前心情：%1").arg(mood));
}

void MainWindow::OnResetMood()
{
    Storage::UpdateObject(AppPaths::SelfMemory(), [](QJsonObject &obj) {
        obj.remove(QStringLiteral("mood"));
        obj.remove(QStringLiteral("mood_time"));
    });
    // 当前会话里 12 小时内的旧心情也要清掉，否则它仍会覆盖全局心情
    const QJsonObject state = Storage::LoadObject(AppPaths::State());
    const QString chat = state.value(QStringLiteral("chat")).toString().trimmed();
    if (!chat.isEmpty()) {
        // 走 MemoryStore 的路径解析，兼容旧版无哈希后缀的记忆文件
        MemoryStore store;
        store.SetConfig(Config::Load(AppPaths::Config()));
        store.ClearSessionMood(chat);
    }
    RefreshMood();
    if (m_status) {
        m_status->setText(QStringLiteral("心情已重置"));
        m_statusHoldUntil = QDateTime::currentMSecsSinceEpoch() + 6000;
    }
}

void MainWindow::OnShowMemory()
{
    QStringList out;
    const QJsonObject soul = Storage::LoadObject(AppPaths::SelfMemory());
    out.append(QStringLiteral("== 通用记忆 _self.json =="));
    auto appendList = [&](const QString &title, const QJsonArray &arr) {
        QStringList lines;
        for (int i = 0; i < arr.size(); ++i) {
            // 事实条目可能是 {text,...} 对象，也可能是旧版字符串，统一用 FactText 读取
            if (!MemoryStore::IsActive(arr.at(i)))
                continue;
            const QString line = MemoryStore::FactText(arr.at(i)).trimmed();
            if (!line.isEmpty())
                lines.append(QStringLiteral("  - ") + line);
        }
        if (lines.isEmpty())
            return;
        out.append(title);
        for (int i = 0; i < lines.size(); ++i)
            out.append(lines.at(i));
    };
    appendList(QStringLiteral("本人画像（手写）："), soul.value(QStringLiteral("owner_base")).toArray());
    appendList(QStringLiteral("自动学习（本人）："), soul.value(QStringLiteral("owner")).toArray());
    const QJsonArray rules = soul.value(QStringLiteral("rules")).toArray();
    if (!rules.isEmpty()) {
        out.append(QStringLiteral("言行禁忌："));
        for (int i = 0; i < rules.size(); ++i) {
            const QJsonObject rule = rules.at(i).toObject();
            const bool retired =
                rule.value(QStringLiteral("status")).toString() == QStringLiteral("retired");
            out.append(QStringLiteral("  - [%1] %2：%3")
                           .arg(retired ? QStringLiteral("停用") : QStringLiteral("生效"),
                                RuleScopeText(rule),
                                rule.value(QStringLiteral("rule")).toString()));
        }
    }
    const QString mood = soul.value(QStringLiteral("mood")).toString().trimmed();
    if (!mood.isEmpty())
        out.append(QStringLiteral("全局心情：") + mood);
    out.append(QStringLiteral("私聊记录：%1 条")
                   .arg(soul.value(QStringLiteral("owner_chat")).toArray().size()));

    const QDir dir(AppPaths::MemoryDir());
    const QStringList files = dir.entryList(QStringList() << QStringLiteral("*.json"), QDir::Files);
    for (int f = 0; f < files.size(); ++f) {
        if (files.at(f) == QStringLiteral("_self.json"))
            continue;
        const QJsonObject mem = Storage::LoadObject(dir.filePath(files.at(f)));
        if (mem.isEmpty())
            continue;
        out.append(QString());
        out.append(QStringLiteral("== 会话：%1 ==")
                       .arg(mem.value(QStringLiteral("chat")).toString(files.at(f))));
        appendList(QStringLiteral("关于对方："), mem.value(QStringLiteral("facts")).toArray());
        appendList(QStringLiteral("关于自己："), mem.value(QStringLiteral("self_facts")).toArray());
        const QJsonArray diary = mem.value(QStringLiteral("diary")).toArray();
        if (!diary.isEmpty()) {
            out.append(QStringLiteral("最近发生："));
            const int start = qMax(0, diary.size() - 5);
            for (int d = start; d < diary.size(); ++d) {
                const QString text =
                    diary.at(d).toObject().value(QStringLiteral("text")).toString().trimmed();
                if (!text.isEmpty())
                    out.append(QStringLiteral("  - ") + text);
            }
        }
        out.append(QStringLiteral("更新时间：%1").arg(mem.value(QStringLiteral("updated")).toString()));
    }

    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("记忆预览"));
    dlg.resize(760, 560);
    QVBoxLayout *layout = new QVBoxLayout(&dlg);
    QPlainTextEdit *view = new QPlainTextEdit(&dlg);
    view->setReadOnly(true);
    view->setPlainText(out.join(QLatin1Char('\n')));
    layout->addWidget(view, 1);
    QHBoxLayout *bar = new QHBoxLayout();
    bar->addStretch(1);
    QPushButton *close = new QPushButton(QStringLiteral("关闭"), &dlg);
    bar->addWidget(close);
    layout->addLayout(bar);
    connect(close, &QPushButton::clicked, &dlg, &QDialog::accept);
    dlg.exec();
}

void MainWindow::OnStart()
{
    m_btnStart->setEnabled(false);
    m_btnStop->setEnabled(true);
    m_status->setText(QStringLiteral("监控启动中"));
    Config cfg = Config::Load(AppPaths::Config());
    // 运行页的「自动回复」是唯一总开关，启动时按当前勾选状态立即生效
    if (m_chkEnter && cfg.modelEnabled != m_chkEnter->isChecked()) {
        cfg.modelEnabled = m_chkEnter->isChecked();
        cfg.Save(AppPaths::Config());
    }
    QMetaObject::invokeMethod(
        m_model,
        [this, cfg]() {
            m_model->ApplyConfig(cfg);
            if (cfg.modelEnabled)
                m_model->Start();
        },
        Qt::QueuedConnection);
    emit StartRequested(m_intervalSpin->value());
}

void MainWindow::OnAutoReplyToggled(bool checked)
{
    Config cfg = Config::Load(AppPaths::Config());
    if (cfg.modelEnabled != checked) {
        cfg.modelEnabled = checked;
        cfg.Save(AppPaths::Config());
    }
    const bool monitorRunning = m_monitorRunning;
    QMetaObject::invokeMethod(
        m_model,
        [this, cfg, monitorRunning]() {
            m_model->ApplyConfig(cfg);
            if (cfg.modelEnabled && monitorRunning)
                m_model->Start();
            else if (!cfg.modelEnabled)
                m_model->Stop();
        },
        Qt::QueuedConnection);
    if (m_ownerModel) {
        QMetaObject::invokeMethod(
            m_ownerModel, [this, cfg]() { m_ownerModel->ApplyConfig(cfg); },
            Qt::QueuedConnection);
    }
    m_status->setText(checked ? QStringLiteral("自动回复已开启")
                              : QStringLiteral("自动回复已关闭"));
    m_statusHoldUntil = QDateTime::currentMSecsSinceEpoch() + 3000;
}

void MainWindow::OnStop()
{
    // 让正在执行的 Tick 立即退出，不必等截图/OCR/发送的 sleep 走完
    if (m_core)
        m_core->RequestAbort();
    emit StopRequested();
    QMetaObject::invokeMethod(m_model, [this]() { m_model->Stop(); }, Qt::QueuedConnection);
    m_btnStart->setEnabled(true);
    m_btnStop->setEnabled(false);
    m_pidLabel->setText(QStringLiteral("未运行"));
    m_status->setText(QStringLiteral("已停止"));
}

void MainWindow::OnSelfCheck()
{
    m_status->setText(QStringLiteral("自检中…"));
    emit SelfCheckRequested();
}

void MainWindow::OnSelfCheckDone(const QString &summary, const QString &detail, bool allOk)
{
    m_status->setText(summary);
    m_logEdit->appendPlainText(QStringLiteral("[自检] ") + summary);
    // 不跳转界面，直接弹框给出结果和失败原因
    QMessageBox box(this);
    box.setWindowTitle(QStringLiteral("自检结果"));
    box.setIcon(allOk ? QMessageBox::Information : QMessageBox::Warning);
    box.setText(summary);
    box.setInformativeText(detail);
    box.exec();
}

void MainWindow::ShowFindHint(const QRect &screenRect)
{
    if (!m_findHint) {
        m_findHint = new QWidget(this, Qt::FramelessWindowHint | Qt::Tool | Qt::WindowStaysOnTopHint);
        m_findHint->setObjectName(QStringLiteral("findHint"));
        m_findHint->setAttribute(Qt::WA_TranslucentBackground);
        m_findHint->setAttribute(Qt::WA_ShowWithoutActivating);
        m_findHint->setAttribute(Qt::WA_TransparentForMouseEvents);
        QVBoxLayout *hintLayout = new QVBoxLayout(m_findHint);
        hintLayout->setContentsMargins(0, 0, 0, 0);
        QLabel *tip = new QLabel(QStringLiteral("已找到聊天窗口"), m_findHint);
        tip->setAlignment(Qt::AlignCenter);
        tip->setStyleSheet(QStringLiteral(
            "background: rgba(0, 0, 0, 110); color: white; font-size: 20px;"
            "border: 2px solid rgb(80, 200, 120); border-radius: 10px;"));
        hintLayout->addWidget(tip);
    }
    // screenRect 来自 Win32（物理像素），不能用 Qt 逻辑坐标的 screenAt 去找屏幕
    QScreen *screen = QGuiApplication::primaryScreen();
    const QList<QScreen *> screens = QGuiApplication::screens();
    for (int i = 0; i < screens.size(); ++i) {
        QScreen *item = screens.at(i);
        const qreal itemRatio = item->devicePixelRatio() > 0.1 ? item->devicePixelRatio() : 1.0;
        const QRect geo = item->geometry();
        const QRect physical(int(geo.x() * itemRatio), int(geo.y() * itemRatio),
                             int(geo.width() * itemRatio), int(geo.height() * itemRatio));
        if (physical.intersects(screenRect)) {
            screen = item;
            break;
        }
    }
    double ratio = screen ? screen->devicePixelRatio() : 1.0;
    if (ratio <= 0.0)
        ratio = 1.0;
    m_findHint->setGeometry(int(screenRect.x() / ratio), int(screenRect.y() / ratio),
                            int(screenRect.width() / ratio), int(screenRect.height() / ratio));
    m_findHint->show();
    m_findHint->raise();
    QTimer::singleShot(1800, m_findHint, &QWidget::hide);
}

void MainWindow::OnSend()
{
    const QString text = m_txtSend->toPlainText().trimmed();
    if (text.isEmpty()) {
        m_status->setText(QStringLiteral("内容为空"));
        return;
    }
    m_status->setText(QStringLiteral("发送中"));
    // 手动点“发送”就是明确要发出，不受“自动回复”勾选状态影响
    emit SendRequested(text);
}

void MainWindow::OnSendConfirm(const QString &chat, const QString &text)
{
    QMessageBox box(this);
    box.setWindowTitle(QStringLiteral("会话不在白名单"));
    box.setIcon(QMessageBox::Warning);
    box.setText(QStringLiteral("当前会话「%1」不在白名单内。").arg(chat));
    box.setInformativeText(QStringLiteral("仍然发送这条消息吗？"));
    QPushButton *sendBtn = box.addButton(QStringLiteral("仍然发送"), QMessageBox::AcceptRole);
    box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
    box.setDefaultButton(sendBtn);
    box.exec();
    if (box.clickedButton() != sendBtn) {
        m_status->setText(QStringLiteral("已取消发送"));
        return;
    }
    m_status->setText(QStringLiteral("发送中"));
    emit ConfirmSendRequested(text);
}

void MainWindow::OnSaveCfg()
{
    Config cfg = Config::Load(AppPaths::Config());
    cfg.interval = m_intervalSpin->value();
    cfg.confirmDelayMs = m_confirmSpin->value();
    cfg.coveredPercent = m_coveredSpin->value();
    cfg.sendWaitMs = m_sendWaitSpin->value();
    cfg.userIdleMs = m_userIdleSpin->value();
    cfg.modelEnabled = m_chkEnter->isChecked();
    cfg.allowedChats.clear();
    const QStringList lines = m_allowedEdit->toPlainText().split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (int i = 0; i < lines.size(); ++i) {
        const QString item = lines.at(i).trimmed();
        if (!item.isEmpty())
            cfg.allowedChats.append(item);
    }
    cfg.apiBase = m_apiBaseEdit->text().trimmed();
    cfg.modelName = m_modelEdit->text().trimmed();
    cfg.reasoningModel = m_reasonModelEdit->text().trimmed();
    cfg.apiKey = m_apiKeyEdit->text().trimmed();
    cfg.temperature = m_tempCombo->currentData().toDouble();
    cfg.historyLimit = m_historySpin->value();
    cfg.maxReplyChars = m_maxCharsSpin->value();
    cfg.botName = m_botNameEdit->text().trimmed();
    cfg.ownerName = m_ownerNameEdit->text().trimmed();
    cfg.memoryEnabled = m_chkMemory->isChecked();
    cfg.modelLog = m_chkModelLog->isChecked();
    cfg.systemPrompt = m_promptEdit->toPlainText().trimmed();
    cfg.systemRules = m_rulesEdit->toPlainText().trimmed();

    cfg.modelPollMs = m_pollMsSpin->value();
    cfg.requestTimeoutMs = m_timeoutSpin->value() * 1000;
    cfg.replyDelayMinMs = m_delayMinSpin->value();
    cfg.replyDelayMaxMs = m_delayMaxSpin->value();
    cfg.memoryMaxFacts = m_memFactsSpin->value();
    cfg.memoryFactChars = m_memCharsSpin->value();
    cfg.diaryInjectCount = m_diarySpin->value();

    cfg.Save(AppPaths::Config());

    // 本人画像和配置一起保存到通用记忆，自动学习内容会避开手写部分
    if (m_ownerBaseEdit) {
        const QStringList ownerLines = SplitProfileLines(m_ownerBaseEdit->toPlainText());
        const QString now =
            QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        Storage::UpdateObject(AppPaths::SelfMemory(), [&](QJsonObject &obj) {
            QJsonArray ownerArr;
            for (int i = 0; i < ownerLines.size() && i < 20; ++i)
                ownerArr.append(ownerLines.at(i).left(200));
            obj.insert(QStringLiteral("owner_base"), ownerArr);
            const QJsonArray old = obj.value(QStringLiteral("owner")).toArray();
            QJsonArray out;
            for (int i = 0; i < old.size(); ++i) {
                if (!old.at(i).isObject())
                    continue;
                const QString fact = MemoryStore::FactText(old.at(i)).trimmed();
                if (fact.isEmpty() || ownerLines.contains(fact))
                    continue;
                // 自动学习写入的是带 trust/status 的对象，保留原对象避免丢失字段
                out.append(old.at(i));
            }
            obj.insert(QStringLiteral("owner"), out);
            obj.insert(QStringLiteral("updated"), now);
        });
    }

    const bool monitorRunning = m_monitorRunning;
    QMetaObject::invokeMethod(
        m_model,
        [this, cfg, monitorRunning]() {
            m_model->ApplyConfig(cfg);
            if (cfg.modelEnabled && monitorRunning)
                m_model->Start();
            else if (!cfg.modelEnabled)
                m_model->Stop();
        },
        Qt::QueuedConnection);
    if (m_ownerModel) {
        QMetaObject::invokeMethod(
            m_ownerModel, [this, cfg]() { m_ownerModel->ApplyConfig(cfg); },
            Qt::QueuedConnection);
    }
    // 改了角色名/本人称呼，私聊页标签和两个分组标题都跟着变
    const QString botName = cfg.botName.trimmed().isEmpty() ? QStringLiteral("角色")
                                                            : cfg.botName.trimmed();
    const QString ownerTitle = cfg.ownerName.trimmed().isEmpty() ? QStringLiteral("我")
                                                                 : cfg.ownerName.trimmed();
    if (m_tabs && m_chatPage)
        m_tabs->setTabText(m_tabs->indexOf(m_chatPage), QStringLiteral(" %1 ").arg(botName));
    if (m_chatBox)
        m_chatBox->setTitle(QStringLiteral("懂你的%1").arg(botName));
    if (m_sendBox)
        m_sendBox->setTitle(QStringLiteral("爱你的%1").arg(ownerTitle));
    m_status->setText(QStringLiteral("参数已保存并生效"));
    // 保存提示保留 6 秒，避免被统计刷新立刻盖掉
    m_statusHoldUntil = QDateTime::currentMSecsSinceEpoch() + 6000;
    RefreshMood();
}

void MainWindow::OnPickRegions()
{
    const Config cfg = Config::Load(AppPaths::Config());
    const QString title = cfg.windowTitle.trimmed();
    const WId hwnd = WinUtil::FindWindowByTitle(title.isEmpty() ? QStringLiteral("微信") : title,
                                               cfg.windowProcesses);
    if (!hwnd) {
        m_status->setText(QStringLiteral("未找到微信窗口"));
        m_logEdit->appendPlainText(QStringLiteral("[layout] 未找到微信窗口，无法设置区域"));
        return;
    }
    WinRect rect;
    if (!WinUtil::WindowRectOf(hwnd, &rect)) {
        m_status->setText(QStringLiteral("无法读取微信窗口位置"));
        return;
    }
    const ScreenLayout layout = ScreenLayout::Load(AppPaths::Layout());
    WinUtil::BringToFront(hwnd);
    hide();

    RegionOverlay *overlay = new RegionOverlay(layout, QRect(rect.x, rect.y, rect.w, rect.h));
    connect(overlay, &RegionOverlay::LayoutConfirmed, this, &MainWindow::OnLayoutConfirmed);
    connect(overlay, &QObject::destroyed, this, &MainWindow::OnRegionOverlayClosed);
    overlay->show();
    overlay->raise();
    overlay->activateWindow();
    m_status->setText(QStringLiteral("区域编辑中：拖动或缩放矩形，Enter 保存，Esc 取消"));
}

void MainWindow::OnRegionOverlayClosed()
{
    show();
    raise();
    activateWindow();
}

void MainWindow::OnLayoutConfirmed(const ScreenLayout &layout)
{
    layout.Save(AppPaths::Layout());
    m_logEdit->appendPlainText(QStringLiteral("[layout] 截图区域已保存"));
    m_status->setText(QStringLiteral("截图区域已保存"));
}

void MainWindow::OnScanChatList()
{
    m_status->setText(QStringLiteral("正在识别会话列表…"));
    emit ChatListRequested();
}

void MainWindow::OnChatListScanned(const QStringList &names, const QString &error)
{
    if (!error.isEmpty()) {
        m_status->setText(error);
        m_logEdit->appendPlainText(QStringLiteral("[list] ") + error);
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("选择要加入白名单的会话"));
    QVBoxLayout *layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(QStringLiteral("勾选会话后点击“添加”，再保存全部设置。"), &dialog));
    QListWidget *list = new QListWidget(&dialog);
    list->setMinimumWidth(320);
    list->setMinimumHeight(260);

    QStringList existing;
    const QStringList lines = m_allowedEdit->toPlainText().split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (int i = 0; i < lines.size(); ++i) {
        const QString item = lines.at(i).trimmed();
        if (!item.isEmpty())
            existing.append(item);
    }
    for (int i = 0; i < names.size(); ++i) {
        QListWidgetItem *item = new QListWidgetItem(names.at(i), list);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(existing.contains(names.at(i)) ? Qt::Checked : Qt::Unchecked);
    }
    layout->addWidget(list, 1);

    QHBoxLayout *bar = new QHBoxLayout();
    bar->addStretch(1);
    QPushButton *btnAdd = new QPushButton(QStringLiteral("添加"), &dialog);
    QPushButton *btnCancel = new QPushButton(QStringLiteral("取消"), &dialog);
    bar->addWidget(btnAdd);
    bar->addWidget(btnCancel);
    layout->addLayout(bar);
    connect(btnAdd, &QPushButton::clicked, &dialog, &QDialog::accept);
    connect(btnCancel, &QPushButton::clicked, &dialog, &QDialog::reject);

    if (dialog.exec() != QDialog::Accepted)
        return;

    for (int i = 0; i < list->count(); ++i) {
        QListWidgetItem *item = list->item(i);
        if (item->checkState() != Qt::Checked)
            continue;
        const QString name = item->text().trimmed();
        if (!name.isEmpty() && !existing.contains(name))
            existing.append(name);
    }
    m_allowedEdit->setPlainText(existing.join(QLatin1Char('\n')));
    m_status->setText(QStringLiteral("白名单已更新，点击“保存全部设置”后生效"));
}

void MainWindow::OnClearLog()
{
    m_logEdit->clear();
    // 交给采集线程清空缓冲并写空文件，避免它稍后又把清空前的缓冲日志刷回文件
    if (m_core)
        QMetaObject::invokeMethod(m_core, "ClearLog", Qt::QueuedConnection);
    m_status->setText(QStringLiteral("日志已清空"));
}

void MainWindow::OnModelExchange(const QString &text)
{
    if (!m_modelLogEdit || text.isEmpty())
        return;
    m_modelLogEdit->appendPlainText(text);
    if (m_chkModelFollow && m_chkModelFollow->isChecked()) {
        // 文档高度要等事件循环才更新，直接设 maximum() 会停在旧位置
        QTimer::singleShot(0, this, [this]() {
            QScrollBar *bar = m_modelLogEdit->verticalScrollBar();
            bar->setValue(bar->maximum());
        });
    }
}

void MainWindow::OnCoreLog(const QString &line)
{
    m_logEdit->appendPlainText(line);
    if (m_chkFollow->isChecked())
        ScrollLogToEnd();
}

void MainWindow::OnModelLog(const QString &line)
{
    // 模型线程的日志除了显示在界面，也写入日志文件，方便重启后排查
    m_logEdit->appendPlainText(line);
    if (m_chkFollow->isChecked())
        ScrollLogToEnd();
    Storage::AppendText(AppPaths::Log(), line + QLatin1Char('\n'));
}

void MainWindow::ScrollLogToEnd()
{
    // appendPlainText 之后文档高度还没重算，立刻设 maximum() 会停在旧位置
    QTimer::singleShot(0, this, [this]() {
        QScrollBar *bar = m_logEdit->verticalScrollBar();
        bar->setValue(bar->maximum());
    });
}

void MainWindow::SetStatus(const QString &text, int minIntervalMs)
{
    if (!m_status || text.isEmpty())
        return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    // 保护期内不覆盖刚提示过的信息（保存成功、心情已重置等）
    if (now < m_statusHoldUntil)
        return;
    if (text == m_status->text())
        return;
    // 高频提示（模型请求中/已返回等）按间隔丢弃，避免状态栏来回闪
    if (minIntervalMs > 0 && now - m_statusChangeAt < minIntervalMs)
        return;
    m_status->setText(text);
    m_statusChangeAt = now;
}

void MainWindow::OnCoreStats(int unreplied, int pending, const QString &lastChange)
{
    Q_UNUSED(pending);
    Q_UNUSED(lastChange);
    // 待回复计数显示在运行页发送框下方的更新日期前面，不再刷到底部状态栏
    if (m_pendingLabel)
        m_pendingLabel->setText(QStringLiteral("待回复 %1 条").arg(unreplied));
}

void MainWindow::OnCoreView(const QString &chat, const QString &view)
{
    if (view.isEmpty())
        return;
    ShowPreview((chat.isEmpty() ? QStringLiteral("当前窗口") : chat) + QStringLiteral("\n\n") + view);
}

void MainWindow::OnCoreChatInfo(const QString &chat, bool group)
{
    if (!m_previewBox)
        return;
    if (chat.isEmpty())
        m_previewBox->setTitle(QStringLiteral("当前窗口的消息"));
    else
        m_previewBox->setTitle(QStringLiteral("当前窗口的消息 · %1（%2）")
                                   .arg(chat, group ? QStringLiteral("群聊") : QStringLiteral("私聊")));
}

void MainWindow::OnCoreSend(bool ok, const QString &text, const QString &error)
{
    if (ok) {
        m_txtSend->clear();
        if (!error.isEmpty())
            m_status->setText(error);
        else
            m_status->setText(QStringLiteral("已发送：") + text.left(24));
    } else {
        m_status->setText(QStringLiteral("发送失败：") + error);
    }
}

void MainWindow::OnCoreRunning(bool running)
{
    m_monitorRunning = running;
    m_btnStart->setEnabled(!running);
    m_btnStop->setEnabled(running);
    if (running) {
        m_pidLabel->setText(QStringLiteral("监控中..."));
    } else {
        m_pidLabel->setText(QStringLiteral("未运行"));
        if (m_pendingLabel)
            m_pendingLabel->setText(QStringLiteral("待回复 0 条"));
    }
}

void MainWindow::OnTestModel()
{
    Config cfg = Config::Load(AppPaths::Config());
    cfg.apiBase = m_apiBaseEdit->text().trimmed();
    cfg.modelName = m_modelEdit->text().trimmed();
    cfg.apiKey = m_apiKeyEdit->text().trimmed();
    cfg.temperature = m_tempCombo->currentData().toDouble();
    cfg.botName = m_botNameEdit->text().trimmed();
    cfg.ownerName = m_ownerNameEdit->text().trimmed();
    cfg.memoryEnabled = m_chkMemory->isChecked();
    cfg.modelLog = m_chkModelLog->isChecked();
    cfg.systemPrompt = m_promptEdit->toPlainText().trimmed();
    m_status->setText(QStringLiteral("正在测试连接…"));
    m_testing = true;
    QMetaObject::invokeMethod(
        m_model,
        [this, cfg]() {
            m_model->TestConnection(cfg);
        },
        Qt::QueuedConnection);
}

void MainWindow::OnModelStatus(const QString &text)
{
    // 测试连接的结果要立刻看到，其它模型状态和普通提示共用状态栏
    if (m_testing) {
        m_status->setText(text);
        m_statusChangeAt = QDateTime::currentMSecsSinceEpoch();
        if (text.startsWith(QStringLiteral("连接成功")) || text.startsWith(QStringLiteral("调用失败"))
            || text.startsWith(QStringLiteral("未配置"))
            || text.startsWith(QStringLiteral("正在请求中"))) {
            // 临时测试配置由 ModelWorker 在测试结束时自行恢复，避免和排队消息竞争
            m_testing = false;
        }
        return;
    }
    // 模型状态更新较频繁，2 秒内只显示最新的一条
    SetStatus(text, 2000);
}

void MainWindow::OnNotice(const QString &text)
{
    m_notice = text;
    m_noticeAt = QDateTime::currentMSecsSinceEpoch();
    m_status->setText(text);
}

void MainWindow::OnDirectiveFailed(const QString &target, const QString &reason)
{
    // 私聊里的“帮我传句话”没有真正发出去：在私聊记录里也留一条红字，避免用户以为已发
    if (m_chatView) {
        m_chatView->append(QStringLiteral("<p style='color:#c0392b'>[传话失败] %1：%2</p>")
                               .arg(target.toHtmlEscaped(), reason.toHtmlEscaped()));
    }
    m_status->setText(QStringLiteral("传话失败：") + reason);
}

void MainWindow::ShowPreview(const QString &text)
{
    m_preview->setPlainText(text);
    m_feedLabel->setText(QStringLiteral("更新于 %1")
                             .arg(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss"))));
}
