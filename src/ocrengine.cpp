#include "ocrengine.h"
#include "rapidocr.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QStringList>
#include <QTemporaryFile>

#include <atomic>
#include <cstring>

namespace
{
// 灰度化、对比度拉伸并放大，返回处理后的图像与放大倍数
QImage Preprocess(const QImage &src, double *scaleOut)
{
    QImage gray = src.convertToFormat(QImage::Format_Grayscale8);
    int hist[256];
    memset(hist, 0, sizeof(hist));
    for (int y = 0; y < gray.height(); ++y) {
        const uchar *line = gray.constScanLine(y);
        for (int x = 0; x < gray.width(); ++x)
            hist[line[x]]++;
    }
    const qint64 total = qint64(gray.width()) * qint64(gray.height());
    int low = 0;
    int high = 255;
    qint64 acc = 0;
    for (int i = 0; i < 256; ++i) {
        acc += hist[i];
        if (acc > total / 100) {
            low = i;
            break;
        }
    }
    acc = 0;
    for (int i = 255; i >= 0; --i) {
        acc += hist[i];
        if (acc > total / 100) {
            high = i;
            break;
        }
    }
    if (high <= low + 8) {
        low = 0;
        high = 255;
    }
    uchar lut[256];
    for (int i = 0; i < 256; ++i) {
        const int value = (i - low) * 255 / (high - low);
        lut[i] = uchar(qBound(0, value, 255));
    }
    for (int y = 0; y < gray.height(); ++y) {
        uchar *line = gray.scanLine(y);
        for (int x = 0; x < gray.width(); ++x)
            line[x] = lut[line[x]];
    }

    double scale = 2.0;
    const int maxDim = 4000;
    const double byWidth = double(maxDim) / double(gray.width());
    const double byHeight = double(maxDim) / double(gray.height());
    scale = qMin(scale, qMin(byWidth, byHeight));
    if (scale < 1.0)
        scale = 1.0;
    if (scaleOut)
        *scaleOut = scale;
    if (scale <= 1.01)
        return gray.convertToFormat(QImage::Format_RGB32);
    const QImage scaled = gray.scaled(int(gray.width() * scale), int(gray.height() * scale),
                                     Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    return scaled.convertToFormat(QImage::Format_RGB32);
}

// PowerShell 调用系统 Windows.Media.Ocr，把每行文本与包围盒写入 UTF-8 JSON 文件
const char kScript[] =
    "param([Parameter(Mandatory=$true)][string]$ImagePath, [Parameter(Mandatory=$true)][string]$OutPath)\n"
    "$ErrorActionPreference = 'Stop'\n"
    "Add-Type -AssemblyName System.Runtime.WindowsRuntime | Out-Null\n"
    "$null = [Windows.Storage.StorageFile,Windows.Foundation,ContentType=WindowsRuntime]\n"
    "$null = [Windows.Graphics.Imaging.BitmapDecoder,Windows.Foundation,ContentType=WindowsRuntime]\n"
    "$null = [Windows.Media.Ocr.OcrEngine,Windows.Foundation,ContentType=WindowsRuntime]\n"
    "$null = [Windows.Globalization.Language,Windows.Foundation,ContentType=WindowsRuntime]\n"
    "$asTaskGeneric = ([System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object {\n"
    "    $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and\n"
    "    $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1' }) [0]\n"
    "function Await($WinRtTask, $ResultType) {\n"
    "    $asTask = $asTaskGeneric.MakeGenericMethod($ResultType)\n"
    "    $netTask = $asTask.Invoke($null, @($WinRtTask))\n"
    "    $netTask.Wait(-1) | Out-Null\n"
    "    $netTask.Result\n"
    "}\n"
    "$file = Await ([Windows.Storage.StorageFile]::GetFileFromPathAsync($ImagePath)) ([Windows.Storage.StorageFile])\n"
    "$stream = Await ($file.OpenAsync([Windows.Storage.FileAccessMode]::Read)) ([Windows.Storage.Streams.IRandomAccessStream])\n"
    "$decoder = Await ([Windows.Graphics.Imaging.BitmapDecoder]::CreateAsync($stream)) ([Windows.Graphics.Imaging.BitmapDecoder])\n"
    "$bitmap = Await ($decoder.GetSoftwareBitmapAsync()) ([Windows.Graphics.Imaging.SoftwareBitmap])\n"
    "$lang = New-Object Windows.Globalization.Language 'zh-Hans-CN'\n"
    "$engine = [Windows.Media.Ocr.OcrEngine]::TryCreateFromLanguage($lang)\n"
    "if (-not $engine) { $engine = [Windows.Media.Ocr.OcrEngine]::TryCreateFromUserProfileLanguages() }\n"
    "if (-not $engine) { Write-Error 'no ocr engine'; exit 2 }\n"
    "$result = Await ($engine.RecognizeAsync($bitmap)) ([Windows.Media.Ocr.OcrResult])\n"
    "$items = @()\n"
    "foreach ($line in $result.Lines) {\n"
    "    $x0 = 1e9; $y0 = 1e9; $x1 = 0; $y1 = 0\n"
    "    foreach ($w in $line.Words) {\n"
    "        $r = $w.BoundingRect\n"
    "        if ($r.X -lt $x0) { $x0 = $r.X }\n"
    "        if ($r.Y -lt $y0) { $y0 = $r.Y }\n"
    "        if (($r.X + $r.Width) -gt $x1) { $x1 = $r.X + $r.Width }\n"
    "        if (($r.Y + $r.Height) -gt $y1) { $y1 = $r.Y + $r.Height }\n"
    "    }\n"
    "    $items += [PSCustomObject]@{ text = $line.Text; x0 = [double]$x0; y0 = [double]$y0; x1 = [double]$x1; y1 = [double]$y1 }\n"
    "}\n"
    "if ($items.Count -eq 0) { $json = '[]' }\n"
    "else { $json = ConvertTo-Json -InputObject @($items) -Compress -Depth 3 }\n"
    "[System.IO.File]::WriteAllText($OutPath, $json, (New-Object System.Text.UTF8Encoding($false)))\n";

QString ScriptPath()
{
    // 写临时目录，避免装在 Program Files 等只读目录时无法回退
    return QDir(QDir::tempPath()).filePath(QStringLiteral("wxocr_v2.ps1"));
}

bool EnsureScript(QString *error)
{
    const QByteArray script(kScript);
    QFile existing(ScriptPath());
    if (existing.open(QIODevice::ReadOnly)) {
        const bool same = existing.readAll() == script;
        existing.close();
        if (same)
            return true;
    }
    QFile file(ScriptPath());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error)
            *error = QStringLiteral("无法写入 OCR 临时脚本");
        return false;
    }
    file.write(script);
    file.close();
    return true;
}
}

