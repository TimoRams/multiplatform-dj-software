#pragma once

#include <QString>
#include <QByteArray>
#include <QByteArrayView>
#include <QtGlobal>

#include <functional>
#include <optional>

namespace flx10 {

namespace beatfx {

QByteArray pack7Bit(QByteArrayView bytes);
std::optional<QByteArray> unpack7Bit(QByteArrayView packed, qsizetype size);
QByteArray parameter(QByteArrayView text);
QByteArray mixerBpm(double bpm, int flag1 = 0, int flag2 = 0);
QByteArray channelBpm(int channel, double bpm);
QByteArray effectName(QByteArrayView name);
QByteArray selector(int note, bool on);
std::optional<int> decodeSelector(QByteArrayView message, int first, int count);
std::optional<double> readBpm(QByteArrayView nibbles);
QString describe(QByteArrayView message);

} // namespace beatfx

// Runs on the existing control clock. Only the latest engine snapshot is
// retained while the USB port is busy. Manual messages use the same scheduler.
class Flx10BeatFxDisplay final
{
public:
    using Send = std::function<bool(const QByteArray&, const QString&)>;
    struct State {
        int effect = -1;  // 0..13, -1 if the software effect has no hardware slot
        int channel = -1; // 0..6
        QByteArray parameter;
        double bpm = 0;
        bool active = false;
    };

    void start();
    void stop();
    void setExternalSession(bool external);
    void update(const State& state);
    void resync();
    void tick(qint64 timeMs, const Send& send);
    void setSpacing(int milliseconds);
    bool enqueueManual(QByteArray packet);

    [[nodiscard]] bool running() const { return m_running; }
    [[nodiscard]] bool keepAliveSent() const { return m_keepAliveSent; }
    [[nodiscard]] int spacing() const { return m_spacing; }
    [[nodiscard]] QString transmittedBpm() const;

private:
    bool m_running = false;
    bool m_externalSession = false;
    bool m_initialised = false;
    bool m_keepAliveSent = false;
    int m_spacing = 8;
    qint64 m_nextSend = 0;
    qint64 m_nextKeepAlive = 0;
    int m_sentEffect = -1;
    int m_sentChannel = -1;
    int m_sentActive = -1;
    State m_state;
    QByteArray m_parameter;
    QByteArray m_bpm;
    QByteArray m_sentParameter;
    QByteArray m_sentBpm;
    QByteArray m_lastBpm;
    QByteArray m_manual;
};

} // namespace flx10
