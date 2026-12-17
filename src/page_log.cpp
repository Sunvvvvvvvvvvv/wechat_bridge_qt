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

void MainWindow::BuildLogTab(QTabWidget *tabs)
{
    QWidget *page = new QWidget(tabs);
    QVBoxLayout *layout = new QVBoxLayout(page);
    QTabWidget *logs = new QTabWidget(page);

    // 运行日志
    QWidget *runPage = new QWidget(logs);
    QVBoxLayout *runLayout = new QVBoxLayout(runPage);
    runLayout->setContentsMargins(0, 0, 0, 0);
    m_logEdit = new QPlainTextEdit(runPage);
    m_logEdit->setReadOnly(true);
    m_logEdit->setMaximumBlockCount(3000);
    runLayout->addWidget(m_logEdit, 1);
    QHBoxLayout *runBar = new QHBoxLayout();
    QPushButton *btnClear = new QPushButton(QStringLiteral("清空日志"), runPage);
    m_chkFollow = new QCheckBox(QStringLiteral("自动滚动"), runPage);
    m_chkFollow->setChecked(true);
    m_chkFollow->setToolTip(QStringLiteral("有新日志时自动滚动到末尾，方便盯最新进度"));
    runBar->addWidget(btnClear);
    runBar->addWidget(m_chkFollow);
    runBar->addStretch(1);
    runLayout->addLayout(runBar);
    logs->addTab(runPage, QStringLiteral("运行日志"));

    // 模型完整交互：开启后才记录，未开启时不产生任何内容
    QWidget *exchangePage = new QWidget(logs);
    QVBoxLayout *exchangeLayout = new QVBoxLayout(exchangePage);
    exchangeLayout->setContentsMargins(0, 0, 0, 0);
    m_modelLogEdit = new QPlainTextEdit(exchangePage);
    m_modelLogEdit->setReadOnly(true);
    m_modelLogEdit->setMaximumBlockCount(6000);
    m_modelLogEdit->setUndoRedoEnabled(false);
    m_modelLogEdit->setPlaceholderText(QStringLiteral("尚未开启记录"));
    exchangeLayout->addWidget(m_modelLogEdit, 1);
    QHBoxLayout *exchangeBar = new QHBoxLayout();
    QPushButton *btnClearExchange = new QPushButton(QStringLiteral("清空"), exchangePage);
    m_chkModelFollow = new QCheckBox(QStringLiteral("自动滚动"), exchangePage);
    m_chkModelFollow->setChecked(true);
    m_chkModelFollow->setToolTip(QStringLiteral("有新的交互记录时自动滚动到末尾"));
    exchangeBar->addWidget(btnClearExchange);
    exchangeBar->addWidget(m_chkModelFollow);
    exchangeBar->addStretch(1);
    exchangeLayout->addLayout(exchangeBar);
    logs->addTab(exchangePage, QStringLiteral("模型交互"));

    layout->addWidget(logs, 1);
    tabs->addTab(page, QStringLiteral(" 日志 "));
    m_logPage = page;

    connect(btnClear, &QPushButton::clicked, this, &MainWindow::OnClearLog);
    connect(btnClearExchange, &QPushButton::clicked, m_modelLogEdit, &QPlainTextEdit::clear);
    // 切到日志页时直接定位到最新一行
    connect(tabs, &QTabWidget::currentChanged, this, [this, tabs](int index) {
        if (tabs->widget(index) == m_logPage)
            ScrollLogToEnd();
    });
}
