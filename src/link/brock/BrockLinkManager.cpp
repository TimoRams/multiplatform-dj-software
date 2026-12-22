#include "BrockLinkManager.h"

#include <QDateTime>
#include <QDebug>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QHostAddress>
#include <QHostInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QNetworkInterface>
#include <QPointer>
#include <QThreadPool>
#include <QMutex>
#include <QMutexLocker>
#include <QVariantMap>

#include <algorithm>
#include <tuple>
#include <cmath>


namespace {
// Hashing a whole audio file takes long; the result is kept for as long as the file is unchanged.
QByteArray sha256File(const QString& path)
{
    static QMutex mutex;
    static QHash<QString, std::tuple<qint64, qint64, QByteArray>> known;
    const QFileInfo info(path);
    const qint64 size = info.size();
    const qint64 modified = info.lastModified().toMSecsSinceEpoch();
    {
        QMutexLocker lock(&mutex);
        const auto found = known.constFind(path);
        if (found != known.cend() && std::get<0>(*found) == size && std::get<1>(*found) == modified)
            return std::get<2>(*found);
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file))
        return {};
    const QByteArray result = hash.result();
    QMutexLocker lock(&mutex);
    if (known.size() > 512)
        known.clear();
    known.insert(path, {size, modified, result});
    return result;
}

constexpr int kStateIntervalMs = 33;
constexpr int kHelloIntervalMs = 1000;
constexpr int kPeerTimeoutMs = 3500;
constexpr qint64 kIdleStateMs = 250;

QString remoteKey(const QUuid& instance, int slot)
{
    return instance.toString(QUuid::WithoutBraces) + QLatin1Char('/') + QString::number(slot);
}

QString slotLetter(int slot) { return QString(QChar('A' + std::clamp(slot, 0, 25))); }
}

BrockLinkManager::BrockLinkManager(QObject* parent)
    : QObject(parent)
{
    m_startMs = QDateTime::currentMSecsSinceEpoch();
    m_sendCounter = static_cast<quint64>(m_startMs) << 16;
    m_group = brocklink::GroupKey::generate(); // replaced by the stored group when a key file is set
    m_clock.start();
    m_name = QStringLiteral("%1 #%2").arg(QHostInfo::localHostName(),
                                         m_instance.toString(QUuid::WithoutBraces).left(4));
    m_stateTimer.setInterval(kStateIntervalMs);
    m_stateTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_stateTimer, &QTimer::timeout, this, [this] { sendStates(); });
    m_helloTimer.setInterval(kHelloIntervalMs);
    connect(&m_helloTimer, &QTimer::timeout, this, [this] { prunePeers(); sendHello(); });
    m_transfer = new BrockLinkTransfer(this);
    connect(m_transfer, &BrockLinkTransfer::progress, this,
            [this](bool sending, const QString& name, double fraction) {
                setTransfer(sending ? tr("Sending %1").arg(name) : tr("Receiving %1").arg(name), fraction);
            });
    connect(m_transfer, &BrockLinkTransfer::downloadFinished, this,
            [this](bool ok, const QString& path, const QString& error) { finishRemoteLoad(ok, path, error); });
    recompute(); // a lone player has its slots before anything is linked
}

BrockLinkManager::~BrockLinkManager() { shutdown(); }

void BrockLinkManager::shutdown()
{
    if (m_socket)
        sendDatagram(brocklink::encodeGoodbye(m_instance));
    if (m_transfer)
        m_transfer->shutdown();
    m_stateTimer.stop();
    m_helloTimer.stop();
    closeSocket();
}

QString BrockLinkManager::manualRole() const
{
    switch (m_manualRole) {
    case brocklink::ManualRole::Master: return QStringLiteral("master");
    case brocklink::ManualRole::Client: return QStringLiteral("client");
    default: return QStringLiteral("auto");
    }
}

void BrockLinkManager::setManualRole(const QString& role)
{
    const auto next = role == QLatin1String("master") ? brocklink::ManualRole::Master
        : role == QLatin1String("client") ? brocklink::ManualRole::Client
        : brocklink::ManualRole::Auto;
    if (next == m_manualRole)
        return;
    m_manualRole = next;
    recompute();
    sendHello();
    emit roleChanged();
}

void BrockLinkManager::setSlotBase(int base)
{
    base = std::clamp(base, -1, brocklink::kMaxSlots - 1);
    if (base == m_slotBase)
        return;
    m_slotBase = base;
    emit slotBaseChanged();
    recompute();
    sendHello();
}

void BrockLinkManager::setDeckCount(int count)
{
    count = count <= 1 ? 1 : count == 2 ? 2 : 4;
    if (count == m_deckCount)
        return;
    // Keep the player in its column when the user switches between single and
    // two-deck mode: what was single B becomes B+D, single A becomes A+C.
    if (m_placementFollowsMode && !m_slots.isEmpty() && m_slots.first() >= 0
        && ((m_deckCount == 1 && count == 2) || (m_deckCount == 2 && count == 1))) {
        const int column = m_slots.first();
        const int base = count == 2 ? column % 2 : column;
        if (base != m_slotBase) {
            m_slotBase = base;
            emit slotBaseChanged();
        }
    }
    m_deckCount = count;
    recompute();
    sendHello();
}

void BrockLinkManager::setEnabled(bool on)
{
    if (on == m_enabled)
        return;
    m_enabled = on;
    if (on) {
        // Received files are only kept for a week.
        const QDir cache(cacheDirectory());
        const auto old = cache.entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
        for (const auto& info : old)
            if (info.lastModified().daysTo(QDateTime::currentDateTime()) > 7)
                QFile::remove(info.absoluteFilePath());
        if (openSocket()) {
            m_stateTimer.start();
            m_helloTimer.start();
            recompute();
            sendHello();
            setStatus(tr("Searching for BROCKDJ players…"));
        }
    } else {
        sendDatagram(brocklink::encodeGoodbye(m_instance));
        m_transfer->shutdown();
        m_lostPeers.clear();
        m_remoteHeld.clear();
        emit warningChanged();
        m_stateTimer.stop();
        m_helloTimer.stop();
        closeSocket();
        m_peers.clear();
        qDeleteAll(m_remote);
        m_remote.clear();
        m_slots.clear();
        m_master = {};
        m_playsNoAudio = false;
        recompute(); // a lone player still has its slots
        updateRouteTable();
        setStatus(QString());
        emit peersChanged();
        emit remoteDecksChanged();
        emit slotsChanged();
        emit roleChanged();
    }
    emit enabledChanged();
}

bool BrockLinkManager::openSocket()
{
    closeSocket();
    auto* socket = new QUdpSocket(this);
    if (!socket->bind(QHostAddress::AnyIPv4, brocklink::kPort,
                      QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint)) {
        setStatus(tr("Link port unavailable: %1").arg(socket->errorString()));
        delete socket;
        m_enabled = false;
        return false;
    }
    socket->setSocketOption(QAbstractSocket::MulticastLoopbackOption, 1);
    socket->setSocketOption(QAbstractSocket::MulticastTtlOption, 1);
    const QHostAddress group(QString::fromLatin1(brocklink::kGroup));
    int joined = 0;
    for (const auto& iface : QNetworkInterface::allInterfaces()) {
        const auto flags = iface.flags();
        if (!(flags & QNetworkInterface::IsUp) || !(flags & QNetworkInterface::IsRunning)
            || !(flags & QNetworkInterface::CanMulticast))
            continue;
        if (socket->joinMulticastGroup(group, iface))
            ++joined;
    }
    if (joined == 0) {
        // Offline machine: two instances still find each other over loopback.
        for (const auto& iface : QNetworkInterface::allInterfaces())
            if ((iface.flags() & QNetworkInterface::IsLoopBack) && socket->joinMulticastGroup(group, iface))
                ++joined;
    }
    if (joined == 0 && !socket->joinMulticastGroup(group)) {
        setStatus(tr("No network interface for BROCKDJ Link"));
        delete socket;
        m_enabled = false;
        return false;
    }
    connect(socket, &QUdpSocket::readyRead, this, [this] { readPending(); });
    m_socket = socket;
    return true;
}

void BrockLinkManager::closeSocket()
{
    if (!m_socket)
        return;
    m_socket->close();
    m_socket->deleteLater();
    m_socket = nullptr;
}

void BrockLinkManager::sendDatagram(const QByteArray& payload)
{
    if (!m_socket)
        return;
    const QByteArray data = brocklink::seal(m_group, m_instance, ++m_sendCounter, payload);
    const QHostAddress group(QString::fromLatin1(brocklink::kGroup));
    bool sent = false;
    for (const auto& iface : QNetworkInterface::allInterfaces()) {
        const auto flags = iface.flags();
        if (!(flags & QNetworkInterface::IsUp) || !(flags & QNetworkInterface::CanMulticast))
            continue;
        m_socket->setMulticastInterface(iface);
        sent |= m_socket->writeDatagram(data, group, brocklink::kPort) >= 0;
    }
    if (!sent) {
        for (const auto& iface : QNetworkInterface::allInterfaces()) {
            if (!(iface.flags() & QNetworkInterface::IsLoopBack))
                continue;
            m_socket->setMulticastInterface(iface);
            m_socket->writeDatagram(data, group, brocklink::kPort);
        }
    }
}

