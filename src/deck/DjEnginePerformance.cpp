#include "deck/DjEngine.h"

#include "audio/DeckAudioPipeline.h"
#include "audio/DeckChannelProcessor.h"
#include "audio/RenderModeRouter.h"
#include "audio/TimeStretchProcessor.h"
#include "deck/DeckTransport.h"
#include "waveform/WaveformAnalyzer.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <juce_core/juce_core.h>


engine::scratch::ScratchLoopCtx DjEngine::scratchLoopCtx() const noexcept
{
    engine::scratch::ScratchLoopCtx ctx;
    ctx.active = m_cueLoopController.activeLoop().active && (m_cueLoopController.activeLoop().outSec > m_cueLoopController.activeLoop().inSec);
    ctx.inSec = m_cueLoopController.activeLoop().inSec;
    ctx.outSec = m_cueLoopController.activeLoop().outSec;
    return ctx;
}

void DjEngine::syncAnalyzerRealtimeInteractionHint() noexcept
{
    if (!m_analyzer)
        return;
    const bool realtimeInteractionActive = m_scratch.scrubbing()
        || m_scratch.releaseGlide();
    m_analyzer->setRealtimeInteractionActive(realtimeInteractionActive);
    m_analyzer->setBackgroundWorkPaused(m_backgroundOptimizationEnabled);
}

void DjEngine::setBackgroundOptimizationEnabled(bool enabled) noexcept
{
    if (m_backgroundOptimizationEnabled == enabled)
        return;
    m_backgroundOptimizationEnabled = enabled;
    syncAnalyzerRealtimeInteractionHint();
}

void DjEngine::setRealtimeScratchInput(
    std::shared_ptr<engine::scratch::RealtimeScratchInput> input) noexcept
{
    if (m_audioPipeline->renderModeRouterPtr())
        m_audioPipeline->renderModeRouter().setRealtimeScratchInput(std::move(input));
}


void DjEngine::terminateScratchSession(double positionSec)
{
    m_pendingScratchReleaseGeneration = 0;
    m_scratch.clear();
    m_scratchSnapReadPending = false;
    syncAnalyzerRealtimeInteractionHint();

    if (m_audioPipeline->renderModeRouterPtr())
        m_audioPipeline->renderModeRouter().exitScratchMode(
            std::max(0.0, positionSec), m_transport->sourceSampleRate());
}


void DjEngine::updateScrubPlayheadAnchor()
{
    // Pre-roll: no audio data exists before t=0.  Stop the transport to prevent
    // frame-0 audio leaking through the resampler while the platter is in silence.
    if (m_transport->heldPosition() < 0.0 && m_transport->audioRunning())
        m_transport->stopAudio();

    if ((m_scratch.scrubbing() || m_scratch.releaseGlide()) && m_transport->heldPosition() >= 0.0) {
        // During scratch the audio callback owns m_transport->audioPlayheadSink() — do not overwrite here.
        return;
    }

    // Only sync from transport when not in pre-roll: transport is clamped at 0
    // while visual position is negative, so syncing would erase the pre-roll offset.
    if (m_transport->heldPosition() >= 0.0)
        m_transport->setHeldPosition(m_transport->audioPositionSeconds());
}


