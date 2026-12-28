#pragma once

#include <QObject>
#include <QString>

#include "SongMatcher.h"
#include "SongRequestEndpoint.h"

#include <atomic>
#include <memory>

class QThread;
class SongRequestServerWorker;

// The request page's web server. It lives on its own thread with the lowest priority, so audio and the UI
// always win; if the machine is busy the page is simply slower. It listens only while switched on, keeps
// at most a few connections open, reads at most a few KB per request and drops slow clients after seconds.
class SongRequestServer final : public QObject {
    Q_OBJECT
public:
    explicit SongRequestServer(QObject* parent = nullptr);
    ~SongRequestServer() override;

    // Starts listening on all interfaces. Returns false and sets error when the port cannot be opened
    // (below 1024 Linux needs special rights).
    bool start(quint16 port, QString* error = nullptr);
    void stop();
    [[nodiscard]] bool running() const { return m_running; }
    [[nodiscard]] quint16 port() const { return m_port; }

    void setEventName(const QString& name);
    // 0 = take every wish as typed, 1 = tell guests at once whether the song is in the library.
    void setMode(int mode);
    // The library as the page sees it. Swapped as a whole, so the server thread never waits for the GUI thread.
    void setIndex(std::shared_ptr<const SongIndex> index) { m_index.store(std::move(index)); }
    [[nodiscard]] std::shared_ptr<const SongIndex> index() const { return m_index.load(); }
    // What each guest sees about their wishes; swapped as a whole like the index.
    void setBoard(std::shared_ptr<const SongRequestEndpoint::Board> board) { m_board.store(std::move(board)); }
    [[nodiscard]] std::shared_ptr<const SongRequestEndpoint::Board> board() const { return m_board.load(); }
    void setClosedMessage(const QString& message);

signals:
    // Emitted on the server thread; receivers on the GUI thread get it as a queued call.
    void wishReceived(const QString& text, const QString& name, const QString& client, const QString& trackId);

private:
    std::unique_ptr<QThread> m_thread;
    SongRequestServerWorker* m_worker = nullptr;
    std::atomic<bool> m_running{false};
    std::atomic<std::shared_ptr<const SongIndex>> m_index;
    std::atomic<std::shared_ptr<const SongRequestEndpoint::Board>> m_board;
    quint16 m_port = 0;
};
