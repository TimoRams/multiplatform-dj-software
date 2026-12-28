#include "TerminalUi.h"

#include "MixerControl.h"
#include "SettingsManager.h"
#include "audio/SamplerController.h"
#include "controllers/midi/ParameterStore.h"
#include "deck/DjEngine.h"
#include "fx/FxManager.h"
#include "domain/TrackData.h"
#include "library/LibraryTableModel.h"

#include <QColor>
#include <QDateTime>
#include <QFile>
#include <QSocketNotifier>
#include <QVariantMap>

#include <algorithm>
#include <cmath>

#if defined(Q_OS_UNIX)
#include <fcntl.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace {

enum Special : int {
    KChar = 0, KUp = 1, KDown, KLeft, KRight, KPageUp, KPageDown, KHome, KEnd, KEnter, KEsc, KTab,
    KBackspace, KDelete, KF1, KF2, KF3, KF4, KCtrlC, KCtrlL
};

constexpr int kDeckColor[2] = {214, 75};   // orange, blue: the colours of the decks in the window
constexpr int kDim = 244;
constexpr int kLine = 240;
constexpr int kPanel = 236;
constexpr int kButton = 238;
constexpr int kMixerWidth = 28;

const QStringList kFxNames = {QStringLiteral("Echo"), QStringLiteral("Reverb"), QStringLiteral("Flanger"),
                              QStringLiteral("Phaser"), QStringLiteral("Trans"), QStringLiteral("Spiral"),
                              QStringLiteral("Bitcrusher"), QStringLiteral("Roll"),
                              QStringLiteral("Pitch Shifter"), QStringLiteral("Enigma Jet")};
const double kBeatLoops[8] = {0.25, 0.5, 1, 2, 4, 8, 16, 32};
const double kBeatJumps[8] = {-16, -8, -4, -1, 1, 4, 8, 16};
const int kRates[] = {44100, 48000, 88200, 96000};
const int kBuffers[] = {64, 128, 256, 512, 1024, 2048};
const double kRanges[] = {6, 8, 10, 16, 25, 50};
const int kWaveSeconds[] = {4, 6, 8, 12, 16, 24, 32, 48, 64};

// The nearest colour of the 256-colour palette for a "#rrggbb" cue colour; `fallback` when it cannot be read.
int xtermColor(const QString& name, int fallback)
{
    const QColor c(name);
    if (!c.isValid())
        return fallback;
    // Lift dark colours a little: a dark blue cue would vanish on the dark background.
    const auto level = [](int v) { return v < 48 ? 0 : v < 115 ? 1 : (v - 35) / 40; };
    const int r = level(c.red()), g = level(c.green()), b = level(c.blue());
    if (r == g && g == b && c.saturation() < 30)       // greys use the grey ramp
        return 232 + std::clamp(c.lightness() * 24 / 256, 0, 23);
    return 16 + 36 * std::min(r, 5) + 6 * std::min(g, 5) + std::min(b, 5);
}

QString clipText(const QString& s, int width)
{
    if (width <= 0)
        return {};
    if (s.size() <= width)
        return s;
    if (width == 1)
        return s.left(1);
    return s.left(width - 1) + QChar(0x2026);
}

QString formatTime(double seconds)
{
    if (!(seconds >= 0.0))
        seconds = 0.0;
    const int total = static_cast<int>(seconds * 10.0);
    const int tenths = total % 10;
    const int secs = (total / 10) % 60;
    const int mins = total / 600;
    return QStringLiteral("%1:%2.%3").arg(mins, 2, 10, QLatin1Char('0')).arg(secs, 2, 10, QLatin1Char('0')).arg(tenths);
}

#if defined(Q_OS_UNIX)
termios g_savedTermios;
bool g_termiosSaved = false;
int g_restoreFd = -1;

void restoreTerminalAtExit()
{
    if (g_restoreFd >= 0) {
        const char reset[] = "\x1b[?1006l\x1b[?1002l\x1b[?1000l\x1b[?25h\x1b[?1049l\x1b[0m";
        const auto written = ::write(g_restoreFd, reset, sizeof(reset) - 1);
        (void)written;
    }
    if (g_termiosSaved)
        tcsetattr(STDIN_FILENO, TCSANOW, &g_savedTermios);
}
#endif

} // namespace

TerminalUi::TerminalUi(TerminalUiServices services, QObject* parent)
    : QObject(parent)
    , m_services(std::move(services))
{
    m_timer.setInterval(50);
    connect(&m_timer, &QTimer::timeout, this, &TerminalUi::tick);
    if (m_services.parameters)
        connect(m_services.parameters, &ParameterStore::parameterChanged, this, &TerminalUi::handleParameter);
    refreshAudioChoices();
}

TerminalUi::~TerminalUi()
{
    stop();
}

bool TerminalUi::supported()
{
#if defined(Q_OS_UNIX)
    return isatty(STDIN_FILENO) && isatty(STDOUT_FILENO);
#else
    return false;
#endif
}

bool TerminalUi::start(bool interactive)
{
    if (m_started)
        return true;
    m_interactive = interactive;
    if (interactive) {
#if defined(Q_OS_UNIX)
        m_ttyFd = ::open("/dev/tty", O_WRONLY | O_CLOEXEC);
        if (m_ttyFd < 0 || !isatty(STDIN_FILENO))
            return false;
        if (!g_termiosSaved) {
            tcgetattr(STDIN_FILENO, &g_savedTermios);
            g_termiosSaved = true;
            g_restoreFd = m_ttyFd;
            std::atexit(restoreTerminalAtExit);
        }
        termios raw = g_savedTermios;
        raw.c_iflag &= ~static_cast<tcflag_t>(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
        raw.c_oflag &= ~static_cast<tcflag_t>(OPOST);
        raw.c_cflag |= CS8;
        raw.c_lflag &= ~static_cast<tcflag_t>(ECHO | ICANON | IEXTEN | ISIG);
        raw.c_cc[VMIN] = 0;
        raw.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSANOW, &raw);
        const char enter[] = "\x1b[?1049h\x1b[?25l\x1b[?1000h\x1b[?1002h\x1b[?1006h\x1b[2J";
        const auto written = ::write(m_ttyFd, enter, sizeof(enter) - 1);
        (void)written;
        m_input = new QSocketNotifier(STDIN_FILENO, QSocketNotifier::Read, this);
        connect(m_input, &QSocketNotifier::activated, this, [this] {
#if defined(Q_OS_UNIX)
            char data[512];
            const auto count = ::read(STDIN_FILENO, data, sizeof(data));
            if (count > 0)
                feedInput(QByteArray(data, static_cast<int>(count)));
#endif
        });
#else
        return false;
#endif
    }
    m_started = true;
    m_timer.start();
    renderFrame();
    return true;
}

void TerminalUi::stop()
{
    if (!m_started)
        return;
    m_started = false;
    m_timer.stop();
    delete m_input;
    m_input = nullptr;
#if defined(Q_OS_UNIX)
    if (m_interactive && m_ttyFd >= 0) {
        restoreTerminalAtExit();
        g_restoreFd = -1;
        g_termiosSaved = false;
        ::close(m_ttyFd);
        m_ttyFd = -1;
    }
#endif
}

void TerminalUi::setFixedSize(int columns, int rows)
{
    m_cols = columns;
    m_rows = rows;
    m_fixedSize = true;
}

// ───────────────────────────── screen primitives ─────────────────────────────

void TerminalUi::clearScreen()
{
    m_cells.assign(static_cast<std::size_t>(m_cols) * static_cast<std::size_t>(m_rows), Cell{});
    m_hits.clear();
}

void TerminalUi::put(int x, int y, const QString& text, int fg, int bg, bool bold)
{
    if (y < 0 || y >= m_rows)
        return;
    for (int i = 0; i < text.size(); ++i) {
        const int cx = x + i;
        if (cx < 0 || cx >= m_cols)
            continue;
        Cell& cell = m_cells[static_cast<std::size_t>(y * m_cols + cx)];
        cell.ch = text.at(i).unicode();
        cell.fg = static_cast<std::int16_t>(fg);
        cell.bg = static_cast<std::int16_t>(bg);
        cell.bold = bold;
    }
}

void TerminalUi::fill(int x, int y, int w, int h, int bg, QChar ch, int fg)
{
    for (int row = y; row < y + h; ++row)
        put(x, row, QString(w, ch), fg, bg);
}

void TerminalUi::hline(int x, int y, int w, int fg)
{
    put(x, y, QString(w, QChar(0x2500)), fg);
}

void TerminalUi::panelTitle(int x, int y, int w, const QString& title, int fg)
{
    hline(x, y, w);
    put(x + 1, y, QStringLiteral(" %1 ").arg(title), fg, -1, true);
}

void TerminalUi::addHit(const QString& key, const QRect& r, std::function<void(int, int, Act)> fn)
{
    m_hits.push_back({key, r, std::move(fn)});
}

void TerminalUi::button(const QString& key, int x, int y, int w, const QString& label, bool on, int accent,
                        std::function<void()> onPress, std::function<void()> onRelease)
{
    const int fg = on ? 16 : 252;
    const int bg = on ? accent : kButton;
    fill(x, y, w, 1, bg);
    const QString text = clipText(label, w);
    put(x + (w - static_cast<int>(text.size())) / 2, y, text, fg, bg, on);
    addHit(key, QRect(x, y, w, 1), [press = std::move(onPress), release = std::move(onRelease)](int, int, Act act) {
        if (act == Act::Press && press)
            press();
        else if (act == Act::Release && release)
            release();
    });
}

void TerminalUi::slider(const QString& key, int x, int y, int w, double value, int color,
                        std::function<void(double)> setValue, double resetValue, double wheelStep, bool centered)
{
    value = std::clamp(value, 0.0, 1.0);
    const double filled = value * w;
    for (int i = 0; i < w; ++i) {
        const bool on = centered ? ((value >= 0.5 && i >= w / 2 && i < filled) || (value < 0.5 && i >= filled && i < w / 2))
                                 : (i < filled);
        put(x + i, y, QString(QChar(on ? 0x2588 : 0x2591)), on ? color : kLine);
    }
    if (centered)
        put(x + w / 2, y, QString(QChar(0x2502)), 252);
    const int posCell = std::clamp(static_cast<int>(filled), 0, w - 1);
    put(x + posCell, y, QString(QChar(0x25CF)), 231, -1, true);
    addHit(key, QRect(x, y, w, 1),
           [=](int mx, int, Act act) {
               if (act == Act::Press || act == Act::Drag)
                   setValue(std::clamp((mx - x + 0.5) / w, 0.0, 1.0));
               else if (act == Act::RightPress)
                   setValue(resetValue);
               else if (act == Act::WheelUp)
                   setValue(std::clamp(value + wheelStep, 0.0, 1.0));
               else if (act == Act::WheelDown)
                   setValue(std::clamp(value - wheelStep, 0.0, 1.0));
           });
}

