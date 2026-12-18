#include "bridgecore.h"

#include "apppaths.h"
#include "memorystore.h"
#include "messageparser.h"
#include "storage.h"
#include "winutil.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QPoint>
#include <QRegularExpression>
#include <QThread>
#include <QTimer>

#include <algorithm>

namespace
{
const quint32 kVkControl = 0x11;
const quint32 kVkReturn = 0x0D;
const quint32 kVkV = 0x56;
const quint32 kVkA = 0x41;
const quint32 kVkDelete = 0x2E;

QString HashImage(const QImage &image)
{
    if (image.isNull())
        return QString();
    const QByteArray raw(reinterpret_cast<const char *>(image.constBits()), int(image.sizeInBytes()));
    return QString::fromLatin1(QCryptographicHash::hash(raw, QCryptographicHash::Md5).toHex());
}

qint64 FileStamp(const QString &path)
{
    const QFileInfo info(path);
    if (!info.exists())
        return 0;
    return info.lastModified().toMSecsSinceEpoch();
}

// 会话标题可能带未读数/群人数，如“张三(3)”“摸鱼群 (12)”
QString StripUnread(const QString &value)
{
    static const QRegularExpression tail(QStringLiteral("[（(]\\s*\\d+\\s*[)）]?\\s*$"));
    QString out = value;
    out.remove(tail);
    return out;
}

// 一条「昵称：正文」里是否真有可读内容
// 图片、语音、表情包这类消息 OCR 往往只剩「昵称：」，正文为空或只有语音时长
bool LineHasText(const QString &line)
{
    int sep = line.indexOf(QChar(0xFF1A));  // 全角冒号
    if (sep <= 0 || sep > 20)
        sep = line.indexOf(QLatin1Char(':'));
    const QString body = (sep > 0 && sep <= 20) ? line.mid(sep + 1).trimmed() : line.trimmed();
    if (body.isEmpty())
        return false;
    // 语音消息的时长，例如 3″、12"
    static const QRegularExpression duration(QStringLiteral("^\\d{1,2}\\s*[\u2033\u2032\"'\u2019]{1,2}$"));
    if (duration.match(body).hasMatch())
        return false;
    for (const QChar c : body) {
        if (c.isLetterOrNumber())
            return true;
    }
    return false;
}

// 锁屏或窗口最小化时可能截到全黑图，直接当作无变化
bool IsBlackFrame(const QImage &image)
{
    if (image.isNull())
        return true;
    int dark = 0;
    int total = 0;
    for (int y = 0; y < image.height(); y += 8) {
        const QRgb *line = reinterpret_cast<const QRgb *>(image.constScanLine(y));
        for (int x = 0; x < image.width(); x += 8) {
            const QRgb pixel = line[x];
            if (qRed(pixel) < 12 && qGreen(pixel) < 12 && qBlue(pixel) < 12)
                ++dark;
            ++total;
        }
    }
    return total > 0 && dark * 100 / total > 95;
}

// 两张同尺寸图片的差异像素百分比（抽样计算）
double ImageDiffPercent(const QImage &a, const QImage &b)
{
    if (a.isNull() || b.isNull() || a.size() != b.size())
        return 100.0;
    int different = 0;
    int total = 0;
    const int step = 4;
    for (int y = 0; y < a.height(); y += step) {
        const QRgb *lineA = reinterpret_cast<const QRgb *>(a.constScanLine(y));
        const QRgb *lineB = reinterpret_cast<const QRgb *>(b.constScanLine(y));
        for (int x = 0; x < a.width(); x += step) {
            if (qAbs(qRed(lineA[x]) - qRed(lineB[x])) > 40
                || qAbs(qGreen(lineA[x]) - qGreen(lineB[x])) > 40
                || qAbs(qBlue(lineA[x]) - qBlue(lineB[x])) > 40)
                ++different;
            ++total;
        }
    }
    return total > 0 ? different * 100.0 / double(total) : 100.0;
}

// 发送过程会移动鼠标、抢前台、覆盖剪贴板，结束后尽量还原，减少对用户的打扰
struct InputRestorer
{
    QPoint mouse;
    bool hasMouse = false;
    QPoint anchor;          // 发送时把光标点在输入框的位置
    bool movedCursor = false;
    WId prevForeground = 0;
    WId wechat = 0;
    bool clipboardUsed = false;

    ~InputRestorer()
    {
        // 只有用户没在动鼠标、也没在打字时才把光标放回原处，避免打断用户操作
        if (hasMouse && movedCursor) {
            QPoint current;
            const bool stillAtAnchor = WinUtil::CursorPos(&current) && current == anchor;
            const bool switchedAway = WinUtil::ForegroundWindow() != wechat;
            const bool pressing = WinUtil::MouseButtonDown() || WinUtil::KeyboardKeyDown();
            if (stillAtAnchor && !switchedAway && !pressing)
                WinUtil::MoveCursorTo(mouse);
        }
        // 只有前台还停在我们抢过来的微信上才还回去，避免抢走你刚切过去的窗口
        if (prevForeground && prevForeground != wechat && WinUtil::ForegroundWindow() == wechat)
            WinUtil::BringToFront(prevForeground);
        // 粘贴用的内容留在剪贴板里没有意义，发送结束直接清空
        if (clipboardUsed)
            WinUtil::ClearClipboard();
    }
};

// 去掉标题尾巴的未读数和省略号，保证会话名稳定
QString CleanChatTitle(const QString &value)
{
    QString out = StripUnread(value.trimmed());
    while (out.endsWith(QChar(0x2026)))
        out.chop(1);
    return out.trimmed();
}

// 群聊标题末尾带成员数，如“摸鱼群 (12)”。OCR 可能把括号识别成方括号/漏掉一侧，
// 也可能在标题区混入图标噪声，所以只要括号+数字出现在标题末尾附近且后面没有文字就认定是群聊
bool TitleHasMemberCount(const QString &title)
{
    static const QRegularExpression memberCount(
        QStringLiteral("[（(\\[【〔]\\s*\\d(?:\\s*\\d){0,4}\\s*人?\\s*[)）\\]】〕]?"));
    QRegularExpressionMatchIterator it = memberCount.globalMatch(title);
    while (it.hasNext()) {
        const QRegularExpressionMatch match = it.next();
        const QString tail = title.mid(match.capturedEnd());
        // 后面只允许空白、标点、省略号等噪声；还有文字说明不是标题末尾的成员数
        if (MessageParser::CoreChars(tail).isEmpty())
            return true;
    }
    return false;
}

// 时间与未读数字不是会话名
bool LooksLikeMeta(const QString &text)
{
    if (text.isEmpty())
        return true;
    static const QRegularExpression digitsOnly(QStringLiteral("^[\\d\\s:：/.,-]+$"));
    if (digitsOnly.match(text).hasMatch())
        return true;
    static const QRegularExpression words(
        QStringLiteral("^(昨天|前天|今天|星期[一二三四五六日天]|周[一二三四五六日天]|"
                       "上午|下午|凌晨|中午|晚上)$"));
    return words.match(text).hasMatch();
}

// 微信“引用回复”会把被引用的话一起放进气泡，形如
// “群友-群名：主人昵称：截图没有，爱信不信。私信我确实发了”，其中“主人昵称：”引用的是我自己的发言。
// 返回去掉引用段后对方真正说的话；整条都是引用时返回空
QString StripQuotedSelf(const QString &line, const QStringList &owners)
{
    static const QRegularExpression stop(QStringLiteral("[。！？!?\\.；;]"));
    for (int i = 0; i < owners.size(); ++i) {
        const QString name = owners.at(i).trimmed();
        if (name.size() < 2)
            continue;
        // OCR 可能在名字中间插空格，允许逐字之间有空白；冒号兼容全角/半角
        QString pattern;
        for (int c = 0; c < name.size(); ++c) {
            if (c > 0)
                pattern += QStringLiteral("\\s*");
            pattern += QRegularExpression::escape(QString(name.at(c)));
        }
        pattern += QStringLiteral("\\s*[:：]");
        const QRegularExpression nameColon(pattern);
        // 引用里“我的昵称：”要么在整行开头（私聊剥掉发送者后），
        // 要么紧跟发送者的“昵称：”之后；不能是正文中间的普通文字
        int offset = 0;
        while (true) {
            const QRegularExpressionMatch hit = nameColon.match(line, offset);
            if (!hit.hasMatch())
                break;
            const int start = hit.capturedStart();
            bool quotePos = start == 0;
            int pos = start - 1;
            bool mention = false;
            while (pos >= 0 && line.at(pos).isSpace())
                --pos;
            if (pos >= 0 && (line.at(pos) == QLatin1Char('@') || line.at(pos) == QChar(0xFF20)))
                mention = true;
            if (pos >= 0 && (line.at(pos) == QLatin1Char(':') || line.at(pos) == QChar(0xFF1A)))
                quotePos = true;
            // “@我的昵称：”是艾特别人，不是微信引用；直接按普通消息处理
            if (mention) {
                offset = hit.capturedEnd();
                continue;
            }
            if (!quotePos) {
                offset = hit.capturedEnd();
                continue;
            }
            // 引用段以第一个句末标点结束，后面的内容才是对方真正说的话
            const QRegularExpressionMatch stopMatch = stop.match(line, hit.capturedEnd());
            if (!stopMatch.hasMatch()) {
                // 没有句末标点时不冒险整条丢掉，保留原文避免漏掉正常的@或聊天内容
                return line;
            }
            const QString rest = line.mid(stopMatch.capturedEnd()).trimmed();
            // 整条都是引用且后面没有实际内容时才丢弃
            return MessageParser::CoreChars(rest).isEmpty() ? QString() : rest;
        }
    }
    return line;
}

// 同一批新消息合并成一次模型请求：去掉完全重复的行后按原顺序交给模型。
// 群聊里不再按发送者拆成多次请求，而是一次看到全部发言（每行保留“昵称：”前缀），
// 由模型判断哪些消息需要回应，避免每来一个发言者就单独回一条
QStringList GroupMessagesForModel(const QStringList &lines)
{
    QStringList cleaned;
    for (int i = 0; i < lines.size(); ++i) {
        const QString line = lines.at(i).trimmed();
        if (line.isEmpty() || cleaned.contains(line))
            continue;
        cleaned.append(line);
    }
    if (cleaned.isEmpty())
        return QStringList();
    return QStringList() << cleaned.join(QLatin1Char('\n'));
}

// 群聊行「昵称：正文」去掉发送者前缀只留正文
QString StripSpeakerPrefix(const QString &line)
{
    const int full = line.indexOf(QChar(0xFF1A));
    if (full > 0 && full <= 20)
        return line.mid(full + 1).trimmed();
    const int half = line.indexOf(QLatin1Char(':'));
    if (half > 0 && half <= 20)
        return line.mid(half + 1).trimmed();
    return line.trimmed();
}

// 派发去重用的单行指纹：群聊只看正文，去掉空白标点和发送者昵称，只保留文字数字。
// 同一条消息被 OCR 读成「东方·：…」或「东方：…」、标点抖动时指纹相同
QString DedupLineKey(const QString &line, bool group)
{
    const QString body = group ? StripSpeakerPrefix(line) : line.trimmed();
    return MessageParser::CoreChars(body).toLower();
}

// 自己的长回复被气泡折行拆成多行后，单独一行可能只剩原句的一截（如“帮你留个心。”），
// 整句相似度不够；这里判断它是不是自己最近某条发言的开头/结尾或较长片段
bool LooksLikeOwnFragment(const QString &body, const QStringList &recentOwn, bool group)
{
    const QString content = group ? StripSpeakerPrefix(body) : body.trimmed();
    const QString core = MessageParser::CoreChars(content);
    if (core.size() < 4)
        return false;
    for (int i = 0; i < recentOwn.size(); ++i) {
        const QString sentCore = MessageParser::CoreChars(recentOwn.at(i));
        if (sentCore.size() < core.size())
            continue;
        // 气泡换行只会在开头/结尾截断；落在中间的片段要求更长才认，避免误杀对方的话
        if (sentCore.startsWith(core) || sentCore.endsWith(core))
            return true;
        if (core.size() >= 6 && sentCore.contains(core))
            return true;
    }
    return false;
}

// 字号比较用文字自身的字体高度，不用带上下留白的检测框高度
double RowFontHeight(const OcrRow &row)
{
    return row.textHeight > 0 ? row.textHeight : (row.y1 - row.y0);
}

// 会话列表的一行：同一基线上的名称、时间等文本
struct SessionRow
{
    QString name;
    double x0 = 0;
    double y0 = 0;
    double x1 = 0;
    double y1 = 0;
};

// 会话列表里群名是大字号，消息预览和时间是小字号。
// OCR 按“词”返回，小字词多，不能直接对词高取分位；先纵向聚成显示行，再看每行的最大字高。
// 行高会自动聚成“小字/大字”两簇，只保留大字那一簇。
QList<OcrRow> LargeFontRows(const QList<OcrRow> &rows, double *threshold = nullptr,
                            double englishFontFactor = 1.45)
{
    if (rows.isEmpty())
        return rows;
    QList<OcrRow> sorted = rows;
    std::sort(sorted.begin(), sorted.end(), [](const OcrRow &a, const OcrRow &b) {
        return (a.y0 + a.y1) < (b.y0 + b.y1);
    });
    QList<QList<OcrRow>> lines;
    QList<double> lineHeights;
    static const QRegularExpression cjkRe(QStringLiteral("[\\x{4e00}-\\x{9fff}]"));
    static const QRegularExpression latinRe(QStringLiteral("[A-Za-z]"));
    // 英文字符的实际笔画高度天然比同字号中文矮（小写字母只有中文的一半左右），
    // 纯英文会话名按中文字高换算，否则会被当成小字预览过滤掉
    const auto lineFontHeight = [englishFontFactor](const QList<OcrRow> &line,
                                                    const QRegularExpression &cjk,
                                                    const QRegularExpression &latin) {
        double height = 0;
        bool hasCjk = false;
        bool hasLatin = false;
        for (int i = 0; i < line.size(); ++i) {
            height = qMax(height, RowFontHeight(line.at(i)));
            if (cjk.match(line.at(i).text).hasMatch())
                hasCjk = true;
            if (latin.match(line.at(i).text).hasMatch())
                hasLatin = true;
        }
        if (!hasCjk && hasLatin)
            height *= englishFontFactor;
        return height;
    };
    int index = 0;
    while (index < sorted.size()) {
        const OcrRow &first = sorted.at(index);
        const double center = (first.y0 + first.y1) / 2.0;
        const double tol = qMax(2.0, (first.y1 - first.y0) * 0.6);
        QList<OcrRow> line;
        line.append(first);
        ++index;
        while (index < sorted.size()) {
            const OcrRow &next = sorted.at(index);
            if (qAbs((next.y0 + next.y1) / 2.0 - center) > tol)
                break;
            line.append(next);
            ++index;
        }
        lines.append(line);
        lineHeights.append(lineFontHeight(line, cjkRe, latinRe));
    }

    // 把行高聚成两簇：小字（预览/时间）和大字（会话名称）。
    // 用分位数初始化中心，避免单个异常高/低行把整簇中心拉偏导致名称被误删
    std::sort(lineHeights.begin(), lineHeights.end());
    const int lastHeight = qMax(0, int(lineHeights.size()) - 1);
    double lo = lineHeights.at(qBound(0, int(lineHeights.size() / 4), lastHeight));
    double hi = lineHeights.at(qBound(0, int(lineHeights.size() * 3 / 4), lastHeight));
    if (hi - lo < 0.5) {
        lo = lineHeights.first();
        hi = lineHeights.last();
    }
    int bigCount = 0;
    for (int iter = 0; iter < 10; ++iter) {
        double sumLo = 0;
        double sumHi = 0;
        int nLo = 0;
        int nHi = 0;
        for (int i = 0; i < lineHeights.size(); ++i) {
            const double h = lineHeights.at(i);
            if (qAbs(h - lo) <= qAbs(h - hi)) {
                sumLo += h;
                ++nLo;
            } else {
                sumHi += h;
                ++nHi;
            }
        }
        if (nLo == 0 || nHi == 0)
            break;
        bigCount = nHi;
        const double nextLo = sumLo / nLo;
        const double nextHi = sumHi / nHi;
        if (qAbs(nextLo - lo) < 0.05 && qAbs(nextHi - hi) < 0.05)
            break;
        lo = nextLo;
        hi = nextHi;
    }
    // 会话名称字号应明显大于预览文字（至少大一成以上）；
    // 差距不明显说明只是同一字体的 OCR 行高波动，不做过滤
    if (lo <= 0 || hi < lo * 1.10)
        return rows;
    if (bigCount < 2 && lineHeights.size() >= 6)
        return rows;

    // 阈值偏向小字一侧，避免把字号略小的群名（英文名、数字名）误删
    const double minHeight = lo + (hi - lo) * 0.35;
    if (threshold)
        *threshold = minHeight;
    QList<OcrRow> out;
    out.reserve(rows.size());
    for (int l = 0; l < lines.size(); ++l) {
        const QList<OcrRow> &line = lines.at(l);
        const double height = lineFontHeight(line, cjkRe, latinRe);
        // 整行保留：群名里夹着数字/英文时也不会被拆掉
        if (height < minHeight)
            continue;
        for (int r = 0; r < line.size(); ++r)
            out.append(line.at(r));
    }
    return out;
}

QList<SessionRow> GroupSessionRows(const QList<OcrRow> &rows)
{
    QList<OcrRow> sorted = rows;
    std::sort(sorted.begin(), sorted.end(), MessageParser::RowLess);

    QList<SessionRow> out;
    int index = 0;
    while (index < sorted.size()) {
        const OcrRow &first = sorted.at(index);
        const double center = (first.y0 + first.y1) / 2.0;
        const double height = qMax(1.0, first.y1 - first.y0);
        OcrRow best = first;
        SessionRow row;
        row.x0 = first.x0;
        row.y0 = first.y0;
        row.x1 = first.x1;
        row.y1 = first.y1;
        ++index;
        while (index < sorted.size()) {
            const OcrRow &next = sorted.at(index);
            const double nextCenter = (next.y0 + next.y1) / 2.0;
            if (qAbs(nextCenter - center) > height * 0.6)
                break;
            if (next.x0 < best.x0)
                best = next;
            row.x0 = qMin(row.x0, next.x0);
            row.y0 = qMin(row.y0, next.y0);
            row.x1 = qMax(row.x1, next.x1);
            row.y1 = qMax(row.y1, next.y1);
            ++index;
        }
        row.name = best.text.simplified().trimmed();
        out.append(row);
    }
    return out;
}

QStringList SessionNames(const QList<OcrRow> &rows)
{
    const QList<SessionRow> grouped = GroupSessionRows(rows);
    QStringList names;
    for (int i = 0; i < grouped.size(); ++i) {
        const QString name = grouped.at(i).name;
        if (LooksLikeMeta(name))
            continue;
        if (!names.contains(name))
            names.append(name);
    }
    return names;
}

// 行内是否有微信的未读红点（跳过最左侧头像区，避免红色头像误判）
bool HasUnreadBadge(const QImage &shot, const SessionRow &row)
{
    if (shot.isNull() || shot.width() < 16 || shot.height() < 2)
        return false;
    const int rowH = qMax(2, int(row.y1 - row.y0));
    const int top = qBound(0, int(row.y0 - rowH * 0.9), shot.height() - 1);
    const int bottom = qBound(0, int(row.y1 + rowH * 0.9), shot.height() - 1);
    const int left = qBound(0, int(shot.width() * 0.08), shot.width() - 1);
    int red = 0;
    for (int y = top; y <= bottom; y += 2) {
        const QRgb *line = reinterpret_cast<const QRgb *>(shot.constScanLine(y));
        for (int x = left; x < shot.width(); x += 2) {
            const QRgb pixel = line[x];
            if (qRed(pixel) >= 180 && qGreen(pixel) <= 110 && qBlue(pixel) <= 110)
                ++red;
        }
    }
    return red >= 5;
}

// 未读角标上的数字会被识别成独立的一小段文本，如“7”
bool HasUnreadNumber(const QList<OcrRow> &rows, const SessionRow &row)
{
    static const QRegularExpression digits(QStringLiteral("^\\d{1,2}$"));
    const double height = qMax(2.0, row.y1 - row.y0);
    const double top = row.y0 - height * 0.9;
    const double bottom = row.y1 + height * 0.9;
    for (int i = 0; i < rows.size(); ++i) {
        const OcrRow &item = rows.at(i);
        const double center = (item.y0 + item.y1) / 2.0;
        if (center < top || center > bottom)
            continue;
        if (digits.match(item.text.trimmed()).hasMatch())
            return true;
    }
    return false;
}
}

