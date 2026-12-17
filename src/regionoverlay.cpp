#include "regionoverlay.h"

#include <QCursor>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>

namespace
{
const int kHandleSize = 10;
const int kMinSize = 24;

QCursor CursorForHandle(int handle)
{
    if (handle == 1 || handle == 5)
        return Qt::SizeVerCursor;
    if (handle == 3 || handle == 7)
        return Qt::SizeHorCursor;
    if (handle == 0 || handle == 4)
        return Qt::SizeFDiagCursor;
    if (handle == 2 || handle == 6)
        return Qt::SizeBDiagCursor;
    return Qt::CrossCursor;
}
}

RegionOverlay::RegionOverlay(const ScreenLayout &layout, const QRect &windowRect, QWidget *parent)
    : QWidget(parent)
{
    setWindowFlags(Qt::FramelessWindowHint | Qt::Tool | Qt::WindowStaysOnTopHint);
    setAttribute(Qt::WA_DeleteOnClose);
    setAttribute(Qt::WA_TranslucentBackground, true);
    // 全局样式表里靠这个名字把这层排除在主题底色之外
    setObjectName(QStringLiteral("regionOverlay"));
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::CrossCursor);

    const QPoint center = windowRect.center();
    QScreen *target = QGuiApplication::primaryScreen();
    const QList<QScreen *> screens = QGuiApplication::screens();
    for (int i = 0; i < screens.size(); ++i) {
        QScreen *screen = screens.at(i);
        const qreal ratio = screen->devicePixelRatio();
        const QRect geo = screen->geometry();
        const QRect physical(int(geo.x() * ratio), int(geo.y() * ratio),
                             int(geo.width() * ratio), int(geo.height() * ratio));
        if (physical.contains(center)) {
            target = screen;
            break;
        }
    }
    const qreal dpr = target ? target->devicePixelRatio() : 1.0;
    const qreal scale = dpr > 0.1 ? dpr : 1.0;

    setGeometry(int(windowRect.x() / scale), int(windowRect.y() / scale),
                int(windowRect.width() / scale), int(windowRect.height() / scale));

    m_items[ItemList].name = QStringLiteral("会话列表");
    m_items[ItemList].rect = layout.list;
    m_items[ItemList].color = QColor(64, 156, 255);

    m_items[ItemHead].name = QStringLiteral("当前会话标题");
    m_items[ItemHead].rect = layout.head;
    m_items[ItemHead].color = QColor(255, 186, 66);

    m_items[ItemMsg].name = QStringLiteral("会话消息区域");
    m_items[ItemMsg].rect = layout.msg;
    m_items[ItemMsg].color = QColor(76, 205, 140);

    m_items[ItemInput].name = QStringLiteral("发送区域");
    m_items[ItemInput].rect = layout.input;
    m_items[ItemInput].color = QColor(232, 96, 120);

    m_active = ItemMsg;
}

QRectF RegionOverlay::ItemRect(int index) const
{
    const RatioRect &rect = m_items[index].rect;
    return QRectF(rect.x * width(), rect.y * height(), rect.w * width(), rect.h * height());
}

QRectF RegionOverlay::HandleRect(const QRectF &rect, int handle) const
{
    double x = rect.center().x();
    double y = rect.center().y();
    if (handle == 0 || handle == 6 || handle == 7)
        x = rect.left();
    else if (handle == 2 || handle == 3 || handle == 4)
        x = rect.right();
    if (handle == 0 || handle == 1 || handle == 2)
        y = rect.top();
    else if (handle == 4 || handle == 5 || handle == 6)
        y = rect.bottom();
    return QRectF(x - kHandleSize / 2.0, y - kHandleSize / 2.0, kHandleSize, kHandleSize);
}

int RegionOverlay::HitHandle(const QRectF &rect, const QPoint &pos) const
{
    for (int i = 0; i < 8; ++i) {
        if (HandleRect(rect, i).contains(pos))
            return i;
    }
    return -1;
}

int RegionOverlay::HitItem(const QPoint &pos) const
{
    for (int i = ItemInput; i >= 0; --i) {
        if (ItemRect(i).contains(pos))
            return i;
    }
    return -1;
}

void RegionOverlay::MoveItem(const QPoint &pos)
{
    if (m_dragItem < 0)
        return;
    const double dx = double(pos.x() - m_dragOrigin.x()) / qMax(1, width());
    const double dy = double(pos.y() - m_dragOrigin.y()) / qMax(1, height());
    RatioRect rect = m_dragStart;
    rect.x = qBound(0.0, m_dragStart.x + dx, 1.0 - m_dragStart.w);
    rect.y = qBound(0.0, m_dragStart.y + dy, 1.0 - m_dragStart.h);
    m_items[m_dragItem].rect = rect;
    update();
}

