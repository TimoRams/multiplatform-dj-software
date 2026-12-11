#include "deck/DjEngine.h"

#include "app/SettingsManager.h"
#include "analysis/internal/VocalActivity.h"
#include "audio/DeckAudioPipeline.h"
#include "deck/DeckTransport.h"
#include "stems/StemMixState.h"
#include "audio/DeckChannelProcessor.h"
#include "stems/StemSeparationService.h"
#include "stems/StemsController.h"
#include "stems/StemWaveformOverlay.h"
#include "stems/Utf8Path.h"

#include <cmath>

using brockdj::stems::Stem;
using brockdj::stems::StemJobState;
using brockdj::stems::StemJobStatus;

analysis::vocal::StemSource DjEngine::analysisVocalStems() const
{
    analysis::vocal::StemSource source;
    if (m_stemsController)
        source.cacheDirectory = brockdj::stems::pathFromUtf8(m_stemsController->cacheDir().toStdString());
    if (m_audioPipeline && m_stemHandle.isValid()) {
        const auto state = m_audioPipeline->stemMixState();
        const auto trackId = m_stemHandle.id();
        source.live = [state, trackId]() -> std::shared_ptr<const brockdj::stems::StemTrackData> {
            const auto data = state ? state->current() : nullptr;
            return data && data->trackId() == trackId ? data : nullptr;
        };
    }
    return source;
}

void DjEngine::attachStemsController(StemsController* controller)
{
    if (m_stemsController == controller)
        return;
    if (m_stemsController)
        disconnect(m_stemsController, nullptr, this, nullptr);
    disconnect(m_stemsSettingsConnection);
    m_stemsController = controller;
    if (!controller)
        return;

    const auto requestAutomatically = [this] {
        if (m_hasTrack && m_stemsController && m_stemsController->available()
            && SettingsManager::getInstance().stemsEnabled())
            separateStems();
    };
    connect(controller, &StemsController::modelChanging, this, [this] {
        const auto handle = m_stemHandle;
        cancelStems();
        m_stemHandle = handle;
    });
    connect(controller, &StemsController::modelChanged, this, requestAutomatically);
    m_stemsSettingsConnection = connect(&SettingsManager::getInstance(),
                                        &SettingsManager::stemsEnabledChanged,
                                        this, [this, requestAutomatically] {
        if (m_stemStatus) {
            const auto state = m_stemStatus->state.load();
            if (state == StemJobState::Queued || state == StemJobState::Separating) {
                const auto handle = m_stemHandle;
                cancelStems();
                m_stemHandle = handle;
            }
        }
        requestAutomatically();
    });
    requestAutomatically();
}

QVariantList DjEngine::stemGains() const
{
    QVariantList gains;
    const auto state = m_audioPipeline ? m_audioPipeline->stemMixState() : nullptr;
    for (int i = 0; i < brockdj::stems::kStemCount; ++i)
        gains.append(state ? static_cast<double>(state->gain(static_cast<Stem>(i))) : 1.0);
    return gains;
}

QVariantList DjEngine::stemEffects() const
{
    const auto state = m_audioPipeline ? m_audioPipeline->stemMixState() : nullptr;
    const unsigned mask = state ? state->effectMask() : 0;
    return {bool(mask & 1), bool(mask & 2), bool(mask & 4), bool(mask & 8)};
}

void DjEngine::toggleStemEffect(int effect)
{
    if (effect < 0 || effect >= 4 || !m_audioPipeline) return;
    const auto state = m_audioPipeline->stemMixState();
    if (!state) return;
    if (!(state->effectMask() & (1u << effect)) && !ensureStemsRequested()) return;
    const double bpm = m_trackData ? m_trackData->getBpm() : 120.0;
    const auto data = state->current();
    const double position = std::max(0.0, m_transport->positionSeconds());
    const bool ready = data && data->isReady(static_cast<std::int64_t>(position * data->sampleRate()));
    state->toggleEffect(effect, bpm > 0 ? 60.0 / bpm : 0.5, ready ? position : -1.0);
    emit stemGainsChanged();
}