BridgeCore::BridgeCore(QObject *parent)
    : QObject(parent)
    , m_watchTimer(nullptr)
    , m_running(false)
    , m_interval(1.5)
    , m_layoutMtime(0)
    , m_idleSince(0)
{
}

BridgeCore::~BridgeCore()
{
}

void BridgeCore::EmitLog(const QString &line)
{
    emit LogLine(line);
    // 高频日志先进内存缓冲，Tick 周期统一落盘，避免每条日志都在全局锁里写一次磁盘
    m_logBuffer.append(line);
    if (m_logBuffer.size() >= 64)
        FlushLogBuffer();
}

// 把缓冲的日志一次性追加到文件，并沿用原有的尺寸轮转检查
void BridgeCore::FlushLogBuffer()
{
    if (m_logBuffer.isEmpty())
        return;
    const QStringList batch = m_logBuffer;
    m_logBuffer.clear();
    const QString path = AppPaths::Log();
    Storage::AppendText(path, batch.join(QLatin1Char('\n')) + QLatin1Char('\n'));
    m_logWrites += batch.size();
    if (m_logWrites % qMax(1, m_adv.rotateCheckLines) == 0
        && QFileInfo(path).size() > m_adv.logMaxBytes) {
        const QString backup = path + QStringLiteral(".1");
        QFile::remove(backup);
        QFile::rename(path, backup);
    }
}

// 配置按修改时间缓存：文件没变就不重复读盘解析
Config &BridgeCore::CachedConfig()
{
    const qint64 stamp = FileStamp(AppPaths::Config());
    if (stamp != m_cfgMtime) {
        m_cfgMtime = stamp;
        m_cachedCfg = Config::Load(AppPaths::Config());
        // 窗口标题/进程可能改了，缓存的句柄作废
        m_hwnd = 0;
    }
    return m_cachedCfg;
}

// 跳过的原因每 10 秒最多记一次，避免刷屏
void BridgeCore::EmitSkipLog(const QString &line)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - m_lastWindowDiag < qMax(1000, m_adv.diagLogMs))
        return;
    m_lastWindowDiag = now;
    EmitLog(line);
}

void BridgeCore::ApplyParserTuning()
{
    MessageParser::Tuning tuning;
    tuning.echoSimilarity = qBound(10, m_adv.echoSimilarityPercent, 100) / 100.0;
    tuning.leftEdge = qBound(0, m_adv.leftEdgePercent, 40) / 100.0;
    tuning.rightEdge = qBound(0, m_adv.rightEdgePercent, 40) / 100.0;
    tuning.rowMin = qBound(10, m_adv.rowMinPercent, 90) / 100.0;
    tuning.rowMax = qBound(20, m_adv.rowMaxPercent, 100) / 100.0;
    tuning.nicknameMaxRatio = qBound(80, m_adv.nicknameMaxPercent, 100) / 100.0;
    tuning.nicknameGapFactor = qBound(50, m_adv.nicknameGapPercent, 300) / 100.0;
    tuning.nicknameBelowRatio = qBound(100, m_adv.nicknameBelowPercent, 150) / 100.0;
    MessageParser::SetTuning(tuning);
}

void BridgeCore::Start(double interval)
{
    if (m_running) {
        EmitLog(QStringLiteral("[watch] 监控已在运行"));
        return;
    }
    m_config = CachedConfig();
    // 内部调参项只在启动监控时读取一次，改配置文件后重启生效
    m_adv = m_config.advanced;
    // OCR 判定参数同样在启动时注入
    ApplyParserTuning();
    m_layout = ScreenLayout::Load(AppPaths::Layout());
    m_layoutMtime = FileStamp(AppPaths::Layout());
    LoadState();
    m_abort.store(false);
    m_ocr.RequestAbort(false);
    m_chatGroup = false;
    m_titleTrusted = false;
    m_pendingLines.clear();
    m_pendingBatches.clear();
    m_pendingSince = 0;
    m_retryAt = 0;
    m_retryCount = 0;
    m_pendingIntroChat.clear();
    m_introTriedChat.clear();
    m_introTriedAt = 0;
    m_introInFlight = false;
    m_introInFlightAt = 0;
    m_inputEmpty = QImage();
    // 统计与缓存重新开始，保证界面拿到首轮结果
    m_statsUnreplied = -1;
    m_statsOutstanding = -1;
    m_statsChange.clear();
    m_hwnd = 0;
    m_hwndAt = 0;
    // 启动后强制读一次：state.json 里的旧哈希会让首轮直接跳过，导致“启动后没反应”
    m_lastHash.clear();
    m_headHash.clear();
    m_baselinePending = true;
    m_startupBaseline = true;
    m_baselineEmptyCount = 0;
    m_interval = (interval > 0.2) ? interval : m_config.interval;
    EmitLog(QStringLiteral("[cfg] 自动回复%1，白名单 %2 个，接口 %3")
                .arg(m_config.modelEnabled ? QStringLiteral("开启") : QStringLiteral("关闭"))
                .arg(m_config.allowedChats.size())
                .arg(m_config.apiBase));

    QString error;
    if (!m_ocr.Init(&error)) {
        EmitLog(QStringLiteral("[ocr-err] ") + error);
    } else {
        EmitLog(QStringLiteral("[ocr] 引擎：") + m_ocr.EngineName());
        if (!m_ocr.LastNotice().isEmpty())
            EmitLog(QStringLiteral("[ocr] ") + m_ocr.LastNotice());
    }

    if (!m_watchTimer) {
        m_watchTimer = new QTimer(this);
        m_watchTimer->setSingleShot(true);
        connect(m_watchTimer, &QTimer::timeout, this, &BridgeCore::Tick, Qt::DirectConnection);
    }

    // 未读扫描单独跑：不受消息识别的间隔和空闲降频影响
    if (!m_scanTimer) {
        m_scanTimer = new QTimer(this);
        connect(m_scanTimer, &QTimer::timeout, this, &BridgeCore::MaybeSwitchToUnread,
                Qt::DirectConnection);
    }
    m_scanTimer->setInterval(qMax(200, m_adv.scanIntervalMs));
    m_lastListHash.clear();
    m_lastScanUnread = 0;
    m_lastListScan = 0;
    m_scanTimer->start();

    // 待发回复：只有你停下手上的操作才真正发送
    if (!m_outboxTimer) {
        m_outboxTimer = new QTimer(this);
        connect(m_outboxTimer, &QTimer::timeout, this, &BridgeCore::FlushOutbox,
                Qt::DirectConnection);
    }
    m_outboxTimer->setInterval(qMax(100, m_config.sendTickMs));
    m_outboxTimer->start();

    // 记忆巡检：低频整理长期没动过的会话，避免冷会话的记忆一直不压缩
    if (!m_patrolTimer) {
        m_patrolTimer = new QTimer(this);
        connect(m_patrolTimer, &QTimer::timeout, this, &BridgeCore::PatrolIdleMemory,
                Qt::DirectConnection);
    }
    m_patrolRequested.clear();
    if (m_config.memoryEnabled) {
        const int patrolMinutes = qBound(5, m_adv.compactPatrolMinutes, 24 * 60);
        m_patrolTimer->setInterval(patrolMinutes * 60 * 1000);
        m_patrolTimer->start();
    } else {
        m_patrolTimer->stop();
    }

    m_running = true;
    m_outstanding = 0;
    m_outstandingSince = 0;
    m_lastListScan = QDateTime::currentMSecsSinceEpoch();
    m_idleSince = QDateTime::currentMSecsSinceEpoch();
    EmitLog(QStringLiteral("[watch] 间隔 %1 秒").arg(m_interval, 0, 'f', 1));
    emit RunningChanged(true);
    m_watchTimer->start(0);
}

void BridgeCore::Stop()
{
    // 中止标志只服务于“让当前 Tick 尽快退出”；Stop 处理完就复位，
    // 否则停止监控后执行自检会被误判为已取消
    m_abort.store(false);
    m_ocr.RequestAbort(false);
    if (!m_running)
        return;
    m_running = false;
    if (m_watchTimer)
        m_watchTimer->stop();
    if (m_scanTimer)
        m_scanTimer->stop();
    if (m_outboxTimer) {
        m_outboxTimer->stop();
        m_outbox.clear();
    }
    if (m_patrolTimer)
        m_patrolTimer->stop();
    FlushLogBuffer();
    m_outstanding = 0;
    m_outstandingSince = 0;
    // 停止前把当前会话没回的消息记下来，下次进入时补回（必须是带角色的格式化视图）
    RememberUnreplied(m_chat, m_lastView);
    SaveState(m_view);
    EmitLog(QStringLiteral("[stop] 监控已停止"));
    emit RunningChanged(false);
}

void BridgeCore::RequestAbort()
{
    m_abort.store(true);
    m_ocr.RequestAbort();
}

bool BridgeCore::Pause(int ms)
{
    int left = qMax(0, ms);
    while (left > 0) {
        if (m_abort.load())
            return false;
        const int step = qMin(left, 50);
        QThread::msleep(step);
        left -= step;
    }
    return !m_abort.load();
}

void BridgeCore::ScheduleNext(bool skipped)
{
    if (!m_running)
        return;
    int delay = int(m_interval * 1000.0);
    // 开启自动回复时不做空闲降频，否则别的会话来消息也要等好几秒才轮询到
    if (!CachedConfig().modelEnabled) {
        const qint64 idle = QDateTime::currentMSecsSinceEpoch() - m_idleSince;
        if (idle > qint64(m_config.idleDeepSeconds) * 1000)
            delay *= qMax(1, m_config.idleDeepFactor);
        else if (idle > qint64(m_config.idleSlowSeconds) * 1000)
            delay *= qMax(1, m_config.idleSlowFactor);
    }
    if (skipped)
        delay = qMin(delay, 1000);
    if (delay < 200)
        delay = 200;
    if (m_watchTimer)
        m_watchTimer->start(delay);
}

void BridgeCore::ReloadLayoutIfNeeded()
{
    const qint64 stamp = FileStamp(AppPaths::Layout());
    if (stamp == 0 || stamp == m_layoutMtime)
        return;
    m_layoutMtime = stamp;
    m_layout = ScreenLayout::Load(AppPaths::Layout());
}

