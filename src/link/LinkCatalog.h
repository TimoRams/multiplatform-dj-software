#pragma once
#include "LinkSource.h"
#include <QCache>
#include <QMap>

namespace djlink {
// CDJs maintain independent browsing and metadata menus on one connection.
struct CatalogMenu {
    QList<quint32> tracks;
    QList<QVariantList> rows;
};

class LinkCatalog {
public:
    bool read(const QString& path);
    QByteArray reply(const Message&, CatalogMenu&) const;
    const Export* track(quint32 id) const;
    const Export* libraryTrack(const QString& key) const { return track(ids.value(key)); }
    const Export* lookup(QByteArrayView args, quint32 procedure) const;
    QFile* open(const Export&);
    int size() const { return songs.size(); }
    int playlistCount() const { return lists.size(); }
private:
    struct Playlist {
        QString name;
        quint32 parent;
        QList<quint32> tracks;
    };
    struct Group {
        QString name;
        QList<quint32> tracks;
    };
    struct Index {
        QMap<QString, quint32> orderedIds;
        QList<Group> groups;
        quint32 add(const QString& name, quint32 track);
        const Group* find(quint32 id) const
        {
            return id && id <= groups.size() ? &groups.at(id - 1) : nullptr;
        }
    };
    Index artists, albums;
    QHash<QString,quint32> ids;
    QHash<quint32,Export> songs;
    QHash<quint32,qint64> sizes;
    QHash<QByteArray,quint32> aliases;
    QList<quint32> ordered;
    QList<Playlist> lists;
    QSet<quint32> folders;
    QCache<quint32,QFile> files{16};
};
}