void DjEngine::tickScratchPhysics()
{
    if (!m_audioPipeline->renderModeRouterPtr())
        return;

    auto& physicsClock = m_scratch.physicsClock();
    const double dtSec = physicsClock.isValid()
        ? std::clamp(static_cast<double>(physicsClock.nsecsElapsed()) * 1e-9, 0.001, 0.050)
        : 0.016;
    physicsClock.restart();

    (void)m_scratch.tick(m_audioPipeline->renderModeRouterPtr(), dtSec);

    if (m_scratch.scrubbing() || m_scratch.releaseGlide()) {
        m_transport->adoptScratchRenderedPosition(
            m_transport->playheadPositionAtomic(), dtSec);
    }

    if (m_scratch.releaseGlide() && m_pendingScratchReleaseGeneration != 0) {
        const auto release = m_audioPipeline->renderModeRouter().scratchReleaseSnapshot();
        if (release.generation == m_pendingScratchReleaseGeneration) {
            using AudioPhase = engine::audio::ScratchReleasePhase;
            using SessionPhase = engine::scratch::ScratchPhase;
            switch (release.phase) {
            case AudioPhase::ReleasePending:
                m_scratch.setPhase(SessionPhase::ReleasePending);
                break;
            case AudioPhase::CoastToDeck:
                m_scratch.setPhase(SessionPhase::CoastToDeckRate);
                break;
            case AudioPhase::CoastToStop:
                m_scratch.setPhase(SessionPhase::CoastToStop);
                break;
            case AudioPhase::HandoffPending:
                m_scratch.setPhase(SessionPhase::HandoffPending);
                break;
            case AudioPhase::Idle:
            case AudioPhase::TailSuppression:
                break;
            }

            const bool finalSnapshot = release.phase == AudioPhase::TailSuppression
                || release.phase == AudioPhase::Idle;
            if (finalSnapshot
                && m_audioPipeline->renderModeRouter().scratchReleaseComplete(
                    m_pendingScratchReleaseGeneration)) {
                const double finalCursor = release.finalCursorSeconds;
                m_pendingScratchReleaseGeneration = 0;
                m_scratch.setReleaseGlide(false);
                restorePostScrubPlaybackState(finalCursor);
                emit scrubbingChanged();
                emit playingChanged();
                emit progressChanged();
            }
        }
    }

    // Atomic playhead + QML FrameAnimation drive the waveform during scratch.
    // Avoid emitPlaybackStateChanged() here — it fires progress/VU/gr NOTIFYs
    // at 250 Hz and stalls the UI thread at scratch start.
    notifyProgressIfNeeded();
}


void DjEngine::decayJogNudge()
{
    if (m_jogNudgeCommandPercent == 0.0 && m_jogNudgePercent == 0.0)
        return;

    const double idleSec = m_lastJogNudgeClock.isValid()
        ? static_cast<double>(m_lastJogNudgeClock.nsecsElapsed()) * 1e-9
        : 1.0;
    const double nextPercent = engine::deck::decayedJogNudgePercent(
        m_jogNudgeCommandPercent, idleSec);
    if (nextPercent == 0.0)
        m_jogNudgeCommandPercent = 0.0;

    if (nextPercent != m_jogNudgePercent) {
        m_jogNudgePercent = nextPercent;
        updateSpeedAndPitch();
    }
}


void DjEngine::applyScratchNeutralRouting()
{
    if (m_audioPipeline->timeStretchPtr())
        m_audioPipeline->timeStretch().enterScratchBypass();
    if (m_audioPipeline->renderModeRouterPtr())
        m_audioPipeline->renderModeRouter().setKeylockEnabled(false);
}


void DjEngine::restorePostScrubPlaybackState(double finalCursorSeconds)
{
    syncAnalyzerRealtimeInteractionHint();
    const double cursor = std::clamp(
        std::isfinite(finalCursorSeconds) ? finalCursorSeconds : 0.0,
        -PRE_ROLL_SECONDS,
        m_transport->trackLengthSeconds());

    if (m_transport->slipEnabled() && m_transport->playRequested()) {
        // Slip release reunites the normal reader with the uninterrupted
        // background timeline instead of resuming from the scratched position.
        m_transport->returnToSlipPosition();
    } else {
        // Reader seek, Hermite reset and scratch exit were already committed in
        // one callback. This adopts the callback's acknowledged cursor.
        m_transport->adoptScratchHandoffPosition(cursor);
    }

    m_transport->setAudioReverseOverride(m_transport->reverse());

    if (!m_transport->playRequested())
        m_transport->stopAudio();

    // Resume at the live deck tempo — never hard-reset to 1.0× first, which
    // causes a brief slow-down when the tempo fader is above/below center.
    updateSpeedAndPitch();
    if (m_audioPipeline->timeStretchPtr())
        m_audioPipeline->timeStretch().endScratchBypass();

    // Re-apply loop range to the audio source — scratch neutral routing may have
    // changed the reverse state, which gates loop enforcement in applyLoopRangeToAudioSource.
    if (m_cueLoopController.activeLoop().active)
        applyLoopRangeToAudioSource();

    if (m_transport->playRequested()) {
        if (m_transport->heldPosition() < 0.0) {
            // Scratch glide may have started the transport from position 0; stop it
            // before the pre-roll countdown takes over so it does not race with the
            // countdown logic and cause a snap to 0 via getVisualPosition().
            m_transport->stopAudio();
            m_transport->beginPreRoll(m_transport->heldPosition());
        } else if (!m_transport->audioRunning()) {
            m_transport->startAudioPreservingScratchPosition();
        }
    }

    m_scratch.setWasPlaying(false);
    m_transport->setVisualAnchor(m_transport->heldPosition(), !m_transport->preRollActive());
}