brocklink::Member BrockLinkManager::selfMember() const
{
    brocklink::Member m;
    m.instance = m_instance;
    m.startMs = m_startMs;
    m.manualRole = m_playsNoAudio ? brocklink::ManualRole::Client
                 : wantsHub() ? brocklink::ManualRole::Master : m_manualRole;
    m.audioHub = wantsHub();
    m.sharesLibrary = m_shareLibrary;
    m.manualSlotBase = m_slotBase;
    m.deckSlots = m_slots;
    return m;
}

std::vector<brocklink::Member> BrockLinkManager::peerMembers() const
{
    std::vector<brocklink::Member> out;
    out.reserve(static_cast<std::size_t>(m_peers.size()));
    for (const auto& peer : m_peers)
        out.push_back(peer.member);
    return out;
}

void BrockLinkManager::sendHello()
{
    if (!m_socket)
        return;
    brocklink::Hello hello;
    hello.instance = m_instance;
    hello.startMs = m_startMs;
    hello.name = m_name;
    hello.manualRole = selfMember().manualRole;
    hello.audioHub = wantsHub();
    hello.sharesLibrary = m_shareLibrary && static_cast<bool>(m_catalogProvider);
    hello.manualSlotBase = static_cast<qint8>(m_slotBase);
    for (int slot : m_slots)
        if (slot >= 0)
            hello.deckSlots.push_back(static_cast<quint8>(slot));
    sendDatagram(brocklink::encode(hello));
}

void BrockLinkManager::sendStates()
{
    if (!m_socket || !m_provider)
        return;
    const qint64 now = m_clock.elapsed();
    for (int i = 0; i < effectiveDeckCount() && i < static_cast<int>(m_lastSentPos.size()) && i < m_slots.size(); ++i) {
        const int slot = m_slots[i];
        if (slot < 0)
            continue;
        auto sample = m_provider(i);
        if (!sample)
            continue;
        const auto idx = static_cast<std::size_t>(i);
        const bool moved = std::abs(sample->positionSec - m_lastSentPos[idx]) > 1e-4;
        if (!sample->playing && !moved && now - m_lastSentMs[idx] < kIdleStateMs)
            continue;
        m_lastSentPos[idx] = sample->positionSec;
        m_lastSentMs[idx] = now;
        sample->instance = m_instance;
        sample->slot = static_cast<quint8>(slot);
        sample->sentAtUs = BrockLinkRemoteDeck::wallNowUs();
        sendDatagram(brocklink::encode(*sample));
    }
}

void BrockLinkManager::readPending()
{
    bool peersDirty = false;
    while (m_socket && m_socket->hasPendingDatagrams()) {
        QByteArray datagram(static_cast<qsizetype>(m_socket->pendingDatagramSize()), Qt::Uninitialized);
        QHostAddress from;
        m_socket->readDatagram(datagram.data(), datagram.size(), &from);
        if (datagram.size() > 1500)
            continue;
        const auto opened = brocklink::open(m_group, datagram);
        if (!opened) {
            // Only count frames that look like BROCKDJ Link but are not ours (other group / forged).
            if (datagram.size() >= 5 && static_cast<quint8>(datagram[0]) == 0x42
                && static_cast<quint8>(datagram[1]) == 0x52 && ++m_rejected > 0)
                emit rejectedChanged();
            continue;
        }
        {
            // The same datagram arrives once per interface of the sender, each with its own source
            // address. Which of them can be reached for a download is not known: keep them all.
            bool v4 = false;
            const quint32 raw = from.toIPv4Address(&v4);
            if (v4) {
                const QHostAddress address(raw);
                auto& list = m_peerAddresses[opened->sender];
                list.removeAll(address);
                list.prepend(address);
                while (list.size() > 6)
                    list.removeLast();
            }
        }
        if (!m_windows[opened->sender].accept(opened->counter))
            continue; // duplicate or replay
        const QByteArray& data = opened->payload;
        const auto type = brocklink::peekType(data);
        if (!type)
            continue;
        if (*type == brocklink::MessageType::Hello) {
            const auto hello = brocklink::decodeHello(data);
            if (!hello || hello->instance == m_instance || hello->instance != opened->sender)
                continue;
            auto& peer = m_peers[hello->instance];
            const bool isNewPeer = peer.member.instance.isNull();
            brocklink::Member member;
            member.instance = hello->instance;
            member.startMs = hello->startMs;
            member.manualRole = hello->manualRole;
            member.manualSlotBase = hello->manualSlotBase;
            member.audioHub = hello->audioHub;
            member.sharesLibrary = hello->sharesLibrary;
            for (quint8 slot : hello->deckSlots)
                member.deckSlots.push_back(slot);
            const bool changed = peer.member.instance.isNull() || peer.name != hello->name
                || peer.member.deckSlots != member.deckSlots || peer.member.manualRole != member.manualRole
                || peer.member.manualSlotBase != member.manualSlotBase || peer.member.audioHub != member.audioHub
                || peer.member.sharesLibrary != member.sharesLibrary
                || peer.member.startMs != member.startMs;
            peer.member = member;
            peer.name = hello->name;
            peer.lastSeen.start();
            {
                bool v4 = false;
                const quint32 raw = from.toIPv4Address(&v4);
                peer.address = v4 ? QHostAddress(raw) : from;
            }
            if (m_lostPeers.remove(hello->instance) > 0)
                emit warningChanged();
            if (isNewPeer && m_settingsSync)
                emit peerJoined();
            peersDirty |= changed;
        } else if (*type == brocklink::MessageType::Setting) {
            const auto setting = brocklink::decodeSetting(data);
            if (setting && m_settingsSync && setting->sender == opened->sender
                && setting->sender != m_instance && m_peers.contains(setting->sender))
                emit remoteSetting(setting->key, setting->value, setting->stampMs);
        } else if (*type == brocklink::MessageType::Goodbye) {
            const auto id = brocklink::decodeGoodbye(data);
            if (id && *id == opened->sender && *id != m_instance && m_peers.contains(*id)) {
                // A computer that leaves while its player was still playing is a
                // problem for the show, however politely it said goodbye.
                bool wasPlaying = false;
                // ...and so is any computer leaving while this one is playing.
                for (int i = 0; m_provider && i < effectiveDeckCount() && i < m_slots.size(); ++i) {
                    const auto mine = m_provider(i);
                    wasPlaying |= mine && mine->playing;
                }
                for (const auto* deck : std::as_const(m_remote))
                    wasPlaying |= deck->instance() == *id && deck->playing();
                removePeer(*id, wasPlaying);
            }
        } else if (*type == brocklink::MessageType::Control) {
            const auto control = brocklink::decodeControl(data);
            if (control && control->sender == opened->sender && control->sender != m_instance
                && control->target == m_instance && m_peers.contains(control->sender)) {
                auto& seen = m_seenCommands[control->sender];
                if (!seen.contains(control->seq)) {
                    seen.push_back(control->seq);
                    if (seen.size() > 256)
                        seen.removeFirst();
                    handleControl(*control);
                }
            }
        } else if (*type == brocklink::MessageType::Command) {
            const auto command = brocklink::decodeCommand(data);
            if (command && command->sender == opened->sender && command->sender != m_instance
                && command->target == m_instance) {
                auto& seen = m_seenCommands[command->sender];
                if (!seen.contains(command->seq)) {
                    seen.push_back(command->seq);
                    if (seen.size() > 64)
                        seen.removeFirst();
                    handleCommand(*command);
                }
            }
        } else if (*type == brocklink::MessageType::State) {
            const auto state = brocklink::decodeState(data);
            if (!state || state->instance == m_instance || state->instance != opened->sender
                || !m_peers.contains(state->instance))
                continue;
            const QString key = remoteKey(state->instance, state->slot);
            auto*& deck = m_remote[key];
            if (!deck) {
                deck = new BrockLinkRemoteDeck(state->instance, state->slot, this);
                deck->apply(*state);
                emit remoteDecksChanged();
            } else {
                deck->apply(*state);
            }
        }
    }
    if (peersDirty) {
        recompute();
        emit peersChanged();
    }
}

void BrockLinkManager::prunePeers()
{
    QList<QUuid> expired;
    for (auto it = m_peers.cbegin(); it != m_peers.cend(); ++it)
        if (it->lastSeen.hasExpired(kPeerTimeoutMs))
            expired.push_back(it.key());
    for (const QUuid& id : expired)
        removePeer(id, true);
    // Drop mirrors of slots a peer no longer shares.
    bool decksChanged = false;
    for (auto it = m_remote.begin(); it != m_remote.end();) {
        const auto peer = m_peers.constFind((*it)->instance());
        const bool keep = peer != m_peers.constEnd() && peer->member.deckSlots.contains((*it)->slot());
        if (keep) {
            ++it;
        } else {
            delete *it;
            it = m_remote.erase(it);
            decksChanged = true;
        }
    }
    if (decksChanged)
        emit remoteDecksChanged();
}

