#include "winutil.h"

#include <QRegularExpression>
#include <QString>
#include <QThread>

#include <windows.h>

namespace
{
struct FindCtx
{
    const QString *title;
    const QStringList *processes;
    HWND best;
    qint64 area;
};

QString ProcessNameOf(HWND hwnd)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0)
        return QString();
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return QString();
    wchar_t path[1024];
    DWORD size = 1024;
    QString name;
    if (QueryFullProcessImageNameW(process, 0, path, &size)) {
        const QString full = QString::fromWCharArray(path, int(size));
        const int slash = full.lastIndexOf(QLatin1Char('\\'));
        name = slash >= 0 ? full.mid(slash + 1) : full;
    }
    CloseHandle(process);
    return name;
}

BOOL CALLBACK EnumProc(HWND hwnd, LPARAM param)
{
    FindCtx *ctx = reinterpret_cast<FindCtx *>(param);
    if (!IsWindowVisible(hwnd))
        return TRUE;
    wchar_t buf[256];
    const int len = GetWindowTextW(hwnd, buf, 256);
    if (len <= 0)
        return TRUE;
    const QString title = QString::fromWCharArray(buf, len).trimmed();
    // 标题带未读数时形如“微信(3)”，剥掉末尾的“(数字)”再精确比对；
    // 只剥这一种已知动态后缀，避免把“微信开发者工具”这类窗口误配进来
    QString probe = title;
    static const QRegularExpression unreadTail(QStringLiteral("\\(\\s*\\d+\\s*\\)\\s*$"));
    probe.remove(unreadTail);
    probe = probe.trimmed();
    if (probe != *ctx->title)
        return TRUE;
    if (ctx->processes && !ctx->processes->isEmpty()) {
        const QString name = ProcessNameOf(hwnd);
        if (name.isEmpty())
            return TRUE;
        bool matched = false;
        for (int i = 0; i < ctx->processes->size(); ++i) {
            if (name.compare(ctx->processes->at(i), Qt::CaseInsensitive) == 0) {
                matched = true;
                break;
            }
        }
        if (!matched)
            return TRUE;
    }
    RECT rc;
    if (!GetWindowRect(hwnd, &rc))
        return TRUE;
    const qint64 area = qint64(rc.right - rc.left) * qint64(rc.bottom - rc.top);
    if (area <= 100000)
        return TRUE;
    if (area > ctx->area) {
        ctx->area = area;
        ctx->best = hwnd;
    }
    return TRUE;
}

struct DiagCtx
{
    const QString *titleHint;
    QStringList lines;
};

BOOL CALLBACK DiagProc(HWND hwnd, LPARAM param)
{
    DiagCtx *ctx = reinterpret_cast<DiagCtx *>(param);
    if (!IsWindowVisible(hwnd))
        return TRUE;
    wchar_t buf[256];
    const int len = GetWindowTextW(hwnd, buf, 256);
    if (len <= 0)
        return TRUE;
    const QString title = QString::fromWCharArray(buf, len).trimmed();
    if (title.isEmpty())
        return TRUE;
    RECT rc;
    if (!GetWindowRect(hwnd, &rc))
        return TRUE;
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (qint64(w) * qint64(h) <= 100000)
        return TRUE;
    const QString process = ProcessNameOf(hwnd);
    const bool titleHit = title.contains(*ctx->titleHint, Qt::CaseInsensitive);
    const bool processHit = process.contains(QStringLiteral("wechat"), Qt::CaseInsensitive)
                            || process.contains(QStringLiteral("weixin"), Qt::CaseInsensitive);
    if (!titleHit && !processHit)
        return TRUE;
    if (ctx->lines.size() >= 8)
        return TRUE;
    ctx->lines.append(QStringLiteral("标题=\"%1\" 进程=%2 尺寸=%3x%4")
                          .arg(title, process.isEmpty() ? QStringLiteral("?") : process)
                          .arg(w)
                          .arg(h));
    return TRUE;
}
}

QStringList WinUtil::DescribeCandidates(const QString &titleHint)
{
    DiagCtx ctx;
    ctx.titleHint = &titleHint;
    EnumWindows(DiagProc, reinterpret_cast<LPARAM>(&ctx));
    return ctx.lines;
}

void WinUtil::EnableDpiAwareness()
{
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        typedef BOOL(WINAPI * SetCtxFn)(HANDLE);
        SetCtxFn fn = reinterpret_cast<SetCtxFn>(GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
        if (fn && fn(reinterpret_cast<HANDLE>(static_cast<qintptr>(-4))))
            return;
    }
    SetProcessDPIAware();
}

