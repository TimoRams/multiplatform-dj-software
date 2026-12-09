#include "RekordboxXml.h"
#include "library/MusicalKeyNotation.h"

#include <QDate>
#include <QFile>
#include <QHash>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTimeZone>
#include <QUrl>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

#include <algorithm>
#include <cmath>

namespace brockdj::library {

namespace {

constexpr int kMaxBeats = 40'000;   // ~5 h at 130 BPM; guards malformed tempo lists

QString colorFromRgb(const QXmlStreamAttributes& a)
{
    if (!a.hasAttribute(QStringLiteral("Red")))
        return {};
    const auto channel = [&a](const char* name) {
        return std::clamp(a.value(QLatin1String(name)).toInt(), 0, 255);
    };
    return QStringLiteral("#%1%2%3")
        .arg(channel("Red"), 2, 16, QLatin1Char('0'))
        .arg(channel("Green"), 2, 16, QLatin1Char('0'))
        .arg(channel("Blue"), 2, 16, QLatin1Char('0'));
}

QString colorFromHex(QStringView value)
{
    QString v = value.trimmed().toString();
    if (v.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive))
        v = v.mid(2);
    bool ok = false;
    const uint rgb = v.toUInt(&ok, 16);
    if (!ok || v.isEmpty())
        return {};
    return QStringLiteral("#%1").arg(rgb & 0xFFFFFF, 6, 16, QLatin1Char('0'));
}

double toDouble(QStringView value)
{
    bool ok = false;
    const double v = value.trimmed().toDouble(&ok);
    return ok && std::isfinite(v) ? v : 0.0;
}

RekordboxXmlTrack readTrack(const QXmlStreamAttributes& a)
{
    RekordboxXmlTrack t;
    t.key = a.value(QStringLiteral("TrackID")).toString();
    t.path = rekordboxLocationToPath(a.value(QStringLiteral("Location")).toString());
    t.title = a.value(QStringLiteral("Name")).toString().trimmed();
    t.artist = a.value(QStringLiteral("Artist")).toString().trimmed();
    t.album = a.value(QStringLiteral("Album")).toString().trimmed();
    t.genre = a.value(QStringLiteral("Genre")).toString().trimmed();
    t.comment = a.value(QStringLiteral("Comments")).toString().trimmed();
    t.musicalKey = musicalKeyToCamelot(a.value(QStringLiteral("Tonality")).toString());
    t.color = colorFromHex(a.value(QStringLiteral("Colour")));
    t.durationSec = a.value(QStringLiteral("TotalTime")).toInt();
    t.bitrateKbps = a.value(QStringLiteral("BitRate")).toInt();
    // Stars are stored as 0, 51, 102, 153, 204, 255.
    t.rating = std::clamp((a.value(QStringLiteral("Rating")).toInt() + 25) / 51, 0, 5);
    t.playCount = std::max(0, a.value(QStringLiteral("PlayCount")).toInt());
    const QDate added = QDate::fromString(a.value(QStringLiteral("DateAdded")).toString(), Qt::ISODate);
    if (added.isValid())
        t.dateAdded = added.startOfDay(QTimeZone::utc()).toSecsSinceEpoch();
    t.bpm = toDouble(a.value(QStringLiteral("AverageBpm")));
    return t;
}

} // namespace

QString rekordboxLocationToPath(const QString& location)
{
    QString value = location.trimmed();
    if (value.isEmpty())
        return {};
    if (value.startsWith(QStringLiteral("file://localhost/"), Qt::CaseInsensitive))
        value = value.mid(16);
    else if (value.startsWith(QStringLiteral("file://"), Qt::CaseInsensitive))
        value = value.mid(7);
    value = QUrl::fromPercentEncoding(value.toUtf8());
    static const QRegularExpression drive(QStringLiteral("^/[A-Za-z]:[/\\\\]"));
    if (drive.match(value).hasMatch())
        value = value.mid(1);
    return value;
}

QString musicalKeyToCamelot(const QString& key)
{
    return canonicalCamelotKey(key);
}

