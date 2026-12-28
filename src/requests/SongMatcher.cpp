#include "SongMatcher.h"

#include <QChar>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace {

const QSet<QString>& fillerWords()
{
    static const QSet<QString> words{
        QStringLiteral("feat"), QStringLiteral("ft"), QStringLiteral("featuring"), QStringLiteral("with"),
        QStringLiteral("vs"), QStringLiteral("and"), QStringLiteral("the"), QStringLiteral("a"),
        QStringLiteral("of"), QStringLiteral("by"), QStringLiteral("von"), QStringLiteral("mit"),
        QStringLiteral("und"), QStringLiteral("x"), QStringLiteral("original"), QStringLiteral("mix"),
        QStringLiteral("extended"), QStringLiteral("radio"), QStringLiteral("edit"), QStringLiteral("version"),
        QStringLiteral("remastered"), QStringLiteral("remaster"), QStringLiteral("song"), QStringLiteral("lied"),
        QStringLiteral("von"), QStringLiteral("please"), QStringLiteral("bitte")};
    return words;
}

// Case, accents and the German sharp s folded; everything that is not a letter or digit becomes a space.
// Brackets are kept as markers so words inside them can count less.
QString fold(const QString& raw)
{
    QString s = raw.toCaseFolded();
    s.replace(QChar(0x00DF), QStringLiteral("ss"));
    s = s.normalized(QString::NormalizationForm_D);
    QString out;
    out.reserve(s.size());
    for (const QChar c : s) {
        const auto cat = c.category();
        if (cat == QChar::Mark_NonSpacing)
            continue;
        if (c == QLatin1Char('\'') || c == QChar(0x2019))
            continue; // don't -> dont
        if (c == QLatin1Char('&')) {
            out += QStringLiteral(" and ");
        } else if (c.isLetterOrNumber() || c == QLatin1Char('(') || c == QLatin1Char(')') || c == QLatin1Char('[')
                   || c == QLatin1Char(']')) {
            out += c;
        } else {
            out += QLatin1Char(' ');
        }
    }
    return out;
}

int editDistance(const QString& a, const QString& b, int limit)
{
    // Optimal string alignment: insert, delete, replace and swapping two neighbours each cost 1.
    const int n = static_cast<int>(a.size());
    const int m = static_cast<int>(b.size());
    if (std::abs(n - m) > limit)
        return limit + 1;
    std::vector<int> prev2(static_cast<size_t>(m) + 1), prev(static_cast<size_t>(m) + 1), cur(static_cast<size_t>(m) + 1);
    for (int j = 0; j <= m; ++j)
        prev[static_cast<size_t>(j)] = j;
    for (int i = 1; i <= n; ++i) {
        cur[0] = i;
        int rowMin = cur[0];
        for (int j = 1; j <= m; ++j) {
            const int cost = a[i - 1] == b[j - 1] ? 0 : 1;
            int v = std::min({prev[static_cast<size_t>(j)] + 1, cur[static_cast<size_t>(j) - 1] + 1,
                              prev[static_cast<size_t>(j) - 1] + cost});
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1])
                v = std::min(v, prev2[static_cast<size_t>(j) - 2] + 1);
            cur[static_cast<size_t>(j)] = v;
            rowMin = std::min(rowMin, v);
        }
        if (rowMin > limit)
            return limit + 1;
        std::swap(prev2, prev);
        std::swap(prev, cur);
    }
    return prev[static_cast<size_t>(m)];
}

} // namespace

std::vector<SongIndex::Token> SongIndex::tokenize(const QString& text)
{
    std::vector<Token> tokens;
    const QString folded = fold(text);
    QString word;
    int depth = 0;
    const auto flush = [&] {
        if (word.isEmpty())
            return;
        Token t;
        t.text = word;
        if (fillerWords().contains(word))
            t.base = 0.1;
        else if (depth > 0)
            t.base = 0.35;
        tokens.push_back(std::move(t));
        word.clear();
    };
    for (const QChar c : folded) {
        if (c == QLatin1Char('(') || c == QLatin1Char('[')) {
            flush();
            ++depth;
        } else if (c == QLatin1Char(')') || c == QLatin1Char(']')) {
            flush();
            depth = std::max(0, depth - 1);
        } else if (c.isLetterOrNumber()) {
            word += c;
        } else {
            flush();
        }
    }
    flush();
    return tokens;
}