void DjEngine::pauseForScrub(double anchorPositionSec)
{
    if (m_usbCacheInterrupted)
        return;
    stopFrameCue();
    // Capture before scratch / pre-roll flags change (negative pre-roll is valid).
    const double visualAtGrab = getVisualPosition();
    const double len          = m_transport->trackLengthSeconds();

    m_jogNudgePercent = 0.0;
    m_jogNudgeCommandPercent = 0.0;
    m_syncController->resetPhaseCorrection();

    const bool regrabActiveScratch = m_scratch.scrubbing() || m_scratch.releaseGlide();
    // The current explicit transport intent wins over the state captured by a
    // previous grab. Pause followed by a rapid re-grab must not resurrect the
    // pre-pause Playing state.
    const bool wasPlayingBeforeGrab = m_transport->playRequested();
    const bool hasExplicitAnchor = std::isfinite(anchorPositionSec);
    const bool grabAtPlaybackBoundary = !hasExplicitAnchor
        && wasPlayingBeforeGrab && visualAtGrab >= 0.0
        && !regrabActiveScratch && !m_transport->preRollActive();
    m_scratch.setReleaseGlide(false);
    m_scratch.setWasPlaying(wasPlayingBeforeGrab);
    m_scratch.setScrubbing(true);
    m_pendingScratchReleaseGeneration = 0;
    m_transport->setVisualAnchor(visualAtGrab, false);
    m_scratchSnapReadPending = false;

    m_transport->cancelPreRoll();

    const auto clampVirtual = [len](double sec) {
        return std::clamp(sec, -PRE_ROLL_SECONDS, len);
    };

    double grabSec = m_transport->heldPosition();
    if (hasExplicitAnchor) {
        grabSec = clampVirtual(anchorPositionSec);
    } else if (regrabActiveScratch) {
        grabSec = m_transport->playheadPositionAtomic();
    } else if (grabAtPlaybackBoundary) {
        grabSec = m_transport->audioPositionSeconds();
    } else if (wasPlayingBeforeGrab || visualAtGrab < 0.0 || grabSec < 0.0) {
        grabSec = visualAtGrab;
    } else if (grabSec >= 0.0) {
        // keep frozen hold (paused mid-track)
    } else {
        grabSec = std::max(0.0, m_transport->audioPositionSeconds());
    }
    grabSec = clampVirtual(grabSec);

    if (m_analyzer)
        m_analyzer->setSeekHint(std::max(0.0, grabSec));
    syncAnalyzerRealtimeInteractionHint();
    m_trackLoader.setWaveformSeekHint(std::max(0.0, grabSec));

    const auto loopCtx = scratchLoopCtx();
    m_transport->publishScratchPosition(m_scratch.armGrab(grabSec, len, loopCtx));

    if (m_audioPipeline->renderModeRouterPtr()) {
        // The UI supplied this exact visual/playhead anchor at pointer-down.
        // heldPosition can still be one control tick behind while a deck is
        // playing (and is also changed when stopAudio() above runs). Starting
        // the audio reader from it made both waveform and virtual-platter
        // scratches jump to an older cursor before their first drag delta.
        m_audioPipeline->renderModeRouter().beginScratch(grabSec,
                                    m_transport->sourceSampleRate(),
                                    std::max(0.0, len),
                                    wasPlayingBeforeGrab,
                                    getTempoRatio(),
                                    grabAtPlaybackBoundary);
        const bool scratchLoopActive = m_cueLoopController.activeLoop().active
            && m_cueLoopController.activeLoop().outSec > m_cueLoopController.activeLoop().inSec
            && m_cueLoopController.activeLoop().inSec >= 0.0
            && m_cueLoopController.activeLoop().outSec > 0.0;
        m_audioPipeline->renderModeRouter().setLoopRangeSeconds(m_cueLoopController.activeLoop().inSec,
                                           m_cueLoopController.activeLoop().outSec,
                                           scratchLoopActive,
                                           m_transport->sourceSampleRate());
        m_audioPipeline->renderModeRouter().setReverse(m_transport->reverse());
        m_audioPipeline->renderModeRouter().setKeylockEnabled(false);
        if (!grabAtPlaybackBoundary)
            m_audioPipeline->renderModeRouter().syncScratchReadPosition(
                grabSec, m_transport->sourceSampleRate());
    }

    applyScratchNeutralRouting();
    if (m_transport->audioRunning())
        m_transport->stopAudio();
    emit scrubbingChanged();
}


