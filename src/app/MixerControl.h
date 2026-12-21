#pragma once

#include "app/LoudnessMonitor.h"
#include "domain/DomainTypes.h"

#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantMap>

#include <array>
#include <functional>

class DjEngine;
class AutomixController;
class ParameterStore;
class SettingsManager;

// The mixer's state owner. Everything that can move a channel strip — QML
// directly, or MIDI/UI by way of ParameterStore — arrives here, updates the one
// copy of the channel state and forwards it to the deck. Nothing else keeps a
// second copy, so the hardware and the on-screen strip cannot drift apart.
class MixerControl : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap crossfaderState READ crossfaderState NOTIFY crossfaderStateChanged)
    Q_PROPERTY(bool crossfaderLocked READ crossfaderLocked NOTIFY crossfaderStateChanged)
    Q_PROPERTY(LoudnessMonitor* loudness READ loudness CONSTANT)
public:
    explicit MixerControl(QObject* parent = nullptr);

    void attachSettingsManager(SettingsManager* settings);
    void restoreControllerCrossfaderPosition();
    void persistCrossfaderSettings();
    QVariantMap crossfaderState() const;
    bool crossfaderLocked() const noexcept { return m_crossfaderLocked; }
    void setDecks(DjEngine* deckA, DjEngine* deckB, DjEngine* deckC, DjEngine* deckD);
    [[nodiscard]] LoudnessMonitor* loudness() { return &m_loudness; }

    // Normalized 0–1 parameters (MIDI, UI knobs) enter through the store; this
    // class converts them to engine ranges and applies them like any other move.
    void attachParameterStore(ParameterStore* store);

    // Set on a computer that only remote-controls another one: every move of a mixer
    // control made here is also handed on (parameter id like "deckA_eqHigh", normalized 0-1).
    // The local strip still follows so the knobs stay where the user put them.
    using RemoteSink = std::function<void(const QString& paramId, float normalized)>;
    void setRemoteSink(RemoteSink sink) { m_remoteSink = std::move(sink); }

    Q_INVOKABLE void setStereoScopeEnabled(bool enabled);
    Q_INVOKABLE QVariantList readStereoScope();
    Q_INVOKABLE QVariantList readTransitionCuts() const;

    Q_INVOKABLE void setTrim(const QString& channelId, double value);
    Q_INVOKABLE void setEqHigh(const QString& channelId, double value);
    Q_INVOKABLE void setEqMid(const QString& channelId, double value);
    Q_INVOKABLE void setEqLow(const QString& channelId, double value);
    Q_INVOKABLE void setFilter(const QString& channelId, double value);
    Q_INVOKABLE void setPolarityInverted(const QString& channelId, bool inverted);
    Q_INVOKABLE void toggleCue(const QString& channelId);
    Q_INVOKABLE void setChannelFader(const QString& channelId, double level);
    Q_INVOKABLE void setCrossfaderPosition(float cfPos);
    Q_INVOKABLE void setCrossfaderAssignment(const QString& channelId, const QString& assignment);

    Q_INVOKABLE void syncCrossfaderState(float cfPos,
                                         const QString& assignA,
                                         const QString& assignB,
                                         const QString& assignC,
                                         const QString& assignD,
                                         float cfSharpness,
                                         const QString& cfCurveMode);

    Q_INVOKABLE void applyAllVolumes();
    Q_INVOKABLE void applyAllMixState();
    Q_INVOKABLE double faderLevel(const QString& channelId) const;

signals:
    void crossfaderStateChanged();

private:
    friend class AutomixController;
    void beginAutomixCrossfader(float position);
    void setAutomixCrossfader(float position);
    void endAutomixCrossfader(int liveDeck);
    void publishCrossfaderState();
    SettingsManager* m_settings = nullptr;
    ParameterStore* m_parameterStore = nullptr;
    QTimer m_settingsSaveTimer;
    LoudnessMonitor m_loudness;
    struct ChannelMixState {
        double trim = 1.0;
        double eqHigh = 0.0;
        double eqMid = 0.0;
        double eqLow = 0.0;
        double filter = 0.0;
        bool polarityInverted = false;
        float fader = 1.0f;
    };

    void onParameterChanged(const QString& id, float value);
    void forwardChannel(domain::DeckId id, const char* suffix, double normalized);
    RemoteSink m_remoteSink;
    void setChannelParameter(const QString& channelId, double value,
                             double ChannelMixState::* stateMember,
                             void (DjEngine::* applyParameter)(double));

    [[nodiscard]] DjEngine* deck(domain::DeckId id) const;
    void applyChannelVolume(domain::DeckId id);
    void applyChannelMixState(domain::DeckId id);

    std::array<DjEngine*, domain::kDeckCount> m_decks {};
    std::array<ChannelMixState, domain::kDeckCount> m_mix {};

    float m_cfPos = 0.0f;
    float m_automixCfPos = 0.0f;
    bool m_crossfaderLocked = false;
    float m_cfSharpness = 0.0f;
    QString m_cfCurveMode = QStringLiteral("exponential");
    QString m_assignA = QStringLiteral("A");
    QString m_assignB = QStringLiteral("B");
    QString m_assignC = QStringLiteral("A");
    QString m_assignD = QStringLiteral("B");
};