double SongIndex::similarity(const QString& a, const QString& b)
{
    if (a == b)
        return 1.0;
    const int la = static_cast<int>(a.size());
    const int lb = static_cast<int>(b.size());
    const int shorter = std::min(la, lb);
    const int longer = std::max(la, lb);
    if (shorter < 2)
        return 0.0;
    // A typed beginning of a word ("danger" for "dangerous").
    if (shorter >= 4 && (a.startsWith(b) || b.startsWith(a)) && shorter * 10 >= longer * 6)
        return 0.85;
    // Short words must be exact; longer ones may have a slip or two.
    const int allowed = shorter <= 3 ? 0 : shorter <= 5 ? 1 : shorter <= 11 ? 2 : 3;
    if (allowed == 0)
        return 0.0;
    const int d = editDistance(a, b, allowed);
    if (d > allowed)
        return 0.0;
    const double s = 1.0 - static_cast<double>(d) / longer;
    return s >= 0.65 ? s : 0.0;
}

QString SongIndex::label(const LibraryTrack& t)
{
    if (t.artist.isEmpty())
        return t.title;
    if (t.title.isEmpty())
        return t.artist;
    return t.artist + QStringLiteral(" \u2013 ") + t.title;
}

std::shared_ptr<const SongIndex> SongIndex::build(std::vector<LibraryTrack> tracks)
{
    auto index = std::make_shared<SongIndex>();
    index->m_tracks = std::move(tracks);
    index->m_docs.resize(index->m_tracks.size());
    index->m_totalDocs = std::max<double>(1.0, static_cast<double>(index->m_tracks.size()));
    for (size_t i = 0; i < index->m_tracks.size(); ++i) {
        const LibraryTrack& track = index->m_tracks[i];
        index->m_idIndex.insert(track.id, static_cast<int>(i));
        Doc& doc = index->m_docs[i];
        doc.tokens = tokenize(track.artist);
        for (Token& t : tokenize(track.title))
            doc.tokens.push_back(std::move(t));
        for (const Token& t : doc.tokens) {
            auto it = index->m_vocabularyIndex.find(t.text);
            int v;
            if (it == index->m_vocabularyIndex.end()) {
                v = static_cast<int>(index->m_vocabulary.size());
                index->m_vocabularyIndex.insert(t.text, v);
                index->m_vocabulary.push_back(t.text);
                index->m_docFrequency.push_back(0);
                index->m_postings.emplace_back();
            } else {
                v = it.value();
            }
            doc.vocab.push_back(v);
            auto& posting = index->m_postings[static_cast<size_t>(v)];
            if (posting.empty() || posting.back() != static_cast<int>(i)) {
                posting.push_back(static_cast<int>(i));
                ++index->m_docFrequency[static_cast<size_t>(v)];
            }
        }
    }
    return index;
}

int SongIndex::indexOfId(const QString& trackId) const
{
    return m_idIndex.value(trackId, -1);
}

double SongIndex::idf(int vocabIndex) const
{
    // Rare words say more ("guetta") than common ones ("love").
    return std::log(1.0 + m_totalDocs / (1.0 + m_docFrequency[static_cast<size_t>(vocabIndex)]));
}

double SongIndex::maxIdf() const
{
    return std::log(1.0 + m_totalDocs);
}

