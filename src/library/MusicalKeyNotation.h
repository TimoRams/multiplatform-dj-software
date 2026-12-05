#pragma once

#include <QHash>
#include <QRegularExpression>

namespace brockdj::library {

inline QString canonicalCamelotKey(const QString& key)
{
    static const QRegularExpression camelot(QStringLiteral("^0?([1-9]|1[0-2])([AaBb])$"));
    QString normalized = key.trimmed();
    if (normalized.isEmpty())
        return {};
    if (const auto match = camelot.match(normalized); match.hasMatch())
        return match.captured(1) + match.captured(2).toUpper();

    static const QHash<QString, QString> table{
        {"G#m", "1A"}, {"Abm", "1A"}, {"D#m", "2A"}, {"Ebm", "2A"}, {"A#m", "3A"}, {"Bbm", "3A"},
        {"Fm", "4A"}, {"Cm", "5A"}, {"Gm", "6A"}, {"Dm", "7A"}, {"Am", "8A"}, {"Em", "9A"},
        {"Bm", "10A"}, {"F#m", "11A"}, {"Gbm", "11A"}, {"C#m", "12A"}, {"Dbm", "12A"},
        {"B", "1B"}, {"Cb", "1B"}, {"F#", "2B"}, {"Gb", "2B"}, {"C#", "3B"}, {"Db", "3B"},
        {"G#", "4B"}, {"Ab", "4B"}, {"D#", "5B"}, {"Eb", "5B"}, {"A#", "6B"}, {"Bb", "6B"},
        {"F", "7B"}, {"C", "8B"}, {"G", "9B"}, {"D", "10B"}, {"A", "11B"}, {"E", "12B"},
    };
    normalized.replace(QChar(0x266F), u'#');
    normalized.replace(QChar(0x266D), u'b');
    normalized.replace(QStringLiteral("minor"), QStringLiteral("m"), Qt::CaseInsensitive);
    normalized.remove(QStringLiteral("major"), Qt::CaseInsensitive);
    normalized.replace(QStringLiteral("min"), QStringLiteral("m"), Qt::CaseInsensitive);
    normalized.remove(QStringLiteral("maj"), Qt::CaseInsensitive);
    normalized.remove(u' ');
    if (!normalized.isEmpty())
        normalized[0] = normalized[0].toUpper();
    return table.value(normalized);
}

} // namespace brockdj::library
