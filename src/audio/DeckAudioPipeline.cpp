#include "DeckAudioPipeline.h"

#include "audio/cache/AudioPageCache.h"
#include "audio/cache/CachedPlaybackAudioSource.h"
#include "audio/DeckChannelProcessor.h"
#include "audio/RenderModeRouter.h"
#include "audio/TimeStretchProcessor.h"

#include <juce_audio_devices/juce_audio_devices.h>

#include <algorithm>
#include <cmath>
#include <thread>
#include <vector>

struct DeckAudioPipeline::Impl {
    explicit Impl(AudioPageCache& pageCache) : cache(pageCache)
    {
        renderModeRouter = std::make_unique<engine::audio::RenderModeRouter>(&transport, false);
        timeStretch = std::make_unique<TimeStretchProcessor>(renderModeRouter.get());
        mixer = std::make_unique<DeckChannelProcessor>(timeStretch.get());
        renderModeRouter->setStemMixState(stems.get());
        renderModeRouter->setStemColorSend(mixer->stemColorReadAhead());
    }
    AudioPageCache& cache;
    std::shared_ptr<brockdj::stems::StemMixState> stems = std::make_shared<brockdj::stems::StemMixState>();
    AudioCacheHandle handle;
    std::unique_ptr<CachedPlaybackAudioSource> playback;
    juce::AudioTransportSource transport;
    std::unique_ptr<engine::audio::RenderModeRouter> renderModeRouter;
    std::unique_ptr<TimeStretchProcessor> timeStretch;
    std::unique_ptr<DeckChannelProcessor> mixer;
    std::uint64_t trackGeneration = 0;
    std::uint64_t retiredDiskReadsFromAudioThread = 0;
    std::uint64_t retiredDecoderCallsFromAudioThread = 0;
    std::atomic<bool> transportRequestedRunning { false };
    std::atomic<bool> hasEverHadTrack { false };
    std::atomic<double> commandedPositionSeconds { 0.0 };
    std::atomic<double> commandedSourceReference { -1.0 };
    std::atomic<std::uint64_t> seekGeneration { 0 };
    std::atomic<std::uint64_t> appliedSeekGeneration { 0 };
    // This gate owns the lifetime boundary for the complete deck callback,
    // including command consumption.  Keeping the gate in RenderModeRouter
    // left a window where consumeCommands() could still dereference playback
    // while the control thread retired it during a track handover.
    std::atomic<bool> trackSwapInProgress { false };
    std::atomic<unsigned int> audioCallbacksActive { 0 };
    struct PlaybackSettings {
        double baseRate = 1.0;
        double jogRatio = 1.0;
        bool reverse = false;
    };
    RealtimeSnapshotStore<PlaybackSettings> playbackSettings;
    PlaybackSettings appliedPlaybackSettings;
    double outputSampleRate = 44100.0;
    double presentationSeconds = 0.0;
    double loopStart = 0.0;
    double loopEnd = 0.0;
    bool presentationRunning = false;
    bool presentationWasScratch = false;
    AudioPresentationClock presentation;
    struct LoopCommand {
        std::uint64_t revision = 0;
        AudioCommand command;
    };
    RealtimeSnapshotStore<LoopCommand> loopCommands;
    std::uint64_t appliedLoopRevision = 0;
    struct CacheRecovery {
        bool enabled = false;
        double first = 0.0;
        double boundary = 0.0;
        double loopIn = 0.0;
        double loopOut = 0.0;
        bool simulated = false;
    };
    RealtimeSnapshotStore<CacheRecovery> cacheRecovery;
    std::vector<AudioPageReadGuard> recoveryPages;
    std::atomic<CacheRecoveryState> recoveryState { CacheRecoveryState::Normal };

    void applyLoop(double start, double end) noexcept
    {
        // The last rendered block may have crossed the old loop boundary.
        // Rebase before clearing the range so the exit uses the audible cursor.
        renderModeRouter->rebaseLoopTimeline();
        timeStretch->notifyTransportDiscontinuity();
        const bool active = end > start;
        loopStart = active ? start : 0.0;
        loopEnd = active ? end : 0.0;
        const double sampleRate = handle.sampleRate();
        if (playback && active && sampleRate > 0.0) {
            playback->setLoopRangeSamples(std::llround(start * sampleRate),
                                          std::llround(end * sampleRate), sampleRate);
        } else if (playback) {
            playback->clearLoopRangeSamples();
        }
        renderModeRouter->setLoopRangeSeconds(loopStart, loopEnd, active, sampleRate);
    }