void BridgeCore::LoadState()
{
    m_state = Storage::LoadObject(AppPaths::State());
    m_state.remove(QStringLiteral("rules"));
    m_state.remove(QStringLiteral("last_auto"));
    // 旧版本遗留的字段，读入后不再使用，顺手清理
    m_state.remove(QStringLiteral("seen"));
    m_state.remove(QStringLiteral("chat_texts"));
    m_lastHash = m_state.value(QStringLiteral("hash")).toString();
    m_lastText = m_state.value(QStringLiteral("text")).toString();
    m_headHash = m_state.value(QStringLiteral("head_hash")).toString();
    m_chat = m_state.value(QStringLiteral("chat")).toString();
    m_view = m_state.value(QStringLiteral("view")).toString();
    m_lastChange = m_state.value(QStringLiteral("last_change")).toString();

    m_recentSent.clear();

    m_pendingReplies.clear();
    m_pendingRepliesAt.clear();
    const qint64 restoredAt = QDateTime::currentMSecsSinceEpoch();
    const QJsonObject pending = m_state.value(QStringLiteral("pending_replies")).toObject();
    for (auto it = pending.begin(); it != pending.end(); ++it) {
        QStringList list;
        const QJsonArray arr = it.value().toArray();
        for (int i = 0; i < arr.size(); ++i) {
            const QString line = arr.at(i).toString().trimmed();
            if (!line.isEmpty())
                list.append(line);
        }
        if (!list.isEmpty()) {
            m_pendingReplies.insert(it.key(), list);
            m_pendingRepliesAt.insert(it.key(), restoredAt);
        }
    }

    m_unreplied = m_view.isEmpty() ? 0 : CountUnreplied(m_view);
}

void BridgeCore::SaveState(const QString &view)
{
    if (!view.isEmpty())
        m_view = view;
    m_state.insert(QStringLiteral("hash"), m_lastHash);
    m_state.insert(QStringLiteral("text"), m_lastText.right(1500));
    m_state.insert(QStringLiteral("head_hash"), m_headHash);
    m_state.insert(QStringLiteral("chat"), m_chat);
    m_state.insert(QStringLiteral("last_change"), m_lastChange);
    m_state.insert(QStringLiteral("view"), m_view);
    QJsonObject pendingReplies;
    for (auto it = m_pendingReplies.begin(); it != m_pendingReplies.end(); ++it) {
        QJsonArray arr;
        for (int i = 0; i < it.value().size(); ++i)
            arr.append(it.value().at(i));
        pendingReplies.insert(it.key(), arr);
    }
    m_state.insert(QStringLiteral("pending_replies"), pendingReplies);
    Storage::SaveObject(AppPaths::State(), m_state);
}

void BridgeCore::EmitStats()
{
    // 待回复 = 界面上还没回的消息条数，而不是模型在途请求数，
    // 否则消息被跳过滤掉时界面会一直显示 0
    // 值没变就不发信号，省掉界面的无意义刷新
    if (m_statsUnreplied == m_unreplied && m_statsOutstanding == m_outstanding
        && m_statsChange == m_lastChange)
        return;
    m_statsUnreplied = m_unreplied;
    m_statsOutstanding = m_outstanding;
    m_statsChange = m_lastChange;
    emit StatsChanged(m_unreplied, m_outstanding, m_lastChange);
}

// 窗口句柄缓存：5 秒内且句柄仍有效就直接复用，避免每次都走 EnumWindows
WId BridgeCore::CachedWechatWindow()
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (m_hwnd && now - m_hwndAt < m_adv.hwndCacheMs && WinUtil::IsWindowAlive(m_hwnd))
        return m_hwnd;
    m_hwnd = WinUtil::FindWindowByTitle(m_config.windowTitle, m_config.windowProcesses);
    m_hwndAt = now;
    return m_hwnd;
}

int BridgeCore::CountUnreplied(const QString &view)
{
    return TrailingUnreplied(view).size();
}

// 旧版布局可能把标题栏也包含在消息区里：先剔除与标题区重叠的 OCR 行，
// 避免解析器把“消息区第一行”当成标题吞掉。
static void DropRowsInOverlap(QList<OcrRow> *rows, const WinRect &msg, const WinRect &head)
{
    if (!rows || rows->isEmpty())
        return;
    const int left = qMax(msg.x, head.x);
    const int top = qMax(msg.y, head.y);
    const int right = qMin(msg.x + msg.w, head.x + head.w);
    const int bottom = qMin(msg.y + msg.h, head.y + head.h);
    if (right <= left || bottom <= top)
        return;
    const double l = left - msg.x;
    const double t = top - msg.y;
    const double r = right - msg.x;
    const double b = bottom - msg.y;
    for (int i = rows->size() - 1; i >= 0; --i) {
        const OcrRow &row = rows->at(i);
        const double cx = (row.x0 + row.x1) * 0.5;
        const double cy = (row.y0 + row.y1) * 0.5;
        if (cx >= l && cx <= r && cy >= t && cy <= b)
            rows->removeAt(i);
    }
}

QStringList BridgeCore::TrailingUnreplied(const QString &view)
{
    QStringList out;
    // 这里只按格式化后的“我：/对方：/昵称：”判断归属，不再用已发送文本做回声打断，
    // 否则对方说出和自己近期回复相同的话会把前面真正待回的消息一起跳过
    const QStringList owners = OwnerNames();
    const QStringList lines = view.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (int i = lines.size() - 1; i >= 0; --i) {
        const QString line = lines.at(i).trimmed();
        if (line.isEmpty())
            continue;
        // 最后一条是自己发的，说明已经回过
        if (line.startsWith(QStringLiteral("我：")))
            break;
        if (LooksLikeMeta(line))
            continue;
        // 群里以“主人名：”开头的行是我自己发的，说明已经回过，不用再回
        bool ownLine = false;
        for (int j = 0; j < owners.size(); ++j) {
            const QString name = owners.at(j).trimmed();
            if (name.size() < 2)
                continue;
            if (line.startsWith(name + QChar(0xFF1A)) || line.startsWith(name + QLatin1Char(':'))) {
                ownLine = true;
                break;
            }
        }
        if (ownLine)
            break;
        // 引用我的发言产生的气泡，不算待回复
        if (StripQuotedSelf(line, owners).isEmpty())
            continue;
        out.prepend(line);
    }
    return out;
}

// 格式化视图行转交给模型的文本：单人聊天去掉“对方：”前缀，
// 群聊保留“昵称：/对方：”前缀，让模型知道每句话是谁说的
QString BridgeCore::ViewLineBody(const QString &line) const
{
    QString body = line.trimmed();
    if (m_chatGroup)
        return body;
    const int colon = body.indexOf(QChar(0xFF1A));
    if (colon > 0 && colon <= 24)
        body = body.mid(colon + 1).trimmed();
    return body;
}

// 新派发的消息加入待回复状态；只有回复成功或被判定无需回复时才清空
void BridgeCore::AddPendingLines(const QStringList &lines)
{
    if (lines.isEmpty())
        return;
    m_pendingLines.append(lines);
    m_pendingBatches.append(lines);
    if (m_pendingSince == 0)
        m_pendingSince = QDateTime::currentMSecsSinceEpoch();
    m_retryAt = 0;
    m_retryCount = 0;
    m_unreplied = m_pendingLines.size();
}

// 当前这批待回消息已经有结论（已发送 / 模型忽略 / 未开启自动发送）
void BridgeCore::ClearPendingReplies()
{
    m_pendingLines.clear();
    m_pendingBatches.clear();
    m_pendingSince = 0;
    m_retryAt = 0;
    m_retryCount = 0;
    m_unreplied = 0;
}

// 一条回复只对应它当初消费的那几批消息；后来才到达的新消息继续保留待回复
void BridgeCore::ConsumePendingBatches(const QString &chat, int batches)
{
    if (batches <= 0 || m_pendingBatches.isEmpty())
        return;
    // 批次只记录当前会话；别的会话的回复不能清掉当前会话的待回复
    if (MessageParser::ChatKey(chat) != MessageParser::ChatKey(m_chat))
        return;
    for (int i = 0; i < batches && !m_pendingBatches.isEmpty(); ++i)
        m_pendingBatches.removeFirst();
    m_pendingLines.clear();
    for (int i = 0; i < m_pendingBatches.size(); ++i)
        m_pendingLines.append(m_pendingBatches.at(i));
    if (m_pendingBatches.isEmpty()) {
        m_pendingSince = 0;
        m_retryAt = 0;
        m_retryCount = 0;
    }
    m_unreplied = m_pendingLines.size();
}

// 还有没回的消息、但没有在途请求时，隔一段时间重新交给模型一次
void BridgeCore::MaybeRetryUnreplied()
{
    if (!m_running || m_outstanding > 0 || !m_outbox.isEmpty() || m_pendingLines.isEmpty())
        return;
    // 标题不可靠时先不重试，等 Tick 重新识别标题后再处理
    if (!m_titleTrusted)
        return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    // 刚发过回复，先等界面把新气泡渲染出来，避免把同一条消息重复回一遍
    const qint64 lastSent = m_recentSent.isEmpty() ? 0 : m_recentSent.last().first;
    if (lastSent > 0 && now - lastSent < m_adv.echoGuardMs)
        return;
    // 内容稳定后才补发；多次重试逐步拉长间隔，但不会彻底放弃，
    // 保证界面上显示“待回复”时一定会继续尝试
    qint64 waitMs = m_adv.retryBaseMs;
    if (m_retryCount > 0)
        waitMs = qMin<qint64>(m_adv.retryMaxMs, qint64(m_adv.retryBaseMs) * m_retryCount * m_retryCount);
    const qint64 lastTry = m_retryAt > 0 ? m_retryAt : m_pendingSince;
    if (now - lastTry < waitMs)
        return;
    if (!CachedConfig().modelEnabled)
        return;
    if (!ChatAllowed(m_chat))
        return;
    // 连续重试仍得不到回复（例如模型一直 wait 或返回空）时结束本轮待回复，
    // 避免无限消耗请求；有新消息到达时 AddPendingLines 会重新开始计数
    if (m_retryCount >= qMax(1, m_adv.maxReplyRetries)) {
        EmitLog(QStringLiteral("[retry] 连续多次没有得到回复，放弃本轮待回复"));
        ClearPendingReplies();
        EmitStats();
        return;
    }
    // 复用统一的视图行归一化，重试时也会正确剥离/保留前缀，且不会重复写 transcript
    QStringList bodies;
    for (int i = 0; i < m_pendingLines.size(); ++i) {
        const QString body = ViewLineBody(m_pendingLines.at(i));
        if (!MessageParser::CoreChars(body).isEmpty())
            bodies.append(body);
    }
    if (bodies.isEmpty())
        return;
    m_retryAt = now;
    ++m_retryCount;
    EmitLog(QStringLiteral("[retry] 仍有 %1 条消息没回复，重新交给模型").arg(bodies.size()));
    const QStringList payloads = GroupMessagesForModel(bodies);
    // 重试会把当前所有待回消息合并成一批重新请求，批次记录也合并成一批对应
    if (!m_pendingBatches.isEmpty())
        m_pendingBatches = QList<QStringList>() << m_pendingLines;
    for (int i = 0; i < payloads.size(); ++i)
        DispatchMessage(payloads.at(i), true);
}

bool BridgeCore::ChatAllowed(const QString &chat)
{
    // 白名单改动无需重启监控
    const QStringList allowed = CachedConfig().allowedChats;
    return MessageParser::ChatMatches(chat, allowed);
}

// 所有发送路径唯一的放行判断：白名单是最高优先级限制
bool BridgeCore::CanSend(const QString &chat)
{
    const QString name = chat.trimmed();
    if (name.isEmpty())
        return false;
    if (!ChatAllowed(name)) {
        EmitLog(QStringLiteral("[block] 白名单拦截：%1").arg(name));
        emit Notice(QStringLiteral("不在白名单 · %1").arg(name));
        return false;
    }
    if (!m_running) {
        EmitLog(QStringLiteral("[block] 监控未运行，不发送"));
        return false;
    }
    return true;
}

// 离开会话前把屏幕上没回的消息存起来
void BridgeCore::RememberUnreplied(const QString &chat, const QString &view)
{
    if (chat.isEmpty())
        return;
    QStringList pending = view.isEmpty() ? QStringList() : TrailingUnreplied(view);
    // 显式待回复状态里可能包含已滚出当前画面的消息，离开会话前同样要保存
    if (!m_pendingLines.isEmpty())
        pending += m_pendingLines;
    if (pending.isEmpty())
        return;
    const QString key = ChatStoreKey(chat);
    QStringList &stored = m_pendingReplies[key];
    for (int i = 0; i < pending.size(); ++i) {
        const QString line = pending.at(i).trimmed();
        if (!line.isEmpty() && !stored.contains(line))
            stored.append(line);
    }
    m_pendingRepliesAt[key] = QDateTime::currentMSecsSinceEpoch();
    // 每个会话最多记 10 条，最多记 20 个会话，避免无限增长
    while (stored.size() > qMax(1, m_adv.pendingMaxPerChat))
        stored.removeFirst();
    const int maxChats = qMax(1, m_adv.pendingMaxChats);
    while (m_pendingReplies.size() > maxChats) {
        QString oldestKey;
        qint64 oldestAt = 0;
        for (auto it = m_pendingRepliesAt.constBegin(); it != m_pendingRepliesAt.constEnd(); ++it) {
            if (!m_pendingReplies.contains(it.key()))
                continue;
            if (oldestKey.isEmpty() || it.value() < oldestAt) {
                oldestKey = it.key();
                oldestAt = it.value();
            }
        }
        if (oldestKey.isEmpty())
            break;
        m_pendingReplies.remove(oldestKey);
        m_pendingRepliesAt.remove(oldestKey);
    }
    EmitLog(QStringLiteral("[queue] 离开「%1」时还有 %2 条没回，已记下").arg(chat).arg(stored.size()));
}

// 回到会话时补回离开期间没来得及回的消息（还在屏幕上的交给正常差分，不重复回）
void BridgeCore::ReplayPendingReplies(const QString &view)
{
    if (!m_running || m_chat.isEmpty())
        return;
    const QString key = ChatStoreKey(m_chat);
    if (!m_pendingReplies.contains(key))
        return;
    if (!CachedConfig().modelEnabled) {
        EmitLog(QStringLiteral("[queue] 自动回复已关闭，「%1」的待回消息保留").arg(m_chat));
        return;
    }
    // 该会话已有生成好的回复在排队，先等它发出去，不再重复派发离开期间记下的消息
    for (int i = 0; i < m_outbox.size(); ++i) {
        const Outgoing &queued = m_outbox.at(i);
        if (!queued.directive && queued.consumed > 0
            && MessageParser::ChatKey(queued.chat) == MessageParser::ChatKey(m_chat))
            return;
    }
    if (!ChatAllowed(m_chat)) {
        EmitLog(QStringLiteral("[queue] 会话不在白名单，丢弃「%1」的待回消息").arg(m_chat));
        m_pendingReplies.remove(key);
        m_pendingRepliesAt.remove(key);
        return;
    }
    // 标题不可靠时先保留，下一轮重新识别标题后再补发
    if (!m_titleTrusted) {
        EmitLog(QStringLiteral("[queue] 会话标题未识别，「%1」的待回消息保留").arg(m_chat));
        return;
    }
    static const QRegularExpression spaces(QStringLiteral("\\s+"));
    QString squeezedView = view;
    squeezedView.remove(spaces);

    const QStringList lost = m_pendingReplies.take(key);
    m_pendingRepliesAt.remove(key);
    QStringList bodies;
    for (int i = 0; i < lost.size(); ++i) {
        const QString line = lost.at(i);
        // 图片/语音留下的「昵称：」没有正文，补发时同样跳过
        if (!LineHasText(line))
            continue;
        // 和正常派发同一套归一化：群聊保留昵称，单人去“对方：”前缀
        const QString body = ViewLineBody(line);
        QString squeezed = body;
        squeezed.remove(spaces);
        // 还挂在屏幕上，正常差分这一轮会处理
        if (!squeezed.isEmpty() && squeezedView.contains(squeezed))
            continue;
        bodies.append(body);
    }
    if (bodies.isEmpty())
        return;
    EmitLog(QStringLiteral("[queue] 补回「%1」离开期间没回的 %2 条消息")
                .arg(m_chat)
                .arg(bodies.size()));
    QStringList replayPending;
    for (int i = 0; i < bodies.size(); ++i)
        replayPending.append(m_chatGroup ? bodies.at(i) : QStringLiteral("对方：") + bodies.at(i));
    AddPendingLines(replayPending);
    ++m_outstanding;
    if (m_outstandingSince == 0)
        m_outstandingSince = QDateTime::currentMSecsSinceEpoch();
    emit MessageForModel(m_chat, bodies.join(QLatin1Char('\n')), !m_chatGroup);
    EmitStats();
}