void TerminalUi::drawMeter(int x, int y, int w, double level)
{
    level = std::clamp(level, 0.0, 1.0);
    const int lit = static_cast<int>(std::lround(level * w));
    for (int i = 0; i < w; ++i) {
        const int color = i >= w - 2 ? 196 : i >= w - 4 ? 220 : 41;
        put(x + i, y, QString(QChar(i < lit ? 0x25A0 : 0x00B7)), i < lit ? color : kLine);
    }
}

// ───────────────────────────── helpers ─────────────────────────────

QString TerminalUi::channel(int index) const
{
    return QStringLiteral("deck%1").arg(QChar(u'A' + index));
}

double TerminalUi::param(const QString& id) const
{
    return m_services.parameters ? static_cast<double>(m_services.parameters->getParameter(id)) : 0.0;
}

void TerminalUi::setParam(const QString& id, double value)
{
    if (m_services.parameters)
        m_services.parameters->setParameter(id, static_cast<float>(std::clamp(value, 0.0, 1.0)));
}

void TerminalUi::notify(const QString& text)
{
    m_notice = text;
    m_noticeUntil = QDateTime::currentMSecsSinceEpoch() + 3500;
}

void TerminalUi::togglePlay(int index)
{
    DjEngine* d = deck(index);
    if (!d)
        return;
    if (!d->property("hasTrack").toBool()) {
        notify(QStringLiteral("Deck %1: no track loaded").arg(index + 1));
        return;
    }
    if (d->property("isPlaying").toBool())
        d->pause();
    else
        d->play();
}

void TerminalUi::tap(int index, const QString& what)
{
    DjEngine* d = deck(index);
    if (!d)
        return;
    if (what == QLatin1String("cue")) {
        d->cueButtonPress();
        QTimer::singleShot(160, d, [d] { d->cueButtonRelease(); });
    }
}

void TerminalUi::padPress(int index, int pad)
{
    DjEngine* d = deck(index);
    if (!d)
        return;
    switch (m_padMode[static_cast<std::size_t>(index)]) {
    case HotCue:
        if (m_deleteMode[static_cast<std::size_t>(index)])
            d->clearHotCue(pad);
        else
            d->pressHotCuePad(pad);
        break;
    case BeatLoop: {
        const double beats = kBeatLoops[pad];
        if (d->property("loopActive").toBool() && std::abs(d->property("loopLengthBeats").toDouble() - beats) < 1e-6)
            d->deactivateLoop();
        else
            d->setBeatLoop(beats);
        break;
    }
    case BeatJump:
        d->beatJump(kBeatJumps[pad]);
        break;
    case Sampler:
        if (m_services.sampler)
            m_services.sampler->trigger(pad);
        break;
    }
}

void TerminalUi::padRelease(int index, int pad)
{
    DjEngine* d = deck(index);
    if (d && m_padMode[static_cast<std::size_t>(index)] == HotCue && !m_deleteMode[static_cast<std::size_t>(index)])
        d->releaseHotCuePad(pad);
}

void TerminalUi::loadSelectedTo(int index)
{
    DjEngine* d = deck(index);
    if (!d || !m_services.library)
        return;
    const QString path = m_services.library->filePathAtRow(m_cursor);
    if (path.isEmpty()) {
        notify(QStringLiteral("Nothing to load (no file for this row)"));
        return;
    }
    d->loadTrack(path);
    const QVariantMap details = m_services.library->trackDetailsAtRow(m_cursor);
    notify(QStringLiteral("Deck %1 \u2190 %2").arg(index + 1).arg(details.value(QStringLiteral("title")).toString()));
}

void TerminalUi::moveCursor(int delta)
{
    if (!m_services.library)
        return;
    const int count = m_services.library->rowCount();
    m_cursor = count > 0 ? std::clamp(m_cursor + delta, 0, count - 1) : 0;
    if (m_cursor < m_top)
        m_top = m_cursor;
    if (m_cursor >= m_top + m_visibleRows)
        m_top = m_cursor - m_visibleRows + 1;
}

void TerminalUi::applySearch()
{
    if (m_services.library)
        m_services.library->setFilterText(m_search);
    m_cursor = 0;
    m_top = 0;
}

void TerminalUi::handleParameter(const QString& id, float value)
{
    // The select wheel of a controller browses the library; its load buttons load the cursor row.
    if (id == QLatin1String("library_browse") && value != 0.0f) {
        const int steps = std::max(1, static_cast<int>(std::lround(std::abs(value))));
        moveCursor(value > 0 ? steps : -steps);
    } else if (id.startsWith(QLatin1String("library_load_deck_")) && value > 0.0f && id.size() == 19) {
        const int index = id.back().unicode() - u'a';
        if (index >= 0 && index < 2)
            loadSelectedTo(index);
    }
}

void TerminalUi::refreshAudioChoices()
{
    DjEngine* d = deck(0);
    if (!d)
        return;
    m_audioTypes = d->getAvailableAudioDeviceTypes();
    const QString currentType = d->getCurrentAudioDeviceType();
    m_typeIndex = std::max(0, static_cast<int>(m_audioTypes.indexOf(currentType)));
    m_audioDevices = d->getAvailableAudioOutputDevices(m_audioTypes.value(m_typeIndex));
    m_deviceIndex = std::max(0, static_cast<int>(m_audioDevices.indexOf(d->getCurrentAudioOutputDevice())));
    const int rate = d->getCurrentAudioSampleRate();
    const int buffer = d->getCurrentAudioBufferSize();
    for (int i = 0; i < 4; ++i)
        if (kRates[i] == rate)
            m_rateIndex = i;
    for (int i = 0; i < 6; ++i)
        if (kBuffers[i] == buffer)
            m_bufferIndex = i;
    m_audioDirty = false;
}

void TerminalUi::applyAudio()
{
    DjEngine* d = deck(0);
    if (!d)
        return;
    const QString type = m_audioTypes.value(m_typeIndex);
    const QString device = m_audioDevices.value(m_deviceIndex);
    const bool changedDevice = type != d->getCurrentAudioDeviceType() || device != d->getCurrentAudioOutputDevice();
    const bool ok = changedDevice
        ? d->applyAudioDeviceSettings(type, device, kRates[m_rateIndex], kBuffers[m_bufferIndex])
        : d->applyAudioDeviceSettings(kRates[m_rateIndex], kBuffers[m_bufferIndex]);
    notify(ok ? QStringLiteral("Audio settings applied") : QStringLiteral("Audio settings could not be applied"));
    refreshAudioChoices();
}

void TerminalUi::changeSetting(int row, int direction)
{
    const auto step = [direction](int index, int count) { return (index + direction + count) % count; };
    switch (row) {
    case 0:
        if (!m_audioTypes.isEmpty()) {
            m_typeIndex = step(m_typeIndex, static_cast<int>(m_audioTypes.size()));
            m_audioDevices = deck(0) ? deck(0)->getAvailableAudioOutputDevices(m_audioTypes.value(m_typeIndex)) : QStringList{};
            m_deviceIndex = 0;
            m_audioDirty = true;
        }
        break;
    case 1:
        if (!m_audioDevices.isEmpty()) {
            m_deviceIndex = step(m_deviceIndex, static_cast<int>(m_audioDevices.size()));
            m_audioDirty = true;
        }
        break;
    case 2: m_rateIndex = step(m_rateIndex, 4); m_audioDirty = true; break;
    case 3: m_bufferIndex = step(m_bufferIndex, 6); m_audioDirty = true; break;
    case 4: applyAudio(); break;
    case 5: {
        const double current = deck(0) ? deck(0)->property("tempoRangePercent").toDouble() : 8.0;
        int index = 1;
        for (int i = 0; i < 6; ++i)
            if (std::abs(kRanges[i] - current) < 0.01)
                index = i;
        index = step(index, 6);
        for (int d = 0; d < 2; ++d)
            if (deck(d))
                deck(d)->setTempoRangePercent(kRanges[index]);
        break;
    }
    case 6:
        for (int d = 0; d < 2; ++d)
            if (deck(d))
                deck(d)->setQuantizeEnabled(!deck(d)->property("quantizeEnabled").toBool());
        break;
    case 7:
        if (m_services.quit)
            m_services.quit();
        break;
    default:
        break;
    }
}

// ───────────────────────────── drawing ─────────────────────────────

void TerminalUi::renderFrame()
{
    if (!m_fixedSize) {
#if defined(Q_OS_UNIX)
        winsize size{};
        // stdout is redirected to the log file in terminal mode: ask the terminal itself.
        const bool known = (m_ttyFd >= 0 && ioctl(m_ttyFd, TIOCGWINSZ, &size) == 0)
            || ioctl(STDIN_FILENO, TIOCGWINSZ, &size) == 0;
        if (known && size.ws_col > 0 && size.ws_row > 0) {
            m_cols = size.ws_col;
            m_rows = size.ws_row;
        }
#endif
    }
    clearScreen();
    drawFrame();
    flush();
}

void TerminalUi::drawFrame()
{
    constexpr int kMinCols = 100;
    constexpr int kMinRows = 38;
    drawHeader();
    if (m_cols < kMinCols || m_rows < kMinRows) {
        put(2, 3, QStringLiteral("The terminal is too small: BrockDJ needs at least %1 x %2 (now %3 x %4).")
                      .arg(kMinCols).arg(kMinRows).arg(m_cols).arg(m_rows), 215);
        put(2, 5, QStringLiteral("Make the window bigger or use a smaller font."), kDim);
        return;
    }
    switch (m_tab) {
    case Tab::Deck: {
        // Both decks get exactly the same width; the mixer in the middle takes the rest.
        const int mixerTarget = std::clamp(m_cols / 4, kMixerWidth, 44);
        const int deckWidth = (m_cols - mixerTarget) / 2;
        const int mixerWidth = m_cols - 2 * deckWidth;
        drawDeck(0, 0, deckWidth, 2);
        drawMixer(deckWidth, mixerWidth, 2);
        drawDeck(1, deckWidth + mixerWidth, deckWidth, 2);
        break;
    }
    case Tab::Library: drawLibrary(); break;
    case Tab::Settings: drawSettings(); break;
    case Tab::Help: drawHelp(); break;
    }
    drawFooter();
}