WId WinUtil::FindWindowByTitle(const QString &title, const QStringList &processes)
{
    FindCtx ctx;
    ctx.title = &title;
    ctx.processes = &processes;
    ctx.best = nullptr;
    ctx.area = 0;
    EnumWindows(EnumProc, reinterpret_cast<LPARAM>(&ctx));
    return reinterpret_cast<WId>(ctx.best);
}

bool WinUtil::WindowRectOf(WId hwnd, WinRect *out)
{
    if (!hwnd || !out)
        return false;
    RECT rc;
    if (!GetWindowRect(reinterpret_cast<HWND>(hwnd), &rc))
        return false;
    out->x = rc.left;
    out->y = rc.top;
    out->w = rc.right - rc.left;
    out->h = rc.bottom - rc.top;
    return out->valid();
}

double WinUtil::CoveredRatio(WId hwnd)
{
    if (!hwnd)
        return 0.0;
    HWND target = reinterpret_cast<HWND>(hwnd);
    RECT rc;
    if (!GetWindowRect(target, &rc))
        return 0.0;
    const int width = rc.right - rc.left;
    const int height = rc.bottom - rc.top;
    if (width <= 0 || height <= 0)
        return 0.0;
    DWORD pid = 0;
    GetWindowThreadProcessId(target, &pid);

    // 不能只拿“当前前台窗口”的矩形和微信窗口求交集来判断遮挡：
    // 前台窗口可能是副屏上的窗口、桌面/任务栏、微信自己弹出的窗口，
    // 或者窗口阴影/不可见边框让矩形看起来重叠，都会把没被遮挡的微信误判成被遮挡。
    // 改为在微信窗口范围内采样，用 WindowFromPoint 看每个点实际最上层是哪个窗口，
    // 真实被别的程序盖住才算遮挡。
    // 略微内缩，避开窗口阴影和不可见的调整边框，避免边缘采样误命中后方窗口
    const int inset = qMin(qMin(width, height) / 8, 8);
    const int left = rc.left + inset;
    const int top = rc.top + inset;
    const int right = rc.right - inset;
    const int bottom = rc.bottom - inset;
    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);

    const int cols = 6;
    const int rows = 6;
    int sampled = 0;
    int covered = 0;
    for (int row = 0; row < rows; ++row) {
        const int y = top + (row * 2 + 1) * (bottom - top) / (rows * 2);
        for (int col = 0; col < cols; ++col) {
            const int x = left + (col * 2 + 1) * (right - left) / (cols * 2);
            // 窗口有一部分在屏幕外时，屏幕外的采样点不算遮挡
            if (x < vx || y < vy || x >= vx + vw || y >= vy + vh)
                continue;
            POINT p;
            p.x = x;
            p.y = y;
            HWND hit = WindowFromPoint(p);
            if (!hit)
                continue;
            HWND root = GetAncestor(hit, GA_ROOT);
            if (!root)
                root = hit;
            ++sampled;
            if (root == target)
                continue;
            // 微信自己的子窗口、弹窗也算露着
            DWORD hitPid = 0;
            GetWindowThreadProcessId(root, &hitPid);
            if (hitPid != 0 && hitPid == pid)
                continue;
            ++covered;
        }
    }
    return sampled > 0 ? double(covered) / double(sampled) : 0.0;
}

bool WinUtil::IsMinimized(WId hwnd)
{
    return hwnd && IsIconic(reinterpret_cast<HWND>(hwnd));
}

bool WinUtil::IsWindowAlive(WId hwnd)
{
    return hwnd && IsWindow(reinterpret_cast<HWND>(hwnd));
}

void WinUtil::RestoreWindow(WId hwnd)
{
    if (hwnd)
        ShowWindow(reinterpret_cast<HWND>(hwnd), SW_RESTORE);
}

void WinUtil::BringToFront(WId hwnd)
{
    if (!hwnd)
        return;
    HWND h = reinterpret_cast<HWND>(hwnd);
    if (!IsWindow(h))
        return;
    if (IsIconic(h))
        ShowWindow(h, SW_RESTORE);
    if (GetForegroundWindow() == h)
        return;
    // Windows 前台锁：后台进程直接 SetForegroundWindow 常被系统拒绝，
    // 临时附加当前前台线程和目标线程的输入状态再切，提高切到前台的可靠性
    const HWND current = GetForegroundWindow();
    const DWORD thisThread = GetCurrentThreadId();
    const DWORD fgThread = current ? GetWindowThreadProcessId(current, nullptr) : 0;
    bool attached = false;
    if (fgThread && fgThread != thisThread)
        attached = AttachThreadInput(thisThread, fgThread, TRUE) != FALSE;
    SetForegroundWindow(h);
    BringWindowToTop(h);
    if (attached)
        AttachThreadInput(thisThread, fgThread, FALSE);
}