bool writeRekordboxXml(const QString& path, const RekordboxXmlLibrary& library, QString* error)
{
    const auto fail = [error](const QString& message) {
        if (error)
            *error = message;
        return false;
    };
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return fail(file.errorString());

    QXmlStreamWriter xml(&file);
    xml.setAutoFormatting(true);
    const auto attribute = [&xml](const char* name, const QString& value) {
        xml.writeAttribute(QLatin1String(name), value);
    };
    const auto number = [&attribute](const char* name, auto value) {
        attribute(name, QString::number(value));
    };
    const auto decimal = [&attribute](const char* name, double value) {
        attribute(name, QString::number(value, 'f', 8));
    };
    xml.writeStartDocument();
    xml.writeStartElement(QStringLiteral("DJ_PLAYLISTS"));
    attribute("Version", QStringLiteral("1.0.0"));
    xml.writeEmptyElement(QStringLiteral("PRODUCT"));
    attribute("Name", QStringLiteral("BrockDJ"));
    attribute("Version", QStringLiteral("1.0"));
    attribute("Company", QStringLiteral("BrockDJ"));
    xml.writeStartElement(QStringLiteral("COLLECTION"));
    number("Entries", library.tracks.size());
    for (const auto& track : library.tracks) {
        xml.writeStartElement(QStringLiteral("TRACK"));
        attribute("TrackID", track.key);
        attribute("Location", QUrl::fromLocalFile(track.path).toString(QUrl::FullyEncoded));
        attribute("Name", track.title);
        attribute("Artist", track.artist);
        attribute("Album", track.album);
        attribute("Genre", track.genre);
        attribute("Comments", track.comment);
        attribute("Tonality", track.musicalKey);
        if (track.color.size() == 7 && track.color.startsWith(u'#'))
            attribute("Colour", QStringLiteral("0x") + track.color.mid(1));
        if (track.dateAdded > 0) {
            const auto date = QDateTime::fromSecsSinceEpoch(track.dateAdded, QTimeZone::utc()).date();
            attribute("DateAdded", date.toString(Qt::ISODate));
        }
        number("Rating", std::clamp(track.rating, 0, 5) * 51);
        number("PlayCount", track.playCount);
        number("TotalTime", track.durationSec);
        number("BitRate", track.bitrateKbps);
        decimal("AverageBpm", track.bpm);
        for (const auto& tempo : track.tempos) {
            xml.writeEmptyElement(QStringLiteral("TEMPO"));
            decimal("Inizio", tempo.positionSec);
            decimal("Bpm", tempo.bpm);
            attribute("Metro", QStringLiteral("4/4"));
            number("Battito", tempo.beatInBar);
        }
        for (const auto& mark : track.marks) {
            xml.writeEmptyElement(QStringLiteral("POSITION_MARK"));
            attribute("Name", mark.name);
            number("Type", mark.loop ? 4 : 0);
            number("Num", mark.hotCueIndex);
            decimal("Start", mark.startSec);
            if (mark.loop)
                decimal("End", mark.endSec);
            bool colorOk = false;
            const uint color = mark.color.mid(1).toUInt(&colorOk, 16);
            if (colorOk && mark.color.size() == 7 && mark.color.startsWith(u'#')) {
                number("Red", (color >> 16) & 255);
                number("Green", (color >> 8) & 255);
                number("Blue", color & 255);
            }
        }
        xml.writeEndElement();
    }
    xml.writeEndElement();
    const auto writeNode = [&](const auto& self, const RekordboxXmlNode& node) -> void {
        xml.writeStartElement(QStringLiteral("NODE"));
        attribute("Name", node.name);
        number("Type", node.folder ? 0 : 1);
        if (node.folder) {
            number("Count", node.children.size());
            for (const auto& child : node.children)
                self(self, child);
        } else {
            number("KeyType", 0);
            number("Entries", node.trackKeys.size());
            for (const auto& key : node.trackKeys) {
                xml.writeEmptyElement(QStringLiteral("TRACK"));
                attribute("Key", key);
            }
        }
        xml.writeEndElement();
    };
    xml.writeStartElement(QStringLiteral("PLAYLISTS"));
    writeNode(writeNode, {QStringLiteral("ROOT"), true, library.playlists, {}});
    xml.writeEndElement();
    xml.writeEndElement();
    xml.writeEndDocument();
    if (xml.hasError() || !file.commit())
        return fail(file.errorString());
    return true;
}

QList<RekordboxBeat> expandRekordboxBeats(const QList<RekordboxXmlTempo>& tempos, double durationSec)
{
    QList<RekordboxBeat> beats;
    for (qsizetype i = 0; i < tempos.size() && beats.size() < kMaxBeats; ++i) {
        const RekordboxXmlTempo& node = tempos[i];
        if (node.bpm <= 0.0 || node.bpm > 1000.0 || node.positionSec < 0.0)
            continue;
        const double end = i + 1 < tempos.size() ? tempos[i + 1].positionSec
                                                 : std::max(durationSec, node.positionSec);
        const double step = 60.0 / node.bpm;
        int beat = std::clamp(node.beatInBar, 1, 4);
        for (int n = 0; beats.size() < kMaxBeats; ++n) {
            const double position = node.positionSec + n * step;
            if (n > 0 && position >= end - 1e-6)
                break;
            if (!beats.isEmpty() && position <= beats.last().positionSec + 1e-6)
                break;
            beats.append({position, beat, node.bpm});
            beat = beat % 4 + 1;
        }
    }
    return beats;
}