void DjEngine::scratchBySeconds(double deltaSeconds, bool vinylOneToOnePosition)
{
    juce::ignoreUnused(vinylOneToOnePosition);
    if (deltaSeconds == 0.0)
        return;

    if (!m_scratch.scrubbing() || !m_audioPipeline->renderModeRouterPtr())
        return;

    if (!m_scratch.submitRelative(m_audioPipeline->renderModeRouterPtr(), deltaSeconds, m_transport->sourceSampleRate()))
        return;
    m_audioPipeline->renderModeRouter().prefetchScratchTarget();
}


void DjEngine::scratchBySecondsTimed(double deltaSeconds,
                                     double eventIntervalSeconds,
                                     double measuredRate)
{
    if (deltaSeconds == 0.0)
        return;

    if (!m_scratch.scrubbing() || !m_audioPipeline->renderModeRouterPtr())
        return;

    const double interval = std::isfinite(eventIntervalSeconds)
            && eventIntervalSeconds > 0.0
        ? eventIntervalSeconds
        : 0.016;
    (void) m_scratch.submitRelativeAtInterval(
        m_audioPipeline->renderModeRouterPtr(),
        deltaSeconds,
        m_transport->sourceSampleRate(),
        interval,
        measuredRate);
    m_audioPipeline->renderModeRouter().prefetchScratchTarget();
}


void DjEngine::setScrubPosition(double positionSeconds)
{
    if (!m_scratch.scrubbing() || !m_audioPipeline->renderModeRouterPtr())
        return;

    const double len = m_transport->trackLengthSeconds();
    if (len <= 0.0)
        return;

    if (!m_scratch.submitAbsolute(m_audioPipeline->renderModeRouterPtr(),
                                  positionSeconds,
                                  m_transport->sourceSampleRate(),
                                  len,
                                  PRE_ROLL_SECONDS,
                                  scratchLoopCtx())) {
        return;
    }
}


double DjEngine::platterAngleDegrees() const
{
    if (!m_audioPipeline->renderModeRouterPtr())
        return 0.0;
    return m_audioPipeline->renderModeRouter().platter().displayAngleDegrees();
}


void DjEngine::completeScratchRelease(bool allowInertia)
{
    if (!m_audioPipeline->renderModeRouterPtr())
        return;
    // UI/mouse release has no hardware-rate snapshot. NaN asks the callback to
    // decide from the final block it actually rendered.
    requestScratchRelease(std::numeric_limits<double>::quiet_NaN(), allowInertia);
}