void TerminalUi::drawHeader()
{
    fill(0, 0, m_cols, 1, 234);
    put(1, 0, QStringLiteral("BROCK DJ"), 231, 234, true);
    put(10, 0, QStringLiteral("lite"), kDim, 234);
    const struct { Tab tab; const char* label; } tabs[] = {
        {Tab::Deck, "DECKS"}, {Tab::Library, "LIBRARY"}, {Tab::Settings, "SETTINGS"}, {Tab::Help, "HELP"}};
    int x = 17;
    for (const auto& entry : tabs) {
        const QString label = QStringLiteral(" %1 ").arg(QLatin1String(entry.label));
        const bool active = m_tab == entry.tab;
        put(x, 0, label, active ? 16 : 252, active ? 231 : 234, active);
        const Tab target = entry.tab;
        addHit(QStringLiteral("tab%1").arg(static_cast<int>(target)), QRect(x, 0, static_cast<int>(label.size()), 1),
               [this, target](int, int, Act act) { if (act == Act::Press) m_tab = target; });
        x += static_cast<int>(label.size()) + 1;
    }
    // Master level and quit
    put(m_cols - 38, 0, QStringLiteral("MASTER"), kDim, 234);
    const double left = deck(0) ? deck(0)->property("masterVuLevelL").toDouble() : 0.0;
    const double right = deck(0) ? deck(0)->property("masterVuLevelR").toDouble() : 0.0;
    drawMeter(m_cols - 31, 0, 12, std::max(left, right));
    for (int i = 0; i < 12; ++i)
        m_cells[static_cast<std::size_t>(m_cols - 31 + i)].bg = 234;
    button(QStringLiteral("quit"), m_cols - 9, 0, 8, QStringLiteral("QUIT"), false, 196,
           [this] { if (m_services.quit) m_services.quit(); });
}

void TerminalUi::drawDeck(int index, int x, int w, int top)
{
    DjEngine* d = deck(index);
    const int color = kDeckColor[index];
    const std::size_t si = static_cast<std::size_t>(index);
    const QString name = QStringLiteral("DECK %1").arg(index + 1);
    const int inner = w - 2;
    const int left = x + 1;
    panelTitle(x, top, w, name + (m_selectedDeck == index ? QStringLiteral(" \u25C0") : QString()), color);
    addHit(QStringLiteral("select%1").arg(index), QRect(x, top, w, 14), [this, index](int, int, Act act) {
        if (act == Act::Press)
            m_selectedDeck = index;
    });
    if (!d) {
        put(left, top + 2, QStringLiteral("Deck not available"), kDim);
        return;
    }
    const bool has = d->property("hasTrack").toBool();
    const bool playing = d->property("isPlaying").toBool();
    const double duration = d->property("trackDurationSec").toDouble();
    const double progress = d->property("progress").toDouble();
    const double position = progress * duration;
    const double bpm = d->property("currentBpm").toDouble();
    const double tempo = d->property("tempoPercent").toDouble();
    const double range = std::max(1.0, d->property("tempoRangePercent").toDouble());

    int row = top + 1;
    const QString title = has ? d->property("trackTitle").toString() : QStringLiteral("No track loaded");
    put(left, row, clipText(title, inner), has ? 231 : kDim, -1, has);
    ++row;
    const QString meta = has ? QStringLiteral("%1   key %2").arg(d->property("trackArtist").toString(), d->property("trackKey").toString())
                             : QStringLiteral("Open the LIBRARY tab and load a track");
    put(left, row, clipText(meta, inner - 15), kDim);
    // Zoom of the scrolling waveform below
    {
        const int zx = left + inner - 13;
        button(QStringLiteral("wzo%1").arg(index), zx, row, 3, QStringLiteral("-"), false, color, [this] { m_waveZoom = std::min(m_waveZoom + 1, 8); });
        put(zx + 4, row, QStringLiteral("%1s").arg(kWaveSeconds[m_waveZoom]).leftJustified(4), 231, -1, true);
        button(QStringLiteral("wzi%1").arg(index), zx + 9, row, 3, QStringLiteral("+"), false, color, [this] { m_waveZoom = std::max(m_waveZoom - 1, 0); });
    }
    ++row;
    // Time, BPM
    put(left, row, formatTime(position), playing ? color : 252, -1, true);
    put(left + 10, row, QStringLiteral("-%1").arg(formatTime(std::max(0.0, duration - position))), kDim);
    put(left + inner - 22, row, QStringLiteral("%1 BPM").arg(bpm > 0 ? QString::number(bpm, 'f', 1) : QStringLiteral("---.-")), 231, -1, true);
    put(left + inner - 8, row, QStringLiteral("%1%2%").arg(tempo >= 0 ? QStringLiteral("+") : QString()).arg(tempo, 0, 'f', 1), kDim);
    ++row;
    // Scrolling waveform (the playhead stays in the middle)
    const int extraRowsForWave = std::max(0, m_rows - 38);
    const int waveRows = std::clamp(6 + extraRowsForWave / 3, 6, 20);
    drawWaveform(index, left, row, inner, waveRows, color);
    row += waveRows;
    // Hot cue markers and progress bar
    const QVariantList cues = d->property("hotCues").toList();
    for (const QVariant& c : cues) {
        const QVariantMap cue = c.toMap();
        if (!cue.value(QStringLiteral("set")).toBool() || duration <= 0)
            continue;
        const int pos = std::clamp(static_cast<int>(cue.value(QStringLiteral("positionSec")).toDouble() / duration * (inner - 1)), 0, inner - 1);
        put(left + pos, row, QString(QChar(u'1' + cue.value(QStringLiteral("index")).toInt())), 16,
            xtermColor(cue.value(QStringLiteral("color")).toString(), 220), true);
    }
    ++row;
    const int filled = static_cast<int>(progress * inner);
    const bool loopSet = d->property("loopInSet").toBool();
    const double loopIn = d->property("loopInPosition").toDouble();
    const double loopOut = d->property("loopOutPosition").toDouble();
    for (int i = 0; i < inner; ++i) {
        const double at = duration > 0 ? (i + 0.5) / inner * duration : 0.0;
        const bool inLoop = loopSet && at >= loopIn && at <= loopOut;
        put(left + i, row, QString(QChar(i < filled ? 0x2588 : 0x2591)), inLoop ? 46 : (i < filled ? color : kLine));
    }
    const int barY = row;
    addHit(QStringLiteral("seek%1").arg(index), QRect(left, barY, inner, 1), [this, d, left, inner](int mx, int, Act act) {
        if (act == Act::Press || act == Act::Drag)
            d->setPosition(static_cast<float>(std::clamp((mx - left + 0.5) / inner, 0.0, 1.0)));
        (void)this;
    });
    ++row;
    // Turntable (right) with the state of the deck (left)
    const double barPhase = d->getBarPhase();
    const int beat = std::clamp(static_cast<int>(barPhase * 4.0), 0, 3);
    // Bigger terminal = bigger turntable (twice as wide as high in cells), taller pads and more air
    const int extraRows = std::max(0, m_rows - 38);
    const int kPlatterH = std::clamp(8 + extraRows / 3, 8, 20);
    const int kPlatterW = std::min(2 * kPlatterH, std::max(16, inner / 2));
    const int padH = 2 + std::min(2, extraRows / 8);
    const int platterX = left + inner - kPlatterW;
    const int infoW = inner - kPlatterW - 2;
    for (int i = 0; i < 4; ++i)
        put(left + i * 2, row, QString(QChar(playing && i == beat ? 0x25CF : 0x25CB)), playing && i == beat ? (i == 0 ? 196 : color) : kLine, -1, true);
    put(left + 9, row, QStringLiteral("BEAT"), kDim);
    // State lives on the buttons below (PLAY, SYNC, KEYLOCK, ...): no second set of lamps here.
    button(QStringLiteral("master%1").arg(index), left, row + 2, infoW, QStringLiteral("SYNC MASTER"), d->property("syncMaster").toBool(), 220,
           [d] { d->makeSyncMaster(); });
    button(QStringLiteral("style%1").arg(index), left, row + 4, infoW, m_platterStyle == 0 ? QStringLiteral("PLATTER: VINYL") : QStringLiteral("PLATTER: CDJ"),
           false, color, [this] { m_platterStyle = 1 - m_platterStyle; });
    drawPlatter(index, platterX, row, kPlatterW, kPlatterH, color, progress);
    addHit(QStringLiteral("platter%1").arg(index), QRect(platterX, row, kPlatterW, kPlatterH), [d, this, index](int, int, Act act) {
        // The turntable is also a jog: wheel = one beat, click = play / pause
        if (act == Act::WheelUp) d->beatJump(1);
        else if (act == Act::WheelDown) d->beatJump(-1);
        else if (act == Act::Press) togglePlay(index);
    });
    row += kPlatterH + 1;

    // Equal grid for every row of buttons: n columns, one blank between them, the remainder spread evenly
    const auto colX = [&](int n, int i) { return left + (inner + 1) * i / n; };
    const auto colW = [&](int n, int i) { return colX(n, i + 1) - colX(n, i) - 1; };
    const bool loopActive = d->property("loopActive").toBool();
    // Transport and loop buttons (the big ones of the controller), three per row
    button(QStringLiteral("play%1").arg(index), colX(3, 0), row, colW(3, 0), playing ? QStringLiteral("\u275A\u275A PAUSE") : QStringLiteral("\u25B6 PLAY"), playing, 46,
           [this, index] { togglePlay(index); });
    button(QStringLiteral("cue%1").arg(index), colX(3, 1), row, colW(3, 1), QStringLiteral("CUE"), false, color,
           [d] { d->cueButtonPress(); }, [d] { d->cueButtonRelease(); });
    button(QStringLiteral("sync%1").arg(index), colX(3, 2), row, colW(3, 2), QStringLiteral("SYNC"), d->property("syncEnabled").toBool(), 51,
           [d] { d->setSyncEnabled(!d->property("syncEnabled").toBool()); });
    ++row;
    button(QStringLiteral("key%1").arg(index), colX(3, 0), row, colW(3, 0), QStringLiteral("KEYLOCK"), d->property("keylock").toBool(), 220,
           [d] { d->setProperty("keylock", !d->property("keylock").toBool()); });
    button(QStringLiteral("slip%1").arg(index), colX(3, 1), row, colW(3, 1), QStringLiteral("SLIP"), d->property("slipActive").toBool(), 213,
           [d] { d->setSlip(!d->property("slipActive").toBool()); });
    button(QStringLiteral("quant%1").arg(index), colX(3, 2), row, colW(3, 2), QStringLiteral("QUANTIZE"), d->property("quantizeEnabled").toBool(), 120,
           [d] { d->setQuantizeEnabled(!d->property("quantizeEnabled").toBool()); });
    ++row;
    const int loopCols = inner >= 50 ? 6 : 3;
    const auto loopX = [&](int i) { return colX(loopCols, i % loopCols); };
    const auto loopW = [&](int i) { return colW(loopCols, i % loopCols); };
    const bool wide = loopCols == 6;
    button(QStringLiteral("lin%1").arg(index), loopX(0), row, loopW(0), QStringLiteral("LOOP IN"), false, 46, [d] { d->setLoopIn(); });
    button(QStringLiteral("lout%1").arg(index), loopX(1), row, loopW(1), QStringLiteral("LOOP OUT"), false, 46, [d] { d->setLoopOut(); });
    button(QStringLiteral("l4%1").arg(index), loopX(2), row, loopW(2), wide ? QStringLiteral("4 BEAT") : QStringLiteral("4 BEAT LOOP"), loopActive, 46, [d] { d->toggleLoop4Beats(); });
    if (!wide) ++row;
    button(QStringLiteral("lhalf%1").arg(index), loopX(3), row, loopW(3), QStringLiteral("LOOP \u00BD"), false, 46, [d] { d->halveLoopLength(); });
    button(QStringLiteral("ldbl%1").arg(index), loopX(4), row, loopW(4), QStringLiteral("LOOP \u00D72"), false, 46, [d] { d->doubleLoopLength(); });
    button(QStringLiteral("lexit%1").arg(index), loopX(5), row, loopW(5), loopActive ? QStringLiteral("EXIT") : QStringLiteral("RELOOP"), false, 46,
           [d, loopActive] { if (loopActive) d->deactivateLoop(); else d->reactivateLoop(); });
    row += 2;

    // Performance pads: five mode buttons, then two rows of four pads on the same grid
    static const char* kModeNames[] = {"HOT CUE", "LOOP", "JUMP", "SAMPLER"};
    for (int m = 0; m < 4; ++m)
        button(QStringLiteral("mode%1_%2").arg(index).arg(m), colX(5, m), row, colW(5, m), QLatin1String(kModeNames[m]),
               m_padMode[si] == m && !m_deleteMode[si], color, [this, si, m] { m_padMode[si] = m; m_deleteMode[si] = false; });
    button(QStringLiteral("del%1").arg(index), colX(5, 4), row, colW(5, 4), QStringLiteral("DELETE"),
           m_deleteMode[si], 196, [this, si] { m_deleteMode[si] = !m_deleteMode[si]; m_padMode[si] = HotCue; });
    ++row;
    for (int pad = 0; pad < 8; ++pad) {
        const int column = pad % 4;
        const int px = colX(4, column);
        const int pw = colW(4, column);
        const int py = row + (pad / 4) * padH;
        QString label;
        bool lit = false;
        int padColor = color;
        switch (m_padMode[si]) {
        case HotCue: {
            const QVariantMap cue = pad < cues.size() ? cues.at(pad).toMap() : QVariantMap{};
            lit = cue.value(QStringLiteral("set")).toBool();
            label = lit ? QStringLiteral("CUE %1").arg(pad + 1) : QStringLiteral("+");
            if (lit)
                padColor = xtermColor(cue.value(QStringLiteral("color")).toString(), color);
            if (m_deleteMode[si])
                padColor = 196;
            break;
        }
        case BeatLoop: {
            const double beats = kBeatLoops[pad];
            label = beats < 1 ? QStringLiteral("1/%1").arg(static_cast<int>(1.0 / beats)) : QString::number(static_cast<int>(beats));
            lit = loopActive && std::abs(d->property("loopLengthBeats").toDouble() - beats) < 1e-6;
            padColor = 46;
            break;
        }
        case BeatJump:
            label = QStringLiteral("%1%2").arg(kBeatJumps[pad] > 0 ? QStringLiteral("+") : QString()).arg(static_cast<int>(kBeatJumps[pad]));
            padColor = 51;
            break;
        case Sampler:
            label = QStringLiteral("S%1").arg(pad + 1);
            padColor = 213;
            break;
        }
        const int bg = lit ? padColor : kButton;
        fill(px, py, pw, padH, bg);
        put(px + 1, py, QString(QChar(u'1' + pad)), lit ? 16 : kDim, bg);
        const QString text = clipText(label, pw - 2);
        put(px + (pw - static_cast<int>(text.size())) / 2, py + padH / 2, text, lit ? 16 : 252, bg, true);
        addHit(QStringLiteral("pad%1_%2").arg(index).arg(pad), QRect(px, py, pw, padH), [this, index, pad](int, int, Act act) {
            if (act == Act::Press)
                padPress(index, pad);
            else if (act == Act::Release)
                padRelease(index, pad);
        });
    }
    row += 2 * padH;

    // Seek by beats
    const double jumps[4] = {-16, -4, 4, 16};
    const char* jumpLabels[4] = {"\u00AB 16", "\u2039 4", "4 \u203A", "16 \u00BB"};
    for (int i = 0; i < 4; ++i)
        button(QStringLiteral("jog%1_%2").arg(index).arg(i), colX(4, i), row, colW(4, i), QString::fromUtf8(jumpLabels[i]), false, color,
               [d, jump = jumps[i]] { d->beatJump(jump); });
    ++row;
    // Tempo: slider, then -, 0, + on the same grid as the buttons above
    put(left, row, QStringLiteral("TEMPO"), kDim);
    const int tempoX = left + 6;
    const int tempoW = inner - 6 - 20;
    slider(QStringLiteral("tempo%1").arg(index), tempoX, row, tempoW, (tempo / range + 1.0) / 2.0, color,
           [d, range](double v) { d->setProperty("tempoPercent", (v * 2.0 - 1.0) * range); }, 0.5, 0.01, true);
    const int tx = tempoX + tempoW + 1;
    button(QStringLiteral("tm%1").arg(index), tx, row, 4, QStringLiteral("-"), false, color,
           [d, tempo] { d->setProperty("tempoPercent", tempo - 0.1); });
    button(QStringLiteral("t0%1").arg(index), tx + 5, row, 4, QStringLiteral("0"), false, color,
           [d] { d->setProperty("tempoPercent", 0.0); });
    button(QStringLiteral("tp%1").arg(index), tx + 10, row, 4, QStringLiteral("+"), false, color,
           [d, tempo] { d->setProperty("tempoPercent", tempo + 0.1); });
    put(tx + 15, row, QStringLiteral("\u00B1%1%").arg(static_cast<int>(range)), kDim);
    ++row;
    // Load / eject
    button(QStringLiteral("load%1").arg(index), colX(2, 0), row, colW(2, 0), QStringLiteral("LOAD SELECTED"), false, color,
           [this, index] { loadSelectedTo(index); });
    button(QStringLiteral("eject%1").arg(index), colX(2, 1), row, colW(2, 1), QStringLiteral("EJECT"), false, 196,
           [d] { d->ejectTrack(); });
}

