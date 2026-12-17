#include "rapidocr.h"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QList>
#include <QLibrary>
#include <QRect>
#include <QStringList>
#include <QVector>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#if defined(__has_include)
#  if __has_include(<onnxruntime_c_api.h>)
#    define WXBRIDGE_HAVE_ONNXRUNTIME 1
#    include <onnxruntime_c_api.h>
#  endif
#endif
#ifndef WXBRIDGE_HAVE_ONNXRUNTIME
#  define WXBRIDGE_HAVE_ONNXRUNTIME 0
#endif

namespace
{
struct DetBox
{
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
    bool dead = false;
};

int BoxHeight(const DetBox &box)
{
    return box.y1 - box.y0;
}

int BoxWidth(const DetBox &box)
{
    return box.x1 - box.x0;
}

// 直接在识别裁剪图上量文字笔画占用的行数来估计字号。
// DB 检测框来自低分辨率概率图，小字号的框高会被收缩和量化抹平，
// 只靠检测框高度经常分不出昵称和正文的字体差。
double EstimateInkHeight(const QImage &crop)
{
    if (crop.isNull() || crop.width() < 8 || crop.height() < 6)
        return 0.0;
    const QImage img = crop.format() == QImage::Format_RGB888
                           ? crop
                           : crop.convertToFormat(QImage::Format_RGB888);
    // 出现次数最多的颜色视为气泡底色
    int hist[4096] = {0};
    for (int y = 0; y < img.height(); y += 2) {
        const uchar *line = img.constScanLine(y);
        for (int x = 0; x < img.width(); x += 2) {
            const int r = line[x * 3] >> 4;
            const int g = line[x * 3 + 1] >> 4;
            const int b = line[x * 3 + 2] >> 4;
            ++hist[(r << 8) | (g << 4) | b];
        }
    }
    int mode = 0;
    for (int i = 1; i < 4096; ++i) {
        if (hist[i] > hist[mode])
            mode = i;
    }
    const int bgR = ((mode >> 8) & 0xF) * 16 + 8;
    const int bgG = ((mode >> 4) & 0xF) * 16 + 8;
    const int bgB = (mode & 0xF) * 16 + 8;
    // 两侧留边，避开气泡圆角和边框的干扰
    const int x0 = img.width() / 6;
    const int x1 = img.width() - img.width() / 6;
    QVector<int> counts(img.height(), 0);
    int maxCount = 0;
    for (int y = 0; y < img.height(); ++y) {
        const uchar *line = img.constScanLine(y);
        int count = 0;
        for (int x = x0; x < x1; ++x) {
            const int dr = qAbs(int(line[x * 3]) - bgR);
            const int dg = qAbs(int(line[x * 3 + 1]) - bgG);
            const int db = qAbs(int(line[x * 3 + 2]) - bgB);
            if (dr + dg + db > 60)
                ++count;
        }
        counts[y] = count;
        if (count > maxCount)
            maxCount = count;
    }
    if (maxCount < 2)
        return 0.0;
    const int need = qMax(2, maxCount / 8);
    int top = -1;
    int bottom = -1;
    for (int y = 0; y < img.height(); ++y) {
        if (counts.at(y) >= need) {
            if (top < 0)
                top = y;
            bottom = y;
        }
    }
    if (top < 0 || bottom < top)
        return 0.0;
    return double(bottom - top + 1);
}

bool BoxLess(const DetBox &a, const DetBox &b)
{
    const int ay = (a.y0 + a.y1) / 2;
    const int by = (b.y0 + b.y1) / 2;
    if (qAbs(ay - by) > 8)
        return ay < by;
    return a.x0 < b.x0;
}

// 同一行相邻的字块合并成一个文本行
void MergeBoxes(QVector<DetBox> *boxes)
{
    bool changed = true;
    while (changed) {
        changed = false;
        for (int i = 0; i < boxes->size(); ++i) {
            DetBox &a = (*boxes)[i];
            if (a.dead)
                continue;
            for (int j = i + 1; j < boxes->size(); ++j) {
                DetBox &b = (*boxes)[j];
                if (b.dead)
                    continue;
                const int overlapTop = qMax(a.y0, b.y0);
                const int overlapBottom = qMin(a.y1, b.y1);
                const int overlap = overlapBottom - overlapTop;
                const int minHeight = qMin(BoxHeight(a), BoxHeight(b));
                if (minHeight <= 0)
                    continue;
                if (overlap < minHeight / 2)
                    continue;
                const int gap = qMax(a.x0, b.x0) - qMin(a.x1, b.x1);
                if (gap > qMax(10, minHeight))
                    continue;
                a.x0 = qMin(a.x0, b.x0);
                a.y0 = qMin(a.y0, b.y0);
                a.x1 = qMax(a.x1, b.x1);
                a.y1 = qMax(a.y1, b.y1);
                b.dead = true;
                changed = true;
            }
        }
    }
    int writeIndex = 0;
    for (int i = 0; i < boxes->size(); ++i) {
        if ((*boxes)[i].dead)
            continue;
        (*boxes)[writeIndex] = (*boxes)[i];
        ++writeIndex;
    }
    boxes->resize(writeIndex);
    std::sort(boxes->begin(), boxes->end(), BoxLess);
}

QImage ToRgb888(const QImage &src)
{
    if (src.format() == QImage::Format_RGB888)
        return src;
    return src.convertToFormat(QImage::Format_RGB888);
}

// 按顺序挑选第一个存在的模型文件
QString PickModel(const QString &dir, const QStringList &names)
{
    for (int i = 0; i < names.size(); ++i) {
        const QString path = dir + QLatin1Char('/') + names.at(i);
        if (QFile::exists(path))
            return path;
    }
    return QString();
}

// 检测模型输入：BGR 顺序、ImageNet 均值方差、NCHW
void BuildDetInput(const QImage &rgb, std::vector<float> *out)
{
    const int w = rgb.width();
    const int h = rgb.height();
    const int plane = w * h;
    out->assign(size_t(plane) * 3, 0.0f);
    const float means[3] = {0.485f, 0.456f, 0.406f};
    const float stds[3] = {0.229f, 0.224f, 0.225f};
    for (int y = 0; y < h; ++y) {
        const uchar *line = rgb.constScanLine(y);
        for (int x = 0; x < w; ++x) {
            const int index = y * w + x;
            const float r = float(line[x * 3 + 0]) / 255.0f;
            const float g = float(line[x * 3 + 1]) / 255.0f;
            const float b = float(line[x * 3 + 2]) / 255.0f;
            (*out)[index] = (b - means[0]) / stds[0];
            (*out)[size_t(plane) + index] = (g - means[1]) / stds[1];
            (*out)[size_t(plane) * 2 + index] = (r - means[2]) / stds[2];
        }
    }
}

// 识别模型输入：固定高度 48、保持宽高比缩放后右侧补零；PaddleOCR 识别模型按 BGR 排列
void BuildRecInput(const QImage &rgb, int inputW, std::vector<float> *out)
{
    const int inputH = 48;
    const int plane = inputH * inputW;
    out->assign(size_t(plane) * 3, 0.0f);
    if (rgb.height() <= 0 || rgb.width() <= 0)
        return;
    int targetW = int(std::lround(double(rgb.width()) * double(inputH) / double(rgb.height())));
    targetW = qBound(1, targetW, inputW);
    const QImage scaled = rgb.scaled(targetW, inputH, Qt::IgnoreAspectRatio,
                                     Qt::SmoothTransformation)
                              .convertToFormat(QImage::Format_RGB888);
    const int copyW = qMin(scaled.width(), inputW);
    for (int y = 0; y < inputH; ++y) {
        const uchar *line = scaled.constScanLine(y);
        for (int x = 0; x < copyW; ++x) {
            const int index = y * inputW + x;
            const float r = float(line[x * 3 + 0]) / 255.0f;
            const float g = float(line[x * 3 + 1]) / 255.0f;
            const float b = float(line[x * 3 + 2]) / 255.0f;
            (*out)[index] = (b - 0.5f) / 0.5f;
            (*out)[size_t(plane) + index] = (g - 0.5f) / 0.5f;
            (*out)[size_t(plane) * 2 + index] = (r - 0.5f) / 0.5f;
        }
    }
}

#if WXBRIDGE_HAVE_ONNXRUNTIME
QString OrtError(const OrtApi *api, OrtStatus *status)
{
    if (!status)
        return QString();
    const char *message = api->GetErrorMessage(status);
    const QString text = QString::fromUtf8(message ? message : "onnxruntime 调用失败");
    api->ReleaseStatus(status);
    return text;
}

bool CreateSession(const OrtApi *api, OrtEnv *env, const QString &modelPath,
                   OrtSession **session, QString *error)
{
    OrtSessionOptions *options = nullptr;
    OrtStatus *status = api->CreateSessionOptions(&options);
    if (status) {
        if (error)
            *error = OrtError(api, status);
        return false;
    }
    api->SetIntraOpNumThreads(options, 2);
    api->SetSessionGraphOptimizationLevel(options, ORT_ENABLE_ALL);
#ifdef _WIN32
    const std::wstring widePath = modelPath.toStdWString();
    status = api->CreateSession(env, widePath.c_str(), options, session);
#else
    const QByteArray utf8Path = modelPath.toUtf8();
    status = api->CreateSession(env, utf8Path.constData(), options, session);
#endif
    api->ReleaseSessionOptions(options);
    if (status) {
        if (error)
            *error = OrtError(api, status);
        return false;
    }
    return true;
}

bool QueryInputName(const OrtApi *api, OrtSession *session, QByteArray *name, QString *error)
{
    OrtAllocator *allocator = nullptr;
    OrtStatus *status = api->GetAllocatorWithDefaultOptions(&allocator);
    if (status) {
        if (error)
            *error = OrtError(api, status);
        return false;
    }
    char *raw = nullptr;
    status = api->SessionGetInputName(session, 0, allocator, &raw);
    if (status) {
        if (error)
            *error = OrtError(api, status);
        return false;
    }
    *name = QByteArray(raw);
    allocator->Free(allocator, raw);
    return true;
}

// ONNX Runtime 要求显式给出至少一个输出名，因此这里取模型第一个输出
bool QueryOutputName(const OrtApi *api, OrtSession *session, QByteArray *name, QString *error)
{
    OrtAllocator *allocator = nullptr;
    OrtStatus *status = api->GetAllocatorWithDefaultOptions(&allocator);
    if (status) {
        if (error)
            *error = OrtError(api, status);
        return false;
    }
    char *raw = nullptr;
    status = api->SessionGetOutputName(session, 0, allocator, &raw);
    if (status) {
        if (error)
            *error = OrtError(api, status);
        return false;
    }
    *name = QByteArray(raw);
    allocator->Free(allocator, raw);
    return true;
}

// 从识别模型的元数据中读取字典（Paddle2ONNX 导出时会写入 character 字段）
bool LoadKeysFromMetadata(const OrtApi *api, OrtSession *session, QStringList *keys, QString *error)
{
    OrtModelMetadata *metadata = nullptr;
    OrtStatus *status = api->SessionGetModelMetadata(session, &metadata);
    if (status) {
        if (error)
            *error = OrtError(api, status);
        return false;
    }
    OrtAllocator *allocator = nullptr;
    status = api->GetAllocatorWithDefaultOptions(&allocator);
    if (status) {
        if (error)
            *error = OrtError(api, status);
        api->ReleaseModelMetadata(metadata);
        return false;
    }
    char *value = nullptr;
    status = api->ModelMetadataLookupCustomMetadataMap(metadata, allocator, "character", &value);
    bool ok = false;
    if (!status && value) {
        const QList<QByteArray> lines = QByteArray(value).split('\n');
        keys->clear();
        for (int i = 0; i < lines.size(); ++i) {
            QByteArray line = lines.at(i);
            if (line.endsWith('\r'))
                line.chop(1);
            if (line.isEmpty())
                continue;
            keys->append(QString::fromUtf8(line));
        }
        ok = keys->size() > 100;
    }
    if (value)
        allocator->Free(allocator, value);
    api->ReleaseModelMetadata(metadata);
    if (!ok && error)
        *error = QStringLiteral("模型内未找到字典数据");
    return ok;
}

bool RunModel(const OrtApi *api, OrtSession *session, OrtMemoryInfo *memInfo,
              const QByteArray &inputName, const QByteArray &outputName,
              std::vector<float> *input,
              const std::vector<int64_t> &dims, std::vector<float> *output,
              std::vector<int64_t> *outDims, QString *error)
{
    OrtValue *inputValue = nullptr;
    OrtStatus *status = api->CreateTensorWithDataAsOrtValue(
        memInfo, input->data(), input->size() * sizeof(float), dims.data(), dims.size(),
        ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &inputValue);
    if (status) {
        if (error)
            *error = OrtError(api, status);
        return false;
    }
    const char *inputNames[1] = {inputName.constData()};
    const OrtValue *inputValues[1] = {inputValue};
    const char *outputNames[1] = {outputName.constData()};
    OrtValue *outputValue = nullptr;
    status = api->Run(session, nullptr, inputNames, inputValues, 1, outputNames, 1, &outputValue);
    api->ReleaseValue(inputValue);
    if (status) {
        if (error)
            *error = OrtError(api, status);
        return false;
    }

    OrtTensorTypeAndShapeInfo *info = nullptr;
    status = api->GetTensorTypeAndShape(outputValue, &info);
    if (status) {
        api->ReleaseValue(outputValue);
        if (error)
            *error = OrtError(api, status);
        return false;
    }
    size_t dimCount = 0;
    api->GetDimensionsCount(info, &dimCount);
    if (dimCount == 0 || dimCount > 4) {
        api->ReleaseTensorTypeAndShapeInfo(info);
        api->ReleaseValue(outputValue);
        if (error)
            *error = QStringLiteral("模型输出维度异常");
        return false;
    }
    int64_t dimensionValues[4] = {0, 0, 0, 0};
    api->GetDimensions(info, dimensionValues, dimCount);
    size_t elementCount = 0;
    api->GetTensorShapeElementCount(info, &elementCount);
    api->ReleaseTensorTypeAndShapeInfo(info);

    void *rawOutput = nullptr;
    status = api->GetTensorMutableData(outputValue, &rawOutput);
    if (status) {
        api->ReleaseValue(outputValue);
        if (error)
            *error = OrtError(api, status);
        return false;
    }
    const float *data = reinterpret_cast<const float *>(rawOutput);
    output->assign(data, data + elementCount);
    outDims->assign(dimensionValues, dimensionValues + dimCount);
    api->ReleaseValue(outputValue);
    return true;
}

const OrtApiBase *(ORT_API_CALL *g_getApiBase)() = nullptr;
#endif

// 连通域检测，把概率图转成文字行包围盒
void ExtractBoxes(const std::vector<float> &prob, int mapW, int mapH, double threshold,
                  double fx, double fy, QVector<DetBox> *boxes)
{
    QVector<uchar> mask(mapW * mapH, 0);
    for (int i = 0; i < mapW * mapH; ++i) {
        if (prob[size_t(i)] > threshold)
            mask[i] = 1;
    }
    QVector<uchar> visited(mapW * mapH, 0);
    QVector<int> stack;
    for (int y = 0; y < mapH; ++y) {
        for (int x = 0; x < mapW; ++x) {
            const int start = y * mapW + x;
            if (!mask[start] || visited[start])
                continue;
            visited[start] = 1;
            stack.clear();
            stack.append(start);
            int minX = x;
            int maxX = x;
            int minY = y;
            int maxY = y;
            int count = 0;
            double scoreSum = 0.0;
            while (!stack.isEmpty()) {
                const int index = stack.takeLast();
                const int cx = index % mapW;
                const int cy = index / mapW;
                ++count;
                scoreSum += prob[size_t(index)];
                if (cx < minX)
                    minX = cx;
                if (cx > maxX)
                    maxX = cx;
                if (cy < minY)
                    minY = cy;
                if (cy > maxY)
                    maxY = cy;
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = cx + dx;
                        const int ny = cy + dy;
                        if (nx < 0 || ny < 0 || nx >= mapW || ny >= mapH)
                            continue;
                        const int next = ny * mapW + nx;
                        if (!mask[next] || visited[next])
                            continue;
                        visited[next] = 1;
                        stack.append(next);
                    }
                }
            }
            if (count < 12 || maxX - minX < 4 || maxY - minY < 4)
                continue;
            // 平均置信度太低的区域多半是背景噪点
            if (scoreSum / double(count) < 0.5)
                continue;
            // 这里先保留概率图上的紧框，等同一行合并后再统一扩边：
            // 提前扩边会让上下相邻的两行检测框重叠，被 MergeBoxes 误合并成一行
            DetBox box;
            box.x0 = int(std::lround(minX * fx));
            box.y0 = int(std::lround(minY * fy));
            box.x1 = int(std::lround((maxX + 1) * fx));
            box.y1 = int(std::lround((maxY + 1) * fy));
            boxes->append(box);
        }
    }
}
}

