#include "messageparser.h"

#include <QCryptographicHash>
#include <QRegularExpression>
#include <QVector>
#include <algorithm>

namespace
{
// OCR 判定参数，由 BridgeCore 启动时从配置注入
MessageParser::Tuning g_tuning;

struct Block
{
    QString side;
    QStringList lines;
    // 每一行对应的字高，用来区分正文和字号更小的引用框
    QList<double> fonts;
    double y1 = 0;
    // 气泡首行的左边界，用于识别同一气泡的折行
    double x0 = 0;
    QString sender;
    // 撤回提示等独立系统行，不与前后气泡合并
    bool standalone = false;
};

// 去掉名称前的编号噪声
QString StripLeadingNameNoise(const QString &text)
{
    int i = 0;
    while (i < text.size()) {
        const QChar c = text.at(i);
        if (c.isSpace() || c == QLatin1Char('0') || c == QLatin1Char('O') || c == QLatin1Char('o'))
            ++i;
        else
            break;
    }
    return text.mid(i).trimmed();
}

bool HasCjkOrLatin(const QString &text)
{
    static const QRegularExpression re(QStringLiteral("[\\x{4e00}-\\x{9fff}A-Za-z]"));
    return re.match(text).hasMatch();
}

// 字号比较用文字自身的字体高度，不用带上下留白的检测框高度
double RowFontHeight(const OcrRow &row)
{
    return row.textHeight > 0 ? row.textHeight : (row.y1 - row.y0);
}

// 纯英文文本的墨迹高度受字母形状影响很大：有大写/上伸字母且带下伸字母（如 Lyric）
// 时墨迹跨度接近整个 em，甚至比同字号中文还高；全是 x 高度小写字母时又只有一半左右。
// 这里按字母构成估算 em 高度，再折算成与中文墨迹可比的字高，供昵称字号判断使用。
double ComparableFontHeight(const OcrRow &row)
{
    const double height = RowFontHeight(row);
    if (height <= 0)
        return height;
    static const QRegularExpression cjk(QStringLiteral("[\\x{4e00}-\\x{9fff}]"));
    static const QRegularExpression latin(QStringLiteral("[A-Za-z]"));
    if (cjk.match(row.text).hasMatch() || !latin.match(row.text).hasMatch())
        return height;
    bool hasTall = false;
    bool hasDescender = false;
    const QString tall = QStringLiteral("bdfhklt");
    const QString descender = QStringLiteral("gjpqy");
    for (int i = 0; i < row.text.size(); ++i) {
        const QChar c = row.text.at(i);
        if (c.isUpper() || tall.contains(c))
            hasTall = true;
        else if (descender.contains(c))
            hasDescender = true;
    }
    // 常见字体：大写/上伸约 0.72em，x 高度约 0.50em，下伸约 0.20em；中文墨迹约 0.80em
    const double emSpan = (hasTall ? 0.72 : 0.50) + (hasDescender ? 0.20 : 0.0);
    return height / emSpan * 0.80;
}

// 去掉空白和标点，OCR 的标点抖动不应该影响回声判断
QString EchoKey(const QString &text)
{
    QString out;
    out.reserve(text.size());
    for (int i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (c.isLetterOrNumber())
            out.append(c);
    }
    return out;
}

// 在 key 里找 sentKey 的最长连续公共片段。
// OCR 会读错一两个字，所以不能要求完全相等；命中比例够高就认为这段是自己发的。
bool FindEchoSpan(const QString &key, const QString &sentKey, int *start, int *len)
{
    if (key.isEmpty() || sentKey.size() < 2)
        return false;
    const int exact = key.indexOf(sentKey);
    if (exact >= 0) {
        *start = exact;
        *len = sentKey.size();
        return true;
    }
    if (sentKey.size() < 4)
        return false;
    const int n = key.size();
    const int m = sentKey.size();
    // 自己那句比整段新内容长太多时不可能达到命中比例，提前返回省掉 DP
    if (m > int(n / g_tuning.echoSimilarity) + 4)
        return false;
    QVector<int> prev(m + 1, 0);
    QVector<int> cur(m + 1, 0);
    int best = 0;
    int bestEnd = 0;
    int bestJ = 0;
    for (int i = 1; i <= n; ++i) {
        for (int j = 1; j <= m; ++j) {
            if (key.at(i - 1) == sentKey.at(j - 1)) {
                cur[j] = prev.at(j - 1) + 1;
                if (cur.at(j) > best) {
                    best = cur.at(j);
                    bestEnd = i;
                    bestJ = j;
                }
            } else {
                cur[j] = 0;
            }
        }
        prev = cur;
    }
    if (best < qMax(4, int(sentKey.size() * g_tuning.echoSimilarity)))
        return false;
    // 把命中片段扩展成整句：按命中段在原文里的偏移，把前后没被 OCR 读对的字也算进去
    const int runStart = bestEnd - best;
    const int offset = bestJ - best;
    *start = qMax(0, runStart - offset);
    *len = qMin(n, bestEnd + (m - bestJ)) - *start;
    return *len > 0;
}
}

