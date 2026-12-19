#pragma once

#include "library/RekordboxXml.h"
#include "library/devices/rekordbox/RekordboxTypes.h"

#include <QByteArray>
#include <QDir>
#include <QtEndian>

#include <array>

namespace rekordbox::usb {

template<typename T>
void littleEndian(QByteArray& data, qsizetype offset, T value)
{
    qToLittleEndian(value, data.data() + offset);
}

template<typename T>
void bigEndian(QByteArray& data, qsizetype offset, T value)
{
    qToBigEndian(value, data.data() + offset);
}

template<typename T>
void appendBig(QByteArray& data, T value)
{
    const auto offset = data.size();
    data.resize(offset + sizeof(T));
    bigEndian(data, offset, value);
}

inline constexpr quint32 contentLink = 0x0700;
inline constexpr quint32 masterDbId = 0x6a76e5b6;
inline constexpr int analysedBits = 105;

struct Name {
    QString text;
    quint32 artist = 0;
};

struct Cue {
    quint32 slot = 0; // 0 is a memory cue.
    quint32 start = 0;
    quint32 end = 0;
    bool loop = false;
    QString name;
    quint32 rgb = 0;
    quint8 colorIndex = 0;
};

struct Track {
    const brockdj::library::RekordboxXmlTrack* source = nullptr;
    QString fileName;
    QString audioPath;
    QString analysisPath;
    quint32 id = 0;
    quint32 artist = 0;
    quint32 album = 0;
    quint32 genre = 0;
    quint32 musicalKey = 0;
    quint32 tempo = 0;
    quint32 durationMs = 0;
    quint32 bitrate = 0;
    quint32 sampleRate = 0;
    quint32 fileSize = 0;
    quint16 bitDepth = 0;
    quint16 fileType = 0;
    quint8 color = 0;
    QList<Cue> cues;

    quint32 masterContentId() const { return id + 0x105; }
    quint32 durationSeconds() const { return (durationMs + quint64(500)) / 1000; }
};

struct Library {
    QVector<Playlist> playlists;
    std::array<QList<QByteArray>, 4> previousRows;
    bool updating = false;
    QString date;
    QList<Track> tracks;
    QList<Name> artists;
    QList<Name> albums;
    QList<Name> genres;
};

inline constexpr std::array keys{
    "C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B",
    "Cm", "Dbm", "Dm", "Ebm", "Em", "Fm", "F#m", "Gm", "Abm", "Am", "Bbm", "Bm"
};
inline constexpr std::array colors{"Pink", "Red", "Orange", "Yellow", "Green", "Aqua", "Blue", "Purple"};

QString writeFile(const QString& path, const QByteArray& data);
QString loadLegacyRows(const QString& path, Library& library);
QString writeLegacyIndex(const QString& path, const Library& library);
QString writeModernIndex(const QString& path, const Library& library);
QString writeAnalysis(const QDir& root, Track& track);

} // namespace rekordbox::usb