    void applyRunning(bool running) noexcept
    {
        if (presentationRunning != running) {
            presentationRunning = running;
            renderModeRouter->setNormalPlaybackEnabled(running);
            timeStretch->setInputPlaybackActive(running && playback != nullptr);
        }
        if (running && !transport.isPlaying())
            transport.start();
    }

    void resetRecovery() noexcept
    {
        recoveryPages.clear();
        cacheRecovery.update([](auto& recovery) { recovery = {}; });
        recoveryState.store(CacheRecoveryState::Normal, std::memory_order_release);
    }

    void beginTrackSwap() noexcept
    {
        // Sequential consistency gives the callback and control thread one
        // total order: either an existing callback is observed and drained, or
        // a newly entering callback observes the gate and emits silence.
        trackSwapInProgress.store(true, std::memory_order_seq_cst);
        while (audioCallbacksActive.load(std::memory_order_seq_cst) != 0)
            std::this_thread::yield();
    }

    void endTrackSwap() noexcept
    {
        trackSwapInProgress.store(false, std::memory_order_seq_cst);
    }

    struct ScopedTrackSwap final {
        explicit ScopedTrackSwap(Impl& pipeline) noexcept : owner(pipeline)
        {
            owner.beginTrackSwap();
        }

        ~ScopedTrackSwap()
        {
            owner.endTrackSwap();
        }

        Impl& owner;
    };

    void applySeek(double seconds) noexcept
    {
        presentationSeconds = seconds;
        timeStretch->notifyInputDiscontinuity();
        if (playback) {
            playback->setCommandedReadPosition(static_cast<std::int64_t>(
                std::llround(seconds * handle.sampleRate())));
        }
        // Harmless to arm while paused: the router clears this pending
        // flag on its silence path instead of consuming it, so only a
        // seek applied while actually rendering normal playback (a hot
        // cue or loop jump mid-track) triggers the declick blend.
        renderModeRouter->armNormalSeekDeclick();
        transport.setPosition(seconds);
        renderModeRouter->resetNormalPlaybackAfterSeek();
    }

    void consumeCommands() noexcept
    {
        const auto settings = playbackSettings.snapshot();
        if (settings.baseRate != appliedPlaybackSettings.baseRate
            || settings.jogRatio != appliedPlaybackSettings.jogRatio
            || settings.reverse != appliedPlaybackSettings.reverse) {
            if (settings.reverse != appliedPlaybackSettings.reverse)
                timeStretch->notifyTransportDiscontinuity();
            if (playback)
                playback->setReverse(settings.reverse);
            renderModeRouter->setReverse(settings.reverse);
            renderModeRouter->setDeckTempoRatio(settings.baseRate);
            renderModeRouter->setJogNudgeRatio(settings.jogRatio);
            timeStretch->setTempoRatio(settings.baseRate * settings.jogRatio);
            appliedPlaybackSettings = settings;
        }
        const auto recovery = cacheRecovery.snapshot();
        const auto state = recoveryState.load(std::memory_order_acquire);
        applyRunning(transportRequestedRunning.load(std::memory_order_acquire)
                     && state != CacheRecoveryState::Stopped);

        const auto applyPendingSeek = [&] {
            const auto pending = seekGeneration.load(std::memory_order_acquire);
            if (pending == appliedSeekGeneration.load(std::memory_order_relaxed))
                return;
            const double seconds = commandedPositionSeconds.load(std::memory_order_acquire);
            const double reference = commandedSourceReference.load(std::memory_order_acquire);
            const double advance = reference >= 0.0 && presentationRunning
                ? std::max(0.0, presentationSeconds - reference) : 0.0;
            const double target = std::min(seconds + advance, transport.getLengthInSeconds());
            if (state != CacheRecoveryState::Stopped) {
                applySeek(state == CacheRecoveryState::Looping
                    ? (target >= recovery.loopIn && target < recovery.loopOut ? target : recovery.loopIn)
                    : target);
            }
            appliedSeekGeneration.store(pending, std::memory_order_release);
        };

        const auto loop = loopCommands.snapshot();
        if (loop.revision != appliedLoopRevision) {
            appliedLoopRevision = loop.revision;
            const auto& command = loop.command;
            if (command.generation == trackGeneration && state != CacheRecoveryState::Looping) {
                const bool clear = command.type == AudioCommandType::ClearLoop;
                if (!clear && command.type != AudioCommandType::MoveLoop
                    && command.seekGeneration == seekGeneration.load(std::memory_order_acquire))
                    applyPendingSeek();
                const double previousLoopLength = loopEnd - loopStart;
                const double audibleExit = presentationSeconds;
                applyLoop(clear ? 0.0 : command.valueA, clear ? 0.0 : command.valueB);
                if (command.type == AudioCommandType::MoveLoop) {
                    double advance = command.sourceReference >= 0.0 && presentationRunning
                        ? presentationSeconds - command.sourceReference : 0.0;
                    if (advance < 0.0 && previousLoopLength > 0.0)
                        advance += previousLoopLength;
                    const auto target = loopEnd > loopStart
                        ? loopStart + std::fmod(std::max(0.0, command.position - loopStart + std::max(0.0, advance)),
                                               loopEnd - loopStart)
                        : command.position;
                    applySeek(target);
                    appliedSeekGeneration.store(command.seekGeneration, std::memory_order_release);
                } else if (clear && previousLoopLength > 0.0
                           && seekGeneration.load(std::memory_order_acquire)
                               == appliedSeekGeneration.load(std::memory_order_relaxed)
                           && renderModeRouter->activeRenderMode() != engine::audio::RenderMode::Scratch) {
                    // The looped reader can be ahead of the audible cursor.
                    // Resume there unless a cue or Slip return supplied a seek.
                    applySeek(audibleExit);
                } else if (loopEnd > loopStart
                           && renderModeRouter->activeRenderMode() != engine::audio::RenderMode::Scratch) {
                    const bool inside = presentationSeconds >= loopStart && presentationSeconds < loopEnd;
                    const double entry = appliedPlaybackSettings.reverse
                        ? std::max(loopStart, loopEnd - 1.0 / std::max(1.0, handle.sampleRate()))
                        : loopStart;
                    applySeek(inside ? presentationSeconds : entry);
                }
            }
        }

        applyPendingSeek();
    }