void MessageParser::SetTuning(const Tuning &tuning)
{
    g_tuning = tuning;
}

bool MessageParser::RowLess(const OcrRow &a, const OcrRow &b)
{
    if (qAbs(a.y0 - b.y0) > 2.0)
        return a.y0 < b.y0;
    return a.x0 < b.x0;
}

QString MessageParser::Tidy(const QString &text)
{
    QString out = text;
    static const QRegularExpression betweenCjk(
        QStringLiteral("(?<=[\\x{4e00}-\\x{9fff}]) (?=[\\x{4e00}-\\x{9fff}])"));
    out.replace(betweenCjk, QString());
    static const QRegularExpression spaces(QStringLiteral("\\s+"));
    out.replace(spaces, QStringLiteral(" "));
    out = out.trimmed();

    static const QList<QPair<QString, QString> > fixes = {
        { QStringLiteral("一中元"), QStringLiteral("-中元") },
        { QStringLiteral("一孙"), QStringLiteral("-孙") },
        { QStringLiteral("目己"), QStringLiteral("自己") },
        { QStringLiteral("氵肖息"), QStringLiteral("消息") },
        { QStringLiteral("识另刂屏幂"), QStringLiteral("识别屏幕") },
        { QStringLiteral("亻 ．"), QStringLiteral("…") },
        { QStringLiteral("to ken"), QStringLiteral("token") }
    };
    for (int i = 0; i < fixes.size(); ++i)
        out.replace(fixes.at(i).first, fixes.at(i).second);
    return out;
}

QString MessageParser::NormalizeChatName(const QString &chat)
{
    static const QRegularExpression spaces(QStringLiteral("\\s+"));
    static const QRegularExpression unread(QStringLiteral("[（(]\\s*\\d+\\s*[)）]\\s*$"));
    QString out = chat.trimmed();
    while (out.endsWith(QChar(0x2026)))
        out.chop(1);
    out.remove(spaces);
    out.remove(unread);
    return out.trimmed();
}

QString MessageParser::ChatKey(const QString &chat)
{
    static const QRegularExpression spaces(QStringLiteral("\\s+"));
    static const QRegularExpression unread(QStringLiteral("[（(]\\s*\\d+\\s*[)）]?\\s*$"));
    static const QRegularExpression unreadOpen(QStringLiteral("[（(]\\s*\\d*$"));
    static const QRegularExpression tailPunct(QStringLiteral("[！!？?。，,、~～….．·:：;；]+$"));
    QString key = chat;
    key.remove(spaces);
    key.remove(unread);
    key.remove(unreadOpen);
    key.remove(tailPunct);
    return key;
}

bool MessageParser::ChatMatches(const QString &chat, const QStringList &entries)
{
    const QString key = ChatKey(chat);
    if (key.isEmpty())
        return false;
    for (int i = 0; i < entries.size(); ++i) {
        const QString entry = ChatKey(entries.at(i));
        if (entry.isEmpty())
            continue;
        if (key == entry)
            return true;
        // OCR 经常吞字或把群名截断，按开头互相包含即可匹配
        if (entry.size() >= 2 && key.startsWith(entry))
            return true;
        if (key.size() >= 2 && entry.startsWith(key))
            return true;
    }
    return false;
}

QString MessageParser::CanonicalChat(const QString &chat, const QStringList &entries)
{
    const QString key = ChatKey(chat);
    QString best;
    for (int i = 0; i < entries.size(); ++i) {
        const QString entry = ChatKey(entries.at(i));
        if (entry.isEmpty())
            continue;
        if (key == entry)
            return entry;
        if (entry.size() >= 2 && key.startsWith(entry) && entry.size() > best.size())
            best = entry;
    }
    return best.isEmpty() ? key : best;
}