void DjEngine::requestScratchRelease(double normalizedReleaseSpeed, bool allowInertia)
{
    if ((!m_scratch.scrubbing() && !m_scratch.releaseGlide())
        || !m_audioPipeline->renderModeRouterPtr()) {
        return;
    }
    if (m_pendingScratchReleaseGeneration != 0)
        return;

    auto& bridge = m_audioPipeline->renderModeRouter();
    m_transport->setAudioReverseOverride(m_transport->reverse());
    bridge.setKeylockEnabled(m_keylock);
    if (m_cueLoopController.activeLoop().active)
        applyLoopRangeToAudioSource();

    m_scratch.setPhase(engine::scratch::ScratchPhase::ReleasePending);
    m_pendingScratchReleaseGeneration = bridge.requestScratchRelease(
        normalizedReleaseSpeed,
        allowInertia,
        m_transport->playRequested());

    // The normal reader runs behind the still-authoritative scratch path. It is
    // not audible until the callback seeks and commits the handoff.
    if (m_transport->playRequested() && m_transport->heldPosition() >= 0.0
        && !m_transport->audioRunning()) {
        m_transport->startAudioPreservingScratchPosition();
    }

    emit scrubbingChanged();
}


void DjEngine::submitScratchReleaseSpeed(double normalizedReleaseSpeed)
{
    if (!m_scratch.releaseGlide() || m_pendingScratchReleaseGeneration == 0
        || !m_audioPipeline->renderModeRouterPtr() || !std::isfinite(normalizedReleaseSpeed)) {
        return;
    }
    m_audioPipeline->renderModeRouter().submitScratchReleaseSpeed(normalizedReleaseSpeed);
}


void DjEngine::resumeAfterScrub()
{
    if (!m_scratch.scrubbing())
        return;

    completeScratchRelease(true);
}


void DjEngine::applyScratchReleaseJog(double deltaSeconds)
{
    if (!m_scratch.releaseGlide() || deltaSeconds == 0.0 || !m_audioPipeline->renderModeRouterPtr())
        return;

    m_scratch.submitReleaseRelative(m_audioPipeline->renderModeRouterPtr(), deltaSeconds);
    m_transport->adoptScratchRenderedPosition(
        m_audioPipeline->renderModeRouter().readPositionSeconds(m_transport->sourceSampleRate()));
    notifyProgressIfNeeded();
}


void DjEngine::finishScrubWithoutInertia()
{
    if (!m_scratch.scrubbing() && !m_scratch.releaseGlide())
        return;

    completeScratchRelease(false);
    emit playingChanged();
    emit progressChanged();
}

void DjEngine::setVinylJogEnabled(bool enabled)
{
    if (m_vinylJogEnabled == enabled)
        return;
    m_vinylJogEnabled = enabled;
    stopFrameCue();
    finishScrubWithoutInertia();
    emit vinylJogEnabledChanged();
}

void DjEngine::stopFrameCue()
{
    if (m_frameCueCursor < 0.0)
        return;
    m_frameCueCursor = -1.0;
    m_audioPipeline->renderModeRouter().setFrameCuePosition(-1.0);
}

void DjEngine::jogFrameBySeconds(double deltaSeconds)
{
    if (m_vinylJogEnabled || !m_hasTrack || m_transport->playRequested()
        || m_usbCacheInterrupted || !std::isfinite(deltaSeconds) || deltaSeconds == 0.0
        || m_scratch.scrubbing() || m_scratch.releaseGlide())
        return;
    constexpr double framesPerSecond = 75.0;
    const double duration = m_transport->trackLengthSeconds();
    const double lastFrame = std::max(0.0, std::floor(duration * framesPerSecond - 1.0) / framesPerSecond);
    const double current = m_frameCueCursor >= 0.0 ? m_frameCueCursor : getVisualPosition();
    m_frameCueCursor = std::clamp(current + deltaSeconds, 0.0, lastFrame);
    const double frame = std::floor(m_frameCueCursor * framesPerSecond) / framesPerSecond;
    m_transport->seekToSeconds(frame, true);
    m_audioPipeline->renderModeRouter().setFrameCuePosition(frame);
    m_trackLoader.setWaveformSeekHint(frame);
    emit progressChanged();
}


