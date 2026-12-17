#include "mainwindow.h"

#include "apppaths.h"
#include "bridgecore.h"
#include "config.h"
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

void MainWindow::BuildConfigSections(QWidget *page, QVBoxLayout *layout)
{
    const Config cfg = Config::Load(AppPaths::Config());

    QGroupBox *capBox = new QGroupBox(QStringLiteral("采集与发送"), page);
    QGridLayout *capGrid = new QGridLayout(capBox);
    m_intervalSpin = new QDoubleSpinBox(capBox);
    m_intervalSpin->setRange(0.3, 60.0);
    m_intervalSpin->setDecimals(1);
    m_intervalSpin->setSingleStep(0.5);
    m_intervalSpin->setSuffix(QStringLiteral(" 秒"));
    m_intervalSpin->setValue(cfg.interval);
    m_confirmSpin = new QSpinBox(capBox);
    m_confirmSpin->setRange(0, 3000);
    m_confirmSpin->setSingleStep(50);
    m_confirmSpin->setSuffix(QStringLiteral(" ms"));
    m_confirmSpin->setValue(cfg.confirmDelayMs);
    m_coveredSpin = new QSpinBox(capBox);
    m_coveredSpin->setRange(0, 100);
    m_coveredSpin->setSuffix(QStringLiteral(" %"));
    m_coveredSpin->setValue(cfg.coveredPercent);
    m_sendWaitSpin = new QSpinBox(capBox);
    m_sendWaitSpin->setRange(0, 5000);
    m_sendWaitSpin->setSingleStep(50);
    m_sendWaitSpin->setSuffix(QStringLiteral(" ms"));
    m_sendWaitSpin->setValue(cfg.sendWaitMs);
    m_userIdleSpin = new QSpinBox(capBox);
    m_userIdleSpin->setRange(0, 5000);
    m_userIdleSpin->setSingleStep(100);
    m_userIdleSpin->setSuffix(QStringLiteral(" ms"));
    m_userIdleSpin->setSpecialValueText(QStringLiteral("不等待"));
    m_userIdleSpin->setValue(cfg.userIdleMs);
    capGrid->addWidget(new QLabel(QStringLiteral("每次检查间隔"), capBox), 0, 0);
    capGrid->addWidget(m_intervalSpin, 0, 1);
    capGrid->addWidget(new QLabel(QStringLiteral("画面确认延迟"), capBox), 0, 2);
    capGrid->addWidget(m_confirmSpin, 0, 3);
    capGrid->addWidget(new QLabel(QStringLiteral("遮挡跳过阈值"), capBox), 1, 0);
    capGrid->addWidget(m_coveredSpin, 1, 1);
    capGrid->addWidget(new QLabel(QStringLiteral("发送后等待"), capBox), 1, 2);
    capGrid->addWidget(m_sendWaitSpin, 1, 3);
    capGrid->addWidget(new QLabel(QStringLiteral("键鼠空闲等待"), capBox), 2, 0);
    capGrid->addWidget(m_userIdleSpin, 2, 1);
    layout->addWidget(capBox);

    QGroupBox *chatBox = new QGroupBox(QStringLiteral("会话白名单"), page);
    QVBoxLayout *chatLayout = new QVBoxLayout(chatBox);
    chatLayout->addWidget(new QLabel(
        QStringLiteral("授权给模型回复的会话列表（每行一个，留空则不回复任何会话）"), chatBox));
    m_allowedEdit = new QPlainTextEdit(chatBox);
    m_allowedEdit->setFixedHeight(72);
    m_allowedEdit->setPlainText(cfg.allowedChats.join(QLatin1Char('\n')));
    chatLayout->addWidget(m_allowedEdit);
    QHBoxLayout *chatBar = new QHBoxLayout();
    QPushButton *btnScanChats = new QPushButton(QStringLiteral("识别会话列表"), chatBox);
    // 不写死宽度，交给样式表的内边距和文字长度算，换字体/缩放也不会被截断
    chatBar->addStretch(1);
    chatBar->addWidget(btnScanChats);
    chatLayout->addLayout(chatBar);
    layout->addWidget(chatBox);
    connect(btnScanChats, &QPushButton::clicked, this, &MainWindow::OnScanChatList);

    QGroupBox *areaBox = new QGroupBox(QStringLiteral("截图区域"), page);
    QVBoxLayout *areaLayout = new QVBoxLayout(areaBox);
    QLabel *areaTip = new QLabel(
        QStringLiteral("点击“区域识别”，在微信窗口上拖动四个区域框，按 Enter 保存。"), areaBox);
    areaTip->setWordWrap(true);
    QPushButton *btnRegions = new QPushButton(QStringLiteral("区域识别"), areaBox);
    btnRegions->setFixedWidth(100);
    areaLayout->addWidget(areaTip);
    QHBoxLayout *areaBar = new QHBoxLayout();
    areaBar->addStretch(1);
    areaBar->addWidget(btnRegions);
    areaLayout->addLayout(areaBar);
    layout->addWidget(areaBox);
    connect(btnRegions, &QPushButton::clicked, this, &MainWindow::OnPickRegions);
    m_intervalSpin->setToolTip(
        QStringLiteral("每隔多久截屏识别一次；越小响应越快，CPU 占用越高"));
    m_confirmSpin->setToolTip(
        QStringLiteral("画面变化后先等这么久再重新截图确认，避免动画、输入框闪烁造成的假消息"));
    m_coveredSpin->setToolTip(QStringLiteral("微信窗口被其他窗口遮挡超过该比例时跳过本轮识别"));
    m_sendWaitSpin->setToolTip(
        QStringLiteral("粘贴完成后等待多久再按回车，网络或输入框卡顿时可调大"));
    m_userIdleSpin->setToolTip(
        QStringLiteral("检测到你正在用键鼠时，自动回复先排队；你停手超过这么久才真正发送。0 表示不等待"));
    m_allowedEdit->setToolTip(
        QStringLiteral("只有这里列出的会话才会自动回复；白名单是最高优先级限制，不在名单内的会话不会发送"));
}