struct RapidOcr::Impl
{
    QVector<QString> keys;
    bool ready = false;
    // 退出程序时打断慢推理，避免关闭卡死
    std::atomic_bool abort{false};

#if WXBRIDGE_HAVE_ONNXRUNTIME
    QLibrary *library = nullptr;
    const OrtApi *api = nullptr;
    OrtEnv *env = nullptr;
    OrtSession *detSession = nullptr;
    OrtSession *recSession = nullptr;
    OrtMemoryInfo *memInfo = nullptr;
    QByteArray detInputName;
    QByteArray recInputName;
    QByteArray detOutputName;
    QByteArray recOutputName;
    // 识别模型可接受的输入宽度上限，固定宽度的模型会自动退回 320。
    // 640 会把超过十几个汉字的长句横向压扁，影响识别率，放宽到 1280
    int recMaxWidth = 1280;

    void Release()
    {
        if (detSession && api)
            api->ReleaseSession(detSession);
        if (recSession && api)
            api->ReleaseSession(recSession);
        if (memInfo && api)
            api->ReleaseMemoryInfo(memInfo);
        if (env && api)
            api->ReleaseEnv(env);
        detSession = nullptr;
        recSession = nullptr;
        memInfo = nullptr;
        env = nullptr;
    }
#endif