QString BridgeCore::ChatStoreKey(const QString &chat)
{
    const QStringList allowed = CachedConfig().allowedChats;
    return MessageParser::ChatKey(MessageParser::CanonicalChat(chat, allowed));
}

// 你最近动过键鼠就算“在忙”，这时不抢鼠标键盘
bool BridgeCore::UserBusy()
{
    const int idleMs = CachedConfig().userIdleMs;
    if (idleMs <= 0)
        return false;
    // 键鼠按键正在按下时也算在操作（GetLastInputInfo 可能要到松开后才刷新）
    if (WinUtil::MouseButtonDown() || WinUtil::KeyboardKeyDown())
        return true;
    return WinUtil::IdleMs() < idleMs;
}

void BridgeCore::QueueReply(const QString &chat, const QString &text, int consumed)
{
    // 同一会话的同一条内容只排一次，避免模型重复生成时刷屏
    for (int i = 0; i < m_outbox.size(); ++i) {
        if (m_outbox.at(i).chat == chat && m_outbox.at(i).text == text) {
            EmitLog(QStringLiteral("[queue] 相同回复已在队列中，忽略重复项"));
            if (consumed > 0)
                emit ReplyOutcome(chat, text, false);
            return;
        }
    }
    Outgoing item;
    item.chat = chat;
    item.text = text;
    item.consumed = consumed;
    item.since = QDateTime::currentMSecsSinceEpoch();
    m_outbox.append(item);
    EmitLog(QStringLiteral("[queue] 回复已排队（待发 %1 条）").arg(m_outbox.size()));
    // 如果你正好空闲，马上就走一次，不用等定时器
    FlushOutbox();
}

void BridgeCore::ClearLog()
{
    m_logBuffer.clear();
    m_logWrites = 0;
    Storage::WriteText(AppPaths::Log(), QString());
}

// 按顺序把待发回复发出去：每次只发一条，发完等下个周期，避免连续抢键鼠
void BridgeCore::FlushOutbox()
{
    if (!m_running)
        return;
    // 自动回复关闭时，丢弃尚未发送的普通排队回复（主人明确传话不受影响），
    // 并清掉因模型线程停止而残留的在途计数
    if (!CachedConfig().modelEnabled) {
        if (m_outstanding > 0) {
            m_outstanding = 0;
            m_outstandingSince = 0;
            EmitStats();
        }
        bool removed = false;
        for (int i = m_outbox.size() - 1; i >= 0; --i) {
            const Outgoing &queued = m_outbox.at(i);
            if (queued.directive)
                continue;
            if (queued.consumed == 0)
                m_introInFlight = false;
            else
                emit ReplyOutcome(queued.chat, queued.text, false);
            m_outbox.removeAt(i);
            removed = true;
        }
        if (removed)
            EmitLog(QStringLiteral("[queue] 自动回复已关闭，取消未发送的排队回复"));
        // 关闭自动回复后原来的待回复消息不会再自动处理，清掉计数和显式待回状态，
        // 避免界面一直挂着待回复、重新开启后又把已取消的旧消息重新交给模型
        if (!m_pendingLines.isEmpty() || m_unreplied != 0) {
            ClearPendingReplies();
            EmitStats();
            EmitLog(QStringLiteral("[queue] 自动回复已关闭，清空待回复消息"));
        }
        if (!m_pendingReplies.isEmpty()) {
            m_pendingReplies.clear();
            m_pendingRepliesAt.clear();
            EmitLog(QStringLiteral("[queue] 自动回复已关闭，清空离开会话期间保存的待回消息"));
        }
    }
    if (m_outbox.isEmpty()) {
        m_outboxRetryAt = 0;
        return;
    }
    if (UserBusy())
        return;

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (m_outboxRetryAt > 0 && now < m_outboxRetryAt)
        return;
    while (!m_outbox.isEmpty()) {
        const Outgoing item = m_outbox.first();
        // 自我介绍只发一次：排队期间已经发过就丢弃（传话不受此限制）
        if (!item.directive && item.consumed == 0
            && m_memory.IntroSent(item.chat)) {
            m_outbox.removeFirst();
            continue;
        }
        // 自动回复不设过期时间，等你停手后继续发送；传话超过时效才取消
        if (item.directive && now - item.since > qint64(m_adv.directiveExpireMs)) {
            EmitLog(QStringLiteral("[directive] 传话排队超时仍未切到「%1」，已取消")
                        .arg(item.chat));
            emit DirectiveFailed(item.chat, QStringLiteral("等待切到目标会话超时，已取消"));
            m_outbox.removeFirst();
            continue;
        }
        if (!CanSend(item.chat)) {
            if (item.consumed > 0)
                emit ReplyOutcome(item.chat, item.text, false);
            m_outbox.removeFirst();
            continue;
        }
        // 标题暂时不可信是临时状态，保留队列等下一轮重试，不能把生成好的回复丢掉
        if (!m_titleTrusted) {
            EmitSkipLog(QStringLiteral("[queue] 会话标题暂不可信，稍后重试发送"));
            m_outboxRetryAt = now + 1000;
            return;
        }
        if (!SameChat(item.chat)) {
            // 回复属于别的会话（例如生成期间用户手动切走了）：尝试从会话列表切回目标会话，
            // 否则这条回复会一直堵在队首，后续会话的回复也全部发不出去
            EmitSkipLog(QStringLiteral("[queue] 当前不在「%1」，尝试切回目标会话").arg(item.chat));
            if (TrySwitchToChat(item.chat)) {
                m_outboxRetryAt = 0;
                return;
            }
            // 核对失败至少间隔 1 秒再试，避免每 250ms 抓屏做一次列表/标题 OCR
            m_outboxRetryAt = QDateTime::currentMSecsSinceEpoch() + 1000;
            return;
        }
        // 排队期间用户可能已经开始在别的窗口打字，真正动手前再确认一次空闲
        if (UserBusy()) {
            EmitSkipLog(QStringLiteral("[queue] 你正在操作，稍后发送"));
            return;
        }
        if (!SendOne(item.text, QStringLiteral("模型"), false)) {
            // 发送失败（例如微信没在前台、输入框没响应）时不要每 400ms 重试，
            // 否则会反复清空并粘贴，输入框内容一直跳
            ++m_outbox.first().tries;
            if (m_outbox.first().tries >= qMax(1, m_adv.sendRetryLimit)) {
                if (item.directive) {
                    EmitLog(QStringLiteral("[queue] 「%1」连续发送失败，本轮放弃").arg(item.chat));
                    emit DirectiveFailed(item.chat, QStringLiteral("发送失败，已取消"));
                    m_outbox.removeFirst();
                    continue;
                }
                // 普通回复发送失败时不要丢弃后重新调用模型生成（会持续消耗 token），
                // 把原回复移到队尾延后重试，等界面恢复后直接发送这条已生成的回复
                Outgoing retry = m_outbox.takeFirst();
                retry.tries = 0;
                m_outbox.append(retry);
                EmitLog(QStringLiteral("[queue] 「%1」连续发送失败，已延后重试原回复").arg(item.chat));
                m_outboxRetryAt = QDateTime::currentMSecsSinceEpoch() + 10000;
                return;
            }
            return;
        }
        m_outbox.removeFirst();
        if (item.consumed > 0 && !item.directive) {
            // 只清掉这条回复实际消费的待回批次，后来才到达的新消息继续保留
            ConsumePendingBatches(item.chat, item.consumed);
            EmitStats();
            // 回复已经真正发出，离开期间记下的同会话待回消息也一并清掉，避免以后重复补回
            const QString key = ChatStoreKey(item.chat);
            m_pendingReplies.remove(key);
            m_pendingRepliesAt.remove(key);
            emit ReplyOutcome(item.chat, item.text, true);
        }
        if (item.directive) {
            EmitLog(QStringLiteral("[directive] 已传达至「%1」").arg(item.chat));
            return;
        }
        if (!item.directive && item.consumed == 0)
            m_memory.MarkIntroSent(m_chat);
        return;
    }
}

QStringList BridgeCore::RecentSentTexts()
{
    QStringList out;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const qint64 windowMs = qint64(qMax(1, m_config.echoMinutes)) * 60000;
    for (int i = 0; i < m_recentSent.size(); ++i) {
        if (now - m_recentSent.at(i).first <= windowMs)
            out.append(m_recentSent.at(i).second);
    }
    return out;
}