    void serviceCacheRecovery(int frames, double rate) noexcept
    {
        const auto recovery = cacheRecovery.snapshot();
        if (!recovery.enabled || !presentationRunning
            || recoveryState.load(std::memory_order_acquire) != CacheRecoveryState::Armed)
            return;
        const double advance = (std::max(0, frames) + std::max(0, timeStretch->readAheadHorizon())
                                + std::max(0, timeStretch->getAudibleLatencySamples()) + 4.0)
            * std::max(1.0, std::abs(rate)) / outputSampleRate;
        if (rate > 0.0 && presentationSeconds >= recovery.first
            && presentationSeconds + advance < recovery.boundary)
            return;
        if (recovery.loopOut > recovery.loopIn && rate > 0.0) {
            applyLoop(recovery.loopIn, recovery.loopOut);
            const bool inside = presentationSeconds >= recovery.loopIn && presentationSeconds < recovery.loopOut;
            applySeek(inside ? presentationSeconds : recovery.loopIn);
            recoveryState.store(CacheRecoveryState::Looping, std::memory_order_release);
        } else {
            applyLoop(0.0, 0.0);
            applyRunning(false);
            recoveryState.store(CacheRecoveryState::Stopped, std::memory_order_release);
        }
    }
};

DeckAudioPipeline::DeckAudioPipeline(AudioPageCache& cache)
    : m_impl(std::make_unique<Impl>(cache))
{
}

DeckAudioPipeline::~DeckAudioPipeline()
{
    clearTrack();
}

void DeckAudioPipeline::prepareToPlay(int block, double rate)
{
    m_impl->outputSampleRate = std::max(1.0, rate);
    m_impl->mixer->prepareToPlay(block, rate);
}

void DeckAudioPipeline::releaseResources()
{
    m_impl->mixer->releaseResources();
}

void DeckAudioPipeline::getNextAudioBlock(const juce::AudioSourceChannelInfo& info) noexcept
{
    getNextAudioBlockAtTime(info, juce::Time::getMillisecondCounterHiRes() * 0.001);
}

