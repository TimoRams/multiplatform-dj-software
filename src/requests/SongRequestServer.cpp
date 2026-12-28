#include "SongRequestServer.h"

#include "SongRequestEndpoint.h"

#include <QDateTime>
#include <QHash>
#include <QHostAddress>
#include <QMetaObject>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>

namespace {
constexpr int kMaxConnections = 24;
constexpr int kMaxHeaderBytes = 8192;
constexpr int kReadTimeoutMs = 5000;
}

// Lives on the server thread. Everything here is single threaded; nothing is shared with the GUI.
class SongRequestServerWorker final : public QObject {
    Q_OBJECT
public:
    explicit SongRequestServerWorker(SongRequestServer* owner)
        : m_owner(owner)
        , m_endpoint([this](const QString& text, const QString& name, const QString& client, const QString& trackId) {
              emit m_owner->wishReceived(text, name, client, trackId);
          }, [] { return QDateTime::currentMSecsSinceEpoch(); })
    {
        m_endpoint.setIndexProvider([this] { return m_owner->index(); });
        m_endpoint.setBoardProvider([this] { return m_owner->board(); });
    }

    // Empty string = listening, otherwise the reason it failed.
    Q_INVOKABLE QString listen(quint16 port)
    {
        m_server = std::make_unique<QTcpServer>();
        m_server->setMaxPendingConnections(32);
        connect(m_server.get(), &QTcpServer::newConnection, this, &SongRequestServerWorker::accept);
        if (!m_server->listen(QHostAddress::Any, port)) {
            const QString reason = m_server->errorString();
            m_server.reset();
            return reason.isEmpty() ? QStringLiteral("cannot listen") : reason;
        }
        return {};
    }
    Q_INVOKABLE void close()
    {
        if (m_server)
            m_server->close();
        for (auto it = m_connections.begin(); it != m_connections.end();) {
            QTcpSocket* socket = it.key();
            it = m_connections.erase(it);
            socket->abort();
            socket->deleteLater();
        }
        m_server.reset();
    }
    Q_INVOKABLE void setEventName(const QString& name) { m_endpoint.setEventName(name); }
    Q_INVOKABLE void setMode(int mode)
    {
        m_endpoint.setMode(mode == 1 ? SongRequestEndpoint::Mode::LibraryOnly : SongRequestEndpoint::Mode::All);
    }
    Q_INVOKABLE void setClosedMessage(const QString& message) { m_endpoint.setClosedMessage(message); }

private:
    struct Connection {
        QByteArray buffer;
        QPointer<QTimer> timeout;
    };

    // Guests are told apart by address; for IPv6 only the /64 counts so rotating addresses does not help.
    static QString clientKey(const QHostAddress& address)
    {
        bool ok = false;
        const quint32 v4 = address.toIPv4Address(&ok);
        if (ok)
            return QHostAddress(v4).toString();
        auto bytes = address.toIPv6Address();
        for (int i = 8; i < 16; ++i)
            bytes[i] = 0;
        return QHostAddress(bytes).toString();
    }