// Scrolling waveform: half-block characters give two rows of resolution per character row. The colour
// of a column is its sound (bass red, mids green, highs blue, as in the window), the playhead stays in
// the middle, beat lines and bars run through, hot cues and the loop are marked.
void TerminalUi::drawWaveform(int index, int x, int y, int w, int h, int color)
{
    DjEngine* d = deck(index);
    fill(x, y, w, h, 233);
    const int mid = x + w / 2;
    const auto finish = [&] {
        for (int row = 0; row < h; ++row) {
            Cell& cell = m_cells[static_cast<std::size_t>((y + row) * m_cols + mid)];
            if (cell.ch == U' ')
                cell.ch = U'\u2502';
            cell.fg = 231;
        }
    };
    const double windowSec = kWaveSeconds[m_waveZoom];
    const double duration = d ? d->property("trackDurationSec").toDouble() : 0.0;
    const bool has = d && d->property("hasTrack").toBool() && duration > 0.0;
    if (!has) {
        put(x + w / 2 - 8, y + h / 2, QStringLiteral("no waveform"), kDim, 233);
        finish();
        return;
    }
    const double position = d->getVisualPosition();
    // The columns sit on a fixed time grid (multiples of perColumn). The view moves by whole columns,
    // so a column always shows the same sound and nothing flickers while the track scrolls.
    const double perColumn = windowSec / w;
    const std::int64_t startColumn = static_cast<std::int64_t>(std::floor(position / perColumn)) - w / 2;
    const double startSec = static_cast<double>(startColumn) * perColumn;
    TrackData* track = d->getTrackData();

    // Beat grid lines behind the waveform
    if (track) {
        const auto grid = track->getBeatGridSnapshot();
        if (grid) {
            for (const auto& marker : *grid) {
                if (marker.positionSec < startSec || marker.positionSec > startSec + windowSec)
                    continue;
                const int col = static_cast<int>((marker.positionSec - startSec) / perColumn);
                if (col < 0 || col >= w)
                    continue;
                for (int row = 0; row < h; ++row)
                    put(x + col, y + row, QString(QChar(marker.isDownbeat ? 0x2503 : 0x2502)), marker.isDownbeat ? 244 : 238, 233);
                if (marker.isDownbeat)
                    put(x + col + 1, y, QString::number(marker.barNumber), 244, 233);
            }
        }
    }
    // Loop region
    const bool loopSet = d->property("loopInSet").toBool();
    if (loopSet) {
        const double loopIn = d->property("loopInPosition").toDouble();
        const double loopOut = d->property("loopOutPosition").toDouble();
        for (int col = 0; col < w; ++col) {
            const double t = startSec + (col + 0.5) * perColumn;
            if (t >= loopIn && t <= loopOut)
                for (int row = 0; row < h; ++row)
                    m_cells[static_cast<std::size_t>((y + row) * m_cols + x + col)].bg = d->property("loopActive").toBool() ? 22 : 235;
        }
    }
    // Waveform columns: the canonical line store (1200 lines per second) that the window also draws from
    const auto store = track ? track->getWaveformLineStoreSnapshot() : nullptr;
    if (!store || store->totalLineCount == 0 || !store->chunks) {
        put(x + w / 2 - 9, y + h / 2, QStringLiteral("waveform not ready"), kDim, 233);
        finish();
        return;
    }
    const double lps = std::max<std::uint32_t>(1, store->linesPerSecond);
    const auto lineAt = [&](std::int64_t i) -> const WaveformLine* {
        if (i < 0 || i >= static_cast<std::int64_t>(store->totalLineCount))
            return nullptr;
        const auto chunk = store->chunkAt(static_cast<std::uint32_t>(i / store->chunkSize));
        if (!chunk || !chunk->lines)
            return nullptr;
        const std::int64_t local = i - static_cast<std::int64_t>(chunk->firstLineIndex);
        if (local < 0 || local >= static_cast<std::int64_t>(chunk->lines->size()))
            return nullptr;
        const WaveformLine& line = (*chunk->lines)[static_cast<std::size_t>(local)];
        return (line.flags & waveform_line_flags::kAvailable) ? &line : nullptr;
    };
    const int halfRows = h * 2;
    struct Column { bool valid = false; double peak = 0, rms = 0, bass = 0, mid = 0, treble = 0; };
    std::vector<Column> columns(static_cast<std::size_t>(w));
    for (int col = 0; col < w; ++col) {
        const double t0 = startSec + col * perColumn;
        const double t1 = t0 + perColumn;
        if (t1 < 0.0 || t0 > duration)
            continue;
        // Every column covers exactly the same number of lines, sampled at fixed positions of the grid
        // (at most ~32 per column; a window can hold tens of thousands).
        const std::int64_t perColumnLines = std::max<std::int64_t>(1, std::llround(perColumn * lps));
        const std::int64_t stride = std::max<std::int64_t>(1, perColumnLines / 32);
        const std::int64_t i0 = ((startColumn + col) * perColumnLines / stride) * stride;
        const std::int64_t i1 = i0 + perColumnLines - 1;
        Column& c = columns[static_cast<std::size_t>(col)];
        int count = 0;
        for (std::int64_t i = i0; i <= i1; i += stride) {
            const WaveformLine* line = lineAt(i);
            if (!line)
                continue;
            c.peak = std::max(c.peak, std::max(std::abs(static_cast<double>(line->minimum)), std::abs(static_cast<double>(line->maximum))) / 32767.0);
            c.rms += line->rms / 255.0;
            c.bass += line->bass / 255.0;
            c.mid += line->mid / 255.0;
            c.treble += line->treble / 255.0;
            ++count;
        }
        if (count == 0)
            continue;
        c.rms /= count; c.bass /= count; c.mid /= count; c.treble /= count;
        c.valid = true;
    }
    // Colour: a smooth mix of three clear colours (bass orange, mids green, highs blue) by the share of
    // each band, smoothed over the neighbouring columns so it never flickers from column to column.
    const double anchors[3][3] = {{1.00, 0.38, 0.12}, {0.25, 0.92, 0.35}, {0.25, 0.55, 1.00}};
    const auto cube = [](double r, double g, double b, double brightness) {
        const auto q = [&](double v) { return std::clamp(static_cast<int>(std::lround(std::clamp(v * brightness, 0.0, 1.0) * 5.0)), 0, 5); };
        return 16 + 36 * q(r) + 6 * q(g) + q(b);
    };
    for (int col = 0; col < w; ++col) {
        const Column& c = columns[static_cast<std::size_t>(col)];
        if (!c.valid)
            continue;
        double bass = 0, mid = 0, treble = 0, weight = 0;
        for (int k = -2; k <= 2; ++k) {
            const int n = col + k;
            if (n < 0 || n >= w || !columns[static_cast<std::size_t>(n)].valid)
                continue;
            const Column& o = columns[static_cast<std::size_t>(n)];
            const double wt = k == 0 ? 3.0 : (std::abs(k) == 1 ? 2.0 : 1.0);
            const double sum = std::max(o.bass + o.mid + o.treble, 1e-6);
            bass += wt * o.bass / sum; mid += wt * o.mid / sum; treble += wt * o.treble / sum;
            weight += wt;
        }
        double r = color == kDeckColor[0] ? 1.0 : 0.5, g = 0.5, b = color == kDeckColor[0] ? 0.2 : 1.0;   // no spectrum: deck colour
        if (weight > 0 && bass + mid + treble > 1e-6) {
            // Sharpen: the dominant band decides the colour, so kicks, vocals and hats read as clear colours
            bass = bass * bass; mid = mid * mid; treble = treble * treble;
            const double total = bass + mid + treble;
            bass /= total; mid /= total; treble /= total;
            r = bass * anchors[0][0] + mid * anchors[1][0] + treble * anchors[2][0];
            g = bass * anchors[0][1] + mid * anchors[1][1] + treble * anchors[2][1];
            b = bass * anchors[0][2] + mid * anchors[1][2] + treble * anchors[2][2];
            const double top = std::max({r, g, b, 1e-6});
            r /= top; g /= top; b /= top;                      // keep it vivid
        }
        const int fg = cube(r, g, b, 1.0);
        const int fgDim = cube(r, g, b, 0.5);
        const int n = std::clamp(static_cast<int>(std::lround(std::pow(std::clamp(c.peak, 0.0, 1.0), 0.8) * halfRows / 2.0)), c.peak > 0.01 ? 1 : 0, halfRows / 2);
        const int core = std::clamp(static_cast<int>(std::lround(std::pow(std::clamp(c.rms * 1.6, 0.0, 1.0), 0.8) * halfRows / 2.0)), 0, halfRows / 2);
        const int lo = halfRows / 2 - n;
        const int hi = halfRows / 2 + n;       // [lo, hi) are filled half rows
        for (int row = 0; row < h; ++row) {
            const bool upper = 2 * row >= lo && 2 * row < hi;
            const bool lower = 2 * row + 1 >= lo && 2 * row + 1 < hi;
            if (!upper && !lower)
                continue;
            Cell& cell = m_cells[static_cast<std::size_t>((y + row) * m_cols + x + col)];
            cell.ch = upper && lower ? U'\u2588' : upper ? U'\u2580' : U'\u2584';
            const auto inCore = [&](int half) { return half >= halfRows / 2 - core && half < halfRows / 2 + core; };
            const bool bright = (!upper || inCore(2 * row)) && (!lower || inCore(2 * row + 1));
            cell.fg = static_cast<std::int16_t>(bright ? fg : fgDim);
        }
    }
    // Hot cues on the top row, as numbers on the colour of the cue
    const QVariantList cues = d->property("hotCues").toList();
    for (const QVariant& c : cues) {
        const QVariantMap cue = c.toMap();
        if (!cue.value(QStringLiteral("set")).toBool())
            continue;
        const double at = cue.value(QStringLiteral("positionSec")).toDouble();
        const int col = static_cast<int>((at - startSec) / perColumn);
        if (col >= 0 && col < w)
            put(x + col, y + h - 1, QString(QChar(u'1' + cue.value(QStringLiteral("index")).toInt())), 16,
                xtermColor(cue.value(QStringLiteral("color")).toString(), 220), true);
    }
    finish();
    // Click or drag jumps; the wheel zooms
    addHit(QStringLiteral("wave%1").arg(index), QRect(x, y, w, h), [this, d, x, w, startSec, perColumn, duration](int mx, int, Act act) {
        if (act == Act::Press || act == Act::Drag) {
            const double t = std::clamp(startSec + (mx - x + 0.5) * perColumn, 0.0, duration);
            d->setPosition(static_cast<float>(t / duration));
            (void)w;
        } else if (act == Act::WheelUp) {
            m_waveZoom = std::max(m_waveZoom - 1, 0);
        } else if (act == Act::WheelDown) {
            m_waveZoom = std::min(m_waveZoom + 1, 8);
        }
    });
}

