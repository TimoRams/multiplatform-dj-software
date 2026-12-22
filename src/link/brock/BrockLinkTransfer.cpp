#include "BrockLinkTransfer.h"

#include "link/brock/BrockLinkCodec.h"
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRandomGenerator>
#include <QTimer>

BrockLinkTransfer::BrockLinkTransfer(QObject* parent)
    : QObject(parent)
{
}

BrockLinkTransfer::~BrockLinkTransfer() { shutdown(); }

void BrockLinkTransfer::shutdown()
{
    cancelDownload();
    if (m_server) {
        m_server->close();
        m_server->deleteLater();
        m_server = nullptr;
    }
    m_offers.clear();
}

void BrockLinkTransfer::ensureServer()
{
    if (m_server)
        return;
    m_server = new QTcpServer(this);
    connect(m_server, &QTcpServer::newConnection, this, [this] { onConnection(); });
    m_server->listen(QHostAddress::AnyIPv4, 0);
}

bool BrockLinkTransfer::offer(const QString& path, quint16& port, quint64& token, qint64& size)
{
    const QFileInfo info(path);
    if (!info.isFile() || info.size() <= 0 || info.size() > kMaxFileSize)
        return false;
    ensureServer();
    if (!m_server->isListening())
        return false;
    // Drop stale offers.
    for (auto it = m_offers.begin(); it != m_offers.end();) {
        if (it->age.hasExpired(kOfferLifetimeMs))
            it = m_offers.erase(it);
        else
            ++it;
    }
    do {
        token = QRandomGenerator::system()->generate64();
    } while (token == 0 || m_offers.contains(token));
    Offer entry;
    entry.path = info.absoluteFilePath();
    entry.size = info.size();
    entry.age.start();
    m_offers.insert(token, entry);
    port = m_server->serverPort();
    size = entry.size;
    return true;
}

void BrockLinkTransfer::onConnection()
{
    while (m_server && m_server->hasPendingConnections()) {
        QTcpSocket* socket = m_server->nextPendingConnection();
        // The peer must present its token promptly.
        auto* buffer = new QByteArray;
        connect(socket, &QTcpSocket::readyRead, socket, [this, socket, buffer] {
            buffer->append(socket->readAll());
            if (buffer->size() < 8)
                return;
            brocklink::Reader tokenReader(*buffer);
            const quint64 token = tokenReader.u64();
            disconnect(socket, &QTcpSocket::readyRead, socket, nullptr);
            socket->setProperty("authed", true);
            delete buffer;
            const auto it = m_offers.find(token);
            if (it == m_offers.end() || it->age.hasExpired(kOfferLifetimeMs)) {
                socket->disconnectFromHost();
                return;
            }
            const Offer offerCopy = *it;
            m_offers.erase(it); // one-shot
            auto* file = new QFile(offerCopy.path, socket);
            if (!file->open(QIODevice::ReadOnly)) {
                socket->disconnectFromHost();
                return;
            }
            const QString name = QFileInfo(offerCopy.path).fileName();
            auto sent = std::make_shared<qint64>(0);
            auto pump = [this, socket, file, name, sent, total = offerCopy.size] {
                while (socket->bytesToWrite() < (1 << 20) && !file->atEnd()) {
                    const QByteArray chunk = file->read(256 * 1024);
                    if (chunk.isEmpty())
                        break;
                    socket->write(chunk);
                    *sent += chunk.size();
                }
                emit progress(true, name, total > 0 ? double(*sent) / double(total) : 1.0);
                if (file->atEnd() && socket->bytesToWrite() == 0)
                    socket->disconnectFromHost();
            };
            connect(socket, &QTcpSocket::bytesWritten, socket, pump);
            pump();
        });
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        // A client that never presents its token is dropped.
        QTimer::singleShot(5000, socket, [socket] {
            if (!socket->property("authed").toBool())
                socket->disconnectFromHost();
        });
    }
}

