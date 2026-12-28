#pragma once

#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>

#include <memory>
#include <vector>

struct LibraryTrack {
    QString id;
    QString title;
    QString artist;
};

// Finds the library track a guest means, from free text: in any word order, with typos, without accents,
// with only part of the artist ("guetta dangerous"). Pure functions over an immutable index, so one index
// can be searched from the server thread while the GUI thread builds the next one.
class SongIndex {
public:
    struct Match {
        int track = -1;
        double score = 0.0; // 0..1
    };
    enum class Verdict {
        None,     // nothing close
        Possible, // something close, the guest or the DJ should confirm
        Found     // one track clearly meant
    };
    struct Result {
        Verdict verdict = Verdict::None;
        std::vector<Match> matches; // best first, at most `limit`
    };

    [[nodiscard]] static std::shared_ptr<const SongIndex> build(std::vector<LibraryTrack> tracks);

    [[nodiscard]] Result find(const QString& query, int limit = 3) const;
    [[nodiscard]] int indexOfId(const QString& trackId) const;
    [[nodiscard]] const LibraryTrack& track(int index) const { return m_tracks[static_cast<size_t>(index)]; }
    [[nodiscard]] size_t size() const { return m_tracks.size(); }
    [[nodiscard]] static QString label(const LibraryTrack& track); // "Artist – Title"

    // Exposed for tests.
    struct Token {
        QString text;
        double base = 1.0; // 1 = word of artist/title, less for filler words and bracket content
    };
    [[nodiscard]] static std::vector<Token> tokenize(const QString& text);
    [[nodiscard]] static double similarity(const QString& a, const QString& b);

    static constexpr double kFoundScore = 0.80;
    static constexpr double kPossibleScore = 0.55;

private:
    struct Doc {
        std::vector<Token> tokens; // artist and title together
        std::vector<int> vocab;    // vocabulary index per token
    };
    std::vector<LibraryTrack> m_tracks;
    std::vector<Doc> m_docs;
    std::vector<QString> m_vocabulary;
    std::vector<int> m_docFrequency;                 // per vocabulary entry
    std::vector<std::vector<int>> m_postings;        // per vocabulary entry: docs
    QHash<QString, int> m_vocabularyIndex;
    QHash<QString, int> m_idIndex;
    double m_totalDocs = 1.0;

    [[nodiscard]] double idf(int vocabIndex) const;
    [[nodiscard]] double maxIdf() const;
};
