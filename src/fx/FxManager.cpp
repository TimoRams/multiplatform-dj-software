#include "FxManager.h"
#include "domain/DomainTypes.h"
#include "deck/DjEngine.h"
#include "audio/AudioEngine.h"

#include <QDebug>

#include <array>
#include <cmath>
#include <algorithm>
#include <numeric>

// ─────────────────────────────────────────────────────────────────────────────
// FxManager implementation
// ─────────────────────────────────────────────────────────────────────────────

FxManager::FxManager(QObject* parent)
    : QObject(parent)
{
    qDebug() << "[FxManager] initialised";
}

void FxManager::registerEngines(DjEngine* deckA, DjEngine* deckB,
                              DjEngine* deckC, DjEngine* deckD)
{
    m_engineA = deckA;
    m_engineB = deckB;
    m_engineC = deckC;
    m_engineD = deckD;

    const auto registerEngine = [this](QPointer<DjEngine>& engine, double& cachedBpm) {
        if (!engine) return;
        cachedBpm = engine->getCurrentBpm();
        const QPointer<DjEngine> guardedEngine = engine;
        connect(engine.data(), &DjEngine::progressChanged, this, [this, guardedEngine] {
            if (m_masterFxUnit != 0 && m_quantizeEnabled[m_masterFxUnit - 1]
                && guardedEngine && guardedEngine == masterTempoDeck())
                updateMasterBeatGrid();
        });
        connect(engine.data(), &DjEngine::playingChanged, this, [this] {
            if (m_masterFxUnit == 0)
                return;
            pushSyncedDelay(m_masterFxUnit);
            emit displayBpm1Changed();
            emit displayBpm2Changed();
        });
        connect(engine.data(), &DjEngine::syncMasterChanged, this, [this] {
            if (m_masterFxUnit == 0)
                return;
            pushSyncedDelay(m_masterFxUnit);
            emit displayBpm1Changed();
            emit displayBpm2Changed();
        });
        connect(engine.data(), &DjEngine::currentBpmChanged, this, [this, guardedEngine, &cachedBpm]() {
            if (!guardedEngine) return;
            const double bpm = guardedEngine->getCurrentBpm();
            if (qFuzzyCompare(bpm, cachedBpm)) return;
            cachedBpm = bpm;
            emit displayBpm1Changed();
            emit displayBpm2Changed();
            pushSyncedDelay(1);
            pushSyncedDelay(2);
        });
    };
    registerEngine(m_engineA, m_cachedBpmA);
    registerEngine(m_engineB, m_cachedBpmB);
    registerEngine(m_engineC, m_cachedBpmC);
    registerEngine(m_engineD, m_cachedBpmD);
    const auto refreshOnLoad = [this](DjEngine* engine, const float& knob) {
        if (engine)
            connect(engine, &DjEngine::trackLoaded, this, [this, engine, &knob] {
                if (m_soundColorStemMask != 0x0f)
                    applySoundColorToEngine(engine, m_soundColorMode, knob);
            });
    };
    refreshOnLoad(m_engineA, m_soundColorValueA);
    refreshOnLoad(m_engineB, m_soundColorValueB);
    refreshOnLoad(m_engineC, m_soundColorValueC);
    refreshOnLoad(m_engineD, m_soundColorValueD);
    emit displayBpm1Changed();
    emit displayBpm2Changed();
    pushSyncedDelay(1);
    pushSyncedDelay(2);
    applySoundColorToEngine(m_engineA, m_soundColorMode, m_soundColorValueA);
    applySoundColorToEngine(m_engineB, m_soundColorMode, m_soundColorValueB);
    applySoundColorToEngine(m_engineC, m_soundColorMode, m_soundColorValueC);
    applySoundColorToEngine(m_engineD, m_soundColorMode, m_soundColorValueD);

    qDebug() << "[FxManager] engines registered";
}

// ── Helpers ───────────────────────────────────────────────────────────────────

