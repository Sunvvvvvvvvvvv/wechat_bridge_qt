#pragma once

#include <QString>
#include <QPoint>
#include <QMetaType>

#include "winutil.h"

// 单一区域在窗口内的相对位置（0~1）
struct RatioRect
{
    double x = 0.0;
    double y = 0.0;
    double w = 0.0;
    double h = 0.0;
};

// 截图区域占窗口宽高的比例（layout.json）
struct ScreenLayout
{
    RatioRect list{0.005, 0.080, 0.155, 0.900};   // 会话列表
    RatioRect head{0.164, 0.015, 0.516, 0.055};   // 当前会话标题
    RatioRect msg{0.164, 0.430, 0.825, 0.456};    // 会话消息区域
    RatioRect input{0.164, 0.895, 0.825, 0.080};  // 发送区域

    static ScreenLayout Defaults();
    static ScreenLayout Load(const QString &path);
    bool Save(const QString &path) const;

    // 修正越界与过小的区域
    void Sanitize();
};

// 按窗口矩形切出各区域；box 为发送区域的中心点（点击位置）
void LayoutRegions(const WinRect &win, const ScreenLayout &layout,
                   WinRect *msg, WinRect *head, QPoint *box,
                   WinRect *list = nullptr, WinRect *input = nullptr);

Q_DECLARE_METATYPE(ScreenLayout)
