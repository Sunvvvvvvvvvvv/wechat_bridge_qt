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
#include <QTextDocument>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

void MainWindow::BuildChatTab(QTabWidget *tabs)
{
    QWidget *page = new QWidget(tabs);
    QVBoxLayout *layout = new QVBoxLayout(page);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->setSpacing(6);

    const Config cfg = Config::Load(AppPaths::Config());
    const QString roleName = cfg.botName.trimmed().isEmpty() ? QStringLiteral("角色")
                                                             : cfg.botName.trimmed();
    const QString ownerName = cfg.ownerName.trimmed().isEmpty() ? QStringLiteral("我")
                                                                : cfg.ownerName.trimmed();
    const QString ownerTitle = cfg.ownerName.trimmed().isEmpty() ? QStringLiteral("我")
                                                                 : cfg.ownerName.trimmed();

    m_chatBox = new QGroupBox(QStringLiteral("懂你的%1").arg(roleName), page);
    QVBoxLayout *chatLayout = new QVBoxLayout(m_chatBox);
    // 心情跟随私聊更新，放在聊天区顶部最直观
    QHBoxLayout *moodBar = new QHBoxLayout();
    m_moodLabel = new QLabel(QStringLiteral("当前心情：未设置"), m_chatBox);
    m_moodLabel->setToolTip(QStringLiteral("心情由模型在每次回复时自动更新，12 小时后自动失效"));
    m_btnResetMood = new QPushButton(QStringLiteral("重置心情"), m_chatBox);
    m_btnResetMood->setToolTip(QStringLiteral("清空全局心情和当前会话的心情，下一条回复重新开始"));
    moodBar->addWidget(m_moodLabel);
    moodBar->addStretch(1);
    moodBar->addWidget(m_btnResetMood);
    chatLayout->addLayout(moodBar);
    m_chatView = new QTextBrowser(m_chatBox);
    m_chatView->setOpenLinks(false);
    // 仅保留最近一段私聊记录，避免长时间运行界面不断追加导致内存增长
    m_chatView->document()->setMaximumBlockCount(400);
    chatLayout->addWidget(m_chatView, 1);
    layout->addWidget(m_chatBox, 1);

    m_sendBox = new QGroupBox(QStringLiteral("爱你的%1").arg(ownerTitle), page);
    QVBoxLayout *sendLayout = new QVBoxLayout(m_sendBox);
    sendLayout->setSpacing(6);
    m_chatInput = new QPlainTextEdit(m_sendBox);
    m_chatInput->setFixedHeight(56);
    m_chatInput->setTabChangesFocus(true);
    m_chatInput->installEventFilter(this);
    sendLayout->addWidget(m_chatInput);

    // 提示和发送按钮同一行，输入区不再留大块空白
    QHBoxLayout *bar = new QHBoxLayout();
    QLabel *inputHint = new QLabel(
        QStringLiteral("Enter 发送，Shift+Enter 换行"),
        m_sendBox);
    inputHint->setStyleSheet(QStringLiteral("color:#8d94a3;"));
    bar->addWidget(inputHint);
    bar->addStretch(1);
    m_chatSend = new QPushButton(QStringLiteral("发送"), m_sendBox);
    m_chatSend->setMinimumWidth(80);
    bar->addWidget(m_chatSend);
    sendLayout->addLayout(bar);
    layout->addWidget(m_sendBox);

    m_chatPage = page;
    tabs->addTab(page, QStringLiteral(" %1 ").arg(roleName));

    connect(m_btnResetMood, &QPushButton::clicked, this, &MainWindow::OnResetMood);
    connect(tabs, &QTabWidget::currentChanged, this, [this, tabs, page](int index) {
        if (tabs->widget(index) == page) {
            RefreshMood();
            emit OwnerChatEntered();
        }
    });
    RefreshMood();

    // 回显最近的私聊记录（和本人画像、言行禁忌存在同一个文件）
    const QJsonArray lines = Storage::LoadObject(AppPaths::SelfMemory())
                                 .value(QStringLiteral("owner_chat"))
                                 .toArray();
    const int start = qMax(0, lines.size() - 20);
    for (int i = start; i < lines.size(); ++i) {
        const QJsonObject line = lines.at(i).toObject();
        const bool mine = line.value(QStringLiteral("role")).toString() == QStringLiteral("user");
        const QString body = line.value(QStringLiteral("text")).toString().toHtmlEscaped();
        m_chatView->append(QStringLiteral("<p><b>%1：</b>%2</p>")
                               .arg(mine ? ownerName : roleName, body));
    }

    connect(m_chatSend, &QPushButton::clicked, this, &MainWindow::OnOwnerChatSend);
}
