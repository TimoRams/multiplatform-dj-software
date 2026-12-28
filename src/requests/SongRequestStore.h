#pragma once

#include <QAbstractListModel>
#include <QDateTime>
#include <QHash>
#include <QString>
#include <QTimer>
#include <QVector>

#include <functional>
#include <memory>

// The wish list of a party: what guests asked for through the request page. Lives on the GUI thread; the
// web server hands requests over with a queued call, so it never blocks anything here.
// A request is only text. Whether the song exists in the library is decided later (a matcher, perhaps an AI,
// sets the status); until then every wish is "pending", also when the track is not owned.
class SongRequestStore final : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
    Q_PROPERTY(int pendingCount READ pendingCount NOTIFY countChanged)
public:
    enum Role { IdRole = Qt::UserRole + 1, TextRole, RequesterRole, CreatedRole, VotesRole, StatusRole, MatchRole, SuggestionRole };
    // Pending: not looked at yet. Available: the song is in the library (matchedTrackId says which).
    // Missing: not in the library. Played / Dismissed: done.
    enum class Status { Pending, Available, Missing, Played, Dismissed };
    enum class Result { Accepted, Duplicate, Rejected, TooFast, TooMany, QueueFull };

    static constexpr int kMaxTextLength = 120;
    static constexpr int kMaxNameLength = 24;
    static constexpr int kMaxEntries = 300;
    static constexpr int kMaxPendingPerClient = 3;
    static constexpr qint64 kMinIntervalMs = 20'000;

    explicit SongRequestStore(QObject* parent = nullptr);

    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;
    [[nodiscard]] int pendingCount() const;

    // The clock is replaceable so the rate limits can be tested without waiting.
    void setClock(std::function<qint64()> nowMs) { m_now = std::move(nowMs); }
    // Where the list is kept between runs (empty = memory only). Loads the file right away.
    void setStorageFile(const QString& path);

    // Text and name are cleaned here (control characters, spaces, length). clientKey is whatever tells guests
    // apart (the address); it is never stored on disk.
    Result submit(const QString& text, const QString& requester, const QString& clientKey);

    Q_INVOKABLE void setStatus(int id, int status, const QString& matchedTrackId = QString());
    // What the matcher found: a track that is in the library (status available) or a best guess to confirm.
    void setMatch(int id, Status status, const QString& matchedTrackId, const QString& suggestion);
    [[nodiscard]] int lastAcceptedId() const { return m_lastAcceptedId; }
    [[nodiscard]] QString matchedTrackIdAt(int row) const;
    [[nodiscard]] bool isManualAt(int row) const { return row >= 0 && row < m_entries.size() && m_entries[row].manual; }
    Q_INVOKABLE void remove(int id);
    Q_INVOKABLE void clearFinished();
    Q_INVOKABLE int indexOfId(int id) const;
    Q_INVOKABLE QString textAt(int row) const;

    // What each guest sees about their own wishes (newest first, at most a few per guest). Plain data, so the web
    // server thread can read a finished snapshot without touching the store.
    struct GuestWish {
        QString label;  // the library title when matched, else what the guest typed
        QString status; // pending / available / missing / played / dismissed
    };
    using GuestBoard = QHash<QString, QVector<GuestWish>>;
    [[nodiscard]] std::shared_ptr<const GuestBoard> guestBoard() const;

    [[nodiscard]] static QString cleanText(const QString& raw, int maxLength);
    [[nodiscard]] static QString statusName(Status status);

signals:
    void countChanged();
    void requestAdded(int id, const QString& text);

private:
    struct Entry {
        int id = 0;
        QString text;
        QString requester;
        qint64 createdMs = 0;
        int votes = 1;
        Status status = Status::Pending;
        QString matchedTrackId;
        QString suggestion; // "Artist \u2013 Title" of the library track that is meant (or probably meant)
        QStringList otherClients; // guests who asked for the same song (memory only)
        bool manual = false; // the DJ decided; the matcher leaves it alone
        QString clientKey; // memory only
    };
    [[nodiscard]] static QString normalized(const QString& text);
    void scheduleSave();
    void save() const;
    void load();

    QVector<Entry> m_entries;
    QHash<QString, qint64> m_lastByClient;
    std::function<qint64()> m_now;
    QString m_file;
    QTimer m_saveTimer;
    int m_nextId = 1;
    int m_lastAcceptedId = 0;
};