void DeckAudioPipeline::getNextAudioBlockAtTime(
    const juce::AudioSourceChannelInfo& info, double blockEndTimeSeconds, bool bypassMixer) noexcept
{
    struct CallbackActivity final {
        explicit CallbackActivity(std::atomic<unsigned int>& count) noexcept
            : active(count)
        {
            active.fetch_add(1, std::memory_order_seq_cst);
        }

        ~CallbackActivity()
        {
            active.fetch_sub(1, std::memory_order_seq_cst);
        }

        std::atomic<unsigned int>& active;
    } callbackActivity { m_impl->audioCallbacksActive };

    if (m_impl->trackSwapInProgress.load(std::memory_order_seq_cst)) {
        if (info.buffer != nullptr)
            info.clearActiveBufferRegion();
        return;
    }

    m_impl->consumeCommands();
    const double readAheadRate = m_impl->appliedPlaybackSettings.baseRate
        * m_impl->appliedPlaybackSettings.jogRatio
        * (m_impl->appliedPlaybackSettings.reverse ? -1.0 : 1.0);
    m_impl->serviceCacheRecovery(info.numSamples, readAheadRate);
    m_impl->renderModeRouter->setReadAheadPosition(m_impl->presentationSeconds, readAheadRate,
        info.numSamples, m_impl->timeStretch->readAheadHorizon());
    if (bypassMixer)
        m_impl->timeStretch->getNextAudioBlock(info);
    else
        m_impl->mixer->getNextAudioBlock(info);
    const bool scratching = m_impl->renderModeRouter->activeRenderMode()
        == engine::audio::RenderMode::Scratch;
    const double length = m_impl->handle.sampleRate() > 0.0
        ? m_impl->handle.lengthInSamples() / m_impl->handle.sampleRate() : 0.0;
    const bool positioned = m_impl->timeStretch->activeBackend() == TimeStretchBackend::Signalsmith;
    const double rate = m_impl->presentationRunning
        ? positioned ? m_impl->renderModeRouter->normalPlaybackTempo() : readAheadRate
        : 0.0;
    if (scratching || m_impl->presentationWasScratch) {
        m_impl->presentationSeconds = m_impl->renderModeRouter->displayPositionSeconds();
    }
    if (!scratching) {
        if (positioned)
            m_impl->presentationSeconds = m_impl->renderModeRouter->normalPlaybackPositionSeconds();
        else
            m_impl->presentationSeconds += info.numSamples / m_impl->outputSampleRate * rate;
    }
    m_impl->presentationWasScratch = scratching;
    AudioPresentationPosition position {
        m_impl->presentationSeconds, blockEndTimeSeconds, scratching ? 0.0 : rate,
        length, m_impl->loopStart, m_impl->loopEnd, m_impl->trackGeneration,
        m_impl->appliedSeekGeneration.load(std::memory_order_relaxed)
    };
    position.seconds = position.positionAt(blockEndTimeSeconds);
    m_impl->presentationSeconds = position.seconds;
    if ((rate > 0.0 && position.seconds >= length)
        || (rate < 0.0 && position.seconds <= 0.0))
        position.rate = 0.0;
    m_impl->presentation.publish(position);
}

AudioPresentationPosition DeckAudioPipeline::presentationPosition() const noexcept
{
    return m_impl->presentation.snapshot();
}

const AudioPresentationClock* DeckAudioPipeline::presentationClock() const noexcept
{
    return &m_impl->presentation;
}

const juce::AudioBuffer<float>& DeckAudioPipeline::preFaderBuffer() const noexcept
{
    return m_impl->mixer->getPflBuffer();
}

const juce::AudioBuffer<float>& DeckAudioPipeline::postFaderTailBuffer() const noexcept
{
    return m_impl->mixer->getPostFaderTailBuffer();
}

void DeckAudioPipeline::setAudioPlayheadSink(std::atomic<double>* sink) noexcept
{
    m_impl->renderModeRouter->setAudioPlayheadSink(sink);
}

void DeckAudioPipeline::setTransportRunning(bool running) noexcept
{
    m_impl->transportRequestedRunning.store(running, std::memory_order_release);
}

void DeckAudioPipeline::seekToSeconds(double seconds, double sourceReference) noexcept
{
    const double commanded = std::max(0.0, seconds);
    if (m_impl->playback && m_impl->handle.sampleRate() > 0.0) {
        m_impl->playback->prefetchForSeek(static_cast<juce::int64>(
            std::llround(commanded * m_impl->handle.sampleRate())));
    }
    m_impl->commandedSourceReference.store(sourceReference, std::memory_order_release);
    m_impl->commandedPositionSeconds.store(commanded, std::memory_order_release);
    m_impl->seekGeneration.fetch_add(1, std::memory_order_acq_rel);
}

bool DeckAudioPipeline::prepareOverviewSeek(double seconds, bool committed, bool reverse) noexcept
{
    const auto rate = m_impl->handle.sampleRate();
    return m_impl->playback && rate > 0.0
        && m_impl->playback->prepareOverviewSeek(
            static_cast<juce::int64>(std::llround(seconds * rate)), committed, reverse);
}

bool DeckAudioPipeline::isRangeCached(double start, double end) const noexcept
{
    const auto& handle = m_impl->handle;
    const double rate = handle.sampleRate();
    if (!handle.isValid() || rate <= 0.0 || start < 0.0 || end <= start)
        return false;
    const auto first = AudioPage::pageIndexForSample(static_cast<std::int64_t>(start * rate));
    const auto lastSample = std::min(handle.lengthInSamples() - 1,
        static_cast<std::int64_t>(std::ceil(end * rate)) - 1);
    const auto last = AudioPage::pageIndexForSample(lastSample);
    if (last < first)
        return false;
    for (auto page = first; page <= last; ++page) {
        if (!m_impl->cache.tryGetPage(handle, page))
            return false;
    }
    return true;
}

