#pragma once

#include "library/devices/rekordbox/RekordboxDeviceSource.h"

namespace rekordbox {

class LocalRbDatabase final
{
public:
    enum class Status { Ready, Missing, Inaccessible, Invalid, Unsupported, KeyRequired, Busy };
    struct Result : DeviceSource::Result {
        Status status = Status::Invalid;
        QString format;
        QVector<quint32> members;
    };

    [[nodiscard]] static QString defaultPath();
    static void resolveMedia(const QString& database, Track& track);
    [[nodiscard]] Result readOnly(const QString& path, const QByteArray& passphrase = {},
                                  const QString& from = {}, const QString& to = {}) const;
    [[nodiscard]] Result readPlaylist(const QString& path, const QByteArray& passphrase,
                                     const Playlist& playlist) const;

private:
    [[nodiscard]] Result read(const QString& path, const QByteArray& passphrase,
                             const QString& from, const QString& to, const Playlist* playlist) const;
};

} // namespace rekordbox
