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

void MainWindow::BuildAboutTab(QTabWidget *tabs)
{
    QWidget *page = new QWidget(tabs);
    QVBoxLayout *layout = new QVBoxLayout(page);
    QTextBrowser *view = new QTextBrowser(page);
    view->setOpenExternalLinks(true);
    view->setHtml(QStringLiteral(
        "<h2>微聊搭子 · 控制台</h2>"
        "<p>版本：v1.0</p>"
        "<h3>免责声明</h3>"
        "<p>本软件为个人自用工具，请在阅读并理解以下内容后使用。</p>"
        "<ol>"
        "<li>本软件仅供个人学习、技术研究与自用，不用于任何商业用途，也不对外提供任何形式的服务。</li>"
        "<li>本软件通过屏幕截图与本地 OCR 识别本机微信窗口内容，调用你自行配置的第三方大模型接口生成回复。"
        "聊天内容仅在本机处理并发送至你所配置的接口，开发者不收集、不上传、不存储任何数据。</li>"
        "<li>使用本软件可能违反微信等第三方软件的服务条款，存在账号被限制、功能受限或封禁的风险，"
        "请你自行评估并承担由此产生的全部后果。</li>"
        "<li>本软件按“现状”提供，不附带任何明示或暗示的担保。因使用或无法使用本软件造成的"
        "账号异常、数据丢失、消息误发、隐私泄露或其他任何直接或间接损失，开发者不承担责任。</li>"
        "<li>请遵守当地法律法规与平台规则，不得将本软件用于骚扰、诈骗、批量营销、传播违法信息等用途。</li>"
        "<li>使用本软件即表示你已阅读、理解并同意以上全部条款；如不同意，请立即停止使用并删除本软件。</li>"
        "</ol>"));
    layout->addWidget(view);
    tabs->addTab(page, QStringLiteral(" 关于 "));
}