QString MessageParser::MemoryFileName(const QString &chat)
{
    static const QRegularExpression illegal(QStringLiteral("[\\\\/:*?\"<>|\\s]+"));
    static const QRegularExpression unread(QStringLiteral("[(（]\\d+[)）]$"));
    QString key = chat.trimmed();
    key.remove(unread);
    const QString original = key;
    key.remove(illegal);
    if (key.isEmpty())
        key = QStringLiteral("session");
    // 名称被去字符或截断后可能撞名（如“张三 1”和“张三1”），加短哈希区分
    const bool changed = (key != original) || key.size() > 40;
    if (key.size() > 40)
        key = key.left(40);
    if (changed) {
        const QString hash = QString::fromLatin1(
            QCryptographicHash::hash(original.toUtf8(), QCryptographicHash::Md5).toHex().left(6));
        key += QLatin1Char('-') + hash;
    }
    return key;
}

QString MessageParser::CoreChars(const QString &text)
{
    QString out;
    out.reserve(text.size());
    for (int i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (c.isLetterOrNumber())
            out.append(c);
    }
    return out;
}

QString MessageParser::LooksLikeName(const QString &text, double rowHeight, double medHeight)
{
    QString t = StripLeadingNameNoise(text.trimmed());
    if (t.isEmpty() || t.size() > 14)
        return QString();

    static const QString bad = QStringLiteral("，。！？、…「」（）():：|\"'");
    for (int i = 0; i < t.size(); ++i) {
        if (bad.contains(t.at(i)))
            return QString();
    }

    QString core = t;
    static const QRegularExpression spaces(QStringLiteral("\\s+"));
    core.remove(spaces);
    if (core.isEmpty() || core.size() > 10)
        return QString();

    // 强特征昵称（历史数据里的“姓名-中元 / 金额”写法）不受字号限制
    static const QRegularExpression yuanSuffix(QStringLiteral("[-\\x{ff0d}]?\\x{4e2d}\\x{5143}$"));
    static const QRegularExpression numberSuffix(QStringLiteral("\\d\\.\\d+$"));
    if (yuanSuffix.match(core).hasMatch() || numberSuffix.match(core).hasMatch())
        return core;

    // 普通群昵称：微信里昵称字号小于正文，但实际渲染后高度差只有约 5%~12%，
    // 上限放宽到正文高度的 96%，再由“紧贴正文左上方且字号小于下方正文”的位置判断兜底
    if (rowHeight <= 0 || medHeight <= 0)
        return QString();
    const double nameMaxRatio = qBound(0.85, g_tuning.nicknameMaxRatio, 0.99);
    if (rowHeight > medHeight * nameMaxRatio || rowHeight < medHeight * g_tuning.rowMin)
        return QString();

    // 允许单字昵称（如“凯”）：是否真是昵称由字号和上方位置再确认
    static const QRegularExpression plain(
        QStringLiteral("^[\\x{4e00}-\\x{9fff}A-Za-z][\\x{4e00}-\\x{9fff}A-Za-z_·\\-\\x{ff0d} ]{0,9}$"));
    if (!plain.match(t).hasMatch() || core.contains(QRegularExpression(QStringLiteral("\\d"))))
        return QString();

    static const QStringList chatter = {
        QStringLiteral("好的"), QStringLiteral("好吧"), QStringLiteral("好啊"),
        QStringLiteral("收到"), QStringLiteral("在吗"), QStringLiteral("在不在"),
        QStringLiteral("晚安"), QStringLiteral("早安"), QStringLiteral("谢谢"),
        QStringLiteral("可以"), QStringLiteral("不行"), QStringLiteral("没事"),
        QStringLiteral("没关系"), QStringLiteral("知道"), QStringLiteral("明白"),
        QStringLiteral("辛苦"), QStringLiteral("怎么"), QStringLiteral("为什么"),
        QStringLiteral("是的"), QStringLiteral("对啊"), QStringLiteral("是吗"),
        QStringLiteral("没有"), QStringLiteral("有事"), QStringLiteral("稍等"),
        QStringLiteral("等我"), QStringLiteral("你说"), QStringLiteral("然后"),
        QStringLiteral("在干"), QStringLiteral("吃了"), QStringLiteral("来了"),
        QStringLiteral("马上"), QStringLiteral("等下"), QStringLiteral("哈哈"),
        QStringLiteral("呵呵"), QStringLiteral("嗯嗯"), QStringLiteral("哦哦")
    };
    if (chatter.contains(core))
        return QString();
    // 昵称通常不以语气词结尾
    static const QString tailParticles = QStringLiteral("的了吗呢吧啊呀哦嗯哈嘛啦");
    if (tailParticles.contains(core.at(core.size() - 1)))
        return QString();
    return core;
}