// A turntable drawn with Braille dots (2 x 4 dots per character cell, so a 16 x 8 cell platter is 32 x 32 dots).
// Vinyl: grooves, coloured label, a stripe that turns. CDJ: ring with the playing position and a turning marker.
void TerminalUi::drawPlatter(int index, int x, int y, int w, int h, int color, double progress)
{
    DjEngine* d = deck(index);
    const std::size_t si = static_cast<std::size_t>(index);
    std::vector<unsigned char> bits(static_cast<std::size_t>(w * h), 0);
    std::vector<int> colors(static_cast<std::size_t>(w * h), kLine);
    const int dotsW = w * 2;
    const int dotsH = h * 4;
    const double cx = dotsW / 2.0 - 0.5;
    const double cy = dotsH / 2.0 - 0.5;
    const double radius = std::min(dotsW, dotsH) / 2.0 - 0.5;
    static const unsigned char kBit[2][4] = {{0x01, 0x02, 0x04, 0x40}, {0x08, 0x10, 0x20, 0x80}};
    const auto dot = [&](double px, double py, int dotColor) {
        const int ix = static_cast<int>(std::lround(px));
        const int iy = static_cast<int>(std::lround(py));
        if (ix < 0 || iy < 0 || ix >= dotsW || iy >= dotsH)
            return;
        const std::size_t cell = static_cast<std::size_t>((iy / 4) * w + ix / 2);
        bits[cell] |= kBit[ix % 2][iy % 4];
        colors[cell] = dotColor;
    };
    const auto ring = [&](double r, int ringColor, double fromAngle = 0.0, double toAngle = 2.0 * M_PI, int every = 1) {
        const int steps = std::max(8, static_cast<int>(r * 2.0 * M_PI * 2.0));
        for (int i = 0; i < steps; ++i) {
            if (every > 1 && (i / 3) % every != 0)
                continue;
            const double a = fromAngle + (toAngle - fromAngle) * i / steps;
            dot(cx + std::sin(a) * r, cy - std::cos(a) * r, ringColor);
        }
    };
    const auto disc = [&](double r, int discColor) {
        for (int py = 0; py < dotsH; ++py)
            for (int px = 0; px < dotsW; ++px)
                if (std::hypot(px - cx, py - cy) <= r)
                    dot(px, py, discColor);
    };
    const auto spoke = [&](double angle, double from, double to, int spokeColor) {
        for (double r = from; r <= to; r += 0.5)
            dot(cx + std::sin(angle) * r, cy - std::cos(angle) * r, spokeColor);
    };

    const double angle = m_angle[si];
    if (m_platterStyle == 0) {
        ring(radius, 250);
        ring(radius - 1.0, 245);
        for (double r = radius - 4.0; r > radius * 0.42; r -= 2.5)
            ring(r, 238, 0.0, 2.0 * M_PI, 3);
        disc(radius * 0.36, color);
        ring(radius * 0.36, 231);
        spoke(angle, radius * 0.40, radius - 2.0, 252);           // the stripe that shows the rotation
        spoke(angle + M_PI, radius * 0.40, radius - 2.0, 240);
        spoke(angle, 0.0, radius * 0.30, 16);                     // dark marker on the label
        dot(cx, cy, 231);
    } else {
        ring(radius, color);
        ring(radius - 1.0, color);
        ring(radius - 3.0, kLine);
        const double end = 2.0 * M_PI * std::clamp(progress, 0.0, 1.0);
        if (end > 0.0) {
            ring(radius - 3.0, 231, 0.0, end);
            ring(radius - 2.0, 231, 0.0, end);
        }
        for (double r = radius * 0.62; r > radius * 0.22; r -= 3.0)
            ring(r, 238);
        spoke(angle, radius * 0.22, radius * 0.60, color);          // marker that turns
        for (int dx = -1; dx <= 1; ++dx)
            for (int dy = -1; dy <= 1; ++dy)
                dot(cx + std::sin(angle) * radius * 0.60 + dx, cy - std::cos(angle) * radius * 0.60 + dy, 231);
        dot(cx, cy, 231);
    }
    (void)d;
    for (int row = 0; row < h; ++row)
        for (int col = 0; col < w; ++col) {
            const std::size_t cell = static_cast<std::size_t>(row * w + col);
            if (bits[cell] == 0)
                continue;
            put(x + col, y + row, QString(QChar(static_cast<char16_t>(0x2800 + bits[cell]))), colors[cell]);
        }
}