void BridgeCore::Tick()
{
    if (!m_running || m_abort.load())
        return;

    // 配置没改就复用缓存，改了立即生效，不用重启监控
    m_config = CachedConfig();
    m_memory.SetConfig(m_config);
    // 「启用长期记忆」可能在监控运行中被切换：同步启停空闲巡检定时器
    if (m_patrolTimer) {
        if (m_config.memoryEnabled && !m_patrolTimer->isActive()) {
            const int patrolMinutes = qBound(5, m_adv.compactPatrolMinutes, 24 * 60);
            m_patrolTimer->setInterval(patrolMinutes * 60 * 1000);
            m_patrolTimer->start();
        } else if (!m_config.memoryEnabled && m_patrolTimer->isActive()) {
            m_patrolTimer->stop();
        }
    }
    // 周期性把日志缓冲落盘，异常退出最多丢一个周期的日志
    FlushLogBuffer();
    if (m_outboxTimer && m_outboxTimer->interval() != qMax(100, m_config.sendTickMs))
        m_outboxTimer->setInterval(qMax(100, m_config.sendTickMs));

    bool skipped = false;
    const WId hwnd = CachedWechatWindow();
    if (!hwnd) {
        const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
        if (nowMs - m_lastWindowDiag > qMax(1000, m_adv.diagLogMs)) {
            m_lastWindowDiag = nowMs;
            EmitLog(QStringLiteral("[capture] 未找到微信窗口，标题需为“%1”，进程需为 %2")
                        .arg(m_config.windowTitle, m_config.windowProcesses.join(QLatin1Char(','))));
            const QStringList candidates = WinUtil::DescribeCandidates(m_config.windowTitle);
            if (candidates.isEmpty()) {
                EmitLog(QStringLiteral("[capture] 未发现标题或进程匹配的可见窗口"));
            } else {
                for (int i = 0; i < candidates.size(); ++i)
                    EmitLog(QStringLiteral("[capture] 候选窗口：") + candidates.at(i));
            }
        }
        skipped = true;
    } else {
        WinRect win;
        if (!WinUtil::WindowRectOf(hwnd, &win)) {
            skipped = true;
        } else if (WinUtil::IsMinimized(hwnd)) {
            EmitSkipLog(QStringLiteral("[SKIP] 微信窗口已最小化，跳过识别"));
            skipped = true;
        } else if (const double covered = WinUtil::CoveredRatio(hwnd);
                   covered > double(m_config.coveredPercent) / 100.0) {
            EmitSkipLog(QStringLiteral("[SKIP] 微信窗口被其他窗口遮挡 %1%，上限 %2%，请让微信露出来")
                            .arg(covered * 100.0, 0, 'f', 0)
                            .arg(m_config.coveredPercent));
            skipped = true;
        } else {
            ReloadLayoutIfNeeded();
            WinRect msg;
            WinRect head;
            QPoint box;
            LayoutRegions(win, m_layout, &msg, &head, &box);

            const QImage shot = WinUtil::GrabScreen(msg);
            const bool black = IsBlackFrame(shot);
            if (shot.isNull())
                EmitSkipLog(QStringLiteral("[SKIP] 消息区截图失败，请重新做一次区域识别"));
            else if (black)
                EmitSkipLog(QStringLiteral("[SKIP] 截图全黑（锁屏，或微信窗口被完全遮挡）"));
            if (shot.isNull() || black)
                skipped = true;
            const QString digest = black ? QString() : HashImage(shot);
            // 消息区画面没变时也要检查标题区：用户可能只是切换了会话，
            // 而新旧会话消息区截图恰好相同（例如两个空会话或内容一致）
            bool headChangedHint = false;
            if (!digest.isEmpty() && digest == m_lastHash) {
                const QString currentHeadDigest = HashImage(WinUtil::GrabScreen(head));
                headChangedHint = !currentHeadDigest.isEmpty() && currentHeadDigest != m_headHash;
            }
            if (!digest.isEmpty() && (digest != m_lastHash || headChangedHint)) {
                if (!Pause(qMax(0, m_config.confirmDelayMs)))
                    return;
                bool switched = false;
                const QImage confirmed = WinUtil::GrabScreen(msg);
                const QString confirmedDigest = HashImage(confirmed);
                const QImage headShot = WinUtil::GrabScreen(head);
                const QString headDigest = HashImage(headShot);

                if (headDigest != m_headHash) {
                    const QString beforeChat = m_chat;
                    QString headFlat;
                    QList<OcrRow> headRows;
                    QString error;
                    bool titleOk = false;
                    if (m_ocr.Ready() || m_ocr.Init(&error)) {
                        if (m_ocr.Recognize(headShot, &headRows, &headFlat, &error)) {
                            QString title = MessageParser::Tidy(headFlat);
                            static const QRegularExpression spaces(QStringLiteral("\\s+"));
                            title.replace(spaces, QStringLiteral(" "));
                            const QString cleaned = CleanChatTitle(title).left(24);
                            if (!cleaned.isEmpty()) {
                                titleOk = true;
                                // 群聊标题末尾带成员数（如“测试群(7)”），单人会话没有
                                m_chatGroup = TitleHasMemberCount(title);
                                m_chat = cleaned;
                                // 当前会话可能是第一次对话，交由 MaybeSendIntro 判断
                                m_pendingIntroChat = m_chat;
                                emit ChatInfoChanged(m_chat, m_chatGroup);
                            }
                        }
                    }
                    // 标题没读出来时不要锁死哈希：否则会话名会一直停在上一个
                    // （可能不在白名单的）会话上，切回来后所有回复都被拦截
                    if (titleOk)
                        m_headHash = headDigest;
                    else
                        m_headHash.clear();
                    // 标题是否可信，决定本轮能不能把消息交给模型
                    m_titleTrusted = titleOk;
                    // 手动切换会话：换成该会话自己的文本基线，否则会拿上一个会话的内容做差分
                    if (!beforeChat.isEmpty()
                        && MessageParser::ChatKey(beforeChat) != MessageParser::ChatKey(m_chat)) {
                        switched = true;
                        // 切走前把原会话没回的消息存进待回队列（包括已滚出画面的显式待回复）
                        RememberUnreplied(beforeChat, m_lastView);
                        // 切换后的第一次读取一律按“屏幕末尾还没回的消息”判断，
                        // 不依赖旧基线：之前回复失败过的消息不会因为内容没变被漏掉
                        m_lastText.clear();
                        m_lastView.clear();
                        m_baselinePending = true;
                        m_startupBaseline = true;
                        m_baselineEmptyCount = 0;
                        ClearPendingReplies();
                        // 上一个会话的在途自我介绍不影响新会话
                        m_introInFlight = false;
                        m_introInFlightAt = 0;
                    }
                    EmitLog(QStringLiteral("[CHAT] 切换会话（%1）")
                                .arg(m_chatGroup ? QStringLiteral("群聊，合并连续消息")
                                                 : QStringLiteral("单人，合并连续消息")));
                }

                QString text;
                QString view;
                QList<OcrRow> rows;
                QString flat;
                QString error;
                bool ocrReady = m_ocr.Ready();
                if (!ocrReady) {
                    ocrReady = m_ocr.Init(&error);
                    if (ocrReady) {
                        EmitLog(QStringLiteral("[ocr] 引擎：") + m_ocr.EngineName());
                        if (!m_ocr.LastNotice().isEmpty())
                            EmitLog(QStringLiteral("[ocr] ") + m_ocr.LastNotice());
                    } else {
                        EmitLog(QStringLiteral("[ocr-err] ") + error);
                    }
                }
                if (ocrReady) {
                    if (m_ocr.Recognize(confirmed, &rows, &flat, &error)) {
                        // 画面变化轮的诊断：行数为 0 说明截图区域错位或识别全空
                        EmitLog(QStringLiteral("[ocr] 画面变化，识别 %1 行，会话「%2」")
                                    .arg(rows.size()).arg(m_chat));
                        DropRowsInOverlap(&rows, msg, head);
                        // 标题已给出群聊/私聊结论时按标题来，标题未识别出时才让消息昵称兜底
                        const int groupHint = m_titleTrusted ? (m_chatGroup ? 1 : 0) : -1;
                        std::sort(rows.begin(), rows.end(), MessageParser::RowLess);
                        view = MessageParser::Format(rows, double(confirmed.width()), groupHint);
                        // 群聊里出现纯英文短行时输出全部行的位置和字高，用于排查英文昵称没被识别的问题
                        if (groupHint != 0) {
                            static const QRegularExpression latinWord(
                                QStringLiteral("^[A-Za-z][A-Za-z._-]{1,13}$"));
                            bool hasLatinWord = false;
                            for (int r = 0; r < rows.size(); ++r) {
                                if (latinWord.match(MessageParser::Tidy(rows.at(r).text)).hasMatch()) {
                                    hasLatinWord = true;
                                    break;
                                }
                            }
                            if (hasLatinWord) {
                                QStringList detail;
                                for (int r = 0; r < rows.size(); ++r) {
                                    const OcrRow &row = rows.at(r);
                                    detail.append(QStringLiteral("\"%1\"(%2,%3-%4,%5 th=%6)")
                                                      .arg(row.text)
                                                      .arg(row.x0, 0, 'f', 0)
                                                      .arg(row.y0, 0, 'f', 0)
                                                      .arg(row.x1, 0, 'f', 0)
                                                      .arg(row.y1, 0, 'f', 0)
                                                      .arg(row.textHeight, 0, 'f', 1));
                                }
                                QString viewFlat = view;
                                viewFlat.replace(QLatin1Char('\n'), QStringLiteral(" ⏎ "));
                                EmitLog(QStringLiteral("[ocr-rows w=%1] %2 | view=%3")
                                            .arg(confirmed.width())
                                            .arg(detail.join(QStringLiteral(" | ")))
                                            .arg(viewFlat));
                            }
                        }
                        QStringList parts;
                        for (int i = 0; i < rows.size(); ++i)
                            parts.append(rows.at(i).text);
                        text = parts.join(QLatin1Char(' '));
                    } else {
                        EmitLog(QStringLiteral("[ocr-err] ") + error);
                    }
                }

                // 手动切回某个会话时，补上离开期间没回的消息
                if (switched && !view.isEmpty())
                    ReplayPendingReplies(view);

                // 只在标题识别失败时，用消息区首行兜底，避免把消息内容当成会话名
                const QString trimmed = text.trimmed();
                if (m_chat.isEmpty() && !trimmed.isEmpty()) {
                    static const QRegularExpression firstBracket(
                        QStringLiteral("^(.{1,24}?[）\\)〕】])"),
                        QRegularExpression::DotMatchesEverythingOption);
                    static const QRegularExpression firstShort(QStringLiteral("^(.{1,14})"));
                    QString first;
                    const QRegularExpressionMatch bracketMatch = firstBracket.match(trimmed);
                    if (bracketMatch.hasMatch())
                        first = bracketMatch.captured(1).trimmed();
                    else {
                        const QRegularExpressionMatch shortMatch = firstShort.match(trimmed);
                        if (shortMatch.hasMatch())
                            first = shortMatch.captured(1).trimmed();
                    }
                    if (!first.isEmpty()) {
                        static const QRegularExpression cjkRun(QStringLiteral("[\\x{4e00}-\\x{9fff}]{2,}"));
                        if (cjkRun.match(first).hasMatch())
                            m_chat = CleanChatTitle(first).left(24);
                    }
                }

                const bool noContent = text.isEmpty() || view.isEmpty();
                if (noContent) {
                    // 刚切过来的前几帧可能还没渲染完、或气泡左右位置还没识别出来，
                    // 这时不能把“待读”状态消耗掉，否则画面不再变化就永远不会再读，
                    // 表现就是界面显示待回复却一直卡着不动
                    if (m_baselinePending && ++m_baselineEmptyCount <= 10) {
                        EmitSkipLog(QStringLiteral("[watch] 「%1」画面还没稳定，稍后重新读取")
                                        .arg(m_chat));
                        m_lastHash.clear();
                        SaveState(view);
                        if (!view.isEmpty())
                            emit ViewChanged(m_chat, view);
                    } else {
                        m_baselineEmptyCount = 0;
                        m_lastHash = confirmedDigest;
                        if (m_baselinePending) {
                            // 启动时消息区为空，直接以空文本作为基线
                            m_lastText.clear();
                            m_lastView.clear();
                            m_baselinePending = false;
                            m_startupBaseline = false;
                        }
                    }
                } else if (MessageParser::LooksLikeFiles(text)) {
                    EmitLog(QStringLiteral("[SKIP] 上层不是聊天窗口"));
                    m_lastHash = confirmedDigest;
                    m_lastText = text;
                    m_lastView = view;
                    skipped = true;
                } else if (m_baselinePending && m_startupBaseline) {
                    // 启动首次读取（或刚切到没见过的会话）：只针对“最新一条还没回”的消息回复
                    m_startupBaseline = false;
                    m_baselinePending = false;
                    m_baselineEmptyCount = 0;
                    m_lastHash = confirmedDigest;
                    m_lastText = text;
                    m_lastView = view;
                    m_idleSince = QDateTime::currentMSecsSinceEpoch();

                    // 启动/首次进入会话：从屏幕末尾恢复待回消息，作为显式待回复状态
                    // 单人聊天逐条回，群聊合并成一条
                    const QStringList pending = view.isEmpty() ? QStringList() : TrailingUnreplied(view);
                    ClearPendingReplies();
                    QStringList bodies;
                    for (int i = 0; i < pending.size(); ++i) {
                        // 单人聊天去掉“对方：”前缀，群聊保留“昵称：”，让模型知道是谁说的
                        const QString body = ViewLineBody(pending.at(i));
                        // 切换后的第一轮不做字数过滤：短消息（“在吗”“嗯”）也要回，
                        // 否则界面会一直显示待回复却始终不动作
                        if (!MessageParser::CoreChars(body).isEmpty())
                            bodies.append(body);
                    }
                    bool replied = false;
                    if (!bodies.isEmpty()) {
                        // 切回一个已有排队回复的会话时，屏幕末尾的消息就是那条回复的对象，
                        // 不能因为重新建立基线再向模型派发一遍导致重复回复
                        bool hasQueuedReply = false;
                        for (int i = 0; i < m_outbox.size(); ++i) {
                            const Outgoing &queued = m_outbox.at(i);
                            if (!queued.directive && queued.consumed > 0
                                && MessageParser::ChatKey(queued.chat)
                                       == MessageParser::ChatKey(m_chat)) {
                                hasQueuedReply = true;
                                break;
                            }
                        }
                        if (hasQueuedReply) {
                            EmitLog(QStringLiteral("[watch] 会话「%1」已有排队回复，跳过重复派发").arg(m_chat));
                        } else {
                            EmitLog(QStringLiteral("[watch] 还有 %1 条没回，合并交给模型判断")
                                        .arg(bodies.size()));
                            const QStringList payloads = GroupMessagesForModel(bodies);
                            QStringList acceptedPending;
                            for (int i = 0; i < payloads.size(); ++i) {
                                QStringList fresh;
                                if (!DispatchMessage(payloads.at(i), false, &fresh))
                                    continue;
                                if (m_chatGroup) {
                                    acceptedPending += fresh;
                                } else {
                                    for (int j = 0; j < fresh.size(); ++j)
                                        acceptedPending.append(QStringLiteral("对方：") + fresh.at(j));
                                }
                                replied = true;
                            }
                            if (!acceptedPending.isEmpty())
                                AddPendingLines(acceptedPending);
                        }
                    }
                    if (!replied) {
                        EmitLog(QStringLiteral("[watch] 已同步消息区基线：会话「%1」，%2 字")
                                    .arg(m_chat)
                                    .arg(text.size()));
                    }
                    // 上次退出时该会话还有没回的消息，这里补上
                    ReplayPendingReplies(view);
                    if (!m_titleTrusted) {
                        // 标题没识别出来：保留待读状态并清掉基线，下一轮重新识别标题
                        m_baselinePending = true;
                        m_startupBaseline = true;
                        m_lastHash.clear();
                    }
                    SaveState(view);
                    emit ViewChanged(m_chat, view);
                } else {
                    // 自己刚发完消息的那一帧同样走差分：只去掉自己发的气泡，
                    // 期间对方发来的消息不能被整帧吞掉
                    m_baselinePending = false;
                    m_baselineEmptyCount = 0;
                    // 归属只在这里裁决一次：右对齐的气泡在格式化阶段已经带“我：”，
                    // 后面不再用文本相似度猜哪条是自己发的
                    const QString tail = MessageParser::NewTail(m_lastView, view);
                    // 诊断：画面变化后差分出了几行新内容，空说明基线没更新或 OCR 全空
                    EmitLog(QStringLiteral("[watch] 差分新尾部 %1 行")
                                .arg(tail.isEmpty()
                                         ? 0
                                         : int(tail.split(QLatin1Char('\n'),
                                                          Qt::SkipEmptyParts).size())));

                    // 引用回复会把“主人昵称：原话”带进气泡，引用的是我自己的发言，先剔掉
                    const QStringList owners = OwnerNames();
                    // 只用本次运行期间刚发出的内容做回声过滤，避免拿很久以前的话误删对方消息
                    const QStringList recentOwn = RecentSentTexts();
                    QStringList kept;
                    bool quoteDropped = false;
                    bool echoDropped = false;
                    const QStringList tailLines = tail.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
                    for (int i = 0; i < tailLines.size(); ++i) {
                        const QString line = tailLines.at(i).trimmed();
                        if (line.isEmpty())
                            continue;
                        // 自己发的消息在视图里一定是“我：”，直接丢弃，不再参与派发
                        if (line.startsWith(QStringLiteral("我：")))
                            continue;
                        QString body = ViewLineBody(line);
                        // 引用我的发言只剔掉引用段，对方真正说的话保留
                        body = StripQuotedSelf(body, owners);
                        // 自己的长回复折行后，某一截会被 OCR 当成对方昵称下的新消息。
                        // 和最近自己发过的内容做片段比对，命中就按回声丢掉
                        if (!body.isEmpty()
                            && LooksLikeOwnFragment(body, recentOwn, m_chatGroup)) {
                            echoDropped = true;
                            continue;
                        }
                        // 自己刚发的气泡偶尔会漏掉“我：”前缀，或被 OCR 读错/拼进上一块，
                        // 只要这一块里出现自己刚发的内容，就按已回复处理，避免重复派发
                        if (!body.isEmpty()) {
                            const QString afterEcho = MessageParser::StripEcho(body, recentOwn);
                            if (afterEcho.size() != body.size()) {
                                // 只有整块基本就是自己刚发的内容才当回声丢弃；
                                // 对方新消息里引用了自己一句旧话时不能整条吞掉
                                const int remain = MessageParser::CoreChars(afterEcho).size();
                                const int original = MessageParser::CoreChars(body).size();
                                if (remain == 0 || remain * 2 <= original) {
                                    echoDropped = true;
                                    continue;
                                }
                            }
                        }
                        // 剔完只剩“昵称：”这种空壳，不当成消息
                        if (body.endsWith(QChar(0xFF1A)) || body.endsWith(QLatin1Char(':')))
                            body.clear();
                        if (body.isEmpty()) {
                            quoteDropped = true;
                            continue;
                        }
                        kept.append(body);
                    }
                    if (quoteDropped)
                        EmitLog(QStringLiteral("[SKIP] 引用回复已过滤（引用的是我的发言）"));
                    if (echoDropped)
                        EmitSkipLog(QStringLiteral("[SKIP] 命中自己刚发的内容，未回复"));

                    if (!kept.isEmpty()) {
                        // 同一批新消息合并成一次请求，群聊保留每行的发送者前缀，
                        // 由模型决定哪些需要回应，不再按发送者拆成多次回复
                        const QStringList payloads = GroupMessagesForModel(kept);
                        QStringList acceptedPending;
                        for (int i = 0; i < payloads.size(); ++i) {
                            QStringList fresh;
                            if (!DispatchMessage(payloads.at(i), false, &fresh))
                                continue;
                            if (m_chatGroup) {
                                acceptedPending += fresh;
                            } else {
                                for (int j = 0; j < fresh.size(); ++j)
                                    acceptedPending.append(QStringLiteral("对方：") + fresh.at(j));
                            }
                        }
                        // 只有真正派发成功的消息才计入待回复，
                        // 白名单拦截、去重跳过、自动回复关闭时不能把计数挂成 1
                        if (!acceptedPending.isEmpty())
                            AddPendingLines(acceptedPending);
                    } else if (!tail.isEmpty() && !quoteDropped && !echoDropped) {
                        EmitLog(QStringLiteral("[SKIP] 新内容像自己发的，未回复"));
                    }
                    if (!m_titleTrusted) {
                        // 标题没识别出来时不要推进基线：下一轮还会重新 OCR 标题，
                        // 恢复后再处理屏幕末尾的待回消息，避免卡在错误的会话名上
                        m_lastHash.clear();
                    } else {
                        m_lastHash = confirmedDigest;
                        m_lastText = text;
                        m_lastView = view;
                    }
                    m_idleSince = QDateTime::currentMSecsSinceEpoch();
                    m_lastChange = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss"));
                    SaveState(view);
                    emit ViewChanged(m_chat, view);
                }
            }
        }
    }

    MaybeSendIntro();
    // 模型请求偶尔会丢（网络异常、线程忙等），长时间挂在“在途”会同时挡住
    // 补发和自动切换，界面就一直显示待回复不动，这里兜底清零
    if (m_outstanding > 0 && m_outstandingSince > 0
        && QDateTime::currentMSecsSinceEpoch() - m_outstandingSince > m_adv.watchdogMs) {
        EmitLog(QStringLiteral("[watch] 回复请求超过 2 分钟没返回，重置在途计数，准备重试"));
        m_outstanding = 0;
        m_outstandingSince = 0;
    }
    // 窗口被遮挡/最小化时画面不可信，不做补发
    if (!skipped)
        MaybeRetryUnreplied();
    EmitStats();
    ScheduleNext(skipped);
}

QStringList BridgeCore::OwnerNames()
{
    const Config cfg = CachedConfig();
    QStringList out;
    if (!cfg.ownerName.trimmed().isEmpty())
        out.append(cfg.ownerName.trimmed());
    if (!cfg.botName.trimmed().isEmpty() && !out.contains(cfg.botName.trimmed()))
        out.append(cfg.botName.trimmed());
    return out;
}

