#pragma once
#include "DjLinkProtocol.h"
#include <QFile>
#include <QSet>
#include <memory>
#include <functional>
#include <QThread>

namespace djlink
{
class LinkCatalog;
// One immutable virtual export. No client-supplied path ever reaches QFile.
struct Export {
    quint32 id = 0;
    QString path, title, artist;
    int seconds = 0, bpm100 = 0, format = 0;
    QByteArray alias;
    QByteArray preview, columns;
    QByteArray rgbOverview, bandOverview, bands, mono, smallCover, mediumCover, grid;
    QString libraryId, musicalKey, album, genre;
    quint32 artistId = 1, albumId = 1;
    QVariantList cues;
    qint16 gridOffset = 0;
    bool applyEdit(const QString& database, const Message& request, QByteArray& shifted);
    void addCue(int slot, double start, double end, QString label, QString color);
    void addPerformance(const QVariantList& memory, const QVariantList& loops);
    void setArtwork(const QByteArray& encoded);
    void readGrid(const QString& database);
    void setGrid(const QList<QPair<double, int>>& markers);
    void setWaveform(QByteArray rgb, QByteArray levels);
    int mediaCost() const;
    QByteArray rpc(QByteArrayView call, int service, quint16 mount, quint16 nfs, QFile& file,
        const QByteArray& accessGroup = {}, LinkCatalog* catalog = nullptr) const;
    QByteArray reply(const Message& request, QList<QVariantList>& menu, qint64 size, bool saved = false) const;
};

class LinkSource : public QThread
{
    Q_OBJECT
public:
    LinkSource(Export song, QHostAddress local, QHostAddress peer, QObject* parent);
    LinkSource(QString database, QHostAddress local, QSet<QHostAddress> targets, QObject* parent);
    // Owner-thread snapshot. The I/O thread receives its own copy via queued delivery.
    QSet<QHostAddress> targets;
    // Set before start(). The loader runs on a bounded worker pool.
    std::function<void(Export&, bool artwork, QThread*)> loadMedia;
    void setTargets(const QSet<QHostAddress>& players);
    QString editDatabase; // Empty unless explicitly authorized before start().
    const QString database;
    const std::unique_ptr<LinkCatalog> catalog;
    ~LinkSource() override;
    const Export song;
    const QHostAddress local, peer;
signals:
    void mountChanged(QHostAddress peer, bool mounted);
    void requestWaveform(quint32 track);
    void editSaved(quint32 track, QString libraryId, QVariantList cues, QByteArray shifted);
    void gridReady(quint32 track, QByteArray grid);
    void waveformReady(quint32 track, QByteArray columns, QByteArray preview);
    void targetsChanged(QSet<QHostAddress> players);
    void transferError(QString reason);
    void listening();
    void failed(QString error);

private:
    void run() override;
};
}
