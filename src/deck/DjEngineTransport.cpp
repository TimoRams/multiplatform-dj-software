#include "deck/DjEngine.h"
#include "audio/AudioEngine.h"
#include "audio/DeckAudioPipeline.h"
#include "audio/DeckChannelProcessor.h"
#include "audio/RenderModeRouter.h"
#include "audio/TimeStretchProcessor.h"
#include "audio/cache/CachedPlaybackAudioSource.h"
#include "deck/DeckTransport.h"
#include "deck/PhraseCounter.h"
#include "domain/BeatGridTiming.h"
#include "app/SettingsManager.h"
#include "library/CoverArtExtractor.h"
#include "library/LibraryCoverService.h"
#include "library/LibraryDatabase.h"
#include "waveform/WaveformAnalyzer.h"
#include "waveform/WaveformCache.h"

#include <QBuffer>
#include <QDateTime>
#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QVariantMap>
#include <juce_core/juce_core.h>
#include <juce_dsp/juce_dsp.h>
#include <taglib/fileref.h>
#include <taglib/tag.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <expected>
#include <ranges>
#include <vector>

#if JUCE_JACK && (JUCE_LINUX || JUCE_BSD)
#include <jack/jack.h>
#endif

#include <QPointer>
#include "audio/device/AudioDeviceService.h"


float DjEngine::getProgress() const
{
    const auto transport = m_transport->snapshot();
    if (transport.trackLengthSeconds > 0.0)
        return static_cast<float>(transport.audiblePositionSeconds / transport.trackLengthSeconds);
    return 0.0f;
}


float DjEngine::getDuration() const
{
    return static_cast<float>(m_transport->trackLengthSeconds());
}


double DjEngine::trackDurationSec() const
{
    return m_transport->trackLengthSeconds();
}



double DjEngine::getPosition() const
{
    if (fastSearchActive())
        return m_fastSearchPublishedPositionSeconds.load(std::memory_order_acquire);
    return m_transport->positionSeconds(m_scratch.scrubbing() || m_scratch.releaseGlide());
}

double DjEngine::getSlipPreviewPosition() const noexcept
{
    if (m_seekPreviewActive)
        return m_seekPreviewPosition;
    return m_transport->snapshot().backgroundPositionSeconds;
}


double DjEngine::getVisualPosition() const
{
    if (fastSearchActive())
        return m_fastSearchPublishedPositionSeconds.load(std::memory_order_acquire);
    if (m_scratch.scrubbing() || m_scratch.releaseGlide())
        return m_transport->playheadPositionAtomic();
    return m_transport->visualPositionSeconds(
        static_cast<double>(m_visualLatencyCompensationSeconds.load(std::memory_order_relaxed)));
}


double DjEngine::getVisualPositionQml() const
{
    return getVisualPosition();
}

double DjEngine::getCurrentBpm() const
{
    const double base = m_trackData ? m_trackData->bpmAt(getPosition()) : 0.0;
    return base > 0.0 ? base * getTempoRatio() : 0.0;
}


double DjEngine::loopPreviewOutPosition() const
{
    if (m_cueLoopController.activeLoop().active && m_cueLoopController.activeLoop().outSec > m_cueLoopController.activeLoop().inSec)
        return m_cueLoopController.activeLoop().outSec;

    if (!m_cueLoopController.activeLoop().inSet)
        return m_cueLoopController.activeLoop().outSec;

    const double trackLen = m_transport->trackLengthSeconds();
    if (trackLen <= 0.0)
        return m_cueLoopController.activeLoop().inSec;

    double outPos = static_cast<double>(getVisualPosition());
    if (m_quantizeEnabled)
        outPos = quantizedBeatAt(outPos);

    outPos = std::clamp(outPos, -PRE_ROLL_SECONDS, trackLen);

    constexpr double minLenSec = 0.001;
    if (outPos <= m_cueLoopController.activeLoop().inSec + minLenSec) {
        const double beatDur = beatDurationAround(m_cueLoopController.activeLoop().inSec);
        if (beatDur > 1e-4)
            outPos = std::min(trackLen, m_cueLoopController.activeLoop().inSec + beatDur);
    }

    return outPos;
}


double DjEngine::getPlayheadPositionAtomic() const
{
    if (fastSearchActive())
        return m_fastSearchPublishedPositionSeconds.load(std::memory_order_acquire);
    return m_transport->playheadPositionAtomic();
}


const std::atomic<double>* DjEngine::audioPlayheadSink() const noexcept
{
    return m_transport ? &m_transport->audioPlayheadSink() : nullptr;
}

const AudioPresentationClock* DjEngine::displayPresentationClock() const noexcept
{
    return m_audioPipeline ? m_audioPipeline->presentationClock() : nullptr;
}

std::uint64_t DjEngine::displayTrackGeneration() const noexcept
{
    return m_transport ? m_transport->trackGeneration() : 0;
}


QImage DjEngine::currentCoverImage() const
{
    if (!m_coverProvider || m_deckId.isEmpty())
        return {};

    return m_coverProvider->coverImage(m_deckId);
}


bool DjEngine::isPlaying() const
{
    return m_transport->playRequested();
}


TrackData* DjEngine::getTrackData() const
{
    return m_trackData;
}


void DjEngine::resetTrackLoadState()
{
    resetExternalCache();
    m_loadedAudioCacheHandle = {};
    m_emergencyLoop = false;
    m_lastAudibleLoopActive = false;
    m_usbCacheInterrupted = false;
    m_cacheRecoveryStopped = false;
    m_slipHotCuePad = -1;
    m_gateCuePad = -1;
    m_replacementLoadFailed = false;
    m_waveformDemand = {};
    m_primaryWaveformDemand = {};
    m_previewWaveformDemand = {};
    const bool seekPreviewWasActive = m_seekPreviewActive;
    m_seekPreviewActive = false;
    m_seekPreviewPosition = 0.0;
    m_overviewSeekWait.invalidate();
    m_quantizedOverviewSeekPending = false;
    if (seekPreviewWasActive)
        emit seekPreviewChanged();
    m_trackData->clear();
    m_currentSegments.clear();
    m_memoryCues.clear();
    m_currentTrackId.clear();
    if (m_analysisReloadRequired) {
        m_analysisReloadRequired = false;
        emit analysisReloadNoticeChanged();
    }
    m_performanceKey.clear();
    m_lastActiveLoopPosition = -1;
    m_externalSourceId.clear();
    m_usbPathRecovery.clear();
    m_usbEditSession.clear();
    m_usbInitialCues.clear();
    m_usbCuesModified = false;
    m_usbEditStatus.clear();
    m_usbEditsPending = false;
    m_usbGridOffsetMs = 0;
    m_usbLoopHotCueSlots.clear();
    emit usbEditStateChanged();
    m_readOnlyExternalTrack = false;
    if (!m_usbRemovalNotice.isEmpty()) {
        m_usbRemovalNotice.clear();
        emit usbRemovalNoticeChanged();
    }
    // Reset every cue/loop state under the new track generation, including
    // deferred quantized commands and any active loop.
    m_cueLoopController.beginTrack(m_trackLoader.currentGeneration());
    // A Key Shift offset is a per-track performance action, not a persistent
    // preference (unlike keylock itself) — a freshly loaded track starts at
    // its own root key.
    setKeySemitoneOffset(0.0);
    emit segmentsChanged();
    emit hotCuesChanged();
    emit savedLoopsChanged();
    emit memoryCuesChanged();
    emit beatgridLockedChanged();
}


void DjEngine::updateTrackDuration(double durationSec)
{
    const int mins = static_cast<int>(durationSec) / 60;
    const int secs = static_cast<int>(durationSec) % 60;
    m_trackDuration = QString("%1:%2").arg(mins).arg(secs, 2, 10, QChar('0'));
}


void DjEngine::attachCacheToTransport(AudioCacheHandle cacheHandle, double trackSampleRate,
                                      double trackDurationSeconds)
{
    m_transport->installPreparedTrack(cacheHandle,
        {m_trackLoader.currentGeneration(), trackSampleRate, trackDurationSeconds});
    syncScratchBridgeToTransport();
    // A newly loaded track starts at its beginning, and installPreparedTrack has
    // just zeroed every transport position to match. The handoff position given
    // to the render router has to agree: it used to be read from the outgoing
    // track's held position, so loading a new song into a deck left the readers
    // parked at the previous song's playhead instead of at 0.
    terminateScratchSession(0.0);
    ensureTransportRunningForPlayIntent();
}