// 记录新消息，并在开启自动回复且会话在白名单里时交给模型
bool BridgeCore::DispatchMessage(const QString &tail, bool force, QStringList *accepted)
{
    if (accepted)
        accepted->clear();
    // 图片、语音、表情包这类消息 OCR 只能读到「昵称：」，正文是空的。
    // 没有可回复的文字就整条丢掉，避免模型凭空生成一条，
    // 结果在输入框里反复粘贴却发不出去。
    const QStringList rawLines = tail.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    QStringList contentLines;
    for (const QString &line : rawLines) {
        if (LineHasText(line))
            contentLines.append(line);
    }
    if (contentLines.isEmpty()) {
        EmitSkipLog(QStringLiteral("[SKIP] 只有昵称或占位符，没有文字内容，不回复"));
        return false;
    }
    // 标题不可靠时不派发也不记账：m_chat 可能还是上一个会话名，写进 transcript 会污染
    // 错误会话。清掉基线哈希让下一轮重新识别标题，恢复后按屏幕末尾补齐待回消息。
    if (!m_titleTrusted) {
        EmitSkipLog(QStringLiteral("[SKIP] 会话标题未识别，暂不交给模型"));
        m_baselinePending = true;
        m_startupBaseline = true;
        m_lastHash.clear();
        return false;
    }
    // 画面抖动、OCR 重新分组时，同一段内容会被反复算成“新消息”；
    // 群聊里同一条消息还可能因昵称 OCR 写法不同（东方·/东方）或和旧行粘成一批而整批对不上。
    // 这里按单行正文指纹去重，只把没处理过的行交给模型，避免同一条消息被重复回复。
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    const QString chatKey = ChatStoreKey(m_chat);
    QStringList freshLines;
    QStringList freshKeys;
    int dropped = 0;
    for (int i = 0; i < contentLines.size(); ++i) {
        const QString line = contentLines.at(i);
        const QString bodyKey = DedupLineKey(line, m_chatGroup);
        const QString key = bodyKey.size() >= 2
                                ? chatKey + QChar(0x1F) + bodyKey.left(200)
                                : QString();
        if (!force && !key.isEmpty()) {
            if (freshKeys.contains(key)) {
                ++dropped;
                continue;
            }
            const auto it = m_recentDispatch.constFind(key);
            if (it != m_recentDispatch.constEnd() && nowMs - it.value() < m_adv.dedupWindowMs) {
                ++dropped;
                continue;
            }
        }
        freshLines.append(line);
        if (!key.isEmpty())
            freshKeys.append(key);
    }
    if (freshLines.isEmpty()) {
        const QString batchText = contentLines.join(QLatin1Char('\n'));
        EmitSkipLog(QStringLiteral("[SKIP] 去重窗口内已处理过相同内容，跳过重复派发，%1 字：%2")
                        .arg(batchText.size())
                        .arg(batchText.left(30)));
        return false;
    }
    if (dropped > 0) {
        EmitLog(QStringLiteral("[SKIP] 已剔除 %1 条去重窗口内处理过的旧消息，只派发 %2 条新消息")
                    .arg(dropped)
                    .arg(freshLines.size()));
    }
    const QString text = freshLines.join(QLatin1Char('\n'));
    if (!ChatAllowed(m_chat)) {
        EmitSkipLog(QStringLiteral("[SKIP] 会话不在自动回复白名单，%1 字").arg(text.size()));
        emit Notice(QStringLiteral("不在白名单 · %1").arg(m_chat));
        // 可能是标题识别错了才落到白名单外，让下一轮重新识别标题，
        // 否则会话名会一直卡在错误的会话上，切回白名单也不恢复
        if (!m_chat.startsWith(QStringLiteral("微信")))
            m_headHash.clear();
        return false;
    } else if (!CachedConfig().modelEnabled) {
        EmitLog(QStringLiteral("[SKIP] 未勾选自动回复，不入库不回复，%1 字").arg(text.size()));
        emit Notice(QStringLiteral("自动回复已关闭 · %1").arg(m_chat));
        return false;
    } else {
        // 只有真正交给模型时才记账：标题未识别、白名单拦截、模型关闭时不能占用去重名额，
        // 也不写入收件箱和对话记录，避免未读统计被这些消息污染或 OCR 抖动重复追加
        if (!force) {
            for (int i = 0; i < freshKeys.size(); ++i)
                m_recentDispatch.insert(freshKeys.at(i), nowMs);
            if (m_recentDispatch.size() > 400) {
                for (auto i = m_recentDispatch.begin(); i != m_recentDispatch.end();) {
                    if (nowMs - i.value() > m_adv.dedupWindowMs)
                        i = m_recentDispatch.erase(i);
                    else
                        ++i;
                }
            }
            QJsonObject rec;
            rec.insert(QStringLiteral("ts"),
                       QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss")));
            rec.insert(QStringLiteral("chat"), m_chat.left(24));
            rec.insert(QStringLiteral("head"), m_headHash);
            rec.insert(QStringLiteral("new"), text.left(320));
            Storage::AppendLine(AppPaths::Inbox(), rec);
            // 结构化对话记录：对方消息，role 在落盘时就确定
            m_memory.AppendTranscript(m_chat, QStringLiteral("other"), text);
            // 收件箱只用于排查，超过 2MB 直接换新文件
            if (++m_inboxWrites % qMax(1, m_adv.rotateCheckLines) == 0
                && QFileInfo(AppPaths::Inbox()).size() > m_adv.inboxMaxBytes) {
                const QString path = AppPaths::Inbox();
                QFile::remove(path + QStringLiteral(".1"));
                QFile::rename(path, path + QStringLiteral(".1"));
            }
        }
        ++m_outstanding;
        if (m_outstandingSince == 0)
            m_outstandingSince = QDateTime::currentMSecsSinceEpoch();
        // 单人聊天逐条回复，群聊合并连续消息
        emit MessageForModel(m_chat, text, !m_chatGroup);
        EmitLog(QStringLiteral("[PENDING] 已交给模型，%1 字").arg(text.size()));
        if (accepted)
            *accepted = freshLines;
        return true;
    }
    return false;
}

// 切到白名单内且没介绍过的会话时，让模型生成一次自我介绍
void BridgeCore::MaybeSendIntro()
{
    if (m_pendingIntroChat.isEmpty() || !m_running)
        return;
    if (!CachedConfig().modelEnabled)
        return;
    if (MessageParser::NormalizeChatName(m_pendingIntroChat)
        != MessageParser::NormalizeChatName(m_chat)) {
        return;
    }
    if (!ChatAllowed(m_pendingIntroChat)
        || m_memory.IntroSent(m_pendingIntroChat)) {
        m_pendingIntroChat.clear();
        return;
    }
    // 发送失败后 60 秒内不重复尝试
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (m_pendingIntroChat == m_introTriedChat && now - m_introTriedAt < m_adv.introCooldownMs)
        return;
    // 自我介绍请求在途或已排队时不再重复生成（超时 60 秒后允许重来）
    if (m_introInFlight && now - m_introInFlightAt < m_adv.introCooldownMs)
        return;
    for (int i = 0; i < m_outbox.size(); ++i) {
        if (m_outbox.at(i).consumed == 0
            && MessageParser::ChatKey(m_outbox.at(i).chat) == MessageParser::ChatKey(m_pendingIntroChat)) {
            return;
        }
    }
    m_introInFlight = true;
    m_introInFlightAt = now;
    emit IntroRequested(m_pendingIntroChat, m_chatGroup);
}

// 会话列表里出现未读的白名单会话时，自动点进去读新消息
void BridgeCore::MaybeSwitchToUnread()
{
    if (!m_running)
        return;
    // 只有开启自动回复时才需要主动切会话
    if (!CachedConfig().modelEnabled)
        return;
    if (m_outstanding > 0) {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (now - m_lastSwitchLog > qMax(1000, m_adv.diagLogMs)) {
            m_lastSwitchLog = now;
            EmitLog(QStringLiteral("[switch] 还有 %1 条回复没发完，暂不切换会话").arg(m_outstanding));
        }
        return;
    }
    // 有待发回复时也不能切走，否则排队的内容会因为会话变了而作废
    if (!m_outbox.isEmpty())
        return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - m_lastListScan < 1000)
        return;
    m_lastListScan = now;
    TrySwitchToUnread();
}

bool BridgeCore::TrySwitchToUnread()
{
    if (m_outstanding > 0 || !m_outbox.isEmpty())
        return false;

    const WId hwnd = CachedWechatWindow();
    if (!hwnd || WinUtil::IsMinimized(hwnd))
        return false;
    if (WinUtil::CoveredRatio(hwnd) > double(m_config.coveredPercent) / 100.0)
        return false;
    WinRect win;
    if (!WinUtil::WindowRectOf(hwnd, &win))
        return false;
    WinRect list;
    LayoutRegions(win, m_layout, nullptr, nullptr, nullptr, &list, nullptr);
    if (!list.valid() || list.w <= 16 || list.h <= 16)
        return false;

    const QImage shot = WinUtil::GrabScreen(list);
    if (shot.isNull())
        return false;
    const QStringList allowed = CachedConfig().allowedChats;
    // 列表画面没变化、白名单也没变、上一次没有白名单未读时直接跳过，省掉整块 OCR。
    // 注意缓存只能在完整扫描结束后写入，否则扫描中途遇到用户操作/OCR失败会把
    // “无未读”错误缓存下来，之后列表不变就永远不会再切换会话
    const QString listHash = HashImage(shot);
    if (allowed == m_lastScanAllowed && listHash == m_lastListHash && m_lastScanUnread == 0)
        return false;
    QString error;
    if (!m_ocr.Ready() && !m_ocr.Init(&error))
        return false;
    QList<OcrRow> rows;
    QString flat;
    if (!m_ocr.Recognize(shot, &rows, &flat, &error))
        return false;

    const double englishFactor = qBound(1.0, m_adv.sessionEnglishFontPercent / 100.0, 3.0);
    const QList<SessionRow> sessions = GroupSessionRows(LargeFontRows(rows, nullptr, englishFactor));
    int allowedCount = 0;
    int unreadCount = 0;
    for (int i = 0; i < sessions.size(); ++i) {
        const SessionRow &row = sessions.at(i);
        if (row.name.isEmpty() || LooksLikeMeta(row.name))
            continue;
        if (!MessageParser::ChatMatches(row.name, allowed))
            continue;
        ++allowedCount;
        const QString canonical = MessageParser::CanonicalChat(row.name, allowed);
        // 当前已在该会话，不用切换（OCR 名可能比白名单写法长，用前缀匹配判断）
        if (MessageParser::ChatMatches(canonical, QStringList() << m_chat))
            continue;
        if (!HasUnreadBadge(shot, row) && !HasUnreadNumber(rows, row))
            continue;
        ++unreadCount;

        // 点列表前先把微信切到前台并确认，避免鼠标点到别的窗口上
        WinUtil::BringToFront(hwnd);
        if (!Pause(200))
            return false;
        if (WinUtil::ForegroundWindow() != hwnd) {
            EmitLog(QStringLiteral("[scan] 微信没能切到前台，本次不切换会话"));
            break;
        }
        const int cx = list.x + qBound(4, int((row.x0 + row.x1) / 2.0), list.w - 4);
        const int cy = list.y + qBound(4, int((row.y0 + row.y1) / 2.0), list.h - 4);
        WinUtil::ClickAt(cx, cy);
        if (!Pause(m_adv.switchSettleMs))
            return false;

        // 校验确实切到了目标会话，避免点偏后把别的会话内容当成新消息
        WinRect head;
        LayoutRegions(win, m_layout, nullptr, &head, nullptr);
        QString title;
        if (head.valid()) {
            QList<OcrRow> titleRows;
            QString titleFlat;
            QString titleError;
            if (m_ocr.Ready() || m_ocr.Init(&titleError)) {
                if (m_ocr.Recognize(WinUtil::GrabScreen(head), &titleRows, &titleFlat, &titleError))
                    title = MessageParser::Tidy(titleFlat);
            }
        }
        if (title.isEmpty()) {
            EmitLog(QStringLiteral("[switch] 点击后没识别到标题，本次不切换"));
            return false;
        }
        if (!MessageParser::ChatMatches(title, QStringList() << canonical)) {
            EmitLog(QStringLiteral("[switch] 点击后标题不匹配（%1），本次不切换").arg(title.left(20)));
            return false;
        }

        CommitChatSwitch(canonical);
        EmitLog(QStringLiteral("[switch] 检测到未读，已切换到「%1」").arg(canonical));
        return true;
    }
    m_lastScanAllowed = allowed;
    m_lastListHash = listHash;
    m_lastScanUnread = unreadCount;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - m_lastScanLog > 60000) {
        m_lastScanLog = now;
        EmitLog(QStringLiteral("[scan] 会话 %1 · 白名单命中 %2 · 检测到未读 %3")
                    .arg(sessions.size())
                    .arg(allowedCount)
                    .arg(unreadCount));
    }
    return false;
}

void BridgeCore::CommitChatSwitch(const QString &canonical)
{
    // 切走前保存旧会话还没回的消息，避免自动切换把待回复状态清掉后丢失
    if (!m_chat.isEmpty())
        RememberUnreplied(m_chat, m_lastView);
    // 切过去后按“屏幕末尾还没回的消息”直接处理，不依赖旧基线文本；
    // 否则上次没回成功的消息会因为“内容没变化”永远等不到回复
    m_chat = canonical;
    m_lastText.clear();
    m_lastView.clear();
    m_lastHash.clear();
    m_headHash.clear();
    m_baselinePending = true;
    m_startupBaseline = true;
    m_baselineEmptyCount = 0;
    ClearPendingReplies();
    m_idleSince = QDateTime::currentMSecsSinceEpoch();
    m_lastListScan = m_idleSince;
    // 列表和未读状态都变了，下一轮重新判断；并立刻读取新会话，不等下一个周期
    m_lastListHash.clear();
    m_lastScanUnread = 0;
    m_lastScanAllowed.clear();
    SaveState(m_view);
    if (m_watchTimer)
        m_watchTimer->start(0);
}

