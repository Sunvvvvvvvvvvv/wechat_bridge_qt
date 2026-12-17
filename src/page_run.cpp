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

void MainWindow::BuildRunTab(QTabWidget *tabs)
{
    QWidget *page = new QWidget(tabs);
    QVBoxLayout *layout = new QVBoxLayout(page);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->setSpacing(6);

    QHBoxLayout *bar = new QHBoxLayout();
    m_btnStart = new QPushButton(QStringLiteral("启动监控"), page);
    m_btnStop = new QPushButton(QStringLiteral("停止监控"), page);
    m_btnSelfCheck = new QPushButton(QStringLiteral("环境自检"), page);
    m_btnSelfCheck->setToolTip(QStringLiteral("检查窗口、截图区域、OCR 和模型配置是否正常"));
    m_btnStop->setEnabled(false);
    bar->addWidget(m_btnStart);
    bar->addWidget(m_btnStop);
    bar->addWidget(m_btnSelfCheck);
    // 按钮后面只显示运行状态，其余提示统一放到底部状态栏
    m_pidLabel = new QLabel(QStringLiteral("未运行"), page);
    bar->addWidget(m_pidLabel);
    bar->addStretch(1);
    layout->addLayout(bar);

    QGroupBox *previewBox = new QGroupBox(QStringLiteral("当前窗口的消息"), page);
    m_previewBox = previewBox;
    QVBoxLayout *previewLayout = new QVBoxLayout(previewBox);
    m_preview = new QPlainTextEdit(previewBox);
    m_preview->setReadOnly(true);
    previewLayout->addWidget(m_preview, 1);
    layout->addWidget(previewBox, 1);

    QGroupBox *sendBox = new QGroupBox(QStringLiteral("发送消息"), page);
    QVBoxLayout *sendLayout = new QVBoxLayout(sendBox);
    m_txtSend = new QPlainTextEdit(sendBox);
    m_txtSend->setFixedHeight(72);
    sendLayout->addWidget(m_txtSend);
    QHBoxLayout *sendBar = new QHBoxLayout();
    m_pendingLabel = new QLabel(QStringLiteral("待回复 0 条"), sendBox);
    sendBar->addWidget(m_pendingLabel);
    sendBar->addSpacing(10);
    m_feedLabel = new QLabel(QStringLiteral("尚未读取"), sendBox);
    sendBar->addWidget(m_feedLabel);
    sendBar->addStretch(1);
    m_chkEnter = new QCheckBox(QStringLiteral("自动回复"), sendBox);
    m_chkEnter->setChecked(Config::Load(AppPaths::Config()).modelEnabled);
    sendBar->addWidget(m_chkEnter);
    sendBar->addSpacing(8);
    QPushButton *btnSend = new QPushButton(QStringLiteral("发送"), sendBox);
    sendBar->addWidget(btnSend);
    sendLayout->addLayout(sendBar);
    layout->addWidget(sendBox);

    tabs->addTab(page, QStringLiteral(" 运行 "));

    connect(m_btnStart, &QPushButton::clicked, this, &MainWindow::OnStart);
    connect(m_btnStop, &QPushButton::clicked, this, &MainWindow::OnStop);
    connect(m_btnSelfCheck, &QPushButton::clicked, this, &MainWindow::OnSelfCheck);
    connect(btnSend, &QPushButton::clicked, this, &MainWindow::OnSend);
    connect(m_chkEnter, &QCheckBox::toggled, this, &MainWindow::OnAutoReplyToggled);

    // 配置项说明
    m_txtSend->setToolTip(QStringLiteral("手动发送的内容，会粘贴到微信当前会话的输入框"));
    m_chkEnter->setToolTip(QStringLiteral(
        "控制是否自动生成并发送回复；不勾选时不会自动回复，需要手动发送"));
}
