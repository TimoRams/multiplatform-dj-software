#pragma once

#include <QByteArray>
#include <QHash>
#include <QString>

#include "SongMatcher.h"

#include <functional>
#include <memory>
#include <utility>
#include <QVector>

// What the request page answers, without any sockets: one HTTP request in, one reply out. This is the
// whole public surface of the program on the network, so it is small, strict and testable on its own:
//   GET  /         the page (static, no scripts, no external files)
//   POST /request  one wish as a form (text, name), answered with a redirect back to the page
//   anything else  404 / 405
// It runs on the server thread. Wishes leave it only through the sink (a queued call to the GUI thread).
class SongRequestEndpoint {
public:
    struct Reply {
        int status = 200;
        QByteArray contentType = "text/html; charset=utf-8";
        QByteArray body;
        QByteArray location; // set for 303
    };
    // trackId is set when the wish already is a known library track (library mode).
    using Sink = std::function<void(const QString& text, const QString& name, const QString& client, const QString& trackId)>;
    using IndexProvider = std::function<std::shared_ptr<const SongIndex>()>;
    // What every guest may see about their own wishes (read-only snapshot, swapped by the GUI thread).
    using Board = QHash<QString, QVector<std::pair<QString, QString>>>;
    using BoardProvider = std::function<std::shared_ptr<const Board>()>;
    // All: every wish is taken as typed and matched later. LibraryOnly: the guest is told at once whether the
    // song is in the library and can only request songs that are.
    enum class Mode { All, LibraryOnly };

    static constexpr int kMaxBody = 1024;
    static constexpr qint64 kMinIntervalMs = 10'000; // per address, before anything reaches the GUI thread
    static constexpr qint64 kMinLookupIntervalMs = 1'500; // searching the library costs CPU, so it is limited too

    SongRequestEndpoint(Sink sink, std::function<qint64()> nowMs);

    void setEventName(const QString& name) { m_eventName = name.left(60); }
    void setMode(Mode mode) { m_mode = mode; }
    void setIndexProvider(IndexProvider provider) { m_index = std::move(provider); }
    void setBoardProvider(BoardProvider provider) { m_board = std::move(provider); }
    // The status text shown on the page ("Requests are closed" etc.); empty = open.
    void setClosedMessage(const QString& message) { m_closed = message.left(120); }

    [[nodiscard]] Reply handle(const QByteArray& method, const QByteArray& target, const QByteArray& body,
                               const QString& client, const QByteArray& acceptLanguage = {});

    [[nodiscard]] static QByteArray serialize(const Reply& reply, bool headOnly = false);
    // Parses "a=b&c=d" (percent and plus decoded); only the keys asked for are kept, each cut to maxLength.
    [[nodiscard]] static QHash<QString, QString> parseForm(const QByteArray& body, int maxLength = 400);

private:
    [[nodiscard]] QByteArray page(const QString& message, bool german, const QString& client, const QString& extraHtml = {},
                                   int refreshSeconds = 0) const;
    [[nodiscard]] QString wishListHtml(const QString& client, bool german, bool* open) const;
    [[nodiscard]] Reply handleLibraryRequest(const QHash<QString, QString>& form, const QString& client, bool german);
    [[nodiscard]] static QString escapeHtml(const QString& text);

    Sink m_sink;
    std::function<qint64()> m_now;
    QHash<QString, qint64> m_lastByClient;
    QHash<QString, qint64> m_lastLookupByClient;
    Mode m_mode = Mode::All;
    IndexProvider m_index;
    BoardProvider m_board;
    QString m_eventName;
    QString m_closed;
};
