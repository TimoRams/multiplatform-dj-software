#pragma once

#include <QByteArray>
#include <QObject>
#include <QRect>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

class DjEngine;
class FxManager;
class LibraryTableModel;
class MixerControl;
class ParameterStore;
class QSocketNotifier;
class SamplerController;
class SettingsManager;

// Everything the terminal interface drives. The program itself (audio, decks, library, mixer,
// controller input) is the normal BrockDJ runtime; this is only another face for it, so a MIDI
// controller keeps working exactly as it does with the window.
struct TerminalUiServices {
    std::array<DjEngine*, 4> decks{};
    ParameterStore* parameters = nullptr;
    MixerControl* mixer = nullptr;
    LibraryTableModel* library = nullptr;
    FxManager* fx = nullptr;
    SamplerController* sampler = nullptr;
    SettingsManager* settings = nullptr;
    std::function<void()> quit;
};

// "Lite" BrockDJ in the terminal: two decks with the controls of a DDJ-FLX4 (transport, loops,
// performance pads, tempo, mixer, crossfader, Beat FX), a small library browser and a few
// settings. Mouse (click, drag, wheel, right click = reset) and keyboard both work.
class TerminalUi final : public QObject
{
    Q_OBJECT

public:
    explicit TerminalUi(TerminalUiServices services, QObject* parent = nullptr);
    ~TerminalUi() override;

    // True when the platform has a terminal this interface can use.
    static bool supported();

    // Takes over the terminal (raw mode, alternate screen, mouse). `interactive == false` only
    // builds the screen in memory (tests): input is fed with feedInput() and read with frameText().
    bool start(bool interactive = true);
    void stop();

    void setFixedSize(int columns, int rows);
    void feedInput(const QByteArray& bytes);
    void renderFrame();
    [[nodiscard]] QStringList frameText() const;
    [[nodiscard]] QString frameString() const { return frameText().join(QLatin1Char('\n')); }
    // Position of the first occurrence of `text` on screen, or an invalid point.
    [[nodiscard]] QPoint find(const QString& text) const;
    void clickAt(int column, int row, int button = 0);

    // Controller input: the select wheel moves the library cursor, the load buttons load it.
    void handleParameter(const QString& id, float value);

private:
    enum class Tab { Deck, Library, Settings, Help };
    enum class Act { Press, Drag, Release, WheelUp, WheelDown, RightPress };
    enum PadMode { HotCue, BeatLoop, BeatJump, Sampler };

    struct Cell {
        char32_t ch = U' ';
        std::int16_t fg = -1;
        std::int16_t bg = -1;
        bool bold = false;
        bool operator==(const Cell&) const = default;
    };
    struct Hit {
        QString key;
        QRect rect;
        std::function<void(int mx, int my, Act act)> fn;
    };
    struct KeyEvent {
        int code = 0;
        QChar ch;
    };

    // Screen primitives
    void clearScreen();
    void put(int x, int y, const QString& text, int fg = 252, int bg = -1, bool bold = false);
    void fill(int x, int y, int w, int h, int bg, QChar ch = QLatin1Char(' '), int fg = 252);
    void hline(int x, int y, int w, int fg = 240);
    void panelTitle(int x, int y, int w, const QString& title, int fg);
    void addHit(const QString& key, const QRect& r, std::function<void(int, int, Act)> fn);
    void button(const QString& key, int x, int y, int w, const QString& label, bool on, int accent,
                std::function<void()> onPress, std::function<void()> onRelease = {});
    void slider(const QString& key, int x, int y, int w, double value, int color,
                std::function<void(double)> setValue, double resetValue, double wheelStep = 0.04,
                bool centered = false);
    void drawMeter(int x, int y, int w, double level);

    // Pages
    void drawFrame();
    void drawHeader();
    void drawDeck(int deckIndex, int x, int w, int top);
    void drawWaveform(int index, int x, int y, int w, int h, int color);
    void drawPlatter(int index, int x, int y, int w, int h, int color, double progress);
    void drawMixer(int x, int w, int top);
    void drawLibrary();
    void drawSettings();
    void drawHelp();
    void drawFooter();

    // Input
    void parseInput();
    void onMouse(int button, int x, int y, bool press, bool motion);
    void onKey(const KeyEvent& key);
    bool onDeckKey(const KeyEvent& key);
    bool onLibraryKey(const KeyEvent& key);
    void tick();
    void flush();
    void notify(const QString& text);

    // Actions
    DjEngine* deck(int index) const { return m_services.decks[static_cast<std::size_t>(index)]; }
    [[nodiscard]] QString channel(int index) const;
    [[nodiscard]] double param(const QString& id) const;
    void setParam(const QString& id, double value);
    void loadSelectedTo(int deckIndex);
    void togglePlay(int deckIndex);
    void tap(int deckIndex, const QString& what);
    void padPress(int deckIndex, int pad);
    void padRelease(int deckIndex, int pad);
    void moveCursor(int delta);
    void applySearch();
    void changeSetting(int row, int direction);
    void applyAudio();
    void refreshAudioChoices();

    TerminalUiServices m_services;
    bool m_interactive = false;
    bool m_started = false;
    int m_cols = 120;
    int m_rows = 36;
    bool m_fixedSize = false;
    int m_ttyFd = -1;
    QSocketNotifier* m_input = nullptr;
    QTimer m_timer;
    QByteArray m_buffer;

    std::vector<Cell> m_cells;
    std::vector<QString> m_previousRows;
    int m_previousCols = 0;
    std::vector<Hit> m_hits;
    QString m_capturedKey;
    std::function<void(int, int, Act)> m_capturedFn;

    Tab m_tab = Tab::Deck;
    int m_selectedDeck = 0;
    std::array<int, 2> m_padMode{HotCue, HotCue};
    std::array<bool, 2> m_deleteMode{false, false};
    QString m_notice;
    qint64 m_noticeUntil = 0;

    // Library
    int m_cursor = 0;
    int m_top = 0;
    int m_visibleRows = 10;
    QString m_search;
    int m_loadTarget = 0;

    // Settings
    QStringList m_audioTypes;
    QStringList m_audioDevices;
    int m_typeIndex = 0;
    int m_deviceIndex = 0;
    int m_rateIndex = 1;
    int m_bufferIndex = 2;
    int m_fxIndex = 0;
    bool m_audioDirty = false;
    int m_settingsRow = 0;

    // Turntables
    int m_waveZoom = 3;                  // index into the list of window lengths (12 s)
    int m_platterStyle = 0;              // 0 vinyl, 1 CDJ
    std::array<double, 2> m_angle{0.0, 0.0};
    std::array<double, 2> m_speed{0.0, 0.0};
    qint64 m_lastTick = 0;
    int m_dumpCounter = 0;
};
