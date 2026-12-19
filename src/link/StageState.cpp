#include "StageState.h"
#include "DjLinkProtocol.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QUuid>

namespace djlink
{
namespace
{
    QByteArray text(const QString& s)
    {
        QByteArray bytes(s.size() * 2, Qt::Uninitialized);
        qToBigEndian<quint16>(s.utf16(), s.size(), bytes.data());
        return be(bytes.size()) + bytes;
    }
    bool takeText(QByteArrayView& bytes, QString& value)
    {
        if (bytes.size() < 4)
            return false;
        auto length = word(bytes, 0);
        if (length > 16384 || length % 2 || length + 4 > bytes.size())
            return false;
        value.resize(length / 2);
        qFromBigEndian<quint16>(bytes.data() + 4, length / 2, value.data());
        bytes = bytes.sliced(4 + length);
        return true;
    }
}

StageState::StageState(QObject* parent, QHostAddress ip, quint16 port)
    : QObject(parent)
    , status(tr("StateMap wird verbunden …"))
    , host(ip)
    , token(QUuid::createUuid().toRfc4122())
{
    timeout.setSingleShot(true);
    connect(&timeout, &QTimer::timeout, this, &StageState::failed);
    for (auto* s : { &directory, &state }) {
        s->setReadBufferSize(65536);
        connect(s, &QTcpSocket::errorOccurred, this, &StageState::failed);
        connect(s, &QTcpSocket::disconnected, this, &StageState::failed);
    }
    connect(&directory, &QTcpSocket::readyRead, this, &StageState::directoryData);
    connect(&state, &QTcpSocket::readyRead, this, &StageState::stateData);
    connect(&state, &QTcpSocket::connected, this, [this] {
        state.write(be(0) + token + text("StateMap") + be(state.localPort()).right(2));
        for (int i = 1; i <= 4; ++i) {
            for (const auto* key : { "Play", "CurrentBPM", "Track/SongName", "Track/ArtistName",
                     "Track/CurrentKey", "Track/TrackLength" }) {
                const auto path = QStringLiteral("/Engine/Deck%1/").arg(i) + QString::fromLatin1(key);
                const auto sub = "smaa" + be(0x7d2) + text(path) + be(0);
                state.write(be(sub.size()) + sub);
            }
        }
    });
    timeout.start(8000);
    directory.connectToHost(host, port);
}

void StageState::failed()
{
    if (ended)
        return;
    ended = true;
    timeout.stop();
    directory.abort();
    state.abort();
    decks.clear();
    status = tr("StateMap nicht verfügbar");
}

void StageState::directoryData()
{
    services += directory.readAll();
    while (services.size() >= 20) {
        const auto type = word(services, 0);
        int length = 20;
        if (type == 2) {
            directory.write(be(2) + token);
        } else if (type == 1) {
            length = 44;
        } else if (!type) {
            if (services.size() < 24)
                return;
            const auto bytes = word(services, 20);
            if (bytes > 512 || bytes % 2)
                return failed();
            length = 26 + bytes;
            if (services.size() < length)
                return;
            if (services.mid(20, 4 + bytes) == text("StateMap")
                && state.state() == QTcpSocket::UnconnectedState) {
                auto port = qFromBigEndian<quint16>(services.data() + length - 2);
                if (port < 1024)
                    return failed();
                state.connectToHost(host, port);
            }
        } else {
            return failed();
        }
        if (services.size() < length)
            return;
        services.remove(0, length);
    }
}

void StageState::stateData()
{
    frames += state.readAll();
    while (frames.size() >= 4) {
        const auto length = word(frames, 0);
        if (length < 8 || length > 32768)
            return failed();
        if (frames.size() < length + 4)
            return;
        const auto frame = frames.mid(4, length);
        frames.remove(0, length + 4);
        if (!frame.startsWith("smaa") || word(frame, 4) != 0)
            continue;
        QByteArrayView data = QByteArrayView(frame).sliced(8);
        QString path, json;
        if (!takeText(data, path) || !takeText(data, json) || !path.startsWith("/Engine/Deck")
            || path.size() < 15)
            continue;
        const int deck = path[12].digitValue();
        const auto value = QJsonDocument::fromJson(json.toUtf8()).object();
        if (deck < 1 || deck > 4 || value.isEmpty())
            continue;
        timeout.stop();
        status = QStringLiteral("StateMap");
        auto& m = decks[deck];
        const auto key = path.mid(14);
        if (key == "Play")
            m["playing"] = value["state"].toBool();
        else if (key == "CurrentBPM")
            m["bpm"] = value["value"].toDouble();
        else if (key == "Track/SongName")
            m["title"] = value["string"].toString().left(256);
        else if (key == "Track/ArtistName")
            m["artist"] = value["string"].toString().left(256);
        else if (key == "Track/CurrentKey")
            m["key"] = value["string"].toString().left(32);
        else if (key == "Track/TrackLength")
            m["duration"] = value["value"].toDouble();
    }
}
}