void DjEngine::setStemGain(int stem, double gain)
{
    if (stem < 0 || stem >= brockdj::stems::kStemCount || !m_audioPipeline || !std::isfinite(gain))
        return;
    const auto state = m_audioPipeline->stemMixState();
    const auto clamped = static_cast<float>(std::clamp(gain, 0.0, 1.0));
    if (!state || (state->gain(static_cast<Stem>(stem)) == clamped
        && state->targetGains()[stem] == clamped))
        return;
    if (clamped != 1.0f && !ensureStemsRequested())
        return;
    state->setGain(static_cast<Stem>(stem), clamped);
    emit stemGainsChanged();
}

void DjEngine::toggleStemMute(int stem)
{
    if (stem < 0 || stem >= brockdj::stems::kStemCount || !m_audioPipeline)
        return;
    const auto state = m_audioPipeline->stemMixState();
    if (!state)
        return;
    setStemGain(stem, state->gain(static_cast<Stem>(stem)) > 0.5f ? 0.0 : 1.0);
}

void DjEngine::toggleStemGroup(unsigned mask)
{
    const auto state = m_audioPipeline ? m_audioPipeline->stemMixState() : nullptr;
    mask &= (1u << brockdj::stems::kStemCount) - 1u;
    if (!state || !mask || !m_hasTrack)
        return;
    const auto gains = state->audibleGains();
    const bool anyAudible = [&] {
        for (int stem = 0; stem < brockdj::stems::kStemCount; ++stem)
            if ((mask & (1u << stem)) && gains[stem] > 0.5f)
                return true;
        return false;
    }();
    if (anyAudible && !ensureStemsRequested())
        return;
    for (int stem = 0; stem < brockdj::stems::kStemCount; ++stem)
        if (mask & (1u << stem))
            state->setGain(static_cast<Stem>(stem), anyAudible ? 0.0f : 1.0f);
    emit stemGainsChanged();
}

void DjEngine::setSoundColorStemMask(unsigned mask, bool requestStems)
{
    m_audioPipeline->mixer().setSoundColorStemMask(mask);
    if (requestStems && m_hasTrack
        && (!m_stemStatus || m_stemStatus->state.load() != StemJobState::Failed))
        (void)ensureStemsRequested();
}

void DjEngine::soloStem(int stem)
{
    if (stem < 0 || stem >= brockdj::stems::kStemCount || !m_audioPipeline)
        return;
    const auto state = m_audioPipeline->stemMixState();
    if (!state)
        return;
    if (!ensureStemsRequested())
        return;
    bool alreadySolo = true;
    for (int i = 0; i < brockdj::stems::kStemCount; ++i) {
        const float expected = i == stem ? 1.0f : 0.0f;
        alreadySolo = alreadySolo && state->gain(static_cast<Stem>(i)) == expected;
    }
    if (alreadySolo) {
        resetStemGains();
        return;
    }
    for (int i = 0; i < brockdj::stems::kStemCount; ++i)
        state->setGain(static_cast<Stem>(i), i == stem ? 1.0f : 0.0f);
    emit stemGainsChanged();
}

void DjEngine::resetStemGains()
{
    const auto state = m_audioPipeline ? m_audioPipeline->stemMixState() : nullptr;
    if (!state)
        return;
    state->resetGains();
    emit stemGainsChanged();
}

std::shared_ptr<const brockdj::stems::StemWaveformOverlay> DjEngine::stemWaveformOverlay() const
{
    const auto state = m_audioPipeline ? m_audioPipeline->stemMixState() : nullptr;
    if (!state || !m_hasTrack || !m_stemHandle.isValid())
        return {};
    const auto gains = state->audibleGains();
    auto data = state->current();
    if (!data || data->trackId() != m_stemHandle.id())
        return {};
    auto overlay = std::make_shared<brockdj::stems::StemWaveformOverlay>();
    overlay->envelopeEpoch = data->playbackEnvelopeEpoch();
    overlay->revision = brockdj::stems::stemWaveformOverlayRevision(data->trackId(), gains, overlay->envelopeEpoch);
    overlay->gains = gains;
    overlay->data = std::move(data);
    return overlay;
}

bool DjEngine::ensureStemsRequested()
{
    return separateStems();
}

void DjEngine::setStemsError(const QString& error)
{
    if (m_stemsError == error)
        return;
    m_stemsError = error;
    emit stemsStateChanged();
}