bool MessageParser::LooksLikeFiles(const QString &text)
{
    static const QRegularExpression re(
        QStringLiteral("\\.(rar|7z|zip|docx?|xlsx?|pptx?|gz|tgz|bat|exe|dll|cid|md|csv|pdf)\\b"),
        QRegularExpression::CaseInsensitiveOption);
    int count = 0;
    QRegularExpressionMatchIterator it = re.globalMatch(text);
    while (it.hasNext()) {
        it.next();
        ++count;
        if (count >= 3)
            return true;
    }
    return false;
}

double MessageParser::Similarity(const QString &a, const QString &b)
{
    if (a.isEmpty() && b.isEmpty())
        return 1.0;
    if (a.isEmpty() || b.isEmpty())
        return 0.0;
    const int n = a.size();
    const int m = b.size();
    QVector<int> prev(m + 1);
    QVector<int> cur(m + 1);
    for (int j = 0; j <= m; ++j)
        prev[j] = j;
    for (int i = 1; i <= n; ++i) {
        cur[0] = i;
        for (int j = 1; j <= m; ++j) {
            const int cost = (a.at(i - 1) == b.at(j - 1)) ? 0 : 1;
            int best = prev[j] + 1;
            if (cur[j - 1] + 1 < best)
                best = cur[j - 1] + 1;
            if (prev[j - 1] + cost < best)
                best = prev[j - 1] + cost;
            cur[j] = best;
        }
        prev = cur;
    }
    return 1.0 - double(prev[m]) / double(qMax(n, m));
}

