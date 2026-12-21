#pragma once
#include <QImage>
#include "link/LinkSource.h"
#include "link/StageState.h"
#include <QElapsedTimer>
#include <QNetworkInterface>
#include <QPointer>
#include <QTimer>
#include <QUdpSocket>
#include <QtQml/qqmlregistration.h>

class DjNetwork : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QVariantMap playerDisplay MEMBER playerDisplay NOTIFY playerDisplayChanged)
    Q_PROPERTY(bool preparing MEMBER preparing NOTIFY changed)
    Q_PROPERTY(QString localIp READ localIp NOTIFY changed)
    Q_PROPERTY(QString diagnostics READ diagnostics NOTIFY updated)
    Q_PROPERTY(QVariantList devices READ devices NOTIFY updated)
    Q_PROPERTY(QString status MEMBER status NOTIFY changed)
    Q_PROPERTY(QString shared MEMBER shared NOTIFY changed)
    Q_PROPERTY(bool libraryShared READ libraryShared NOTIFY changed)
    Q_PROPERTY(bool running READ running NOTIFY changed)
public:
    explicit DjNetwork(QObject* parent = nullptr);
    Q_INVOKABLE QVariantList adapters() const;
    Q_INVOKABLE void setupEmulator();
    QString localIp() const { return running() ? address.ip().toString() : QString{}; }
    QString diagnostics() const;
    QVariantList devices() const;
    bool running() const { return clock.isActive(); }
    Q_INVOKABLE void start(QString ip, int mode);
    Q_INVOKABLE void stop();
    Q_INVOKABLE void share(QString device, QObject* deck, bool edits = false);
    Q_INVOKABLE void shareLibrary(bool edits = false);
    bool libraryShared() const { return server && server->catalog; }
    Q_INVOKABLE void unshare();
    Q_INVOKABLE void load(QString device);
    Q_INVOKABLE void loadLibrary(QString device, QString trackId);
    Q_INVOKABLE void stage(QString device);
    Q_INVOKABLE void retry(QString device);
signals:
    void playerEditStored(QString trackId, bool grid);
    void updated();
    void playerDisplayChanged();
    void changed();

private:
    friend class LinkWaveform;
    struct Peer {
        QHostAddress ip;
        int number = 0;
        qint64 seen = 0, statusAt = -1, channelsAt = -1, mixerAt = -1, faderAt = -1, mixAt = -1;
        quint32 pendingTrack = 0;
        qint64 pendingUntil = 0;
        djlink::PlayerClock playhead;
        QVariantMap fields;
        QByteArray grid, columns;
        quint64 generation = 0;
        bool requested = false;
        int deviceType = 0;
        bool player() const { return djlink::isLinkPlayer(number, deviceType, statusAt >= 0); }
    };
    bool loadReady(const Peer&) const;
    void sendLoad(const QString& device, quint32 track);
    void tick();
    void receive(QUdpSocket*);
    void query(Peer&, const QString&);
    void announce();
    void sendMedia(QHostAddress target, quint8 slot);
    void serve(djlink::LinkSource* source, bool edits);
    QHash<quint32, QVariantList> editedCues;
    QHash<quint32, QByteArray> editedGrids;
    void report(QString text);
    QList<QUdpSocket*> sockets;
    QMap<QString, Peer> peers;
    QMap<QString, djlink::StageState*> stages;
    QList<djlink::Adapter> candidates;
    QNetworkAddressEntry address;
    QByteArray mac;
    QTimer clock;
    QElapsedTimer elapsed;
    qint64 nextAnnouncement = 0;
    quint64 generation = 0;
    int number = 0, jobs = 0;
    QSet<QHostAddress> mediaRequested, acknowledged, mounted;
    bool preparing = false, laptop = false;
    int interfaceIndex = 0;
    quint8 presenceSequence = 0;
    quint32 received = 0, announced = 0;
    QSet<QHostAddress> introduced;
    void introduce(QHostAddress peer);
    QVariantMap playerDisplay;
    QString status, shared;
    QPointer<djlink::LinkSource> server;
};

#include <QQuickPaintedItem>

// Only the visible interval is painted. Keep the large binary payloads out
// of the QML roster and share immutable snapshots with the render thread.
class LinkWaveform : public QQuickPaintedItem
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(bool overview MEMBER overview NOTIFY optionsChanged)
    Q_PROPERTY(double seconds MEMBER seconds NOTIFY optionsChanged)
public:
    using QQuickPaintedItem::QQuickPaintedItem;
    Q_INVOKABLE void sample(DjNetwork* network, const QString& id, double position);
    void paint(QPainter* painter) override;
signals:
    void optionsChanged();
private:
    bool overview = false;
    QVariantList cues;
    double loopStart = 0, loopEnd = 0, duration = 0;
    double seconds = 8, cursor = -1, lastSpan = 0;
    // Render-thread cache. Keep one viewport of travel around the current view.
    QImage strip;
    QByteArray stripSource;
    double stripScale = 0;
    int stripOrigin = 0;
    QByteArray columns, grid;
};
