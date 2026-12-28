#pragma once

#include "SongRequestServer.h"
#include "SongRequestStore.h"

#include <QObject>
#include <QStringList>

class SettingsManager;

// QML face of the request feature: switch, port, address to show guests, and the wish list.
// Off by default. Nothing listens on the network until the DJ turns it on.
class SongRequestController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY stateChanged)
    Q_PROPERTY(int port READ port WRITE setPort NOTIFY stateChanged)
    Q_PROPERTY(bool open READ open WRITE setOpen NOTIFY stateChanged)
    Q_PROPERTY(QString eventName READ eventName WRITE setEventName NOTIFY stateChanged)
    Q_PROPERTY(bool running READ running NOTIFY stateChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY stateChanged)
    Q_PROPERTY(QStringList addresses READ addresses NOTIFY stateChanged)
    Q_PROPERTY(QObject* requests READ requests CONSTANT)
    Q_PROPERTY(int pendingCount READ pendingCount NOTIFY pendingChanged)
public:
    static constexpr int kDefaultPort = 8080;

    explicit SongRequestController(SettingsManager* settings, const QString& storageFile, QObject* parent = nullptr);
    ~SongRequestController() override;

    [[nodiscard]] bool enabled() const { return m_enabled; }
    [[nodiscard]] int port() const { return m_port; }
    [[nodiscard]] bool open() const { return m_open; }
    [[nodiscard]] QString eventName() const { return m_eventName; }
    [[nodiscard]] bool running() const { return m_server.running(); }
    [[nodiscard]] QString lastError() const { return m_error; }
    [[nodiscard]] QStringList addresses() const;
    [[nodiscard]] QObject* requests() { return &m_store; }
    [[nodiscard]] int pendingCount() const { return m_store.pendingCount(); }
    [[nodiscard]] SongRequestStore& store() { return m_store; }

    void setEnabled(bool enabled);
    void setPort(int port);
    void setOpen(bool open);
    void setEventName(const QString& name);
    void shutdown();

signals:
    void stateChanged();
    void pendingChanged();
    void newRequest(const QString& text);

private:
    void apply();
    void persist(const char* key, const QString& value) const;

    SettingsManager* m_settings = nullptr;
    SongRequestStore m_store;
    SongRequestServer m_server;
    bool m_enabled = false;
    bool m_open = true;
    int m_port = kDefaultPort;
    QString m_eventName;
    QString m_error;
};