QString MessageParser::Format(const QList<OcrRow> &rows, double width, int groupHint)
{
    if (rows.isEmpty())
        return QString();

    QVector<double> heights;
    QVector<double> fontHeights;
    heights.reserve(rows.size());
    fontHeights.reserve(rows.size());
    for (int i = 0; i < rows.size(); ++i) {
        heights.append(rows.at(i).y1 - rows.at(i).y0);
        fontHeights.append(ComparableFontHeight(rows.at(i)));
    }
    std::sort(heights.begin(), heights.end());
    std::sort(fontHeights.begin(), fontHeights.end());
    double medHeight = heights.at(heights.size() / 2);
    if (medHeight <= 0)
        medHeight = 20;
    // 正文文字高度用 75 分位估计：昵称占比很高时，中位数会被昵称拉低
    const double bodyHeight = fontHeights.at(
        qBound(0, int(fontHeights.size() * 3 / 4), int(fontHeights.size()) - 1));

    const double leftEdge = width * g_tuning.leftEdge;
    const double rightEdge = width * g_tuning.rightEdge;
    static const QStringList junk = {
        QStringLiteral("长按鼠标"), QStringLiteral("语音输入"), QStringLiteral("发送"),
        QStringLiteral("按住说话"), QStringLiteral("无法发送")
    };
    static const QRegularExpression glued(
        QStringLiteral("^[\\s0Oo]*([\\x{4e00}-\\x{9fff}A-Za-z]{2,10}\\s*"
                       "(?:[-\\x{ff0d}]?\\s*\\x{4e2d}\\x{5143}|\\d\\.\\d+)?)\\s+(.+)$"));

    // 群昵称一定紧挨着对应正文的左上方：下方要有字号更大的消息行，间距很小且左边界基本对齐。
    // 用位置关系兜底，避免正文里的短句仅因行高波动被当成昵称吞掉。
    const auto followedByBody = [&](int index, const OcrRow &row, double *belowFont) {
        const double rowCenter = (row.y0 + row.y1) / 2.0;
        const double rowHeight = qMax(1.0, row.y1 - row.y0);
        const OcrRow *below = nullptr;
        double bestGap = 1e9;
        for (int j = 0; j < rows.size(); ++j) {
            if (j == index)
                continue;
            const OcrRow &cand = rows.at(j);
            const QString t = Tidy(cand.text);
            if (t.isEmpty() || junk.contains(t))
                continue;
            const double candCenter = (cand.y0 + cand.y1) / 2.0;
            if (candCenter <= rowCenter + rowHeight * 0.15)
                continue;
            const double gap = cand.y0 - row.y1;
            if (gap < -rowHeight * 1.5)
                continue;
            if (gap < bestGap) {
                bestGap = gap;
                below = &cand;
            }
        }
        if (!below)
            return false;
        // 昵称与正文之间实际还有一小段气泡留白，约为扩展框高度的 0.9 倍
        if (bestGap > medHeight * g_tuning.nicknameGapFactor)
            return false;
        if (row.x0 < below->x0 - medHeight * 1.5 || row.x0 > below->x0 + medHeight * 0.75)
            return false;
        if (belowFont)
            *belowFont = ComparableFontHeight(*below);
        return true;
    };

    QList<Block> blocks;
    QString sender;

    for (int i = 0; i < rows.size(); ++i) {
        const OcrRow &row = rows.at(i);
        QString text = Tidy(row.text);
        if (text.isEmpty())
            continue;
        bool isJunk = false;
        for (int j = 0; j < junk.size(); ++j) {
            // 只丢弃整行恰好是界面按钮/提示的文本，
            // 不能用包含判断，否则正文里出现“发送”等词的消息会被整条吞掉
            if (text == junk.at(j)) {
                isJunk = true;
                break;
            }
        }
        if (isJunk)
            continue;

        // 微信撤回提示居中显示，不按左右气泡归属，也不和前后消息拼在一起；
        // 根据提示前缀区分是自己撤回还是对方撤回
        static const QRegularExpression recallRe(QStringLiteral("^(.{0,20}?)撤回了一条消息"));
        const QRegularExpressionMatch recallMatch = recallRe.match(text);
        if (recallMatch.hasMatch()) {
            QString who = recallMatch.captured(1);
            static const QRegularExpression spaces(QStringLiteral("\\s+"));
            who.remove(spaces);
            Block recall;
            recall.standalone = true;
            recall.x0 = row.x0;
            recall.y1 = row.y1;
            recall.lines.append(QStringLiteral("撤回了一条消息"));
            if (who == QStringLiteral("你") || who == QStringLiteral("我")) {
                recall.side = QStringLiteral("R");
            } else {
                recall.side = QStringLiteral("L");
                if (groupHint != 0 && !who.isEmpty() && who != QStringLiteral("对方")) {
                    // 群聊里其他人的撤回提示通常带昵称
                    recall.sender = who;
                }
            }
            blocks.append(recall);
            continue;
        }

        const double leftDistance = row.x0;
        const double rightDistance = width - row.x1;
        QString side = QStringLiteral("?");
        // 气泡靠左还是靠右，看它到左右边缘的距离谁明显更小：
        // 贴边阈值覆盖常规布局；比例兜底覆盖长消息气泡（宽度接近可用区一半、右侧还要留出头像）
        if (rightDistance < rightEdge || rightDistance * 1.35 < leftDistance)
            side = QStringLiteral("R");
        else if (leftDistance < leftEdge || leftDistance * 1.35 < rightDistance)
            side = QStringLiteral("L");

        // 群聊昵称行必须先单独识别，避免被下面的“同气泡续行”逻辑拼进上一条消息
        bool messageStart = false;
        if (side == QStringLiteral("L") && groupHint != 0) {
            const double rowFont = ComparableFontHeight(row);
            const QString name = LooksLikeName(text, rowFont, bodyHeight);
            double belowFont = 0;
            const QRegularExpressionMatch match = glued.match(text);
            // 字号判断外再确认真实位置：昵称必须紧贴在正文左上方，并且比紧邻下方那行正文更小
            if (!name.isEmpty() && followedByBody(i, row, &belowFont)
                && belowFont > rowFont * g_tuning.nicknameBelowRatio) {
                sender = name;
                continue;
            }
            // 像昵称但没有紧邻的正文：通常是表情、图片、语音这类没有文字的媒体消息留下的昵称行。
            // 表情内容不识别，这种只剩昵称的记录直接忽略，避免把昵称当成上一位发送者说的话
            if (!name.isEmpty() && !match.hasMatch())
                continue;
            if (match.hasMatch()) {
                // 粘连行同时包含昵称和正文，行高更接近正文字号；直接拿行高当字号判据会被误拒，
                // 改用正文字高的 0.8 倍走昵称语义过滤（排除口头语、语气词结尾等）
                const double gluedHeight = qMax(1.0, bodyHeight * 0.8);
                const QString gluedName = LooksLikeName(match.captured(1), gluedHeight, bodyHeight);
                if (!gluedName.isEmpty()) {
                    sender = gluedName;
                    text = match.captured(2).trimmed();
                    messageStart = true;
                }
            }
        }

        // 同一个气泡里的折行：文字左边界一致、行距紧凑，不管这一行自身偏左还是偏右
        // （自己发的长消息末尾只有几个字时，单看这一行会显得偏左）都归入上一个气泡
        if (!messageStart && HasCjkOrLatin(text) && !blocks.isEmpty()) {
            Block &last = blocks[blocks.size() - 1];
            const double lineGap = row.y0 - last.y1;
            if (!last.standalone && lineGap >= 0 && lineGap < medHeight * 0.95
                && qAbs(row.x0 - last.x0) <= qMax(10.0, medHeight * 0.7)) {
                last.lines.append(text);
                last.fonts.append(ComparableFontHeight(row));
                last.y1 = row.y1;
                continue;
            }
        }

        if (side == QStringLiteral("?")) {
            if (!blocks.isEmpty() && !blocks.at(blocks.size() - 1).standalone
                && (row.y0 - blocks.at(blocks.size() - 1).y1) < medHeight * 1.6) {
                Block &last = blocks[blocks.size() - 1];
                last.lines.append(text);
                last.fonts.append(ComparableFontHeight(row));
                last.y1 = row.y1;
            }
            continue;
        }

        if (!HasCjkOrLatin(text))
            continue;

        int prevLength = 0;
        if (!blocks.isEmpty()) {
            const QStringList &prevLines = blocks.at(blocks.size() - 1).lines;
            for (int j = 0; j < prevLines.size(); ++j)
                prevLength += prevLines.at(j).size();
        }
        const double gap = (prevLength >= 60) ? medHeight * 0.8 : medHeight * 1.35;

        if (!blocks.isEmpty() && !blocks.at(blocks.size() - 1).standalone
            && blocks.at(blocks.size() - 1).side == side
            && (row.y0 - blocks.at(blocks.size() - 1).y1) < gap) {
            Block &last = blocks[blocks.size() - 1];
            last.lines.append(text);
            last.fonts.append(ComparableFontHeight(row));
            last.y1 = row.y1;
        } else {
            Block block;
            block.side = side;
            block.lines.append(text);
            block.fonts.append(ComparableFontHeight(row));
            block.x0 = row.x0;
            block.y1 = row.y1;
            block.sender = sender;
            blocks.append(block);
        }
    }

    QStringList output;
    for (int i = 0; i < blocks.size(); ++i) {
        const Block &block = blocks.at(i);
        // 引用固定在气泡正文下方：从正文下面新起一行，开头是「原发言人：原话」，
        // 字体比正文小一号；引用原话折行后的续行没有昵称前缀，也算引用。
        // 从正文之后按顺序找第一条符合条件的行，找到后它到最后一行都算引用
        QStringList bodyLines;
        QStringList quoteLines;
        if (block.lines.size() >= 2) {
            double maxFont = 0;
            for (int j = 0; j < block.fonts.size(); ++j)
                maxFont = qMax(maxFont, block.fonts.at(j));
            int quoteStart = -1;
            for (int j = 1; j < block.lines.size(); ++j) {
                const QString line = block.lines.at(j).trimmed();
                const double font = block.fonts.value(j, 0);
                if (maxFont <= 0 || font <= 0 || font >= maxFont * 0.96)
                    continue;
                int sep = line.indexOf(QChar(0xFF1A));
                if (sep <= 0 || sep > 14)
                    sep = line.indexOf(QLatin1Char(':'));
                if (sep <= 0 || sep > 14 || sep + 1 >= line.size())
                    continue;
                const QString speaker = line.left(sep).trimmed();
                const QString content = line.mid(sep + 1).trimmed();
                if (!content.isEmpty()
                    && !LooksLikeName(speaker, font, bodyHeight).isEmpty()) {
                    quoteStart = j;
                    break;
                }
            }
            if (quoteStart > 0) {
                for (int j = 0; j < quoteStart; ++j)
                    bodyLines.append(block.lines.at(j).trimmed());
                for (int j = quoteStart; j < block.lines.size(); ++j)
                    quoteLines.append(block.lines.at(j).trimmed());
            } else {
                for (int j = 0; j < block.lines.size(); ++j)
                    bodyLines.append(block.lines.at(j).trimmed());
            }
        } else {
            for (int j = 0; j < block.lines.size(); ++j)
                bodyLines.append(block.lines.at(j).trimmed());
        }
        const QString body = bodyLines.join(QLatin1Char(' ')).trimmed();
        const QString quote = quoteLines.join(QLatin1Char(' ')).trimmed();
        if (body.isEmpty() && quote.isEmpty())
            continue;
        QString prefix;
        if (block.side == QStringLiteral("R"))
            prefix = QStringLiteral("我：");
        else
            prefix = (block.sender.isEmpty() ? QStringLiteral("对方") : block.sender) + QStringLiteral("：");
        QString content = body;
        if (!quote.isEmpty()) {
            const QString marker = QStringLiteral("（引用 %1）").arg(quote);
            content = content.isEmpty() ? marker : content + marker;
        }
        output.append(prefix + content);
    }
    return output.join(QLatin1Char('\n'));
}

