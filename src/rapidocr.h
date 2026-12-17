#pragma once

#include "ocrengine.h"

#include <QImage>
#include <QList>
#include <QString>

// RapidOCR（PP-OCRv5 检测 + 识别）本地推理，依赖 onnxruntime.dll 与模型文件
class RapidOcr
{
public:
    RapidOcr();
    ~RapidOcr();

    // modelDir 内需包含检测模型、识别模型与字典文件；info 返回实际加载的模型文件名
    bool Init(const QString &modelDir, QString *error, QString *info = nullptr);
    bool Ready() const;
    // 请求中断正在进行的推理：server 模型一轮较慢，退出程序时靠它快速打断
    void RequestAbort(bool on);

    bool Recognize(const QImage &image, QList<OcrRow> *rows, QString *error);

private:
    struct Impl;
    Impl *m_impl;
};
