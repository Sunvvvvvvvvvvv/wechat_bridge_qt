#include "screenlayout.h"

#include "storage.h"

#include <QJsonObject>

namespace
{
double Clamp(double value, double low, double high)
{
    if (value < low)
        return low;
    if (value > high)
        return high;
    return value;
}

RatioRect ReadRect(const QJsonObject &obj, const QString &prefix, const RatioRect &fallback)
{
    if (!obj.value(prefix + QStringLiteral("_x")).isDouble())
        return fallback;
    RatioRect rect;
    rect.x = obj.value(prefix + QStringLiteral("_x")).toDouble(fallback.x);
    rect.y = obj.value(prefix + QStringLiteral("_y")).toDouble(fallback.y);
    rect.w = obj.value(prefix + QStringLiteral("_w")).toDouble(fallback.w);
    rect.h = obj.value(prefix + QStringLiteral("_h")).toDouble(fallback.h);
    return rect;
}

void WriteRect(QJsonObject *obj, const QString &prefix, const RatioRect &rect)
{
    obj->insert(prefix + QStringLiteral("_x"), rect.x);
    obj->insert(prefix + QStringLiteral("_y"), rect.y);
    obj->insert(prefix + QStringLiteral("_w"), rect.w);
    obj->insert(prefix + QStringLiteral("_h"), rect.h);
}
}

ScreenLayout ScreenLayout::Defaults()
{
    return ScreenLayout();
}

ScreenLayout ScreenLayout::Load(const QString &path)
{
    ScreenLayout layout = Defaults();
    const QJsonObject obj = Storage::LoadObject(path);
    if (obj.isEmpty())
        return layout;

    // 旧版按上下左右边界存储，先换算成矩形
    if (!obj.value(QStringLiteral("msg_x")).isDouble()) {
        const double xLeft = obj.value(QStringLiteral("x_left")).toDouble(layout.msg.x);
        const double xRight = obj.value(QStringLiteral("x_right")).toDouble(layout.msg.x + layout.msg.w);
        const double msgTop = obj.value(QStringLiteral("msg_top")).toDouble(layout.msg.y);
        const double msgBottom = obj.value(QStringLiteral("msg_bottom")).toDouble(layout.msg.y + layout.msg.h);
        const double headTop = obj.value(QStringLiteral("head_top")).toDouble(layout.head.y);
        const double headBottom = obj.value(QStringLiteral("head_bottom")).toDouble(layout.head.y + layout.head.h);
        const double headRight = obj.value(QStringLiteral("head_right")).toDouble(layout.head.x + layout.head.w);
        const double boxX = obj.value(QStringLiteral("box_x")).toDouble(layout.input.x + layout.input.w / 2);
        const double boxY = obj.value(QStringLiteral("box_y")).toDouble(layout.input.y + layout.input.h / 2);

        layout.msg = {xLeft, msgTop, xRight - xLeft, msgBottom - msgTop};
        layout.head = {xLeft, headTop, headRight - xLeft, headBottom - headTop};
        layout.input = {boxX - 0.10, boxY - 0.025, 0.20, 0.05};
    }

    layout.list = ReadRect(obj, QStringLiteral("list"), layout.list);
    layout.head = ReadRect(obj, QStringLiteral("head"), layout.head);
    layout.msg = ReadRect(obj, QStringLiteral("msg"), layout.msg);
    layout.input = ReadRect(obj, QStringLiteral("input"), layout.input);
    layout.Sanitize();
    return layout;
}

bool ScreenLayout::Save(const QString &path) const
{
    QJsonObject obj;
    WriteRect(&obj, QStringLiteral("list"), list);
    WriteRect(&obj, QStringLiteral("head"), head);
    WriteRect(&obj, QStringLiteral("msg"), msg);
    WriteRect(&obj, QStringLiteral("input"), input);
    Storage::SaveObject(path, obj);
    return true;
}

void ScreenLayout::Sanitize()
{
    RatioRect *rects[4] = {&list, &head, &msg, &input};
    for (RatioRect *rect : rects) {
        rect->x = Clamp(rect->x, 0.0, 0.99);
        rect->y = Clamp(rect->y, 0.0, 0.99);
        rect->w = Clamp(rect->w, 0.01, 1.0 - rect->x);
        rect->h = Clamp(rect->h, 0.01, 1.0 - rect->y);
    }
}

void LayoutRegions(const WinRect &win, const ScreenLayout &layout,
                   WinRect *msg, WinRect *head, QPoint *box,
                   WinRect *list, WinRect *input)
{
    const RatioRect *sources[4] = {&layout.msg, &layout.head, &layout.list, &layout.input};
    WinRect *targets[4] = {msg, head, list, input};
    for (int i = 0; i < 4; ++i) {
        if (!targets[i])
            continue;
        targets[i]->x = win.x + int(qRound(sources[i]->x * win.w));
        targets[i]->y = win.y + int(qRound(sources[i]->y * win.h));
        targets[i]->w = int(qRound(sources[i]->w * win.w));
        targets[i]->h = int(qRound(sources[i]->h * win.h));
    }
    if (box) {
        box->setX(win.x + int(qRound((layout.input.x + layout.input.w / 2) * win.w)));
        box->setY(win.y + int(qRound((layout.input.y + layout.input.h / 2) * win.h)));
    }
}