// A peer is gone. `lost` means it just stopped answering (network drop or
// crash) and the user is warned; a goodbye is an ordinary shutdown. Either
// way this instance keeps its player slots and carries on.
void BrockLinkManager::removePeer(const QUuid& id, bool lost)
{
    const auto it = m_peers.find(id);
    if (it == m_peers.end())
        return;
    const QString name = it->name;
    m_peers.erase(it);
    releaseHeld(id);
    m_seenCommands.remove(id);
    m_catalogLoaded.remove(id);
    m_catalogRetry.remove(id);
    m_loadQueue.removeIf([id](const brocklink::Command& item) { return item.sender == id; });
    m_downloadQueue.removeIf([id](const QueuedDownload& item) { return item.offer.sender == id; });
    for (auto remote = m_remote.begin(); remote != m_remote.end();) {
        if ((*remote)->instance() == id) {
            delete *remote;
            remote = m_remote.erase(remote);
        } else {
            ++remote;
        }
    }
    if (m_pendingLoad && m_pendingLoad->request.sender == id && m_transfer)
        m_transfer->cancelDownload();
    if (lost) {
        m_lostPeers.insert(id, name);
        emit warningChanged();
    }
    recompute(true);
    emit peersChanged();
    emit remoteDecksChanged();
}

// Buttons a vanished peer was holding on one of our decks must not stay down.
void BrockLinkManager::releaseHeld(const QUuid& sender)
{
    const auto held = m_remoteHeld.take(sender);
    for (const QString& paramId : held)
        emit remoteParameter(paramId, 0.0f, 1, false);
}

QString BrockLinkManager::warning() const
{
    if (m_lostPeers.isEmpty())
        return {};
    QStringList names = m_lostPeers.values();
    names.sort();
    return tr("Connection to %1 lost. This player keeps running as player %2.")
        .arg(names.join(QStringLiteral(", ")), localPlayerLabel());
}

QString BrockLinkManager::localPlayerLabel() const
{
    QStringList letters;
    for (int slot : m_slots)
        if (slot >= 0)
            letters << slotLetter(slot);
    return letters.isEmpty() ? QStringLiteral("-") : letters.join(QStringLiteral("/"));
}

void BrockLinkManager::dismissWarning()
{
    if (m_lostPeers.isEmpty())
        return;
    m_lostPeers.clear();
    emit warningChanged();
}

void BrockLinkManager::recompute(bool keepSlots)
{
    if (!m_enabled) {
        // Not linked: the player still has its slots (a lone player is alone in the group).
        const auto alone = brocklink::assignSlots(selfMember(), {}, effectiveDeckCount());
        if (alone != m_slots) {
            m_slots = alone;
            emit slotsChanged();
        }
        return;
    }
    const auto peers = peerMembers();
    // Who is the main device? Everyone but that device plays no audio.
    {
        brocklink::Member probe = selfMember();
        m_hub = brocklink::electHub(probe, peers);
        const bool remote = m_mode == Mode::Remote || (!m_hub.isNull() && m_hub != m_instance);
        if (remote != m_playsNoAudio) {
            m_playsNoAudio = remote;
            keepSlots = false; // decks appear or disappear: slots must be reassigned
            emit controllerOnlyChanged();
        }
    }
    const auto self = selfMember();
    const auto newSlots = keepSlots && !m_slots.isEmpty() ? m_slots
                                                          : brocklink::assignSlots(self, peers, effectiveDeckCount());
    const auto master = brocklink::electMaster(self, peers);
    const bool slotsDiffer = newSlots != m_slots;
    const bool roleDiffers = master != m_master;
    m_slots = newSlots;
    m_master = master;
    if (slotsDiffer) {
        sendHello();
        emit slotsChanged();
    }
    if (roleDiffers)
        emit roleChanged();
    updateRouteTable();
    const QString hub = hubName();
    setStatus(!hub.isEmpty() ? tr("Following main device %1: audio and MIDI run there", "").arg(hub)
              : m_peers.isEmpty() ? tr("Searching for BROCKDJ players…")
                                  : tr("%n peer(s) connected", "", static_cast<int>(m_peers.size())));
}

QString BrockLinkManager::hubName() const
{
    if (m_hub.isNull() || m_hub == m_instance)
        return {};
    const auto it = m_peers.constFind(m_hub);
    return it != m_peers.constEnd() ? it->name : QString();
}

QString BrockLinkManager::linkMode() const
{
    switch (m_mode) {
    case Mode::Main: return QStringLiteral("main");
    case Mode::Remote: return QStringLiteral("remote");
    default: return QStringLiteral("independent");
    }
}

void BrockLinkManager::setLinkMode(const QString& mode)
{
    const Mode next = mode == QLatin1String("main") ? Mode::Main
                    : mode == QLatin1String("remote") ? Mode::Remote : Mode::Independent;
    if (next == m_mode)
        return;
    m_mode = next;
    if (next == Mode::Main) {
        // The main device is the one that takes remote controllers and tracks.
        setAcceptRemoteControl(true);
        setAcceptRemoteLoads(true);
    }
    recompute();
    sendHello();
    updateRouteTable();
    emit linkModeChanged();
    emit roleChanged();
}

void BrockLinkManager::setStatus(const QString& text)
{
    if (text == m_status)
        return;
    m_status = text;
    emit statusChanged();
}

QString BrockLinkManager::role() const
{
    if (!m_enabled)
        return QStringLiteral("off");
    if (m_master.isNull())
        return QStringLiteral("none");
    return m_master == m_instance ? QStringLiteral("master") : QStringLiteral("client");
}

QVariantList BrockLinkManager::localSlots() const
{
    QVariantList out;
    for (int slot : m_slots)
        out.push_back(slot);
    return out;
}

QVariantList BrockLinkManager::remoteDecks() const
{
    QList<BrockLinkRemoteDeck*> decks = m_remote.values();
    std::sort(decks.begin(), decks.end(),
              [](auto* a, auto* b) { return a->slot() < b->slot(); });
    QVariantList out;
    for (auto* deck : decks) {
        QVariantMap entry;
        entry.insert(QStringLiteral("slot"), deck->slot());
        entry.insert(QStringLiteral("name"), slotLetter(deck->slot()));
        entry.insert(QStringLiteral("instanceId"), deck->instanceId());
        entry.insert(QStringLiteral("deck"), QVariant::fromValue<QObject*>(deck));
        out.push_back(entry);
    }
    return out;
}

QVariantList BrockLinkManager::playerTargets() const
{
    QVariantList out;
    for (auto it = m_peers.cbegin(); it != m_peers.cend(); ++it)
        for (int slot : it->member.deckSlots) {
            if (slot < 0 || slot >= brocklink::kMaxSlots)
                continue;
            QVariantMap entry;
            entry.insert(QStringLiteral("slot"), slot);
            entry.insert(QStringLiteral("name"), slotLetter(slot));
            entry.insert(QStringLiteral("instanceId"), it.key().toString(QUuid::WithoutBraces));
            entry.insert(QStringLiteral("peerName"), it->name);
            out.push_back(entry);
        }
    std::sort(out.begin(), out.end(), [](const QVariant& a, const QVariant& b) {
        return a.toMap().value(QStringLiteral("slot")).toInt() < b.toMap().value(QStringLiteral("slot")).toInt();
    });
    return out;
}

bool BrockLinkManager::remoteDeckHasTrack(int slot) const
{
    for (const auto* deck : m_remote)
        if (deck->slot() == slot)
            return deck->hasTrack();
    return false;
}

bool BrockLinkManager::remoteDeckPlaying(int slot) const
{
    for (const auto* deck : m_remote)
        if (deck->slot() == slot)
            return deck->playing();
    return false;
}

QVariantList BrockLinkManager::peers() const
{
    QVariantList out;
    for (auto it = m_peers.cbegin(); it != m_peers.cend(); ++it) {
        QVariantMap entry;
        QStringList letters;
        for (int slot : it->member.deckSlots)
            letters << slotLetter(slot);
        entry.insert(QStringLiteral("name"), it->name);
        entry.insert(QStringLiteral("id"), it.key().toString(QUuid::WithoutBraces));
        entry.insert(QStringLiteral("sharesLibrary"), it->member.sharesLibrary);
        entry.insert(QStringLiteral("slots"), letters.join(QStringLiteral(" ")));
        entry.insert(QStringLiteral("master"), it.key() == m_master);
        out.push_back(entry);
    }
    return out;
}

void BrockLinkManager::setAcceptRemoteLoads(bool on)
{
    if (on == m_acceptLoads)
        return;
    m_acceptLoads = on;
    emit acceptRemoteLoadsChanged();
}

void BrockLinkManager::setShareLibrary(bool on)
{
    if (on == m_shareLibrary)
        return;
    m_shareLibrary = on;
    emit shareLibraryChanged();
    sendHello();
}

void BrockLinkManager::setControlScope(const QString& scope)
{
    const bool all = scope == QLatin1String("all");
    if (all == m_controlAll)
        return;
    m_controlAll = all;
    updateRouteTable();
    emit controlSettingsChanged();
}

void BrockLinkManager::setAcceptRemoteControl(bool on)
{
    if (on == m_acceptControl)
        return;
    m_acceptControl = on;
    if (!on) {
        for (auto it = m_remoteHeld.begin(); it != m_remoteHeld.end(); ++it)
            for (const QString& paramId : std::as_const(it.value()))
                emit remoteParameter(paramId, 0.0f, 1, false);
        m_remoteHeld.clear();
    }
    emit controlSettingsChanged();
}

QString BrockLinkManager::cacheDirectory()
{
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
        + QStringLiteral("/BrockLink/received");
}