void MainWindow::BuildModelTab(QTabWidget *tabs)
{
    QWidget *page = new QWidget(tabs);
    QVBoxLayout *layout = new QVBoxLayout(page);
    const Config cfg = Config::Load(AppPaths::Config());

    QGroupBox *apiBox = new QGroupBox(QStringLiteral("接口（OpenAI 兼容）"), page);
    QFormLayout *apiForm = new QFormLayout(apiBox);
    m_apiBaseEdit = new QLineEdit(cfg.apiBase, apiBox);
    m_modelEdit = new QLineEdit(cfg.modelName, apiBox);
    m_reasonModelEdit = new QLineEdit(cfg.reasoningModel, apiBox);
    m_apiKeyEdit = new QLineEdit(cfg.apiKey, apiBox);
    m_apiKeyEdit->setEchoMode(QLineEdit::Password);
    m_apiKeyEdit->setPlaceholderText(QStringLiteral("留空则读取程序目录的 api_key.txt"));
    QPushButton *btnTest = new QPushButton(QStringLiteral("测试连接"), apiBox);
    btnTest->setFixedWidth(100);
    QHBoxLayout *keyBar = new QHBoxLayout();
    keyBar->addWidget(m_apiKeyEdit, 1);
    keyBar->addWidget(btnTest);
    apiForm->addRow(QStringLiteral("接口地址"), m_apiBaseEdit);
    apiForm->addRow(QStringLiteral("模型名"), m_modelEdit);
    apiForm->addRow(QStringLiteral("思考模型"), m_reasonModelEdit);
    apiForm->addRow(QStringLiteral("API Key"), keyBar);
    layout->addWidget(apiBox);

    BuildConfigSections(page, layout);

    QGroupBox *genBox = new QGroupBox(QStringLiteral("回复生成"), page);
    QFormLayout *genForm = new QFormLayout(genBox);
    m_tempCombo = new QComboBox(genBox);
    m_tempCombo->addItem(QStringLiteral("稳定（固定格式）"), 0.3);
    m_tempCombo->addItem(QStringLiteral("平衡（日常聊天）"), 0.7);
    m_tempCombo->addItem(QStringLiteral("自然（默认）"), 0.9);
    m_tempCombo->addItem(QStringLiteral("活跃（想法较多）"), 1.0);
    m_tempCombo->addItem(QStringLiteral("发散（思维发散）"), 1.3);
    m_tempCombo->setToolTip(QStringLiteral("控制同样消息生成的回复差异程度"));
    m_tempCombo->setCurrentIndex(NearestTemperatureIndex(m_tempCombo, cfg.temperature));
    m_historySpin = new QSpinBox(genBox);
    m_historySpin->setRange(0, 50);
    m_historySpin->setSuffix(QStringLiteral(" 条"));
    m_historySpin->setToolTip(QStringLiteral("群聊时携带的历史消息条数；私聊固定为最近 8 条"));
    m_historySpin->setValue(cfg.historyLimit);
    m_maxCharsSpin = new QSpinBox(genBox);
    m_maxCharsSpin->setRange(10, 300);
    m_maxCharsSpin->setSuffix(QStringLiteral(" 字"));
    m_maxCharsSpin->setValue(cfg.maxReplyChars);
    genForm->addRow(QStringLiteral("回复随机性"), m_tempCombo);
    genForm->addRow(QStringLiteral("携带历史消息条数"), m_historySpin);
    genForm->addRow(QStringLiteral("单条回复建议字数"), m_maxCharsSpin);
    layout->addWidget(genBox);

    QGroupBox *runBox = new QGroupBox(QStringLiteral("模型运行参数"), page);
    QGridLayout *runGrid = new QGridLayout(runBox);
    m_pollMsSpin = new QSpinBox(runBox);
    m_pollMsSpin->setRange(200, 30000);
    m_pollMsSpin->setSingleStep(200);
    m_pollMsSpin->setSuffix(QStringLiteral(" ms"));
    m_pollMsSpin->setToolTip(QStringLiteral("同一会话在该时间内收到的连续消息会合并成一次请求"));
    m_pollMsSpin->setValue(cfg.modelPollMs);
    m_timeoutSpin = new QSpinBox(runBox);
    m_timeoutSpin->setRange(5, 300);
    m_timeoutSpin->setSuffix(QStringLiteral(" 秒"));
    m_timeoutSpin->setValue(cfg.requestTimeoutMs / 1000);
    m_delayMinSpin = new QSpinBox(runBox);
    m_delayMinSpin->setRange(0, 10000);
    m_delayMinSpin->setSingleStep(100);
    m_delayMinSpin->setSuffix(QStringLiteral(" ms"));
    m_delayMinSpin->setToolTip(QStringLiteral("模型生成后先随机等待这段时间再发送，模拟真人打字"));
    m_delayMinSpin->setValue(cfg.replyDelayMinMs);
    m_delayMaxSpin = new QSpinBox(runBox);
    m_delayMaxSpin->setRange(0, 20000);
    m_delayMaxSpin->setSingleStep(100);
    m_delayMaxSpin->setSuffix(QStringLiteral(" ms"));
    m_delayMaxSpin->setToolTip(QStringLiteral("模型生成后先随机等待这段时间再发送，模拟真人打字"));
    m_delayMaxSpin->setValue(cfg.replyDelayMaxMs);
    m_memFactsSpin = new QSpinBox(runBox);
    m_memFactsSpin->setRange(1, 200);
    m_memFactsSpin->setSuffix(QStringLiteral(" 条"));
    m_memFactsSpin->setToolTip(QStringLiteral("每个会话最多保存的条数；构造提示词时只注入最近 20 条"));
    m_memFactsSpin->setValue(cfg.memoryMaxFacts);
    m_memCharsSpin = new QSpinBox(runBox);
    m_memCharsSpin->setRange(10, 300);
    m_memCharsSpin->setSuffix(QStringLiteral(" 字"));
    m_memCharsSpin->setValue(cfg.memoryFactChars);
    m_diarySpin = new QSpinBox(runBox);
    m_diarySpin->setRange(0, 8);
    m_diarySpin->setSuffix(QStringLiteral(" 条"));
    m_diarySpin->setToolTip(QStringLiteral("私聊时注入多少条群聊事件，最多 8 条，0 表示不注入"));
    m_diarySpin->setValue(cfg.diaryInjectCount);
    runGrid->addWidget(new QLabel(QStringLiteral("消息合并等待"), runBox), 0, 0);
    runGrid->addWidget(m_pollMsSpin, 0, 1);
    runGrid->addWidget(new QLabel(QStringLiteral("请求超时"), runBox), 0, 2);
    runGrid->addWidget(m_timeoutSpin, 0, 3);
    runGrid->addWidget(new QLabel(QStringLiteral("回复延迟下限"), runBox), 1, 0);
    runGrid->addWidget(m_delayMinSpin, 1, 1);
    runGrid->addWidget(new QLabel(QStringLiteral("回复延迟上限"), runBox), 1, 2);
    runGrid->addWidget(m_delayMaxSpin, 1, 3);
    runGrid->addWidget(new QLabel(QStringLiteral("记忆最多保留"), runBox), 2, 0);
    runGrid->addWidget(m_memFactsSpin, 2, 1);
    runGrid->addWidget(new QLabel(QStringLiteral("单条记忆字数上限"), runBox), 2, 2);
    runGrid->addWidget(m_memCharsSpin, 2, 3);
    runGrid->addWidget(new QLabel(QStringLiteral("私聊注入群事件"), runBox), 3, 0);
    runGrid->addWidget(m_diarySpin, 3, 1);
    layout->addWidget(runBox);

    // 通用记忆里的手写本人画像，放在本人称呼旁边一起保存
    const QJsonObject soul = Storage::LoadObject(AppPaths::SelfMemory());
    QGroupBox *promptBox = new QGroupBox(QStringLiteral("角色与本人"), page);
    QVBoxLayout *promptLayout = new QVBoxLayout(promptBox);
    m_botNameEdit = new QLineEdit(cfg.botName, promptBox);
    m_botNameEdit->setPlaceholderText(QStringLiteral("角色的名字，仅用于人设提示，不会改微信昵称"));
    promptLayout->addWidget(new QLabel(QStringLiteral("角色名"), promptBox));
    promptLayout->addWidget(m_botNameEdit);
    m_ownerNameEdit = new QLineEdit(cfg.ownerName, promptBox);
    m_ownerNameEdit->setPlaceholderText(QStringLiteral("别人在聊天里怎么称呼你，例如：张三"));
    promptLayout->addWidget(new QLabel(QStringLiteral("本人称呼"), promptBox));
    promptLayout->addWidget(m_ownerNameEdit);
    promptLayout->addWidget(new QLabel(QStringLiteral("本人画像"), promptBox));
    m_ownerBaseEdit = new QPlainTextEdit(promptBox);
    m_ownerBaseEdit->setFixedHeight(70);
    m_ownerBaseEdit->setPlaceholderText(
        QStringLiteral("例如：职业为程序员；不喜欢在群里提工作；喜欢玩游戏"));
    m_ownerBaseEdit->setPlainText(
        JoinProfileLines(soul.value(QStringLiteral("owner_base")).toArray()));
    promptLayout->addWidget(m_ownerBaseEdit);
    promptLayout->addWidget(new QLabel(QStringLiteral("角色设定"), promptBox));
    m_promptEdit = new QPlainTextEdit(promptBox);
    m_promptEdit->setPlainText(cfg.systemPrompt);
    m_promptEdit->setPlaceholderText(QStringLiteral("角色性格、背景、说话习惯等，清空则使用内置默认"));
    m_promptEdit->setFixedHeight(110);
    promptLayout->addWidget(m_promptEdit);
    promptLayout->addWidget(new QLabel(QStringLiteral("说话方式和规则"), promptBox));
    m_rulesEdit = new QPlainTextEdit(promptBox);
    m_rulesEdit->setPlainText(cfg.systemRules);
    m_rulesEdit->setFixedHeight(120);
    promptLayout->addWidget(m_rulesEdit);
    QHBoxLayout *promptBar = new QHBoxLayout();
    promptBar->addStretch(1);
    QPushButton *btnResetPrompt = new QPushButton(QStringLiteral("恢复默认提示词"), promptBox);
    promptBar->addWidget(btnResetPrompt);
    promptLayout->addLayout(promptBar);
    layout->addWidget(promptBox);
    connect(btnResetPrompt, &QPushButton::clicked, this, &MainWindow::OnResetPrompt);

    QGroupBox *ruleBox =
        new QGroupBox(QStringLiteral("言行禁忌"), page);
    QVBoxLayout *ruleLayout = new QVBoxLayout(ruleBox);
    m_ruleTable = new QTableWidget(0, 3, ruleBox);
    m_ruleTable->setHorizontalHeaderLabels(
        QStringList() << QStringLiteral("禁忌内容") << QStringLiteral("生效范围")
                      << QStringLiteral("状态"));
    m_ruleTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_ruleTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_ruleTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_ruleTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_ruleTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_ruleTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_ruleTable->verticalHeader()->setVisible(false);
    m_ruleTable->setMinimumHeight(150);
    ruleLayout->addWidget(m_ruleTable, 1);
    QHBoxLayout *ruleBar = new QHBoxLayout();
    QPushButton *btnAddRule = new QPushButton(QStringLiteral("新增"), ruleBox);
    QPushButton *btnEditRule = new QPushButton(QStringLiteral("编辑"), ruleBox);
    QPushButton *btnToggleRule = new QPushButton(QStringLiteral("停用/启用"), ruleBox);
    QPushButton *btnDeleteRule = new QPushButton(QStringLiteral("删除"), ruleBox);
    ruleBar->addWidget(btnAddRule);
    ruleBar->addWidget(btnEditRule);
    ruleBar->addWidget(btnToggleRule);
    ruleBar->addWidget(btnDeleteRule);
    ruleBar->addStretch(1);
    ruleLayout->addLayout(ruleBar);
    layout->addWidget(ruleBox);
    connect(btnAddRule, &QPushButton::clicked, this, &MainWindow::OnAddRule);
    connect(btnEditRule, &QPushButton::clicked, this, &MainWindow::OnEditRule);
    connect(btnToggleRule, &QPushButton::clicked, this, &MainWindow::OnToggleRule);
    connect(btnDeleteRule, &QPushButton::clicked, this, &MainWindow::OnDeleteRule);
    RefreshRuleTable();

    QHBoxLayout *bar = new QHBoxLayout();
    m_chkMemory = new QCheckBox(QStringLiteral("启用长期记忆"), page);
    m_chkMemory->setToolTip(QStringLiteral(
        "关闭后不再记录会话事实和群事件；本人画像与言行禁忌仍由私聊维护并生效"));
    m_chkMemory->setChecked(cfg.memoryEnabled);
    bar->addWidget(m_chkMemory);
    m_chkModelLog = new QCheckBox(QStringLiteral("记录模型交互"), page);
    m_chkModelLog->setToolTip(
        QStringLiteral("在「日志 → 模型交互」里显示每次请求的完整提示词和响应；"
                       "不勾选时完全不记录，也不做额外格式化"));
    m_chkModelLog->setChecked(cfg.modelLog);
    bar->addWidget(m_chkModelLog);
    QPushButton *btnShowMemory = new QPushButton(QStringLiteral("查看记忆"), page);
    btnShowMemory->setToolTip(QStringLiteral("预览长期记忆内容，包括各会话事实、群事件和通用记忆"));
    bar->addWidget(btnShowMemory);
    connect(btnShowMemory, &QPushButton::clicked, this, &MainWindow::OnShowMemory);
    QPushButton *btnMem = new QPushButton(QStringLiteral("打开记忆目录"), page);
    bar->addWidget(btnMem);
    bar->addStretch(1);
    QPushButton *btnSave = new QPushButton(QStringLiteral("保存全部设置"), page);
    btnSave->setToolTip(QStringLiteral("保存配置页的全部设置"));
    bar->addWidget(btnSave);
    layout->addLayout(bar);
    layout->addStretch(1);

    QScrollArea *modelScroll = new QScrollArea();
    modelScroll->setWidgetResizable(true);
    modelScroll->setWidget(page);
    modelScroll->setFrameShape(QFrame::NoFrame);
    tabs->addTab(modelScroll, QStringLiteral(" 配置 "));

    connect(btnTest, &QPushButton::clicked, this, &MainWindow::OnTestModel);
    connect(btnSave, &QPushButton::clicked, this, &MainWindow::OnSaveCfg);
    connect(btnMem, &QPushButton::clicked, this, &MainWindow::OnOpenMemory);

    // 配置项说明
    m_apiBaseEdit->setToolTip(
        QStringLiteral("OpenAI 兼容接口地址，例如 https://api.deepseek.com/v1"));
    m_modelEdit->setToolTip(
        QStringLiteral("调用的模型名，例如 deepseek-chat，需与接口提供方一致"));
    m_reasonModelEdit->setToolTip(
        QStringLiteral("界面私聊和记忆整理使用的思考模型（更聪明但更慢），"
                       "例如 deepseek-reasoner；留空表示这些环节也用普通模型"));
    m_apiKeyEdit->setToolTip(
        QStringLiteral("接口密钥；留空时读取程序目录下的 api_key.txt"));
    m_historySpin->setToolTip(
        QStringLiteral("每次请求携带多少条历史消息，越多对话越连贯，消耗的 token 也越多"));
    m_maxCharsSpin->setToolTip(
        QStringLiteral("提示模型尽量控制在这个字数内；即使超出也会完整发出，不做截断"));
    m_timeoutSpin->setToolTip(
        QStringLiteral("单次模型请求最长等待时间，超时按失败处理并跳过本条"));
    m_delayMinSpin->setToolTip(
        QStringLiteral("生成回复后随机等待的下限，模拟真人打字节奏"));
    m_delayMaxSpin->setToolTip(
        QStringLiteral("生成回复后随机等待的上限，和下限一起决定发送延迟范围"));
    m_memFactsSpin->setToolTip(
        QStringLiteral("每个会话最多保留多少条长期记忆，超出后旧的会被丢弃"));
    m_memCharsSpin->setToolTip(
        QStringLiteral("单条长期记忆最多保留多少字，防止记忆膨胀"));
    m_botNameEdit->setToolTip(
        QStringLiteral("角色的名字，只用于人设提示和界面显示，不会修改微信昵称"));
    m_ownerNameEdit->setToolTip(
        QStringLiteral("别人在聊天里怎么称呼你；提到这个名字时模型会重点回应并维护你"));
    m_promptEdit->setToolTip(
        QStringLiteral("角色性格、背景、说话习惯等；清空则使用内置的默认人设"));
    m_rulesEdit->setToolTip(
        QStringLiteral("对输出格式和语气的硬性要求（JSON 字段、字数、禁忌等）；清空恢复默认"));
}
