#pragma once

#include "SongRequestServer.h"
#include "SongRequestStore.h"

#include <QObject>
#include <QStringList>
#include <QTimer>

#include <memory>

#include "SongMatcher.h"

class SettingsManager;
class LibraryDatabase;

// QML face of the request feature: switch, port, address to show guests, and the wish list.
// Off by default. Nothing listens on the network until the DJ turns it on.
class SongRequestController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY stateChanged)
    Q_PROPERTY(int port READ port WRITE setPort NOTIFY stateChanged)
    Q_PROPERTY(bool open READ open WRITE setOpen NOTIFY stateChanged)
    // 0 = collect every wish (matched with the library in the background), 1 = library only: guests learn at once
    // whether a song is there and can only request songs that are.
    Q_PROPERTY(int mode READ mode WRITE setMode NOTIFY stateChanged)
    Q_PROPERTY(int librarySize READ librarySize NOTIFY stateChanged)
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

    [[nodiscard]] int mode() const { return m_mode; }
    [[nodiscard]] int librarySize() const { return m_index ? static_cast<int>(m_index->size()) : 0; }
    // Where the songs to match against come from; call once.
    void setLibrary(LibraryDatabase* library);
    Q_INVOKABLE void acceptSuggestion(int requestId);
    // A wish the DJ types in by hand (a request from the floor): same path as a guest's wish.
    Q_INVOKABLE void addWish(const QString& text, const QString& requester = QString());
    Q_INVOKABLE void rematch(); // looks every open wish up again (after the library changed)
    void setMode(int mode);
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
    void scheduleIndexRebuild();
    void publishBoard();
    void rebuildIndex();
    void onWish(const QString& text, const QString& name, const QString& client, const QString& trackId);
    void persist(const char* key, const QString& value) const;

    SettingsManager* m_settings = nullptr;
    SongRequestStore m_store;
    SongRequestServer m_server;
    bool m_enabled = false;
    bool m_open = true;
    int m_mode = 0;
    LibraryDatabase* m_library = nullptr;
    std::shared_ptr<const SongIndex> m_index;
    QTimer m_indexTimer;
    QTimer m_boardTimer;
    bool m_indexBuilding = false;
    bool m_indexStale = false;
    int m_port = kDefaultPort;
    QString m_eventName;
    QString m_error;
};
