#pragma once

#include <QByteArray>
#include <QElapsedTimer>
#include <QHash>
#include <QHostAddress>
#include <QObject>
#include <QPointer>
#include <QFile>
#include <QTimer>
#include <memory>
#include <QString>
#include <QTcpServer>
#include <QTcpSocket>

// One-shot TCP file transfer between BROCKDJ instances.
//
// The sender registers a file with offer() and gets a random token; the token
// travels in the (UDP) load command. The receiver connects, presents the token
// (8 bytes, big endian) and receives exactly the announced bytes. A token works
// once and expires; the server never serves anything that was not offered.
class BrockLinkTransfer : public QObject
{
    Q_OBJECT

public:
    static constexpr qint64 kMaxFileSize = 4LL * 1024 * 1024 * 1024;
    static constexpr int kOfferLifetimeMs = 120000;

    explicit BrockLinkTransfer(QObject* parent = nullptr);
    ~BrockLinkTransfer() override;

    // Sender side. Returns false if the file cannot be offered.
    bool offer(const QString& path, quint16& port, quint64& token, qint64& size);

    // Receiver side. Writes to `destination` (via destination + ".part").
    // `addresses` are tried in order (a peer is often reachable on one of several interfaces only).
    void download(const QList<QHostAddress>& addresses, quint16 port, quint64 token, qint64 size,
                  const QString& destination);
    void download(const QHostAddress& address, quint16 port, quint64 token, qint64 size,
                  const QString& destination)
    {
        download(QList<QHostAddress>{address}, port, token, size, destination);
    }
    // A download that receives nothing for this long is given up (tests may shorten it).
    void setStallTimeoutMs(int ms) { m_stallTimeoutMs = ms; }
    void setConnectTimeoutMs(int ms) { m_connectTimeoutMs = ms; }
    [[nodiscard]] bool downloading() const { return m_download != nullptr; }
    void cancelDownload();
    void shutdown();

signals:
    // `sending` tells which side the numbers belong to.
    void progress(bool sending, const QString& name, double fraction);
    void downloadFinished(bool ok, const QString& destination, const QString& error);

private:
    struct Offer {
        QString path;
        qint64 size = 0;
        QElapsedTimer age;
    };
    struct Download {
        QTcpSocket* socket = nullptr;
        QString destination;
        QString partPath;
        qint64 size = 0;
        qint64 received = 0;
        QFile* file = nullptr;
        QList<QHostAddress> addresses;
        int nextAddress = 0;
        quint16 port = 0;
        quint64 token = 0;
        qint64 lastActivityMs = 0;
        QTimer* watchdog = nullptr;
    };

    void ensureServer();
    void onConnection();
    void serve(QTcpSocket* socket);
    void finishDownload(bool ok, const QString& error);
    void connectNext(Download* d);
    int m_stallTimeoutMs = 10000;
    int m_connectTimeoutMs = 4000;

    QTcpServer* m_server = nullptr;
    QHash<quint64, Offer> m_offers;
    Download* m_download = nullptr;
};