void DjEngine::releaseTransportReaders()
{
    endFastSearch();
    terminateScratchSession(0.0);
    m_transport->clearTrack(m_trackLoader.currentGeneration(),
                            AudioCacheReleaseMode::WaitForReader);
}


void DjEngine::ejectTrack()
{
    if (m_hasTrack && isPlaying() && SettingsManager::getInstance().loadLock()) {
        m_trackLoadError = QStringLiteral("Load lock: stop this deck before ejecting");
        emit trackLoadErrorChanged();
        return;
    }
    resetExternalCache();
    m_trackLoader.requestCancel();
    if (!m_trackLoadError.isEmpty()) {
        m_trackLoadError.clear();
        emit trackLoadErrorChanged();
    }

    if (m_analyzer)
        m_analyzer->requestCancel();

    releaseTransportReaders();
    cancelStems();

    // Mark empty before clear()/dataCleared — waveform/FLX10 handlers must not
    // treat a mid-eject clear as a live track update.
    m_hasTrack = false;
    m_transport->setHeldPosition(0.0);

    resetTrackLoadState();

    m_trackTitle.clear();   m_trackArtist.clear();  m_trackAlbum.clear(); m_trackNumber.clear();
    m_trackFilePath.clear();
    m_trackGenre.clear();   m_trackComment.clear();
    m_trackKey.clear();     m_trackDuration.clear();
    m_hasCoverArt = false; m_coverArtUrl.clear();
    if (m_coverProvider)
        m_coverProvider->clearCover(m_deckId);

    emit trackEjected();
    emit trackMetadataChanged();
    emit progressChanged();
    emit playingChanged();
}


void DjEngine::togglePlay()
{
    if (forwardLinkAction("togglePlay"))
        return;
    if (latchGateCue()) return;
    if (m_transport->playRequested())
        pause();
    else
        play();
}


void DjEngine::play()
{
    if (inputExternal() || (m_linkPlaybackBlocked && !m_linkMirrorPlaying) || (m_usbCacheInterrupted && m_cacheRecoveryStopped))
        return;
    stopFrameCue();
    if (m_audioPipeline->cacheRecoveryState() == DeckAudioPipeline::CacheRecoveryState::Stopped) {
        if (m_usbCacheInterrupted)
            return;
        m_audioPipeline->clearSimulatedCacheRecovery();
        m_cacheRecoveryStopped = false;
    }
    const bool scratchActive = m_scratch.scrubbing() || m_scratch.releaseGlide();
    const bool changed = scratchActive
        ? m_transport->setPlayingDuringScratch(true)
        : m_transport->setPlaying(true);
    ensureTransportRunningForPlayIntent();
    alignToSyncMasterOnPlay();
    if (changed)
        emit playingChanged();
}


void DjEngine::pause()
{
    if (m_slipHotCuePad >= 0) endSlipHotCue(m_slipHotCuePad);
    if (m_pendingLoopMove || m_pendingBeatJump)
        cancelQuantizedCueJump();
    const bool scratchActive = m_scratch.scrubbing() || m_scratch.releaseGlide();
    if (!m_transport->playRequested() && !m_transport->audioRunning()
        && !m_transport->preRollActive() && !scratchActive) {
        return; // Already paused
    }

    if (m_audioPipeline->mixerPtr())
        m_audioPipeline->mixer().armClickFreeTransition();
    resetMainCueButtonState();

    // During scratch/release the platter reader owns the cursor. Pause changes
    // its destination to 0 instead of cancelling the session and cutting the
    // sound at the current sample. The eventual callback-owned handoff freezes
    // the normal reader at the exact coast endpoint.
    const bool playingChangedNow = scratchActive
        ? m_transport->setPlayingDuringScratch(false)
        : m_transport->setPlaying(false);
    if (playingChangedNow)
        emit playingChanged();
}


void DjEngine::ensureTransportRunningForPlayIntent()
{
    if (!m_transport->playRequested())
        return;

    if (fastSearchActive())
        return;

    // Pre-roll countdown manages its own transport start — don't interfere.
    if (m_transport->preRollActive())
        return;

    if (m_scratch.scrubbing() || m_scratch.releaseGlide() || !m_hasTrack) {
        return;
    }

    if (m_audioDeviceService.manager().getCurrentAudioDevice() == nullptr) {
        qWarning() << "[DjEngine] Play requested without a selected audio device; output remains silent";
        return;
    }

    if (m_transport->audioRunning()) {
        return;
    }

    const double len = m_transport->trackLengthSeconds();
    if (len <= 0.0) {
        qWarning() << "[DjEngine] cannot start transport: invalid length" << len;
        return;
    }

    // Keep transport stopped at true EOF. As soon as the playhead is moved
    // back from the end, this function resumes playback automatically.
    const double pos = m_transport->audioPositionSeconds();
    if (pos >= len - 0.0001) {
        return;
    }

    m_transport->ensureAudioRunning();
}


void DjEngine::setSnapAnchor(double positionSec, bool valid)
{
    m_transport->setVisualAnchor(positionSec, valid);
}


void DjEngine::armVisualSeekSettle()
{
    m_transport->armVisualSeekSettle();
}


void DjEngine::armSnapFromTransportPosition()
{
    m_transport->setVisualAnchor(m_transport->audioPositionSeconds(), true);
}


void DjEngine::freezeTransportAt(double positionSec)
{
    cancelQuantizedCueJump();
    m_transport->freezeAt(positionSec);
}


void DjEngine::syncScratchBridgeToTransport()
{
    if (!m_audioPipeline->renderModeRouterPtr())
        return;

    const double len = std::max(0.0, m_transport->trackLengthSeconds());
    m_audioPipeline->renderModeRouter().configureTrack(m_transport->sourceSampleRate(), len);
    m_audioPipeline->renderModeRouter().setReverse(m_transport->reverse());
    m_audioPipeline->renderModeRouter().setLoopRangeSeconds(m_cueLoopController.activeLoop().inSec, m_cueLoopController.activeLoop().outSec, m_cueLoopController.activeLoop().active, m_transport->sourceSampleRate());
    m_audioPipeline->renderModeRouter().setDeckTempoRatio(getTempoRatio());
    m_audioPipeline->renderModeRouter().setKeylockEnabled(m_keylock);

    const double pos = std::max(0.0, m_transport->audioPositionSeconds());
    m_audioPipeline->renderModeRouter().syncReadPositionSeconds(pos, m_transport->sourceSampleRate());
}


void DjEngine::setPosition(float progress)
{
    setPositionInternal(progress, false);
}

void DjEngine::setPositionInternal(double progress, bool resetSlipPosition,
                                   const DeckCueLoopController::ActiveLoopState* movedLoop, double sourceReference)
{
    if (m_usbCacheInterrupted)
        return;
    stopFrameCue();
    cancelQuantizedCueJump();
    double len = m_transport->trackLengthSeconds();
    if (len > 0.0) {
        const double newPos = std::clamp(progress * len,
                                         -PRE_ROLL_SECONDS,
                                         len);
        const double previousPos = getVisualPosition();
        DeckTransport::LoopRegion region;
        if (movedLoop && !m_transport->reverse())
            region = {true, movedLoop->inSec, movedLoop->outSec};
        if (!m_transport->seekToSeconds(newPos, resetSlipPosition, region.active ? &region : nullptr, sourceReference))
            return;
        if (movedLoop) {
            m_cueLoopController.activeLoop() = *movedLoop;
            if (!region.active)
                applyLoopRangeToAudioSource();
            emit loopChanged();
        }
        if (m_playLogged && (newPos < previousPos - 15.0 || newPos <= len * 0.10)) {
            m_playLogged = false;
            m_playedAccumSec = 0.0;
            m_playHistoryClock.restart();
        }
        ensureTransportRunningForPlayIntent();
        const double waveformPosition = std::max(0.0, newPos);
        m_trackLoader.setWaveformSeekHint(waveformPosition);
        if (m_analyzer && m_analyzer->isThreadRunning())
            m_analyzer->setSeekHint(waveformPosition);
        // A seek/cue/beat-jump must not wait for the next QML frame before it
        // becomes the visible publication target. The renderer will refine
        // the full viewport on that frame; this immediate update gets the
        // cursor chunk into the cache/analyzer's highest-priority slot now.
        if (m_primaryWaveformDemand.valid()) {
            auto demand = m_primaryWaveformDemand;
            demand.playheadSec = waveformPosition;
            updateWaveformDemand(demand);
        }
    }
    emit progressChanged();
}

