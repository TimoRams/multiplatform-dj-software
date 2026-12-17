#include "waveform/render/WaveformMotion.h"
#include "audio/AudioPresentationClock.h"
#include "waveform/render/WaveformRenderMath.h"

#include <cmath>
#include <iostream>

namespace {
bool require(bool condition, const char* message)
{
    if (!condition) std::cerr << "FAIL: " << message << '\n';
    return condition;
}
}

int main()
{
    bool ok = true;
    {
        for (const double hz : {60., 120., 144.}) {
            double rawVariance = 0, shownVariance = 0;
            for (double rate : {1., -1., 1.25}) {
                waveform_render::WaveformMotion motion;
                AudioPresentationPosition audio {0., 0., rate, 300.};
                double prevRaw = 100, prevShown = 100;
                for (int frame = 0; frame <= 360; ++frame) {
                    const double time = frame / hz;
                    // Independent scene sync and audio callback timing errors.
                    const double now = time + 0.0008 * std::sin(frame * 2.3);
                    audio.timestamp = now;
                    const double raw = 100 + rate * (now + 0.0015 * std::sin(frame * 1.9));
                    const double shown = motion.advance(raw, now, hz, audio);
                    if (frame) {
                        ok &= require((shown - prevShown) * rate > 0
                                      && std::abs(shown - raw) <= 0.0061 * std::abs(rate),
                                      "steady playback stays monotonic and follows the transport");
                        rawVariance += std::pow((raw - prevRaw) / rate - 1 / hz, 2);
                        shownVariance += std::pow((shown - prevShown) / rate - 1 / hz, 2);
                    }
                    prevRaw = raw;
                    prevShown = shown;
                }
                ++audio.seekGeneration;
                const double t = 361 / hz;
                const double seek = prevRaw + rate * (1 / hz + 0.003);
                ok &= require(motion.advance(seek, t, hz, audio) == seek,
                              "small seeks bypass motion filtering");
                ok &= require(motion.advance(seek, t + 1 / hz, hz, audio) == seek,
                              "stalled device cannot free-run");
                audio.rate = -rate;
                ok &= require(motion.advance(50, t + 2 / hz, hz, audio) == 50,
                              "direction changes reset motion");
                ok &= require(motion.advance(51, t + 1, hz, audio) == 51,
                              "resume after a long frame snaps to the transport");
            }
            const double ratio = std::sqrt(shownVariance / rawVariance);
            std::cout << "motion " << hz << " Hz relative RMS step error=" << ratio << '\n';
            ok &= require(ratio < 0.15, "suppress callback and refresh jitter");
        }
        // A busy renderer may present at half refresh or occasionally
        // miss a refresh. Preserve the elapsed intervals without injecting
        // render-thread wakeup jitter into the next scroll step.
        for (double hz : {60., 120., 144., 240.}) {
            waveform_render::WaveformMotion cadence;
            AudioPresentationPosition clock {0., 0., 1., 300.};
            double time = 0, previous = cadence.advance(20., 0., hz, clock);
            double squaredError = 0;
            for (int i = 1; i <= 360; ++i) {
                const double interval = (i % 3 == 0 ? 1. : 2.) / hz;
                time += interval;
                clock.timestamp = time + 0.00055 * std::sin(i * 2.3);
                const double shown = cadence.advance(20. + clock.timestamp,
                                                      clock.timestamp, hz, clock);
                squaredError += std::pow(shown - previous - interval, 2);
                previous = shown;
            }
            const double rmsMs = 1000 * std::sqrt(squaredError / 360);
            std::cout << "mixed cadence " << hz << " Hz RMS step error (ms)=" << rmsMs << '\n';
            ok &= require(rmsMs < 0.15, "stable movement across missed refreshes");
        }
        waveform_render::WaveformMotion motion;
        AudioPresentationPosition loop {0., 0., 1., 60., 5., 5.010};
        motion.advance(5.009, 0, 240, loop);
        ok &= require(motion.advance(5.003, 1. / 240, 240, loop) == 5.003,
                      "short loop wraps bypass smoothing");
        loop.rate = 0;
        ok &= require(motion.advance(5.004, 2. / 240, 240, loop) == 5.004,
                      "stop shows exact position");
    }
    for (const double speed : {0.5, 1.0, 1.5}) {
        for (const double direction : {-1.0, 1.0}) {
            AudioPresentationClock first, second, shifted;
            const double rateA = direction * speed;
            const double rateB = rateA * 0.5;
            double positionA = 100.0, positionB = 50.0;
            double time = 1000.0;
            for (int frame = 0; frame < 7200; ++frame) {
                const double dt = (frame % 5 == 0) ? 0.0091 : 1.0 / 120.0;
                time += dt;
                positionA += dt * rateA;
                positionB += dt * rateB;
                first.publish({positionA, time, rateA, 1000.0});
                second.publish({positionB, time, rateB, 1000.0});
                shifted.publish({positionB + 0.1, time, rateB, 1000.0});
                const double now = time + (frame % 7) * 0.0007;
                const double visualA = first.snapshot().positionAt(now, 0.025);
                const double visualB = second.snapshot().positionAt(now, 0.025);
                // 80 BPM at speed, 160 BPM at half that speed: identical
                // output BPM, with unrelated source-time coordinates.
                const double beatA = visualA * 80.0 / 60.0;
                const double beatB = visualB * 160.0 / 60.0;
                ok &= require(std::abs(beatA - beatB) < 1e-9,
                              "equal output BPM keeps aligned beats at identical phase");
                const double ppsA = waveform_render::timelinePixelsPerSecond(0.22, 1200.0, speed);
                const double ppsB = waveform_render::timelinePixelsPerSecond(0.22, 1200.0, speed * 0.5);
                ok &= require(std::abs(60.0 / 80.0 * ppsA - 60.0 / 160.0 * ppsB) < 1e-9,
                              "slower/faster tracks at equal BPM have identical pixel spacing");
                const double offsetB = shifted.snapshot().positionAt(now, 0.025);
                ok &= require(std::abs((offsetB - visualB) - 0.1) < 1e-12,
                              "manual phase offset is not pulled into alignment");
            }
        }
    }
    AudioPresentationPosition looping {0.1, 1.0, 1.0, 10.0, 0.5, 1.0};
    ok &= require(std::abs(looping.positionAt(1.01) - 0.11) < 1e-12,
                  "playback before loop-in is not prematurely wrapped");
    looping.seconds = 0.99;
    ok &= require(std::abs(looping.positionAt(1.02) - 0.51) < 1e-12,
                  "forward loop wrap is projected at the audio boundary");
    looping.seconds = 0.51;
    ok &= require(std::abs(looping.positionAt(1.0, 0.02) - 0.99) < 1e-12,
                  "audible latency projects back through a loop boundary");
    looping.rate = -1.0;
    ok &= require(std::abs(looping.positionAt(1.02) - 0.99) < 1e-12,
                  "reverse loop wrap follows the same audio timeline");
    AudioPresentationPosition paused {2.0, 1.0, 0.0, 10.0};
    ok &= require(paused.positionAt(100.0, 0.025) == 2.0,
                  "paused clock remains exactly stationary");
    AudioPresentationPosition stalled {2.0, 1.0, 1.0, 10.0};
    ok &= require(stalled.positionAt(100.0) == 2.05,
                  "missing callbacks cannot free-run indefinitely");
    return ok ? 0 : 1;
}