void DjEngine::applyJogNudge(double signedTicks, double eventTimestampSeconds)
{
    if (m_scratch.scrubbing() || m_scratch.releaseGlide()
        || !std::isfinite(signedTicks) || signedTicks == 0.0)
        return;

    const double timestamp = std::isfinite(eventTimestampSeconds) && eventTimestampSeconds > 0.0
        ? eventTimestampSeconds : juce::Time::getMillisecondCounterHiRes() * 0.001;
    const double interval = m_lastJogNudgeEventSeconds > 0.0
        && timestamp >= m_lastJogNudgeEventSeconds
        ? timestamp - m_lastJogNudgeEventSeconds : 1.0;
    m_jogNudgeCommandPercent = engine::deck::accumulatedJogNudgePercent(
        m_jogNudgeCommandPercent, signedTicks, interval);
    m_jogNudgePercent = m_jogNudgeCommandPercent;
    m_lastJogNudgeEventSeconds = timestamp;
    m_lastJogNudgeClock.restart();
    updateSpeedAndPitch();
}

#include "deck/DjEngine.h"

#include "audio/DeckAudioPipeline.h"
#include "audio/DeckChannelProcessor.h"

#include <QHash>


void DjEngine::setFxEffectType(EffectType type)
{
    if (m_audioPipeline->mixerPtr()) m_audioPipeline->mixer().setFxEffectType(type);
}


void DjEngine::setFxWetDry(float amount)
{
    if (m_audioPipeline->mixerPtr()) m_audioPipeline->mixer().setFxAmount(amount);
}


void DjEngine::setFxExternalDelayTime(float seconds)
{
    if (m_audioPipeline->mixerPtr()) m_audioPipeline->mixer().setFxExternalDelayTime(seconds);
}


void DjEngine::setFxPrimaryParam(float v)
{
    if (m_audioPipeline->mixerPtr()) m_audioPipeline->mixer().setFxPrimaryParam(v);
}


void DjEngine::setFxSlotEffectType(int slot, EffectType type)
{
    if (m_audioPipeline->mixerPtr()) m_audioPipeline->mixer().setFxSlotEffectType(slot, type);
}


void DjEngine::setFxSlotWetDry(int slot, float amount)
{
    if (m_audioPipeline->mixerPtr()) m_audioPipeline->mixer().setFxSlotAmount(slot, amount);
}


void DjEngine::setFxSlotExternalDelayTime(int slot, float seconds, bool falling)
{
    if (m_audioPipeline->mixerPtr()) m_audioPipeline->mixer().setFxSlotExternalDelayTime(slot, seconds, falling);
}


void DjEngine::setFxSlotBandMask(int slot, int mask)
{
    if (m_audioPipeline->mixerPtr()) m_audioPipeline->mixer().setFxSlotBandMask(slot, mask);
}

void DjEngine::setFxSlotQuantizeEnabled(int slot, bool enabled)
{
    if (m_audioPipeline->mixerPtr()) m_audioPipeline->mixer().setFxSlotQuantizeEnabled(slot, enabled);
}


void DjEngine::setFxSlotPrimaryParam(int slot, float v)
{
    if (m_audioPipeline->mixerPtr()) m_audioPipeline->mixer().setFxSlotPrimaryParam(slot, v);
}


void DjEngine::setPadFx(const QString& effectName, float wet)
{
    static const QHash<QString, EffectType> kMap = {
        {"Echo",       EffectType::Echo},
        {"Reverb",     EffectType::Reverb},
        {"Roll",       EffectType::Roll},
        {"SlipRoll",   EffectType::SlipRoll},
        {"Flanger",    EffectType::Flanger},
        {"Phaser",     EffectType::Phaser},
        {"Bitcrusher", EffectType::Bitcrusher},
        {"Trans",      EffectType::Trans},
        {"Stretch",    EffectType::Stretch},
        {"Filter",     EffectType::SoundColorFilter},
        {"RollOut",    EffectType::RollOut},
    };
    const EffectType type = kMap.value(effectName, EffectType::None);
    if (m_audioPipeline->mixerPtr()) {
        m_audioPipeline->mixer().setPadFxEffectType(type);
        m_audioPipeline->mixer().setPadFxAmount(wet);
    }
}