SongIndex::Result SongIndex::find(const QString& query, int limit) const
{
    Result result;
    if (m_tracks.empty())
        return result;
    std::vector<Token> q = tokenize(query.left(200));
    if (q.size() > 12)
        q.resize(12);
    // Only filler words (or nothing): nothing to look for.
    if (std::none_of(q.begin(), q.end(), [](const Token& t) { return t.base >= 0.3; }))
        return result;

    // For every query word: the vocabulary words it can mean, with how well.
    struct Candidate { int vocab; double sim; };
    std::vector<std::vector<Candidate>> meanings(q.size());
    std::vector<double> weight(q.size());
    for (size_t i = 0; i < q.size(); ++i) {
        double bestIdf = 0.0;
        const auto exact = m_vocabularyIndex.constFind(q[i].text);
        if (exact != m_vocabularyIndex.constEnd()) {
            meanings[i].push_back({exact.value(), 1.0});
            bestIdf = idf(exact.value());
        }
        const int len = static_cast<int>(q[i].text.size());
        if (len >= 4 || exact == m_vocabularyIndex.constEnd()) {
            for (size_t v = 0; v < m_vocabulary.size(); ++v) {
                const QString& word = m_vocabulary[v];
                if (exact != m_vocabularyIndex.constEnd() && static_cast<int>(v) == exact.value())
                    continue;
                if (std::abs(static_cast<int>(word.size()) - len) > 3)
                    continue;
                const double s = similarity(q[i].text, word);
                if (s > 0.0) {
                    meanings[i].push_back({static_cast<int>(v), s});
                    bestIdf = std::max(bestIdf, idf(static_cast<int>(v)) * s);
                }
            }
        }
        // A word that exists nowhere is probably a typo of something rare: it counts as much as a rare word.
        weight[i] = q[i].base * (meanings[i].empty() ? maxIdf() : std::max(bestIdf, 0.2));
    }
    double totalWeight = 0.0;
    for (double w : weight)
        totalWeight += w;
    if (totalWeight <= 0.0)
        return result;

    // Candidate documents: anything that contains a possible meaning of a query word that matters.
    QHash<int, char> candidates;
    for (size_t i = 0; i < q.size(); ++i) {
        if (q[i].base < 0.3)
            continue;
        for (const Candidate& c : meanings[i]) {
            const auto& posting = m_postings[static_cast<size_t>(c.vocab)];
            if (posting.size() > 20000)
                continue; // a word in half the library tells nothing
            for (int doc : posting)
                candidates.insert(doc, 1);
        }
    }

    std::vector<Match> scored;
    scored.reserve(static_cast<size_t>(candidates.size()));
    for (auto it = candidates.constBegin(); it != candidates.constEnd(); ++it) {
        const Doc& doc = m_docs[static_cast<size_t>(it.key())];
        double matchedQuery = 0.0;
        std::vector<char> docUsed(doc.vocab.size(), 0);
        bool artistOnly = true;
        for (size_t i = 0; i < q.size(); ++i) {
            double best = 0.0;
            int bestToken = -1;
            for (const Candidate& c : meanings[i]) {
                for (size_t k = 0; k < doc.vocab.size(); ++k) {
                    if (doc.vocab[k] == c.vocab && c.sim > best) {
                        best = c.sim;
                        bestToken = static_cast<int>(k);
                    }
                }
            }
            if (bestToken >= 0) {
                matchedQuery += weight[i] * best;
                docUsed[static_cast<size_t>(bestToken)] = 1;
            }
        }
        const double qcov = matchedQuery / totalWeight;
        if (qcov < 0.55)
            continue;
        double docTotal = 0.0, docMatched = 0.0;
        for (size_t k = 0; k < doc.vocab.size(); ++k) {
            const double w = doc.tokens[k].base * idf(doc.vocab[k]);
            docTotal += w;
            if (docUsed[k])
                docMatched += w;
        }
        const double dcov = docTotal > 0.0 ? docMatched / docTotal : 0.0;
        double score = 0.75 * qcov + 0.25 * dcov;
        // One word cannot name a song; it can only point at an artist or a title.
        const size_t meaningful = static_cast<size_t>(std::count_if(q.begin(), q.end(), [](const Token& t) { return t.base >= 0.3; }));
        if (meaningful < 2)
            score = std::min(score, 0.7);
        (void)artistOnly;
        scored.push_back({it.key(), std::min(1.0, score)});
    }
    std::sort(scored.begin(), scored.end(), [&](const Match& a, const Match& b) {
        if (a.score != b.score)
            return a.score > b.score;
        return a.track < b.track;
    });
    // The same song twice in the library (other file) is one answer.
    std::vector<Match> unique;
    QSet<QString> seen;
    for (const Match& m : scored) {
        const QString key = fold(label(m_tracks[static_cast<size_t>(m.track)]));
        if (seen.contains(key))
            continue;
        seen.insert(key);
        unique.push_back(m);
        if (static_cast<int>(unique.size()) >= std::max(limit, 2))
            break;
    }
    if (unique.empty())
        return result;
    const double top = unique[0].score;
    const double second = unique.size() > 1 ? unique[1].score : 0.0;
    if (top >= kFoundScore && (top - second >= 0.06 || top >= 0.95))
        result.verdict = Verdict::Found;
    else if (top >= kPossibleScore)
        result.verdict = Verdict::Possible;
    if (result.verdict != Verdict::None) {
        unique.resize(std::min<size_t>(unique.size(), static_cast<size_t>(limit)));
        result.matches = std::move(unique);
    }
    return result;
}
