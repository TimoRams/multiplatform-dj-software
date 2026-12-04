#pragma once

#include "domain/DomainTypes.h"
#include "fx/FxTypes.h"

#include <QObject>
#include <QElapsedTimer>
#include <QPointer>
#include <QString>
#include <QVariantList>
#include <array>

class DjEngine;

// ─────────────────────────────────────────────────────────────────────────────
// FxManager  –  bridges the QML FX-UI to the JUCE audio engines.
//
// Call registerEngines(deckA, deckB) from main() after both DjEngines are
// constructed.  FX unit controls route to per-deck FX chain slots in order
// (slot 1 → slot 2 → slot 3).  Sound Color uses the dedicated color slot.
// ─────────────────────────────────────────────────────────────────────────────
class FxManager : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int masterFxUnit READ masterFxUnit NOTIFY masterFxUnitChanged)
    Q_PROPERTY(int bandMask1 READ bandMask1 NOTIFY bandMask1Changed)
    Q_PROPERTY(int bandMask2 READ bandMask2 NOTIFY bandMask2Changed)
    Q_PROPERTY(bool manualBpm1 READ manualBpm1 NOTIFY displayBpm1Changed)
    Q_PROPERTY(bool manualBpm2 READ manualBpm2 NOTIFY displayBpm2Changed)
    Q_PROPERTY(QVariantList reverbSizeSteps READ reverbSizeSteps CONSTANT)

    // ── Per-unit properties (unit 1) ─────────────────────────────────────────
    Q_PROPERTY(QString effectType1  READ effectType1  WRITE setEffectType1  NOTIFY effectType1Changed)
    Q_PROPERTY(float   wetDry1      READ wetDry1      WRITE setWetDry1      NOTIFY wetDry1Changed)
    // Whether the unit is engaged. Deliberately separate from wetDry: an
    // engaged unit sitting at 0 % mix is silent but still on, which is what a
    // hardware FX ON button plus a LEVEL knob at zero means. Deriving the
    // on-state from the mix amount instead made the button appear to switch
    // itself back off the moment the amount happened to be zero.
    Q_PROPERTY(bool    enabled1     READ enabled1                           NOTIFY enabled1Changed)
    Q_PROPERTY(bool    deck1A       READ deck1A       WRITE setDeck1A       NOTIFY deck1AChanged)
    Q_PROPERTY(bool    deck1B       READ deck1B       WRITE setDeck1B       NOTIFY deck1BChanged)
    Q_PROPERTY(bool    deck1C       READ deck1C       WRITE setDeck1C       NOTIFY deck1CChanged)
    Q_PROPERTY(bool    deck1D       READ deck1D       WRITE setDeck1D       NOTIFY deck1DChanged)
    Q_PROPERTY(bool    syncEnabled1 READ syncEnabled1                       NOTIFY syncEnabled1Changed)
    Q_PROPERTY(bool quantizeEnabled1 READ quantizeEnabled1 NOTIFY quantizeEnabled1Changed)
    Q_PROPERTY(bool quantizeEnabled2 READ quantizeEnabled2 NOTIFY quantizeEnabled2Changed)
    Q_PROPERTY(float   beatDiv1     READ beatDiv1                           NOTIFY beatDiv1Changed)
    Q_PROPERTY(double  displayBpm1  READ displayBpm1                        NOTIFY displayBpm1Changed)

    // ── Per-unit properties (unit 2) ─────────────────────────────────────────
    Q_PROPERTY(QString effectType2  READ effectType2  WRITE setEffectType2  NOTIFY effectType2Changed)
    Q_PROPERTY(float   wetDry2      READ wetDry2      WRITE setWetDry2      NOTIFY wetDry2Changed)
    Q_PROPERTY(bool    enabled2     READ enabled2                           NOTIFY enabled2Changed)
    Q_PROPERTY(bool    deck2A       READ deck2A       WRITE setDeck2A       NOTIFY deck2AChanged)
    Q_PROPERTY(bool    deck2B       READ deck2B       WRITE setDeck2B       NOTIFY deck2BChanged)
    Q_PROPERTY(bool    deck2C       READ deck2C       WRITE setDeck2C       NOTIFY deck2CChanged)
    Q_PROPERTY(bool    deck2D       READ deck2D       WRITE setDeck2D       NOTIFY deck2DChanged)
    Q_PROPERTY(bool    syncEnabled2  READ syncEnabled2  NOTIFY syncEnabled2Changed)
    Q_PROPERTY(float   beatDiv2      READ beatDiv2      NOTIFY beatDiv2Changed)
    Q_PROPERTY(double  displayBpm2   READ displayBpm2   NOTIFY displayBpm2Changed)
    Q_PROPERTY(float   primaryParam1 READ primaryParam1 NOTIFY primaryParam1Changed)
    Q_PROPERTY(float   primaryParam2 READ primaryParam2 NOTIFY primaryParam2Changed)

    // ── SoundColor (centre knob) ──────────────────────────────────────────────
    Q_PROPERTY(QString soundColorMode READ soundColorMode WRITE setSoundColorMode NOTIFY soundColorModeChanged)
    Q_PROPERTY(float soundColorParam READ soundColorParam WRITE setSoundColorParam NOTIFY soundColorParamChanged)
    Q_PROPERTY(bool soundColorAdjustEnabled READ soundColorAdjustEnabled WRITE setSoundColorAdjustEnabled NOTIFY soundColorAdjustEnabledChanged)
    Q_PROPERTY(int soundColorStemMask READ soundColorStemMask NOTIFY soundColorStemMaskChanged)