    bool LoadKeys(const QString &path, QString *error)
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            if (error)
                *error = QStringLiteral("无法读取字典文件：") + path;
            return false;
        }
        keys.clear();
        const QByteArray content = file.readAll();
        file.close();
        const QList<QByteArray> lines = content.split('\n');
        for (int i = 0; i < lines.size(); ++i) {
            QByteArray line = lines.at(i);
            if (line.endsWith('\r'))
                line.chop(1);
            if (line.isEmpty())
                continue;
            keys.append(QString::fromUtf8(line));
        }
        if (keys.isEmpty()) {
            if (error)
                *error = QStringLiteral("字典文件为空");
            return false;
        }
        return true;
    }
};

RapidOcr::RapidOcr()
    : m_impl(new Impl())
{
}

RapidOcr::~RapidOcr()
{
#if WXBRIDGE_HAVE_ONNXRUNTIME
    m_impl->Release();
    if (m_impl->library) {
        m_impl->library->unload();
        delete m_impl->library;
        m_impl->library = nullptr;
    }
#endif
    delete m_impl;
    m_impl = nullptr;
}

bool RapidOcr::Init(const QString &modelDir, QString *error, QString *info)
{
    if (m_impl->ready)
        return true;
#if !WXBRIDGE_HAVE_ONNXRUNTIME
    Q_UNUSED(modelDir)
    if (error)
        *error = QStringLiteral("未启用 RapidOCR：缺少 onnxruntime_c_api.h");
    return false;
#else
    QStringList detNames;
    // 只认 PP-OCRv5：检测与识别各一个模型，文件名不在候选里就不会被加载
    detNames << QStringLiteral("ch_PP-OCRv5_det_mobile.onnx");
    QStringList recNames;
    // v5 mobile 精度接近 v4 server 但速度与 v4 mobile 相当
    recNames << QStringLiteral("ch_PP-OCRv5_rec_mobile.onnx");
    const QString detPath = PickModel(modelDir, detNames);
    const QString recPath = PickModel(modelDir, recNames);
    // PP-OCRv5 使用新一代字典（约 1.8 万字符），老字典会解出乱码；
    // 字典文件缺失时回退模型内嵌字典（RapidOCR 转换的 onnx 大多内嵌）
    QString keysPath = modelDir + QStringLiteral("/ppocr_keys_v1.txt");
    if (recPath.contains(QStringLiteral("v5"), Qt::CaseInsensitive)) {
        const QString v5Keys = modelDir + QStringLiteral("/ppocrv5_dict.txt");
        keysPath = QFile::exists(v5Keys) ? v5Keys : QString();
    }
    if (detPath.isEmpty() || recPath.isEmpty()) {
        if (error)
            *error = QStringLiteral("模型文件缺失：") + modelDir;
        return false;
    }

    if (!m_impl->library) {
        m_impl->library = new QLibrary(QStringLiteral("onnxruntime"));
        if (!m_impl->library->load()) {
            if (error)
                *error = QStringLiteral("加载 onnxruntime.dll 失败：")
                         + m_impl->library->errorString();
            return false;
        }
    }
    if (!g_getApiBase) {
        QFunctionPointer symbol = m_impl->library->resolve("OrtGetApiBase");
        if (!symbol) {
            if (error)
                *error = QStringLiteral("onnxruntime.dll 缺少 OrtGetApiBase");
            return false;
        }
        g_getApiBase = reinterpret_cast<const OrtApiBase *(ORT_API_CALL *)()>(symbol);
    }
    const OrtApiBase *base = g_getApiBase();
    if (!base) {
        if (error)
            *error = QStringLiteral("onnxruntime 初始化失败");
        return false;
    }
    m_impl->api = base->GetApi(ORT_API_VERSION);
    if (!m_impl->api) {
        if (error)
            *error = QStringLiteral("onnxruntime 版本不匹配，需要 >= %1").arg(ORT_API_VERSION);
        return false;
    }
    OrtStatus *status = m_impl->api->CreateEnv(ORT_LOGGING_LEVEL_WARNING,
                                               "wechat_bridge", &m_impl->env);
    if (status) {
        if (error)
            *error = OrtError(m_impl->api, status);
        return false;
    }
    status = m_impl->api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault,
                                              &m_impl->memInfo);
    if (status) {
        if (error)
            *error = OrtError(m_impl->api, status);
        return false;
    }
    if (!CreateSession(m_impl->api, m_impl->env, detPath, &m_impl->detSession, error))
        return false;
    if (!CreateSession(m_impl->api, m_impl->env, recPath, &m_impl->recSession, error))
        return false;
    if (!QueryInputName(m_impl->api, m_impl->detSession, &m_impl->detInputName, error))
        return false;
    if (!QueryInputName(m_impl->api, m_impl->recSession, &m_impl->recInputName, error))
        return false;
    if (!QueryOutputName(m_impl->api, m_impl->detSession, &m_impl->detOutputName, error))
        return false;
    if (!QueryOutputName(m_impl->api, m_impl->recSession, &m_impl->recOutputName, error))
        return false;
    if (QFile::exists(keysPath)) {
        if (!m_impl->LoadKeys(keysPath, error))
            return false;
    } else if (!LoadKeysFromMetadata(m_impl->api, m_impl->recSession, &m_impl->keys, error)) {
        if (error)
            *error = QStringLiteral("缺少字典文件，且模型内无字典：") + keysPath;
        return false;
    }
    m_impl->ready = true;
    m_impl->abort.store(false);
    // 告知调用方实际加载的模型文件名，便于日志确认 server/mobile 版本
    if (info)
        *info = QStringLiteral("det=%1 rec=%2")
                    .arg(QFileInfo(detPath).fileName(), QFileInfo(recPath).fileName());
    return true;