void DjEngine::updateWaveformDemand(waveform::WaveformDemand demand)
{
    demand.generation = m_trackLoader.currentGeneration();
    m_primaryWaveformDemand = demand;
    publishCombinedWaveformDemand();
}

void DjEngine::updateWaveformPreviewDemand(waveform::WaveformDemand demand)
{
    demand.generation = m_trackLoader.currentGeneration();
    m_previewWaveformDemand = demand;
    publishCombinedWaveformDemand();
}

void DjEngine::clearWaveformPreviewDemand()
{
    m_previewWaveformDemand = {};
    publishCombinedWaveformDemand();
}

void DjEngine::publishCombinedWaveformDemand()
{
    if (!m_primaryWaveformDemand.valid())
        return;

    auto combined = m_primaryWaveformDemand;
    combined.generation = m_trackLoader.currentGeneration();
    if (m_previewWaveformDemand.valid()
        && m_previewWaveformDemand.generation == combined.generation) {
        waveform::setPreviewViewport(combined, m_previewWaveformDemand);
    } else {
        waveform::clearPreviewViewport(combined);
    }

    m_waveformDemand = combined;
    m_trackLoader.setWaveformDemand(combined);
    if (m_analyzer)
        m_analyzer->setWaveformDemand(combined);
}


float DjEngine::vuLevelL() const
{
    return m_audioPipeline->mixerPtr() ? m_audioPipeline->mixer().m_peakL.load(std::memory_order_relaxed) : 0.0f;
}


float DjEngine::vuLevelR() const
{
    return m_audioPipeline->mixerPtr() ? m_audioPipeline->mixer().m_peakR.load(std::memory_order_relaxed) : 0.0f;
}


float DjEngine::takePreFaderFeedbackPeak() noexcept
{
    return m_audioPipeline->mixerPtr() ? m_audioPipeline->mixer().takePreFaderFeedbackPeak() : 0.0f;
}


float DjEngine::preFaderVuLevelL() const
{
    return m_lastNotifiedPreVuL;
}


float DjEngine::preFaderVuLevelR() const
{
    return m_lastNotifiedPreVuR;
}

float DjEngine::masterVuLevelL() const
{
    return AudioEngine::masterVuL_s();
}

float DjEngine::masterVuLevelR() const
{
    return AudioEngine::masterVuR_s();
}

bool DjEngine::onAir() const
{
    return AudioEngine::deckOnAir(m_deckIndex);
}


bool DjEngine::clipDetected() const
{
    // Master clip detection now comes from AudioEngine (summed signal).
    return AudioEngine::masterClipDetected_s();
}


float DjEngine::gainReduction() const
{
    return AudioEngine::gainReduction();
}


DeckAudioPipeline& DjEngine::audioEndpoint() const noexcept
{
    return *m_audioPipeline;
}

bool DjEngine::isReverse() const { return m_transport->reverse(); }
bool DjEngine::slipActive() const { return m_transport->slipEnabled(); }
bool DjEngine::slipReverseActive() const { return m_transport->slipReverseActive(); }
bool DjEngine::isSlipDiverted() const
{
    return m_transport->slipDiverted(
        m_cueLoopController.activeLoop().active || m_slipHotCuePad >= 0,
        m_scratch.scrubbing() || m_scratch.releaseGlide());
}

bool DjEngine::slipPreviewActive() const
{
    return m_seekPreviewActive || (m_transport->playRequested() && isSlipDiverted());
}

void DjEngine::beginSeekPreview(float progress)
{
    if (!m_hasTrack || m_usbCacheInterrupted || !std::isfinite(progress)
        || m_transport->trackLengthSeconds() <= 0.0)
        return;
    m_overviewSeekWait.invalidate();
    if (m_quantizedOverviewSeekPending) {
        m_quantizedOverviewSeekPending = false;
        m_cueLoopController.cancelCueJump();
    }
    if (m_seekPreviewActive) {
        updateSeekPreview(progress);
        return;
    }
    m_seekPreviewActive = true;
    const double previousPosition = m_seekPreviewPosition;
    updateSeekPreview(progress);
    if (qFuzzyCompare(previousPosition, m_seekPreviewPosition))
        emit seekPreviewChanged();
}

void DjEngine::updateSeekPreview(float progress)
{
    if (!m_seekPreviewActive || !std::isfinite(progress))
        return;
    const double length = m_transport->trackLengthSeconds();
    if (length <= 0.0)
        return;
    double position = std::clamp(static_cast<double>(progress), 0.0, 1.0) * length;
    if (m_quantizeEnabled)
        position = quantizedBeatAt(position);
    position = std::clamp(position, 0.0, length);
    (void)m_audioPipeline->prepareOverviewSeek(position, false, m_transport->reverse());
    if (qFuzzyCompare(m_seekPreviewPosition, position))
        return;
    m_seekPreviewPosition = position;
    emit seekPreviewChanged();
}

void DjEngine::commitSeekPreview()
{
    if (!m_seekPreviewActive || m_quantizedOverviewSeekPending || m_overviewSeekWait.isValid())
        return;
    m_overviewSeekWait.start();
    serviceOverviewSeek();
}

void DjEngine::serviceOverviewSeek()
{
    if (!m_seekPreviewActive)
        return;
    if (m_usbCacheInterrupted) {
        cancelSeekPreview();
        return;
    }
    if (m_overviewSeekWait.isValid() && m_overviewSeekWait.hasExpired(1500)) {
        qWarning() << "[DjEngine] Overview seek timed out waiting for decoded audio";
        cancelSeekPreview();
        return;
    }
    const bool ready = m_audioPipeline->prepareOverviewSeek(
        m_seekPreviewPosition, m_overviewSeekWait.isValid() || m_quantizedOverviewSeekPending,
        m_transport->reverse());
    if (!ready)
        return;
    if (m_quantizedOverviewSeekPending && !m_transport->audioRunning()) {
        m_cueLoopController.cancelCueJump();
        m_quantizedOverviewSeekPending = false;
        finishOverviewSeek();
        return;
    }
    if (!m_overviewSeekWait.isValid())
        return;
    m_overviewSeekWait.invalidate();
    const double length = m_transport->trackLengthSeconds();
    const double target = m_seekPreviewPosition;

    if (m_quantizeEnabled && m_transport->audioRunning()
        && !m_transport->preRollActive() && target >= 0.0 && length > 0.0) {
        scheduleQuantizedCueJump(target);
        m_quantizedOverviewSeekPending = true;
        return;
    }

    finishOverviewSeek();
}

void DjEngine::finishOverviewSeek()
{
    const double length = m_transport->trackLengthSeconds();
    const double target = m_seekPreviewPosition;
    m_overviewSeekWait.invalidate();
    m_seekPreviewActive = false;
    if (length > 0.0)
        setPositionInternal(target / length, true);
    emit seekPreviewChanged();
}

void DjEngine::cancelSeekPreview()
{
    if (!m_seekPreviewActive)
        return;
    m_overviewSeekWait.invalidate();
    if (m_quantizedOverviewSeekPending) {
        cancelQuantizedCueJump();
        return;
    }
    m_seekPreviewActive = false;
    emit seekPreviewChanged();
}

void DjEngine::setCueEnabled(bool value)
{
    const bool previous = AudioEngine::pflEnabled(m_deckIndex);
    AudioEngine::setPflEnabled(m_deckIndex, value);
    if (previous != value)
        emit cueEnabledChanged();
}

void DjEngine::setLinkPlaybackBlocked(bool blocked)
{
    if (blocked == m_linkPlaybackBlocked)
        return;
    m_linkPlaybackBlocked = blocked;
    if (blocked && m_transport->playRequested())
        pause();
}

void DjEngine::setInputOwnership(int ownership)
{
    ownership = std::clamp(ownership, 0, 2);
    if (ownership == m_inputOwnership)
        return;
    m_inputOwnership = ownership;
    if (ownership == 2)
        pause();
    AudioEngine::setDeckInputSuppressed(m_deckIndex, ownership == 2);
    emit inputOwnershipChanged();
}

bool DjEngine::cueEnabled() const
{
    return AudioEngine::pflEnabled(m_deckIndex);
}

bool DjEngine::masterCueEnabled() const
{
    return AudioEngine::masterCueEnabled();
}