public:
    explicit FxManager(QObject* parent = nullptr);

    /// Register all deck engines — call after DjEngines are constructed.
    void registerEngines(DjEngine* deckA, DjEngine* deckB,
                         DjEngine* deckC = nullptr, DjEngine* deckD = nullptr);

    // ── SoundColor ───────────────────────────────────────────────────────────
    QString soundColorMode() const { return m_soundColorMode; }
    float soundColorValue(int deck) const {
        return std::array{m_soundColorValueA, m_soundColorValueB,
                          m_soundColorValueC, m_soundColorValueD}[deck];
    }
    float soundColorParam() const { return m_soundColorParam; }
    bool soundColorAdjustEnabled() const { return m_soundColorAdjustEnabled; }
    int soundColorStemMask() const { return m_soundColorStemMask; }
    Q_INVOKABLE void setSoundColorStemMask(int mask);
    float effectiveSoundColorParam() const;
    void setSoundColorAdjustEnabled(bool enabled);
    Q_INVOKABLE void setSoundColorMode(const QString& mode);
    Q_INVOKABLE void setSoundColorParam(float param);

    /// Called from FxBar centre knob — applies SoundColor to BOTH decks.
    /// @param mode   "Space"|"D.Echo"|"Crush"|"Pitch"|"Noise"|"Filter"
    /// @param value  0.0 = full left (wet A), 0.5 = dry, 1.0 = full right (wet B)
    Q_INVOKABLE void setSoundColor(const QString& mode, float value);

    /// Called from per-deck SC knob in the Mixer strip.
    /// @param deck   1 = Deck A, 2 = Deck B
    /// @param value  -1.0 (max left) … 0.0 (centre/bypass) … +1.0 (max right)
    Q_INVOKABLE void setSoundColorDeck(int deck, float value);

    /// Per-deck SC by channel id (deckA–deckD).
    Q_INVOKABLE void setSoundColorChannel(const QString& channelId, float value);

    // ── Accessors – unit 1 ───────────────────────────────────────────────────
    QString effectType1() const { return m_effectType1; }
    float   wetDry1()     const { return m_wetDry1;     }
    bool    deck1A()      const { return m_deck1A;      }
    bool    deck1B()      const { return m_deck1B;      }
    bool    deck1C()      const { return m_deck1C;      }
    bool    deck1D()      const { return m_deck1D;      }

    void setEffectType1(const QString& type);
    void setWetDry1(float amount);
    void setDeck1A(bool active);
    void setDeck1B(bool active);
    void setDeck1C(bool active);
    void setDeck1D(bool active);

    // ── Accessors – unit 2 ───────────────────────────────────────────────────
    QString effectType2() const { return m_effectType2; }
    float   wetDry2()     const { return m_wetDry2;     }
    bool    deck2A()      const { return m_deck2A;      }
    bool    deck2B()      const { return m_deck2B;      }
    bool    deck2C()      const { return m_deck2C;      }
    bool    deck2D()      const { return m_deck2D;      }

    void setEffectType2(const QString& type);
    void setWetDry2(float amount);
    void setDeck2A(bool active);
    void setDeck2B(bool active);
    void setDeck2C(bool active);
    void setDeck2D(bool active);

    // ── BPM sync accessors ────────────────────────────────────────────────────
    bool quantizeEnabled1() const { return m_quantizeEnabled[0]; }
    bool quantizeEnabled2() const { return m_quantizeEnabled[1]; }
    Q_INVOKABLE void setQuantizeEnabled(int unitId, bool enabled);
    bool   syncEnabled1()  const { return m_syncEnabled[0]; }
    bool   syncEnabled2()  const { return m_syncEnabled[1]; }
    float  beatDiv1()      const { return m_beatDiv[0]; }
    float  beatDiv2()      const { return m_beatDiv[1]; }
    double displayBpm1()   const;
    double masterTempoBpm() const;
    double displayBpm2()   const;
    float  primaryParam1() const { return m_primaryParam[0]; }
    float  primaryParam2() const { return m_primaryParam[1]; }

    bool enabled1() const { return m_unitEnabled[0]; }
    bool enabled2() const { return m_unitEnabled[1]; }
    /// Engage / disengage a unit without touching its mix amount, so switching
    /// it back on restores the amount the user had dialled in.
    Q_INVOKABLE void setUnitEnabled(int unitId, bool enabled);
    Q_INVOKABLE [[nodiscard]] bool unitEnabled(int unitId) const;

    // ── QML-callable API ─────────────────────────────────────────────────────
    Q_INVOKABLE void setEffectType(int unitId, const QString& type);
    Q_INVOKABLE void setWetDry(int unitId, float amount);
    int masterFxUnit() const noexcept { return m_masterFxUnit; }
    Q_INVOKABLE void setMasterAssignment(int unitId, bool active);
    int bandMask1() const noexcept { return m_bandMasks[0]; }
    int bandMask2() const noexcept { return m_bandMasks[1]; }
    bool manualBpm1() const noexcept { return m_manualBpm[0] > 0.0; }
    bool manualBpm2() const noexcept { return m_manualBpm[1] > 0.0; }
    Q_INVOKABLE void tapBpm(int unitId);
    Q_INVOKABLE void useAutoBpm(int unitId);
    Q_INVOKABLE void setBandMask(int unitId, int mask);
    Q_INVOKABLE void toggleBand(int unitId, int band);
    Q_INVOKABLE void setDeckAssignment(int unitId, int deck, bool active);
    /// Toggle BPM sync on/off for a unit. When enabled, delay time is locked
    /// to beatDiv beats of the assigned deck's BPM.
    Q_INVOKABLE void setSyncEnabled(int unitId, bool enabled);
    Q_INVOKABLE QVariantList beatDivisionOptions(const QString& effect) const;
    Q_INVOKABLE void stepBeatDivision(int unitId, int direction);
    QByteArray beatDivisionLabel(int unitId) const;
    /// Effect timing in beats. Signed sweeps use negative values for falling motion.
    Q_INVOKABLE void setBeatDivision(int unitId, float div);
    /// Set effect-specific primary parameter (0..1). Reverb: room size.
    Q_INVOKABLE void setPrimaryParam(int unitId, float v);
    static QVariantList reverbSizeSteps();
    Q_INVOKABLE void stepReverbSize(int unitId, int direction);