void TerminalUi::drawMixer(int x, int w, int top)
{
    const int left = x + 1;
    panelTitle(x, top, w, QStringLiteral("MIXER"), 252);
    // The deck columns (deck 1 left, deck 2 right) of the channel strips.
    const int barW = std::clamp((w - 7) / 2, 9, 18);
    const int col1 = left + 4;
    const int col2 = col1 + barW + 1;
    put(col1, top + 1, QStringLiteral("DECK 1"), kDeckColor[0], -1, true);
    put(col2, top + 1, QStringLiteral("DECK 2"), kDeckColor[1], -1, true);
    struct Row { const char* label; const char* suffix; double reset; bool centered; };
    const Row rows[] = {{"TRIM", "gain", 0.5, true}, {"HI", "eqHigh", 0.5, true}, {"MID", "eqMid", 0.5, true},
                        {"LOW", "eqLow", 0.5, true}, {"FILT", "filter", 0.5, true}, {"FADE", "vol", 1.0, false}};
    const int rowStep = m_rows >= 48 ? 2 : 1;
    int row = top + 2;
    for (const Row& r : rows) {
        put(left, row, QLatin1String(r.label), kDim);
        for (int index = 0; index < 2; ++index) {
            const QString id = channel(index) + QLatin1Char('_') + QLatin1String(r.suffix);
            slider(QStringLiteral("mx_%1").arg(id), index == 0 ? col1 : col2, row, barW, param(id), kDeckColor[index],
                   [this, id](double v) { setParam(id, v); }, r.reset, 0.04, r.centered);
        }
        row += rowStep;
    }
    // Headphone cue buttons and channel meters
    put(left, row, QStringLiteral("PFL"), kDim);
    for (int index = 0; index < 2; ++index) {
        const bool on = deck(index) && deck(index)->property("cueEnabled").toBool();
        button(QStringLiteral("pfl%1").arg(index), index == 0 ? col1 : col2, row, barW, QStringLiteral("HEADPHONE"), on, 220,
               [this, index] { if (m_services.mixer) m_services.mixer->toggleCue(channel(index)); });
    }
    ++row;
    put(left, row, QStringLiteral("VU"), kDim);
    for (int index = 0; index < 2; ++index) {
        const double level = deck(index) ? std::max(deck(index)->property("vuLevelL").toDouble(), deck(index)->property("vuLevelR").toDouble()) : 0.0;
        drawMeter(index == 0 ? col1 : col2, row, barW, level);
    }
    row += 2;

    put(left, row, QStringLiteral("CROSSFADER"), kDim);
    ++row;
    put(left, row, QStringLiteral("1"), kDeckColor[0], -1, true);
    slider(QStringLiteral("crossfader"), left + 2, row, w - 6, param(QStringLiteral("crossfader")), 252,
           [this](double v) { setParam(QStringLiteral("crossfader"), v); }, 0.5, 0.05, true);
    put(left + w - 3, row, QStringLiteral("2"), kDeckColor[1], -1, true);
    row += 2;
    const struct { const char* label; const char* id; double reset; } master[] = {
        {"MASTER", "master_level", 0.8}, {"HP MIX", "headphone_mix", 0.5}, {"HP VOL", "headphone_level", 0.5}};
    for (const auto& m : master) {
        put(left, row, QLatin1String(m.label), kDim);
        const QString id = QLatin1String(m.id);
        slider(QStringLiteral("m_%1").arg(id), left + 7, row, w - 10, param(id), 252, [this, id](double v) { setParam(id, v); }, m.reset);
        ++row;
    }
    ++row;
    // Beat FX: pick an effect, route it, switch it on, choose the beat length and the amount.
    hline(x, row, w);
    put(left, row, QStringLiteral(" BEAT FX "), 213, -1, true);
    ++row;
    FxManager* fx = m_services.fx;
    if (!fx) {
        put(left, row, QStringLiteral("not available"), kDim);
        return;
    }
    const QString current = fx->property("effectType1").toString();
    if (kFxNames.contains(current))
        m_fxIndex = static_cast<int>(kFxNames.indexOf(current));
    const int fxCount = static_cast<int>(kFxNames.size());
    const auto pickFx = [this, fx, fxCount](int step) {
        m_fxIndex = (m_fxIndex + fxCount + step) % fxCount;
        fx->setEffectType(1, kFxNames.at(m_fxIndex));
    };
    button(QStringLiteral("fxprev"), left, row, 3, QStringLiteral("\u25C0"), false, 213, [pickFx] { pickFx(-1); });
    put(left + 4, row, clipText(current.isEmpty() || current == QLatin1String("---") ? kFxNames.at(m_fxIndex) : current, w - 12), 231, -1, true);
    button(QStringLiteral("fxnext"), left + w - 8, row, 3, QStringLiteral("\u25B6"), false, 213, [pickFx] { pickFx(1); });
    ++row;
    const bool on = fx->property("enabled1").toBool();
    const bool onMaster = fx->property("masterFxUnit").toInt() == 1;
    const bool fx1 = fx->property("deck1A").toBool();
    const bool fx2 = fx->property("deck1B").toBool();
    const auto routed = [onMaster, fx1, fx2] { return onMaster || fx1 || fx2; };
    // The effect only sounds when it is on AND sits on something: switching it on without a route puts it on the whole mix.
    button(QStringLiteral("fxon"), left, row, 8, on ? QStringLiteral("FX ON") : QStringLiteral("FX OFF"), on, 213,
           [this, fx, on, routed] {
               if (!on && !routed()) fx->setMasterAssignment(1, true);
               if (!on && (fx->property("effectType1").toString().isEmpty() || fx->property("effectType1").toString() == QLatin1String("---")))
                   fx->setEffectType(1, kFxNames.at(m_fxIndex));
               fx->setUnitEnabled(1, !on);
           });
    button(QStringLiteral("fxmaster"), left + 9, row, 8, QStringLiteral("MASTER"), onMaster, 220,
           [fx, onMaster] { fx->setMasterAssignment(1, !onMaster); });
    button(QStringLiteral("fxd1"), left + 18, row, 4, QStringLiteral("D1"), fx1, kDeckColor[0], [fx, fx1] { fx->setDeckAssignment(1, 1, !fx1); });
    button(QStringLiteral("fxd2"), left + 23, row, 4, QStringLiteral("D2"), fx2, kDeckColor[1], [fx, fx2] { fx->setDeckAssignment(1, 2, !fx2); });
    ++row;
    // Beat length of the timed effects
    const QVariantList divisions = fx->beatDivisionOptions(fx->property("effectType1").toString());
    if (!divisions.isEmpty()) {
        const float currentDiv = fx->property("beatDiv1").toFloat();
        std::vector<int> picks;
        for (int i = 0; i < divisions.size(); ++i) {
            const float v = divisions.at(i).toMap().value(QStringLiteral("value")).toFloat();
            if (v > 0 && (v == 0.125f || v == 0.25f || v == 0.5f || v == 1.f || v == 2.f || v == 4.f))
                picks.push_back(i);
        }
        const int n = static_cast<int>(picks.size());
        for (int i = 0; i < n; ++i) {
            const QVariantMap option = divisions.at(picks[static_cast<std::size_t>(i)]).toMap();
            const float v = option.value(QStringLiteral("value")).toFloat();
            const int bx = left + (w - 2) * i / n;
            const int bw = (w - 2) * (i + 1) / n - (w - 2) * i / n - 1;
            button(QStringLiteral("fxdiv%1").arg(i), bx, row, bw, option.value(QStringLiteral("label")).toString(), std::abs(currentDiv - v) < 1e-4f, 213,
                   [fx, v] { fx->setSyncEnabled(1, true); fx->setBeatDivision(1, v); });
        }
        ++row;
    }
    put(left, row, QStringLiteral("LEVEL"), kDim);
    slider(QStringLiteral("fxlevel"), left + 7, row, w - 10, fx->property("wetDry1").toDouble(), 213,
           [fx](double v) { fx->setWetDry(1, static_cast<float>(v)); }, 0.5);
}

