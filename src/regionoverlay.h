#pragma once

#include <QColor>
#include <QRectF>
#include <QWidget>

#include "screenlayout.h"

// 覆盖在微信窗口上的半透明编辑层：可拖动/缩放四个截图区域
class RegionOverlay : public QWidget
{
    Q_OBJECT

public:
    RegionOverlay(const ScreenLayout &layout, const QRect &windowRect, QWidget *parent = nullptr);

signals:
    void LayoutConfirmed(const ScreenLayout &layout);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    enum ItemCount
    {
        ItemList = 0,
        ItemHead = 1,
        ItemMsg = 2,
        ItemInput = 3
    };

    struct Item
    {
        QString name;
        RatioRect rect;
        QColor color;
    };

    QRectF ItemRect(int index) const;
    QRectF HandleRect(const QRectF &rect, int handle) const;
    int HitHandle(const QRectF &rect, const QPoint &pos) const;
    int HitItem(const QPoint &pos) const;
    void ResizeItem(const QPoint &pos);
    void MoveItem(const QPoint &pos);
    void ApplyResult();

    Item m_items[4];
    int m_active = -1;
    int m_dragItem = -1;
    int m_dragHandle = -1;
    bool m_dragging = false;
    QPoint m_dragOrigin;
    RatioRect m_dragStart;
};