signals:
    void masterFxUnitChanged();
    void bandMask1Changed();
    void bandMask2Changed();
    void effectType1Changed();
    void wetDry1Changed();
    void deck1AChanged();
    void deck1BChanged();
    void deck1CChanged();
    void deck1DChanged();
    void quantizeEnabled1Changed();
    void quantizeEnabled2Changed();
    void syncEnabled1Changed();
    void beatDiv1Changed();
    void displayBpm1Changed();

    void effectType2Changed();
    void wetDry2Changed();
    void deck2AChanged();
    void deck2BChanged();
    void deck2CChanged();
    void deck2DChanged();
    void syncEnabled2Changed();
    void beatDiv2Changed();
    void displayBpm2Changed();
    void primaryParam1Changed();
    void primaryParam2Changed();
    void enabled1Changed();
    void enabled2Changed();

    void soundColorModeChanged();
    void soundColorParamChanged();
    void soundColorAdjustEnabledChanged();
    void soundColorStemMaskChanged();

private:
    QPointer<DjEngine> m_engineA;
    QPointer<DjEngine> m_engineB;
    QPointer<DjEngine> m_engineC;
    QPointer<DjEngine> m_engineD;

    // ── SoundColor state ─────────────────────────────────────────────────────
    QString m_soundColorMode { "None" };
    float   m_soundColorParam { 0.5f };
    bool    m_soundColorAdjustEnabled { true };
    int     m_soundColorStemMask = 0x0f;
    float   m_soundColorValueA { 0.0f };   // bipolar -1..+1 per deck
    float   m_soundColorValueB { 0.0f };
    float   m_soundColorValueC { 0.0f };
    float   m_soundColorValueD { 0.0f };

    void applySoundColorToEngine(DjEngine* engine, const QString& mode, float value);
    [[nodiscard]] DjEngine* engineForChannelId(const QString& channelId) const;

    // ── Unit 1 state ─────────────────────────────────────────────────────────
    QString m_effectType1 { "---" };
    float   m_wetDry1     { 0.0f  };
    bool    m_deck1A      { false };
    bool    m_deck1B      { false };
    bool    m_deck1C      { false };
    bool    m_deck1D      { false };

    // ── Unit 2 state ─────────────────────────────────────────────────────────
    QString m_effectType2 { "---" };
    float   m_wetDry2     { 0.0f  };
    bool    m_deck2A      { false };
    bool    m_deck2B      { false };
    bool    m_deck2C      { false };
    bool    m_deck2D      { false };

    // ── Engage state ─────────────────────────────────────────────────────────
    // One canonical flag per unit. Everything that asks "is FX on?" — the QML
    // panel, the controller LED, the audio routing — reads this, so there is no
    // second derived answer that can disagree with it.
    bool m_unitEnabled[2] { false, false };
    // Convert QML string name → EffectType enum
    static EffectType effectTypeFromString(const QString& name);
    // Forward effect type + wetDry to all assigned engines for a unit
    void routeToEngines(int unitId, EffectType type, float wetDry);
    [[nodiscard]] bool isDeckAssigned(int unitId, domain::DeckId deck) const;
    template <typename Action>
    void forEachAssignedEngine(int unitId, Action&& action) const;
    // What the engines should actually hear: the dialled amount when engaged,
    // silence when not.
    [[nodiscard]] float effectiveWetDry(int unitId) const;

    // ── BPM sync state ────────────────────────────────────────────────────────
    int m_masterFxUnit = 0;
    int m_bandMasks[2] { 7, 7 };
    QElapsedTimer m_lastTap[2];
    double m_manualBpm[2] {};
    bool m_quantizeEnabled[2] { false, false };
    bool   m_syncEnabled[2]   { false, false };
    float  m_beatDiv[2]       { 0.25f, 0.25f }; // default 1/4 note
    float  m_primaryParam[2]  { 0.5f,  0.5f  }; // default mid (Reverb: 50% room)
    double m_cachedBpmA     { 0.0 };
    double m_cachedBpmB     { 0.0 };
    double m_cachedBpmC     { 0.0 };
    double m_cachedBpmD     { 0.0 };

    // Recompute synced delay seconds and push to all assigned engines for unitId.
    // Passes -1 to the engine when sync is off to restore amount-driven timing.
    void pushSyncedDelay(int unitId);
    // Returns the relevant deck's BPM for unitId (primary deck first).
    DjEngine* masterTempoDeck() const;
    void updateMasterBeatGrid();
    double bpmForUnit(int unitId) const;
};