void DjEngine::clearPadFx()
{
    if (m_audioPipeline->mixerPtr())
        m_audioPipeline->mixer().clearPadFx();
}


void DjEngine::activateStopEffect(StopEffect effect)
{
    switch (effect) {
    case StopEffect::VinylBrake:
        if (m_vinylBrakeActive)
            return;
        m_vinylBrakeActive = true;
        if (m_audioPipeline->mixerPtr())
            m_audioPipeline->mixer().setVinylBrakeActive(true);
        emit vinylBrakeChanged();
        break;
    case StopEffect::EchoOut:
        if (m_echoOutActive)
            return;
        m_echoOutActive = true;
        if (m_audioPipeline->mixerPtr())
            m_audioPipeline->mixer().setEchoOutActive(true);
        emit echoOutChanged();
        break;
    case StopEffect::Backspin:
        if (m_backspinActive)
            return;
        m_backspinActive = true;
        if (m_audioPipeline->mixerPtr())
            m_audioPipeline->mixer().setBackspinActive(true);
        emit backspinChanged();
        break;
    case StopEffect::RollOut:
        if (m_rollOutActive)
            return;
        m_rollOutActive = true;
        if (m_audioPipeline->mixerPtr())
            m_audioPipeline->mixer().setRollOutActive(true);
        emit rollOutChanged();
        break;
    }
}


void DjEngine::deactivateStopEffect(StopEffect effect)
{
    switch (effect) {
    case StopEffect::VinylBrake:
        if (!m_vinylBrakeActive)
            return;
        m_vinylBrakeActive = false;
        if (m_audioPipeline->mixerPtr())
            m_audioPipeline->mixer().setVinylBrakeActive(false);
        emit vinylBrakeChanged();
        break;
    case StopEffect::EchoOut:
        if (!m_echoOutActive)
            return;
        m_echoOutActive = false;
        if (m_audioPipeline->mixerPtr())
            m_audioPipeline->mixer().setEchoOutActive(false);
        emit echoOutChanged();
        break;
    case StopEffect::Backspin:
        if (!m_backspinActive)
            return;
        m_backspinActive = false;
        if (m_audioPipeline->mixerPtr())
            m_audioPipeline->mixer().setBackspinActive(false);
        emit backspinChanged();
        break;
    case StopEffect::RollOut:
        if (!m_rollOutActive)
            return;
        m_rollOutActive = false;
        if (m_audioPipeline->mixerPtr())
            m_audioPipeline->mixer().setRollOutActive(false);
        emit rollOutChanged();
        break;
    }
}


void DjEngine::startVinylBrake()
{
    activateStopEffect(StopEffect::VinylBrake);
}


void DjEngine::stopVinylBrake()
{
    deactivateStopEffect(StopEffect::VinylBrake);
}


void DjEngine::startEchoOut()
{
    activateStopEffect(StopEffect::EchoOut);
}


void DjEngine::stopEchoOut()
{
    deactivateStopEffect(StopEffect::EchoOut);
}


void DjEngine::startBackspin()
{
    activateStopEffect(StopEffect::Backspin);
}


void DjEngine::stopBackspin()
{
    deactivateStopEffect(StopEffect::Backspin);
}


void DjEngine::startRollOut()
{
    activateStopEffect(StopEffect::RollOut);
}


void DjEngine::stopRollOut()
{
    deactivateStopEffect(StopEffect::RollOut);
}


void DjEngine::setFxSCKnob(float knob)
{
    if (m_audioPipeline->mixerPtr()) m_audioPipeline->mixer().setFxSCKnob(knob);
}


void DjEngine::setFxSCParam(float param)
{
    if (m_audioPipeline->mixerPtr()) m_audioPipeline->mixer().setFxSCParam(param);
}
