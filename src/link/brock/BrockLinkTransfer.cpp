#include "BrockLinkTransfer.h"

#include "link/brock/BrockLinkCodec.h"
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

void BrockLinkTransfer::download(const QHostAddress& address, quint16 port, quint64 token, qint64 size,
                                 const QString& destination)
{
    if (m_download) {
        emit downloadFinished(false, destination, tr("another transfer is running"));
        return;
    }
    if (size <= 0 || size > kMaxFileSize) {
        emit downloadFinished(false, destination, tr("invalid file size"));
        return;
    }
    QDir().mkpath(QFileInfo(destination).absolutePath());
    auto* d = new Download;
    d->destination = destination;
    d->partPath = destination + QStringLiteral(".part");
    d->size = size;
    d->file = new QFile(d->partPath);
    if (!d->file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        delete d->file;
        delete d;
        emit downloadFinished(false, destination, tr("cannot write the cache folder"));
        return;
    }
    d->socket = new QTcpSocket(this);
    m_download = d;
    const QString name = QFileInfo(destination).fileName();
    connect(d->socket, &QTcpSocket::connected, d->socket, [d, token] {
        d->socket->write(brocklink::Writer().u64(token).take());
    });
    connect(d->socket, &QTcpSocket::readyRead, d->socket, [this, d, name] {
        if (m_download != d)
            return;
        const QByteArray data = d->socket->readAll();
        if (d->received + data.size() > d->size) {
            finishDownload(false, tr("peer sent more data than announced"));
            return;
        }
        d->file->write(data);
        d->received += data.size();
        emit progress(false, name, double(d->received) / double(d->size));
        if (d->received == d->size)
            finishDownload(true, QString());
    });
    connect(d->socket, &QTcpSocket::disconnected, d->socket, [this, d] {
        if (m_download == d)
            finishDownload(d->received == d->size, tr("connection closed early"));
    });
    connect(d->socket, &QTcpSocket::errorOccurred, d->socket, [this, d] {
        if (m_download == d)
            finishDownload(false, d->socket->errorString());
    });
    // A stalled transfer must not block the next one forever.
    QTimer::singleShot(15000, d->socket, [this, d] {
        if (m_download == d && d->received == 0)
            finishDownload(false, tr("peer did not answer"));
    });
    d->socket->connectToHost(address, port);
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
    d->socket->disconnect();
    d->socket->abort();
    d->socket->deleteLater();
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
