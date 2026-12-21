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
    void download(const QHostAddress& address, quint16 port, quint64 token, qint64 size,
                  const QString& destination);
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
    };

    void ensureServer();
    void onConnection();
    void serve(QTcpSocket* socket);
    void finishDownload(bool ok, const QString& error);

    QTcpServer* m_server = nullptr;
    QHash<quint64, Offer> m_offers;
    Download* m_download = nullptr;
};