void BrockLinkManager::setTransfer(const QString& text, double fraction)
{
    if (!text.isEmpty() && text != m_transferText)
        qInfo().noquote() << "[BrockLink]" << text; // transfers are reported in the terminal only
    m_transferText = text;
    m_transferProgress = std::clamp(fraction, 0.0, 1.0);
    emit transferChanged();
}

int BrockLinkManager::localEngineForSlot(int slot) const
{
    for (int i = 0; i < m_slots.size(); ++i)
        if (m_slots[i] == slot)
            return i; // local engine i plays player slot m_slots[i] (single mode: engine 0)
    return -1;
}

void BrockLinkManager::sendLoad(const QString& instanceId, int slot, const QString& path)
{
    sendLoadAnnounced(instanceId, slot, path, path);
}

void BrockLinkManager::sendLoadAnnounced(const QString& instanceId, int slot, const QString& path,
                                         const QString& announced)
{
    const QUuid target(instanceId);
    if (!m_socket || target.isNull() || !m_peers.contains(target) || slot < 0
        || slot >= brocklink::kMaxSlots || path.isEmpty())
        return;
    if (announced.toUtf8().size() > brocklink::kMaxPathBytes) {
        setStatus(tr("File path too long to send"));
        return;
    }
    m_sharedPaths.insert(announced); // the receiver asks for the analysis of exactly this path
    brocklink::Command command;
    command.sender = m_instance;
    command.target = target;
    command.slot = static_cast<quint8>(slot);
    command.kind = brocklink::CommandKind::LoadTrack;
    command.text = announced;
    command.seq = ++m_commandSeq;
    // Offer the file over TCP so the peer does not need the same path.
    quint16 port = 0; quint64 token = 0; qint64 size = 0;
    if (m_transfer->offer(path, port, token, size)) {
        command.port = port;
        command.token = token;
        command.fileSize = size;
        command.sha256 = sha256File(path);
    }
    sendDatagram(brocklink::encode(command));
    setStatus(tr("Sent track to %1").arg(m_peers.value(target).name));
}

void BrockLinkManager::offerAnalysis(const QString& path, const QVariantMap& analysis)
{
    if (path.isEmpty() || analysis.isEmpty())
        return;
    if (m_pushAnalysis.size() > 64)
        m_pushAnalysis.clear();
    m_pushAnalysis.insert(path, analysis);
    m_sharedPaths.insert(path);
}

void BrockLinkManager::deliverLoad(const brocklink::Command& request, int engineIndex, const QString& localPath,
                                   const QString& peerName)
{
    const QString senderId = request.sender.toString(QUuid::WithoutBraces);
    const QString key = senderId + QLatin1Char('|') + request.text;
    const PendingPush push{request, engineIndex, localPath, peerName};
    if (request.text.isEmpty() || !m_peers.contains(request.sender) || m_pushLoads.contains(key)) {
        finishPush(push, {});
        return;
    }
    m_pushLoads.insert(key, push);
    requestTrackAnalysis(senderId, request.text);
    // A lost datagram must not leave the deck empty: load without the analysis after a while.
    QTimer::singleShot(8000, this, [this, key] {
        if (const auto stale = m_pushLoads.take(key); stale.engineIndex >= 0)
            finishPush(stale, {});
    });
}

bool BrockLinkManager::resolvePush(const QString& senderId, const QString& path, const QVariantMap& analysis)
{
    const QString key = senderId + QLatin1Char('|') + path;
    const auto found = m_pushLoads.find(key);
    if (found == m_pushLoads.end())
        return false;
    const PendingPush push = *found;
    m_pushLoads.erase(found);
    finishPush(push, analysis);
    return true;
}

void BrockLinkManager::finishPush(const PendingPush& push, const QVariantMap& analysis)
{
    // The deck may have started playing in the meantime.
    const auto sample = m_provider ? m_provider(push.engineIndex) : std::nullopt;
    if (sample && sample->playing) {
        replyLoad(push.request, false, tr("deck is playing"));
        return;
    }
    if (analysis.value(QStringLiteral("beats")).toList().isEmpty())
        emit loadRequested(push.engineIndex, push.localPath, push.peerName);
    else
        emit loadWithAnalysisRequested(push.engineIndex, push.localPath, analysis,
                                       push.request.sender.toString(QUuid::WithoutBraces),
                                       push.request.text, push.peerName);
    replyLoad(push.request, true, QString());
}

void BrockLinkManager::replyLoad(const brocklink::Command& request, bool ok, const QString& reason)
{
    brocklink::Command reply;
    reply.sender = m_instance;
    reply.target = request.sender;
    reply.slot = request.slot;
    reply.kind = brocklink::CommandKind::LoadResult;
    reply.ok = ok;
    reply.text = reason;
    reply.seq = ++m_commandSeq;
    sendDatagram(brocklink::encode(reply));
}

namespace {
bool isAudioFile(const QFileInfo& info)
{
    static const QStringList kAudio{QStringLiteral("mp3"), QStringLiteral("m4a"), QStringLiteral("flac"),
                                    QStringLiteral("wav"), QStringLiteral("aif"), QStringLiteral("aiff"),
                                    QStringLiteral("ogg"), QStringLiteral("opus"), QStringLiteral("aac")};
    return kAudio.contains(info.suffix().toLower());
}

QString safeFileName(const QString& name)
{
    QString out;
    for (const QChar c : name)
        out += (c.isLetterOrNumber() || c == QLatin1Char('.') || c == QLatin1Char('-')
                || c == QLatin1Char('_') || c == QLatin1Char(' ') || c == QLatin1Char('(')
                || c == QLatin1Char(')')) ? c : QLatin1Char('_');
    out = out.trimmed();
    return out.isEmpty() || out.startsWith(QLatin1Char('.')) ? QStringLiteral("track") + out : out;
}
}

void BrockLinkManager::handleCommand(const brocklink::Command& command)
{
    const QString peerName = m_peers.contains(command.sender) ? m_peers.value(command.sender).name
                                                              : tr("peer");
    if (command.kind == brocklink::CommandKind::LoadResult) {
        const QString text = command.ok ? tr("Track loaded on %1").arg(peerName)
                                        : tr("%1: %2").arg(peerName, command.text);
        setStatus(text);
        qInfo().noquote() << "[BrockLink]" << text;
        if (m_transferText.startsWith(tr("Sending")))
            setTransfer(QString(), 0.0);
        emit remoteLoadResult(command.ok, peerName, command.text);
        return;
    }
    if (handleLibraryCommand(command, peerName))
        return;
    const int engineIndex = localEngineForSlot(command.slot);
    if (engineIndex < 0) {
        replyLoad(command, false, tr("no such player"));
        return;
    }
    if (!m_acceptLoads && !wantsHub()) {
        replyLoad(command, false, tr("remote loads are disabled"));
        return;
    }
    const auto deckPlaying = [&] {
        const auto sample = m_provider ? m_provider(engineIndex) : std::nullopt;
        return sample && sample->playing;
    };
    // Never replace a deck that is playing out.
    if (deckPlaying()) {
        replyLoad(command, false, tr("deck is playing"));
        return;
    }
    // The same file may already be here (same machine, shared storage).
    const QFileInfo local(command.text);
    if (local.isAbsolute() && local.isFile() && isAudioFile(local)
        && (command.fileSize <= 0 || local.size() == command.fileSize)
        && (command.sha256.isEmpty() || sha256File(local.absoluteFilePath()) == command.sha256)) {
        deliverLoad(command, engineIndex, local.absoluteFilePath(), peerName);
        return;
    }
    // Otherwise fetch it from the sender.
    const auto peer = m_peers.constFind(command.sender);
    if (command.port == 0 || command.token == 0 || command.fileSize <= 0
        || peer == m_peers.constEnd() || peer->address.isNull()) {
        replyLoad(command, false, tr("file not available on this computer"));
        return;
    }
    const QFileInfo remoteName(command.text);
    if (!isAudioFile(remoteName)) {
        replyLoad(command, false, tr("not an audio file"));
        return;
    }
    if (m_transfer->downloading() || m_pendingLoad) {
        // Several players may send at once: the loads wait for each other instead of failing.
        m_loadQueue.append(command);
        return;
    }
    const QString dir = cacheDirectory() + QLatin1Char('/') + command.sender.toString(QUuid::WithoutBraces).left(8);
    const QString destination = dir + QLatin1Char('/') + safeFileName(remoteName.fileName());
    m_pendingLoad = PendingLoad{command, engineIndex, peerName};
    const QFileInfo cached(destination);
    if (cached.isFile() && cached.size() == command.fileSize
        && (command.sha256.isEmpty() || sha256File(destination) == command.sha256)) {
        finishRemoteLoad(true, destination, QString());
        return;
    }
    setTransfer(tr("Receiving %1").arg(remoteName.fileName()), 0.0);
    m_transfer->download(downloadAddresses(command.sender), command.port, command.token, command.fileSize, destination);
}

