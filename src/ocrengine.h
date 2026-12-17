#pragma once

#include <QString>
#include <QImage>
#include <QList>

struct OcrRow
{
    QString text;
    double x0 = 0;
    double y0 = 0;
    double x1 = 0;
    double y1 = 0;
    // 用于比较字号的文字高度：避免检测框向外扩张后受文本长度影响
    double textHeight = 0;
};

// 系统 Windows.Media.Ocr 封装：通过 PowerShell 调用，阻塞执行，需在工作线程中使用
class OcrEngine
{
public:
    OcrEngine();
    ~OcrEngine();

    bool Init(QString *error);
    bool Ready() const;

    // 识别整图；rows 为映射回原图坐标的行几何，flat 为引擎返回的整段文本
    bool Recognize(const QImage &image, QList<OcrRow> *rows, QString *flat, QString *error);

    // 请求中止当前/后续识别（线程安全），用于退出时尽快结束 PowerShell
    void RequestAbort(bool abort = true);

    // 当前使用的引擎名称：RapidOCR 或 系统OCR
    QString EngineName() const;

    // 初始化过程中的提示信息（例如回退系统 OCR 的原因）
    QString LastNotice() const;

private:
    struct Impl;
    Impl *m_impl;
};
