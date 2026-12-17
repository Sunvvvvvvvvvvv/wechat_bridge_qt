#pragma once

#include <QString>
#include <QStringList>
#include <QImage>
#include <QPoint>
#include <QtGlobal>
#include <QtGui/qwindowdefs.h>

struct WinRect
{
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;

    bool valid() const { return w > 0 && h > 0; }
};

// Win32 窗口查找、屏幕截图、键鼠与剪贴板
namespace WinUtil
{
void EnableDpiAwareness();
// processes 为空时不校验进程；否则标题与进程名需同时匹配
WId FindWindowByTitle(const QString &title, const QStringList &processes);
// 列出标题含 title 或进程名含 wechat/weixin 的可见窗口，用于排查识别失败
QStringList DescribeCandidates(const QString &title);
bool WindowRectOf(WId hwnd, WinRect *out);
double CoveredRatio(WId hwnd);
bool IsMinimized(WId hwnd);
// 句柄是否仍指向一个存在的窗口（缓存句柄时用来判断失效）
bool IsWindowAlive(WId hwnd);
void RestoreWindow(WId hwnd);
void BringToFront(WId hwnd);
// 距上一次键盘/鼠标输入的毫秒数，用来判断用户是不是正在操作
qint64 IdleMs();
// 当前是否有鼠标按键处于按下状态（补 GetLastInputInfo 刷新延迟的遗漏）
bool MouseButtonDown();
// 当前是否有键盘按键处于按下状态
bool KeyboardKeyDown();
WId ForegroundWindow();
bool CursorPos(QPoint *out);
void MoveCursorTo(const QPoint &pos);
QImage GrabScreen(const WinRect &r);
void ClickAt(int x, int y);
void KeyDown(quint32 vk);
void KeyUp(quint32 vk);
bool SetClipboardText(const QString &text);
// 清空剪贴板
void ClearClipboard();
}
