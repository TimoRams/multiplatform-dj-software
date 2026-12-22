#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>

#include "link/brock/BrockLinkProtocol.h"

// Mirror of a deck running in another BROCKDJ instance. The playhead is
// extrapolated from the last received state using the local steady clock.
class BrockLinkRemoteDeck : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int slot READ slot CONSTANT)
    Q_PROPERTY(QString instanceId READ instanceId CONSTANT)
    Q_PROPERTY(QString title READ title NOTIFY changed)
    Q_PROPERTY(bool hasTrack READ hasTrack NOTIFY changed)
    Q_PROPERTY(bool playing READ playing NOTIFY changed)
    Q_PROPERTY(double trackBpm READ trackBpm NOTIFY changed)
    Q_PROPERTY(bool isMaster READ isMaster NOTIFY changed)

public:
    BrockLinkRemoteDeck(const QUuid& instance, int slot, QObject* parent = nullptr)
        : QObject(parent), m_instance(instance), m_slot(slot) {}

    [[nodiscard]] QUuid instance() const { return m_instance; }
    [[nodiscard]] QString instanceId() const { return m_instance.toString(QUuid::WithoutBraces); }
    [[nodiscard]] int slot() const { return m_slot; }
    [[nodiscard]] QString title() const { return m_state.title; }
    [[nodiscard]] bool hasTrack() const { return m_state.hasTrack; }
    [[nodiscard]] bool playing() const { return m_state.playing; }
    [[nodiscard]] double trackBpm() const { return m_state.trackBpm; }
    [[nodiscard]] double tempoRatio() const { return m_state.tempoRatio; }
    [[nodiscard]] double downbeatSec() const { return m_state.downbeatSec; }
    [[nodiscard]] int downbeatBar() const { return m_state.downbeatBar; }
    [[nodiscard]] bool isMaster() const { return m_state.isMaster; }
    [[nodiscard]] bool masterManual() const { return m_state.masterManual; }
    [[nodiscard]] qint64 masterClaimMs() const { return m_state.masterClaimMs; }
    [[nodiscard]] quint64 trackGeneration() const { return m_trackGeneration; }
    // Waveform overview of the loaded track (see brocklink::buildWaveformOverview), once received.
    [[nodiscard]] const QByteArray& waveform() const { return m_waveform; }
    [[nodiscard]] bool hasWaveform() const { return !m_waveform.isEmpty() && m_waveformGeneration == m_trackGeneration; }
    void setWaveform(const QByteArray& data, quint64 generation)
    {
        m_waveform = data;
        m_waveformGeneration = generation;
    }
    // Seconds since the last state arrived.
    [[nodiscard]] double ageSeconds() const { return steadyNow() - m_receivedAt; }
    // Where we are inside the beat / bar of the track grid right now.
    [[nodiscard]] double beatsSinceDownbeat() const
    {
        const double bpm = m_state.trackBpm;
        if (!(bpm > 0.0))
            return 0.0;
        return (positionNow() - m_state.downbeatSec) * bpm / 60.0;
    }

    static qint64 wallNowUs()
    {
        return std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
    }

    // Seconds from the moment the sender sampled its deck to now. The
    // sender's clock offset (plus the smallest network delay) is the minimum
    // of (arrival - stamp) over the last seconds, so timer and network jitter
    // of single packets do not move the playhead.
    [[nodiscard]] double sampleAgeSeconds() const
    {
        if (m_state.sentAtUs <= 0 || m_offsetWindow.empty())
            return std::clamp(steadyNow() - m_receivedAt, 0.0, 0.5);
        const double age = static_cast<double>(wallNowUs() - m_state.sentAtUs - m_minOffsetUs) * 1e-6;
        return std::clamp(age, 0.0, 0.5);
    }
    [[nodiscard]] double effectiveBpm() const { return m_state.effectiveBpm > 0.0 ? m_state.effectiveBpm
                                                                                   : m_state.trackBpm * m_state.tempoRatio; }
    [[nodiscard]] double keylockLatencySec() const { return m_state.keylockLatencySec; }
    // Position for drawing: the audible position plus the sender's display lead.
    [[nodiscard]] double displayPositionNow() const { return positionNow() + m_state.visualLeadSec; }
    // Beat and bar phase of the sender's own sync, extrapolated to now.
    [[nodiscard]] double beatPhaseNow() const
    {
        const double v = m_state.beatPhase + (m_state.playing ? sampleAgeSeconds() * effectiveBpm() / 60.0 : 0.0);
        return v - std::floor(v);
    }
    [[nodiscard]] double barPositionNow() const
    {
        const double v = m_state.barPosition + (m_state.playing ? sampleAgeSeconds() * effectiveBpm() / 240.0 : 0.0);
        return v - std::floor(v);
    }

    static double steadyNow()
    {
        return std::chrono::duration<double>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    // Track time now. Extrapolation is capped so a lost peer cannot run away.
    [[nodiscard]] double positionNow() const
    {
        if (!m_state.playing)
            return m_state.positionSec;
        return m_state.positionSec + sampleAgeSeconds() * m_state.tempoRatio;
    }

    void apply(const brocklink::DeckState& state)
    {
        const bool metaChanged = state.title != m_state.title || state.hasTrack != m_state.hasTrack
            || state.playing != m_state.playing || state.trackBpm != m_state.trackBpm;
        if (state.title != m_state.title || state.hasTrack != m_state.hasTrack)
            ++m_trackGeneration;
        const bool masterChanged = state.isMaster != m_state.isMaster;
        m_state = state;
        m_receivedAt = steadyNow();
        if (state.sentAtUs > 0) {
            const qint64 now = wallNowUs();
            m_offsetWindow.push_back({now, now - state.sentAtUs});
            while (!m_offsetWindow.empty() && now - m_offsetWindow.front().first > 3'000'000)
                m_offsetWindow.pop_front();
            m_minOffsetUs = m_offsetWindow.front().second;
            for (const auto& entry : m_offsetWindow)
                m_minOffsetUs = std::min(m_minOffsetUs, entry.second);
        }
        if (metaChanged || masterChanged)
            emit changed();
    }

signals:
    void changed();

private:
    QUuid m_instance;
    int m_slot = 0;
    brocklink::DeckState m_state;
    double m_receivedAt = 0.0;
    quint64 m_trackGeneration = 1;
    QByteArray m_waveform;
    quint64 m_waveformGeneration = 0;
    std::deque<std::pair<qint64, qint64>> m_offsetWindow; // (arrival, arrival - stamp) in microseconds
    qint64 m_minOffsetUs = 0;
};