void BrockLinkManager::replyOffer(const brocklink::Command& request, brocklink::CommandKind kind, bool ok,
                                  const QString& text, const QString& offeredFile)
{
    brocklink::Command reply;
    reply.sender = m_instance;
    reply.target = request.sender;
    reply.slot = request.slot;
    reply.kind = kind;
    reply.ok = ok;
    reply.text = text;
    reply.seq = ++m_commandSeq;
    if (ok && !offeredFile.isEmpty()) {
        quint16 port = 0; quint64 token = 0; qint64 size = 0;
        if (m_transfer->offer(offeredFile, port, token, size)) {
            reply.port = port;
            reply.token = token;
            reply.fileSize = size;
            reply.sha256 = sha256File(offeredFile);
        } else {
            reply.ok = false;
            if (kind != brocklink::CommandKind::FetchOffer) // a refused file offer keeps the path as its key
                reply.text = tr("the file cannot be offered");
        }
    }
    sendDatagram(brocklink::encode(reply));
}

QList<QHostAddress> BrockLinkManager::downloadAddresses(const QUuid& peer) const
{
    QList<QHostAddress> list = m_peerAddresses.value(peer);
    const auto found = m_peers.constFind(peer);
    if (found != m_peers.constEnd() && !found->address.isNull() && !list.contains(found->address))
        list.append(found->address);
    // Addresses in a subnet of one of our own interfaces are the likely ones; the rest follows.
    const auto sameNetwork = [](const QHostAddress& address) {
        for (const auto& iface : QNetworkInterface::allInterfaces())
            for (const auto& entry : iface.addressEntries())
                if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol
                    && address.isInSubnet(entry.ip(), entry.prefixLength()))
                    return true;
        return false;
    };
    std::stable_partition(list.begin(), list.end(), sameNetwork);
    return list;
}

bool BrockLinkManager::sendLoadToSlot(int slot, const QString& path)
{
    if (slot < 0 || slot >= brocklink::kMaxSlots || path.isEmpty())
        return false;
    for (auto it = m_peers.cbegin(); it != m_peers.cend(); ++it)
        if (it->member.deckSlots.contains(slot)) {
            sendLoad(it.key().toString(QUuid::WithoutBraces), slot, path);
            return true;
        }
    if (m_playsNoAudio) {
        const QString text = tr("No computer plays player %1: the track was not loaded").arg(slotLetter(slot));
        qWarning().noquote() << "[BrockLink]" << text;
        setStatus(text);
        return true; // never load into the silent mirror deck
    }
    return false;
}

void BrockLinkManager::scheduleCatalogRetry(const QUuid& peer)
{
    // A datagram can get lost: ask again, but never while the list is already on its way.
    QTimer::singleShot(3000, this, [this, peer] {
        if (!m_peers.contains(peer) || m_catalogLoaded.contains(peer))
            return;
        const bool busy = (m_pendingLoad && m_pendingLoad->kind == DownloadKind::Catalog
                           && m_pendingLoad->request.sender == peer)
            || std::any_of(m_downloadQueue.cbegin(), m_downloadQueue.cend(), [peer](const QueuedDownload& item) {
                   return item.kind == DownloadKind::Catalog && item.offer.sender == peer;
               });
        if (busy || !m_catalogRequested.contains(peer))
            return; // on its way, or it already arrived
        if (m_catalogRetries.value(peer, 0) <= 0) {
            m_catalogRequested.remove(peer);
            emit peerCatalogFailed(peer.toString(QUuid::WithoutBraces), tr("the other computer did not answer"));
            return;
        }
        --m_catalogRetries[peer];
        m_catalogRequested.remove(peer);
        requestCatalog(peer.toString(QUuid::WithoutBraces), true);
    });
}

void BrockLinkManager::requestCatalog(const QString& instanceId, bool retry)
{
    const QUuid target(instanceId);
    if (!m_socket || target.isNull() || !m_peers.contains(target))
        return;
    if (!retry) {
        // The list of this peer is already being asked for or received: do not start it twice.
        const bool downloading = (m_pendingLoad && m_pendingLoad->kind == DownloadKind::Catalog
                                  && m_pendingLoad->request.sender == target)
            || std::any_of(m_downloadQueue.cbegin(), m_downloadQueue.cend(), [target](const QueuedDownload& item) {
                   return item.kind == DownloadKind::Catalog && item.offer.sender == target;
               });
        if (downloading || m_catalogRequested.contains(target))
            return;
        m_catalogRetries[target] = 2;
    }
    m_catalogRequested.insert(target);
    scheduleCatalogRetry(target);
    brocklink::Command command;
    command.sender = m_instance;
    command.target = target;
    command.kind = brocklink::CommandKind::CatalogRequest;
    // The copy of the list kept from earlier: the peer answers "unchanged" instead of sending it again.
    {
        const QString dir = cacheDirectory() + QLatin1Char('/') + target.toString(QUuid::WithoutBraces).left(8);
        QFile revision(dir + QStringLiteral("/catalog.rev"));
        if (QFileInfo::exists(dir + QStringLiteral("/catalog.z")) && revision.open(QIODevice::ReadOnly))
            command.text = QString::fromLatin1(revision.readAll().trimmed());
    }
    command.seq = ++m_commandSeq;
    sendDatagram(brocklink::encode(command));
}

void BrockLinkManager::requestTrackFile(const QString& instanceId, const QString& path)
{
    const QUuid target(instanceId);
    if (!m_socket || target.isNull() || !m_peers.contains(target) || path.isEmpty()
        || path.toUtf8().size() > brocklink::kMaxPathBytes) {
        emit peerTrackFailed(instanceId, path, tr("the player is not reachable"));
        return;
    }
    m_fetchRequested.insert(instanceId + QLatin1Char('|') + path);
    brocklink::Command command;
    command.sender = m_instance;
    command.target = target;
    command.kind = brocklink::CommandKind::FetchRequest;
    command.text = path;
    command.seq = ++m_commandSeq;
    sendDatagram(brocklink::encode(command));
    setStatus(tr("Requesting %1 from %2").arg(QFileInfo(path).fileName(), m_peers.value(target).name));
}

void BrockLinkManager::requestTrackAnalysis(const QString& instanceId, const QString& path)
{
    const QUuid target(instanceId);
    if (!m_socket || target.isNull() || !m_peers.contains(target) || path.isEmpty()
        || path.toUtf8().size() > brocklink::kMaxPathBytes) {
        if (!resolvePush(instanceId, path, {}))
            emit peerAnalysisFailed(instanceId, path, tr("the player is not reachable"));
        return;
    }
    m_analysisRequested.insert(instanceId + QLatin1Char('|') + path);
    brocklink::Command command;
    command.sender = m_instance;
    command.target = target;
    command.kind = brocklink::CommandKind::AnalysisRequest;
    command.text = path;
    command.seq = ++m_commandSeq;
    sendDatagram(brocklink::encode(command));
}

void BrockLinkManager::wantWaveform(const QString& instanceId, int slot)
{
    const QUuid target(instanceId);
    const QString key = instanceId + QLatin1Char('|') + QString::number(slot);
    const auto found = m_remote.constFind(remoteKey(target, slot));
    if (!m_socket || target.isNull() || !m_peers.contains(target) || found == m_remote.constEnd()
        || !(*found)->hasTrack() || (*found)->hasWaveform())
        return;
    const quint64 generation = (*found)->trackGeneration();
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    // One request per track, repeated only after a few seconds without an answer.
    if (m_waveformRequested.value(key) == generation && now - m_waveformAskedAt.value(key) < 5000)
        return;
    m_waveformRequested.insert(key, generation);
    m_waveformAskedAt.insert(key, now);
    brocklink::Command command;
    command.sender = m_instance;
    command.target = target;
    command.slot = static_cast<quint8>(slot);
    command.kind = brocklink::CommandKind::WaveformRequest;
    command.text = QString::number(generation);
    command.seq = ++m_commandSeq;
    sendDatagram(brocklink::encode(command));
}

void BrockLinkManager::requestDeckPath(const QString& instanceId, int slot)
{
    const QUuid target(instanceId);
    if (!m_socket || target.isNull() || !m_peers.contains(target) || slot < 0 || slot >= brocklink::kMaxSlots) {
        emit peerDeckPathFailed(instanceId, slot);
        return;
    }
    m_deckPathRequested.insert(instanceId + QLatin1Char('|') + QString::number(slot));
    brocklink::Command command;
    command.sender = m_instance;
    command.target = target;
    command.slot = static_cast<quint8>(slot);
    command.kind = brocklink::CommandKind::DeckPathRequest;
    command.seq = ++m_commandSeq;
    sendDatagram(brocklink::encode(command));
}