    void accept()
    {
        while (m_server && m_server->hasPendingConnections()) {
            QTcpSocket* socket = m_server->nextPendingConnection();
            if (m_connections.size() >= kMaxConnections) {
                socket->write(SongRequestEndpoint::serialize({503, "text/plain; charset=utf-8", "Busy", {}}));
                socket->disconnectFromHost();
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                continue;
            }
            auto* timer = new QTimer(socket);
            timer->setSingleShot(true);
            timer->setInterval(kReadTimeoutMs);
            connect(timer, &QTimer::timeout, this, [this, socket] { finish(socket, {408, "text/plain; charset=utf-8", "Timeout", {}}); });
            timer->start();
            m_connections.insert(socket, Connection{{}, timer});
            connect(socket, &QTcpSocket::readyRead, this, [this, socket] { read(socket); });
            connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
                m_connections.remove(socket);
                socket->deleteLater();
            });
        }
    }

    void finish(QTcpSocket* socket, const SongRequestEndpoint::Reply& reply, bool headOnly = false)
    {
        auto it = m_connections.find(socket);
        if (it == m_connections.end())
            return;
        m_connections.erase(it);
        disconnect(socket, &QTcpSocket::readyRead, this, nullptr);
        socket->write(SongRequestEndpoint::serialize(reply, headOnly));
        socket->disconnectFromHost();
        if (socket->state() == QAbstractSocket::UnconnectedState)
            socket->deleteLater();
        else
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater, Qt::UniqueConnection);
    }

    void read(QTcpSocket* socket)
    {
        auto it = m_connections.find(socket);
        if (it == m_connections.end())
            return;
        Connection& c = it.value();
        c.buffer += socket->read(kMaxHeaderBytes + SongRequestEndpoint::kMaxBody + 2 - c.buffer.size());
        const int headEnd = c.buffer.indexOf("\r\n\r\n");
        if (headEnd < 0) {
            if (c.buffer.size() > kMaxHeaderBytes)
                finish(socket, {431, "text/plain; charset=utf-8", "Header too large", {}});
            return;
        }
        if (headEnd > kMaxHeaderBytes)
            return finish(socket, {431, "text/plain; charset=utf-8", "Header too large", {}});

        const QList<QByteArray> lines = c.buffer.left(headEnd).split('\n');
        const QList<QByteArray> request = lines.value(0).trimmed().split(' ');
        if (request.size() != 3 || !request[2].startsWith("HTTP/1."))
            return finish(socket, {400, "text/plain; charset=utf-8", "Bad request", {}});
        qint64 contentLength = 0;
        QByteArray language;
        for (int i = 1; i < lines.size(); ++i) {
            const int colon = lines[i].indexOf(':');
            if (colon <= 0)
                continue;
            const QByteArray name = lines[i].left(colon).trimmed().toLower();
            const QByteArray value = lines[i].mid(colon + 1).trimmed();
            if (name == "content-length") {
                bool ok = false;
                contentLength = value.toLongLong(&ok);
                if (!ok || contentLength < 0)
                    return finish(socket, {400, "text/plain; charset=utf-8", "Bad request", {}});
            } else if (name == "transfer-encoding" || name == "expect") {
                return finish(socket, {501, "text/plain; charset=utf-8", "Not implemented", {}});
            } else if (name == "accept-language") {
                language = value.left(16);
            }
        }
        if (contentLength > SongRequestEndpoint::kMaxBody)
            return finish(socket, {413, "text/plain; charset=utf-8", "Too large", {}});
        const qint64 have = c.buffer.size() - (headEnd + 4);
        if (have < contentLength)
            return; // the rest is still coming; the timer cuts off slow clients
        const QByteArray body = c.buffer.mid(headEnd + 4, static_cast<int>(contentLength));
        const QByteArray method = request[0];
        const QString client = clientKey(socket->peerAddress());
        const auto reply = m_endpoint.handle(method, request[1].left(256), body, client, language);
        finish(socket, reply, method == "HEAD");
    }

    SongRequestServer* m_owner;
    SongRequestEndpoint m_endpoint;
    std::unique_ptr<QTcpServer> m_server;
    QHash<QTcpSocket*, Connection> m_connections;
};

SongRequestServer::SongRequestServer(QObject* parent)
    : QObject(parent)
{
}

SongRequestServer::~SongRequestServer()
{
    stop();
}

bool SongRequestServer::start(quint16 port, QString* error)
{
    stop();
    m_thread = std::make_unique<QThread>();
    m_thread->setObjectName(QStringLiteral("song-request-server"));
    m_worker = new SongRequestServerWorker(this);
    m_worker->moveToThread(m_thread.get());
    QObject::connect(m_thread.get(), &QThread::finished, m_worker, &QObject::deleteLater);
    // Audio and UI come first: this thread gets whatever CPU is left.
    m_thread->start(QThread::LowestPriority);
    QString message;
    QMetaObject::invokeMethod(m_worker, "listen", Qt::BlockingQueuedConnection, Q_RETURN_ARG(QString, message),
                              Q_ARG(quint16, port));
    if (!message.isEmpty()) {
        if (error)
            *error = message;
        stop();
        return false;
    }
    m_port = port;
    m_running = true;
    return true;
}

void SongRequestServer::stop()
{
    if (m_worker && m_thread && m_thread->isRunning())
        QMetaObject::invokeMethod(m_worker, "close", Qt::BlockingQueuedConnection);
    if (m_thread) {
        m_thread->quit();
        m_thread->wait(3000);
        m_thread.reset();
    }
    m_worker = nullptr;
    m_running = false;
    m_port = 0;
}

void SongRequestServer::setEventName(const QString& name)
{
    if (m_worker)
        QMetaObject::invokeMethod(m_worker, "setEventName", Qt::QueuedConnection, Q_ARG(QString, name));
}

void SongRequestServer::setMode(int mode)
{
    if (m_worker)
        QMetaObject::invokeMethod(m_worker, "setMode", Qt::QueuedConnection, Q_ARG(int, mode));
}

void SongRequestServer::setClosedMessage(const QString& message)
{
    if (m_worker)
        QMetaObject::invokeMethod(m_worker, "setClosedMessage", Qt::QueuedConnection, Q_ARG(QString, message));
}

#include "SongRequestServer.moc"
