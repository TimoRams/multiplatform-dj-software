#pragma once

#include <QByteArray>
#include <QHostAddress>
#include <QNetworkInterface>
#include <QVariantMap>
#include <QtEndian>
#include <optional>

namespace djlink
{
inline constexpr char magic[] = "Qspt1WmJOL";
inline quint8 byte(QByteArrayView p, int i) { return quint8(p[i]); }
inline quint32 word(QByteArrayView p, int i) { return qFromBigEndian<quint32>(p.data() + i); }
// Only ordinary player numbers can be addressed by our load command.
// Some all-in-ones announce type 7. A real player status also establishes
// the role if the enclosure uses a different discovery type.
inline bool isLinkPlayer(int number, int deviceType, bool hasStatus)
{
    return number >= 1 && number <= 6 && (hasStatus || deviceType == 1 || deviceType == 7);
}
inline bool asksForLaptopMedia(QByteArrayView p)
{
    // CDJ-3000 places the sender IP at 36, followed by two big-endian words.
    return p.size() >= 48 && p.startsWith(magic) && p[10] == 5 && word(p, 40) == 17
        && (word(p, 44) == 4 || word(p, 44) == 3);
}
inline QByteArray be(quint32 value)
{
    value = qToBigEndian(value);
    return QByteArray(reinterpret_cast<const char*>(&value), 4);
}
struct Event {
    int number = 0;
    QString model;
    QString token;
    QVariantMap fields;
};
std::optional<Event> decode(quint16 port, QByteArrayView data);
struct Adapter {
    QNetworkAddressEntry address;
    int index;
    QByteArray mac;
};
int discoveryAdapter(const QList<Adapter>& adapters, quint32 incomingIndex, const QHostAddress& sender,
    quint16 port, QByteArrayView data);
QByteArray announcement(int number, const QHostAddress& ip, const QByteArray& mac, int peers);

QByteArray loadTrackCommand(int player, quint32 track);
QByteArray laptopPacket(int type, int size);
QByteArray displaySettings(const QVariantMap& options);
QByteArray laptopPresence(const QHostAddress& ip, const QByteArray& mac, quint8 counter);
// Display only. Never feed an extrapolated time back into transport or sync.
struct LoopRange {
    double start = 0, end = 0;
    bool aligned = false;
};
struct PlayerClock {
    void observe(qint64 now, const QVariantMap& fields, QByteArrayView grid);
    void precise(qint64 now, double seconds);
    void status(qint64 now, quint32 beat, double rate, double bpm, QByteArrayView grid);
    double position(qint64 now) const;
    bool hasPositionSince(qint64 since) const { return lastExact >= 0 && lastExact >= since; }
    bool estimated(qint64 now) const { return lastExact < 0 || now - lastExact > 250; }
private:
    LoopRange loop;
    double anchor = 0, speed = 0, lastReported = -1;
    double transportRate = 0, correction = 0;
    bool cruising = false;
    qint64 at = -1, lastExact = -1, beatAt = -1;
    quint32 lastBeat = 0;
    bool hadGrid = false, trackingJog = false;
};
struct Message {
    quint32 id = 0;
    quint16 type = 0;
    QVariantList args;
    QByteArray encode() const;
    // Return consumed bytes, zero for partial input, -1 on invalid framing.
    int parse(QByteArrayView data);
};
QByteArray detailColumns(QByteArrayView blob, bool rgb, int duration);
QString previewImage(const QByteArray& blob);
QByteArray normalizedGrid(QByteArrayView payload);
LoopRange displayLoop(const QVariantMap& fields, QByteArrayView grid);
QVariantList decodeCues(const Message& message);
QVariantMap fetch(const QHostAddress& host, int localNumber, int slot, quint32 track, bool gridOnly = false, int trackType = 1);
}