EffectType FxManager::effectTypeFromString(const QString& name)
{
    if (name == "Reverb")        return EffectType::Reverb;
    if (name == "Bitcrusher")    return EffectType::Bitcrusher;
    if (name == "Pitch Shifter" || name == "PitchShifter")
                                 return EffectType::PitchShifter;
    if (name == "Echo")                          return EffectType::Echo;
    if (name == "Low Cut Echo")                  return EffectType::LowCutEcho;
    if (name == "MT Delay" ||
        name == "Multi-Tap Delay")               return EffectType::MtDelay;
    if (name == "Spiral")                        return EffectType::Spiral;
    if (name == "Flanger")                       return EffectType::Flanger;
    if (name == "Phaser")                        return EffectType::Phaser;
    if (name == "Trans" || name == "Tremolo")    return EffectType::Trans;
    if (name == "Enigma Jet")                    return EffectType::EnigmaJet;
    if (name == "Stretch")                       return EffectType::Stretch;
    if (name == "Slip Roll")                     return EffectType::SlipRoll;
    if (name == "Roll")                          return EffectType::Roll;
    if (name == "Roll Out")                      return EffectType::RollOut;
    // "Nobius"/"Mobius" are the previous names, kept so saved sessions load.
    if (name == "Mobius Saw" || name == "Nobius") return EffectType::MobiusSaw;
    if (name == "Mobius Tri" || name == "Mobius") return EffectType::MobiusTri;
    // ── SoundColor mode aliases ──────────────────────────────────────────────
    if (name == "Space")         return EffectType::SoundColorSpace;
    if (name == "D.Echo")        return EffectType::SoundColorDubEcho;
    if (name == "Crush")         return EffectType::SoundColorCrush;
    if (name == "Pitch")         return EffectType::SoundColorPitch;
    if (name == "Noise")         return EffectType::SoundColorNoise;
    if (name == "Sweep")         return EffectType::SoundColorSweep;
    if (name == "Filter")        return EffectType::SoundColorFilter;
    return EffectType::None;
}

void FxManager::routeToEngines(int unitId, EffectType type, float wetDry)
{
    forEachAssignedEngine(unitId, [type, wetDry](DjEngine* engine, int slot) {
        engine->setFxSlotEffectType(slot, type);
        engine->setFxSlotWetDry(slot, wetDry);
    });
}

bool FxManager::isDeckAssigned(int unitId, domain::DeckId deck) const
{
    if (unitId == 1)
        return domain::selectDeck(deck, m_deck1A, m_deck1B, m_deck1C, m_deck1D);
    if (unitId == 2)
        return domain::selectDeck(deck, m_deck2A, m_deck2B, m_deck2C, m_deck2D);
    return false;
}

template <typename Action>
void FxManager::forEachAssignedEngine(int unitId, Action&& action) const
{
    if (unitId != 1 && unitId != 2)
        return;

    for (const domain::DeckId deck : domain::kAllDecks) {
        if (!isDeckAssigned(unitId, deck))
            continue;
        DjEngine* const engine = domain::selectDeck(deck, m_engineA, m_engineB,
                                                    m_engineC, m_engineD);
        if (engine)
            action(engine, unitId);
    }
}

// ── QML-callable dispatch ─────────────────────────────────────────────────────

void FxManager::setEffectType(int unitId, const QString& type)
{
    if (unitId == 1) setEffectType1(type);
    else             setEffectType2(type);
}

void FxManager::setWetDry(int unitId, float amount)
{
    if (unitId == 1) setWetDry1(amount);
    else             setWetDry2(amount);
}

bool FxManager::unitEnabled(int unitId) const
{
    return (unitId == 1 || unitId == 2) && m_unitEnabled[unitId - 1];
}

float FxManager::effectiveWetDry(int unitId) const
{
    if (unitId != 1 && unitId != 2)
        return 0.0f;
    return m_unitEnabled[unitId - 1] ? (unitId == 1 ? m_wetDry1 : m_wetDry2)
                                     : 0.0f;
}

void FxManager::setUnitEnabled(int unitId, bool enabled)
{
    if (unitId != 1 && unitId != 2)
        return;
    const int idx = unitId - 1;
    if (m_unitEnabled[idx] == enabled)
        return;

    m_unitEnabled[idx] = enabled;

    if (unitId == 1) emit enabled1Changed();
    else             emit enabled2Changed();

    const QString& type = (unitId == 1) ? m_effectType1 : m_effectType2;
    routeToEngines(unitId, effectTypeFromString(type), effectiveWetDry(unitId));
    pushSyncedDelay(unitId);
}