bool parseRekordboxXml(const QByteArray& data, RekordboxXmlLibrary& out, QString* error)
{
    out = {};
    QXmlStreamReader xml(data);
    bool sawRoot = false;
    bool inCollection = false;
    RekordboxXmlTrack* track = nullptr;
    // Stack of open playlist nodes; the first entry is the ROOT node.
    QList<RekordboxXmlNode> nodes;
    QList<bool> nodeIsKeyedByPath;

    while (!xml.atEnd()) {
        const auto token = xml.readNext();
        if (token == QXmlStreamReader::StartElement) {
            const auto name = xml.name();
            const auto a = xml.attributes();
            if (name == QLatin1String("DJ_PLAYLISTS")) {
                sawRoot = true;
            } else if (name == QLatin1String("COLLECTION")) {
                inCollection = true;
            } else if (name == QLatin1String("TRACK") && inCollection) {
                out.tracks.append(readTrack(a));
                track = &out.tracks.last();
            } else if (name == QLatin1String("TEMPO") && track) {
                track->tempos.append({toDouble(a.value(QStringLiteral("Inizio"))),
                                      toDouble(a.value(QStringLiteral("Bpm"))),
                                      a.value(QStringLiteral("Battito")).toInt()});
            } else if (name == QLatin1String("POSITION_MARK") && track) {
                const int type = a.value(QStringLiteral("Type")).toInt();
                if (type != 0 && type != 4)
                    continue;   // fade/load markers have no BrockDJ counterpart
                RekordboxXmlMark mark;
                mark.name = a.value(QStringLiteral("Name")).toString();
                mark.startSec = toDouble(a.value(QStringLiteral("Start")));
                mark.loop = type == 4 && a.hasAttribute(QStringLiteral("End"));
                mark.endSec = mark.loop ? toDouble(a.value(QStringLiteral("End"))) : -1.0;
                if (mark.loop && mark.endSec <= mark.startSec)
                    mark.loop = false;
                const int num = a.hasAttribute(QStringLiteral("Num")) ? a.value(QStringLiteral("Num")).toInt() : -1;
                mark.hotCueIndex = num >= 0 && num < 8 ? num : -1;
                mark.color = colorFromRgb(a);
                track->marks.append(mark);
            } else if (name == QLatin1String("NODE")) {
                RekordboxXmlNode node;
                node.name = a.value(QStringLiteral("Name")).toString();
                node.folder = a.value(QStringLiteral("Type")) == QLatin1String("0");
                nodes.append(node);
                nodeIsKeyedByPath.append(a.value(QStringLiteral("KeyType")) == QLatin1String("1"));
            } else if (name == QLatin1String("TRACK") && !nodes.isEmpty()) {
                const QString key = a.value(QStringLiteral("Key")).toString();
                if (!key.isEmpty())
                    nodes.last().trackKeys.append(nodeIsKeyedByPath.last() ? rekordboxLocationToPath(key) : key);
            }
        } else if (token == QXmlStreamReader::EndElement) {
            const auto name = xml.name();
            if (name == QLatin1String("COLLECTION")) {
                inCollection = false;
            } else if (name == QLatin1String("TRACK")) {
                track = nullptr;
            } else if (name == QLatin1String("NODE") && !nodes.isEmpty()) {
                RekordboxXmlNode done = nodes.takeLast();
                nodeIsKeyedByPath.removeLast();
                if (!nodes.isEmpty())
                    nodes.last().children.append(done);
                else
                    out.playlists = done.children;   // ROOT itself is not a playlist
            }
        }
    }
    if (xml.hasError() || !sawRoot) {
        if (error)
            *error = xml.hasError() ? xml.errorString() : QStringLiteral("Keine Rekordbox-XML-Datei");
        return false;
    }
    return true;
}

bool readRekordboxXml(const QString& path, RekordboxXmlLibrary& out, QString* error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = file.errorString();
        return false;
    }
    return parseRekordboxXml(file.readAll(), out, error);
}

} // namespace brockdj::library