bool BrockLinkManager::handleLibraryCommand(const brocklink::Command& command, const QString& peerName)
{
    using brocklink::CommandKind;
    const QString senderId = command.sender.toString(QUuid::WithoutBraces);
    switch (command.kind) {
    case CommandKind::CatalogRequest: {
        if (!m_shareLibrary || !m_catalogProvider) {
            replyOffer(command, CommandKind::CatalogOffer, false, tr("library sharing is switched off"), {});
            return true;
        }
        // The list is read on this thread (the database lives here); everything heavy runs on a worker:
        // filtering, JSON, compression and the revision that lets peers skip an unchanged list.
        QVariantList source = m_catalogProvider();
        const QString dir = cacheDirectory() + QStringLiteral("/catalog-out");
        const QString file = dir + QLatin1Char('/') + senderId.left(8) + QStringLiteral(".z");
        const QString known = command.text;
        const brocklink::Command request = command;
        QPointer<BrockLinkManager> self(this);
        QThreadPool::globalInstance()->start([self, source = std::move(source), dir, file, known, request]() mutable {
            QJsonArray rows;
            QSet<QString> paths;
            for (const QVariant& value : std::as_const(source)) {
                const QVariantMap row = value.toMap();
                const QString path = row.value(QStringLiteral("path")).toString();
                if (path.isEmpty() || !isAudioFile(QFileInfo(path)) || path.toUtf8().size() > brocklink::kMaxPathBytes)
                    continue;
                paths.insert(path);
                rows.append(QJsonObject::fromVariantMap(row));
            }
            source.clear();
            const QByteArray json = QJsonDocument(rows).toJson(QJsonDocument::Compact);
            const QString revision = QString::fromLatin1(
                QCryptographicHash::hash(json, QCryptographicHash::Sha1).toHex());
            bool written = true;
            if (revision != known) {
                QDir().mkpath(dir);
                QSaveFile out(file);
                written = out.open(QIODevice::WriteOnly) && out.write(qCompress(json, 5)) >= 0 && out.commit();
            }
            QMetaObject::invokeMethod(self.data(), [self, paths, revision, known, file, request, written] {
                if (!self)
                    return;
                self->m_sharedPaths = paths;
                using brocklink::CommandKind;
                if (!written)
                    self->replyOffer(request, CommandKind::CatalogOffer, false,
                                     tr("the library list cannot be written"), {});
                else if (revision == known)
                    self->replyOffer(request, CommandKind::CatalogOffer, true, revision, {}); // unchanged
                else
                    self->replyOffer(request, CommandKind::CatalogOffer, true, revision, file);
            }, Qt::QueuedConnection);
        });
        return true;
    }
    case CommandKind::FetchRequest: {
        const QFileInfo info(command.text);
        if (!(m_shareLibrary || wantsHub()) || !m_sharedPaths.contains(command.text) || !info.isFile() || !isAudioFile(info)) {
            replyOffer(command, CommandKind::FetchOffer, false, command.text, {});
            return true;
        }
        replyOffer(command, CommandKind::FetchOffer, true, command.text, command.text);
        return true;
    }
    case CommandKind::DeckPathRequest: {
        const int engine = localEngineForSlot(command.slot);
        const QString path = (m_shareLibrary || wantsHub()) && engine >= 0 && m_deckPathProvider ? m_deckPathProvider(engine) : QString();
        if (path.isEmpty() || !isAudioFile(QFileInfo(path)) || path.toUtf8().size() > brocklink::kMaxPathBytes) {
            replyOffer(command, CommandKind::DeckPathReply, false, {}, {});
            return true;
        }
        m_sharedPaths.insert(path); // the loaded file may be fetched like a catalog file
        replyOffer(command, CommandKind::DeckPathReply, true, path, {});
        return true;
    }
    case CommandKind::DeckPathReply: {
        const QString key = senderId + QLatin1Char('|') + QString::number(command.slot);
        if (!m_deckPathRequested.remove(key))
            return true; // unsolicited
        if (command.ok)
            emit peerDeckPath(senderId, command.slot, command.text);
        else
            emit peerDeckPathFailed(senderId, command.slot);
        return true;
    }
    case CommandKind::AnalysisRequest: {
        QVariantMap analysis = (m_shareLibrary || wantsHub()) && m_sharedPaths.contains(command.text) && m_analysisProvider
            ? m_analysisProvider(command.text) : QVariantMap();
        if (analysis.isEmpty() && (m_shareLibrary || wantsHub()))
            analysis = m_pushAnalysis.value(command.text);
        if (analysis.isEmpty()) {
            replyOffer(command, CommandKind::AnalysisOffer, false, command.text, {});
            return true;
        }
        const QString dir = cacheDirectory() + QStringLiteral("/analysis-out");
        QDir().mkpath(dir);
        const QString file = dir + QLatin1Char('/') + senderId.left(8) + QStringLiteral(".json");
        QSaveFile out(file);
        if (!out.open(QIODevice::WriteOnly)
            || out.write(QJsonDocument(QJsonObject::fromVariantMap(analysis)).toJson(QJsonDocument::Compact)) < 0
            || !out.commit()) {
            replyOffer(command, CommandKind::AnalysisOffer, false, command.text, {});
            return true;
        }
        replyOffer(command, CommandKind::AnalysisOffer, true, command.text, file);
        return true;
    }
    case CommandKind::WaveformRequest: {
        const int engine = localEngineForSlot(command.slot);
        const QByteArray data = engine >= 0 && m_waveformProvider ? m_waveformProvider(engine) : QByteArray();
        if (data.isEmpty()) {
            replyOffer(command, CommandKind::WaveformOffer, false, command.text, {});
            return true;
        }
        const QString dir = cacheDirectory() + QStringLiteral("/waveform-out");
        QDir().mkpath(dir);
        const QString file = dir + QLatin1Char('/') + senderId.left(8) + QLatin1Char('-')
            + QString::number(command.slot) + QStringLiteral(".bwv");
        QSaveFile out(file);
        if (!out.open(QIODevice::WriteOnly) || out.write(data) < 0 || !out.commit()) {
            replyOffer(command, CommandKind::WaveformOffer, false, command.text, {});
            return true;
        }
        replyOffer(command, CommandKind::WaveformOffer, true, command.text, file);
        return true;
    }
    case CommandKind::WaveformOffer: {
        const QString key = senderId + QLatin1Char('|') + QString::number(command.slot);
        if (!m_waveformRequested.contains(key) || command.text != QString::number(m_waveformRequested.value(key)))
            return true; // unsolicited or for an older track
        if (!command.ok)
            return true; // asked for again after a few seconds
        startPeerDownload(command, DownloadKind::Waveform, peerName);
        return true;
    }
    case CommandKind::AnalysisOffer: {
        if (!m_analysisRequested.remove(senderId + QLatin1Char('|') + command.text))
            return true; // unsolicited
        if (!command.ok) {
            if (!resolvePush(senderId, command.text, {}))
                emit peerAnalysisFailed(senderId, command.text, tr("the player has no analysis for this file"));
            return true;
        }
        startPeerDownload(command, DownloadKind::Analysis, peerName);
        return true;
    }
    case CommandKind::CatalogOffer: {
        if (!m_catalogRequested.remove(command.sender))
            return true; // unsolicited
        if (!command.ok) {
            emit peerCatalogFailed(senderId, command.text);
            return true;
        }
        if (command.port == 0 && command.fileSize <= 0) {
            // Unchanged on the peer: keep what is shown, or read the copy from the last session.
            if (m_catalogLoaded.contains(command.sender)) {
                emit peerCatalogUnchanged(senderId);
            } else {
                PendingLoad cached;
                cached.request = command;
                cached.peerName = peerName;
                cached.kind = DownloadKind::Catalog;
                finishLibraryDownload(cached, true,
                    cacheDirectory() + QLatin1Char('/') + senderId.left(8) + QStringLiteral("/catalog.z"), {});
            }
            return true;
        }
        startPeerDownload(command, DownloadKind::Catalog, peerName);
        return true;
    }
    case CommandKind::FetchOffer: {
        if (!m_fetchRequested.remove(senderId + QLatin1Char('|') + command.text))
            return true; // unsolicited
        if (!command.ok) {
            emit peerTrackFailed(senderId, command.text, tr("the file is not available in the shared library"));
            return true;
        }
        startPeerDownload(command, DownloadKind::Fetch, peerName);
        return true;
    }
    default:
        return false;
    }
}

void BrockLinkManager::startPeerDownload(const brocklink::Command& offer, DownloadKind kind, const QString& peerName)
{
    const QString senderId = offer.sender.toString(QUuid::WithoutBraces);
    const QString remotePath = kind == DownloadKind::Catalog ? QString() : offer.text;
    const auto fail = [&](const QString& why) {
        if (kind == DownloadKind::Catalog)
            emit peerCatalogFailed(senderId, why);
        else if (kind == DownloadKind::Analysis)
            emit peerAnalysisFailed(senderId, remotePath, why);
        else if (kind == DownloadKind::Waveform)
            return;
        else
            emit peerTrackFailed(senderId, remotePath, why);
    };
    const auto peer = m_peers.constFind(offer.sender);
    if (offer.port == 0 || offer.token == 0 || offer.fileSize <= 0 || peer == m_peers.constEnd()
        || peer->address.isNull()) {
        fail(tr("the file is not available"));
        return;
    }
    if (m_transfer->downloading() || m_pendingLoad) {
        if (kind != DownloadKind::Catalog && m_pendingLoad && m_pendingLoad->kind == DownloadKind::Catalog) {
            // A track a deck waits for goes first; the library list is asked for again afterwards.
            m_catalogRetry.insert(m_pendingLoad->request.sender);
            m_pendingLoad.reset();
            m_transfer->cancelDownload();
            setTransfer(QString(), 0.0);
        } else {
            m_downloadQueue.append({offer, kind, peerName});
            return;
        }
    }
    const QString dir = cacheDirectory() + QLatin1Char('/') + senderId.left(8);
    const QString destination = kind == DownloadKind::Catalog
        ? dir + QStringLiteral("/catalog.z")
        : kind == DownloadKind::Analysis
        ? dir + QStringLiteral("/analysis.json")
        : kind == DownloadKind::Waveform
        ? dir + QLatin1Char('/') + QStringLiteral("waveform-") + QString::number(offer.slot) + QStringLiteral(".bwv")
        : dir + QLatin1Char('/') + safeFileName(QFileInfo(remotePath).fileName());
    PendingLoad pending;
    pending.request = offer;
    pending.peerName = peerName;
    pending.kind = kind;
    pending.remotePath = remotePath;
    m_pendingLoad = pending;
    if (kind == DownloadKind::Fetch) {
        const QFileInfo cached(destination);
        if (cached.isFile() && cached.size() == offer.fileSize
            && (offer.sha256.isEmpty() || sha256File(destination) == offer.sha256)) {
            finishRemoteLoad(true, destination, QString());
            return;
        }
    }
    setTransfer(kind == DownloadKind::Catalog ? tr("Receiving the library of %1").arg(peerName)
                : kind == DownloadKind::Analysis ? tr("Receiving the analysis from %1").arg(peerName)
                : kind == DownloadKind::Waveform ? tr("Receiving the waveform from %1").arg(peerName)
                : tr("Receiving %1").arg(QFileInfo(remotePath).fileName()), 0.0);
    m_transfer->download(downloadAddresses(offer.sender), offer.port, offer.token, offer.fileSize, destination);
}