struct OcrEngine::Impl
{
    bool ready = false;
    // 可能被界面线程在停止时通过 RequestAbort 读取，而核心线程在 Init 中创建，
    // 用原子指针避免跨线程读写悬空/撕裂
    std::atomic<RapidOcr *> rapid{nullptr};
    QString engineName = QStringLiteral("系统OCR");
    QString notice;
    std::atomic_bool abort{false};
    // 系统 OCR 回退走 PowerShell 起进程，单次要几百毫秒；
    // 同一张图在限流间隔内直接复用上次结果，不同区域（标题/消息/列表）不能混用
    qint64 lastFallbackMs = 0;
    QByteArray lastImageHash;
    QList<OcrRow> lastRows;
    QString lastFlat;
};

OcrEngine::OcrEngine()
    : m_impl(new Impl())
{
}

OcrEngine::~OcrEngine()
{
    RapidOcr *rapid = m_impl->rapid.exchange(nullptr);
    delete rapid;
    delete m_impl;
    m_impl = nullptr;
}

bool OcrEngine::Init(QString *error)
{
    if (m_impl->ready)
        return true;
    m_impl->abort.store(false);

    // 优先使用本地 RapidOCR
    RapidOcr *rapid = m_impl->rapid.load();
    if (!rapid) {
        rapid = new RapidOcr();
        m_impl->rapid.store(rapid);
    }
    QString rapidError;
    QString rapidInfo;
    const QString modelDir = QDir(QCoreApplication::applicationDirPath())
                                 .filePath(QStringLiteral("models"));
    if (rapid->Init(modelDir, &rapidError, &rapidInfo)) {
        // 日志带上模型文件名，一眼看出加载的是 server 还是 mobile 版
        m_impl->engineName = QStringLiteral("RapidOCR(%1)").arg(rapidInfo);
        m_impl->notice.clear();
        m_impl->ready = true;
        return true;
    }

    if (QStandardPaths::findExecutable(QStringLiteral("powershell.exe")).isEmpty()) {
        if (error)
            *error = rapidError.isEmpty() ? QStringLiteral("未找到 powershell.exe") : rapidError;
        return false;
    }
    if (!EnsureScript(error))
        return false;
    m_impl->engineName = QStringLiteral("系统OCR");
    m_impl->notice = QStringLiteral("RapidOCR 未启用：") + rapidError
                     + QStringLiteral("，已回退系统 OCR（每次识别约 1 秒且已限频，"
                                      "建议补齐 resources/onnxruntime 与模型文件以启用 RapidOCR）");
    m_impl->ready = true;
    return true;
}

