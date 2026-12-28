#include "SongRequestController.h"

#include "app/SettingsManager.h"
#include "SongRequestMatching.h"
#include "library/LibraryDatabase.h"

#include <QAbstractSocket>
#include <QNetworkInterface>
#include <QThread>

SongRequestController::SongRequestController(SettingsManager* settings, const QString& storageFile, QObject* parent)
    : QObject(parent)
    , m_settings(settings)
    , m_store(this)
    , m_server(this)
{
    if (m_settings) {
        m_enabled = m_settings->getUiState(QStringLiteral("requestsEnabled"), QStringLiteral("0")) == QLatin1String("1");
        m_open = m_settings->getUiState(QStringLiteral("requestsOpen"), QStringLiteral("1")) != QLatin1String("0");
        m_port = m_settings->getUiState(QStringLiteral("requestsPort"), QString::number(kDefaultPort)).toInt();
        m_eventName = m_settings->getUiState(QStringLiteral("requestsEventName"), QString());
        m_mode = m_settings->getUiState(QStringLiteral("requestsMode"), QStringLiteral("0")) == QLatin1String("1") ? 1 : 0;
    }
    if (m_port < 1 || m_port > 65535)
        m_port = kDefaultPort;
    m_store.setStorageFile(storageFile);

    // The server thread hands wishes over with a queued call; the store applies its own limits.
    connect(&m_server, &SongRequestServer::wishReceived, this,
            [this](const QString& text, const QString& name, const QString& client, const QString& trackId) {
                onWish(text, name, client, trackId);
            },
            Qt::QueuedConnection);
    // Guests see the state of their wishes: a snapshot is published a moment after every change.
    m_boardTimer.setSingleShot(true);
    m_boardTimer.setInterval(250);
    connect(&m_boardTimer, &QTimer::timeout, this, [this] { publishBoard(); });
    for (auto signal : {&SongRequestStore::countChanged})
        connect(&m_store, signal, &m_boardTimer, qOverload<>(&QTimer::start));
    connect(&m_store, &QAbstractItemModel::dataChanged, &m_boardTimer, qOverload<>(&QTimer::start));
    connect(&m_store, &QAbstractItemModel::rowsRemoved, &m_boardTimer, qOverload<>(&QTimer::start));
    m_indexTimer.setSingleShot(true);
    m_indexTimer.setInterval(2500);
    connect(&m_indexTimer, &QTimer::timeout, this, [this] { rebuildIndex(); });
    connect(&m_store, &SongRequestStore::countChanged, this, &SongRequestController::pendingChanged);
    connect(&m_store, &SongRequestStore::requestAdded, this, [this](int, const QString& text) { emit newRequest(text); });
    apply();
}

SongRequestController::~SongRequestController()
{
    shutdown();
}

void SongRequestController::shutdown()
{
    m_server.stop();
}

void SongRequestController::persist(const char* key, const QString& value) const
{
    if (m_settings)
        m_settings->setUiState(QString::fromLatin1(key), value);
}

void SongRequestController::apply()
{
    m_error.clear();
    if (m_enabled) {
        if (!m_server.running() || m_server.port() != m_port) {
            if (!m_server.start(static_cast<quint16>(m_port), &m_error))
                m_enabled = false;
        }
        if (m_server.running()) {
            m_server.setEventName(m_eventName);
            m_server.setMode(m_mode);
            publishBoard();
            if (!m_index)
                scheduleIndexRebuild();
            m_server.setClosedMessage(m_open ? QString() : tr("Requests are closed right now."));
        }
    } else {
        m_server.stop();
    }
    emit stateChanged();
}

void SongRequestController::setEnabled(bool enabled)
{
    if (m_enabled == enabled && m_server.running() == enabled)
        return;
    m_enabled = enabled;
    apply();
    persist("requestsEnabled", m_enabled ? QStringLiteral("1") : QStringLiteral("0"));
}

void SongRequestController::setPort(int port)
{
    port = qBound(1, port, 65535);
    if (port == m_port)
        return;
    m_port = port;
    persist("requestsPort", QString::number(port));
    apply();
}

void SongRequestController::setMode(int mode)
{
    mode = mode == 1 ? 1 : 0;
    if (mode == m_mode)
        return;
    m_mode = mode;
    persist("requestsMode", QString::number(mode));
    apply();
}