double DjEngine::headphoneMix() const
{
    return static_cast<double>(AudioEngine::headphoneMix());
}

void DjEngine::setMasterCueEnabled(bool value)
{
    const bool previous = AudioEngine::masterCueEnabled();
    AudioEngine::setMasterCueEnabled(value);
    if (previous != value)
        emit masterCueEnabledChanged();
}

void DjEngine::setHeadphoneMix(double value)
{
    const float clamped = static_cast<float>(std::clamp(value, 0.0, 1.0));
    const float previous = static_cast<float>(AudioEngine::headphoneMix());
    AudioEngine::setHeadphoneMix(clamped);
    if (std::abs(previous - clamped) > 0.0001f)
        emit headphoneMixChanged();
}

void DjEngine::setQuantizeEnabled(bool enabled)
{
    if (m_quantizeEnabled == enabled)
        return;
    if (!enabled && (m_pendingLoopMove || m_pendingBeatJump))
        cancelQuantizedCueJump();
    m_quantizeEnabled = enabled;
    persistPerformanceToggle("quantize", enabled);
    emit quantizeEnabledChanged();
}

void DjEngine::setReverse(bool on)
{
    if (on && m_usbCacheInterrupted)
        return;
    if (m_transport->slipReverseActive())
        setSlipReverseHeld(false);
    if (m_transport->reverse() == on)
        return;
    const bool wasSlipDiverted = isSlipDiverted();
    m_transport->setReverse(on);
    if (m_cueLoopController.activeLoop().active)
        applyLoopRangeToAudioSource();
    updateSpeedAndPitch();
    if (!on && wasSlipDiverted && !isSlipDiverted())
        returnToSlipPosition();
    emit reverseChanged();
}

void DjEngine::setSlip(bool on)
{
    if (m_transport->slipReverseActive())
        setSlipReverseHeld(false);
    if (!on && m_slipHotCuePad >= 0) endSlipHotCue(m_slipHotCuePad);
    const bool wasSlipDiverted = isSlipDiverted();
    if (!m_transport->setSlipEnabled(on))
        return;
    if (!on && wasSlipDiverted && !isSlipDiverted())
        returnToSlipPosition();
    emit slipChanged();
}

void DjEngine::setSlipReverseHeld(bool held)
{
    const auto& loop = m_cueLoopController.activeLoop();
    const bool changed = held
        ? !m_usbCacheInterrupted && m_transport->beginSlipReverse(
            isSlipDiverted(), {loop.active, loop.inSec, loop.outSec})
        : m_transport->endSlipReverse();
    if (!changed)
        return;
    if (m_cueLoopController.activeLoop().active)
        applyLoopRangeToAudioSource();
    updateSpeedAndPitch();
    emit reverseChanged();
    emit slipChanged();
}

void DjEngine::returnToSlipPosition()
{
    m_transport->returnToSlipPosition();
}


void DjEngine::loadTrack(const QString& rawPath)
{
    if (forwardLinkLoad(QUrl(rawPath).isLocalFile() ? QUrl(rawPath).toLocalFile() : rawPath))
        return;
    beginTrackLoad(rawPath);
}

void DjEngine::setLibraryPlayback(bool enabled)
{
    AudioEngine::setLibraryPlayback(enabled);
}

QString DjEngine::localPathForDrop(const QUrl& url) const
{
    return url.isLocalFile() ? url.toLocalFile() : QString();
}

void DjEngine::reportTrackLoadError(const QString& message)
{
    m_trackLoadError = message;
    emit trackLoadErrorChanged();
}

void DjEngine::loadExternalTrack(const QVariantMap& request)
{
    if (forwardLinkLoad(request.value(QStringLiteral("filePath")).toString()))
        return;
    const auto sourceType = request.value(QStringLiteral("sourceType")).toString();
    const auto& settings = SettingsManager::getInstance();
    // "brockLink": a track of a linked BROCKDJ player, played with that player's analysis.
    const bool allowed = sourceType == QStringLiteral("brockLink") ? true
        : sourceType == QStringLiteral("localRb")
        ? settings.getUiState("localRbEnabled", "1") == "1"
        : (sourceType == QStringLiteral("rekordboxDevice") || sourceType == QStringLiteral("engineDj"))
            && settings.usbLibraryReadEnabled();
    if (!allowed || !request.value(QStringLiteral("readOnlyExternal")).toBool()) {
        reportTrackLoadError(QStringLiteral("Rejected untrusted external track request"));
        return;
    }

    const QString path = request.value(QStringLiteral("filePath")).toString();
    ExternalTrackLoadSnapshot external;
    external.usbEditSession = request.value("usbEditSession").toString();
    external.sourceId = request.value(QStringLiteral("sourceId")).toString();
    external.sourceAwareId = request.value(QStringLiteral("trackId")).toString();
    external.artworkPath = request.value(QStringLiteral("artworkPath")).toString();
    external.usbPathRecovery = request.value(QStringLiteral("usbPathRecovery")).toString();
    external.metadata.title = request.value(QStringLiteral("title")).toString();
    external.metadata.artist = request.value(QStringLiteral("artist")).toString();
    external.metadata.album = request.value(QStringLiteral("album")).toString();
    external.metadata.genre = request.value(QStringLiteral("genre")).toString();
    external.metadata.comment = request.value(QStringLiteral("comment")).toString();
    external.metadata.key = request.value(QStringLiteral("key")).toString();
    external.metadata.tagBpm = request.value(QStringLiteral("bpm")).toDouble();
    external.metadata.durationSec = request.value(QStringLiteral("durationSec")).toDouble();

    const QByteArray preview = request.value(QStringLiteral("waveformPreview")).toByteArray();
    if (preview.size() <= 4096) {
        external.analysis.overviewWaveform.reserve(preview.size());
        for (const char value : preview) {
            TrackData::RgbWaveformFrame frame;
            frame.peak = static_cast<float>(static_cast<quint8>(value) & 0x1fU) / 31.0f;
            // PWAV has amplitude/intensity only, not spectral or RMS data.
            frame.bass = frame.mid = frame.treble = frame.peak;
            external.analysis.overviewWaveform.append(frame);
        }
    }
    auto& detail = external.analysis.waveformDetail;
    detail.format = static_cast<rekordbox::WaveformDetail::Format>(
        request.value(QStringLiteral("waveformDetailFormat")).toInt());
    detail.columns = request.value(QStringLiteral("waveformDetail")).toByteArray();

    const QVariantList beatValues = request.value(QStringLiteral("beats")).toList();
    external.analysis.beats.reserve(static_cast<size_t>(beatValues.size()));
    double lastPosition = -1.0;
    double lastTempo = -1.0;
    // The first downbeat is bar 1. Beats in front of it (a pickup) count back from bar 0, which
    // the display shows as -1 (there is no zero), so a grid that starts off the bar still
    // puts its first downbeat marker at 1.
    int barIndex = 0;
    for (const QVariant& value : beatValues) {
        const int firstBeatInBar = value.toMap().value(QStringLiteral("beatInBar")).toInt();
        if (firstBeatInBar >= 1 && firstBeatInBar <= 4) {
            barIndex = firstBeatInBar > 1 ? -1 : 0;
            break;
        }
    }
    bool sawBeat = false;
    bool dynamicTempo = false;
    for (qsizetype beatIndex = 0; beatIndex < beatValues.size(); ++beatIndex) {
        const QVariantMap map = beatValues[beatIndex].toMap();
        const double position = map.value(QStringLiteral("positionSec")).toDouble();
        double bpm = map.value(QStringLiteral("bpm")).toDouble();
        const int beatInBar = map.value(QStringLiteral("beatInBar")).toInt();
        if (bpm == 0.0 && beatIndex + 1 < beatValues.size()) {
            const double nextPosition = beatValues[beatIndex + 1].toMap()
                .value(QStringLiteral("positionSec")).toDouble();
            if (nextPosition > position)
                bpm = 60.0 / (nextPosition - position);
        } else if (bpm == 0.0 && lastTempo > 0.0) {
            bpm = lastTempo;
        }
        if (!std::isfinite(position) || position < 0.0 || position <= lastPosition
            || !std::isfinite(bpm) || bpm <= 0.0 || bpm > 1000.0
            || beatInBar < 1 || beatInBar > 4) {
            qWarning() << "[DjEngine] Invalid imported beat entry" << beatIndex;
            continue;
        }
        if (lastPosition >= 0.0 && lastTempo > 0.0
            && std::abs((position - lastPosition) - 60.0 / lastTempo) > 0.0021)
            dynamicTempo = true;
        if (sawBeat && beatInBar == 1)
            ++barIndex;
        TrackData::BeatMarker marker;
        marker.positionSec = position;
        marker.isDownbeat = beatInBar == 1;
        marker.barIndex = barIndex;
        marker.barNumber = barIndex + 1;
        marker.beatInBar = beatInBar;
        marker.confidence = 1.0f;
        marker.lockedByUser = true;
        external.analysis.beats.push_back(marker);
        if (lastTempo < 0.0 || std::abs(lastTempo - bpm) > 0.001) {
            if (lastTempo > 0.0)
                dynamicTempo = true;
            external.analysis.beatGridInfo.tempoNodes.push_back(
                {position, bpm, 1.0f});
            lastTempo = bpm;
        }
        if (external.analysis.bpm <= 0.0)
            external.analysis.bpm = bpm;
        lastPosition = position;
        sawBeat = true;
    }
    if (external.analysis.hasBeatgrid()) {
        external.analysis.beatGridInfo.type = dynamicTempo
            ? TrackData::BeatGridType::DynamicTempo
            : TrackData::BeatGridType::ConstantTempo;
        external.analysis.beatGridInfo.lockedByUser = true;
        external.analysis.beatGridInfo.origin = TrackData::AnalysisOrigin::RekordboxDevice;
    }

    auto decodeCues = [](const QVariantList& values) {
        QVector<ImportedCueSnapshot> result;
        result.reserve(std::min<qsizetype>(values.size(), 64));
        for (const QVariant& value : values) {
            const QVariantMap map = value.toMap();
            ImportedCueSnapshot cue;
            cue.index = map.value(QStringLiteral("hotCueIndex"), -1).toInt();
            cue.positionSec = map.value(QStringLiteral("positionSec")).toDouble();
            cue.loopEndSec = map.value(QStringLiteral("loopEndSec"), -1.0).toDouble();
            cue.label = map.value(QStringLiteral("label")).toString();
            cue.color = map.value(QStringLiteral("color")).toString();
            if (std::isfinite(cue.positionSec) && cue.positionSec >= 0.0)
                result.append(cue);
            if (result.size() >= 64)
                break;
        }
        return result;
    };
    external.analysis.hotCues = decodeCues(
        request.value(QStringLiteral("hotCues")).toList());
    external.analysis.memoryCues = decodeCues(
        request.value(QStringLiteral("memoryCues")).toList());
    external.analysis.loops = decodeCues(
        request.value(QStringLiteral("loops")).toList());
    if (external.analysis.hasBeatgrid()) {
        const auto phrases = request.value(QStringLiteral("phrases")).toList();
        auto& segments = external.analysis.phrases;
        segments.reserve(static_cast<std::size_t>(phrases.size()));
        float previousEnd = 0.0f;
        for (const auto& value : phrases) {
            const auto map = value.toMap();
            bool startOk = false;
            bool endOk = false;
            const float start = map.value(QStringLiteral("startTime")).toFloat(&startOk);
            const float end = map.value(QStringLiteral("endTime")).toFloat(&endOk);
            const auto label = map.value(QStringLiteral("label")).toString();
            if (!startOk || !endOk || !std::isfinite(start) || !std::isfinite(end) || start < previousEnd
                || end <= start || label.isEmpty()) {
                segments.clear();
                break;
            }
            segments.push_back({label, start, end, map.value(QStringLiteral("colorHex")).toString(), 1.0f});
            previousEnd = end;
        }
    }
    beginTrackLoad(path, std::move(external));
}

