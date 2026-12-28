#pragma once

#include <QObject>
#include <QString>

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
    void setClosedMessage(const QString& message);

signals:
    // Emitted on the server thread; receivers on the GUI thread get it as a queued call.
    void wishReceived(const QString& text, const QString& name, const QString& client);

private:
    std::unique_ptr<QThread> m_thread;
    SongRequestServerWorker* m_worker = nullptr;
    std::atomic<bool> m_running{false};
    quint16 m_port = 0;
};
