#pragma once

#include <QObject>
#include <QPointer>
#include <QUrl>

class DjEngine;
class QEvent;
class QQmlComponent;
class QQmlContext;
class QQmlEngine;
class QQuickWindow;
class QWindow;
class SettingsManager;

// Dual-screen mode: one program, two main windows. Window 1 is player 1 (deck A), window 2
// is player 2 (deck B). Both windows run the normal user interface in single-player form and
// share the audio engine, the library, the settings and the BROCKDJ Link slots, so the program
// behaves like two linked players while everything stays in sync (a library change shows in
// both windows). The second window is the same main.qml with deck A and deck B swapped in its
// own context, so every component that talks to "deckA" drives the second player there.
class DualScreenController final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY enabledChanged)
    Q_PROPERTY(bool available READ available NOTIFY availableChanged)

public:
    DualScreenController(QQmlEngine* engine, QUrl mainUrl, SettingsManager* settings, QObject* parent = nullptr);
    ~DualScreenController() override;

    // The two players. Until both exist the mode can be switched on but nothing opens.
    void setDecks(DjEngine* first, DjEngine* second);

    [[nodiscard]] bool enabled() const noexcept { return m_enabled; }
    [[nodiscard]] bool available() const noexcept { return m_first != nullptr && m_second != nullptr; }
    void setEnabled(bool enabled);

    // The first window calls this once the program is up; a saved dual-screen setting
    // is applied from then on.
    Q_INVOKABLE void primaryReady(QObject* primaryWindow);

    // Closes the second window without changing the saved setting (program exit).
    void shutdown();

    // Every click or touch in one of the two windows makes it "the screen in use".
    bool eventFilter(QObject* watched, QEvent* event) override;

    [[nodiscard]] QQuickWindow* secondWindow() const noexcept { return m_window; }

signals:
    void enabledChanged();
    void availableChanged();

private:
    void openWindow();
    void closeWindow();
    void persist() const;

    QQmlEngine* m_engine = nullptr;
    QUrl m_url;
    SettingsManager* m_settings = nullptr;
    DjEngine* m_first = nullptr;
    DjEngine* m_second = nullptr;
    QPointer<QWindow> m_primary;
    QPointer<QQuickWindow> m_window;
    bool m_enabled = false;
    bool m_primaryReady = false;
    bool m_shuttingDown = false;
    bool m_opening = false;
};