void BrockLinkTransfer::download(const QList<QHostAddress>& addresses, quint16 port, quint64 token, qint64 size,
                                 const QString& destination)
{
    if (m_download) {
        emit downloadFinished(false, destination, tr("another transfer is running"));
        return;
    }
    if (size <= 0 || size > kMaxFileSize || addresses.isEmpty()) {
        emit downloadFinished(false, destination, tr("invalid file size"));
        return;
    }
    QDir().mkpath(QFileInfo(destination).absolutePath());
    auto* d = new Download;
    d->destination = destination;
    d->partPath = destination + QStringLiteral(".part");
    d->size = size;
    d->addresses = addresses;
    d->port = port;
    d->token = token;
    d->file = new QFile(d->partPath);
    if (!d->file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        delete d->file;
        delete d;
        emit downloadFinished(false, destination, tr("cannot write the cache folder"));
        return;
    }
    m_download = d;
    // One watchdog covers connecting and receiving: nothing may stall a transfer for good.
    d->lastActivityMs = QDateTime::currentMSecsSinceEpoch();
    d->watchdog = new QTimer;
    d->watchdog->setInterval(250);
    connect(d->watchdog, &QTimer::timeout, this, [this, d] {
        if (m_download != d)
            return;
        const qint64 idle = QDateTime::currentMSecsSinceEpoch() - d->lastActivityMs;
        const bool connected = d->socket && d->socket->state() == QAbstractSocket::ConnectedState;
        if (connected && idle > m_stallTimeoutMs)
            finishDownload(false, tr("transfer stalled"));
        else if (!connected && idle > m_connectTimeoutMs)
            connectNext(d); // gives up with "peer did not answer" when no address is left
    });
    d->watchdog->start();
    connectNext(d);
}

void BrockLinkTransfer::connectNext(Download* d)
{
    if (m_download != d)
        return;
    if (d->nextAddress >= d->addresses.size()) {
        finishDownload(false, tr("peer did not answer"));
        return;
    }
    if (d->socket) {
        d->socket->disconnect();
        d->socket->abort();
        d->socket->deleteLater();
        d->socket = nullptr;
    }
    d->file->resize(0);
    d->file->seek(0);
    d->received = 0;
    d->lastActivityMs = QDateTime::currentMSecsSinceEpoch();
    const QHostAddress address = d->addresses.at(d->nextAddress++);
    auto* socket = new QTcpSocket(this);
    d->socket = socket;
    const QString name = QFileInfo(d->destination).fileName();
    connect(socket, &QTcpSocket::connected, socket, [d, socket] {
        socket->write(brocklink::Writer().u64(d->token).take());
        d->lastActivityMs = QDateTime::currentMSecsSinceEpoch();
    });
    connect(socket, &QTcpSocket::readyRead, socket, [this, d, name, socket] {
        if (m_download != d || d->socket != socket)
            return;
        const QByteArray data = socket->readAll();
        if (d->received + data.size() > d->size) {
            finishDownload(false, tr("peer sent more data than announced"));
            return;
        }
        d->file->write(data);
        d->received += data.size();
        d->lastActivityMs = QDateTime::currentMSecsSinceEpoch();
        emit progress(false, name, double(d->received) / double(d->size));
        if (d->received == d->size)
            finishDownload(true, QString());
    });
    connect(socket, &QTcpSocket::disconnected, socket, [this, d, socket] {
        if (m_download == d && d->socket == socket)
            finishDownload(d->received == d->size, tr("connection closed early"));
    });
    connect(socket, &QTcpSocket::errorOccurred, socket, [this, d, socket] {
        if (m_download != d || d->socket != socket)
            return;
        if (socket->state() != QAbstractSocket::ConnectedState && d->received == 0
            && d->nextAddress < d->addresses.size())
            connectNext(d); // this address is not reachable: try the next one
        else
            finishDownload(false, socket->errorString());
    });
    socket->connectToHost(address, d->port);
}

void BrockLinkTransfer::cancelDownload()
{
    if (m_download)
        finishDownload(false, tr("cancelled"));
}

void BrockLinkTransfer::finishDownload(bool ok, const QString& error)
{
    Download* d = m_download;
    if (!d)
        return;
    m_download = nullptr;
    if (d->watchdog) {
        d->watchdog->stop();
        delete d->watchdog;
    }
    if (d->socket) {
        d->socket->disconnect();
        d->socket->abort();
        d->socket->deleteLater();
    }
    d->file->close();
    QString failure = error;
    if (ok) {
        QFile::remove(d->destination);
        if (!QFile::rename(d->partPath, d->destination)) {
            ok = false;
            failure = tr("cannot store the received file");
        }
    }
    if (!ok)
        QFile::remove(d->partPath);
    const QString destination = d->destination;
    delete d->file;
    delete d;
    emit downloadFinished(ok, destination, failure);
}