#endif
}

bool RapidOcr::Ready() const
{
    return m_impl && m_impl->ready;
}

void RapidOcr::RequestAbort(bool on)
{
    if (m_impl)
        m_impl->abort.store(on);
}

bool RapidOcr::Recognize(const QImage &image, QList<OcrRow> *rows, QString *error)
{
    if (image.isNull()) {
        if (error)
            *error = QStringLiteral("截图为空");
        return false;
    }
    if (!Ready()) {
        if (error)
            *error = QStringLiteral("RapidOCR 尚未初始化");
        return false;
    }
    if (rows)
        rows->clear();

#if !WXBRIDGE_HAVE_ONNXRUNTIME
    Q_UNUSED(image)
    if (error)
        *error = QStringLiteral("未启用 RapidOCR");
    return false;
#else
    QImage source = ToRgb888(image);
    double preScale = 1.0;
    const int maxSide = qMax(source.width(), source.height());
    // 界面文字偏小，放大到 1280 再检测；过大的截图限制到 1280 控制耗时。
    // 窄条截图（标题区等）本身没有小字，过度放大反而引入插值伪影，
    // server 识别模型对伪影更敏感，限制到 2 倍以内
    if (maxSide > 0 && maxSide < 1280) {
        preScale = 1280.0 / double(maxSide);
        if (maxSide < 400)
            preScale = qMin(preScale, 720.0 / double(maxSide));
    } else if (maxSide > 1280) {
        preScale = 1280.0 / double(maxSide);
    }
    if (qAbs(preScale - 1.0) > 0.01) {
        source = source.scaled(int(std::lround(source.width() * preScale)),
                               int(std::lround(source.height() * preScale)),
                               Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }

    int detW = int(std::lround(source.width() / 32.0)) * 32;
    int detH = int(std::lround(source.height() / 32.0)) * 32;
    detW = qMax(detW, 32);
    detH = qMax(detH, 32);

    QImage detImage = source.scaled(detW, detH, Qt::IgnoreAspectRatio,
                                    Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB888);
    std::vector<float> detInput;
    BuildDetInput(detImage, &detInput);
    std::vector<int64_t> detShape;
    detShape.push_back(1);
    detShape.push_back(3);
    detShape.push_back(detH);
    detShape.push_back(detW);

    std::vector<float> detOutput;
    std::vector<int64_t> detDims;
    if (!RunModel(m_impl->api, m_impl->detSession, m_impl->memInfo, m_impl->detInputName,
                  m_impl->detOutputName, &detInput, detShape, &detOutput, &detDims, error))
        return false;
    if (detDims.size() < 2) {
        if (error)
            *error = QStringLiteral("检测模型输出格式异常");
        return false;
    }
    const int mapH = int(detDims[detDims.size() - 2]);
    const int mapW = int(detDims[detDims.size() - 1]);
    if (mapW <= 0 || mapH <= 0 || detOutput.size() < size_t(mapW) * size_t(mapH)) {
        if (error)
            *error = QStringLiteral("检测模型输出尺寸异常");
        return false;
    }

    // 检测框坐标映射回放大图（不映射回原图）：小字在原图上只有十几像素高，
    // 直接裁原图再拉伸到识别模型的 48px 输入会插值糊掉；从放大图裁剪文字密度更高
    const double fx = double(detImage.width()) / double(mapW);
    const double fy = double(detImage.height()) / double(mapH);
    QVector<DetBox> boxes;
    ExtractBoxes(detOutput, mapW, mapH, 0.25, fx, fy, &boxes);
    if (boxes.isEmpty())
        return true;
    MergeBoxes(&boxes);
    int okRows = 0;

    for (int i = 0; i < boxes.size(); ++i) {
        // 退出请求：立刻放弃剩余行的识别
        if (m_impl->abort.load()) {
            if (error && error->isEmpty())
                *error = QStringLiteral("推理被中断");
            return false;
        }
        const DetBox &box = boxes.at(i);
        // DB 概率图相对真实文字是收缩过的，按官方 unclip 距离（area * ratio / perimeter）
        // 把框扩回完整文字范围，避免首尾字和上下笔画被裁掉；放在合并之后做不会把相邻行并在一起
        const double boxW = double(BoxWidth(box));
        const double boxH = double(BoxHeight(box));
        const double unclip =
            qMax(2.0, boxW * boxH * 1.5 / qMax(1.0, 2.0 * (boxW + boxH)));
        QRect rect(int(std::lround(box.x0 - unclip)), int(std::lround(box.y0 - unclip)),
                   int(std::lround(boxW + unclip * 2.0)),
                   int(std::lround(boxH + unclip * 2.0)));
        rect = rect.intersected(detImage.rect());
        if (rect.width() < 4 || rect.height() < 4)
            continue;
        QImage crop = detImage.copy(rect).convertToFormat(QImage::Format_RGB888);
        // 按原始宽高比给足宽度，长文本不再被压缩到 320
        int recWidth = int(std::lround(double(crop.width()) * 48.0 / double(crop.height())));
        recWidth = qBound(32, recWidth, m_impl->recMaxWidth);
        recWidth = ((recWidth + 7) / 8) * 8;
        std::vector<float> recInput;
        BuildRecInput(crop, recWidth, &recInput);
        std::vector<int64_t> recShape;
        recShape.push_back(1);
        recShape.push_back(3);
        recShape.push_back(48);
        recShape.push_back(recWidth);
        std::vector<float> recOutput;
        std::vector<int64_t> recDims;
        QString recError;
        bool recOk = RunModel(m_impl->api, m_impl->recSession, m_impl->memInfo,
                              m_impl->recInputName, m_impl->recOutputName, &recInput,
                              recShape, &recOutput, &recDims, &recError);
        // 模型若固定输入宽度为 320，则退回标准宽度
        if (!recOk && recWidth != 320) {
            recWidth = 320;
            BuildRecInput(crop, recWidth, &recInput);
            recShape[3] = recWidth;
            recOk = RunModel(m_impl->api, m_impl->recSession, m_impl->memInfo,
                             m_impl->recInputName, m_impl->recOutputName, &recInput,
                             recShape, &recOutput, &recDims, &recError);
            if (recOk)
                m_impl->recMaxWidth = 320;
        }
        if (!recOk) {
            // 静默失败会让“换模型后不识别”无从排查：把首条推理错误带出去
            if (error && error->isEmpty())
                *error = QStringLiteral("rec 推理失败(w=%1)：").arg(recWidth) + recError;
            continue;
        }
        if (recDims.size() < 3) {
            if (error && error->isEmpty())
                *error = QStringLiteral("rec 输出维度异常：") + QString::number(recDims.size());
            continue;
        }
        const int steps = int(recDims[recDims.size() - 2]);
        const int classes = int(recDims[recDims.size() - 1]);
        if (steps <= 0 || classes <= 1)
            continue;
        QString text;
        int lastIndex = -1;
        double scoreSum = 0.0;
        int scoreCount = 0;
        for (int t = 0; t < steps; ++t) {
            const float *row = &recOutput[size_t(t) * size_t(classes)];
            int best = 0;
            float bestScore = row[0];
            for (int c = 1; c < classes; ++c) {
                if (row[c] > bestScore) {
                    bestScore = row[c];
                    best = c;
                }
            }
            if (best == 0 || best == lastIndex) {
                lastIndex = best;
                continue;
            }
            lastIndex = best;
            scoreSum += bestScore;
            ++scoreCount;
            if (best - 1 < m_impl->keys.size()) {
                text.append(m_impl->keys.at(best - 1));
            } else if (best == m_impl->keys.size() + 1) {
                text.append(QLatin1Char(' '));
            }
        }
        text = text.trimmed();
        if (text.isEmpty())
            continue;
        // 平均置信度太低视为误识别
        if (scoreCount > 0 && scoreSum / double(scoreCount) < 0.45)
            continue;
        OcrRow row;
        row.text = text;
        // 检测/识别用的是放大后的 detImage，返回坐标必须映射回原图，
        // 否则外部拿坐标算点击位置、左右气泡归属时全都是偏移的
        const double backX = double(image.width()) / double(detImage.width());
        const double backY = double(image.height()) / double(detImage.height());
        row.x0 = double(rect.x()) * backX;
        row.y0 = double(rect.y()) * backY;
        row.x1 = double(rect.x() + rect.width()) * backX;
        row.y1 = double(rect.y() + rect.height()) * backY;
        // 字号优先用裁剪图里量到的真实笔画高度；量不到时退回 unclip 前的检测框高度
        const double inkHeight = EstimateInkHeight(crop);
        row.textHeight = (inkHeight > 0 ? inkHeight : boxH) * backY;
        if (rows)
            rows->append(row);
        ++okRows;
    }
    // 检出文字框却一行都没识别成功：说明模型与输入不兼容，
    // 返回失败并带上首条推理错误，让调用方打日志可见，而不是静默当空结果
    if (okRows == 0 && !boxes.isEmpty() && error && error->isEmpty())
        *error = QStringLiteral("全部 %1 行识别失败").arg(boxes.size());
    return okRows > 0 || boxes.isEmpty();
#endif
}
