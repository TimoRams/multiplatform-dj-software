#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QElapsedTimer>
#include <QUrl>

#include "flx10/DDJFLX10Controller.h"
#include "deck/DjEngine.h"

class ControllerIntegrationManager : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool flx10Enabled READ flx10Enabled WRITE setFlx10Enabled NOTIFY flx10EnabledChanged)
    Q_PROPERTY(bool flx10Available READ flx10Available CONSTANT)
    Q_PROPERTY(bool flx10DisplayOnlyAvailable READ flx10DisplayOnlyAvailable CONSTANT)
    Q_PROPERTY(bool flx10Connected READ flx10Connected NOTIFY flx10StatusChanged)
    Q_PROPERTY(QString flx10ConnectionState READ flx10ConnectionState NOTIFY flx10StatusChanged)
    Q_PROPERTY(QString flx10Status READ flx10Status NOTIFY flx10StatusChanged)

public:
    explicit ControllerIntegrationManager(ControlClock& controlClock, QObject* parent = nullptr);
    ~ControllerIntegrationManager() override;

    void setDecks(DjEngine* deckA, DjEngine* deckB, DjEngine* deckC, DjEngine* deckD);
    void setMidiManager(MidiControllerManager* midi) { m_flx10.setMidiManager(midi); }
    Q_INVOKABLE QVariantMap flx10JogDiagnostics(int deck) const { return m_flx10.jogDiagnostics(deck); }
    Q_INVOKABLE bool replayFlx10JogReports(int deck, const QString& hex) { return m_flx10.replayJogReports(deck, hex); }
    Q_INVOKABLE bool setFlx10JogCueTest(int deck, int flags, int state, int code)
    { return m_flx10.setJogCueTest(deck, flags, state, code); }
    Q_INVOKABLE bool configureFlx10JogCueTest(int deck, int flags, int state, int code, const QVariantMap& options)
    { return m_flx10.setJogCueTest(deck, flags, state, code, options); }
    Q_INVOKABLE bool exportFlx10JogSnapshot(int deck, const QUrl& file, const QString& preference) const;
    void prepareForShutdown() noexcept;

    bool flx10Enabled() const { return m_flx10Enabled; }
    bool flx10Available() const { return flx10::kHidTransportAvailable; }
    bool flx10DisplayOnlyAvailable() const;
    void setFlx10DisplayOnly(bool enabled);
    bool flx10Connected() const { return m_flx10.displayReady(); }
    bool flx10KeepAliveActive() const { return m_flx10.keepAliveActive(); }
    QString flx10Status() const { return m_flx10.status(); }
    QString flx10ConnectionState() const;

public slots:
    void setFlx10Enabled(bool enabled);
    void refreshFlx10();

signals:
    void flx10EnabledChanged();
    void flx10StatusChanged();

private:
    void retryFlx10Connection();
    void attemptFlx10Connection(bool quiet);
    void observeFlx10Status();
    flx10::ConnectionPolicy m_retryPolicy;
    QElapsedTimer m_retryClock;
    bool m_attempting = false, m_wasConnected = false;

    bool m_flx10Enabled = false;
    bool m_flx10DisplayOnly = false;
    bool m_shuttingDown = false;
    QPointer<DjEngine> m_deckA;
    QPointer<DjEngine> m_deckB;
    DDJFLX10Controller m_flx10;
    QTimer m_flx10HotplugTimer;
};