void TerminalUi::drawLibrary()
{
    const int w = m_cols;
    panelTitle(0, 2, w, QStringLiteral("LIBRARY"), 252);
    // Search and load buttons
    put(1, 3, QStringLiteral("Search:"), kDim);
    const QString shown = m_search.isEmpty() ? QStringLiteral("type to search by title, artist, key ...") : m_search;
    put(9, 3, clipText(shown, 50), m_search.isEmpty() ? kDim : 231, kPanel);
    fill(9 + static_cast<int>(std::min<qsizetype>(shown.size(), 50)), 3, std::max(0, 50 - static_cast<int>(shown.size())), 1, kPanel);
    put(9 + (m_search.isEmpty() ? 0 : static_cast<int>(m_search.size())), 3, QStringLiteral("\u2581"), 231, kPanel);
    button(QStringLiteral("searchclear"), 61, 3, 9, QStringLiteral("CLEAR"), false, 252, [this] { m_search.clear(); applySearch(); });
    const int count = m_services.library ? m_services.library->rowCount() : 0;
    put(w - 24, 3, QStringLiteral("%1 tracks").arg(count), kDim);
    // Column headers (click to sort)
    struct Col { const char* title; const char* field; int x; int w; };
    const Col cols[] = {{"TITLE", "title", 4, std::max(20, w - 4 - 28 - 30 - 20)}, {"ARTIST", "artist", 0, 28}, {"BPM", "bpm", 0, 7}, {"KEY", "key", 0, 6}, {"TIME", "", 0, 6}};
    int cx = 4;
    int xs[5];
    for (int i = 0; i < 5; ++i) {
        xs[i] = cx;
        cx += cols[i].w + 1;
    }
    const QString sortField = m_services.library ? m_services.library->property("sortField").toString() : QString();
    fill(0, 5, w, 1, 234);
    for (int i = 0; i < 5; ++i) {
        const bool sorted = QLatin1String(cols[i].field) == sortField && cols[i].field[0] != '\0';
        const QString title = QLatin1String(cols[i].title) + (sorted ? (m_services.library->property("sortAscending").toBool() ? QStringLiteral(" \u25B2") : QStringLiteral(" \u25BC")) : QString());
        put(xs[i], 5, title, sorted ? 231 : kDim, 234, sorted);
        if (cols[i].field[0] != '\0') {
            const QString field = QLatin1String(cols[i].field);
            addHit(QStringLiteral("sort_%1").arg(field), QRect(xs[i], 5, cols[i].w, 1), [this, field](int, int, Act act) {
                if (act == Act::Press && m_services.library)
                    m_services.library->toggleSort(field);
            });
        }
    }
    // Rows
    const int listTop = 6;
    m_visibleRows = std::max(3, m_rows - listTop - 5);
    if (m_cursor >= count)
        m_cursor = std::max(0, count - 1);
    if (m_cursor < m_top)
        m_top = m_cursor;
    if (m_cursor >= m_top + m_visibleRows)
        m_top = m_cursor - m_visibleRows + 1;
    for (int i = 0; i < m_visibleRows; ++i) {
        const int rowIndex = m_top + i;
        if (rowIndex >= count || !m_services.library)
            break;
        const QVariantMap track = m_services.library->trackDetailsAtRow(rowIndex);
        const bool selected = rowIndex == m_cursor;
        const int bg = selected ? 24 : (i % 2 ? 235 : -1);
        fill(0, listTop + i, w, 1, bg);
        put(1, listTop + i, selected ? QStringLiteral("\u25B6") : QStringLiteral(" "), 231, bg, true);
        const double bpm = track.value(QStringLiteral("bpm")).toDouble();
        const int dur = static_cast<int>(track.value(QStringLiteral("durationSec")).toDouble());
        const int fg = selected ? 231 : 252;
        put(xs[0], listTop + i, clipText(track.value(QStringLiteral("title")).toString(), cols[0].w), fg, bg, selected);
        put(xs[1], listTop + i, clipText(track.value(QStringLiteral("artist")).toString(), cols[1].w), selected ? 231 : kDim, bg);
        put(xs[2], listTop + i, bpm > 0 ? QString::number(bpm, 'f', 1) : QStringLiteral("-"), fg, bg);
        put(xs[3], listTop + i, track.value(QStringLiteral("key")).toString(), fg, bg);
        put(xs[4], listTop + i, QStringLiteral("%1:%2").arg(dur / 60).arg(dur % 60, 2, 10, QLatin1Char('0')), kDim, bg);
        addHit(QStringLiteral("row%1").arg(rowIndex), QRect(0, listTop + i, w, 1), [this, rowIndex](int, int, Act act) {
            if (act == Act::Press) {
                if (m_cursor == rowIndex)
                    loadSelectedTo(m_loadTarget);       // second click on the row = load
                m_cursor = rowIndex;
            }
        });
    }
    if (count == 0)
        put(4, listTop + 1, m_search.isEmpty() ? QStringLiteral("The library is empty. Add music in the normal BrockDJ window or the music folder setting.")
                                               : QStringLiteral("No track matches."), kDim);
    // Wheel scrolls the list
    addHit(QStringLiteral("list"), QRect(0, listTop, w, m_visibleRows), [this](int, int, Act act) {
        if (act == Act::WheelUp) moveCursor(-3);
        else if (act == Act::WheelDown) moveCursor(3);
    });
    // Load bar
    const int barY = m_rows - 4;
    hline(0, barY - 1, w);
    put(1, barY, QStringLiteral("LOAD SELECTED INTO"), kDim);
    for (int i = 0; i < 2; ++i)
        button(QStringLiteral("libload%1").arg(i), 21 + i * 14, barY, 13, QStringLiteral("DECK %1").arg(i + 1), m_loadTarget == i, kDeckColor[i],
               [this, i] { m_loadTarget = i; loadSelectedTo(i); });
}

void TerminalUi::drawSettings()
{
    panelTitle(0, 2, m_cols, QStringLiteral("SETTINGS"), 252);
    struct Line { QString label; QString value; };
    const bool quant = deck(0) && deck(0)->property("quantizeEnabled").toBool();
    const double range = deck(0) ? deck(0)->property("tempoRangePercent").toDouble() : 8.0;
    const QList<Line> lines = {
        {QStringLiteral("Audio driver"), m_audioTypes.value(m_typeIndex, QStringLiteral("-"))},
        {QStringLiteral("Output device"), m_audioDevices.value(m_deviceIndex, QStringLiteral("-"))},
        {QStringLiteral("Sample rate"), QStringLiteral("%1 Hz").arg(kRates[m_rateIndex])},
        {QStringLiteral("Buffer size"), QStringLiteral("%1 samples").arg(kBuffers[m_bufferIndex])},
        {QStringLiteral("Apply audio settings"), m_audioDirty ? QStringLiteral("(changed - click to apply)") : QStringLiteral("(nothing changed)")},
        {QStringLiteral("Tempo range (both decks)"), QStringLiteral("\u00B1%1%").arg(range, 0, 'f', 0)},
        {QStringLiteral("Quantize (both decks)"), quant ? QStringLiteral("on") : QStringLiteral("off")},
        {QStringLiteral("Quit BrockDJ"), QString()}};
    int row = 4;
    for (int i = 0; i < lines.size(); ++i, row += 2) {
        const bool selected = m_settingsRow == i;
        put(2, row, selected ? QStringLiteral("\u25B6") : QStringLiteral(" "), 231, -1, true);
        put(4, row, lines.at(i).label, selected ? 231 : 252, -1, selected);
        const bool action = i == 4 || i == 7;
        if (!action) {
            button(QStringLiteral("setl%1").arg(i), 34, row, 3, QStringLiteral("\u25C0"), false, 252, [this, i] { m_settingsRow = i; changeSetting(i, -1); });
            put(39, row, clipText(lines.at(i).value, 50), 231);
            button(QStringLiteral("setr%1").arg(i), 92, row, 3, QStringLiteral("\u25B6"), false, 252, [this, i] { m_settingsRow = i; changeSetting(i, 1); });
        } else {
            button(QStringLiteral("seta%1").arg(i), 34, row, 16, i == 4 ? QStringLiteral("APPLY") : QStringLiteral("QUIT"), m_audioDirty && i == 4, i == 7 ? 196 : 46,
                   [this, i] { m_settingsRow = i; changeSetting(i, 1); });
            put(52, row, lines.at(i).value, kDim);
        }
    }
    put(4, row + 1, QStringLiteral("More settings (library folders, controllers, analysis) are in the normal BrockDJ window."), kDim);
}

void TerminalUi::drawHelp()
{
    panelTitle(0, 2, m_cols, QStringLiteral("HELP"), 252);
    const QStringList lines = {
        QStringLiteral("MOUSE   click = press   drag = bars and seek   wheel = change a bar   right click = reset a bar"),
        QStringLiteral(""),
        QStringLiteral("KEYS (decks)"),
        QStringLiteral("  Tab        select the other deck        Space   play / pause the selected deck"),
        QStringLiteral("  c          cue                          s       sync          k   key lock"),
        QStringLiteral("  l          4 beat loop                  m       next pad mode (hot cue, loop, jump, sampler)"),
        QStringLiteral("  1 - 8      performance pads of the selected deck"),
        QStringLiteral("  Left/Right jump 4 beats                 Up/Down tempo +/- 0.1 %"),
        QStringLiteral("  < / >      crossfader left / right      - / +   master level"),
        QStringLiteral(""),
        QStringLiteral("TABS     F1 decks   F2 library   F3 settings   F4 help   (or click the tab buttons at the top)"),
        QStringLiteral("LIBRARY  type = search   Up/Down/PageUp/PageDown = move   Left/Right = pick deck   Enter = load   Esc = back to the decks"),
        QStringLiteral(""),
        QStringLiteral("CONTROLLER  a connected DJ controller works as usual (play, cue, pads, mixer, ...). Its select wheel moves the"),
        QStringLiteral("            library cursor, its load buttons load the selected track."),
        QStringLiteral(""),
        QStringLiteral("QUIT     Ctrl-C or the QUIT button. The terminal is restored on exit (type 'reset' if it ever stays odd).")};
    for (int i = 0; i < lines.size(); ++i)
        put(2, 4 + i, lines.at(i), i == 0 || lines.at(i).startsWith(QLatin1String("KEYS")) ? 231 : 252);
}

void TerminalUi::drawFooter()
{
    const int y = m_rows - 1;
    fill(0, y, m_cols, 1, 234);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now < m_noticeUntil)
        put(1, y, clipText(m_notice, m_cols - 2), 220, 234, true);
    else
        put(1, y, QStringLiteral("F1 decks  F2 library  F3 settings  F4 help   Tab deck   Space play   Ctrl-C quit"), kDim, 234);
}

// ───────────────────────────── output ─────────────────────────────

void TerminalUi::flush()
{
    QStringList rows;
    rows.reserve(m_rows);
    std::vector<QString> ansi(static_cast<std::size_t>(m_rows));
    for (int y = 0; y < m_rows; ++y) {
        QString line;
        int fg = -2, bg = -2;
        bool bold = false;
        for (int x = 0; x < m_cols; ++x) {
            const Cell& cell = m_cells[static_cast<std::size_t>(y * m_cols + x)];
            if (cell.fg != fg || cell.bg != bg || cell.bold != bold) {
                fg = cell.fg;
                bg = cell.bg;
                bold = cell.bold;
                line += QStringLiteral("\x1b[0%1%2%3m")
                            .arg(bold ? QStringLiteral(";1") : QString())
                            .arg(fg >= 0 ? QStringLiteral(";38;5;%1").arg(fg) : QString())
                            .arg(bg >= 0 ? QStringLiteral(";48;5;%1").arg(bg) : QString());
            }
            line += QChar(static_cast<char16_t>(cell.ch));
        }
        ansi[static_cast<std::size_t>(y)] = line;
    }
    if (!m_interactive || m_ttyFd < 0)
        return;
#if defined(Q_OS_UNIX)
    QByteArray out;
    if (m_previousRows.size() != static_cast<std::size_t>(m_rows) || m_previousCols != m_cols) {
        m_previousCols = m_cols;
        m_previousRows.assign(static_cast<std::size_t>(m_rows), QString());
        out += "\x1b[0m\x1b[2J";
    }
    for (int y = 0; y < m_rows; ++y) {
        if (ansi[static_cast<std::size_t>(y)] == m_previousRows[static_cast<std::size_t>(y)])
            continue;
        m_previousRows[static_cast<std::size_t>(y)] = ansi[static_cast<std::size_t>(y)];
        out += QStringLiteral("\x1b[%1;1H").arg(y + 1).toUtf8();
        out += ansi[static_cast<std::size_t>(y)].toUtf8();
    }
    out += "\x1b[0m";
    std::size_t sent = 0;
    while (sent < static_cast<std::size_t>(out.size())) {
        const auto n = ::write(m_ttyFd, out.constData() + sent, static_cast<std::size_t>(out.size()) - sent);
        if (n <= 0)
            break;
        sent += static_cast<std::size_t>(n);
    }
#endif
}

QStringList TerminalUi::frameText() const
{
    QStringList lines;
    for (int y = 0; y < m_rows; ++y) {
        QString line;
        for (int x = 0; x < m_cols; ++x)
            line += QChar(static_cast<char16_t>(m_cells[static_cast<std::size_t>(y * m_cols + x)].ch));
        lines << line;
    }
    return lines;
}

QPoint TerminalUi::find(const QString& text) const
{
    const QStringList lines = frameText();
    for (int y = 0; y < lines.size(); ++y) {
        const int x = static_cast<int>(lines.at(y).indexOf(text));
        if (x >= 0)
            return {x, y};
    }
    return {-1, -1};
}