// 待发回复属于别的会话时，从会话列表找到目标并切回去
bool BridgeCore::TrySwitchToChat(const QString &target)
{
    const QStringList allowed = CachedConfig().allowedChats;
    const QString canonical = MessageParser::CanonicalChat(target, allowed);
    if (canonical.isEmpty() || !MessageParser::ChatMatches(canonical, allowed))
        return false;
    const WId hwnd = CachedWechatWindow();
    if (!hwnd || WinUtil::IsMinimized(hwnd))
        return false;
    if (WinUtil::CoveredRatio(hwnd) > double(m_config.coveredPercent) / 100.0)
        return false;
    WinRect win;
    if (!WinUtil::WindowRectOf(hwnd, &win))
        return false;
    WinRect list;
    LayoutRegions(win, m_layout, nullptr, nullptr, nullptr, &list, nullptr);
    if (!list.valid() || list.w <= 16 || list.h <= 16)
        return false;

    const QImage shot = WinUtil::GrabScreen(list);
    if (shot.isNull())
        return false;
    QString error;
    if (!m_ocr.Ready() && !m_ocr.Init(&error))
        return false;
    QList<OcrRow> rows;
    QString flat;
    if (!m_ocr.Recognize(shot, &rows, &flat, &error))
        return false;

    const double englishFactor = qBound(1.0, m_adv.sessionEnglishFontPercent / 100.0, 3.0);
    const QList<SessionRow> sessions = GroupSessionRows(LargeFontRows(rows, nullptr, englishFactor));
    const QString wantKey = MessageParser::ChatKey(canonical);
    for (int i = 0; i < sessions.size(); ++i) {
        const SessionRow &row = sessions.at(i);
        if (row.name.isEmpty() || LooksLikeMeta(row.name))
            continue;
        const QString rowCanon = MessageParser::CanonicalChat(row.name, allowed);
        if (MessageParser::ChatKey(rowCanon) != wantKey
            && !MessageParser::ChatMatches(row.name, QStringList() << canonical))
            continue;
        WinUtil::BringToFront(hwnd);
        if (!Pause(200))
            return false;
        if (WinUtil::ForegroundWindow() != hwnd) {
            EmitLog(QStringLiteral("[scan] 微信没能切到前台，本次不切换会话"));
            return false;
        }
        const int cx = list.x + qBound(4, int((row.x0 + row.x1) / 2.0), list.w - 4);
        const int cy = list.y + qBound(4, int((row.y0 + row.y1) / 2.0), list.h - 4);
        WinUtil::ClickAt(cx, cy);
        if (!Pause(m_adv.switchSettleMs))
            return false;

        WinRect head;
        LayoutRegions(win, m_layout, nullptr, &head, nullptr);
        QString title;
        if (head.valid()) {
            QList<OcrRow> titleRows;
            QString titleFlat;
            QString titleError;
            if (m_ocr.Ready() || m_ocr.Init(&titleError)) {
                if (m_ocr.Recognize(WinUtil::GrabScreen(head), &titleRows, &titleFlat, &titleError))
                    title = MessageParser::Tidy(titleFlat);
            }
        }
        if (title.isEmpty()) {
            EmitLog(QStringLiteral("[switch] 点击后没识别到标题，本次不切换"));
            return false;
        }
        if (!MessageParser::ChatMatches(title, QStringList() << canonical)) {
            EmitLog(QStringLiteral("[switch] 点击后标题不匹配（%1），本次不切换").arg(title.left(20)));
            return false;
        }
        CommitChatSwitch(canonical);
        EmitLog(QStringLiteral("[switch] 已切回待发回复会话「%1」").arg(canonical));
        return true;
    }
    return false;
}

// 一次性自检：模型配置、微信窗口、截图区域、OCR 是否可用
void BridgeCore::SelfCheck()
{
    m_config = CachedConfig();
    m_layout = ScreenLayout::Load(AppPaths::Layout());

    int ok = 0;
    int bad = 0;
    QStringList lines;
    auto check = [&](bool pass, const QString &good, const QString &wrong) {
        if (pass) {
            ++ok;
            EmitLog(QStringLiteral("[自检] 正常 · ") + good);
            lines.append(QStringLiteral("正常：") + good);
        } else {
            ++bad;
            EmitLog(QStringLiteral("[自检] 异常 · ") + wrong);
            lines.append(QStringLiteral("异常：") + wrong);
        }
    };

    bool hasKey = !m_config.apiKey.trimmed().isEmpty();
    if (!hasKey) {
        // 与 ModelWorker::ApiKey 一致：配置里没填时还会从 api_key.txt 读取
        QFile keyFile(AppPaths::ApiKey());
        if (keyFile.open(QIODevice::ReadOnly))
            hasKey = !QString::fromUtf8(keyFile.readAll()).trimmed().isEmpty();
    }
    check(hasKey,
          QStringLiteral("模型 Key 已配置（%1）").arg(m_config.modelName),
          QStringLiteral("模型 Key 未配置，自动回复不会生效"));
    check(!m_config.allowedChats.isEmpty(),
          QStringLiteral("白名单 %1 个会话").arg(m_config.allowedChats.size()),
          QStringLiteral("白名单为空，自动回复不会触发"));

    const WId hwnd = WinUtil::FindWindowByTitle(m_config.windowTitle, m_config.windowProcesses);
    WinRect win;
    const bool hasWin = hwnd && WinUtil::WindowRectOf(hwnd, &win);
    check(hasWin,
          QStringLiteral("已找到微信窗口 %1x%2").arg(win.w).arg(win.h),
          QStringLiteral("未找到微信窗口（标题“%1”，进程 %2）")
              .arg(m_config.windowTitle,
                   m_config.windowProcesses.isEmpty() ? QStringLiteral("不限")
                                                      : m_config.windowProcesses.join(QLatin1Char(','))));

    WinRect msg;
    WinRect head;
    QPoint box;
    if (hasWin)
        LayoutRegions(win, m_layout, &msg, &head, &box);
    const bool layoutOk = hasWin && msg.w > 40 && msg.h > 40 && head.w > 40 && head.h > 10;
    check(layoutOk,
          QStringLiteral("截图区域正常（消息区 %1x%2，标题区 %3x%4）")
              .arg(msg.w).arg(msg.h).arg(head.w).arg(head.h),
          QStringLiteral("截图区域异常，请重新调整四个区域"));

    if (!m_ocr.Ready()) {
        QString initError;
        if (!m_ocr.Init(&initError))
            EmitLog(QStringLiteral("[ocr-err] ") + initError);
    }
    bool ocrOk = m_ocr.Ready();
    QString chat;
    int msgRows = 0;
    const bool minimized = hasWin && WinUtil::IsMinimized(hwnd);
    QString ocrError;
    if (minimized) {
        ocrOk = false;
        ocrError = QStringLiteral("微信窗口已最小化，请先还原窗口再自检");
    } else if (ocrOk && hasWin && layoutOk) {
        QList<OcrRow> rows;
        if (!m_ocr.Recognize(WinUtil::GrabScreen(head), &rows, &chat, &ocrError)) {
            ocrOk = false;
        } else {
            rows.clear();
            QString text;
            if (!m_ocr.Recognize(WinUtil::GrabScreen(msg), &rows, &text, &ocrError)) {
                ocrOk = false;
            } else {
                msgRows = rows.size();
                ocrOk = !chat.trimmed().isEmpty() && msgRows > 0;
            }
        }
    } else if (!hasWin || !layoutOk) {
        ocrOk = false;
    }
    check(ocrOk,
          QStringLiteral("OCR 正常（%1，标题“%2”，消息 %3 行）")
              .arg(m_ocr.EngineName(), chat.left(16)).arg(msgRows),
          ocrError.isEmpty()
              ? QStringLiteral("OCR 识别为空，检查微信是否被遮挡或区域是否偏移")
              : QStringLiteral("OCR 识别失败：%1").arg(ocrError));

    EmitLog(QStringLiteral("[自检] 完成：正常 %1 项，异常 %2 项").arg(ok).arg(bad));
    const QString summary = bad == 0
        ? QStringLiteral("自检通过：%1 项全部正常").arg(ok)
        : QStringLiteral("自检失败：%1 项异常（正常 %2 项）").arg(bad).arg(ok);
    emit SelfCheckDone(summary, lines.join(QLatin1Char('\n')), bad == 0);
}

// 只识别会话列表区域，供用户挑选白名单
void BridgeCore::ScanChatList()
{
    m_config = CachedConfig();
    m_layout = ScreenLayout::Load(AppPaths::Layout());
    m_layoutMtime = FileStamp(AppPaths::Layout());

    const WId hwnd = WinUtil::FindWindowByTitle(m_config.windowTitle, m_config.windowProcesses);
    if (!hwnd) {
        emit ChatListScanned(QStringList(), QStringLiteral("未找到微信窗口"));
        return;
    }
    WinRect win;
    if (!WinUtil::WindowRectOf(hwnd, &win)) {
        emit ChatListScanned(QStringList(), QStringLiteral("无法读取微信窗口位置"));
        return;
    }
    WinRect list;
    LayoutRegions(win, m_layout, nullptr, nullptr, nullptr, &list, nullptr);
    if (!list.valid()) {
        emit ChatListScanned(QStringList(), QStringLiteral("会话列表区域为空，请先设置区域"));
        return;
    }
    QString error;
    if (!m_ocr.Ready() && !m_ocr.Init(&error)) {
        EmitLog(QStringLiteral("[ocr-err] ") + error);
        emit ChatListScanned(QStringList(), error);
        return;
    }
    const QImage shot = WinUtil::GrabScreen(list);
    QList<OcrRow> rows;
    QString flat;
    if (!m_ocr.Recognize(shot, &rows, &flat, &error)) {
        EmitLog(QStringLiteral("[list] 识别失败：") + error);
        emit ChatListScanned(QStringList(), error);
        return;
    }
    double threshold = 0;
    const double englishFactor = qBound(1.0, m_adv.sessionEnglishFontPercent / 100.0, 3.0);
    const QList<OcrRow> nameRows = LargeFontRows(rows, &threshold, englishFactor);
    const QStringList names = SessionNames(nameRows);
    EmitLog(QStringLiteral("[list] 会话列表 %1x%2，行高阈值 %3，大字号行 %4/%5，候选 %6 个")
                .arg(shot.width())
                .arg(shot.height())
                .arg(threshold, 0, 'f', 1)
                .arg(nameRows.size())
                .arg(rows.size())
                .arg(names.size()));
    emit ChatListScanned(names, names.isEmpty() ? QStringLiteral("会话列表未识别到名称") : QString());
}

bool BridgeCore::SameChat(const QString &chat)
{
    if (chat.isEmpty())
        return false;
    const WId hwnd = CachedWechatWindow();
    if (!hwnd)
        return false;
    WinRect win;
    if (!WinUtil::WindowRectOf(hwnd, &win))
        return false;
    WinRect msg;
    WinRect head;
    QPoint box;
    LayoutRegions(win, m_layout, &msg, &head, &box);
    const QImage headShot = WinUtil::GrabScreen(head);
    QString flat;
    QList<OcrRow> rows;
    QString error;
    if (!m_ocr.Ready() && !m_ocr.Init(&error))
        return false;
    if (!m_ocr.Recognize(headShot, &rows, &flat, &error))
        return false;
    const QString a = MessageParser::CoreChars(chat).left(20);
    const QString b = MessageParser::CoreChars(flat).left(20);
    if (a.isEmpty() || b.isEmpty()) {
        // 标题没识别出来时无法确认当前会话，宁可稍后重试也不能凭旧记录发到别的会话
        EmitSkipLog(QStringLiteral("[block] 会话标题未识别，暂不发送"));
        return false;
    }
    // 白名单里的写法可能比标题短（如“测试群”对“测试群-闲聊群”），先按同一会话归一化比较
    const QStringList allowed = CachedConfig().allowedChats;
    const QString canonA = MessageParser::CanonicalChat(chat, allowed);
    const QString canonB = MessageParser::CanonicalChat(MessageParser::Tidy(flat), allowed);
    if (!canonA.isEmpty() && canonA == canonB)
        return true;
    return MessageParser::Similarity(a, b) >= double(m_config.headSimilarityPercent) / 100.0;
}