void FxManager::setMasterAssignment(int unitId, bool active)
{
    if (unitId < 1 || unitId > 2 || (active ? m_masterFxUnit == unitId : m_masterFxUnit != unitId))
        return;
    if (active) {
        for (int deck = 1; deck <= 4; ++deck)
            setDeckAssignment(unitId, deck, false);
    }
    m_masterFxUnit = active ? unitId : 0;
    if (active)
        pushSyncedDelay(unitId);
    else
        AudioEngine::configureMasterFx(EffectType::None, 0, -1, 0.5f, 7);
    updateMasterBeatGrid();
    emit masterFxUnitChanged();
    emit displayBpm1Changed();
    emit displayBpm2Changed();
}

void FxManager::setDeckAssignment(int unitId, int deck, bool active)
{
    if (unitId < 1 || unitId > 2 || deck < 1 || deck > 4)
        return;

    if (active && m_masterFxUnit == unitId)
        setMasterAssignment(unitId, false);
    const auto deckId = domain::deckFromHardwareNumber(deck);
    if (!deckId)
        return;

    if (unitId == 1) {
        switch (*deckId) {
        case domain::DeckId::A: setDeck1A(active); break;
        case domain::DeckId::B: setDeck1B(active); break;
        case domain::DeckId::C: setDeck1C(active); break;
        case domain::DeckId::D: setDeck1D(active); break;
        }
    } else {
        switch (*deckId) {
        case domain::DeckId::A: setDeck2A(active); break;
        case domain::DeckId::B: setDeck2B(active); break;
        case domain::DeckId::C: setDeck2C(active); break;
        case domain::DeckId::D: setDeck2D(active); break;
        }
    }

    // When un-assigning, immediately silence FX on that engine
    DjEngine* const target = domain::selectDeck(*deckId, m_engineA, m_engineB,
                                                m_engineC, m_engineD);

    if (target) {
        if (!active) {
            target->setFxSlotEffectType(unitId, EffectType::None);
            target->setFxSlotWetDry(unitId, 0.0f);
            target->setFxSlotExternalDelayTime(unitId, -1.f);
        } else {
            const QString& et  = (unitId == 1) ? m_effectType1    : m_effectType2;
            const float    wd  = effectiveWetDry(unitId);
            const float    pp  = m_primaryParam[unitId - 1];
            target->setFxSlotEffectType(unitId, effectTypeFromString(et));
            target->setFxSlotWetDry(unitId, wd);
            target->setFxSlotPrimaryParam(unitId, pp);
        }
    }
    // Re-push synced delay so newly assigned/unassigned engines get the right timing.
    emit displayBpm1Changed();
    emit displayBpm2Changed();
    pushSyncedDelay(unitId);
}

// ── SoundColor ────────────────────────────────────────────────────────────────

void FxManager::setSoundColorStemMask(int mask)
{
    mask &= 0x0f;
    if (m_soundColorStemMask == mask)
        return;
    m_soundColorStemMask = mask;
    applySoundColorToEngine(m_engineA, m_soundColorMode, m_soundColorValueA);
    applySoundColorToEngine(m_engineB, m_soundColorMode, m_soundColorValueB);
    applySoundColorToEngine(m_engineC, m_soundColorMode, m_soundColorValueC);
    applySoundColorToEngine(m_engineD, m_soundColorMode, m_soundColorValueD);
    emit soundColorStemMaskChanged();
}

void FxManager::setSoundColorMode(const QString& mode)
{
    if (m_soundColorMode == mode) return;

    m_soundColorMode = mode;
    emit soundColorModeChanged();
    // Re-apply current values with the new mode
    applySoundColorToEngine(m_engineA, mode, m_soundColorValueA);
    applySoundColorToEngine(m_engineB, mode, m_soundColorValueB);
    applySoundColorToEngine(m_engineC, mode, m_soundColorValueC);
    applySoundColorToEngine(m_engineD, mode, m_soundColorValueD);

    qDebug() << "[FxManager] SoundColor mode ->" << mode;
}

