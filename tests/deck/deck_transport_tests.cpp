#include "deck/DeckTransport.h"

#include "app/ControlClock.h"
#include "audio/cache/AudioPageCache.h"
#include "audio/DeckAudioPipeline.h"
#include "audio/RenderModeRouter.h"
#include "audio/TimeStretchProcessor.h"
#include "deck/sync/DeckSync.h"

#include <QCoreApplication>
#include <QTemporaryDir>
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_formats/juce_audio_formats.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <iostream>
#include <memory>
#include <random>
#include <thread>

namespace {

bool require(bool value, const char* message)
{
    if (!value)
        std::cerr << "FAIL: " << message << '\n';
    return value;
}

bool writeWave(const QString& path, double frequency, int durationSeconds = 1)
{
    constexpr double sampleRate = 48'000.0;
    const int sampleCount = 48'000 * durationSeconds;
    juce::WavAudioFormat format;
    std::unique_ptr<juce::OutputStream> stream =
        std::make_unique<juce::FileOutputStream>(juce::File(path.toStdString()));
    auto writer = format.createWriterFor(
        stream, juce::AudioFormatWriterOptions{}
                    .withSampleRate(sampleRate).withNumChannels(2).withBitsPerSample(16));
    if (!writer)
        return false;
    juce::AudioBuffer<float> buffer(2, sampleCount);
    for (int channel = 0; channel < 2; ++channel)
        for (int sample = 0; sample < sampleCount; ++sample)
            buffer.setSample(channel, sample, static_cast<float>(0.15 * std::sin(
                juce::MathConstants<double>::twoPi * (frequency + channel * 37.0)
                * sample / sampleRate)));
    return writer->writeFromAudioSampleBuffer(buffer, 0, sampleCount);
}

bool waitForPage(AudioPageCache& cache, const AudioCacheHandle& handle)
{
    cache.requestRange(handle, 0, handle.pageCount() - 1, AudioCachePriority::PlaybackReadAhead);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        if (cache.tryGetPage(handle, 0))
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

bool finiteSnapshot(const DeckTransportSnapshot& snapshot)
{
    return std::isfinite(snapshot.audiblePositionSeconds)
        && std::isfinite(snapshot.backgroundPositionSeconds)
        && std::isfinite(snapshot.trackLengthSeconds)
        && std::isfinite(snapshot.playbackRate)
        && std::isfinite(snapshot.preRollPositionSeconds)
        && std::isfinite(snapshot.sourceSampleRate);
}

bool realtimeCountersAreZero(const DeckAudioPipeline& graph)
{
    const auto stats = graph.realtimeStats();
    return stats.diskReadsFromAudioThread == 0
        && stats.decoderCallsFromAudioThread == 0
        && stats.prepareCallsFromAudioThread == 0
        && stats.resetCallsFromAudioThread == 0
        && stats.prewarmCallsFromAudioThread == 0
        && stats.coefficientBuildsFromAudioThread == 0
        && stats.bufferGrowthsFromAudioThread == 0
        && stats.blockingLockAttempts == 0
        && stats.objectConstructionsFromAudioThread == 0;
}

void render(DeckAudioPipeline& graph, int blocks = 1)
{
    juce::AudioBuffer<float> buffer(2, 256);
    for (int i = 0; i < blocks; ++i)
        graph.getNextAudioBlock({&buffer, 0, buffer.getNumSamples()});
}

struct DeckFixture {
    explicit DeckFixture(AudioPageCache& cache) : graph(cache), transport(graph)
    {
        graph.prepareToPlay(512, 48'000.0);
    }
    ~DeckFixture() { graph.releaseResources(); }
    DeckAudioPipeline graph;
    DeckTransport transport;
};

bool testMatchedPresentation(AudioPageCache& cache, const QString& path)
{
    bool ok = true;
    for (int mode = 0; mode < 3; ++mode) {
        for (const double speed : {0.5, 1.0, 1.5}) {
            DeckFixture first(cache), second(cache);
            for (auto* fixture : {&first, &second}) {
                auto handle = cache.openTrack({path});
                ok &= require(waitForPage(cache, handle), "presentation track is cached");
                ok &= require(fixture->transport.installPreparedTrack(
                                  handle, {1, 48'000.0, 8.0}),
                              "presentation track is installed");
                fixture->graph.setTimeStretchBackend(mode == 2
                    ? TimeStretchBackend::RubberBand : TimeStretchBackend::Signalsmith);
                fixture->graph.setKeylockEnabled(mode != 0);
            }
            first.transport.setPlaybackRate(speed);
            second.transport.setPlaybackRate(speed * 0.5);
            first.transport.seekToSeconds(1.0);
            second.transport.seekToSeconds(0.5);
            first.transport.setPlaying(true);
            second.transport.setPlaying(true);
            juce::AudioBuffer<float> buffer(2, 512);
            double time = 1000.0;
            for (int block = 0; block < 320; ++block) {
                const int samples = std::array {64, 127, 256, 511}[block % 4];
                time += samples / 48'000.0;
                first.graph.getNextAudioBlockAtTime({&buffer, 0, samples}, time);
                second.graph.getNextAudioBlockAtTime({&buffer, 0, samples}, time);
                // Control delivery is intentionally different. Neither cadence
                // may trim the display independently of rendered output time.
                if (block % 2 == 0)
                    first.transport.updateControlState({}, false, false);
                if (block % 7 == 0)
                    second.transport.updateControlState({}, false, false);
                const auto a = first.graph.presentationPosition();
                const auto b = second.graph.presentationPosition();
                const double now = time + (block % 5) * 0.0013;
                ok &= require(std::abs(a.positionAt(now, 0.025) * 80.0
                                     - b.positionAt(now, 0.025) * 160.0) < 1e-8,
                              "matched BPM phase is stable with direct and both keylock backends");
                ok &= require(a.rate == speed && b.rate == speed * 0.5,
                              "presentation speed has no independent deck correction");
                if (block == 160) {
                    first.transport.seekToSeconds(1.3);
                    second.transport.seekToSeconds(0.65);
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            if (mode != 0) {
                ok &= require(first.graph.timeStretch().activeBackend()
                                  == (mode == 2 ? TimeStretchBackend::RubberBand
                                                : TimeStretchBackend::Signalsmith)
                                  && (speed == 1.0 ? second.graph.realtimeStats().keylockSeeds > 0
                                                   : first.graph.realtimeStats().keylockSeeds > 0),
                              "matched presentation actually exercised the requested stretcher");
            }
            first.transport.setPlaying(false);
            first.graph.getNextAudioBlockAtTime({&buffer, 0, 128}, time + 0.01);
            const auto paused = first.graph.presentationPosition();
            ok &= require(paused.rate == 0.0
                              && paused.positionAt(time + 1.0) == paused.seconds,
                          "pause freezes the output timeline");
            first.transport.seekToSeconds(2.0);
            first.transport.setReverse(true);
            first.transport.setPlaying(true);
            first.graph.getNextAudioBlockAtTime({&buffer, 0, 480}, time + 0.02);
            const auto reversed = first.graph.presentationPosition();
            ok &= require(std::abs(reversed.seconds - (2.0 - 0.01 * speed)) < 1e-10
                              && reversed.rate == -speed,
                          "seek and reverse re-anchor the presentation at the audio boundary");
            ok &= require(realtimeCountersAreZero(first.graph)
                              && realtimeCountersAreZero(second.graph),
                          "presentation clock introduces no realtime violations");
        }
    }
    return ok;
}

bool testConcurrentPresentation(AudioPageCache& cache, const QString& path)
{
    DeckFixture fixture(cache);
    auto handle = cache.openTrack({path});
    if (!require(waitForPage(cache, handle), "concurrent presentation track is cached")
        || !require(fixture.transport.installPreparedTrack(handle, {1, 48'000.0, 8.0}),
                    "concurrent presentation track is installed"))
        return false;
    fixture.transport.seekToSeconds(2.0);
    fixture.transport.setPlaying(true);
    std::atomic<bool> stop {false};
    std::atomic<int> blocks {0};
    std::thread audio([&] {
        juce::AudioBuffer<float> buffer(2, 128);
        while (!stop.load(std::memory_order_acquire)) {
            fixture.graph.getNextAudioBlock({&buffer, 0, 128});
            blocks.fetch_add(1, std::memory_order_release);
            std::this_thread::yield();
        }
    });
    while (blocks.load(std::memory_order_acquire) == 0)
        std::this_thread::yield();
    bool ok = true;
    for (int tick = 0; tick < 2000; ++tick) {
        fixture.transport.setPlaybackRate(tick % 2 == 0 ? 0.75 : 1.25);
        fixture.transport.setReverse((tick % 31) < 15);
        fixture.transport.setJogNudgeRatio(tick % 3 == 0 ? 1.02 : 1.0);
        const auto state = fixture.graph.transportSnapshot();
        ok &= require(state.presentationCurrent
                          && state.positionSeconds == state.presentation.seconds
                          && std::isfinite(fixture.transport.visualPositionSeconds(0.025)),
                      "concurrent display reads use one coherent rendered block");
        fixture.transport.updateControlState({}, false, false);
        std::this_thread::yield();
    }
    stop.store(true, std::memory_order_release);
    audio.join();
    return ok && require(blocks.load(std::memory_order_relaxed) > 1
                             && realtimeCountersAreZero(fixture.graph),
                         "concurrent tempo/direction updates remain realtime safe");
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    bool ok = true;
    ok &= require(engine::deck::jogNudgeCommandPercent(1.0) == 0.2,
                  "an isolated jog tick uses the fine bend scale");
    ok &= require(engine::deck::jogNudgeCommandPercent(100.0) == 6.0
                  && engine::deck::jogNudgeCommandPercent(-100.0) == -6.0,
                  "jog bend remains clamped to six percent");
    const double heldNudge = engine::deck::decayedJogNudgePercent(4.0, 0.020);
    const double firstDecay = engine::deck::decayedJogNudgePercent(4.0, 0.060);
    const double secondDecay = engine::deck::decayedJogNudgePercent(4.0, 0.100);
    ok &= require(heldNudge == 4.0 && firstDecay < heldNudge && secondDecay < firstDecay,
                  "jog nudge decays monotonically from the fixed command");
    ok &= require(engine::deck::decayedJogNudgePercent(4.0, 1.0) == 0.0,
                  "jog nudge settles exactly at base rate");
    const auto bendForTicks = [](double interval, double ticks, int count) {
        double command = 0.0;
        for (int event = 0; event < count; ++event)
            command = engine::deck::accumulatedJogNudgePercent(command, ticks, interval);
        return command;
    };
    const double slowBend = bendForTicks(0.2, 1.0, 20);
    const double mediumBend = bendForTicks(0.04, 1.0, 20);
    const double fastBend = bendForTicks(0.005, 1.0, 20);
    ok &= require(slowBend >= 0.2 && slowBend < 0.23
                      && mediumBend > slowBend * 1.8 && fastBend > 5.8 && fastBend <= 6.0
                      && bendForTicks(0.005, 1.0, 40) == 6.0,
                  "slow single ticks stay effective while faster rim movement increases the bend");
    ok &= require(engine::deck::accumulatedJogNudgePercent(6.0, -1.0, 0.005) == -0.2
                      && bendForTicks(0.005, -1.0, 20) == -fastBend,
                  "rim reversal responds on its first tick and is symmetric");
    ok &= require(engine::deck::accumulatedJogNudgePercent(0.0, 0.1, 0.2) > 0.0
                      && engine::deck::accumulatedJogNudgePercent(2.0, 0.0, 0.01) == 2.0,
                  "fractional fine ticks have no dead zone and zero packets do not reset the bend");
    const double decayedFastBend = engine::deck::decayedJogNudgePercent(fastBend, 1.0);
    ok &= require(decayedFastBend == 0.0
                      && std::abs(engine::deck::accumulatedJogNudgePercent(6.0, 1.0, 2.0) - 0.2) < 1e-8,
                  "a stopped wheel returns to base speed and a later tick does not inherit old speed");
    double fineTickShiftSeconds = 0.0;
    for (int millisecond = 0; millisecond < 1000; ++millisecond)
        fineTickShiftSeconds += engine::deck::decayedJogNudgePercent(0.2, millisecond * 0.001)
            * 0.001 / 100.0;
    ok &= require(fineTickShiftSeconds > 0.0001 && fineTickShiftSeconds < 0.00015,
                  "one fine tick shifts the source by 0.10-0.15 ms instead of roughly 1 ms");
    ok &= require(engine::deck::decayedJogNudgePercent(0.02, 0.020) == 0.02
                      && engine::deck::decayedJogNudgePercent(0.02, 0.040) > 0.001
                      && engine::deck::decayedJogNudgePercent(0.2, 0.250) == 0.0,
                  "fractional ticks decay without the old dead zone and fine bends settle within 250 ms");
    QTemporaryDir directory;
    std::array<QString, 4> paths;
    for (int i = 0; i < 4; ++i) {
        paths[static_cast<std::size_t>(i)] = directory.filePath(QString("track-%1.wav").arg(i));
        ok &= require(writeWave(paths[static_cast<std::size_t>(i)], 180.0 + i * 80.0),
                      "synthetic track created");
    }

    AudioPageCache cache(32 * 1024 * 1024);
    const auto presentationPath = directory.filePath(QStringLiteral("presentation.wav"));
    ok &= require(writeWave(presentationPath, 220.0, 8), "presentation fixture created");
    ok &= testMatchedPresentation(cache, presentationPath);
    ok &= testConcurrentPresentation(cache, presentationPath);
    DeckFixture deck(cache);
    auto& transport = deck.transport;

    const auto initial = transport.snapshot();
    ok &= require(!initial.hasTrack && !initial.playing && finiteSnapshot(initial),
                  "initial snapshot without track");
    ok &= require(transport.setPlaying(true), "play intent without track changes once");
    ok &= require(!transport.setPlaying(true), "identical play command is idempotent");
    ok &= require(!transport.seekToSeconds(0.2), "seek without track rejected");
    ok &= require(transport.setReverse(true) && transport.setSlipEnabled(true),
                  "reverse and slip state valid without track");
    transport.setPlaying(false);

    auto trackA = cache.openTrack({paths[0]});
    ok &= require(waitForPage(cache, trackA), "track A cached");
    ok &= require(transport.installPreparedTrack(trackA, {1, 48'000.0, 1.0}),
                  "track A installed");
    ok &= require(transport.snapshot().trackGeneration == 1
                  && transport.snapshot().trackLengthSeconds == 1.0,
                  "track configuration published");
    transport.setReverse(false);

    ok &= require(transport.seekToSeconds(0.25), "forward seek");
    ok &= require(std::abs(transport.snapshot().audiblePositionSeconds - 0.25) < 1.0e-9,
                  "forward seek position");
    transport.seekToSeconds(0.1);
    transport.seekToSeconds(0.9);
    transport.seekToSeconds(0.0);
    ok &= require(transport.snapshot().audiblePositionSeconds == 0.0, "rapid seeks end at latest target");
    transport.seekToSeconds(2.0);
    ok &= require(transport.snapshot().atTrackEnd
                  && transport.snapshot().audiblePositionSeconds == 1.0,
                  "seek clamps to and identifies track end");
    ok &= require(transport.setPlaying(true), "play intent accepted at track end");
    transport.ensureAudioRunning();
    ok &= require(!transport.audioRunning(), "audio does not restart at true EOF");
    transport.seekToSeconds(0.2);
    transport.ensureAudioRunning();
    ok &= require(transport.audioRunning(), "seek back from end permits play");
    ok &= require(transport.setPlaying(false), "pause changes state");
    ok &= require(!transport.setPlaying(false), "identical pause is idempotent");

    transport.seekToSeconds(0.98);
    transport.setPlaying(true);
    render(deck.graph, 16);
    transport.updateControlState({}, false, false);
    ok &= require(transport.snapshot().atTrackEnd && transport.playRequested(),
                  "natural EOF preserves play intent");
    for (int tick = 0; tick < 24; ++tick) {
        render(deck.graph);
        transport.updateControlState({}, false, false);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        ok &= require(transport.visualPositionSeconds(0.025) == 1.0
                      && transport.playheadPositionAtomic() == 1.0,
                      "EOF waveform and controller cursor remain exactly stationary");
    }
    transport.seekToSeconds(0.2);
    render(deck.graph, 2);
    transport.updateControlState({}, false, false);
    ok &= require(!transport.snapshot().atTrackEnd && transport.playRequested()
                  && transport.visualPositionSeconds(0.025) < 0.5,
                  "seeking back releases EOF display hold without pausing");
    transport.setPlaying(false);

    transport.seekAudioToSeconds(0.2);
    transport.publishScratchPosition(0.6);
    transport.startAudioPreservingScratchPosition();
    ok &= require(std::abs(transport.playheadPositionAtomic() - 0.6) < 1.0e-9,
                  "scratch release start does not re-anchor to the stale normal reader");
    transport.stopAudio();
    transport.seekAudioToSeconds(0.2);

    transport.setReverse(false);
    ok &= require(transport.setReverse(true) && transport.reverse(), "reverse enabled");
    ok &= require(transport.setReverse(false) && !transport.reverse(), "reverse disabled");
    transport.seekToSeconds(-0.02);
    ok &= require(transport.snapshot().preRollPositionSeconds < 0.0, "negative seek retained");
    transport.setReverse(true);
    transport.setPlaying(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(3));
    transport.updateControlState({}, false, false);
    ok &= require(transport.snapshot().audiblePositionSeconds < -0.02 && !transport.audioRunning(),
                  "reverse progresses silently into pre-roll");
    transport.setPlaying(false);
    transport.setReverse(false);
    transport.adoptScratchHandoffPosition(-1.0);
    ok &= require(std::abs(transport.positionSeconds() + 1.0) < 1.0e-9,
                  "paused scratch release preserves its signed cursor");
    transport.setPlaying(true);
    transport.seekToSeconds(-0.02);
    transport.setPlaybackRate(8.0);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const auto wrappedPreRoll = transport.updateControlState({true, -0.1, -0.01}, false, false);
    ok &= require(!wrappedPreRoll.leftPreRoll && transport.positionSeconds() >= -0.1
                      && transport.positionSeconds() < -0.01 && !transport.audioRunning(),
                  "a wholly negative loop wraps without starting the reader");
    transport.seekToSeconds(-0.01);
    std::this_thread::sleep_for(std::chrono::milliseconds(4));
    const auto preRollUpdate = transport.updateControlState({}, false, false);
    ok &= require(preRollUpdate.leftPreRoll && transport.snapshot().audiblePositionSeconds >= 0.0
                      && transport.audioRunning(),
                  "leaving the loop lets pre-roll cross zero into the audio reader");
    transport.setPlaybackRate(1.0);
    transport.seekToSeconds(0.24);
    render(deck.graph, 4);
    const auto crossingLoop = transport.updateControlState({true, -0.1, 0.25}, false, false);
    ok &= require(crossingLoop.enteredPreRoll && transport.positionSeconds() < 0.0
                      && !transport.audioRunning(),
                  "a loop crossing zero returns from audible playback to silent pre-roll");
    transport.setPlaying(false);

    transport.seekToSeconds(0.1);
    transport.setSlipEnabled(false);
    transport.setSlipEnabled(true);
    const double slipStart = transport.snapshot().backgroundPositionSeconds;
    transport.setPlaying(true);
    render(deck.graph, 4);
    transport.updateControlState({true, 0.05, 0.15}, false, false);
    transport.seekAudioToSeconds(0.6);
    render(deck.graph, 4);
    transport.updateControlState({true, 0.05, 0.15}, false, false);
    ok &= require(transport.snapshot().backgroundPositionSeconds >= slipStart,
                  "slip background advances independently");
    const double loopSlipPosition = transport.snapshot().backgroundPositionSeconds;
    transport.adoptScratchRenderedPosition(0.05, 0.025);
    ok &= require(transport.slipDiverted(false, true)
                     && transport.snapshot().backgroundPositionSeconds > loopSlipPosition
                     && std::abs(transport.snapshot().audiblePositionSeconds - 0.05) < 1.0e-9,
                  "scratch slip publishes independent audible and background positions");
    transport.returnToSlipPosition();
    ok &= require(std::abs(transport.audioPositionSeconds()
                           - transport.snapshot().backgroundPositionSeconds) < 0.01,
                  "slip returns to background position");
    transport.seekToSeconds(0.75, true);
    ok &= require(std::abs(transport.snapshot().backgroundPositionSeconds - 0.75) < 1.0e-9,
                  "confirmed overview seek resets the slip return position");
    transport.setPlaying(false);

    for (const bool initiallyReversed : {false, true}) {
        transport.setSlipEnabled(initiallyReversed);
        transport.setReverse(initiallyReversed);
        transport.setPlaybackRate(1.0);
        transport.seekToSeconds(0.5, true);
        transport.setPlaying(true);
        ok &= require(transport.beginSlipReverse(false, {}) && !transport.beginSlipReverse(false, {})
                      && transport.reverse() != initiallyReversed && transport.slipEnabled(),
                      "Slip Reverse flips the current direction once");
        render(deck.graph);
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
        transport.updateControlState({}, false, false);
        const auto background = transport.snapshot().backgroundPositionSeconds;
        ok &= require(initiallyReversed ? background < 0.5 : background > 0.5,
                      "hidden Slip Reverse timeline continues in the original direction");
        transport.setPlaying(false);
        ok &= require(transport.endSlipReverse() && !transport.endSlipReverse()
                      && transport.reverse() == initiallyReversed
                      && transport.slipEnabled() == initiallyReversed
                      && std::abs(transport.snapshot().audiblePositionSeconds - background) < 0.01,
                      "release restores direction, slip state and hidden cursor without resuming");
    }

    transport.seekToSeconds(0.4, true);
    auto& router = deck.graph.renderModeRouter();
    router.setFrameCuePosition(0.4);
    juce::AudioBuffer<float> cueBlock(2, 1280);
    for (int offset = 0; offset < 1280; offset += 256)
        deck.graph.getNextAudioBlock({&cueBlock, offset, 256});
    ok &= require(cueBlock.getRMSLevel(0, 0, 1280) > 0.01
                  && cueBlock.getSample(0, 640) == 0.0f
                  && !transport.playRequested()
                  && std::abs(transport.snapshot().audiblePositionSeconds - 0.4) < 1e-9,
                  "CDJ monitor repeats an independent 75 Hz frame without advancing playback");
    juce::AudioBuffer<float> movedCue(2, 768);
    deck.graph.getNextAudioBlock({&movedCue, 0, 256});
    router.setFrameCuePosition(46.0 / 75.0);
    deck.graph.getNextAudioBlock({&movedCue, 256, 256});
    deck.graph.getNextAudioBlock({&movedCue, 512, 256});
    ok &= require(std::abs(movedCue.getSample(0, 256) - cueBlock.getSample(0, 256)) < 0.001f
                  && movedCue.getSample(0, 639) == 0.0f
                  && movedCue.getSample(0, 640) == 0.0f
                  && std::abs(movedCue.getSample(0, 670) - cueBlock.getSample(0, 30)) > 0.01f,
                  "moving the CDJ cue changes source frames at a tapered boundary");
    router.setFrameCuePosition(-1.0);
    for (int offset = 0; offset < 1280; offset += 256)
        deck.graph.getNextAudioBlock({&cueBlock, offset, 256});
    ok &= require(cueBlock.getRMSLevel(0, 0, 1280) == 0.0f,
                  "clearing the frame cue silences a paused deck");

    auto trackB = cache.openTrack({paths[1]});
    ok &= require(waitForPage(cache, trackB), "track B cached");
    ok &= require(transport.installPreparedTrack(trackB, {2, 48'000.0, 1.0}),
                  "track B installed");
    ok &= require(!transport.installPreparedTrack(trackA, {1, 48'000.0, 1.0}),
                  "stale track generation rejected");
    ok &= require(transport.snapshot().trackGeneration == 2
                  && transport.snapshot().audiblePositionSeconds == 0.0,
                  "track switch resets position and preserves current generation");
    double trackSwitchTotalUs = 0.0;
    for (std::uint64_t generation = 3; generation <= 5; ++generation) {
        auto handle = cache.openTrack({paths[static_cast<std::size_t>((generation - 1) % 4)]});
        ok &= require(waitForPage(cache, handle), "switch track cached");
        const auto switchStart = std::chrono::steady_clock::now();
        ok &= require(transport.installPreparedTrack(handle, {generation, 48'000.0, 1.0}),
                      "rapid generation installed");
        trackSwitchTotalUs += std::chrono::duration<double, std::micro>(
            std::chrono::steady_clock::now() - switchStart).count();
    }
    transport.clearTrack(6);
    ok &= require(!transport.snapshot().hasTrack && transport.snapshot().trackGeneration == 6,
                  "clear invalidates old generations");

    auto stressHandle = cache.openTrack({paths[0]});
    ok &= require(waitForPage(cache, stressHandle), "stress track cached");
    transport.installPreparedTrack(stressHandle, {7, 48'000.0, 1.0});
    std::atomic<bool> reading {true};
    std::atomic<bool> snapshotsValid {true};
    std::thread reader([&] {
        std::uint64_t previousState = 0;
        while (reading.load(std::memory_order_acquire)) {
            const auto snapshot = transport.snapshot();
            if (!finiteSnapshot(snapshot) || snapshot.trackGeneration != 7
                || snapshot.stateGeneration < previousState)
                snapshotsValid.store(false, std::memory_order_release);
            previousState = snapshot.stateGeneration;
        }
    });
    for (int i = 0; i < 1'000; ++i) {
        transport.seekToSeconds(static_cast<double>(i % 1000) / 1000.0);
        transport.setReverse((i & 1) != 0);
        transport.setSlipEnabled((i & 2) != 0);
    }
    reading.store(false, std::memory_order_release);
    reader.join();
    ok &= require(snapshotsValid.load(std::memory_order_acquire),
                  "concurrent snapshots remain coherent");

    std::array<std::unique_ptr<DeckFixture>, 4> decks;
    for (auto& fixture : decks)
        fixture = std::make_unique<DeckFixture>(cache);
    std::array<std::uint64_t, 4> generations {10, 20, 30, 40};
    engine::sync::SyncCoordinator syncCoordinator;
    std::array<engine::sync::DeckSyncController, 4> syncControllers {{
        engine::sync::DeckSyncController({0}), engine::sync::DeckSyncController({1}),
        engine::sync::DeckSyncController({2}), engine::sync::DeckSyncController({3})}};
    for (std::size_t i = 0; i < decks.size(); ++i) {
        auto handle = cache.openTrack({paths[i]});
        ok &= require(waitForPage(cache, handle), "four-deck fixture cached");
        ok &= require(decks[i]->transport.installPreparedTrack(
                          handle, {generations[i], 48'000.0, 1.0}),
                      "four-deck track installed");
        syncCoordinator.registerDeck(static_cast<int>(i), syncControllers[i]);
        syncCoordinator.setDeckSyncEnabled(static_cast<int>(i), true);
    }
    ControlClock controlClock;
    std::array<bool, 4> scratching {};
    std::array<bool, 4> loopActive {};
    std::array<bool, 4> keylockEnabled {};
    std::array<int, 4> waveformSnapshots {};
    std::array<int, 4> midiSnapshots {};
    std::array<ControlClock::Registration, 4> clockRegistrations;
    for (std::size_t i = 0; i < decks.size(); ++i) {
        ControlClock::Callbacks callbacks;
        callbacks.transport = [&, i](const ControlTickContext&) {
            decks[i]->transport.updateControlState(
                {loopActive[i], 0.1, 0.4}, scratching[i], false);
        };
        callbacks.syncInput = [&, i](const ControlTickContext&) {
            const auto snapshot = decks[i]->transport.snapshot();
            engine::sync::DeckSyncInputSnapshot input;
            input.hasTrack = snapshot.hasTrack;
            input.playing = snapshot.playing;
            input.scratching = scratching[i];
            input.reverse = snapshot.reverse;
            input.slipEnabled = snapshot.slipEnabled;
            input.loopActive = loopActive[i];
            input.keylockEnabled = keylockEnabled[i];
            input.beatgridValid = true;
            input.downbeatValid = true;
            input.trackBpm = 96.0 + static_cast<double>(i) * 12.0;
            input.effectiveBpm = input.trackBpm * snapshot.playbackRate;
            input.playbackRate = snapshot.playbackRate;
            input.audiblePositionSeconds = snapshot.audiblePositionSeconds;
            input.beatPosition = input.audiblePositionSeconds * input.trackBpm / 60.0;
            input.beatPhase = std::fmod(input.beatPosition + 4.0, 1.0);
            input.barPosition = std::fmod(input.beatPosition + 16.0, 4.0) / 4.0;
            input.beatLengthSeconds = 60.0 / input.trackBpm;
            input.beatConfidence = 1.0;
            input.downbeatConfidence = 1.0;
            input.trackIdentity = i + 1;
            input.trackGeneration = snapshot.trackGeneration;
            input.transportGeneration = snapshot.stateGeneration;
            syncCoordinator.stageDeckInput(static_cast<int>(i), input);
        };
        callbacks.syncApply = [&, i](const ControlTickContext&) {
            const auto actions = syncControllers[i].takeActions();
            auto& deckTransport = decks[i]->transport;
            if (actions.tempoChanged)
                deckTransport.setPlaybackRate(std::clamp(
                    1.0 + actions.targetTempoPercent / 100.0, 0.01, 8.0));
            if (actions.seekRequested
                && actions.targetTrackGeneration == deckTransport.trackGeneration())
                deckTransport.seekToSeconds(deckTransport.snapshot().audiblePositionSeconds
                                            + actions.seekOffsetSeconds);
        };
        callbacks.waveform = [&, i](const ControlTickContext&) { ++waveformSnapshots[i]; };
        callbacks.feedback = [&, i](const ControlTickContext&) { ++midiSnapshots[i]; };
        clockRegistrations[i] = controlClock.registerCallbacks(std::move(callbacks));
    }
    ControlClock::Callbacks coordinatorCallbacks;
    coordinatorCallbacks.syncCoordinate = [&](const ControlTickContext&) {
        syncCoordinator.update();
    };
    auto coordinatorRegistration = controlClock.registerCallbacks(
        std::move(coordinatorCallbacks));
    std::mt19937 random(0xB40CD1u);
    auto controlStart = std::chrono::steady_clock::now();
    constexpr int stressSteps = 40;
    for (int step = 0; step < stressSteps; ++step) {
        for (std::size_t i = 0; i < decks.size(); ++i) {
            auto& fixture = *decks[i];
            const auto command = random() % 9;
            if (command == 0) fixture.transport.setPlaying(!fixture.transport.playRequested());
            if (command == 1) fixture.transport.seekToSeconds((random() % 1200) / 1000.0 - 0.1);
            if (command == 2) fixture.transport.setReverse((random() & 1u) != 0);
            if (command == 3) fixture.transport.setSlipEnabled((random() & 1u) != 0);
            if (command == 4) fixture.transport.setPlaybackRate(0.5 + (random() % 1500) / 1000.0);
            if (command == 5) {
                keylockEnabled[i] = (random() & 1u) != 0;
                fixture.transport.setKeylockEnabled(keylockEnabled[i]);
            }
            if (command == 6) fixture.transport.beginPreRoll(-0.001 * (1 + random() % 20));
            if (command == 7) fixture.transport.setLoopRegion({true, 0.1, 0.4});
            if (command == 8) fixture.transport.publishScratchPosition((random() % 1000) / 1000.0);
            scratching[i] = command == 8;
            loopActive[i] = (step & 3) == 0;
            render(fixture.graph);
        }
        if (step % 9 == 0)
            syncCoordinator.requestMaster((step / 9) % 4, true);
        if (step % 13 == 0) {
            engine::sync::LinkSyncSnapshot link;
            link.enabled = (step & 1) == 0;
            link.bpm = 120.0 + step;
            link.generation = static_cast<std::uint64_t>(step + 1);
            syncCoordinator.setLinkSnapshot(link);
        }
        controlClock.advanceForTesting(0.008);
        for (std::size_t i = 0; i < decks.size(); ++i) {
            const auto snapshot = decks[i]->transport.snapshot();
            ok &= require(finiteSnapshot(snapshot), "four-deck snapshot finite");
            ok &= require(snapshot.trackGeneration == generations[i],
                          "four-deck generation stable");
        }
    }
    const double fourDeckStressStepUs = std::chrono::duration<double, std::micro>(
        std::chrono::steady_clock::now() - controlStart).count() / (stressSteps * 4.0);

    controlStart = std::chrono::steady_clock::now();
    constexpr int controlIterations = 2'000;
    for (int step = 0; step < controlIterations; ++step)
        for (auto& fixture : decks)
            fixture->transport.updateControlState({}, false, false);
    const double fourDeckAverageUs = std::chrono::duration<double, std::micro>(
        std::chrono::steady_clock::now() - controlStart).count() / (controlIterations * 4.0);

    constexpr int measurementIterations = 20'000;
    auto measurementStart = std::chrono::steady_clock::now();
    std::uint64_t generationAccumulator = 0;
    for (int i = 0; i < measurementIterations; ++i)
        generationAccumulator += transport.snapshot().stateGeneration;
    const double snapshotNs = std::chrono::duration<double, std::nano>(
        std::chrono::steady_clock::now() - measurementStart).count() / measurementIterations;
    measurementStart = std::chrono::steady_clock::now();
    for (int i = 0; i < measurementIterations; ++i)
        transport.setPlaybackRate(0.75 + (i & 1) * 0.5);
    const double commandNs = std::chrono::duration<double, std::nano>(
        std::chrono::steady_clock::now() - measurementStart).count() / measurementIterations;
    measurementStart = std::chrono::steady_clock::now();
    constexpr int seekIterations = 500;
    for (int i = 0; i < seekIterations; ++i)
        transport.seekToSeconds((i % 1000) / 1000.0);
    const double seekUs = std::chrono::duration<double, std::micro>(
        std::chrono::steady_clock::now() - measurementStart).count() / seekIterations;

    for (const auto& fixture : decks)
        ok &= require(realtimeCountersAreZero(fixture->graph),
                      "four-deck realtime violation counters remain zero");
    ok &= require(realtimeCountersAreZero(deck.graph),
                  "transport realtime violation counters remain zero");
    ok &= require(controlClock.stats().maxCallbacksPerTick <= 21,
                  "control clock has bounded callbacks per tick");
    for (std::size_t i = 0; i < decks.size(); ++i) {
        ok &= require(waveformSnapshots[i] > 0, "waveform snapshots clocked");
        ok &= require(midiSnapshots[i] > 0, "MIDI feedback snapshots clocked");
        clockRegistrations[i].reset();
    }
    coordinatorRegistration.reset();
    controlClock.stop();
    const auto stoppedTicks = controlClock.stats().totalTicks;
    QCoreApplication::processEvents();
    ok &= require(controlClock.stats().totalTicks == stoppedTicks,
                  "control clock remains stopped during shutdown");
    syncCoordinator.shutdown();
    ok &= require(generationAccumulator != 0, "snapshot measurement consumed");
    std::cout << "PERF snapshot_read_ns=" << snapshotNs
              << " command_handoff_ns=" << commandNs
              << " seek_handoff_us=" << seekUs
              << " track_switch_us=" << trackSwitchTotalUs / 3.0
              << " four_deck_control_update_us=" << fourDeckAverageUs
              << " four_deck_stress_step_us=" << fourDeckStressStepUs << '\n';

    return ok ? 0 : 1;
}
