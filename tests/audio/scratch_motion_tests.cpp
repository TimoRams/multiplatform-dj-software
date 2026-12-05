// Reproducible scratch motion scenarios.
//
// The rig replays scripted hand movement through the same call the audio
// callback makes, so tracking quality is measured rather than guessed. Every
// scenario feeds a continuous velocity profile, emits controller events at a
// realistic cadence, and consumes fixed-size audio blocks in between — which is
// exactly the situation where a tracker that treats the last received target as
// stationary for the whole block starts to stutter.

#include "audio/cache/AudioPageCache.h"
#include "audio/internal/ScratchResampler.h"
#include "controllers/flx10/Flx10JogRouter.h"
#include "controllers/flx10/Flx10RealtimeScratchIngress.h"
#include "deck/scratch/ScratchController.h"
#include "deck/scratch/ScratchInput.h"

#include <QCoreApplication>
#include <QTemporaryDir>
#include <juce_audio_formats/juce_audio_formats.h>

#include <chrono>
#include <cmath>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <thread>
#include <tuple>
#include <vector>

namespace {

using engine::audio::ScratchResampler;

bool g_verbose = false;
int g_failures = 0;

bool require(bool value, const char* message)
{
    if (!value) {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
    return value;
}

constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 512;
// Typical jog event cadence of a USB controller.
constexpr double kEventIntervalSec = 0.002;
constexpr int kFixtureSamples = 48000 * 12;

void checkVirtualTurntable()
{
    using engine::scratch::VirtualTurntable;
    VirtualTurntable turntable;
    turntable.reset(1000.0, kSampleRate);
    const double quarterTurnSamples =
        VirtualTurntable::samplesPerRadian(kSampleRate) * VirtualTurntable::kPi / 2.0;
    turntable.addAngleDeltaDegrees(90.0);
    require(std::abs(turntable.targetSamplePosition()
                     - (1000.0 + quarterTurnSamples)) < 1e-8
                && std::abs(turntable.displayAngleDegrees() - 90.0) < 1e-8,
            "virtual turntable maps degrees to samples");
    turntable.addAngleDeltaRadians(-VirtualTurntable::kPi);
    require(std::abs(turntable.targetSamplePosition()
                     - (1000.0 - quarterTurnSamples)) < 1e-8
                && std::abs(turntable.displayAngleDegrees() - 270.0) < 1e-8,
            "virtual turntable preserves reverse travel and wrapped display angle");
    turntable.addTimeDeltaSeconds(0.25);
    require(std::abs(turntable.targetSamplePosition()
                     - (1000.0 - quarterTurnSamples + kSampleRate * 0.25)) < 1e-8
                && std::abs(turntable.displayAngleDegrees() - 320.0) < 1e-8,
            "virtual turntable applies time travel at the track sample rate");
    turntable.setAbsoluteTimeSeconds(1.25);
    turntable.setTrackSampleRate(96000.0);
    turntable.addTargetSampleDelta(20.0);
    turntable.addTimeDeltaSeconds(0.5);
    require(turntable.targetSamplePosition() == 108020.0,
            "virtual turntable absolute time and subsequent rate changes remain independent");
    turntable.reset(0.0, 0.0);
    turntable.addAngleDeltaRadians(1e-13);
    require(turntable.targetSamplePosition() == 0.0
                && turntable.displayAngleRadians() == 0.0,
            "virtual turntable ignores negligible angle deltas after reset");
    turntable.addTimeDeltaSeconds(2.0);
    require(turntable.targetSamplePosition() == 2.0,
            "virtual turntable retains its minimum sample-rate guard");
}

bool writeSineFixture(const QString& path, double frequencyHz = 1000.0)
{
    juce::WavAudioFormat format;
    auto fs = std::make_unique<juce::FileOutputStream>(juce::File(path.toStdString()));
    if (!fs->openedOk())
        return false;
    std::unique_ptr<juce::OutputStream> stream = std::move(fs);
    auto writer = format.createWriterFor(stream, juce::AudioFormatWriterOptions{}
        .withSampleRate(kSampleRate).withNumChannels(2).withBitsPerSample(24));
    if (!writer)
        return false;
    juce::AudioBuffer<float> data(2, kFixtureSamples);
    for (int i = 0; i < kFixtureSamples; ++i) {
        const double t = static_cast<double>(i) / kSampleRate;
        const auto value = static_cast<float>(
            0.5 * std::sin(2.0 * M_PI * frequencyHz * t));
        data.setSample(0, i, value);
        data.setSample(1, i, value);
    }
    return writer->writeFromAudioSampleBuffer(data, 0, kFixtureSamples);
}

bool waitResident(AudioPageCache& cache, const AudioCacheHandle& handle)
{
    const auto last = handle.pageCount() - 1;
    cache.requestRange(handle, 0, last, AudioCachePriority::ScratchNearPlayhead);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (std::chrono::steady_clock::now() < deadline) {
        bool ready = true;
        for (std::int64_t page = 0; page <= last; ++page)
            ready = static_cast<bool>(cache.tryGetPage(handle, page)) && ready;
        if (ready)
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
}

double renderSteadyScratchRms(AudioPageCache& cache,
                              const AudioCacheHandle& handle,
                              double rate)
{
    ScratchResampler scratch;
    scratch.prepare(2, kBlockSize, kSampleRate);
    scratch.setTrackLengthSamples(static_cast<double>(handle.lengthInSamples()));
    scratch.setTrackCacheSource(&cache, handle);
    scratch.reset(2.0 * kSampleRate);
    scratch.prefetchAround(scratch.readPosition());

    juce::AudioBuffer<float> out(2, kBlockSize);
    // Clear the rate ramp and starvation fade before measuring the steady state.
    for (int block = 0; block < 6; ++block)
        scratch.processBlock(rate, {&out, 0, kBlockSize});

    double sumSquares = 0.0;
    for (int ch = 0; ch < out.getNumChannels(); ++ch)
        for (int i = 0; i < out.getNumSamples(); ++i) {
            const double sample = out.getSample(ch, i);
            sumSquares += sample * sample;
        }
    return std::sqrt(sumSquares
        / static_cast<double>(out.getNumChannels() * out.getNumSamples()));
}

double renderFastBackspinAliasRms(AudioPageCache& cache,
                                  const AudioCacheHandle& handle,
                                  int blockSize)
{
    ScratchResampler scratch;
    scratch.prepare(2, blockSize, kSampleRate);
    scratch.setTrackLengthSamples(static_cast<double>(handle.lengthInSamples()));
    scratch.setTrackCacheSource(&cache, handle);
    scratch.reset(10.0 * kSampleRate);
    scratch.snapSmoothedRate(-ScratchResampler::kMaximumTrackingRate);
    scratch.prefetchAround(scratch.readPosition());

    juce::AudioBuffer<float> out(2, blockSize);
    double sumSquares = 0.0;
    std::uint64_t sampleCount = 0;
    double time = 0.0;
    const double blockSeconds = static_cast<double>(blockSize) / kSampleRate;
    while (time < 0.26) {
        const double targetRate = -ScratchResampler::kMaximumTrackingRate
            * std::exp(-time / 0.25);
        scratch.processBlock(targetRate, {&out, 0, blockSize});
        // Ignore only the first starvation-recovery block. All following
        // samples are part of the accelerating-cutoff measurement.
        if (time >= blockSeconds) {
            for (int ch = 0; ch < out.getNumChannels(); ++ch)
                for (int i = 0; i < out.getNumSamples(); ++i) {
                    const double sample = out.getSample(ch, i);
                    sumSquares += sample * sample;
                    ++sampleCount;
                }
        }
        time += blockSeconds;
    }
    return std::sqrt(sumSquares / static_cast<double>(std::max<std::uint64_t>(
        1, sampleCount)));
}

// The first blocks of every run are a genuine standing start: the hand begins
// at rest and the tracker has not seen a single event yet, so one block of pure
// stall is unavoidable in any causal system. Steady-state quality is measured
// after that, and the startup catch-up is reported on its own.
constexpr double kSettleSeconds = 0.040;

struct MotionResult {
    double maxRateStepX = 0.0;     // largest per-sample rate jump, in playback rates
    double maxRateStepDeltaX = 0.0; // largest acceleration discontinuity
    double maxErrSamples = 0.0;    // worst |read head - true hand position|
    // The same error expressed as time at the scenario's peak hand speed: how
    // stale the audio under the finger is. Normalising by the peak rather than
    // by the instantaneous speed keeps the figure meaningful through a zero
    // crossing, where the hand is momentarily still and the quotient against an
    // instantaneous speed diverges regardless of how well the head is tracking.
    double maxLagMs = 0.0;
    double startupErrSamples = 0.0;  // worst error during the standing start
    double startupLagMs = 0.0;
    double meanRateX = 0.0;        // achieved mean rate over the run
    double rmsBlockRateErrorX = 0.0;
    double toneResidualDb = 0.0;
    double travelRatio = 0.0;      // achieved travel / commanded travel
    bool travelMeaningful = false; // false when the movement nets out to zero
    std::uint64_t leadLimitedBlocks = 0;
    std::uint64_t starvationBlocks = 0;
    int blocks = 0;
    bool finite = true;
};

// velocityAt returns the hand speed in playback rates (1.0 = 1x forward).
// eventIntervalSec is the cadence the input actually arrives at: hardware jog
// rings report every couple of milliseconds, while an on-screen drag can only
// produce one event per UI frame.
MotionResult runMotion(AudioPageCache& cache,
                       const AudioCacheHandle& handle,
                       const char* name,
                       double startSample,
                       double durationSec,
                       const std::function<double(double)>& velocityAt,
                       double eventIntervalSec = kEventIntervalSec,
                       int blockSize = kBlockSize)
{
    ScratchResampler scratch;
    scratch.prepare(2, blockSize, kSampleRate);
    scratch.setTrackLengthSamples(static_cast<double>(kFixtureSamples));
    scratch.setTrackCacheSource(&cache, handle);
    scratch.reset(startSample);
    scratch.prefetchAround(startSample);

    juce::AudioBuffer<float> out(2, blockSize);
    MotionResult result;
    const double blockSeconds = static_cast<double>(blockSize) / kSampleRate;
    const int settleBlocks = std::max(
        1, static_cast<int>(std::ceil(kSettleSeconds / blockSeconds)));

    double peakSpeed = 0.0;
    double pathLength = 0.0;   // total distance travelled, direction ignored
    {
        constexpr double kStepSec = 0.00025;
        for (double t = 0.0; t < durationSec; t += kStepSec) {
            const double speed = std::abs(velocityAt(t));
            peakSpeed = std::max(peakSpeed, speed);
            pathLength += speed * kSampleRate * kStepSec;
        }
    }
    peakSpeed = std::max(peakSpeed, 0.05);

    // The hand is integrated on a fine grid; the tracker only ever sees the
    // sampled event stream, which is what the controller bridge delivers.
    double trueHandSample = startSample;
    double lastEventSample = startSample;
    double lastEventRate = 0.0;
    double lastEventTime = 0.0;
    double eventClock = 0.0;
    double handClock = 0.0;
    double time = 0.0;

    // Hand position at an arbitrary instant, integrated from rest on a fine
    // grid. Used to answer what an event arriving at that instant would report.
    const auto handSampleAt = [&velocityAt, startSample](double until) {
        constexpr double kStepSec = 0.00025;
        double position = startSample;
        for (double t = 0.0; t + kStepSec <= until; t += kStepSec)
            position += velocityAt(t + kStepSec * 0.5) * kSampleRate * kStepSec;
        return position;
    };

    // The audio thread does not read the raw event velocity; it reads
    // ScratchController::commandedHandSpeed(), which holds the last command for
    // a moment and then decays it so a lifted hand does not run on forever. How
    // much of it survives to the next event is therefore a function of the input
    // cadence, which is exactly what differs between a jog ring and a drag.
    const engine::scratch::ScratchControllerConfig cfg;
    const double intervalMs = eventIntervalSec * 1000.0;
    const double holdMs = std::max(cfg.commandVelocityHoldMs, intervalMs * 1.25);
    const double tauMs = std::max({1.0, cfg.commandVelocityDecayTauMs,
                                   intervalMs * 0.5});
    const auto commandedAt = [holdMs, tauMs](double rate, double ageSec) {
        const double ageMs = ageSec * 1000.0;
        return ageMs <= holdMs ? rate
                               : rate * std::exp(-(ageMs - holdMs) / tauMs);
    };

    while (time < durationSec) {
        // Causal order: the block is rendered from what the controller had
        // already delivered by the time it started. Events that land while it
        // plays are only visible to the next block, exactly as in the callback.
        const double blockEnd = time + blockSeconds;

        const double before = scratch.readPosition();
        scratch.processScratchTracking(lastEventSample,
                                       commandedAt(lastEventRate, time - lastEventTime),
                                       ScratchResampler::kMaximumTrackingRate,
                                       {&out, 0, blockSize},
                                       std::max(0.0, time - lastEventTime));
        const double after = scratch.readPosition();

        // The hand moves continuously whether or not an event happens to be due,
        // so it is integrated on its own fine grid. Comparing the read head to
        // the last *event* instead would charge the tracker for staleness the
        // input never told it about — and at a UI cadence some blocks receive no
        // event at all.
        constexpr double kHandStepSec = 0.00025;
        while (handClock + kHandStepSec <= blockEnd) {
            trueHandSample += velocityAt(handClock + kHandStepSec * 0.5)
                * kSampleRate * kHandStepSec;
            handClock += kHandStepSec;
        }

        while (eventClock + eventIntervalSec <= blockEnd) {
            eventClock += eventIntervalSec;
            // The event reports the hand where it actually was at that instant.
            lastEventSample = handSampleAt(eventClock);
            lastEventRate = velocityAt(eventClock - eventIntervalSec * 0.5);
            lastEventTime = eventClock;
        }

        for (int ch = 0; ch < 2 && result.finite; ++ch)
            for (int i = 0; i < blockSize; ++i)
                if (!std::isfinite(out.getSample(ch, i))) {
                    result.finite = false;
                    break;
                }

        const auto stats = scratch.motionStats();
        const double errSamples = std::abs(after - trueHandSample);
        if (result.blocks < settleBlocks) {
            result.startupErrSamples = std::max(result.startupErrSamples, errSamples);
        } else {
            result.maxRateStepX = std::max(result.maxRateStepX, stats.maxRateStep);
            result.maxRateStepDeltaX = std::max(
                result.maxRateStepDeltaX, stats.maxRateStepDelta);
            result.maxErrSamples = std::max(result.maxErrSamples, errSamples);
        }
        result.meanRateX += (after - before);
        ++result.blocks;
        time = blockEnd;
    }

    const double toMs = 1000.0 / (peakSpeed * kSampleRate);
    result.maxLagMs = result.maxErrSamples * toMs;
    result.startupLagMs = result.startupErrSamples * toMs;

    // Only meaningful when the movement actually goes somewhere. A scratch that
    // returns to where it started has a net travel near zero, so this ratio
    // divides two small numbers and says nothing about tracking quality; those
    // scenarios are judged on rate continuity and position error instead.
    const double commandedTravel = trueHandSample - startSample;
    const double achievedTravel = result.meanRateX;
    result.travelMeaningful = std::abs(commandedTravel) > 0.2 * pathLength;
    result.travelRatio = (result.travelMeaningful && std::abs(commandedTravel) > 1.0)
        ? achievedTravel / commandedTravel : 1.0;
    result.meanRateX /= std::max(1, result.blocks) * static_cast<double>(blockSize);

    // leadLimitedBlocks is a running counter inside the resampler, so the last
    // read already holds the total for this run.
    result.leadLimitedBlocks = scratch.motionStats().leadLimitedBlocks;
    result.starvationBlocks = scratch.cacheStats().starvationBlocks;

    if (g_verbose) {
        std::cout << "  " << name
                  << "  meanRate=" << result.meanRateX
                  << "x travelRatio=" << result.travelRatio
                  << " maxRateStep=" << result.maxRateStepX
                  << "x maxRateStepDelta=" << result.maxRateStepDeltaX
                  << "x maxLag=" << result.maxLagMs
                  << "ms maxErr=" << result.maxErrSamples
                  << "smp startupLag=" << result.startupLagMs
                  << "ms leadLimited=" << result.leadLimitedBlocks
                  << "/" << result.blocks << '\n';
    }
    return result;
}

struct ReleaseResult {
    double initialControllerRateX = 0.0;
    double maxRateStepX = 0.0;
    double maxRateStepDeltaX = 0.0;
    std::uint64_t starvationBlocks = 0;
    int blocks = 0;
    bool finite = true;
};

ReleaseResult runBackspinRelease(AudioPageCache& cache,
                                 const AudioCacheHandle& handle,
                                 int blockSize,
                                 double renderedRate = -7.9)
{
    ScratchResampler scratch;
    scratch.prepare(2, blockSize, kSampleRate);
    scratch.setTrackLengthSamples(static_cast<double>(kFixtureSamples));
    scratch.setTrackCacheSource(&cache, handle);
    scratch.reset(8.0 * kSampleRate);
    scratch.prefetchAround(scratch.readPosition());

    engine::scratch::ScratchController controller;
    controller.setTrackSampleRate(kSampleRate);
    controller.startScratch(scratch.readPosition(), false, 1.0);
    controller.setMeasuredNormalizedSpeed(renderedRate);
    scratch.snapSmoothedRate(renderedRate);
    (void) controller.requestRelease(true);
    const auto disposition = controller.releaseScratchWithSpeed(
        -8.0, true, 1.0, false);

    ReleaseResult result;
    result.finite = disposition
        == engine::scratch::ScratchReleaseDisposition::CoastToStop;
    result.initialControllerRateX = controller.normalizedRate();
    juce::AudioBuffer<float> out(2, blockSize);
    for (; result.blocks < 4000
           && controller.phase() != engine::scratch::ScratchPhase::HandoffPending;
         ++result.blocks) {
        const double targetRate = controller.processAudioBlock(
            blockSize, kSampleRate, kSampleRate);
        scratch.processBlock(targetRate, {&out, 0, blockSize});
        const auto stats = scratch.motionStats();
        result.maxRateStepX = std::max(result.maxRateStepX, stats.maxRateStep);
        result.maxRateStepDeltaX = std::max(
            result.maxRateStepDeltaX, stats.maxRateStepDelta);
        for (int ch = 0; ch < out.getNumChannels() && result.finite; ++ch)
            for (int i = 0; i < out.getNumSamples(); ++i)
                if (!std::isfinite(out.getSample(ch, i))) {
                    result.finite = false;
                    break;
                }
    }
    result.starvationBlocks = scratch.cacheStats().starvationBlocks;
    return result;
}

void testForwardAcceleration(AudioPageCache& cache, const AudioCacheHandle& handle)
{
    for (const int blockSize : {64, 256, 512}) {
        ScratchResampler scratch;
        scratch.prepare(2, blockSize, kSampleRate);
        scratch.setTrackLengthSamples(kFixtureSamples);
        scratch.setTrackCacheSource(&cache, handle);
        constexpr double start = 4.0 * kSampleRate;
        scratch.reset(start);
        scratch.prefetchAround(start);
        juce::AudioBuffer<float> out(2, blockSize);
        const double dt = blockSize / kSampleRate;
        double position = start;
        double maxRateError = 0.0;
        for (int block = 0; block * dt < 0.17; ++block) {
            const double t = block * dt;
            const auto speedAt = [](double seconds) {
                return 0.4 + std::clamp((seconds - 0.08) / 0.06, 0.0, 1.0) * 1.4;
            };
            const double before = scratch.readPosition();
            scratch.processScratchTracking(position, speedAt(t),
                ScratchResampler::kMaximumTrackingRate, {&out, 0, blockSize}, 0.0,
                0.0, std::numeric_limits<double>::infinity(), 0.015);
            const double expected = 0.5 * (speedAt(t) + speedAt(t + dt));
            position += expected * blockSize;
            if (t >= 0.09 && t + dt <= 0.14)
                maxRateError = std::max(maxRateError,
                    std::abs((scratch.readPosition() - before) / blockSize - expected));
        }
        if (g_verbose)
            std::cout << "Forward acceleration [" << blockSize << "] rate error="
                      << maxRateError << "x\n";
        require(maxRateError < 0.13,
                "tick smoothing preserves the speed of a short forward acceleration");
    }
}

MotionResult runFlx10JitterMotion(AudioPageCache& cache,
                                  const AudioCacheHandle& handle,
                                  int blockSize,
                                  double physicalRate = 6.0,
                                  bool idealInput = false)
{
    ScratchResampler scratch;
    scratch.prepare(2, blockSize, kSampleRate);
    scratch.setTrackLengthSamples(static_cast<double>(kFixtureSamples));
    scratch.setTrackCacheSource(&cache, handle);
    const double startSample = 4.0 * kSampleRate;
    scratch.reset(startSample);
    scratch.prefetchAround(startSample);

    flx10::Flx10RealtimeScratchIngress ingress;
    constexpr double kTimestampBase = 100.0;
    (void) ingress.touchDown(kTimestampBase);
    constexpr double kPacketTravelSeconds = 0.001;
    const double ticksPerPacket = physicalRate * kPacketTravelSeconds
        / flx10::scratchDeltaSeconds(1.0);
    double pendingTicks = 0.0;
    constexpr double receiveIntervals[] = {0.0007, 0.0013};

    double targetSample = startSample;
    double rawTargetSample = startSample;
    double commandedRate = 0.0;
    double lastEventTime = kTimestampBase;
    double nextEventTime = kTimestampBase + receiveIntervals[0];
    int eventIndex = 0;
    double audioTime = 0.0;
    const double blockSeconds = static_cast<double>(blockSize) / kSampleRate;
    const int settleBlocks = std::max(
        1, static_cast<int>(std::ceil(kSettleSeconds / blockSeconds)));
    juce::AudioBuffer<float> out(2, blockSize);
    MotionResult result;
    int measuredBlocks = 0;
    std::vector<float> toneSamples;
    toneSamples.reserve(static_cast<std::size_t>(0.5 * kSampleRate));

    while (audioTime < 0.5) {
        const double before = scratch.readPosition();
        scratch.processScratchTracking(
            idealInput ? startSample + physicalRate * audioTime * kSampleRate
                       : targetSample,
            idealInput ? physicalRate : commandedRate,
            ScratchResampler::kMaximumTrackingRate,
            {&out, 0, blockSize},
            idealInput ? 0.0
                       : std::max(0.0, kTimestampBase + audioTime - lastEventTime),
            std::numeric_limits<double>::quiet_NaN(),
            std::numeric_limits<double>::infinity(), idealInput ? 0.0 : 0.015);
        const double after = scratch.readPosition();
        const auto stats = scratch.motionStats();
        if (result.blocks >= settleBlocks) {
            // A longer fit has a genuine standing-start transient. Measure
            // steady pitch sidebands only after that response has settled.
            if (audioTime >= 0.15)
                for (int i = 0; i < blockSize; ++i)
                    toneSamples.push_back(out.getSample(0, i));
            result.maxRateStepX = std::max(result.maxRateStepX, stats.maxRateStep);
            result.maxRateStepDeltaX = std::max(
                result.maxRateStepDeltaX, stats.maxRateStepDelta);
            const double blockRate = (after - before) / blockSize;
            result.rmsBlockRateErrorX += (blockRate - physicalRate)
                * (blockRate - physicalRate);
            ++measuredBlocks;
            const double trueHand = startSample + physicalRate
                * (audioTime + blockSeconds) * kSampleRate;
            result.maxLagMs = std::max(result.maxLagMs,
                std::abs(after - trueHand) / (std::abs(physicalRate) * kSampleRate)
                    * 1000.0);
        }
        result.meanRateX += after - before;
        ++result.blocks;

        const double blockEnd = audioTime + blockSeconds;
        while (nextEventTime <= kTimestampBase + blockEnd) {
            pendingTicks += ticksPerPacket;
            const double wholeTicks = std::floor(pendingTicks);
            pendingTicks -= wholeTicks;
            if (wholeTicks > 0.0) {
                (void) ingress.platter(wholeTicks, nextEventTime);
                const auto snapshot = ingress.stream()->readForControlThread();
                rawTargetSample = startSample
                    + snapshot.cumulativeDeltaSeconds * kSampleRate;
                targetSample = startSample
                    + snapshot.fittedCumulativeDeltaSeconds * kSampleRate;
                commandedRate = snapshot.velocity;
                lastEventTime = snapshot.lastEventTimestampSeconds;
            }
            ++eventIndex;
            nextEventTime += receiveIntervals[eventIndex & 1];
        }
        audioTime = blockEnd;
    }

    result.meanRateX /= static_cast<double>(result.blocks * blockSize);
    result.rmsBlockRateErrorX = std::sqrt(result.rmsBlockRateErrorX
        / std::max(1, measuredBlocks));
    double bestCoherentEnergy = 0.0;
    double outputEnergy = 0.0;
    for (const float sample : toneSamples)
        outputEnergy += static_cast<double>(sample) * sample;
    const double centreHz = 1000.0 * result.meanRateX;
    for (int step = -20; step <= 20; ++step) {
        const double frequency = centreHz + step * 0.1;
        double sineProjection = 0.0, cosineProjection = 0.0;
        for (std::size_t i = 0; i < toneSamples.size(); ++i) {
            const double phase = 2.0 * M_PI * frequency
                * static_cast<double>(i) / kSampleRate;
            sineProjection += toneSamples[i] * std::sin(phase);
            cosineProjection += toneSamples[i] * std::cos(phase);
        }
        const double coherentEnergy = 2.0
            * (sineProjection * sineProjection + cosineProjection * cosineProjection)
            / std::max<std::size_t>(1, toneSamples.size());
        bestCoherentEnergy = std::max(bestCoherentEnergy, coherentEnergy);
    }
    result.toneResidualDb = 10.0 * std::log10(
        std::max(1.0e-12, outputEnergy - bestCoherentEnergy)
        / std::max(1.0e-12, bestCoherentEnergy));
    const double commandedTravel = rawTargetSample - startSample;
    const double achievedTravel = scratch.readPosition() - startSample;
    result.travelMeaningful = true;
    result.travelRatio = achievedTravel / commandedTravel;
    result.leadLimitedBlocks = scratch.motionStats().leadLimitedBlocks;
    result.starvationBlocks = scratch.cacheStats().starvationBlocks;
    for (int ch = 0; ch < out.getNumChannels() && result.finite; ++ch)
        for (int i = 0; i < out.getNumSamples(); ++i)
            if (!std::isfinite(out.getSample(ch, i))) {
                result.finite = false;
                break;
            }
    return result;
}

struct PlatterEvent {
    double timeSeconds;
    double ticks;
};

struct PlatterReplay {
    double parkedPeak = 0.0;
    double parkedPositionError = 0.0;
    double activePeak = 0.0;
    double peakRateStep = 0.0;
    double peakRateStepDelta = 0.0;
    std::uint64_t starvationBlocks = 0;
};

PlatterReplay replayPlatter(AudioPageCache& cache, const AudioCacheHandle& handle,
                            const std::vector<PlatterEvent>& events, int blockSize,
                            const QString& recording = {})
{
    ScratchResampler scratch;
    scratch.prepare(2, blockSize, kSampleRate);
    scratch.setTrackLengthSamples(static_cast<double>(handle.lengthInSamples()));
    scratch.setTrackCacheSource(&cache, handle);
    const double origin = 4.0 * kSampleRate;
    scratch.reset(origin);
    scratch.prefetchAround(origin);

    flx10::Flx10RealtimeScratchIngress ingress;
    constexpr double clockOrigin = 20.0;
    ingress.touchDown(clockOrigin);
    const auto stream = ingress.stream();
    auto snapshot = stream->readForControlThread();
    juce::AudioBuffer<float> output(2, blockSize);
    std::unique_ptr<juce::AudioFormatWriter> writer;
    if (!recording.isEmpty()) {
        auto file = std::make_unique<juce::FileOutputStream>(juce::File(recording.toStdString()));
        if (require(file->openedOk() && file->setPosition(0) && file->truncate().wasOk(),
                    "scratch replay recording opened and truncated")) {
            juce::WavAudioFormat format;
            std::unique_ptr<juce::OutputStream> fileStream = std::move(file);
            writer = format.createWriterFor(fileStream, juce::AudioFormatWriterOptions{}
                .withSampleRate(kSampleRate).withNumChannels(2).withBitsPerSample(24));
        }
    }

    PlatterReplay result;
    std::size_t next = 0;
    const auto frames = static_cast<int>((events.back().timeSeconds + 0.12) * kSampleRate);
    for (int frame = 0; frame < frames; frame += blockSize) {
        const double time = frame / kSampleRate;
        while (next < events.size() && events[next].timeSeconds <= time) {
            ingress.platter(events[next].ticks, clockOrigin + events[next].timeSeconds);
            ++next;
        }
        (void) stream->tryRead(snapshot);
        const auto motion = engine::scratch::realtimeScratchTrackingInput(snapshot, clockOrigin + time);
        scratch.processScratchTracking(origin + motion.positionSeconds * kSampleRate,
            motion.velocity, ScratchResampler::kMaximumTrackingRate, {&output, 0, blockSize},
            motion.inputAgeSeconds, std::numeric_limits<double>::quiet_NaN(),
            std::numeric_limits<double>::infinity(), 0.015, motion.moving);

        const double eventAge = clockOrigin + time - snapshot.lastEventTimestampSeconds;
        const double peak = output.getMagnitude(0, 0, blockSize);
        if (eventAge >= 0.025 && next < events.size())
            result.parkedPeak = std::max(result.parkedPeak, peak);
        if (eventAge >= 0.070)
            result.parkedPositionError = std::max(result.parkedPositionError,
                std::abs(scratch.readPosition() - origin - snapshot.cumulativeDeltaSeconds * kSampleRate));
        if (eventAge < 0.002 && time > 0.04)
            result.activePeak = std::max(result.activePeak, peak);
        const auto stats = scratch.motionStats();
        result.peakRateStep = std::max(result.peakRateStep, stats.maxRateStep);
        result.peakRateStepDelta = std::max(result.peakRateStepDelta, stats.maxRateStepDelta);
        if (writer)
            writer->writeFromAudioSampleBuffer(output, 0, blockSize);
    }
    result.starvationBlocks = scratch.cacheStats().starvationBlocks;
    return result;
}

void checkPlatterStopAndRestart(AudioPageCache& cache, const AudioCacheHandle& handle)
{
    std::vector<PlatterEvent> events;
    for (int frame = 1; frame <= 500; ++frame) {
        if (frame > 200 && frame <= 320)
            continue;
        const double jitter = (frame & 1) ? 0.00026 : 0.0;
        events.push_back({frame * 0.001 + jitter, frame <= 200 ? 4.0 : -5.0});
    }
    for (const int blockSize : {64, 128, 256, 512}) {
        const auto result = replayPlatter(cache, handle, events, blockSize);
        if (g_verbose)
            std::cout << "FLX10 held stop [" << blockSize << "] peak=" << result.parkedPeak
                      << " positionError=" << result.parkedPositionError
                      << " activePeak=" << result.activePeak
                      << " rateStep=" << result.peakRateStep
                      << " accelerationEdge=" << result.peakRateStepDelta
                      << " starvation=" << result.starvationBlocks << '\n';
        require(result.parkedPeak < 1.0e-5, "a held FLX10 platter renders silence during its stop");
        require(result.parkedPositionError < 0.1, "an FLX10 stop parks on the exact encoder tick");
        require(result.activePeak > 0.4, "reverse motion after a held stop regains full scratch level");
        require(result.peakRateStep < 0.032 && result.peakRateStepDelta < 0.0006,
                "parking and reversing preserve acceleration and jerk bounds");
        require(result.starvationBlocks == 0, "stopping and restarting do not starve scratch audio");
    }

    const auto tracePath = qEnvironmentVariable("BROCKDJ_FLX10_SCRATCH_TRACE");
    if (tracePath.isEmpty())
        return;
    std::ifstream trace(tracePath.toStdString());
    std::vector<PlatterEvent> capturedEvents;
    PlatterEvent event {};
    while (trace >> event.timeSeconds >> event.ticks)
        capturedEvents.push_back(event);
    if (!require(!capturedEvents.empty(), "scratch trace contains timestamped movement"))
        return;
    const auto captured = replayPlatter(cache, handle, capturedEvents, 256,
        qEnvironmentVariable("BROCKDJ_FLX10_SCRATCH_WAV"));
    std::cout << "FLX10 capture replay: events=" << capturedEvents.size()
              << " parkedPeak=" << captured.parkedPeak << " activePeak=" << captured.activePeak
              << " positionError=" << captured.parkedPositionError
              << " rateStep=" << captured.peakRateStep
              << " accelerationEdge=" << captured.peakRateStepDelta
              << " starvation=" << captured.starvationBlocks << '\n';
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    g_verbose = qEnvironmentVariableIsSet("BROCKDJ_SCRATCH_VERBOSE");
    checkVirtualTurntable();

    QTemporaryDir dir;
    const QString fixture = dir.filePath("scratch-motion.wav");
    if (!require(writeSineFixture(fixture), "sine fixture written"))
        return 1;

    AudioPageCache cache;
    auto handle = cache.openTrack({fixture});
    if (!require(handle.isValid(), "fixture handle valid"))
        return 1;
    if (!require(waitResident(cache, handle), "whole fixture resident in cache"))
        return 1;

    checkPlatterStopAndRestart(cache, handle);

    // A 10 kHz source played at 4x would fold back into the audible band with
    // polynomial interpolation. The scratch reader must reject it before it is
    // decimated; an output low-pass is too late once that alias exists.
    const QString aliasFixture = dir.filePath("scratch-alias.wav");
    if (!require(writeSineFixture(aliasFixture, 10000.0),
                 "alias fixture written"))
        return 1;
    auto aliasHandle = cache.openTrack({aliasFixture});
    if (!require(aliasHandle.isValid(), "alias fixture handle valid"))
        return 1;
    if (!require(waitResident(cache, aliasHandle),
                 "alias fixture resident in cache"))
        return 1;

    const double oneXRms = renderSteadyScratchRms(cache, aliasHandle, 1.0);
    const double fourXRms = renderSteadyScratchRms(cache, aliasHandle, 4.0);
    const double reverseFourXRms = renderSteadyScratchRms(cache, aliasHandle, -4.0);
    if (g_verbose)
        std::cout << "scratch anti-alias: 1x RMS=" << oneXRms
                  << " 4x RMS=" << fourXRms
                  << " reverse 4x RMS=" << reverseFourXRms << '\n';
    require(oneXRms > 0.2, "scratch resampler preserves in-band detail at 1x");
    require(fourXRms < oneXRms * 0.005,
            "scratch resampler rejects fold-back alias before 4x decimation");
    require(reverseFourXRms < oneXRms * 0.005,
            "scratch resampler rejects fold-back alias during fast reverse playback");

    // Cover the less extreme but musically common 2x case separately. The
    // source tone would otherwise fold from 36 kHz down to a very audible
    // 12 kHz whistle, while at 1x it must remain essentially unfiltered.
    const QString highBandFixture = dir.filePath("scratch-high-band.wav");
    if (!require(writeSineFixture(highBandFixture, 18000.0),
                 "high-band alias fixture written"))
        return 1;
    auto highBandHandle = cache.openTrack({highBandFixture});
    if (!require(highBandHandle.isValid(), "high-band fixture handle valid")
        || !require(waitResident(cache, highBandHandle),
                    "high-band fixture resident in cache")) {
        return 1;
    }
    const double highBandOneXRms = renderSteadyScratchRms(cache, highBandHandle, 1.0);
    const double highBandTwoXRms = renderSteadyScratchRms(cache, highBandHandle, 2.0);
    if (g_verbose)
        std::cout << "scratch high-band: 1x RMS=" << highBandOneXRms
                  << " 2x RMS=" << highBandTwoXRms << '\n';
    require(highBandOneXRms > 0.2,
            "scratch resampler retains high-frequency detail at 1x");
    require(highBandTwoXRms < highBandOneXRms * 0.01,
            "scratch resampler rejects audible alias at 2x");
    for (const int aliasBlockSize : {128, 512}) {
        const double backspinAliasRms = renderFastBackspinAliasRms(
            cache, highBandHandle, aliasBlockSize);
        if (g_verbose) {
            std::cout << "scratch decaying backspin alias [" << aliasBlockSize
                      << "] RMS=" << backspinAliasRms << '\n';
        }
        require(backspinAliasRms < highBandOneXRms * 0.005,
                "decelerating reverse throw stays band-limited while cutoff moves");
    }

    // Stop-band rejection alone can be made impressive by simply low-passing
    // too much. Verify that fast playback still carries useful source detail up
    // to a conservative fraction of its legal pre-decimation band.
    struct PassbandCase { double frequencyHz; double rate; };
    for (const PassbandCase passband : {
             PassbandCase {8'000.0, 2.0},
             PassbandCase {4'000.0, 4.0},
             PassbandCase {2'500.0, 6.0},
             PassbandCase {1'800.0, 8.0},
             PassbandCase {1'200.0, ScratchResampler::kMaximumTrackingRate}}) {
        const QString path = dir.filePath(
            QStringLiteral("scratch-pass-%1-%2.wav")
                .arg(passband.frequencyHz).arg(passband.rate));
        if (!require(writeSineFixture(path, passband.frequencyHz),
                     "scratch passband fixture written")) {
            return 1;
        }
        auto passHandle = cache.openTrack({path});
        if (!require(passHandle.isValid(), "scratch passband handle valid")
            || !require(waitResident(cache, passHandle),
                        "scratch passband fixture resident in cache")) {
            return 1;
        }
        const double baseRms = renderSteadyScratchRms(cache, passHandle, 1.0);
        const double fastRms = renderSteadyScratchRms(
            cache, passHandle, passband.rate);
        if (g_verbose) {
            std::cout << "scratch passband: " << passband.frequencyHz << "Hz @"
                      << passband.rate << "x ratio=" << fastRms / baseRms << '\n';
        }
        require(baseRms > 0.2 && fastRms > baseRms * 0.70,
                "scratch resampler retains the usable high-speed passband");
        cache.releaseTrack(passHandle);
    }

    if (g_verbose)
        std::cout << "scratch motion scenarios:\n";

    const double start = 4.0 * kSampleRate;

    {
        // A slow UI drag may advance just one pixel every 100 ms. Its velocity
        // decays between events, but the distance already predicted since the
        // last event must never shrink: that would play the same grain backwards
        // before the next forward pixel arrives.
        constexpr double eventInterval = 0.100;
        constexpr double speed = 0.100;
        constexpr double hold = 0.050;
        constexpr double decay = 0.020;
        const double blockSeconds = 128.0 / kSampleRate;
        const auto runQuantizedUi = [&](bool integrateLead) {
            ScratchResampler scratch;
            scratch.prepare(2, 128, kSampleRate);
            scratch.setTrackLengthSamples(static_cast<double>(kFixtureSamples));
            scratch.setTrackCacheSource(&cache, handle);
            scratch.reset(start);
            juce::AudioBuffer<float> out(2, 128);
            double worstReverseRate = 0.0;
            double peakForwardRate = 0.0;
            for (int block = 0; block < 110; ++block) {
                const double time = block * blockSeconds;
                const int eventIndex = static_cast<int>(time / eventInterval);
                const double target = start
                    + (eventIndex + 1) * speed * kSampleRate * eventInterval;
                const double age = time - eventIndex * eventInterval;
                const double fadingAge = std::max(0.0, age - hold);
                const double rate = speed * std::exp(-fadingAge / decay);
                const double lead = speed * kSampleRate *
                    (std::min(age, hold) + decay * (-std::expm1(-fadingAge / decay)));
                scratch.processScratchTracking(target, rate,
                    ScratchResampler::kMaximumTrackingRate,
                    {&out, 0, 128}, age,
                    integrateLead ? lead : std::numeric_limits<double>::quiet_NaN(),
                    integrateLead ? 0.11 : std::numeric_limits<double>::infinity());
                if (age > 0.040 && age < 0.098)
                    worstReverseRate = std::min(worstReverseRate,
                                                 scratch.motionStats().minRate);
                if (block > 40)
                    peakForwardRate = std::max(peakForwardRate,
                                                scratch.motionStats().maxRate);
            }
            const double trueHandAtEnd = start + speed * kSampleRate
                * (eventInterval + 110 * blockSeconds);
            return std::tuple {worstReverseRate, peakForwardRate,
                               std::abs(scratch.readPosition() - trueHandAtEnd)};
        };
        const auto previous = runQuantizedUi(false);
        const auto corrected = runQuantizedUi(true);
        if (g_verbose)
            std::cout << "slow quantized UI reverse rate=" << std::get<0>(previous)
                      << "x before, " << std::get<0>(corrected) << "x after; peak="
                      << std::get<1>(corrected) << "x error="
                      << std::get<2>(corrected) << " samples\n";
        require(std::get<0>(previous) < -0.025,
                "sparse UI fixture reproduces unwanted backward playback");
        require(std::get<0>(corrected) > -0.025,
                "slow forward UI steps do not repeatedly play backwards");
        require(std::get<1>(corrected) < 0.30,
                "one-pixel UI steps do not produce a fast pitch burst");
        require(std::get<2>(corrected) < 160.0,
                "slow UI prediction stays close to the moving hand");

        ScratchResampler reversingScratch;
        reversingScratch.prepare(2, 128, kSampleRate);
        reversingScratch.setTrackLengthSamples(static_cast<double>(kFixtureSamples));
        reversingScratch.setTrackCacheSource(&cache, handle);
        reversingScratch.reset(start);
        juce::AudioBuffer<float> reverseOut(2, 128);
        double establishedReverseRate = 0.0;
        for (int block = 0; block < 210; ++block) {
            const double time = block * blockSeconds;
            const int eventIndex = static_cast<int>(time / eventInterval);
            const double direction = eventIndex < 3 ? 1.0 : -1.0;
            const double stepIndex = eventIndex < 3
                ? eventIndex + 1.0 : 5.0 - eventIndex;
            const double target = start + stepIndex * speed * kSampleRate
                * eventInterval;
            const double age = time - eventIndex * eventInterval;
            const double fadingAge = std::max(0.0, age - hold);
            const double rate = direction * speed * std::exp(-fadingAge / decay);
            const double lead = direction * speed * kSampleRate *
                (std::min(age, hold) + decay * (-std::expm1(-fadingAge / decay)));
            reversingScratch.processScratchTracking(target, rate,
                ScratchResampler::kMaximumTrackingRate,
                {&reverseOut, 0, 128}, age, lead, 0.11);
            if (time > 0.36)
                establishedReverseRate = std::min(establishedReverseRate,
                                                   reversingScratch.motionStats().minRate);
        }
        require(establishedReverseRate < -0.04,
                "slow UI scratch follows a deliberate reverse gesture");
    }

    {
        engine::scratch::ScratchController controller;
        controller.setTrackSampleRate(kSampleRate);
        controller.startScratch(start, false, 1.0);
        controller.submitHandDelta(0.0016, 0.016);
        controller.submitHandDelta(-0.0016, 0.016);
        require(controller.commandedHandSpeed() < -0.09,
                "slow UI reversal takes effect on the first opposite movement");
    }

    {
        // A delayed audio callback may report the previous read-head speed
        // between two pointer events. That feedback must not change the hand
        // velocity estimated from the same sequence of pointer movements.
        engine::scratch::ScratchController reference;
        engine::scratch::ScratchController withAudioFeedback;
        for (auto* controller : {&reference, &withAudioFeedback}) {
            controller->setTrackSampleRate(kSampleRate);
            controller->startScratch(start, false, 1.0);
            controller->submitHandDelta(0.008, 0.016);
        }
        withAudioFeedback.setMeasuredNormalizedSpeed(-2.0);
        reference.submitHandDelta(-0.004, 0.016);
        withAudioFeedback.submitHandDelta(-0.004, 0.016);
        require(std::abs(reference.commandedHandSpeed()
                         - withAudioFeedback.commandedHandSpeed()) < 1e-12,
                "audio read-head feedback cannot alter UI hand tracking");
    }

    {
        engine::scratch::ScratchController controller;
        controller.setTrackSampleRate(kSampleRate);
        controller.startScratch(start, false, 1.0);
        for (int i = 0; i < 3; ++i)
            controller.submitHandDelta(0.016, 0.016);

        const double forwardRelease = controller.releaseSpeedEstimate();
        controller.submitHandDelta(-0.080, 0.016);
        const double jitterRelease = controller.releaseSpeedEstimate();
        controller.submitHandDelta(-0.080, 0.016);
        const double confirmedReverseRelease = controller.releaseSpeedEstimate();

        require(forwardRelease > 0.0,
                "UI release estimate follows forward platter movement");
        require(jitterRelease > 0.0,
                "one opposite lift-off sample cannot reverse UI release");
        require(confirmedReverseRelease < 0.0,
                "two opposite samples confirm an intentional direction change");
    }

    // Touch release uses a separate coast path from position tracking. Its
    // controller publishes one exponential speed sample per callback; the
    // resampler must turn those samples into a continuous backspin rather than
    // reaching each one immediately and holding a pitch stair until the next
    // block. Exercise multiple device sizes because the slope is a physical
    // rate-per-second property, not a fixed number of samples.
    for (const int releaseBlockSize : {128, 256, 512}) {
        const auto release = runBackspinRelease(
            cache, handle, releaseBlockSize);
        if (g_verbose) {
            std::cout << "backspin release [" << releaseBlockSize << "]"
                      << " initial=" << release.initialControllerRateX
                      << " maxRateStep=" << release.maxRateStepX
                      << "x maxRateStepDelta=" << release.maxRateStepDeltaX
                      << "x blocks=" << release.blocks << '\n';
        }
        require(release.finite,
                "backspin release remains finite until coast handoff");
        require(release.initialControllerRateX < -7.99,
                "backspin release preserves the full 8x FLX10 range");
        require(release.starvationBlocks == 0,
                "8x reverse release keeps its cache window resident");
        require(release.blocks < 4000,
                "backspin release reaches its coast handoff");
        require(release.maxRateStepX < 0.0015,
                "backspin release has no callback-rate pitch stairs");
        require(release.maxRateStepDeltaX < 0.0015,
                "backspin release acceleration stays continuous at block boundaries");
    }

    // The native touch-up velocity can legitimately be newer than the rate the
    // final tracking block rendered. A short device block must not turn that
    // difference into a single 2x->8x acceleration impulse.
    for (const int releaseBlockSize : {128, 512}) {
        const auto catchUpRelease = runBackspinRelease(
            cache, handle, releaseBlockSize, -2.0);
        if (g_verbose) {
            std::cout << "backspin release catch-up [" << releaseBlockSize << "]"
                      << " maxRateStep=" << catchUpRelease.maxRateStepX
                      << "x maxRateStepDelta="
                      << catchUpRelease.maxRateStepDeltaX << "x\n";
        }
        require(catchUpRelease.finite && catchUpRelease.blocks < 4000,
                "mismatched fast release reaches a finite coast handoff");
        require(catchUpRelease.maxRateStepX < 0.032,
                "mismatched fast release respects physical acceleration");
        require(catchUpRelease.maxRateStepDeltaX < 0.0006,
                "mismatched fast release has no single-sample acceleration edge");
        require(catchUpRelease.starvationBlocks == 0,
                "mismatched fast release keeps its reverse cache window resident");
    }

    // Full FLX10 path: exact tick travel plus deliberately jittered receive
    // timestamps enters the real jog estimator and then the audio trajectory.
    // This catches fixes that make the estimator look stable in isolation but
    // still turn its blockwise updates into pitch modulation downstream.
    testForwardAcceleration(cache, handle);
    for (const int jitterBlockSize : {128, 256, 512}) {
        const auto jitter = runFlx10JitterMotion(cache, handle, jitterBlockSize);
        if (g_verbose) {
            std::cout << "FLX10 jitter trajectory [" << jitterBlockSize << "]"
                      << " meanRate=" << jitter.meanRateX
                      << "x travel=" << jitter.travelRatio
                      << " maxRateStep=" << jitter.maxRateStepX
                      << "x maxRateStepDelta=" << jitter.maxRateStepDeltaX << "x\n";
        }
        require(jitter.finite, "FLX10 jitter trajectory remains finite");
        require(std::abs(jitter.travelRatio - 1.0) < 0.03,
                "FLX10 jitter trajectory preserves exact platter travel");
        require(std::abs(jitter.meanRateX - 6.0) < 0.20,
                "FLX10 jitter trajectory preserves fast platter speed");
        require(jitter.maxRateStepX < 0.02,
                "FLX10 jitter trajectory has no audible speed step");
        require(jitter.maxRateStepDeltaX < 0.001,
                "FLX10 jitter trajectory has no callback-rate acceleration edge");
        require(jitter.leadLimitedBlocks == 0,
                "FLX10 jitter trajectory never trips the runaway guard");
    }

    for (const double physicalRate : {0.1, 1.0}) {
        for (const int blockSize : {128, 256, 512}) {
            const auto motion = runFlx10JitterMotion(cache, handle, blockSize,
                                                     physicalRate);
            if (g_verbose)
                std::cout << "FLX10 " << physicalRate << "x jitter [" << blockSize
                          << "] mean=" << motion.meanRateX
                          << " travel=" << motion.travelRatio
                          << " rateStep=" << motion.maxRateStepX
                          << " rateRms=" << motion.rmsBlockRateErrorX
                          << " toneResidualDb=" << motion.toneResidualDb
                          << " maxLagMs=" << motion.maxLagMs
                          << " starvation=" << motion.starvationBlocks
                          << " accelEdge=" << motion.maxRateStepDeltaX << '\n';
            require(motion.finite, "slow/nominal FLX10 jitter output stays finite");
            require(std::abs(motion.travelRatio - 1.0) < 0.01,
                    "slow/nominal FLX10 preserves exact tick travel");
            require(motion.maxLagMs < 2.0,
                    "slow/nominal FLX10 read head stays within two milliseconds of the hand");
            require(motion.rmsBlockRateErrorX < physicalRate * 0.04,
                    "slow/nominal FLX10 whole-tick motion has low pitch flutter");
            require(motion.maxRateStepX < 0.002,
                    "slow/nominal FLX10 whole-tick motion has no sharp rate step");
            require(motion.toneResidualDb < (physicalRate < 0.5 ? -20.0 : -25.0),
                    "slow/nominal FLX10 rendered tone has no strong flanger sidebands");
            require(motion.starvationBlocks == 0,
                    "slow/nominal FLX10 renders without scratch cache starvation");
            require(motion.leadLimitedBlocks == 0,
                    "slow/nominal FLX10 does not hit the runaway guard");
        }
    }
    {
        const auto ideal = runFlx10JitterMotion(cache, handle, 512, 1.0, true);
        require(ideal.toneResidualDb < -80.0,
                "ideal 1x scratch reader is clean without FLX10 timing jitter");
        if (g_verbose)
            std::cout << "ideal 1x tone residual=" << ideal.toneResidualDb << " dB\n";
    }

    struct Scenario {
        const char* name;
        double durationSec;
        std::function<double(double)> velocity;
        // A movement whose direction changes faster than a UI frame rate can
        // convey. Nothing downstream can recover detail the input never carried,
        // so these are only checked for stability at that cadence.
        bool needsHighInputRate = false;
        // Worst tolerated position error, as time at the peak hand speed.
        double lagBudgetMs = 12.0;
    };

    const std::vector<Scenario> scenarios {
        {"slow forward drag 0.1x", 0.5, [](double) { return 0.1; }},
        {"slow reverse drag 0.1x", 0.5, [](double) { return -0.1; }},
        {"nominal forward 1x", 0.5, [](double) { return 1.0; }},
        {"nominal reverse 1x", 0.5, [](double) { return -1.0; }},
        {"fast forward throw 4x", 0.4, [](double) { return 4.0; }},
        {"fast reverse throw 4x", 0.4, [](double) { return -4.0; }},
        {"extreme forward throw 8x", 0.4, [](double) { return 8.0; }},
        {"extreme reverse throw 8x", 0.4, [](double) { return -8.0; }},
        // A baby scratch: back and forth at roughly 5 Hz.
        {"baby scratch", 0.8,
         [](double t) { return 1.6 * std::sin(2.0 * M_PI * 5.0 * t); },
         false, 12.0},
        // Alternating ±1x every 60 ms — the direction-change stress case. The
        // reversal is shaped over a few milliseconds because a hand cannot flip
        // a platter instantaneously; a true step would only measure how fast the
        // tracker follows an unphysical infinite acceleration.
        {"alternating +-1x", 0.8,
         [](double t) { return std::tanh(3.0 * std::sin(2.0 * M_PI * t / 0.12)); },
         // A 60 Hz screen drag cannot describe this turn, but the FLX10 stream
         // can. Keep the hardware lag budget pinned separately.
         true, 15.0},
        // Backspin: a hard reverse throw decaying back to rest.
        {"backspin", 0.6,
         [](double t) { return -6.0 * std::exp(-t / 0.25); }},
    };

    for (const int motionBlockSize : {128, 256, 512}) {
        for (const auto& scenario : scenarios) {
            const std::string name = std::string(scenario.name) + " ["
                + std::to_string(motionBlockSize) + "]";
            const auto result = runMotion(cache, handle, name.c_str(), start,
                                          scenario.durationSec, scenario.velocity,
                                          kEventIntervalSec, motionBlockSize);

            require(result.finite,
                    (name + ": output finite").c_str());

            // Every scenario must actually move the read head the distance the hand
            // asked for. A tracker that stalls mid-block shows up here first.
            if (result.travelMeaningful) {
                require(std::abs(result.travelRatio - 1.0) < 0.12,
                        (name + ": travels the commanded distance").c_str());
            }

            // The read head must stay glued to the hand. Anything beyond a few
            // milliseconds is audible as the scratch feeling detached.
            require(result.maxLagMs < scenario.lagBudgetMs,
                    (name + ": read head stays close to the hand").c_str());

            // Per-sample rate must stay continuous. A frozen-then-released read head
            // produces a large step here, which is what clicks and sounds digital.
            require(result.maxRateStepX < 0.05,
                    (name + ": rate stays continuous between samples").c_str());
            // The old block-constant velocity reference passed the rate test above
            // but changed acceleration abruptly at every callback. Pin curvature as
            // well; this is the block-rate buzz heard as a technical scratch tone.
            require(result.maxRateStepDeltaX < 0.001,
                    (name + ": acceleration stays continuous between blocks").c_str());
        }
    }

    // The same movements dragged on screen. A pointer or touch drag can only
    // produce one event per UI frame, so the audio thread sees the hand roughly
    // eight times less often than it does from a jog ring. Tracking quality must
    // not depend on which of the two is driving.
    constexpr double kUiFrameSec = 1.0 / 60.0;
    for (const auto& scenario : scenarios) {
        const std::string name = std::string(scenario.name) + " [screen drag]";
        const auto result = runMotion(cache, handle, name.c_str(), start,
                                      scenario.durationSec, scenario.velocity,
                                      kUiFrameSec);

        require(result.finite, (name + ": output finite").c_str());
        require(result.maxRateStepDeltaX < 0.002,
                (name + ": screen-drag acceleration has no callback edge").c_str());

        if (scenario.needsHighInputRate) {
            // The input itself cannot describe this movement at one event per
            // frame, so only stability is required. Reproducing it faithfully
            // needs a jog ring, and no amount of downstream work changes that.
            require(result.maxRateStepX < 1.0,
                    (name + ": stays stable even when the input undersamples").c_str());
            continue;
        }

        if (result.travelMeaningful) {
            require(std::abs(result.travelRatio - 1.0) < 0.12,
                    (name + ": travels the commanded distance").c_str());
        }
        // Budget: half a frame of event age plus one audio block and a small
        // integration allowance. That is the most the head can know about a
        // hand reporting this rarely; the FLX10 path is held to the tighter
        // per-scenario budget above.
        constexpr double kScreenLagBudgetMs = 1000.0
            * (0.5 * kUiFrameSec + static_cast<double>(kBlockSize) / kSampleRate)
            + 0.5;
        require(result.maxLagMs < kScreenLagBudgetMs,
                (name + ": read head stays close to the hand").c_str());
        require(result.maxRateStepX < 0.05,
                (name + ": rate stays continuous between samples").c_str());
    }

    // Steady drags must never need the lead limiter: it exists for stale
    // commands, not for normal movement.
    for (const double rate : {0.25, 1.0, 2.0, 4.0, 8.0}) {
        const auto forward = runMotion(cache, handle, "steady", start, 0.4,
                                       [rate](double) { return rate; });
        require(forward.leadLimitedBlocks == 0,
                "steady forward drag never hits the lead limiter");
        const auto reverse = runMotion(cache, handle, "steady reverse", 8.0 * kSampleRate,
                                       0.4, [rate](double) { return -rate; });
        require(reverse.leadLimitedBlocks == 0,
                "steady reverse drag never hits the lead limiter");
    }

    // A sign change must never arrive as a rate step. These traces cross zero at
    // a range of speeds, including one that crosses inside a single block, so
    // the crossing cannot hide in a block boundary.
    for (const double peak : {0.5, 2.0, 6.0}) {
        for (const double turnSec : {0.20, 0.05, 0.008}) {
            const std::string name = "sign change +-" + std::to_string(peak).substr(0, 3)
                + "x over " + std::to_string(turnSec).substr(0, 5) + "s";
            const auto result = runMotion(cache, handle, name.c_str(), start, 0.4,
                                          [peak, turnSec](double t) {
                                              // Linear sweep down through zero,
                                              // held either side of the turn.
                                              const double turnStart = 0.2 - turnSec * 0.5;
                                              if (t <= turnStart) return peak;
                                              if (t >= turnStart + turnSec) return -peak;
                                              return peak * (1.0 - 2.0 * (t - turnStart) / turnSec);
                                          });
            require(result.finite, (name + ": output finite").c_str());
            // The turn is a real acceleration, so the rate must change — the
            // question is whether it changes by more than the hand asked for.
            // The budget is what the hand itself sweeps through in one sample,
            // with headroom for the tracker's own settling. A snap shows as a
            // step far above this; the 6x-in-8ms case is already past what a
            // hand can do to a platter and is included as a stress bound.
            const double handStepPerSample = 2.0 * peak / turnSec / kSampleRate;
            require(result.maxRateStepX < 0.05 + 4.0 * handStepPerSample,
                    (name + ": rate crosses zero without a step").c_str());
            require(result.maxRateStepX < 0.032,
                    (name + ": tracker acceleration stays inside its physical bound").c_str());
            require(result.maxRateStepDeltaX < 0.0006,
                    (name + ": reversal acceleration has no single-sample edge").c_str());
            require(result.leadLimitedBlocks == 0,
                    (name + ": zero crossing never snaps the read head").c_str());
        }
    }

    cache.releaseTrack(highBandHandle);
    cache.releaseTrack(aliasHandle);
    cache.releaseTrack(handle);
    return g_failures == 0 ? 0 : 1;
}