bool DjEngine::separateStems()
{
    if (!m_hasTrack || !m_stemHandle.isValid() || m_trackFilePath.isEmpty() || !m_audioPipeline) {
        setStemsError(tr("Load a track before using stems."));
        return false;
    }
    if (!m_stemsController || !m_stemsController->supported()) {
        setStemsError(tr("Stems are not supported by this build."));
        return false;
    }
    if (m_stemsController->switchingModel()) {
        setStemsError(tr("The stem model is changing."));
        return false;
    }
    const bool liveAnalysis = SettingsManager::getInstance().stemsEnabled();
    if (liveAnalysis && !m_stemsController->modelInstalled()) {
        setStemsError(tr("Download the stem model before using stems."));
        return false;
    }
    auto* service = m_stemsController->service();
    if (!service) {
        setStemsError(tr("The stem separation service is unavailable."));
        return false;
    }
    if (m_stemStatus) {
        const auto state = m_stemStatus->state.load();
        if (state == StemJobState::Queued || state == StemJobState::Separating || state == StemJobState::Ready)
            return true;
    }
    if (!liveAnalysis && !m_stemsController->hasCachedStems(m_trackFilePath)) {
        setStemsError(tr("Live stem analysis is off. Preanalyse this track in the library."));
        return false;
    }
    setStemsError({});
    m_stemStatus = std::make_shared<StemJobStatus>();
    m_stemStatus->playheadSample.store(
        static_cast<std::int64_t>(m_transport->positionSeconds() * m_stemHandle.sampleRate()));
    m_stemStatus->playing.store(isPlaying());
    service->submit(m_deckIndex,
                    { m_trackFilePath.toStdString(), m_stemHandle.id(), m_stemHandle.sampleRate(),
                      m_stemHandle.lengthInSamples(), liveAnalysis },
                    m_stemStatus, m_audioPipeline->stemMixState());
    pollStems();
    return true;
}

void DjEngine::cancelStems()
{
    if (m_stemsController && m_stemsController->service())
        m_stemsController->service()->cancel(m_deckIndex);
    m_stemStatus.reset();
    m_stemHandle = {};
    if (m_audioPipeline) {
        if (const auto state = m_audioPipeline->stemMixState()) {
            state->publish(nullptr);
            state->resetGains();
        }
    }
    emit stemGainsChanged();
    setStemsError({});
    pollStems();
}

void DjEngine::pollStems()
{
    int state = 0;
    double progress = 0.0;
    bool cached = false;
    bool playheadReady = false;
    QString error = m_stemsError;
    if (m_stemStatus) {
        if (m_hasTrack && m_stemHandle.isValid() && m_stemHandle.lengthInSamples() > 0) {
            const auto playhead = std::clamp<std::int64_t>(
                static_cast<std::int64_t>(m_transport->positionSeconds() * m_stemHandle.sampleRate()),
                0, m_stemHandle.lengthInSamples() - 1);
            m_stemStatus->playheadSample.store(playhead, std::memory_order_relaxed);
            m_stemStatus->playing.store(isPlaying(), std::memory_order_relaxed);
            const auto mix = m_audioPipeline ? m_audioPipeline->stemMixState() : nullptr;
            brockdj::stems::StemGainSmoother smoother;
            brockdj::stems::StemReadScope scope(mix.get(), smoother, m_stemHandle.id());
            playheadReady = scope.data() && scope.data()->isReady(playhead);
        }
        state = static_cast<int>(m_stemStatus->state.load());
        progress = m_stemStatus->progress.load(std::memory_order_relaxed);
        cached = m_stemStatus->fromCache.load();
        error = state == static_cast<int>(StemJobState::Failed)
            ? QString::fromStdString(m_stemStatus->error()) : QString();
    }
    // 1 % steps keep QML bindings quiet.
    progress = std::floor(progress * 100.0) / 100.0;
    if (state == m_stemsState && progress == m_stemsProgress && cached == m_stemsCached
        && playheadReady == m_stemsPlayheadReady && error == m_stemsError)
        return;
    m_stemsState = state;
    m_stemsProgress = progress;
    m_stemsCached = cached;
    m_stemsPlayheadReady = playheadReady;
    m_stemsError = error;
    emit stemsStateChanged();
}