void FxManager::setSoundColorParam(float param)
{
    const float clamped = std::clamp(param, 0.0f, 1.0f);
    if (qFuzzyCompare(m_soundColorParam, clamped))
        return;

    m_soundColorParam = clamped;
    emit soundColorParamChanged();

    const float effective = effectiveSoundColorParam();
    if (m_engineA) m_engineA->setFxSCParam(effective);
    if (m_engineB) m_engineB->setFxSCParam(effective);
    if (m_engineC) m_engineC->setFxSCParam(effective);
    if (m_engineD) m_engineD->setFxSCParam(effective);
}

float FxManager::effectiveSoundColorParam() const
{
    if (m_soundColorAdjustEnabled)
        return m_soundColorParam;
    const auto type = effectTypeFromString(m_soundColorMode);
    switch (type) {
    case EffectType::SoundColorDubEcho: return (0.5f - 0.125f) / (1.5f - 0.125f);
    case EffectType::SoundColorPitch: return (12.0f - 1.0f) / 35.0f;
    case EffectType::SoundColorCrush: return 0.7f;
    case EffectType::SoundColorNoise: return 0.35f;
    case EffectType::SoundColorSweep:
    case EffectType::SoundColorFilter: return 0.2f;
    default: return 0.5f;
    }
}

void FxManager::setSoundColorAdjustEnabled(bool enabled)
{
    if (m_soundColorAdjustEnabled == enabled)
        return;
    m_soundColorAdjustEnabled = enabled;
    const float param = effectiveSoundColorParam();
    for (auto* engine : {m_engineA.data(), m_engineB.data(), m_engineC.data(), m_engineD.data()})
        if (engine) engine->setFxSCParam(param);
    emit soundColorAdjustEnabledChanged();
}

void FxManager::setSoundColor(const QString& mode, float value)
{
    // Centre knob: left half → deck A gets wetter, right half → deck B gets wetter
    // value 0.0 = full left (wet A, dry B)
    // value 0.5 = centre   (both dry)
    // value 1.0 = full right (dry A, wet B)
    const float wetA = (value < 0.5f) ? (0.5f - value) * 2.0f : 0.0f;
    const float wetB = (value > 0.5f) ? (value - 0.5f) * 2.0f : 0.0f;

    m_soundColorValueA = wetA;
    m_soundColorValueB = wetB;
    setSoundColorMode(mode);

    applySoundColorToEngine(m_engineA, mode, m_soundColorValueA);
    applySoundColorToEngine(m_engineB, mode, m_soundColorValueB);
}

void FxManager::setSoundColorDeck(int deck, float value)
{
    // value is bipolar -1..+1
    value = std::clamp(value, -1.0f, 1.0f);
    if (deck >= 1 && deck <= 4)
        setSoundColorChannel(QStringLiteral("deck%1").arg(QChar('A' + deck - 1)), value);
}

void FxManager::setSoundColorChannel(const QString& channelId, float value)
{
    value = std::clamp(value, -1.0f, 1.0f);
    if (DjEngine* const engine = engineForChannelId(channelId))
        applySoundColorToEngine(engine, m_soundColorMode, value);

    if (channelId == QLatin1String("deckA")) m_soundColorValueA = value;
    else if (channelId == QLatin1String("deckB")) m_soundColorValueB = value;
    else if (channelId == QLatin1String("deckC")) m_soundColorValueC = value;
    else if (channelId == QLatin1String("deckD")) m_soundColorValueD = value;
}

DjEngine* FxManager::engineForChannelId(const QString& channelId) const
{
    const auto deck = domain::deckFromChannelId(channelId);
    return deck ? domain::selectDeck(*deck, m_engineA, m_engineB, m_engineC, m_engineD)
                : nullptr;
}

