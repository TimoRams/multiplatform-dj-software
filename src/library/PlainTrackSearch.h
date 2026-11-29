#pragma once

#include <QRegularExpression>
#include <QStringList>

namespace brockdj::library {

inline QString normalizeTrackSearch(const QString& text)
{
    QString result;
    for (const QChar c : text.normalized(QString::NormalizationForm_KD).toCaseFolded()) {
        if (c.isLetterOrNumber())
            result.append(c);
        else if (!c.isMark())
            result.append(QLatin1Char(' '));
    }
    return result.simplified();
}

inline QStringList trackSearchTerms(const QString& query)
{
    static const QRegularExpression pattern(QStringLiteral("\"([^\"]+)\"|([^\\s\"]+)"));
    QStringList terms;
    auto matches = pattern.globalMatch(query);
    while (matches.hasNext()) {
        const auto match = matches.next();
        if (!match.captured(1).isEmpty()) {
            const auto phrase = normalizeTrackSearch(match.captured(1));
            if (!phrase.isEmpty())
                terms.append(phrase);
        } else {
            terms.append(normalizeTrackSearch(match.captured(2)).split(QLatin1Char(' '), Qt::SkipEmptyParts));
        }
    }
    return terms;
}

inline bool matchesTrackSearch(const QStringList& fields, const QStringList& terms)
{
    QStringList normalized;
    normalized.reserve(fields.size());
    for (const auto& field : fields)
        normalized.append(normalizeTrackSearch(field));
    for (const auto& term : terms) {
        bool found = false;
        for (const auto& field : normalized)
            found |= field.contains(term);
        if (!found)
            return false;
    }
    return true;
}

} // namespace brockdj::library