void BrockLinkManager::finishLibraryDownload(const PendingLoad& pending, bool ok, const QString& path,
                                             const QString& reason)
{
    const QString senderId = pending.request.sender.toString(QUuid::WithoutBraces);
    if (pending.kind == DownloadKind::Catalog) {
        if (!ok) {
            emit peerCatalogFailed(senderId, reason);
            return;
        }
        // Reading, decompressing and parsing a big list stays off the interface thread.
        const QUuid peerId = pending.request.sender;
        const QString peerName = pending.peerName;
        const QString revision = pending.request.text;
        const QString revisionFile = QFileInfo(path).absolutePath() + QStringLiteral("/catalog.rev");
        QPointer<BrockLinkManager> self(this);
        QThreadPool::globalInstance()->start([self, path, peerId, senderId, peerName, revision, revisionFile] {
            QFile file(path);
            const QByteArray json = file.open(QIODevice::ReadOnly) ? qUncompress(file.readAll()) : QByteArray();
            file.close();
            const auto doc = QJsonDocument::fromJson(json);
            QVariantList rows;
            if (doc.isArray()) {
                rows = doc.array().toVariantList();
                if (rows.size() > 200000)
                    rows = rows.mid(0, 200000);
                if (!revision.isEmpty()) {
                    QFile rev(revisionFile);
                    if (rev.open(QIODevice::WriteOnly | QIODevice::Truncate))
                        rev.write(revision.toLatin1());
                }
            } else {
                QFile::remove(path);
            }
            QMetaObject::invokeMethod(self.data(), [self, peerId, senderId, peerName, rows = std::move(rows), ok = doc.isArray()] {
                if (!self)
                    return;
                if (!ok) {
                    emit self->peerCatalogFailed(senderId, tr("the library list is damaged"));
                    return;
                }
                self->m_catalogLoaded.insert(peerId);
                emit self->peerCatalogReady(senderId, peerName, rows);
            }, Qt::QueuedConnection);
        });
        return;
    }
    if (pending.kind == DownloadKind::Waveform) {
        if (!ok)
            return;
        QFile file(path);
        const QByteArray data = file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        file.close();
        QFile::remove(path);
        const int slot = pending.request.slot;
        const QString key = senderId + QLatin1Char('|') + QString::number(slot);
        const auto deck = m_remote.constFind(remoteKey(pending.request.sender, slot));
        if (deck != m_remote.constEnd() && !data.isEmpty()
            && QString::number((*deck)->trackGeneration()) == pending.request.text) {
            (*deck)->setWaveform(data, (*deck)->trackGeneration());
            m_waveformRequested.remove(key);
        }
        return;
    }
    if (pending.kind == DownloadKind::Analysis) {
        if (!ok) {
            if (!resolvePush(senderId, pending.remotePath, {}))
                emit peerAnalysisFailed(senderId, pending.remotePath, reason);
            return;
        }
        QFile file(path);
        const auto doc = file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()) : QJsonDocument();
        file.close();
        QFile::remove(path);
        if (!doc.isObject()) {
            if (!resolvePush(senderId, pending.remotePath, {}))
                emit peerAnalysisFailed(senderId, pending.remotePath, tr("the analysis is damaged"));
            return;
        }
        if (!resolvePush(senderId, pending.remotePath, doc.object().toVariantMap()))
            emit peerAnalysisReady(senderId, pending.remotePath, doc.object().toVariantMap());
        return;
    }
    if (ok && !pending.request.sha256.isEmpty() && sha256File(path) != pending.request.sha256) {
        QFile::remove(path);
        emit peerTrackFailed(senderId, pending.remotePath, tr("received file is damaged"));
        return;
    }
    if (!ok) {
        emit peerTrackFailed(senderId, pending.remotePath, reason);
        return;
    }
    emit peerTrackFetched(senderId, pending.remotePath, path);
}

void BrockLinkManager::startNextDownload()
{
    if (m_pendingLoad || m_transfer->downloading())
        return;
    // Tracks sent to a deck of this computer come first.
    while (!m_loadQueue.isEmpty()) {
        const brocklink::Command next = m_loadQueue.takeFirst();
        if (!m_peers.contains(next.sender))
            continue;
        handleCommand(next);
        if (m_pendingLoad)
            return;
    }
    while (!m_downloadQueue.isEmpty()) {
        const QueuedDownload next = m_downloadQueue.takeFirst();
        if (!m_peers.contains(next.offer.sender))
            continue;
        startPeerDownload(next.offer, next.kind, next.peerName);
        if (m_pendingLoad)
            return; // started (a cache hit finishes at once and schedules the next one itself)
    }
    // Nothing else is waiting: library lists that were interrupted are requested again.
    const auto retry = std::exchange(m_catalogRetry, {});
    for (const QUuid& peer : retry)
        requestCatalog(peer.toString(QUuid::WithoutBraces));
}

void BrockLinkManager::finishRemoteLoad(bool ok, const QString& path, const QString& reason)
{
    if (!m_pendingLoad)
        return;
    const PendingLoad pending = *m_pendingLoad;
    m_pendingLoad.reset();
    setTransfer(QString(), 0.0);
    QMetaObject::invokeMethod(this, [this] { startNextDownload(); }, Qt::QueuedConnection);
    if (pending.kind != DownloadKind::Load) {
        finishLibraryDownload(pending, ok, path, reason);
        return;
    }
    if (ok && !pending.request.sha256.isEmpty() && sha256File(path) != pending.request.sha256) {
        QFile::remove(path);
        replyLoad(pending.request, false, tr("received file is damaged"));
        return;
    }
    if (!ok) {
        replyLoad(pending.request, false, reason);
        return;
    }
    // The deck may have started playing while the file was on its way.
    const auto sample = m_provider ? m_provider(pending.engineIndex) : std::nullopt;
    if (sample && sample->playing) {
        replyLoad(pending.request, false, tr("deck is playing"));
        return;
    }
    deliverLoad(pending.request, pending.engineIndex, path, pending.peerName);
}

void BrockLinkManager::updateRouteTable()
{
    RouteTable table;
    table.all = m_enabled && (m_controlAll || m_playsNoAudio);
    table.controllerOnly = m_enabled && m_playsNoAudio;
    table.hub = m_hub != m_instance ? m_hub : QUuid();
    if (table.hub.isNull() && m_playsNoAudio) {
        // Remote without an elected main device: the computer that owns decks plays the audio.
        for (auto it = m_peers.cbegin(); it != m_peers.cend(); ++it)
            if (!it->member.deckSlots.isEmpty()) {
                table.hub = it.key();
                break;
            }
    }
    for (int slot = 0; slot < brocklink::kMaxSlots; ++slot) {
        table.localEngine[slot] = localEngineForSlot(slot);
        if (table.localEngine[slot] >= 0)
            continue;
        for (auto it = m_peers.cbegin(); it != m_peers.cend(); ++it)
            if (it->member.deckSlots.contains(slot)) {
                table.remoteOwner[slot] = it.key();
                break;
            }
    }
    QMutexLocker lock(&m_routeMutex);
    m_route = table;
}

void BrockLinkManager::sendControl(const brocklink::Control& control)
{
    if (m_socket)
        sendDatagram(brocklink::encode(control));
}