void DjEngine::externalSourceUnavailable(const QString& sourceId)
{
    if (m_usbCacheInterrupted || (sourceId != m_externalSourceId && sourceId != m_usbCacheSourceId))
        return;
    finishUsbEjectPreparation(sourceId);
    if (m_externalCacheTimer)
        m_externalCacheTimer->stop();
    if (!m_usbEditSession.isEmpty()) {
        m_usbEditSession.clear();
        emit usbEditStateChanged();
    }
    if (!m_externalCacheReady && !m_usbCacheInterrupted
        && m_audioPageCache.sealTrack(m_loadedAudioCacheHandle)) {
        m_externalCacheReady = true;
        m_externalCacheProgress = 1.0;
        emit externalCacheProgressChanged();
    }
    if (!m_externalCacheReady && !m_usbCacheInterrupted) {
        const double position = m_transport->audioPositionSeconds();
        cancelQuantizedCueJump();
        if (fastSearchActive())
            endFastSearch();
        if (m_scratch.scrubbing() || m_scratch.releaseGlide())
            terminateScratchSession(position);
        if (m_slipLoopActive)
            endSlipLoop();
        if (m_slipHotCuePad >= 0)
            endSlipHotCue(m_slipHotCuePad);
        setReverse(false);
        m_usbCacheInterrupted = true;
        m_cacheRecoveryStopped = !m_audioPipeline->armCacheRecovery(position, beatDurationAround(position));
        if (m_cacheRecoveryStopped)
            pause();
        else
            ensureTransportRunningForPlayIntent();
    }
    const QString error = m_externalCacheReady
        ? QStringLiteral("USB device removed; this track is fully cached and will continue playing")
        : m_cacheRecoveryStopped ? QStringLiteral("USB device removed; uncached deck stopped safely")
                                 : QStringLiteral("USB device removed; Emergency Loop armed at the cache boundary");
    if (m_usbRemovalNotice != error) {
        m_usbRemovalNotice = error;
        emit usbRemovalNoticeChanged();
    }
}

bool DjEngine::audibleLoopActive() const noexcept
{
    const auto& loop = m_cueLoopController.activeLoop();
    if (loop.active && (loop.inSec < 0.0 || isReverse()))
        return true;
    return m_audioPipeline->confirmedLoopActive();
}

void DjEngine::syncCacheRecovery()
{
    using State = DeckAudioPipeline::CacheRecoveryState;
    const auto state = m_audioPipeline->cacheRecoveryState();
    if (state == State::Looping && !m_emergencyLoop) {
        const auto presentation = m_audioPipeline->presentationPosition();
        if (presentation.loopEnd <= presentation.loopStart)
            return;
        m_cueLoopController.activeLoop() = {true, true, presentation.loopStart,
            presentation.loopEnd, beatCountBetween(presentation.loopStart, presentation.loopEnd)};
        m_emergencyLoop = true;
        emit loopChanged();
        if (m_usbCacheInterrupted) {
            m_usbRemovalNotice = QStringLiteral("USB device removed; Emergency Loop active");
            emit usbRemovalNoticeChanged();
        }
    } else if (state == State::Stopped && !m_cacheRecoveryStopped) {
        m_cacheRecoveryStopped = true;
        m_cueLoopController.activeLoop().active = false;
        pause();
        if (m_usbCacheInterrupted) {
            m_usbRemovalNotice = QStringLiteral("USB device removed; not enough cached audio for an Emergency Loop");
            emit usbRemovalNoticeChanged();
        } else {
            reportTrackLoadError(QStringLiteral("Not enough cached audio for the Emergency Loop test"));
        }
    }
}

void DjEngine::ejectExternalSource(const QString& sourceId)
{
    if (m_readOnlyExternalTrack && sourceId == m_externalSourceId && !m_externalCacheReady)
        ejectTrack();
}