bool OcrEngine::Ready() const
{
    return m_impl && m_impl->ready;
}

QString OcrEngine::EngineName() const
{
    if (!m_impl)
        return QString();
    return m_impl->engineName;
}

QString OcrEngine::LastNotice() const
{
    if (!m_impl)
        return QString();
    return m_impl->notice;
}

bool OcrEngine::Recognize(const QImage &image, QList<OcrRow> *rows, QString *flat, QString *error)
{
    if (m_impl->abort.load()) {
        if (error)
            *error = QStringLiteral("OCR 已取消");
        return false;
    }
    if (image.isNull()) {
        if (error)
            *error = QStringLiteral("截图为空");
        return false;
    }
    if (!Ready() && !Init(error))
        return false;

    RapidOcr *rapid = m_impl->rapid.load();
    if (rapid && rapid->Ready()) {
        QList<OcrRow> result;
        if (!rapid->Recognize(image, &result, error))
            return false;
        QStringList texts;
        for (int i = 0; i < result.size(); ++i)
            texts.append(result.at(i).text);
        if (rows)
            *rows = result;
        if (flat)
            *flat = texts.join(QLatin1Char('\n')).trimmed();
        return true;
    }

    // 系统 OCR 回退：起 PowerShell 进程开销大，同一张图在限流间隔内复用上次结果。
    // 必须校验图像摘要，否则刚识别完标题再识别消息区会拿到标题的坐标和文本
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    const QByteArray imageHash =
        QCryptographicHash::hash(QByteArray::fromRawData(reinterpret_cast<const char *>(image.constBits()),
                                                          int(image.sizeInBytes())),
                                 QCryptographicHash::Md5)
            .toHex();
    if (nowMs - m_impl->lastFallbackMs < 2000 && !m_impl->lastFlat.isEmpty()
        && imageHash == m_impl->lastImageHash) {
        if (rows)
            *rows = m_impl->lastRows;
        if (flat)
            *flat = m_impl->lastFlat;
        return true;
    }

    double scale = 1.0;
    const QImage prepared = Preprocess(image, &scale);

    QTemporaryFile png(QDir::tempPath() + QStringLiteral("/wxocr_XXXXXX.png"));
    png.setAutoRemove(true);
    if (!png.open()) {
        if (error)
            *error = QStringLiteral("无法创建临时图片");
        return false;
    }
    if (!prepared.save(&png, "PNG")) {
        if (error)
            *error = QStringLiteral("图像编码失败");
        return false;
    }
    png.flush();
    const QString imagePath = png.fileName();
    png.close();

    QTemporaryFile jsonFile(QDir::tempPath() + QStringLiteral("/wxocr_XXXXXX.json"));
    jsonFile.setAutoRemove(true);
    if (!jsonFile.open()) {
        if (error)
            *error = QStringLiteral("无法创建临时结果文件");
        return false;
    }
    const QString outPath = jsonFile.fileName();
    jsonFile.close();

    QStringList args;
    args << QStringLiteral("-NoProfile") << QStringLiteral("-NonInteractive")
         << QStringLiteral("-ExecutionPolicy") << QStringLiteral("Bypass")
         << QStringLiteral("-File") << ScriptPath()
         << QStringLiteral("-ImagePath") << imagePath
         << QStringLiteral("-OutPath") << outPath;

    QProcess process;
    process.start(QStringLiteral("powershell.exe"), args);
    if (!process.waitForStarted(5000)) {
        if (error)
            *error = QStringLiteral("无法启动 PowerShell");
        return false;
    }
    QElapsedTimer timer;
    timer.start();
    bool finished = false;
    while (timer.elapsed() < 20000) {
        if (m_impl->abort.load()) {
            process.kill();
            process.waitForFinished(2000);
            if (error)
                *error = QStringLiteral("OCR 已取消");
            return false;
        }
        if (process.waitForFinished(100)) {
            finished = true;
            break;
        }
        if (process.state() == QProcess::NotRunning) {
            finished = true;
            break;
        }
    }
    if (!finished) {
        process.kill();
        process.waitForFinished(2000);
        if (error)
            *error = QStringLiteral("OCR 超时");
        return false;
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        if (error)
            *error = QStringLiteral("OCR 失败：")
                          + QString::fromUtf8(process.readAllStandardError()).trimmed().left(120);
        return false;
    }

    QFile resultFile(outPath);
    if (!resultFile.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("OCR 结果文件缺失");
        return false;
    }
    QByteArray out = resultFile.readAll();
    resultFile.close();
    if (out.startsWith("\xEF\xBB\xBF"))
        out.remove(0, 3);

    const QJsonDocument doc = QJsonDocument::fromJson(out);
    QJsonArray array;
    if (doc.isArray())
        array = doc.array();
    else if (doc.isObject())
        array.append(doc.object());
    else {
        if (error)
            *error = QStringLiteral("OCR 输出解析失败");
        return false;
    }
    QStringList texts;
    if (rows)
        rows->clear();
    for (int i = 0; i < array.size(); ++i) {
        const QJsonObject obj = array.at(i).toObject();
        const QString text = obj.value(QStringLiteral("text")).toString().trimmed();
        if (text.isEmpty())
            continue;
        OcrRow row;
        row.text = text;
        row.x0 = obj.value(QStringLiteral("x0")).toDouble() / scale;
        row.y0 = obj.value(QStringLiteral("y0")).toDouble() / scale;
        row.x1 = obj.value(QStringLiteral("x1")).toDouble() / scale;
        row.y1 = obj.value(QStringLiteral("y1")).toDouble() / scale;
        row.textHeight = row.y1 - row.y0;
        if (rows)
            rows->append(row);
        texts.append(text);
    }
    if (flat)
        *flat = texts.join(QLatin1Char('\n')).trimmed();
    // 记录本次结果，供限流间隔内复用（带图像摘要，避免跨区域错用）
    m_impl->lastFallbackMs = QDateTime::currentMSecsSinceEpoch();
    m_impl->lastImageHash = imageHash;
    m_impl->lastRows = rows ? *rows : QList<OcrRow>();
    m_impl->lastFlat = flat ? *flat : QString();
    return true;
}

void OcrEngine::RequestAbort(bool abort)
{
    if (m_impl) {
        m_impl->abort.store(abort);
        // RapidOCR 的识别循环也要能被打断，否则 server 模型会让退出卡住
        if (RapidOcr *rapid = m_impl->rapid.load())
            rapid->RequestAbort(abort);
    }
}