// 把自己发过的话记进会话记忆，供重启后区分“你/对方”
void BridgeCore::RecordOwnMessage(const QString &chat, const QString &text)
{
    if (chat.trimmed().isEmpty() || text.trimmed().isEmpty())
        return;
    if (!ChatAllowed(chat))
        return;
    m_memory.SetConfig(CachedConfig());
    m_memory.AppendSent(chat, text, m_config.advanced.sentKeepLines);
    // 结构化对话记录：自己发出的消息
    m_memory.AppendTranscript(chat, QStringLiteral("self"), text);
    // 自己发出的回复也记进收件箱，构造提示词时作为“你：”的正常聊天记录
    QJsonObject rec;
    rec.insert(QStringLiteral("ts"),
               QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss")));
    rec.insert(QStringLiteral("chat"), chat.left(24));
    rec.insert(QStringLiteral("head"), QString());
    rec.insert(QStringLiteral("new"), text.left(320));
    rec.insert(QStringLiteral("mine"), true);
    Storage::AppendLine(AppPaths::Inbox(), rec);
}

// 巡检：每次只挑一个长期没更新、且上次整理早于最后更新的会话，交给模型线程整理
void BridgeCore::PatrolIdleMemory()
{
    if (!m_config.memoryEnabled)
        return;
    // 有人在聊、有回复在途或有排队待发的消息时先不整理，避免和正常回复抢模型线程
    if (!m_outbox.isEmpty() || m_outstanding > 0)
        return;
    const qint64 idleMs = qMax(1, m_adv.compactPatrolIdleMinutes) * 60 * 1000;
    if (m_idleSince > 0 && QDateTime::currentMSecsSinceEpoch() - m_idleSince < idleMs)
        return;
    const int idleDays = qMax(1, m_adv.compactIdleDays);
    // 候选与阈值判断都在 MemoryStore 里，这里只负责调度
    const QString name =
        m_memory.PickPatrolSession(idleDays, m_patrolRequested);
    if (name.isEmpty())
        return;
    m_patrolRequested.insert(name);
    EmitLog(QStringLiteral("[memory] 巡检：整理长期未活跃会话「%1」").arg(name));
    emit CompactIdleRequested(name);
}

void BridgeCore::OnCompactFinished(const QString &chat)
{
    // 无论成功失败都解除标记：成功时 compact_at 已更新，下次巡检不会重复整理；
    // 失败时也允许下一轮巡检重试。一直留在集合里会导致该会话本次运行内再也不会被整理
    m_patrolRequested.remove(chat);
}

bool BridgeCore::SendOne(const QString &text, const QString &autoName, bool manual)
{
    if (text.isEmpty()) {
        if (manual)
            emit SendDone(false, text, QStringLiteral("内容为空"));
        return false;
    }
    const qint64 sendStart = QDateTime::currentMSecsSinceEpoch();
    // 发送会移动鼠标、抢前台，结束后还原，避免打断你
    InputRestorer restorer;
    restorer.hasMouse = WinUtil::CursorPos(&restorer.mouse);
    restorer.prevForeground = WinUtil::ForegroundWindow();
    const WId hwnd = WinUtil::FindWindowByTitle(m_config.windowTitle, m_config.windowProcesses);
    if (!hwnd) {
        EmitLog(QStringLiteral("[SEND] 未找到微信窗口"));
        if (manual)
            emit SendDone(false, text, QStringLiteral("未找到微信窗口"));
        return false;
    }
    if (WinUtil::IsMinimized(hwnd))
        WinUtil::RestoreWindow(hwnd);
    restorer.wechat = hwnd;
    // 反复尝试切到前台；切不过来说明前台被别的程序占着，这时绝不能把按键打出去
    for (int i = 0; i < 6 && WinUtil::ForegroundWindow() != hwnd; ++i) {
        WinUtil::BringToFront(hwnd);
        if (!Pause(120))
            return false;
    }
    if (WinUtil::ForegroundWindow() != hwnd) {
        EmitLog(QStringLiteral("[SEND] 微信没能切到前台，本次不发送（避免按键打到别的窗口）"));
        if (manual)
            emit SendDone(false, text, QStringLiteral("微信未在前台"));
        return false;
    }
    if (!Pause(200))
        return false;

    ReloadLayoutIfNeeded();
    WinRect win;
    if (!WinUtil::WindowRectOf(hwnd, &win)) {
        if (manual)
            emit SendDone(false, text, QStringLiteral("无法获取窗口位置"));
        return false;
    }
    WinRect msg;
    WinRect head;
    WinRect input;
    QPoint box;
    LayoutRegions(win, m_layout, &msg, &head, &box, nullptr, &input);
    restorer.anchor = box;

    QImage inputBefore = WinUtil::GrabScreen(input);
    // 手动发送时保护你正在打的草稿；模型回复优先级最高，允许清空
    if (manual && !m_inputEmpty.isNull() && inputBefore.size() == m_inputEmpty.size()
        && ImageDiffPercent(m_inputEmpty, inputBefore) > 2.0) {
        EmitLog(QStringLiteral("[SEND] 输入框里已有内容，本次不发送"));
        if (manual)
            emit SendDone(false, text, QStringLiteral("输入框里已有内容，请先清空"));
        return false;
    }
    WinUtil::ClickAt(box.x(), box.y());
    restorer.movedCursor = true;
    if (!Pause(120))
        return false;

    // 清空输入框残留：粘贴前、重试前、放弃发送时都调用，避免内容越堆越多
    const auto clearInput = []() {
        WinUtil::KeyDown(kVkControl);
        WinUtil::KeyDown(kVkA);
        WinUtil::KeyUp(kVkA);
        WinUtil::KeyUp(kVkControl);
        WinUtil::KeyDown(kVkDelete);
        WinUtil::KeyUp(kVkDelete);
    };
    // 粘贴后没有真正发出去时清掉草稿：先确保微信回到前台并点中输入框，
    // 否则输入框里会一直留着一条没发出的消息
    const auto cleanupDraft = [&]() {
        if (WinUtil::ForegroundWindow() != hwnd) {
            for (int i = 0; i < 3 && WinUtil::ForegroundWindow() != hwnd; ++i) {
                WinUtil::BringToFront(hwnd);
                QThread::msleep(80);
            }
        }
        if (WinUtil::ForegroundWindow() != hwnd)
            return;
        WinUtil::ClickAt(box.x(), box.y());
        QThread::msleep(100);
        clearInput();
    };

    if (!manual) {
        // 自动回复优先级最高，清空输入框残留后再粘贴
        clearInput();
        if (!Pause(m_adv.clickDelayMs))
            return false;
    }
    inputBefore = WinUtil::GrabScreen(input);

    if (!WinUtil::SetClipboardText(text)) {
        EmitLog(QStringLiteral("[SEND] 剪贴板写入失败"));
        if (manual)
            emit SendDone(false, text, QStringLiteral("剪贴板写入失败"));
        return false;
    }
    restorer.clipboardUsed = true;
    if (!Pause(120))
        return false;
    WinUtil::KeyDown(kVkControl);
    WinUtil::KeyDown(kVkV);
    WinUtil::KeyUp(kVkV);
    WinUtil::KeyUp(kVkControl);
    if (!Pause(300)) {
        cleanupDraft();
        return false;
    }

    // 校验粘贴是否进入输入框，没变化就重试一次
    QImage inputAfter = WinUtil::GrabScreen(input);
    if (inputAfter.size() == inputBefore.size() && ImageDiffPercent(inputBefore, inputAfter) < 0.5) {
        EmitLog(QStringLiteral("[SEND] 输入框没有反应，重试一次"));
        WinUtil::ClickAt(box.x(), box.y());
        if (!Pause(m_adv.clickDelayMs)) {
            cleanupDraft();
            return false;
        }
        if (!manual)
            clearInput();  // 重试前先清空，避免粘贴两次把内容叠起来
        WinUtil::KeyDown(kVkControl);
        WinUtil::KeyDown(kVkV);
        WinUtil::KeyUp(kVkV);
        WinUtil::KeyUp(kVkControl);
        if (!Pause(300)) {
            cleanupDraft();
            return false;
        }
        inputAfter = WinUtil::GrabScreen(input);
        if (ImageDiffPercent(inputBefore, inputAfter) < 0.5) {
            EmitLog(QStringLiteral("[SEND] 输入框未响应，取消发送"));
            // 不发就别把文字留在输入框里
            if (!manual)
                cleanupDraft();
            if (manual)
                emit SendDone(false, text, QStringLiteral("输入框未响应"));
            return false;
        }
    }

    // 按回车前先确认微信仍在前台并重新点一下输入框，保证焦点落在输入栏；
    // 焦点不在输入框时回车会被吞掉或打到其他窗口
    const auto focusInputForSend = [&]() -> bool {
        if (WinUtil::ForegroundWindow() != hwnd) {
            for (int i = 0; i < 6 && WinUtil::ForegroundWindow() != hwnd; ++i) {
                WinUtil::BringToFront(hwnd);
                if (!Pause(120))
                    return false;
            }
        }
        if (WinUtil::ForegroundWindow() != hwnd) {
            EmitLog(QStringLiteral("[SEND] 发送前微信未切到前台，未按回车"));
            return false;
        }
        WinUtil::ClickAt(box.x(), box.y());
        return Pause(120);
    };
    const auto sendEnter = [&]() -> bool {
        if (!focusInputForSend())
            return false;
        WinUtil::KeyDown(kVkReturn);
        WinUtil::KeyUp(kVkReturn);
        return Pause(qMax(0, m_config.sendWaitMs));
    };
    const auto inputIsEmpty = [&](const QImage &shot) {
        // 优先和本次粘贴前的空输入框比对；若残留草稿导致基准不可靠，
        // 再和上次发送成功后记录的空输入框比对，避免已发出却误判成未发送；
        // 阈值放宽到 1% 以容忍输入框光标闪烁等轻微差异
        if (inputBefore.size() == shot.size()
            && ImageDiffPercent(inputBefore, shot) < 1.0)
            return true;
        return !m_inputEmpty.isNull() && m_inputEmpty.size() == shot.size()
               && ImageDiffPercent(m_inputEmpty, shot) < 1.0;
    };
    if (!sendEnter()) {
        cleanupDraft();
        if (manual)
            emit SendDone(false, text, QStringLiteral("未能发送，已清空输入框"));
        return false;
    }
    // 发送成功的唯一标准：输入框回到粘贴前的空态。
    // 第一次回车偶尔会被输入法或焦点吞掉，没清空时再按一次回车；
    // 仍未清空就清掉草稿并按失败处理，绝不把未发送内容留在输入框
    QImage inputPost = WinUtil::GrabScreen(input);
    if (!inputIsEmpty(inputPost)) {
        if (!Pause(200)) {
            cleanupDraft();
            return false;
        }
        if (!sendEnter()) {
            cleanupDraft();
            if (manual)
                emit SendDone(false, text, QStringLiteral("未能发送，已清空输入框"));
            return false;
        }
        inputPost = WinUtil::GrabScreen(input);
    }
    if (!inputIsEmpty(inputPost)) {
        EmitLog(QStringLiteral("[SEND] 输入框仍有内容，判定未发出，已清空草稿"));
        cleanupDraft();
        if (manual)
            emit SendDone(false, text, QStringLiteral("未能发送，已清空输入框"));
        return false;
    }
    // 发送成功的空输入框作为下次判断“是否有草稿”的基准；
    // 此时消息已经发出，即使收到停止请求也要正常记账，避免重复发送
    Pause(200);
    m_inputEmpty = WinUtil::GrabScreen(input);
    // 刚发出的气泡会让消息区变化，下一轮差分时用回声过滤掉
    m_baselinePending = true;
    m_startupBaseline = false;

    RecordOwnMessage(m_chat, text);
    m_recentSent.append(qMakePair(QDateTime::currentMSecsSinceEpoch(), text));
    while (m_recentSent.size() > qMax(1, m_config.recentSentLimit))
        m_recentSent.removeFirst();

    // 发送过程会占住采集线程，耗时过长说明等待参数设得太保守
    const qint64 costMs = QDateTime::currentMSecsSinceEpoch() - sendStart;
    if (costMs > 1500)
        EmitLog(QStringLiteral("[SEND] 本次发送耗时 %1ms，期间暂停采集，可调小发送等待").arg(costMs));

    EmitLog(QStringLiteral("[SEND] %1 %2").arg(autoName.isEmpty() ? QStringLiteral("手动") : autoName,
                                               text.left(20)));
    // 发完立刻允许扫描下一个未读会话，不用等扫描节流
    m_lastListScan = 0;
    // 当前会话已经回过，清掉离开时记下的待回消息
    m_pendingReplies.remove(ChatStoreKey(m_chat));
    m_pendingRepliesAt.remove(ChatStoreKey(m_chat));
    EmitStats();
    if (manual)
        emit SendDone(true, text, QString());
    return true;
}

void BridgeCore::SendTextNow(const QString &text)
{
    if (text.trimmed().isEmpty())
        return;
    const QString chat = ResolveChatName(true);
    if (!ChatAllowed(chat)) {
        EmitLog(QStringLiteral("[SKIP] 当前会话不在白名单，等待确认"));
        emit SendConfirmRequired(chat.trimmed().isEmpty() ? QStringLiteral("当前窗口") : chat,
                                 text);
        return;
    }
    if (SendOne(text, QString(), true)) {
        ClearPendingReplies();
        EmitStats();
    }
}

void BridgeCore::SendTextNowConfirmed(const QString &text)
{
    if (SendOne(text, QString(), true)) {
        ClearPendingReplies();
        EmitStats();
    }
}

QString BridgeCore::ResolveChatName(bool refresh)
{
    if (!refresh && !m_chat.trimmed().isEmpty())
        return m_chat;
    const WId hwnd = CachedWechatWindow();
    if (!hwnd)
        return refresh ? QString() : m_chat;
    // 先让微信窗口露出来，避免控制台挡住标题
    if (WinUtil::IsMinimized(hwnd))
        WinUtil::RestoreWindow(hwnd);
    WinUtil::BringToFront(hwnd);
    if (!Pause(250))
        return refresh ? QString() : m_chat;
    WinRect win;
    if (!WinUtil::WindowRectOf(hwnd, &win))
        return refresh ? QString() : m_chat;
    WinRect msg;
    WinRect head;
    QPoint box;
    LayoutRegions(win, m_layout, &msg, &head, &box);
    QString error;
    if (!m_ocr.Ready() && !m_ocr.Init(&error))
        return refresh ? QString() : m_chat;
    QVector<OcrRow> rows;
    QString flat;
    if (!m_ocr.Recognize(WinUtil::GrabScreen(head), &rows, &flat, &error))
        return refresh ? QString() : m_chat;
    QString chat = MessageParser::Tidy(flat);
    static const QRegularExpression spaces(QStringLiteral("\\s+"));
    chat.replace(spaces, QStringLiteral(" "));
    chat = CleanChatTitle(chat).left(24);
    if (!chat.isEmpty())
        m_chat = chat;
    return chat;
}

void BridgeCore::ReceiveSkipped(const QString &chat, int consumed, const QString &reason)
{
    if (consumed > 0) {
        m_outstanding = qMax(0, m_outstanding - consumed);
        if (m_outstanding == 0)
            m_outstandingSince = 0;
        // 模型判定这批消息不用回：只清掉它消费的批次，后来才到的新消息不能被一起清掉
        ConsumePendingBatches(chat, consumed);
    }
    EmitStats();
    const QString why = reason.trimmed().isEmpty() ? QStringLiteral("模型判断不需要回应")
                                                   : reason.trimmed();
    EmitLog(QStringLiteral("[model] 「%1」不回复：%2").arg(chat, why));
}

void BridgeCore::ReceiveReply(const QString &chat, const QString &text, int consumed)
{
    if (consumed == 0)
        m_introInFlight = false;
    if (consumed > 0) {
        m_outstanding = qMax(0, m_outstanding - consumed);
        if (m_outstanding == 0)
            m_outstandingSince = 0;
    }
    EmitStats();
    if (!m_running) {
        EmitLog(QStringLiteral("[SKIP] 监控未运行，回复丢弃"));
        if (consumed > 0)
            emit ReplyOutcome(chat, text, false);
        if (consumed == 0) {
            m_introTriedChat = chat;
            m_introTriedAt = QDateTime::currentMSecsSinceEpoch();
        }
        return;
    }
    if (text.isEmpty()) {
        if (consumed > 0) {
            // 从这次空结果开始重新计时，否则 pendingSince 很早时下一轮 Tick 会立刻重试
            m_retryAt = QDateTime::currentMSecsSinceEpoch();
            EmitLog(QStringLiteral("[model] 「%1」这次没生成回复，稍后重试").arg(chat));
        } else {
            m_introTriedChat = chat;
            m_introTriedAt = QDateTime::currentMSecsSinceEpoch();
        }
        return;
    }
    ReloadLayoutIfNeeded();
    if (consumed > 0) {
        // 白名单/运行状态是终态限制；会话标题暂时不可信或已切换则交给排队发送，
        // 由 FlushOutbox 在确认当前会话后再发，避免一次 OCR 抖动就把回复丢掉
        if (!CanSend(chat)) {
            emit ReplyOutcome(chat, text, false);
            return;
        }
    } else {
        // 自我介绍只发一次，且只发到白名单会话
        // 模型一般会带回会话名，直接核对即可，省掉一次截图 OCR 和抢前台
        QString target = chat.trimmed();
        if (target.isEmpty() || target == QStringLiteral("当前窗口")) {
            // 用已知的当前会话名，不调用 ResolveChatName 把微信切到前台，
            // 否则用户在其他窗口输入时会被抢走焦点
            target = m_chat;
            if (target.isEmpty()) {
                m_introTriedChat = chat;
                m_introTriedAt = QDateTime::currentMSecsSinceEpoch();
                return;
            }
        } else if (!SameChat(target)) {
            EmitLog(QStringLiteral("[SKIP] 已切换会话，自我介绍未发送"));
            m_introTriedChat = target;
            m_introTriedAt = QDateTime::currentMSecsSinceEpoch();
            return;
        }
        if (!CanSend(target)) {
            m_introTriedChat = target;
            m_introTriedAt = QDateTime::currentMSecsSinceEpoch();
            return;
        }
        if (m_memory.IntroSent(target)) {
            EmitLog(QStringLiteral("[SKIP] 该会话已做过自我介绍"));
            return;
        }
    }
    // 用目标会话名排队：真正发送时会复核当前会话是不是它
    QueueReply(consumed > 0 ? chat : m_chat, text, consumed);
}

// 主人在界面私聊下的即时传话：只校验白名单，入发送队列。
// 程序不主动抢微信窗口切会话（会干扰主人操作），等你切到目标群的瞬间自动发出。
void BridgeCore::ReceiveDirective(const QString &chat, const QString &text)
{
    const QString body = text.trimmed();
    const QString target = chat.trimmed();
    if (body.isEmpty() || target.isEmpty())
        return;
    if (!ChatAllowed(target)) {
        EmitLog(QStringLiteral("[directive] 目标不在白名单，传话取消：%1").arg(target));
        emit DirectiveFailed(target, QStringLiteral("目标不在白名单"));
        return;
    }
    if (!m_running) {
        EmitLog(QStringLiteral("[directive] 监控未运行，传话未入队：%1").arg(target));
        emit DirectiveFailed(target, QStringLiteral("监控未运行"));
        return;
    }
    const QString canon = MessageParser::CanonicalChat(target, CachedConfig().allowedChats);
    // 同一目标的同一条内容只排一次
    for (int i = 0; i < m_outbox.size(); ++i) {
        if (m_outbox.at(i).directive && m_outbox.at(i).chat == canon
            && m_outbox.at(i).text == body)
            return;
    }
    Outgoing item;
    item.chat = canon;
    item.text = body;
    item.consumed = 0;
    // 传话是主人明确指令，不跟随“自动回复”开关，始终按回车发出
    item.directive = true;
    item.since = QDateTime::currentMSecsSinceEpoch();
    m_outbox.append(item);
    EmitLog(QStringLiteral("[directive] 传话已排队，切到「%1」后自动发出：")
                .arg(canon) + body.left(30));
    // 如果当前正好就在目标会话，马上走一次发送
    FlushOutbox();
}

// 自我介绍生成失败：退避 60 秒，避免每轮都占用模型、把正常回复挤掉
void BridgeCore::OnIntroFailed(const QString &chat)
{
    m_introTriedChat = chat;
    m_introTriedAt = QDateTime::currentMSecsSinceEpoch();
    m_introInFlight = false;
    EmitLog(QStringLiteral("[INTRO] 自我介绍生成失败，60 秒内不重试"));
}