void DjEngine::beginTrackLoad(
    QString rawPath, std::optional<ExternalTrackLoadSnapshot> external)
{
    // Any newer load supersedes a pending Instant Double.
    m_instantDoubleSource.clear();
    if (m_hasTrack && isPlaying() && !emergencyLoopActive() && SettingsManager::getInstance().loadLock()) {
        m_trackLoadError = QStringLiteral("Load lock: stop this deck before loading another track");
        emit trackLoadErrorChanged();
        return;
    }
    stopFrameCue();
    m_trackLoader.setAutoCueOptions(SettingsManager::getInstance().autoCueEnabled(),
                                    SettingsManager::getInstance().autoCueThresholdDb());
    QPointer<DjEngine> safeThis(this);
    AudioPageCache* const cache = &m_audioPageCache;
    auto completion = [safeThis, cache](TrackLoadResult result) mutable {
            if (!safeThis) {
                cache->releaseTrack(result.cacheHandle);
                return;
            }
            QMetaObject::invokeMethod(safeThis.data(),
                [safeThis, cache, result = std::move(result)]() mutable {
                    if (safeThis)
                        safeThis->applyPreparedTrack(std::move(result));
                    else
                        cache->releaseTrack(result.cacheHandle);
                },
                Qt::QueuedConnection);
        };
    auto renderChunk = [safeThis](std::uint64_t generation, int totalLines,
                   int linesPerSecond, WaveformLineBatch chunks) {
            if (!safeThis)
                return;
            QMetaObject::invokeMethod(safeThis.data(),
                [safeThis, generation, totalLines, linesPerSecond,
                 chunks = std::move(chunks)]() mutable {
                    if (!safeThis
                        || generation != safeThis->m_trackLoader.currentGeneration()
                        || generation != safeThis->m_transport->trackGeneration()
                        || generation == safeThis->m_reanalyzedVisualGeneration
                        || !safeThis->m_trackData) {
                        return;
                    }
                    safeThis->m_trackData->applyCachedWaveformLineBatch(
                        totalLines, linesPerSecond, std::move(chunks));
                },
                Qt::QueuedConnection);
        };
    auto visualCompletion = [safeThis](TrackVisualResult result) mutable {
        if (!safeThis)
            return;
        QMetaObject::invokeMethod(
            safeThis.data(),
            [safeThis, result = std::move(result)]() mutable {
                if (safeThis)
                    safeThis->applyPreparedTrackVisuals(std::move(result));
            },
            Qt::QueuedConnection);
    };
    // Keep the installed track and its waveform until a replacement succeeds.
    if (external)
        m_trackLoader.loadExternalTrack(std::move(rawPath), std::move(*external),
                                       std::move(completion), std::move(renderChunk),
                                       std::move(visualCompletion));
    else
        m_trackLoader.loadTrack(std::move(rawPath), std::move(completion),
                               std::move(renderChunk), std::move(visualCompletion));
}

void DjEngine::applyPreparedTrack(TrackLoadResult result)
{
    if (result.generation != m_trackLoader.currentGeneration()) {
        m_audioPageCache.releaseTrack(result.cacheHandle);
        return;
    }
    // A paused deck may have been started while the worker was loading.
    if (m_hasTrack && isPlaying() && !emergencyLoopActive() && SettingsManager::getInstance().loadLock()) {
        m_audioPageCache.releaseTrack(result.cacheHandle);
        m_trackLoadError = QStringLiteral("Load lock: deck started while the track was loading");
        emit trackLoadErrorChanged();
        return;
    }
    if (!result.succeeded()) {
        m_replacementLoadFailed = m_hasTrack;
        qWarning() << "[DeckTrackLoader] load failed:" << result.errorMessage;
        reportTrackLoadError(result.errorMessage);
        return;
    }

    if (!m_trackLoadError.isEmpty()) {
        m_trackLoadError.clear();
        emit trackLoadErrorChanged();
    }

    if (m_analyzer)
        m_analyzer->requestCancel();

    auto preparedCacheHandle = result.cacheHandle;

    resetTrackLoadState();
    m_trackTitle = result.metadata.title;
    m_trackArtist = result.metadata.artist;
    m_trackAlbum = result.metadata.album;
    m_trackNumber = result.metadata.trackNumber;
    m_trackGenre = result.metadata.genre;
    m_trackComment = result.metadata.comment;
    m_trackKey = result.metadata.key;
    m_trackFilePath = result.canonicalPath;
    m_trackDuration.clear();
    m_hasCoverArt = false;
    m_coverArtUrl.clear();
    if (m_coverProvider)
        m_coverProvider->clearCover(m_deckId);

    const bool hasExternalGrid = result.external
        && result.external->analysis.hasBeatgrid();
    if (result.metadata.tagBpm > 0.0 && !hasExternalGrid) {
        m_trackData->setBpmData(result.metadata.tagBpm, 0, result.metadata.sampleRate);
        m_trackData->ensureProvisionalBeatgrid(result.metadata.durationSec);
    }

    m_hasTrack = true;
    updateTrackDuration(result.metadata.durationSec);
    attachCacheToTransport(preparedCacheHandle, result.metadata.sampleRate,
                           result.metadata.durationSec);
    m_loadedAudioCacheHandle = preparedCacheHandle;
    clearLoop();
    cancelStems();
    m_stemHandle = preparedCacheHandle;
    if (SettingsManager::getInstance().stemsEnabled())
        separateStems();

    bool hasReusableAnalysis = false;
    if (result.external) {
        m_readOnlyExternalTrack = true;
        m_usbEditSession = result.external->usbEditSession;
        m_usbGridOffsetMs = 0;
        m_usbEditStatus.clear();
        emit usbEditStateChanged();
        m_externalSourceId = result.external->sourceId;
        m_usbPathRecovery = result.external->usbPathRecovery;
        beginExternalCache(preparedCacheHandle);
        m_currentTrackId.clear();
        m_playLogged = false;
        if (hasExternalGrid) {
            const auto& imported = result.external->analysis;
            TrackData::ConfidenceInfo confidence;
            confidence.bpmConfidence = 1.0f;
            confidence.beatConfidence = 1.0f;
            confidence.downbeatConfidence = 1.0f;
            confidence.gridConfidence = 1.0f;
            const qint64 firstBeatSample = static_cast<qint64>(std::llround(
                imported.beats.front().positionSec * result.metadata.sampleRate));
            m_trackData->setBpmData(imported.bpm, firstBeatSample,
                                    result.metadata.sampleRate, imported.beats,
                                    confidence, imported.beatGridInfo);
            hasReusableAnalysis = true;
        }
        auto& phrases = result.external->analysis.phrases;
        if (!phrases.empty() && phrases.back().endTime > result.metadata.durationSec + 0.001)
            phrases.clear();
        m_trackData->setSegmentsData(std::move(phrases), TrackData::SegmentOrigin::Rekordbox);
        installExternalCues(*result.external);
        m_performanceKey = QStringLiteral("external:") + result.external->sourceAwareId;
    } else {
        hasReusableAnalysis = hydrateLibraryStateForTrack(
            result.canonicalPath, result.metadata.durationSec);
    }
    if (!result.external) m_performanceKey = QStringLiteral("local:") + m_currentTrackId;
    loadPerformanceExtras();
    emit usbEditStateChanged();
    m_currentLoadHasReusableAnalysis = hasReusableAnalysis;

    if (result.autoCueSec > 0.0
        && m_cueLoopController.mainCue().positionSec < 0.0
        && !m_transport->playRequested()
        && !m_transport->audioRunning()) {
        m_cueLoopController.mainCue().positionSec = result.autoCueSec;
        emit mainCueChanged();
        m_transport->seekAudioToSeconds(result.autoCueSec);
    }

    emit trackMetadataChanged();
    emit trackLoaded();

    if (m_instantDoubleSource && result.generation == m_instantDoubleGeneration) {
        const QPointer<DjEngine> source = m_instantDoubleSource;
        m_instantDoubleSource.clear();
        if (source && source->hasTrack())
            applyInstantDouble(*source);
    }
}

bool DjEngine::instantDoubleFrom(DjEngine* source)
{
    if (!source || source == this || !source->hasTrack() || source->trackFilePath().isEmpty())
        return false;
    if (forwardLinkLoad(source->trackFilePath()))
        return true;
    const auto before = m_trackLoader.currentGeneration();
    beginTrackLoad(source->trackFilePath());
    const auto after = m_trackLoader.currentGeneration();
    if (after == before)
        return false;
    m_instantDoubleSource = source;
    m_instantDoubleGeneration = after;
    return true;
}

void DjEngine::applyInstantDouble(DjEngine& source)
{
    setKeylock(source.keylock());
    setKeySemitoneOffset(source.keySemitoneOffset());
    if (!syncEnabled())
        setTempoPercent(source.getTempoPercent());
    const double length = m_transport->trackLengthSeconds();
    if (length > 0.0)
        setPositionInternal(source.getVisualPosition() / length, true);
    if (source.isPlaying())
        play();
}