bool DeckAudioPipeline::armCacheRecovery(double position, double beatSeconds, double simulatedEnd)
{
    if (cacheRecoveryState() != CacheRecoveryState::Normal)
        return true;
    const auto& handle = m_impl->handle;
    const double rate = handle.sampleRate();
    if (!handle.isValid() || rate <= 0.0 || !std::isfinite(position)
        || !std::isfinite(beatSeconds) || beatSeconds <= 0.0)
        return false;

    const auto sample = static_cast<std::int64_t>(std::clamp(position * rate, 0.0,
        static_cast<double>(handle.lengthInSamples() - 1)));
    const auto current = AudioPage::pageIndexForSample(sample);
    const auto earliest = AudioPage::pageIndexForSample(static_cast<std::int64_t>(
        std::max(0.0, sample - rate * (beatSeconds * 4.0 + 0.05))));
    const auto limit = simulatedEnd < 0.0 ? handle.lengthInSamples() : static_cast<std::int64_t>(
        std::clamp(simulatedEnd * rate, 0.0, static_cast<double>(handle.lengthInSamples())));
    auto first = sample;
    auto end = sample;
    const auto pin = [&](std::int64_t pageIndex) -> bool {
        auto guard = m_impl->cache.tryGetPage(handle, pageIndex);
        if (!guard)
            return false;
        const auto pageEnd = guard->firstSample + static_cast<std::int64_t>(guard->validSampleCount);
        if (m_impl->recoveryPages.empty()) {
            first = guard->firstSample;
            end = pageEnd;
        } else {
            first = std::min(first, guard->firstSample);
            end = std::max(end, pageEnd);
        }
        m_impl->recoveryPages.push_back(std::move(guard));
        return true;
    };
    auto anchor = current;
    // If removal arrives late, the cursor can already be on the missing page.
    // Use the nearest preceding cached run instead of discarding usable audio.
    while (anchor >= earliest && !pin(anchor))
        --anchor;
    if (anchor >= earliest) {
        const auto loopFirst = AudioPage::pageIndexForSample(static_cast<std::int64_t>(
            std::max(0.0, std::min(static_cast<double>(sample), static_cast<double>(end))
                              - rate * (beatSeconds * 4.0 + 0.05))));
        for (auto page = anchor - 1; page >= loopFirst && pin(page); --page) {}
        if (anchor == current) {
            for (auto page = current + 1; end < limit && page < handle.pageCount() && pin(page); ++page) {}
        }
    }

    Impl::CacheRecovery recovery;
    recovery.enabled = true;
    recovery.simulated = simulatedEnd >= 0.0;
    recovery.first = static_cast<double>(first) / rate;
    recovery.boundary = static_cast<double>(std::min(end, limit)) / rate;
    // Leave room for interpolation at the last cached sample.
    const double loopEnd = recovery.boundary - 4.0 / rate;
    for (const double beats : {4.0, 2.0, 1.0}) {
        const double start = loopEnd - beats * beatSeconds;
        if (start >= recovery.first + 4.0 / rate) {
            recovery.loopIn = start;
            recovery.loopOut = loopEnd;
            break;
        }
    }
    m_impl->cacheRecovery.update([&](auto& next) { next = recovery; });
    m_impl->recoveryState.store(CacheRecoveryState::Armed, std::memory_order_release);
    return true;
}

DeckAudioPipeline::CacheRecoveryState DeckAudioPipeline::cacheRecoveryState() const noexcept
{
    return m_impl->recoveryState.load(std::memory_order_acquire);
}

void DeckAudioPipeline::clearSimulatedCacheRecovery()
{
    if (!m_impl->cacheRecovery.controlSnapshot().simulated)
        return;
    Impl::ScopedTrackSwap swap { *m_impl };
    m_impl->resetRecovery();
}

bool DeckAudioPipeline::confirmedLoopActive() const noexcept
{
    const auto position = presentationPosition();
    return position.trackGeneration == m_impl->trackGeneration && position.loopEnd > position.loopStart;
}

