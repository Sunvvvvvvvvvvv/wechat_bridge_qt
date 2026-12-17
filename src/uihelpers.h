#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

class QComboBox;

// 按数值挑选最接近的预设项
int NearestTemperatureIndex(QComboBox *combo, double value);

// 支持逗号、中文逗号、分号、空格分隔
QStringList ParseProcessList(const QString &text);

// 手写档案按行拆成数组，空行忽略
QStringList SplitProfileLines(const QString &text);

QString JoinProfileLines(const QJsonArray &arr);

// 和模型侧保持一致：去掉空白后比较规则标识
QString NormalizedRuleKey(const QString &key);

QString RuleScopeText(const QJsonObject &rule);