void FxManager::applySoundColorToEngine(DjEngine* engine, const QString& mode, float value)
{
    if (!engine) return;

    engine->setFxSCParam(effectiveSoundColorParam());
    const bool selective = m_soundColorStemMask != 0x0f;
    engine->setSoundColorStemMask(m_soundColorStemMask,
        selective && m_soundColorStemMask != 0 && mode != "None" && std::abs(value) >= 0.01f);

    // "Filter" mode should use the deck's native DJ filter path only.
    // Running SC filter DSP on top of the mixer filter causes double-filtering
    // and unstable/unnatural behavior.
    if (mode == "Filter" && !selective) {
        engine->setFxEffectType(EffectType::None);
        engine->setFxWetDry(0.0f);
        engine->setFxSCKnob(0.0f);
        engine->applyFilter(static_cast<double>(value));
        return;
    }
    engine->applyFilter(0.0);

    // value is bipolar -1..+1.  At 0.0 (centre) = bypass.
    if (mode == "None" || std::abs(value) < 0.01f)
    {
        engine->setFxEffectType(EffectType::None);
        engine->setFxWetDry(0.0f);
        engine->setFxSCKnob(0.0f);
        return;
    }

    EffectType type = effectTypeFromString(mode);
    engine->setFxEffectType(type);
    // SC FX handle their own wet/dry internally based on the knob.
    // setFxWetDry(1.0) ensures the SmoothedValue wrapper doesn't attenuate us.
    engine->setFxWetDry(1.0f);
    engine->setFxSCKnob(value);
}

// ── BPM sync ──────────────────────────────────────────────────────────────────

DjEngine* FxManager::masterTempoDeck() const
{
    for (auto* engine : {m_engineA.data(), m_engineB.data(), m_engineC.data(), m_engineD.data()})
        if (engine && engine->hasTrack() && engine->isSyncMaster() && engine->getCurrentBpm() > 0.0)
            return engine;

    for (const bool playingOnly : {true, false}) {
        for (auto* engine : {m_engineA.data(), m_engineB.data(), m_engineC.data(), m_engineD.data()}) {
            if (engine && engine->hasTrack() && (!playingOnly || engine->isPlaying())
                && engine->getCurrentBpm() > 0.0)
                return engine;
        }
    }
    return nullptr;
}

double FxManager::masterTempoBpm() const
{
    const auto* engine = masterTempoDeck();
    return engine ? engine->getCurrentBpm() : 0.0;
}

void FxManager::updateMasterBeatGrid()
{
    const auto* engine = m_masterFxUnit != 0 ? masterTempoDeck() : nullptr;
    const bool quantized = engine && engine->isPlaying() && m_quantizeEnabled[m_masterFxUnit - 1];
    AudioEngine::setMasterFxBeatGrid(quantized, quantized ? engine->getBeatPosition() : 0.0,
                                    quantized ? 60.0 / engine->getCurrentBpm() : 0.0);
}

double FxManager::bpmForUnit(int unitId) const
{
    if (unitId != 1 && unitId != 2)
        return 0.0;

    if (m_manualBpm[unitId - 1] > 0.0)
        return m_manualBpm[unitId - 1];

    if (m_masterFxUnit == unitId)
        return masterTempoBpm();

    const auto cachedBpm = [this](domain::DeckId deck) {
        return domain::selectDeck(deck, m_cachedBpmA, m_cachedBpmB,
                                  m_cachedBpmC, m_cachedBpmD);
    };
    constexpr std::array unit1Priority {
        domain::DeckId::A, domain::DeckId::B, domain::DeckId::C, domain::DeckId::D
    };
    constexpr std::array unit2Priority {
        domain::DeckId::B, domain::DeckId::A, domain::DeckId::C, domain::DeckId::D
    };
    const auto& priority = unitId == 1 ? unit1Priority : unit2Priority;
    for (const domain::DeckId deck : priority) {
        const double bpm = cachedBpm(deck);
        if (isDeckAssigned(unitId, deck) && bpm > 0.0)
            return bpm;
    }
    return 0.0;
}

double FxManager::displayBpm1() const { return bpmForUnit(1); }
double FxManager::displayBpm2() const { return bpmForUnit(2); }

void FxManager::tapBpm(int unitId)
{
    if (unitId < 1 || unitId > 2)
        return;
    const int index = unitId - 1;
    auto& timer = m_lastTap[index];
    const auto interval = timer.isValid() ? timer.restart() : 0;
    if (!timer.isValid())
        timer.start();
    if (interval < 200 || interval > 3000)
        return;

    m_manualBpm[index] = 60000.0 / interval;
    setSyncEnabled(unitId, true);
    pushSyncedDelay(unitId);
    if (unitId == 1) emit displayBpm1Changed();
    else emit displayBpm2Changed();
}