bool DeckAudioPipeline::moveLoop(double start, double end, double position, double sourceReference) noexcept
{
    if (m_impl->playback && m_impl->handle.sampleRate() > 0.0) {
        m_impl->playback->prefetchForSeek(static_cast<juce::int64>(
            std::llround(position * m_impl->handle.sampleRate())));
    }
    if (m_impl->recoveryState.load(std::memory_order_acquire) == CacheRecoveryState::Looping)
        return false;
    m_impl->loopCommands.update([&](auto& loop) {
        ++loop.revision;
        loop.command = {AudioCommandType::MoveLoop, start, end, m_impl->trackGeneration, position,
                        m_impl->seekGeneration.load(std::memory_order_acquire), sourceReference};
    });
    return true;
}

void DeckAudioPipeline::setReverse(bool enabled) noexcept
{
    m_impl->playbackSettings.update([enabled](auto& settings) { settings.reverse = enabled; });
}

void DeckAudioPipeline::setPlaybackRate(double rate) noexcept
{
    m_impl->playbackSettings.update([rate](auto& settings) {
        settings.baseRate = std::clamp(rate, 0.01, 8.0);
    });
}

void DeckAudioPipeline::setJogNudgeRatio(double ratio) noexcept
{
    m_impl->playbackSettings.update([ratio](auto& settings) {
        settings.jogRatio = std::clamp(ratio, 0.94, 1.06);
    });
}

void DeckAudioPipeline::setKeylockEnabled(bool enabled) noexcept
{
    m_impl->renderModeRouter->setKeylockEnabled(enabled);
    m_impl->timeStretch->setPitchLockEnabled(enabled);
}

void DeckAudioPipeline::setKeySemitoneOffset(double semitones) noexcept
{
    m_impl->timeStretch->setKeySemitoneOffset(semitones);
}

void DeckAudioPipeline::setTimeStretchBackend(TimeStretchBackend backend) noexcept
{
    m_impl->renderModeRouter->setReadAheadEnabled(backend == TimeStretchBackend::Signalsmith);
    m_impl->timeStretch->setBackend(backend);
}

void DeckAudioPipeline::setLoopRangeSeconds(double startSeconds, double endSeconds, bool active,
                                         double sourceSampleRate) noexcept
{
    (void) sourceSampleRate;
    m_impl->loopCommands.update([&](auto& loop) {
        ++loop.revision;
        loop.command = {active ? AudioCommandType::SetLoop : AudioCommandType::ClearLoop,
                        startSeconds, endSeconds, m_impl->trackGeneration, 0.0,
                        m_impl->seekGeneration.load(std::memory_order_acquire)};
    });
}

void DeckAudioPipeline::setPlaybackReadPositionSamples(std::int64_t position) noexcept
{
    if (m_impl->playback)
        m_impl->playback->setCommandedReadPosition(std::max<std::int64_t>(0, position));
}

int DeckAudioPipeline::keylockLatencySamples() const noexcept
{
    return m_impl->timeStretch ? std::max(0, m_impl->timeStretch->getAudibleLatencySamples()) : 0;
}

DeckAudioPipeline::TransportSnapshot DeckAudioPipeline::transportSnapshot() const noexcept
{
    const auto presentation = presentationPosition();
    const auto seek = m_impl->seekGeneration.load(std::memory_order_acquire);
    const bool presentationCurrent = presentation.trackGeneration == m_impl->trackGeneration
        && presentation.seekGeneration == seek;
    return {
        m_impl->playback != nullptr,
        m_impl->playback != nullptr
            && m_impl->transportRequestedRunning.load(std::memory_order_acquire)
            && cacheRecoveryState() != CacheRecoveryState::Stopped,
        seek
                != m_impl->appliedSeekGeneration.load(std::memory_order_acquire)
            ? m_impl->commandedPositionSeconds.load(std::memory_order_acquire)
            : presentationCurrent
                ? presentation.seconds : m_impl->transport.getCurrentPosition(),
        m_impl->transport.getLengthInSeconds(),
        m_impl->trackGeneration, presentation, presentationCurrent
    };
}

std::shared_ptr<brockdj::stems::StemMixState> DeckAudioPipeline::stemMixState() const noexcept
{
    return m_impl ? m_impl->stems : nullptr;
}