void TerminalUi::clickAt(int column, int row, int button)
{
    onMouse(button, column, row, true, false);
    onMouse(button, column, row, false, false);
}

void TerminalUi::tick()
{
    // Turntables turn with the song: the angle is a function of the playhead (33 1/3 rpm = one turn per
    // 1.8 s of music). So it stands still when paused, follows tempo, seeks, jumps and scratches, and
    // turns backwards in reverse - it can never drift from the music.
    for (int i = 0; i < 2; ++i) {
        DjEngine* d = deck(i);
        if (!d || !d->property("hasTrack").toBool())
            continue;
        const double turns = d->getVisualPosition() * (100.0 / 180.0);
        m_angle[static_cast<std::size_t>(i)] = (turns - std::floor(turns)) * 2.0 * M_PI;
    }
    renderFrame();
    // Developer aid: BROCKDJ_TUI_DUMP=<file> keeps a plain-text copy of the screen
    static const QByteArray dumpPath = qgetenv("BROCKDJ_TUI_DUMP");
    if (!dumpPath.isEmpty() && ++m_dumpCounter % 10 == 0) {
        QFile file(QString::fromLocal8Bit(dumpPath));
        if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
            file.write(frameString().toUtf8());
    }
}

// ───────────────────────────── input ─────────────────────────────

void TerminalUi::feedInput(const QByteArray& bytes)
{
    m_buffer += bytes;
    parseInput();
    renderFrame();
}

void TerminalUi::parseInput()
{
    int i = 0;
    const auto size = static_cast<int>(m_buffer.size());
    while (i < size) {
        const auto c = static_cast<unsigned char>(m_buffer.at(i));
        if (c == 0x1b) {
            if (i + 1 >= size) {
                // A lone ESC at the end of what the terminal sent is the Esc key: terminals
                // deliver an escape sequence in one piece.
                onKey({KEsc, {}});
                ++i;
                break;
            }
            const char next = m_buffer.at(i + 1);
            if (next == '[') {
                int j = i + 2;
                while (j < size && !(static_cast<unsigned char>(m_buffer.at(j)) >= 0x40 && static_cast<unsigned char>(m_buffer.at(j)) <= 0x7E))
                    ++j;
                if (j >= size)
                    break;                       // incomplete sequence: wait for more bytes
                const QByteArray params = m_buffer.mid(i + 2, j - i - 2);
                const char final = m_buffer.at(j);
                if (!params.isEmpty() && params.at(0) == '<' && (final == 'M' || final == 'm')) {
                    const QList<QByteArray> parts = params.mid(1).split(';');
                    if (parts.size() == 3) {
                        const int b = parts[0].toInt();
                        onMouse(b, parts[1].toInt() - 1, parts[2].toInt() - 1, final == 'M', (b & 32) != 0);
                    }
                } else if (final == 'A') onKey({KUp, {}});
                else if (final == 'B') onKey({KDown, {}});
                else if (final == 'C') onKey({KRight, {}});
                else if (final == 'D') onKey({KLeft, {}});
                else if (final == 'H') onKey({KHome, {}});
                else if (final == 'F') onKey({KEnd, {}});
                else if (final == '~') {
                    const int n = params.split(';').value(0).toInt();
                    if (n == 5) onKey({KPageUp, {}});
                    else if (n == 6) onKey({KPageDown, {}});
                    else if (n == 3) onKey({KDelete, {}});
                    else if (n == 1 || n == 7) onKey({KHome, {}});
                    else if (n == 4 || n == 8) onKey({KEnd, {}});
                }
                i = j + 1;
                continue;
            }
            if (next == 'O' && i + 2 < size) {
                const char f = m_buffer.at(i + 2);
                if (f >= 'P' && f <= 'S')
                    onKey({KF1 + (f - 'P'), {}});
                i += 3;
                continue;
            }
            if (next == 'O')
                break;
            onKey({KEsc, {}});
            ++i;
            continue;
        }
        ++i;
        if (c == '\r' || c == '\n') onKey({KEnter, {}});
        else if (c == '\t') onKey({KTab, {}});
        else if (c == 0x7f || c == 0x08) onKey({KBackspace, {}});
        else if (c == 3) onKey({KCtrlC, {}});
        else if (c == 12) onKey({KCtrlL, {}});
        else if (c >= 0x20 && c < 0x7f) onKey({KChar, QChar(c)});
        else if (c >= 0xC0) {
            const int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
            i = std::min(size, i + extra);
        }
    }
    m_buffer.remove(0, i);
}

void TerminalUi::onMouse(int button, int x, int y, bool press, bool motion)
{
    if (button & 64) {
        if (press) {
            for (auto it = m_hits.rbegin(); it != m_hits.rend(); ++it)
                if (it->rect.contains(x, y) && it->fn) {
                    it->fn(x, y, (button & 1) ? Act::WheelDown : Act::WheelUp);
                    break;
                }
        }
        return;
    }
    const int which = button & 3;
    if (motion) {
        if (!m_capturedKey.isEmpty()) {
            for (auto it = m_hits.rbegin(); it != m_hits.rend(); ++it)
                if (it->key == m_capturedKey && it->fn) {
                    it->fn(x, y, Act::Drag);
                    break;
                }
        }
        return;
    }
    if (press) {
        for (auto it = m_hits.rbegin(); it != m_hits.rend(); ++it) {
            if (!it->rect.contains(x, y) || !it->fn)
                continue;
            if (which == 2) {
                it->fn(x, y, Act::RightPress);
            } else if (which == 0) {
                m_capturedKey = it->key;
                it->fn(x, y, Act::Press);
            }
            break;
        }
    } else if (which == 0 && !m_capturedKey.isEmpty()) {
        for (auto it = m_hits.rbegin(); it != m_hits.rend(); ++it)
            if (it->key == m_capturedKey && it->fn) {
                it->fn(x, y, Act::Release);
                break;
            }
        m_capturedKey.clear();
    } else if (which == 3 || which == 1) {
        m_capturedKey.clear();
    }
}

void TerminalUi::onKey(const KeyEvent& key)
{
    if (key.code == KCtrlC) {
        if (m_services.quit)
            m_services.quit();
        return;
    }
    if (key.code == KCtrlL) {
        m_previousRows.clear();
        return;
    }
    if (key.code == KF1) { m_tab = Tab::Deck; return; }
    if (key.code == KF2) { m_tab = Tab::Library; return; }
    if (key.code == KF3) { m_tab = Tab::Settings; return; }
    if (key.code == KF4) { m_tab = Tab::Help; return; }
    switch (m_tab) {
    case Tab::Deck:
        if (onDeckKey(key))
            return;
        break;
    case Tab::Library:
        if (onLibraryKey(key))
            return;
        break;
    case Tab::Settings:
        if (key.code == KUp) m_settingsRow = std::max(0, m_settingsRow - 1);
        else if (key.code == KDown) m_settingsRow = std::min(7, m_settingsRow + 1);
        else if (key.code == KLeft) changeSetting(m_settingsRow, -1);
        else if (key.code == KRight || key.code == KEnter) changeSetting(m_settingsRow, 1);
        else if (key.code == KEsc) m_tab = Tab::Deck;
        break;
    case Tab::Help:
        if (key.code == KEsc)
            m_tab = Tab::Deck;
        break;
    }
}

bool TerminalUi::onDeckKey(const KeyEvent& key)
{
    const int index = m_selectedDeck;
    DjEngine* d = deck(index);
    if (key.code == KTab) { m_selectedDeck = 1 - m_selectedDeck; return true; }
    if (!d && key.code != KChar)
        return false;
    switch (key.code) {
    case KLeft: if (d) d->beatJump(-4); return true;
    case KRight: if (d) d->beatJump(4); return true;
    case KUp: if (d) d->setProperty("tempoPercent", d->property("tempoPercent").toDouble() + 0.1); return true;
    case KDown: if (d) d->setProperty("tempoPercent", d->property("tempoPercent").toDouble() - 0.1); return true;
    case KChar: break;
    default: return false;
    }
    const char c = key.ch.toLatin1();
    if (c == ' ') { togglePlay(index); return true; }
    if (c == 'c') { tap(index, QStringLiteral("cue")); return true; }
    if (c == 's' && d) { d->setSyncEnabled(!d->property("syncEnabled").toBool()); return true; }
    if (c == 'k' && d) { d->setProperty("keylock", !d->property("keylock").toBool()); return true; }
    if (c == 'l' && d) { d->toggleLoop4Beats(); return true; }
    if (c == 'm') {
        auto& mode = m_padMode[static_cast<std::size_t>(index)];
        mode = (mode + 1) % 4;
        return true;
    }
    if (c >= '1' && c <= '8') {
        const int pad = c - '1';
        padPress(index, pad);
        if (m_padMode[static_cast<std::size_t>(index)] == HotCue && !m_deleteMode[static_cast<std::size_t>(index)])
            QTimer::singleShot(120, this, [this, index, pad] { padRelease(index, pad); });
        return true;
    }
    if (c == '<' || c == ',') { setParam(QStringLiteral("crossfader"), param(QStringLiteral("crossfader")) - 0.05); return true; }
    if (c == '>' || c == '.') { setParam(QStringLiteral("crossfader"), param(QStringLiteral("crossfader")) + 0.05); return true; }
    if (c == '-') { setParam(QStringLiteral("master_level"), param(QStringLiteral("master_level")) - 0.05); return true; }
    if (c == '+' || c == '=') { setParam(QStringLiteral("master_level"), param(QStringLiteral("master_level")) + 0.05); return true; }
    if (c == 'q') { if (m_services.quit) m_services.quit(); return true; }
    return false;
}

bool TerminalUi::onLibraryKey(const KeyEvent& key)
{
    switch (key.code) {
    case KUp: moveCursor(-1); return true;
    case KDown: moveCursor(1); return true;
    case KPageUp: moveCursor(-m_visibleRows); return true;
    case KPageDown: moveCursor(m_visibleRows); return true;
    case KHome: m_cursor = 0; m_top = 0; return true;
    case KEnd: moveCursor(1 << 20); return true;
    case KLeft: m_loadTarget = 0; return true;
    case KRight: m_loadTarget = 1; return true;
    case KEnter: loadSelectedTo(m_loadTarget); return true;
    case KTab: m_loadTarget = 1 - m_loadTarget; return true;
    case KEsc:
        if (!m_search.isEmpty()) { m_search.clear(); applySearch(); }
        else m_tab = Tab::Deck;
        return true;
    case KBackspace:
        if (!m_search.isEmpty()) { m_search.chop(1); applySearch(); }
        return true;
    case KChar:
        m_search += key.ch;
        applySearch();
        return true;
    default:
        return false;
    }
}