BrockLinkManager::ControlRoute BrockLinkManager::routeParameter(const QString& paramId, float value,
                                                               int method, bool jog)
{
    ControlRoute route;
    route.localParamId = paramId;
    RouteTable table;
    {
        QMutexLocker lock(&m_routeMutex);
        table = m_route;
    }
    const bool deckParam = paramId.size() >= 7 && paramId.startsWith(QLatin1String("deck"))
        && paramId.at(5) == QLatin1Char('_');
    const int slot = deckParam ? paramId.at(4).toLatin1() - 'A' : -1;
    if (deckParam && (slot < 0 || slot >= brocklink::kMaxSlots))
        return route;
    if (!deckParam) {
        // Crossfader, master, headphones, sampler, fx: a computer without audio hands them
        // to the computer that plays the audio.
        if (!table.controllerOnly)
            return route;
        route.forwarded = true;
        if (table.hub.isNull() || paramId.isEmpty())
            return route;
        brocklink::Control control;
        control.sender = m_instance;
        control.target = table.hub;
        control.slot = brocklink::kGlobalControlSlot;
        control.suffix = paramId;
        control.value = value;
        control.method = method ? 1 : 0;
        control.jog = jog;
        control.seq = m_controlSeq.fetch_add(1);
        QMetaObject::invokeMethod(this, [this, control] { sendControl(control); }, Qt::QueuedConnection);
        return route;
    }
    if (!table.all)
        return route;
    const QString suffix = paramId.mid(6);
    if (table.localEngine[slot] >= 0) {
        route.localParamId = QStringLiteral("deck%1_%2").arg(QChar('A' + table.localEngine[slot])).arg(suffix);
        return route;
    }
    if (table.remoteOwner[slot].isNull()) {
        // A controller-only computer has no decks of its own: nothing to drive.
        route.forwarded = table.controllerOnly;
        return route;
    }
    brocklink::Control control;
    control.sender = m_instance;
    control.target = table.remoteOwner[slot];
    control.slot = static_cast<quint8>(slot);
    control.suffix = suffix;
    control.value = value;
    control.method = method ? 1 : 0;
    control.jog = jog;
    control.seq = m_controlSeq.fetch_add(1);
    // The socket belongs to the GUI thread.
    QMetaObject::invokeMethod(this, [this, control] { sendControl(control); }, Qt::QueuedConnection);
    route.forwarded = true;
    return route;
}

bool BrockLinkManager::forwardDeckAction(int slot, const QString& action, double value)
{
    if (slot < 0 || slot >= brocklink::kMaxSlots || action.isEmpty())
        return false;
    RouteTable table;
    {
        QMutexLocker lock(&m_routeMutex);
        table = m_route;
    }
    if (!table.controllerOnly)
        return false;
    // The action is taken over even when nobody owns the slot: this computer plays nothing.
    const QUuid owner = table.remoteOwner[slot];
    if (owner.isNull()) {
        // Say so instead of doing nothing: there is no computer playing this player.
        QMetaObject::invokeMethod(this, [this, slot] {
            const QString text = tr("No computer plays player %1: nothing to control").arg(slotLetter(slot));
            qWarning().noquote() << "[BrockLink]" << text;
            setStatus(text);
        }, Qt::QueuedConnection);
        return true;
    }
    qInfo().noquote() << "[BrockLink] control" << slotLetter(slot) << action << "->" << m_peers.value(owner).name;
    brocklink::Control control;
    control.sender = m_instance;
    control.target = owner;
    control.slot = static_cast<quint8>(slot);
    control.suffix = QLatin1Char('@') + action;
    control.value = static_cast<float>(value);
    control.method = 1;
    control.seq = m_controlSeq.fetch_add(1);
    QMetaObject::invokeMethod(this, [this, control] { sendControl(control); }, Qt::QueuedConnection);
    return true;
}

bool BrockLinkManager::forwardControl(const QString& paramId, double value, bool buttonLike)
{
    if (!m_enabled || !m_playsNoAudio)
        return false;
    return routeParameter(paramId, static_cast<float>(value), buttonLike ? 1 : 0, false).forwarded;
}

void BrockLinkManager::handleControl(const brocklink::Control& control)
{
    if (!m_acceptControl && !wantsHub())
        return;
    if (control.slot == brocklink::kGlobalControlSlot) {
        if (m_playsNoAudio)
            return; // only the computer that plays the audio takes global parameters
        if (control.method == 1) {
            auto& held = m_remoteHeld[control.sender];
            if (control.value > 0.0f)
                held.insert(control.suffix);
            else
                held.remove(control.suffix);
        }
        emit remoteParameter(control.suffix, control.value, control.method, control.jog);
        return;
    }
    const int engineIndex = localEngineForSlot(control.slot);
    if (engineIndex < 0)
        return;
    if (control.suffix.startsWith(QLatin1Char('@'))) {
        if (!m_playsNoAudio) {
            qInfo().noquote() << "[BrockLink] control from" << m_peers.value(control.sender).name
                              << control.suffix.mid(1) << "-> deck" << QChar(u'A' + engineIndex);
            emit remoteDeckAction(engineIndex, control.suffix.mid(1), control.value);
        }
        return;
    }
    const QString paramId = QStringLiteral("deck%1_%2").arg(QChar('A' + engineIndex)).arg(control.suffix);
    if (control.method == 1) {
        auto& held = m_remoteHeld[control.sender];
        if (control.value > 0.0f)
            held.insert(paramId);
        else
            held.remove(paramId);
    }
    emit remoteParameter(paramId, control.value, control.method, control.jog);
}

void BrockLinkManager::setKeyFile(const QString& path)
{
    m_keyFile = path;
    loadOrCreateGroup();
}

void BrockLinkManager::loadOrCreateGroup()
{
    brocklink::GroupKey group;
    if (!m_keyFile.isEmpty()) {
        QFile file(m_keyFile);
        if (file.open(QIODevice::ReadOnly | QIODevice::Text))
            group = brocklink::GroupKey::fromCode(QString::fromUtf8(file.readLine()));
    }
    const bool stored = group.valid();
    if (!stored)
        group = brocklink::GroupKey::generate();
    applyGroup(group, !stored);
}

void BrockLinkManager::applyGroup(const brocklink::GroupKey& group, bool store)
{
    const bool changed = group.id() != m_group.id();
    m_group = group;
    if (store && !m_keyFile.isEmpty()) {
        QDir().mkpath(QFileInfo(m_keyFile).absolutePath());
        QFile file(m_keyFile);
        if (file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
            file.write(group.displayCode().toUtf8() + "\n");
            file.close();
            // Only the owner may read the pairing code.
            QFile::setPermissions(m_keyFile, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        }
    }
    if (changed) {
        resetPeers();
        emit groupChanged();
    }
}

// New or changed group: everything learned from the old one is void.
void BrockLinkManager::resetPeers()
{
    m_peers.clear();
    m_windows.clear();
    m_seenCommands.clear();
    m_lostPeers.clear();
    m_remoteHeld.clear();
    qDeleteAll(m_remote);
    m_remote.clear();
    if (m_pendingLoad && m_transfer)
        m_transfer->cancelDownload();
    m_rejected = 0;
    emit rejectedChanged();
    emit warningChanged();
    emit peersChanged();
    emit remoteDecksChanged();
    if (m_enabled) {
        recompute();
        sendHello();
    }
}

bool BrockLinkManager::joinGroup(const QString& code)
{
    const auto group = brocklink::GroupKey::fromCode(code);
    if (!group.valid())
        return false;
    applyGroup(group, true);
    return true;
}

void BrockLinkManager::newGroup()
{
    applyGroup(brocklink::GroupKey::generate(), true);
}

void BrockLinkManager::setSettingsSync(bool on)
{
    if (on == m_settingsSync)
        return;
    m_settingsSync = on;
    emit settingsSyncChanged();
    if (on)
        emit peerJoined(); // share what we have with everyone already here
}

void BrockLinkManager::publishSetting(const QString& key, const QString& value, qint64 stampMs)
{
    if (!m_enabled || !m_settingsSync || !m_socket || m_peers.isEmpty())
        return;
    brocklink::Setting setting;
    setting.sender = m_instance;
    setting.key = key;
    setting.value = value;
    setting.stampMs = stampMs;
    sendDatagram(brocklink::encode(setting));
}

std::optional<BrockLinkManager::RemoteMaster> BrockLinkManager::remoteMaster() const
{
    const BrockLinkRemoteDeck* best = nullptr;
    for (const auto* deck : std::as_const(m_remote)) {
        if (!deck->isMaster() || !deck->hasTrack() || deck->ageSeconds() > 1.5 || !(deck->trackBpm() > 0.0))
            continue;
        if (!m_peers.contains(deck->instance()))
            continue;
        const bool better = !best
            || (deck->masterManual() && !best->masterManual())
            || (deck->masterManual() == best->masterManual()
                && (deck->masterManual() ? deck->masterClaimMs() > best->masterClaimMs()
                                         : deck->masterClaimMs() < best->masterClaimMs()));
        if (better)
            best = deck;
    }
    if (!best)
        return std::nullopt;
    RemoteMaster out;
    out.instance = best->instance();
    out.slot = best->slot();
    out.manual = best->masterManual();
    out.claimMs = best->masterClaimMs();
    out.hasTrack = true;
    out.playing = best->playing();
    out.trackBpm = best->trackBpm();
    out.positionSec = best->positionNow();
    out.effectiveBpm = best->effectiveBpm();
    // The tuning offset moves the master's grid, positive = we play earlier.
    const double offsetSec = m_syncOffsetMs * 1e-3;
    const auto wrap = [](double v) { return v - std::floor(v); };
    out.beatPhase = wrap(best->beatPhaseNow() + offsetSec * out.effectiveBpm / 60.0);
    out.barPosition = wrap(best->barPositionNow() + offsetSec * out.effectiveBpm / 240.0);
    out.keylockLatencySec = best->keylockLatencySec();
    out.beatLengthSec = out.effectiveBpm > 0.0 ? 60.0 / out.effectiveBpm : 0.0;
    out.trackGeneration = (static_cast<quint64>(qHash(out.instance)) << 32)
        ^ (static_cast<quint64>(out.slot) << 28) ^ best->trackGeneration();
    return out;
}