void DeckAudioPipeline::installPreparedTrack(PreparedTrack track)
{
    if (track.trackGeneration <= m_impl->trackGeneration
        || !std::isfinite(track.sourceSampleRate)
        || track.sourceSampleRate <= 0.0) {
        m_impl->cache.releaseTrack(track.cacheHandle);
        return;
    }

    Impl::ScopedTrackSwap trackSwap { *m_impl };
    m_impl->resetRecovery();
    m_impl->appliedLoopRevision = m_impl->loopCommands.controlSnapshot().revision;
    m_impl->timeStretch->setInputPlaybackActive(false);
    m_impl->renderModeRouter->setNormalPlaybackEnabled(false);
    m_impl->transport.setSource(nullptr);
    m_impl->renderModeRouter->setPlaybackSource(nullptr);
    if (m_impl->playback) {
        const auto stats = m_impl->playback->cacheStats();
        m_impl->retiredDiskReadsFromAudioThread += stats.diskReadsFromAudioThread;
        m_impl->retiredDecoderCallsFromAudioThread += stats.decoderCallsFromAudioThread;
    }
    m_impl->playback.reset();
    m_impl->cache.releaseTrack(m_impl->handle);

    m_impl->handle = track.cacheHandle;
    m_impl->playback = std::make_unique<CachedPlaybackAudioSource>(m_impl->cache, m_impl->handle);
    m_impl->playback->setReverse(m_impl->appliedPlaybackSettings.reverse);
    m_impl->playback->setStemMixState(m_impl->stems.get());
    m_impl->mixer->prepareStemColorSource(track.sourceSampleRate);
    m_impl->playback->setStemColorSend(m_impl->mixer->stemColorSource());
    m_impl->trackGeneration = track.trackGeneration;
    m_impl->presentationSeconds = 0.0;
    m_impl->presentationWasScratch = false;
    m_impl->applyLoop(0.0, 0.0);
    m_impl->presentation.publish({});
    m_impl->hasEverHadTrack.store(true, std::memory_order_release);
    m_impl->transport.setSource(m_impl->playback.get(), 0, nullptr, track.sourceSampleRate);
    m_impl->renderModeRouter->setPlaybackSource(m_impl->playback.get());
    m_impl->timeStretch->setTrackGeneration(track.trackGeneration);
    m_impl->renderModeRouter->setTrackCacheSource(&m_impl->cache, m_impl->handle);
    m_impl->transport.setPosition(0.0);
    m_impl->commandedPositionSeconds.store(0.0, std::memory_order_release);
    const auto installedSeekGeneration = m_impl->seekGeneration.load(std::memory_order_acquire);
    m_impl->appliedSeekGeneration.store(installedSeekGeneration, std::memory_order_release);
    const bool shouldRun =
        m_impl->transportRequestedRunning.load(std::memory_order_acquire);
    m_impl->presentationRunning = shouldRun;
    m_impl->timeStretch->setInputPlaybackActive(shouldRun);
    m_impl->renderModeRouter->setNormalPlaybackEnabled(shouldRun);
    if (shouldRun)
        m_impl->transport.start();
}

void DeckAudioPipeline::clearTrack(std::uint64_t invalidThroughGeneration,
                                   AudioCacheReleaseMode releaseMode)
{
    if (!m_impl)
        return;

    Impl::ScopedTrackSwap trackSwap { *m_impl };
    m_impl->resetRecovery();
    m_impl->appliedLoopRevision = m_impl->loopCommands.controlSnapshot().revision;
    m_impl->trackGeneration = std::max(m_impl->trackGeneration, invalidThroughGeneration);
    m_impl->transportRequestedRunning.store(false, std::memory_order_release);
    m_impl->presentationRunning = false;
    m_impl->presentationSeconds = 0.0;
    m_impl->presentation.publish({});
    m_impl->commandedPositionSeconds.store(0.0, std::memory_order_release);
    const auto clearedSeekGeneration = m_impl->seekGeneration.load(std::memory_order_acquire);
    m_impl->appliedSeekGeneration.store(clearedSeekGeneration, std::memory_order_release);
    m_impl->timeStretch->setInputPlaybackActive(false);
    m_impl->renderModeRouter->setNormalPlaybackEnabled(false);
    m_impl->transport.setSource(nullptr);
    m_impl->renderModeRouter->setPlaybackSource(nullptr);
    m_impl->renderModeRouter->setTrackCacheSource(nullptr, {});
    if (m_impl->playback) {
        const auto stats = m_impl->playback->cacheStats();
        m_impl->retiredDiskReadsFromAudioThread += stats.diskReadsFromAudioThread;
        m_impl->retiredDecoderCallsFromAudioThread += stats.decoderCallsFromAudioThread;
    }
    m_impl->playback.reset();
    m_impl->cache.releaseTrack(m_impl->handle, releaseMode);
    m_impl->handle = {};
}