void RegionOverlay::ResizeItem(const QPoint &pos)
{
    if (m_dragItem < 0 || m_dragHandle < 0)
        return;
    const double w = qMax(1, width());
    const double h = qMax(1, height());
    QRectF rect(m_dragStart.x * w, m_dragStart.y * h, m_dragStart.w * w, m_dragStart.h * h);
    double left = rect.left();
    double top = rect.top();
    double right = rect.right();
    double bottom = rect.bottom();
    const double dx = pos.x() - m_dragOrigin.x();
    const double dy = pos.y() - m_dragOrigin.y();
    if (m_dragHandle == 0 || m_dragHandle == 6 || m_dragHandle == 7)
        left += dx;
    if (m_dragHandle == 2 || m_dragHandle == 3 || m_dragHandle == 4)
        right += dx;
    if (m_dragHandle == 0 || m_dragHandle == 1 || m_dragHandle == 2)
        top += dy;
    if (m_dragHandle == 4 || m_dragHandle == 5 || m_dragHandle == 6)
        bottom += dy;

    left = qBound(0.0, left, right - kMinSize);
    top = qBound(0.0, top, bottom - kMinSize);
    right = qBound(left + kMinSize, right, w);
    bottom = qBound(top + kMinSize, bottom, h);

    RatioRect result;
    result.x = left / w;
    result.y = top / h;
    result.w = (right - left) / w;
    result.h = (bottom - top) / h;
    m_items[m_dragItem].rect = result;
    update();
}

void RegionOverlay::ApplyResult()
{
    ScreenLayout layout;
    layout.list = m_items[ItemList].rect;
    layout.head = m_items[ItemHead].rect;
    layout.msg = m_items[ItemMsg].rect;
    layout.input = m_items[ItemInput].rect;
    layout.Sanitize();
    emit LayoutConfirmed(layout);
    close();
}

void RegionOverlay::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    painter.fillRect(rect(), QColor(0, 0, 0, 110));

    QFont labelFont = painter.font();
    labelFont.setPointSize(9);
    painter.setFont(labelFont);

    for (int i = 0; i < 4; ++i) {
        const QRectF itemRect = ItemRect(i);
        QColor fill = m_items[i].color;
        fill.setAlpha(i == m_active ? 60 : 40);
        painter.fillRect(itemRect, fill);

        QPen border(m_items[i].color, i == m_active ? 2.5 : 1.5);
        painter.setPen(border);
        painter.drawRect(itemRect);

        const QString label = m_items[i].name;
        const QFontMetrics metrics(painter.font());
        const QRect textRect = metrics.boundingRect(label).adjusted(0, 0, 12, 6);
        QRectF chip(itemRect.left(), itemRect.top() - textRect.height() - 2,
                    textRect.width(), textRect.height());
        if (chip.top() < 0)
            chip.moveTop(itemRect.top() + 2);
        painter.fillRect(chip, QColor(0, 0, 0, 170));
        painter.setPen(Qt::white);
        painter.drawText(chip, Qt::AlignCenter, label);
    }

    if (m_active >= 0) {
        const QRectF activeRect = ItemRect(m_active);
        for (int i = 0; i < 8; ++i) {
            painter.setBrush(Qt::white);
            painter.setPen(QPen(m_items[m_active].color, 1.5));
            painter.drawRect(HandleRect(activeRect, i));
        }
    }

    const QString hint = QStringLiteral("拖动矩形调整位置，拖动小方块调整大小　Enter 保存　Esc 取消");
    const QFontMetrics metrics(painter.font());
    const int textWidth = metrics.horizontalAdvance(hint) + 32;
    const QRectF bar((width() - textWidth) / 2.0, 12, textWidth, 30);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, 190));
    painter.drawRoundedRect(bar, 6, 6);
    painter.setPen(Qt::white);
    painter.drawText(bar, Qt::AlignCenter, hint);
}

void RegionOverlay::mousePressEvent(QMouseEvent *event)
{
    setFocus();
    const QPoint pos = event->position().toPoint();

    if (m_active >= 0) {
        const int handle = HitHandle(ItemRect(m_active), pos);
        if (handle >= 0) {
            m_dragItem = m_active;
            m_dragHandle = handle;
            m_dragOrigin = pos;
            m_dragStart = m_items[m_active].rect;
            m_dragging = true;
            return;
        }
    }

    for (int i = 3; i >= 0; --i) {
        if (i == m_active)
            continue;
        const int handle = HitHandle(ItemRect(i), pos);
        if (handle >= 0) {
            m_active = i;
            m_dragItem = i;
            m_dragHandle = handle;
            m_dragOrigin = pos;
            m_dragStart = m_items[i].rect;
            m_dragging = true;
            update();
            return;
        }
    }

    const int item = HitItem(pos);
    if (item >= 0) {
        m_active = item;
        m_dragItem = item;
        m_dragHandle = -1;
        m_dragOrigin = pos;
        m_dragStart = m_items[item].rect;
        m_dragging = true;
        update();
    }
}

void RegionOverlay::mouseMoveEvent(QMouseEvent *event)
{
    const QPoint pos = event->position().toPoint();
    if (m_dragging) {
        if (m_dragHandle >= 0)
            ResizeItem(pos);
        else
            MoveItem(pos);
        return;
    }

    int handle = -1;
    if (m_active >= 0)
        handle = HitHandle(ItemRect(m_active), pos);
    if (handle < 0) {
        for (int i = 3; i >= 0; --i) {
            handle = HitHandle(ItemRect(i), pos);
            if (handle >= 0)
                break;
        }
    }
    if (handle >= 0)
        setCursor(CursorForHandle(handle));
    else if (HitItem(pos) >= 0)
        setCursor(Qt::OpenHandCursor);
    else
        setCursor(Qt::CrossCursor);
}

void RegionOverlay::mouseReleaseEvent(QMouseEvent *event)
{
    Q_UNUSED(event);
    m_dragging = false;
    m_dragItem = -1;
    m_dragHandle = -1;
}

void RegionOverlay::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        ApplyResult();
        return;
    }
    if (event->key() == Qt::Key_Escape) {
        close();
        return;
    }
    QWidget::keyPressEvent(event);
}
