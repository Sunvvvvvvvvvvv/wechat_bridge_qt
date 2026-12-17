#include "uihelpers.h"

#include <QComboBox>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStringList>
#include <QtGlobal>

// 按数值挑选最接近的预设项
int NearestTemperatureIndex(QComboBox *combo, double value)
{
    int best = 0;
    double bestDiff = -1.0;
    for (int i = 0; i < combo->count(); ++i) {
        const double diff = qAbs(combo->itemData(i).toDouble() - value);
        if (bestDiff < 0.0 || diff < bestDiff) {
            bestDiff = diff;
            best = i;
        }
    }
    return best;
}

// 支持逗号、中文逗号、分号、空格分隔
QStringList ParseProcessList(const QString &text)
{
    QString normalized = text;
    normalized.replace(QChar(0xFF0C), QLatin1Char(';'));
    normalized.replace(QChar(0xFF1B), QLatin1Char(';'));
    normalized.replace(QLatin1Char(','), QLatin1Char(';'));
    normalized.replace(QLatin1Char(' '), QLatin1Char(';'));
    QStringList result;
    const QStringList parts = normalized.split(QLatin1Char(';'), Qt::SkipEmptyParts);
    for (int i = 0; i < parts.size(); ++i) {
        const QString item = parts.at(i).trimmed();
        if (!item.isEmpty())
            result.append(item);
    }
    return result;
}

// 手写档案按行拆成数组，空行忽略
QStringList SplitProfileLines(const QString &text)
{
    QStringList out;
    const QStringList parts = text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (int i = 0; i < parts.size(); ++i) {
        const QString line = parts.at(i).trimmed();
        if (!line.isEmpty())
            out.append(line);
    }
    return out;
}

QString JoinProfileLines(const QJsonArray &arr)
{
    QStringList lines;
    for (int i = 0; i < arr.size(); ++i) {
        const QString line = arr.at(i).toString().trimmed();
        if (!line.isEmpty())
            lines.append(line);
    }
    return lines.join(QLatin1Char('\n'));
}

// 和模型侧保持一致：去掉空白后比较规则标识
QString NormalizedRuleKey(const QString &key)
{
    static const QRegularExpression spaces(QStringLiteral("\\s+"));
    QString out = key;
    out.remove(spaces);
    return out.toLower();
}

QString RuleScopeText(const QJsonObject &rule)
{
    const QString scope = rule.value(QStringLiteral("scope")).toString();
    if (scope == QStringLiteral("all"))
        return QStringLiteral("所有聊天");
    if (scope == QStringLiteral("chat"))
        return QStringLiteral("仅群：%1").arg(rule.value(QStringLiteral("chat")).toString());
    return QStringLiteral("所有群聊");
}