void FxManager::useAutoBpm(int unitId)
{
    if (unitId < 1 || unitId > 2)
        return;
    m_lastTap[unitId - 1].invalidate();
    m_manualBpm[unitId - 1] = 0.0;
    pushSyncedDelay(unitId);
    if (unitId == 1) emit displayBpm1Changed();
    else emit displayBpm2Changed();
}

void FxManager::toggleBand(int unitId, int band)
{
    if (unitId >= 1 && unitId <= 2 && band >= 0 && band < 3)
        setBandMask(unitId, m_bandMasks[unitId - 1] ^ (1 << band));
}

void FxManager::setBandMask(int unitId, int mask)
{
    if (unitId < 1 || unitId > 2)
        return;
    if (m_bandMasks[unitId - 1] == (mask & 7))
        return;
    m_bandMasks[unitId - 1] = mask & 7;
    pushSyncedDelay(unitId);
    if (unitId == 1) emit bandMask1Changed();
    else emit bandMask2Changed();
}

namespace {
bool hasSignedRate(EffectType effect)
{
    return effect == EffectType::MobiusSaw || effect == EffectType::MobiusTri
        || effect == EffectType::EnigmaJet;
}

float maximumBeats(EffectType effect)
{
    if (hasSignedRate(effect) || effect == EffectType::Flanger || effect == EffectType::Phaser)
        return 64.0f;
    if (effect == EffectType::Echo || effect == EffectType::LowCutEcho || effect == EffectType::MtDelay
        || effect == EffectType::Trans || effect == EffectType::Spiral)
        return 16.0f;
    return 4.0f;
}

QByteArray timingLabel(float value, bool signedRate)
{
    const float magnitude = std::abs(value);
    const QByteArray sign = value < 0 ? "-" : signedRate ? "+" : "";
    if (magnitude < 1.0f) {
        const int numerator = qRound(magnitude * 16);
        if (std::abs(magnitude - numerator / 16.0f) < 0.0001f) {
            const int divisor = std::gcd(numerator, 16);
            return sign + QByteArray::number(numerator / divisor) + '/' + QByteArray::number(16 / divisor);
        }
    }
    return sign + QByteArray::number(magnitude, 'g', 3);
}
}

void FxManager::pushSyncedDelay(int unitId)
{
    if (unitId < 1 || unitId > 2) return;
    const bool enabled = m_syncEnabled[unitId - 1];
    const bool falling = m_beatDiv[unitId - 1] < 0.0f;
    const float seconds = enabled && bpmForUnit(unitId) > 0.0
        ? static_cast<float>((60.0 / std::max(1.0, bpmForUnit(unitId))) * std::abs(m_beatDiv[unitId - 1]))
        : -1.f;

    const bool quantize = m_quantizeEnabled[unitId - 1];
    const int mask = m_bandMasks[unitId - 1];
    if (m_masterFxUnit == unitId) {
        const auto type = effectTypeFromString(unitId == 1 ? m_effectType1 : m_effectType2);
        AudioEngine::configureMasterFx(type, effectiveWetDry(unitId), seconds,
                                       m_primaryParam[unitId - 1], mask, falling);
        updateMasterBeatGrid();
    }
    forEachAssignedEngine(unitId, [seconds, quantize, mask, falling](DjEngine* engine, int slot) {
        engine->setFxSlotBandMask(slot, mask);
        engine->setFxSlotQuantizeEnabled(slot, quantize);
        engine->setFxSlotExternalDelayTime(slot, seconds, falling);
    });
}

void FxManager::setSyncEnabled(int unitId, bool enabled)
{
    const int idx = unitId - 1;
    if (idx < 0 || idx > 1 || m_syncEnabled[idx] == enabled) return;
    m_syncEnabled[idx] = enabled;
    if (!enabled) setQuantizeEnabled(unitId, false);
    if (unitId == 1) emit syncEnabled1Changed();
    else             emit syncEnabled2Changed();
    pushSyncedDelay(unitId);
}

