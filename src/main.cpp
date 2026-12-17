#include <QApplication>
#include <QFile>
#include <QIcon>
#include <QImage>
#include <QPixmap>
#include <QLockFile>
#include <QMessageBox>
#include <QRect>
#include <QStyleFactory>
#include <QVector>

#include "apppaths.h"
#include "mainwindow.h"
#include "winutil.h"

namespace
{
// 图标原始图是白底 JPG：这里按四角采样出来的背景色抠掉背景，
// 再按内容裁剪掉大片留白，否则缩到任务栏尺寸时主体会显得很小
QIcon LoadAppIcon()
{
    QImage image(QStringLiteral(":/appicon.jpg"));
    if (image.isNull())
        return QIcon(QStringLiteral(":/appicon.jpg"));
    image = image.convertToFormat(QImage::Format_ARGB32);

    // 背景不是纯白，可能是带一点冷色的浅色，直接用四角取样做参考
    const QRgb c0 = image.pixel(1, 1);
    const QRgb c1 = image.pixel(image.width() - 2, 1);
    const QRgb c2 = image.pixel(1, image.height() - 2);
    const QRgb c3 = image.pixel(image.width() - 2, image.height() - 2);
    auto near = [](QRgb a, QRgb b) {
        return qAbs(qRed(a) - qRed(b)) + qAbs(qGreen(a) - qGreen(b))
               + qAbs(qBlue(a) - qBlue(b)) <= 45;
    };
    auto isBg = [&](QRgb p) {
        return near(p, c0) || near(p, c1) || near(p, c2) || near(p, c3);
    };

    // 按行/列的“非背景像素数量”定位主体：角落的水印、零星噪点会被忽略，
    // 不会把边界撑大导致小鱼显得很小
    QVector<int> colCount(image.width(), 0);
    QVector<int> rowCount(image.height(), 0);
    for (int y = 0; y < image.height(); ++y) {
        QRgb *line = reinterpret_cast<QRgb *>(image.scanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            if (isBg(line[x])) {
                line[x] = qRgba(0, 0, 0, 0);
                continue;
            }
            ++colCount[x];
            ++rowCount[y];
        }
    }

    const int colNeed = qMax(2, image.height() / 200);
    const int rowNeed = qMax(2, image.width() / 200);
    int left = -1;
    int right = -1;
    int top = -1;
    int bottom = -1;
    for (int x = 0; x < image.width(); ++x) {
        if (colCount.at(x) >= colNeed) {
            if (left < 0)
                left = x;
            right = x;
        }
    }
    for (int y = 0; y < image.height(); ++y) {
        if (rowCount.at(y) >= rowNeed) {
            if (top < 0)
                top = y;
            bottom = y;
        }
    }
    if (left < 0 || top < 0 || right < left || bottom < top)
        return QIcon(QPixmap::fromImage(image));

    // 只留约 1% 边距，让主体尽量占满整个图标
    const int pad = qMax(4, (right - left) / 100);
    const int x0 = qMax(0, left - pad);
    const int y0 = qMax(0, top - pad);
    const int x1 = qMin(image.width() - 1, right + pad);
    const int y1 = qMin(image.height() - 1, bottom + pad);
    const QImage cropped = image.copy(QRect(QPoint(x0, y0), QPoint(x1, y1)));
    return QIcon(QPixmap::fromImage(
        cropped.scaled(256, 256, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
}
}

int main(int argc, char *argv[])
{
    WinUtil::EnableDpiAwareness();
    QApplication app(argc, argv);
    // Fusion 风格对样式表的支持最完整，先固定再套深色主题
    QApplication::setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    QFile styleFile(QStringLiteral(":/style.qss"));
    if (styleFile.open(QIODevice::ReadOnly | QIODevice::Text))
        app.setStyleSheet(QString::fromUtf8(styleFile.readAll()));
    QApplication::setApplicationName(QStringLiteral("微聊搭子"));
    QApplication::setApplicationDisplayName(QStringLiteral("微聊搭子"));
    QApplication::setWindowIcon(LoadAppIcon());
    AppPaths::Init();

    QLockFile lock(AppPaths::Lock());
    // 崩溃后重启不必再等 20 秒；Qt 会先判断占用进程是否还活着
    lock.setStaleLockTime(5000);
    if (!lock.tryLock(300)) {
        QMessageBox box;
        box.setIcon(QMessageBox::Warning);
        box.setWindowTitle(QStringLiteral("微聊搭子"));
        box.setText(QStringLiteral("已有一个微聊搭子实例在运行。"));
        box.addButton(QStringLiteral("确定"), QMessageBox::AcceptRole);
        box.exec();
        return 0;
    }

    MainWindow window;
    window.show();
    return app.exec();
}