void DjEngine::applyPreparedTrackVisuals(TrackVisualResult result)
{
    if (!m_hasTrack || result.generation != m_trackLoader.currentGeneration()
        || result.generation != m_transport->trackGeneration())
        return;

    const bool acceptLoadedWaveform = result.generation != m_reanalyzedVisualGeneration;
    if (acceptLoadedWaveform && !result.importedWaveform.empty()) {
        m_trackData->initializeCachedWaveformLines(result.waveformRenderTotalLines,
            result.waveformRenderLinesPerSecond, std::move(result.instantOverview));
        m_trackData->applyCachedWaveformLineBatch(result.waveformRenderTotalLines,
            result.waveformRenderLinesPerSecond, std::move(result.importedWaveform));
    } else if (acceptLoadedWaveform && result.waveformCacheLoaded) {
        const int expected = result.waveformCache.totalExpected > 0
            ? result.waveformCache.totalExpected : result.waveformCache.waveform.size();
        m_trackData->setTotalExpected(expected);
        m_trackData->installCachedWaveform(
            std::move(result.waveformCache.waveform),
            result.waveformCache.globalMaxPeak,
            std::move(result.waveformCache.spectral),
            std::move(result.waveformCache.peakMip),
            std::move(result.waveformCache.preparedLines),
            std::move(result.instantOverview));
    } else if (acceptLoadedWaveform && result.waveformRenderCacheDeferred) {
        m_trackData->initializeCachedWaveformLines(
            result.waveformRenderTotalLines,
            result.waveformRenderLinesPerSecond,
            std::move(result.instantOverview));
        if (!result.waveformCache.peakMip.isEmpty())
            m_trackData->setPeakMipData(std::move(result.waveformCache.peakMip));
    } else if (acceptLoadedWaveform && !result.instantOverview.isEmpty()) {
        m_trackData->setTotalExpected(std::max(1, result.instantOverviewExpected));
        m_trackData->setOverviewRgbData(std::move(result.instantOverview));
    }

    const bool hasReusableWaveform = result.waveformCacheLoaded || result.waveformRenderTotalLines > 0
        || result.waveformRenderCacheAvailable;
    const bool needsLocalPhrases = !m_readOnlyExternalTrack && m_currentSegments.isEmpty();
    if (acceptLoadedWaveform && m_analyzer
        && (!hasReusableWaveform || !m_currentLoadHasReusableAnalysis || needsLocalPhrases)) {
        m_analyzer->queueAnalysis(
            result.canonicalPath, m_transport->audioPositionSeconds(),
            result.generation, m_trackData->createAnalysisSeed(),
            SettingsManager::getInstance().analysisOptions(), false, !m_readOnlyExternalTrack, analysisVocalStems());
        syncAnalyzerRealtimeInteractionHint();
    }

    if (!result.coverImage.isNull() && m_coverProvider) {
        m_coverProvider->setCoverImage(m_deckId, result.coverImage);
        m_coverArtUrl = QString("image://coverart/%1?t=%2")
                            .arg(m_deckId)
                            .arg(QDateTime::currentMSecsSinceEpoch());
        m_hasCoverArt = true;
        if (m_libraryCoverService && !m_currentTrackId.isEmpty() && !result.coverBytes.isEmpty())
            m_libraryCoverService->publishCover(m_currentTrackId, result.coverBytes);
        emit trackMetadataChanged();
    }
    emit progressChanged();
}

#include "deck/DjEngine.h"

#include "audio/DeckAudioPipeline.h"
#include "deck/DeckTransport.h"
#include "domain/TrackData.h"
#include "sync/DeckSync.h"

#include <QFileInfo>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <limits>
#include <ranges>

namespace {

constexpr int kBeatsPerBar = 4;

QString normalizedTrackPath(const QString& path)
{
    if (path.isEmpty())
        return {};
    const QFileInfo info(path);
    const QString canonical = info.canonicalFilePath();
    return canonical.isEmpty() ? info.absoluteFilePath() : canonical;
}

double finiteOr(double value, double fallback = 0.0) noexcept
{
    return std::isfinite(value) ? value : fallback;
}

} // namespace

double DjEngine::keylockLatencySeconds() const
{
    if (!m_keylock)
        return 0.0;
    const double sampleRate = m_transport->sourceSampleRate() > 0.0
        ? m_transport->sourceSampleRate() : 44100.0;
    return static_cast<double>(m_transport->keylockLatencySamples()) / sampleRate;
}

double DjEngine::getBeatPhase() const
{
    if (!m_trackData) return 0.0;
    const double bpm = m_trackData->getBpm();
    if (!std::isfinite(bpm) || bpm <= 0.0) return 0.0;

    const double position = getPosition();
    const auto grid = m_trackData->getBeatGridSnapshot();
    if (grid->size() >= 2) {
        const double beat = beatgrid::beatPosition(*grid, position, bpm);
        return beat - std::floor(beat);
    }
    const double phase = std::fmod(getBeatPosition(), 1.0);
    return phase < 0.0 ? phase + 1.0 : phase;
}

double DjEngine::visualBeatPhase() const
{
    if (!hasTrack() || !m_trackData || inputExternal())
        return std::numeric_limits<double>::quiet_NaN();
    const auto transport = m_transport->snapshot();
    // PLAY can remain armed at EOF even though the playhead has stopped.
    if (!transport.playing || !transport.audioRunning || transport.atTrackEnd
        || (transport.reverse && transport.audiblePositionSeconds <= 0.0 && !audibleLoopActive()))
        return std::numeric_limits<double>::quiet_NaN();
    const auto grid = m_trackData->getBeatGridSnapshot();
    const double bpm = m_trackData->getBpm();
    const double position = getVisualPosition();
    if (grid->size() < 2 || !std::isfinite(bpm) || bpm <= 0.0 || !std::isfinite(position))
        return std::numeric_limits<double>::quiet_NaN();
    const double beat = beatgrid::beatPosition(*grid, position, bpm);
    return beat - std::floor(beat);
}

double DjEngine::getBarPhase() const
{
    if (!m_trackData) return 0.0;
    const double bpm = m_trackData->getBpm();
    if (!std::isfinite(bpm) || bpm <= 0.0) return 0.0;

    const auto snapshot = m_trackData->getBeatGridSnapshot();
    const auto& grid = *snapshot;
    if (grid.size() >= 2) {
        return beatgrid::barPhase(grid, getPosition(), bpm);
    }

    const double sampleRate = m_trackData->getSampleRate();
    const double firstBeat = sampleRate > 0.0
        ? static_cast<double>(m_trackData->getFirstBeatSample()) / sampleRate : 0.0;
    const double barLength = static_cast<double>(kBeatsPerBar) * 60.0 / bpm;
    const double relative = getPosition() - firstBeat;
    return std::fmod(std::fmod(relative, barLength) + barLength, barLength) / barLength;
}

double DjEngine::getBeatPosition() const
{
    if (!m_trackData) return 0.0;
    const double bpm = m_trackData->getBpm();
    if (!std::isfinite(bpm) || bpm <= 0.0) return 0.0;

    const double position = getPosition();
    const auto snapshot = m_trackData->getBeatGridSnapshot();
    const auto& grid = *snapshot;
    if (grid.size() >= 2) {
        return beatgrid::beatPosition(grid, position, bpm);
    }

    const double sampleRate = m_trackData->getSampleRate();
    const double firstBeat = sampleRate > 0.0
        ? static_cast<double>(m_trackData->getFirstBeatSample()) / sampleRate : 0.0;
    return (position - firstBeat) / (60.0 / bpm);
}