QString MessageParser::NewTail(const QString &oldText, const QString &newText)
{
    if (oldText.isEmpty())
        return newText;
    if (newText == oldText || newText.trimmed().isEmpty())
        return QString();

    const auto squeeze = [](const QString &line) {
        static const QRegularExpression sp(QStringLiteral("\\s+"));
        QString out = line.trimmed();
        out.remove(sp);
        return out;
    };
    const auto isSelfLine = [](const QString &line) {
        return line.trimmed().startsWith(QStringLiteral("我："));
    };
    const auto bodyKey = [&](const QString &line) {
        QString body = line.trimmed();
        int sep = body.indexOf(QChar(0xFF1A));
        if (sep <= 0 || sep > 24)
            sep = body.indexOf(QLatin1Char(':'));
        if (sep > 0 && sep <= 24)
            body = body.mid(sep + 1);
        return squeeze(body);
    };

    const QStringList oldLines = oldText.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    const QStringList newLines = newText.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    if (oldLines.isEmpty())
        return newText;
    if (newLines.isEmpty())
        return QString();

    const auto speakerKey = [&](const QString &line) {
        QString head = line.trimmed();
        int sep = head.indexOf(QChar(0xFF1A));
        if (sep <= 0 || sep > 24)
            sep = head.indexOf(QLatin1Char(':'));
        if (sep <= 0 || sep > 24)
            return QString();
        return squeeze(head.left(sep));
    };
    // 两行是否算同一条旧内容：左右归属必须一致；群聊里昵称识别不稳定
    // （一侧被识别成占位“对方”）时按正文比较，避免昵称抖动把旧消息当成新消息。
    // 同时要求正文长度接近，避免短旧行匹配到包含它的更长新行上导致新消息被吞
    const auto lineScore = [&](const QString &a, const QString &b) {
        const bool selfA = isSelfLine(a);
        const bool selfB = isSelfLine(b);
        if (selfA != selfB)
            return 0.0;
        if (!selfA) {
            const QString sa = speakerKey(a);
            const QString sb = speakerKey(b);
            const bool placeholderA = sa.isEmpty() || sa == QStringLiteral("对方");
            const bool placeholderB = sb.isEmpty() || sb == QStringLiteral("对方");
            if (!placeholderA && !placeholderB && sa != sb)
                return 0.0;
        }
        const QString ka = bodyKey(a);
        const QString kb = bodyKey(b);
        if (ka.isEmpty() || kb.isEmpty())
            return 0.0;
        const int shorter = qMin(ka.size(), kb.size());
        const int longer = qMax(ka.size(), kb.size());
        if (shorter * 100 < longer * 60)
            return 0.0;
        return Similarity(ka, kb);
    };
    const auto similarLine = [&](const QString &a, const QString &b) {
        return lineScore(a, b) >= 0.62;
    };
    // 同一个气泡被重新折成多行时，其中一行只是旧内容的片段（只用于兜底路径）
    const auto fragmentOf = [&](const QString &line, const QString &oldLine) {
        if (isSelfLine(line) != isSelfLine(oldLine))
            return false;
        if (isSelfLine(line))
            return false;
        const QString body = bodyKey(line);
        const QString oldBody = bodyKey(oldLine);
        return !body.isEmpty() && oldBody.size() > body.size() && oldBody.contains(body);
    };

    // 正常滚动时，旧画面的一段后缀会原样出现在新画面开头，后面才是新增内容。
    // 这里按行一对一匹配整个旧后缀，出现次数也自然参与匹配：
    // 旧画面一条“在吗”、新画面两条“在吗”时只会消耗旧的一条，另一条作为新消息保留。
    int prefixLen = 0;
    for (int start = 0; start < oldLines.size(); ++start) {
        const int len = oldLines.size() - start;
        if (len > newLines.size())
            continue;
        bool ok = true;
        for (int k = 0; k < len; ++k) {
            if (!similarLine(oldLines.at(start + k), newLines.at(k))) {
                ok = false;
                break;
            }
        }
        if (ok && len > prefixLen)
            prefixLen = len;
    }
    if (prefixLen > 0) {
        QStringList tail;
        for (int i = prefixLen; i < newLines.size(); ++i)
            tail.append(newLines.at(i));
        return tail.join(QLatin1Char('\n')).trimmed();
    }

    // OCR 把最后几行读抖了导致整体对不上时，退回末行锚点：
    // 从旧画面末尾往前找能在新画面里对上的行，它后面剩下的才是新增内容。
    int anchor = -1;
    int anchorOld = -1;
    for (int oi = oldLines.size() - 1; oi >= 0 && anchor < 0; --oi) {
        double best = 0.0;
        int bestJ = -1;
        for (int j = 0; j < newLines.size(); ++j) {
            const double sim = lineScore(oldLines.at(oi), newLines.at(j));
            // 相似度相同时保留更早出现的那一行，避免把新追加的重复消息当成旧锚点
            if (sim > best) {
                best = sim;
                bestJ = j;
            }
        }
        if (best >= 0.62) {
            anchor = bestJ;
            anchorOld = oi;
        }
    }

    if (anchor < 0) {
        // 旧内容完全对不上时不能直接当成“没有新消息”：
        // 可能只是上一屏被滚动/OCR 抖动替换掉，同时末尾出现了新消息。
        // 这里保留确实没在旧画面出现过的行；若整屏都相似则返回空，避免噪声触发回复。
        QStringList fresh;
        for (int i = 0; i < newLines.size(); ++i) {
            const QString &line = newLines.at(i);
            bool oldHit = false;
            for (int j = 0; j < oldLines.size(); ++j) {
                if (similarLine(line, oldLines.at(j)) || fragmentOf(line, oldLines.at(j))) {
                    oldHit = true;
                    break;
                }
            }
            if (!oldHit)
                fresh.append(line);
        }
        return fresh.join(QLatin1Char('\n')).trimmed();
    }

    // 锚点旧行之后没对上的旧行才可能是折行残片；锚点及之前的旧内容已经消费完，
    // 尾部再出现相同或相似的行属于对方新发的重复/相似消息，不能过滤。
    QStringList leftoverOld;
    for (int oi = anchorOld + 1; oi < oldLines.size(); ++oi)
        leftoverOld.append(oldLines.at(oi));
    QStringList tail;
    for (int i = anchor + 1; i < newLines.size(); ++i) {
        const QString &line = newLines.at(i);
        bool oldFragment = false;
        for (int j = 0; j < leftoverOld.size(); ++j) {
            if (similarLine(line, leftoverOld.at(j))
                || fragmentOf(line, leftoverOld.at(j))) {
                oldFragment = true;
                break;
            }
        }
        if (!oldFragment)
            tail.append(line);
    }
    return tail.join(QLatin1Char('\n')).trimmed();
}