void FxManager::setQuantizeEnabled(int unitId, bool enabled)
{
    if (unitId < 1 || unitId > 2) return;
    const int idx = unitId - 1;
    if (m_quantizeEnabled[idx] == enabled) return;
    m_quantizeEnabled[idx] = enabled;
    if (enabled) setSyncEnabled(unitId, true);
    if (unitId == 1) emit quantizeEnabled1Changed();
    else emit quantizeEnabled2Changed();
    pushSyncedDelay(unitId);
}

QVariantList FxManager::beatDivisionOptions(const QString& name) const
{
    const auto effect = effectTypeFromString(name);
    const bool signedRate = hasSignedRate(effect);
    const float limit = maximumBeats(effect);
    static constexpr std::array<float, 12> steps {1.f/16, 1.f/8, 1.f/4, 1.f/2, 3.f/4,
                                                  1, 2, 4, 8, 16, 32, 64};
    QVariantList options;
    auto append = [&](float value) {
        options.append(QVariantMap{{"value", value}, {"label", QString::fromLatin1(timingLabel(value, signedRate))}});
    };
    if (signedRate)
        for (auto it = steps.rbegin(); it != steps.rend(); ++it)
            if (*it <= limit)
                append(-*it);
    for (const float value : steps)
        if (value <= limit)
            append(value);
    return options;
}

void FxManager::stepBeatDivision(int unitId, int direction)
{
    if ((unitId != 1 && unitId != 2) || direction == 0)
        return;
    const auto& effect = unitId == 1 ? m_effectType1 : m_effectType2;
    const auto options = beatDivisionOptions(effect);
    const auto current = m_beatDiv[unitId - 1];
    const auto valueAt = [&](int index) { return options[index].toMap().value(QStringLiteral("value")).toFloat(); };
    int index = 0;
    for (int i = 1; i < options.size(); ++i)
        if (std::abs(valueAt(i) - current) < std::abs(valueAt(index) - current))
            index = i;
    const int count = static_cast<int>(options.size());
    const int next = index + (direction > 0 ? 1 : -1);
    index = hasSignedRate(effectTypeFromString(effect)) ? (next + count) % count : std::clamp(next, 0, count - 1);
    setSyncEnabled(unitId, true);
    setBeatDivision(unitId, valueAt(index));
}

QByteArray FxManager::beatDivisionLabel(int unitId) const
{
    if (unitId != 1 && unitId != 2)
        return {};
    return timingLabel(m_beatDiv[unitId - 1], hasSignedRate(effectTypeFromString(
        unitId == 1 ? m_effectType1 : m_effectType2)));
}

void FxManager::setBeatDivision(int unitId, float div)
{
    const int idx = unitId - 1;
    if (idx < 0 || idx > 1 || !std::isfinite(div)) return;
    const auto effect = effectTypeFromString(unitId == 1 ? m_effectType1 : m_effectType2);
    const bool falling = hasSignedRate(effect) && div < 0.0f;
    div = std::clamp(std::abs(div), 1.0f / 16.0f, maximumBeats(effect)) * (falling ? -1.0f : 1.0f);
    if (qFuzzyCompare(m_beatDiv[idx], div)) return;
    m_beatDiv[idx] = div;
    if (unitId == 1) emit beatDiv1Changed();
    else             emit beatDiv2Changed();
    pushSyncedDelay(unitId);
}

QVariantList FxManager::reverbSizeSteps()
{
    return {0.01, 0.10, 0.25, 0.50, 0.75, 0.90, 1.00};
}

void FxManager::stepReverbSize(int unitId, int direction)
{
    if ((unitId != 1 && unitId != 2) || direction == 0)
        return;
    const auto steps = reverbSizeSteps();
    const float current = m_primaryParam[unitId - 1];
    const auto nearest = std::min_element(steps.begin(), steps.end(),
        [current](const QVariant& a, const QVariant& b) {
            return std::abs(a.toFloat() - current) < std::abs(b.toFloat() - current);
        });
    const int index = std::clamp(static_cast<int>(std::distance(steps.begin(), nearest))
                                     + (direction > 0 ? 1 : -1),
                                 0, static_cast<int>(steps.size()) - 1);
    setPrimaryParam(unitId, steps[index].toFloat());
}

