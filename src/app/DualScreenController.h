#pragma once

#include <QObject>
#include <QPointer>
#include <QUrl>

#include <array>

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
    // 2: every window is a two-deck player (screen 1 = A + C, screen 2 = B + D). 1: every window is a
    // single player (screen 1 = A, screen 2 = B). It follows the "single player" view option.
    Q_PROPERTY(int playersPerScreen READ playersPerScreen WRITE setPlayersPerScreen NOTIFY playersPerScreenChanged)

public:
    DualScreenController(QQmlEngine* engine, QUrl mainUrl, SettingsManager* settings, QObject* parent = nullptr);
    ~DualScreenController() override;

    // The two players. Until both exist the mode can be switched on but nothing opens.
    void setDecks(DjEngine* a, DjEngine* b, DjEngine* c, DjEngine* d);
    // The real engine behind a deck index (0 = A ... 3 = D), whatever the windows call it.
    Q_INVOKABLE QObject* engineAt(int index) const;
    [[nodiscard]] int playersPerScreen() const noexcept { return m_playersPerScreen; }
    void setPlayersPerScreen(int count);

    [[nodiscard]] bool enabled() const noexcept { return m_enabled; }
    [[nodiscard]] bool available() const noexcept { return m_decks[0] && m_decks[1]; }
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
    void playersPerScreenChanged();

private:
    void openWindow();
    void closeWindow();
    void persist() const;
    // Which engine each window sees under the names "deckA" / "deckB" (see applyMapping()).
    void applyMapping();

    QQmlEngine* m_engine = nullptr;
    QUrl m_url;
    SettingsManager* m_settings = nullptr;
    std::array<DjEngine*, 4> m_decks{};
    QQmlContext* m_context = nullptr;      // context of the second window
    int m_playersPerScreen = 2;
    QPointer<QWindow> m_primary;
    QPointer<QQuickWindow> m_window;
    bool m_enabled = false;
    bool m_primaryReady = false;
    bool m_shuttingDown = false;
    bool m_opening = false;
};