qint64 WinUtil::IdleMs()
{
    LASTINPUTINFO info;
    ZeroMemory(&info, sizeof(info));
    info.cbSize = sizeof(info);
    // 获取失败时按空闲处理，避免永远被判成“用户正在操作”导致回复发不出去
    if (!GetLastInputInfo(&info))
        return qint64(24) * 3600 * 1000;
    // 用 DWORD 相减，自动处理 49 天计数回绕
    return qint64(DWORD(GetTickCount() - info.dwTime));
}

bool WinUtil::MouseButtonDown()
{
    static const int buttons[] = {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2};
    for (int button : buttons) {
        if ((GetAsyncKeyState(button) & 0x8000) != 0)
            return true;
    }
    return false;
}

bool WinUtil::KeyboardKeyDown()
{
    // 0x01~0x06 是鼠标按键，从 VK_BACK(0x08) 起逐个扫到 0xFE
    for (int vk = VK_BACK; vk <= 0xFE; ++vk) {
        if ((GetAsyncKeyState(vk) & 0x8000) != 0)
            return true;
    }
    return false;
}

WId WinUtil::ForegroundWindow()
{
    return reinterpret_cast<WId>(GetForegroundWindow());
}

bool WinUtil::CursorPos(QPoint *out)
{
    if (!out)
        return false;
    POINT p;
    if (!::GetCursorPos(&p))
        return false;
    *out = QPoint(p.x, p.y);
    return true;
}

void WinUtil::MoveCursorTo(const QPoint &pos)
{
    ::SetCursorPos(pos.x(), pos.y());
}

QImage WinUtil::GrabScreen(const WinRect &r)
{
    if (!r.valid())
        return QImage();
    HDC screen = GetDC(nullptr);
    if (!screen)
        return QImage();
    HDC mem = CreateCompatibleDC(screen);
    if (!mem) {
        ReleaseDC(nullptr, screen);
        return QImage();
    }
    HBITMAP bmp = CreateCompatibleBitmap(screen, r.w, r.h);
    if (!bmp) {
        DeleteDC(mem);
        ReleaseDC(nullptr, screen);
        return QImage();
    }
    HGDIOBJ old = SelectObject(mem, bmp);
    BitBlt(mem, 0, 0, r.w, r.h, screen, r.x, r.y, SRCCOPY);

    BITMAPINFO info;
    ZeroMemory(&info, sizeof(info));
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = r.w;
    info.bmiHeader.biHeight = -r.h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    QImage image(r.w, r.h, QImage::Format_RGB32);
    GetDIBits(mem, bmp, 0, UINT(r.h), image.bits(), &info, DIB_RGB_COLORS);

    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return image;
}

void WinUtil::ClickAt(int x, int y)
{
    SetCursorPos(x, y);
    QThread::msleep(150);
    mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
    QThread::msleep(50);
    mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
}

void WinUtil::KeyDown(quint32 vk)
{
    keybd_event(BYTE(vk), 0, 0, 0);
}

void WinUtil::KeyUp(quint32 vk)
{
    keybd_event(BYTE(vk), 0, KEYEVENTF_KEYUP, 0);
}

bool WinUtil::SetClipboardText(const QString &text)
{
    bool opened = false;
    for (int i = 0; i < 10; ++i) {
        if (OpenClipboard(nullptr)) {
            opened = true;
            break;
        }
        QThread::msleep(30);
    }
    if (!opened)
        return false;
    EmptyClipboard();
    const ushort *src = text.utf16();
    const int chars = text.size();
    const SIZE_T bytes = SIZE_T(chars + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) {
        CloseClipboard();
        return false;
    }
    void *dst = GlobalLock(mem);
    if (!dst) {
        GlobalFree(mem);
        CloseClipboard();
        return false;
    }
    memcpy(dst, src, SIZE_T(chars) * sizeof(wchar_t));
    static_cast<wchar_t *>(dst)[chars] = L'\0';
    GlobalUnlock(mem);
    SetClipboardData(CF_UNICODETEXT, mem);
    CloseClipboard();
    return true;
}

void WinUtil::ClearClipboard()
{
    bool opened = false;
    for (int i = 0; i < 10; ++i) {
        if (OpenClipboard(nullptr)) {
            opened = true;
            break;
        }
        QThread::msleep(30);
    }
    if (!opened)
        return;
    EmptyClipboard();
    CloseClipboard();
}