void SongRequestController::setLibrary(LibraryDatabase* library)
{
    m_library = library;
    if (!m_library)
        return;
    // The index follows the library, but only a moment after the last change and only while the page is on.
    for (auto signal : {&LibraryDatabase::trackAdded, &LibraryDatabase::trackRemovedFromLibrary,
                        &LibraryDatabase::trackMetaChanged})
        connect(m_library, signal, this, [this](const QString&) { if (m_enabled) scheduleIndexRebuild(); });
    if (m_enabled)
        scheduleIndexRebuild();
}

void SongRequestController::publishBoard()
{
    if (!m_server.running())
        return;
    const auto board = m_store.guestBoard();
    auto converted = std::make_shared<SongRequestEndpoint::Board>();
    for (auto it = board->constBegin(); it != board->constEnd(); ++it) {
        QVector<std::pair<QString, QString>> list;
        for (const auto& wish : it.value())
            list.push_back({wish.label, wish.status});
        converted->insert(it.key(), std::move(list));
    }
    m_server.setBoard(converted);
}

void SongRequestController::scheduleIndexRebuild()
{
    if (m_library)
        m_indexTimer.start();
}

// Reads the titles on the GUI thread (the database lives there), builds the index on a thread of the lowest
// priority and swaps it in as a whole.
void SongRequestController::rebuildIndex()
{
    if (!m_library || !m_enabled)
        return;
    if (m_indexBuilding) {
        m_indexStale = true;
        return;
    }
    const auto rows = m_library->trackTitleList();
    std::vector<LibraryTrack> tracks;
    tracks.reserve(rows.size());
    for (const auto& r : rows)
        tracks.push_back({r[0], r[1], r[2]});
    m_indexBuilding = true;
    auto* thread = QThread::create([this, tracks = std::move(tracks)]() mutable {
        auto index = SongIndex::build(std::move(tracks));
        QMetaObject::invokeMethod(this, [this, index = std::move(index)] {
            m_index = index;
            m_server.setIndex(index);
            m_indexBuilding = false;
            emit stateChanged();
            if (m_indexStale) {
                m_indexStale = false;
                scheduleIndexRebuild();
            } else {
                rematch();
            }
        }, Qt::QueuedConnection);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start(QThread::LowestPriority);
}

void SongRequestController::onWish(const QString& text, const QString& name, const QString& client, const QString& trackId)
{
    const auto result = m_store.submit(text, name, client);
    if (result == SongRequestStore::Result::Accepted && m_index)
        SongRequestMatching::matchWish(m_store, *m_index, m_store.lastAcceptedId(), m_store.textAt(m_store.rowCount() - 1), trackId);
}

void SongRequestController::addWish(const QString& text, const QString& requester)
{
    onWish(text, requester, QString(), QString());
}

void SongRequestController::acceptSuggestion(int requestId)
{
    if (m_index)
        SongRequestMatching::acceptSuggestion(m_store, *m_index, requestId);
}

void SongRequestController::rematch()
{
    if (m_index)
        SongRequestMatching::rematchOpen(m_store, *m_index);
}

void SongRequestController::setOpen(bool open)
{
    if (m_open == open)
        return;
    m_open = open;
    persist("requestsOpen", open ? QStringLiteral("1") : QStringLiteral("0"));
    apply();
}

void SongRequestController::setEventName(const QString& name)
{
    const QString clean = SongRequestStore::cleanText(name, 60);
    if (clean == m_eventName)
        return;
    m_eventName = clean;
    persist("requestsEventName", clean);
    apply();
}

QStringList SongRequestController::addresses() const
{
    QStringList urls;
    if (!m_server.running())
        return urls;
    const QString suffix = m_port == 80 ? QString() : QStringLiteral(":") + QString::number(m_port);
    for (const QNetworkInterface& iface : QNetworkInterface::allInterfaces()) {
        if (!(iface.flags() & QNetworkInterface::IsUp) || !(iface.flags() & QNetworkInterface::IsRunning)
            || (iface.flags() & QNetworkInterface::IsLoopBack))
            continue;
        for (const QNetworkAddressEntry& entry : iface.addressEntries()) {
            const QHostAddress ip = entry.ip();
            if (ip.protocol() == QAbstractSocket::IPv4Protocol && !ip.isLoopback())
                urls << QStringLiteral("http://") + ip.toString() + suffix;
        }
    }
    return urls;
}