void FxManager::setPrimaryParam(int unitId, float v)
{
    const int idx = unitId - 1;
    if (idx < 0 || idx > 1) return;
    const float clamped = std::clamp(v, 0.0f, 1.0f);
    if (qFuzzyCompare(m_primaryParam[idx], clamped)) return;
    m_primaryParam[idx] = clamped;
    if (m_masterFxUnit == unitId) pushSyncedDelay(unitId);
    if (unitId == 1) emit primaryParam1Changed();
    else             emit primaryParam2Changed();
    forEachAssignedEngine(unitId, [clamped](DjEngine* engine, int slot) {
        engine->setFxSlotPrimaryParam(slot, clamped);
    });
}

// ── Unit 1 setters ────────────────────────────────────────────────────────────

void FxManager::setEffectType1(const QString& type)
{
    if (m_effectType1 == type) return;
    m_effectType1 = type;
    if (type != QStringLiteral("Reverb") && type != QStringLiteral("---"))
        setBeatDivision(1, m_beatDiv[0]);
    emit effectType1Changed();
    routeToEngines(1, effectTypeFromString(type), effectiveWetDry(1));
    pushSyncedDelay(1);
}

void FxManager::setWetDry1(float amount)
{
    if (qFuzzyCompare(m_wetDry1, amount)) return;
    m_wetDry1 = amount;
    emit wetDry1Changed();
    if (m_masterFxUnit == 1) pushSyncedDelay(1);
    // The mix amount never engages the unit on its own. A hardware LEVEL knob
    // streams its resting position whenever the controller reports state, so an
    // implicit engage here made the unit switch itself on unasked — visible as
    // the FX button lighting up with nobody touching it. Engaging is always an
    // explicit setUnitEnabled() from a button or the on-screen panel.
    const float effectiveAmount = effectiveWetDry(1);
    forEachAssignedEngine(1, [effectiveAmount](DjEngine* engine, int slot) {
        engine->setFxSlotWetDry(slot, effectiveAmount);
    });
}

void FxManager::setDeck1A(bool active)
{
    if (m_deck1A == active) return;
    m_deck1A = active;
    emit deck1AChanged();
}

void FxManager::setDeck1B(bool active)
{
    if (m_deck1B == active) return;
    m_deck1B = active;
    emit deck1BChanged();
}

void FxManager::setDeck1C(bool active)
{
    if (m_deck1C == active) return;
    m_deck1C = active;
    emit deck1CChanged();
}

void FxManager::setDeck1D(bool active)
{
    if (m_deck1D == active) return;
    m_deck1D = active;
    emit deck1DChanged();
}

// ── Unit 2 setters ────────────────────────────────────────────────────────────

void FxManager::setEffectType2(const QString& type)
{
    if (m_effectType2 == type) return;
    m_effectType2 = type;
    if (type != QStringLiteral("Reverb") && type != QStringLiteral("---"))
        setBeatDivision(2, m_beatDiv[1]);
    emit effectType2Changed();
    routeToEngines(2, effectTypeFromString(type), effectiveWetDry(2));
    pushSyncedDelay(2);
}

void FxManager::setWetDry2(float amount)
{
    if (qFuzzyCompare(m_wetDry2, amount)) return;
    m_wetDry2 = amount;
    emit wetDry2Changed();
    if (m_masterFxUnit == 2) pushSyncedDelay(2);
    // See setWetDry1: the amount is never allowed to engage the unit.
    const float effectiveAmount = effectiveWetDry(2);
    forEachAssignedEngine(2, [effectiveAmount](DjEngine* engine, int slot) {
        engine->setFxSlotWetDry(slot, effectiveAmount);
    });
}

void FxManager::setDeck2A(bool active)
{
    if (m_deck2A == active) return;
    m_deck2A = active;
    emit deck2AChanged();
}

void FxManager::setDeck2B(bool active)
{
    if (m_deck2B == active) return;
    m_deck2B = active;
    emit deck2BChanged();
}

void FxManager::setDeck2C(bool active)
{
    if (m_deck2C == active) return;
    m_deck2C = active;
    emit deck2CChanged();
}

void FxManager::setDeck2D(bool active)
{
    if (m_deck2D == active) return;
    m_deck2D = active;
    emit deck2DChanged();
}