QVariantMap DjEngine::beatDisplayInfo() const
{
    if (!m_trackData || !m_trackData->isBpmAnalyzed())
        return {{QStringLiteral("valid"), false}};
    const auto grid = m_trackData->getBeatGridSnapshot();
    const double position = getPlayheadPositionAtomic();
    const double bpm = m_trackData->getBpm();
    const auto counter = brockdj::phrase::counterAt(*grid, position, m_trackData->getSampleRate());
    if (!counter.beat)
        return {{QStringLiteral("valid"), false}, {QStringLiteral("beatInBar"), 0},
                {QStringLiteral("barNumber"), 0}, {QStringLiteral("barInPhrase"), 0}};
    const auto beatAt = [&](double seconds) {
        return beatgrid::beatPosition(*grid, seconds, bpm);
    };
    QVariantMap info {{QStringLiteral("valid"), true},
                      {QStringLiteral("beatInBar"), counter.beat},
                      {QStringLiteral("barNumber"), counter.bar},
                      {QStringLiteral("barInPhrase"), 0},
                      {QStringLiteral("phraseNumber"), 0},
                      {QStringLiteral("barsPerPhrase"), 0}};

    // Phrase analysis segments (intro/build/drop …): current label and bars to the next one.
    std::vector<brockdj::phrase::SegmentStart> spans;
    spans.reserve(static_cast<std::size_t>(m_currentSegments.size()));
    for (const QVariant& value : m_currentSegments) {
        const QVariantMap map = value.toMap();
        spans.push_back({map.value(QStringLiteral("startTime")).toDouble(),
                         map.value(QStringLiteral("endTime")).toDouble()});
    }
    const auto location = brockdj::phrase::locateSegment(spans, position);
    const auto labelAt = [this](int index) {
        return m_currentSegments.at(index).toMap().value(QStringLiteral("label")).toString();
    };
    info.insert(QStringLiteral("segmentLabel"), location.current >= 0 ? labelAt(location.current) : QString());
    if (location.current >= 0) {
        const auto starts = m_currentSegments.at(location.current).toMap()
            .value(QStringLiteral("phraseStarts")).toList();
        if (counter.bar > 0 && !starts.isEmpty()) {
            std::vector<double> boundaries;
            boundaries.reserve(static_cast<std::size_t>(starts.size()));
            for (const auto& boundary : starts) boundaries.push_back(boundary.toDouble());
            const auto bounds = brockdj::phrase::locatePhrase(
                spans[static_cast<std::size_t>(location.current)], boundaries, position);
            const auto local = brockdj::phrase::withinPhrase(beatAt(std::max(bounds.startSeconds, counter.originSeconds)),
                beatAt(bounds.endSeconds), beatAt(position));
            if (local.length) {
                info.insert(QStringLiteral("analysisPhraseProgress"), local.progress);
                info.insert(QStringLiteral("barInPhrase"), local.bar);
                info.insert(QStringLiteral("barsPerPhrase"), local.length);
                int number = 1;
                for (const auto& start : boundaries)
                    if (start <= position) ++number;
                info.insert(QStringLiteral("phraseNumber"), number); // within this section
            }
        }
    }
    if (location.next >= 0) {
        const double beats = beatAt(spans[static_cast<std::size_t>(location.next)].startSeconds) - beatAt(position);
        info.insert(QStringLiteral("nextSegmentLabel"), labelAt(location.next));
        info.insert(QStringLiteral("barsToNextSegment"), brockdj::phrase::barsUntil(beats));
    } else {
        info.insert(QStringLiteral("nextSegmentLabel"), QString());
        info.insert(QStringLiteral("barsToNextSegment"), -1);
    }
    return info;
}

engine::sync::DeckSyncInputSnapshot DjEngine::buildSyncInputSnapshot() const
{
    engine::sync::DeckSyncInputSnapshot input;
    const DeckTransportSnapshot transport = m_transport->snapshot();
    const double bpm = m_trackData ? m_trackData->bpmAt(transport.audiblePositionSeconds) : 0.0;
    const auto snapshot = m_trackData->getBeatGridSnapshot();
    const auto& grid = *snapshot;
    const bool validBpm = std::isfinite(bpm) && bpm > 0.0;
    const bool gridValid = validBpm && grid.size() >= 2;
    const bool downbeatValid = gridValid
        && std::ranges::any_of(grid, &TrackData::BeatMarker::isDownbeat);

    input.hasTrack = transport.hasTrack && m_trackData;
    input.playing = transport.playing;
    // Fast search owns the transport just like a platter grab. Advertising it
    // to sync prevents phase correction from seeking back to the pre-search
    // cursor while the user is navigating.
    input.scratching = m_scratch.scrubbing() || fastSearchActive();
    input.scratchRelease = m_scratch.releaseGlide();
    input.reverse = transport.reverse;
    input.slipEnabled = transport.slipEnabled;
    input.loopActive = loopActive();
    input.keylockEnabled = m_keylock;
    input.beatgridValid = gridValid;
    input.downbeatValid = downbeatValid;
    input.trackBpm = validBpm ? bpm : 0.0;
    input.effectiveBpm = validBpm ? finiteOr(getCurrentBpm()) : 0.0;
    input.playbackRate = finiteOr(transport.playbackRate, 1.0);
    input.audiblePositionSeconds = finiteOr(transport.audiblePositionSeconds);
    input.beatPosition = finiteOr(getBeatPosition());
    input.barPosition = finiteOr(getBarPhase());
    input.beatPhase = finiteOr(getBeatPhase());
    input.beatLengthSeconds = validBpm
        ? finiteOr(beatIntervalAt(input.audiblePositionSeconds).lengthSec, 60.0 / bpm) : 0.0;
    input.keylockLatencySeconds = finiteOr(keylockLatencySeconds());
    input.beatConfidence = gridValid ? 1.0 : (validBpm ? 0.5 : 0.0);
    input.downbeatConfidence = downbeatValid ? 1.0 : 0.0;
    const QString path = normalizedTrackPath(m_trackFilePath);
    input.trackIdentity = path.isEmpty() ? 0 : static_cast<std::uint64_t>(qHash(path));
    if (!path.isEmpty() && input.trackIdentity == 0)
        input.trackIdentity = 1;
    input.trackGeneration = transport.trackGeneration;
    input.transportGeneration = transport.stateGeneration;
    return input;
}

void DjEngine::publishSyncInputAndApplyActions()
{
    m_syncCoordinator.updateDeck(m_deckIndex, buildSyncInputSnapshot());
    applyPendingSyncActions();
    refreshSyncFacadeSignals();
}

void DjEngine::applyPendingSyncActions()
{
    const auto actions = m_syncController->takeActions();
    const auto controllerState = m_syncController->snapshot();
    if (actions.masterGeneration != 0
        && actions.masterGeneration != controllerState.masterGeneration)
        return;
    if (actions.targetTrackGeneration != 0
        && actions.targetTrackGeneration != m_transport->trackGeneration())
        return;

    bool speedUpdateRequired = false;
    if (actions.tempoChanged) {
        const double clamped = std::clamp(actions.targetTempoPercent, -100.0, 100.0);
        if (std::abs(clamped - m_tempoPercent) > 1.0e-9) {
            m_tempoPercent = clamped;
            emit tempoChanged();
            speedUpdateRequired = true;
        }
    }
    if (actions.phaseNudgeChanged)
        speedUpdateRequired = true;
    if (speedUpdateRequired)
        updateSpeedAndPitch();
    if (actions.seekRequested && !fastSearchActive())
        applySyncSeekOffset(actions.seekOffsetSeconds);
}

void DjEngine::refreshSyncFacadeSignals()
{
    const auto state = m_syncController->snapshot();
    if (state.syncEnabled != m_lastPublishedSyncEnabled) {
        m_lastPublishedSyncEnabled = state.syncEnabled;
        emit syncChanged();
    }
    if (state.isMaster != m_lastPublishedSyncMaster) {
        m_lastPublishedSyncMaster = state.isMaster;
        emit syncMasterChanged();
    }
}

void DjEngine::applySyncSeekOffset(double seekOffset)
{
    const double length = m_transport->trackLengthSeconds();
    const double newPosition = std::clamp(getPosition() + seekOffset, -PRE_ROLL_SECONDS,
                                           length > 0.0 ? length : PRE_ROLL_SECONDS);
    if (newPosition < 0.0) {
        if (m_transport->preRollActive())
            m_transport->beginPreRoll(newPosition);
        else
            m_transport->setHeldPosition(newPosition);
    } else {
        m_transport->seekAudioToSeconds(newPosition);
        armSnapFromTransportPosition();
    }
}

void DjEngine::alignToSyncMasterOnPlay()
{
    if (!syncEnabled() || isSyncMaster())
        return;
    publishSyncInputAndApplyActions();
    m_syncCoordinator.requestPhaseArrange(m_deckIndex);
    applyPendingSyncActions();
}

void DjEngine::setSyncEnabled(bool enabled)
{
    if (syncEnabled() == enabled)
        return;
    m_syncCoordinator.setDeckSyncEnabled(m_deckIndex, enabled);
    applyPendingSyncActions();
    refreshSyncFacadeSignals();
}

void DjEngine::makeSyncMaster()
{
    m_syncCoordinator.requestMaster(m_deckIndex, true);
    applyPendingSyncActions();
    refreshSyncFacadeSignals();
}

void DjEngine::reSync()
{
    if (!syncEnabled() || isSyncMaster())
        return;
    publishSyncInputAndApplyActions();
    m_syncCoordinator.requestPhaseArrange(m_deckIndex, true);
    applyPendingSyncActions();
}