DeckAudioPipeline::RealtimeStats DeckAudioPipeline::realtimeStats() const noexcept
{
    RealtimeStats result;
    result.diskReadsFromAudioThread = m_impl->retiredDiskReadsFromAudioThread;
    result.decoderCallsFromAudioThread = m_impl->retiredDecoderCallsFromAudioThread;
    if (m_impl->playback) {
        const auto playback = m_impl->playback->cacheStats();
        result.diskReadsFromAudioThread += playback.diskReadsFromAudioThread;
        result.decoderCallsFromAudioThread += playback.decoderCallsFromAudioThread;
        result.playbackPageMisses = playback.pageMisses;
        result.playbackStarvationBlocks = playback.starvationBlocks;
        result.playbackDroppedRequests = playback.droppedRequests;
    }
    const auto scratch = m_impl->renderModeRouter->scratchCacheStats();
    result.diskReadsFromAudioThread += scratch.diskReadsFromAudioThread;
    result.scratchPageMisses = scratch.pageMisses;
    result.scratchStarvationBlocks = scratch.starvationBlocks;
    result.scratchDroppedRequests = scratch.droppedRequests;
    result.scratchRecoveryEvents = scratch.recoveryEvents;
    result.scratchGenerationMismatches = scratch.generationMismatches;

    const auto stretch = m_impl->timeStretch->realtimeStats();
    result.prepareCallsFromAudioThread = stretch.prepareCallsFromAudioThread;
    result.resetCallsFromAudioThread = stretch.resetCallsFromAudioThread;
    result.prewarmCallsFromAudioThread = stretch.prewarmCallsFromAudioThread;
    result.bufferGrowthsFromAudioThread = stretch.bufferGrowthsFromAudioThread;
    result.blockingLockAttempts = stretch.blockingLockAttempts;
    result.keylockSeeds = stretch.keylockSeeds;
    result.keylockSeedsOnAudioThread = stretch.keylockSeedsOnAudioThread;
    result.keylockSeedBridgeBlocks = stretch.keylockSeedBridgeBlocks;
    result.worstKeylockSeedMicros = stretch.worstKeylockSeedMicros;

    const auto mixer = m_impl->mixer->realtimeStats();
    result.coefficientBuildsFromAudioThread = mixer.coefficientBuildsFromAudioThread;
    result.prepareCallsFromAudioThread += mixer.prepareCallsFromAudioThread;
    result.bufferGrowthsFromAudioThread += mixer.bufferGrowthsFromAudioThread;
    result.blockingLockAttempts += mixer.blockingLockAttempts;
    result.objectConstructionsFromAudioThread = mixer.objectConstructionsFromAudioThread;
    result.trackGeneration = m_impl->trackGeneration;
    return result;
}

bool DeckAudioPipeline::hasEverHadTrack() const noexcept
{
    return m_impl->hasEverHadTrack.load(std::memory_order_acquire);
}

juce::AudioTransportSource& DeckAudioPipeline::transport() noexcept { return m_impl->transport; }
const juce::AudioTransportSource& DeckAudioPipeline::transport() const noexcept { return m_impl->transport; }
CachedPlaybackAudioSource* DeckAudioPipeline::playback() noexcept { return m_impl->playback.get(); }
const CachedPlaybackAudioSource* DeckAudioPipeline::playback() const noexcept { return m_impl->playback.get(); }
engine::audio::RenderModeRouter& DeckAudioPipeline::renderModeRouter() noexcept { return *m_impl->renderModeRouter; }
const engine::audio::RenderModeRouter& DeckAudioPipeline::renderModeRouter() const noexcept { return *m_impl->renderModeRouter; }
engine::audio::RenderModeRouter* DeckAudioPipeline::renderModeRouterPtr() noexcept { return m_impl->renderModeRouter.get(); }
const engine::audio::RenderModeRouter* DeckAudioPipeline::renderModeRouterPtr() const noexcept { return m_impl->renderModeRouter.get(); }
TimeStretchProcessor& DeckAudioPipeline::timeStretch() noexcept { return *m_impl->timeStretch; }
const TimeStretchProcessor& DeckAudioPipeline::timeStretch() const noexcept { return *m_impl->timeStretch; }
TimeStretchProcessor* DeckAudioPipeline::timeStretchPtr() noexcept { return m_impl->timeStretch.get(); }
const TimeStretchProcessor* DeckAudioPipeline::timeStretchPtr() const noexcept { return m_impl->timeStretch.get(); }
DeckChannelProcessor& DeckAudioPipeline::mixer() noexcept { return *m_impl->mixer; }
const DeckChannelProcessor& DeckAudioPipeline::mixer() const noexcept { return *m_impl->mixer; }
DeckChannelProcessor* DeckAudioPipeline::mixerPtr() noexcept { return m_impl->mixer.get(); }
const DeckChannelProcessor* DeckAudioPipeline::mixerPtr() const noexcept { return m_impl->mixer.get(); }