QString MessageParser::StripEcho(const QString &tail, const QStringList &recentSent)
{
    if (tail.isEmpty())
        return tail;
    // 自己的多条气泡常被 OCR 拼成一段，整段比对会漏掉；
    // 这里改为逐句在文本里找自己的回声并删掉命中片段，剩下的才是对方的新消息
    QString remain = tail;
    QStringList sorted = recentSent;
    std::sort(sorted.begin(), sorted.end(), [](const QString &a, const QString &b) {
        return a.size() > b.size();
    });
    for (int round = 0; round < 12; ++round) {
        QString key;
        QVector<int> map;
        key.reserve(remain.size());
        map.reserve(remain.size());
        for (int i = 0; i < remain.size(); ++i) {
            if (remain.at(i).isLetterOrNumber()) {
                key.append(remain.at(i));
                map.append(i);
            }
        }
        if (key.size() < 2)
            break;
        bool removed = false;
        for (int s = 0; s < sorted.size(); ++s) {
            const QString sentKey = EchoKey(sorted.at(s));
            int start = 0;
            int len = 0;
            if (!FindEchoSpan(key, sentKey, &start, &len))
                continue;
            const int from = map.at(start);
            const int to = map.at(start + len - 1);
            // 很短的回复（“嗯”“好的”）只有独立成词时才删，避免误删对方句子里的同词
            if (sentKey.size() < 4) {
                const bool leftOk = from == 0 || remain.at(from - 1).isSpace();
                const bool rightOk = to + 1 >= remain.size() || remain.at(to + 1).isSpace();
                if (!leftOk || !rightOk)
                    continue;
            }
            remain.remove(from, to - from + 1);
            removed = true;
            break;
        }
        if (!removed)
            break;
    }
    static const QRegularExpression spaces(QStringLiteral("\\s{2,}"));
    return remain.replace(spaces, QStringLiteral(" ")).trimmed();
}
