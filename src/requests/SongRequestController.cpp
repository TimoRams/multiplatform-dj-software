#include "SongRequestController.h"

#include "app/SettingsManager.h"

#include <QAbstractSocket>
#include <QNetworkInterface>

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
    }
    if (m_port < 1 || m_port > 65535)
        m_port = kDefaultPort;
    m_store.setStorageFile(storageFile);

    // The server thread hands wishes over with a queued call; the store applies its own limits.
    connect(&m_server, &SongRequestServer::wishReceived, &m_store,
            [this](const QString& text, const QString& name, const QString& client) { m_store.submit(text, name, client); },
            Qt::QueuedConnection);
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
