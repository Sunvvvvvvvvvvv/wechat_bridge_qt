#pragma once

#include <QString>
#include <QStringList>
#include <QList>

#include "ocrengine.h"

// 文本整理、气泡分组与增量差分
namespace MessageParser
{
// OCR 判定的可调参数，由程序启动时从配置注入（界面上不显示）
struct Tuning
{
    double echoSimilarity = 0.6;
    double leftEdge = 0.10;
    double rightEdge = 0.06;
    double rowMin = 0.45;
    double rowMax = 0.92;
    // 群昵称判定：字号相对正文上限、与下方正文的最大间隙、必须比下方正文小的比例
    double nicknameMaxRatio = 0.96;
    double nicknameGapFactor = 1.15;
    double nicknameBelowRatio = 1.02;
};
void SetTuning(const Tuning &tuning);

bool RowLess(const OcrRow &a, const OcrRow &b);

QString Tidy(const QString &text);
QString CoreChars(const QString &text);
QString NormalizeChatName(const QString &chat);
// 用于白名单匹配：去掉空白、成员数、尾部标点
QString ChatKey(const QString &chat);
bool ChatMatches(const QString &chat, const QStringList &entries);
// 命中白名单时返回名单里的写法，用于统一记忆文件名
QString CanonicalChat(const QString &chat, const QStringList &entries);
QString MemoryFileName(const QString &chat);
// rowHeight / medHeight 用于判断“昵称字号明显小于正文”；传 0 时只接受强特征昵称
QString LooksLikeName(const QString &text, double rowHeight = 0, double medHeight = 0);
bool LooksLikeFiles(const QString &text);
double Similarity(const QString &a, const QString &b);

// groupHint：1 已知群聊（解析昵称），0 已知私聊（不把短行当昵称），-1 未知（按行高猜）
QString Format(const QList<OcrRow> &rows, double width, int groupHint = -1);

QString NewTail(const QString &oldText, const QString &newText);
QString StripEcho(const QString &tail, const QStringList &recentSent);
}
