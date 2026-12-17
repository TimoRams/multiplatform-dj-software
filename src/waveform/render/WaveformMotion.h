#pragma once

#include "audio/AudioPresentationClock.h"

namespace waveform_render {

// Render-thread state. Follow the audio rate between refreshes and correct
// phase gradually instead of copying callback and scene-sync jitter into x.
class WaveformMotion {
public:
    double advance(double raw, double now, double refreshHz,
                   const AudioPresentationPosition& audio) noexcept
    {
        const double dt = now - lastTime;
        const double rate = audio.rate;
        const bool continuous = dt > 0 && dt < 0.075 && rate != 0
            && rate * previous.rate > 0 && previous.trackGeneration == audio.trackGeneration
            && previous.seekGeneration == audio.seekGeneration
            && audio.loopStart == previous.loopStart && audio.loopEnd == previous.loopEnd
            && raw > 0 && raw < audio.length
            && !(raw == lastRaw && audio.timestamp == previous.timestamp);
        double next = raw;
        if (continuous) {
            // A frame can span multiple refreshes, e.g. 60 fps on a 120 Hz
            // panel. Account for the whole interval while rejecting wakeup
            // jitter. Keep measured time for irregular or unknown cadences.
            double step = dt;
            if (refreshHz >= 24 && refreshHz <= 500) {
                const double intervals = dt * refreshHz;
                const double nearest = std::round(intervals);
                if (nearest >= 1 && std::abs(intervals - nearest) < 0.35)
                    step = nearest / refreshHz;
            }
            const double prediction = displayed + rate * step;
            const double error = raw - prediction;
            const double direction = rate > 0 ? 1.0 : -1.0;
            const bool wrapped = audio.loopEnd > audio.loopStart
                && (raw - lastRaw) * direction < -(audio.loopEnd - audio.loopStart) * 0.5;
            if (!wrapped && std::abs(error) <= 0.012 * std::abs(rate)) {
                const double correction = error * step / (0.100 + step);
                next = prediction + correction;
                // Keep the display close to the transport even under sustained drift.
                const double bound = 0.006 * std::abs(rate);
                next = std::clamp(next, raw - bound, raw + bound);
                next = direction > 0 ? std::max(displayed, next) : std::min(displayed, next);
                const double lo = audio.loopEnd > audio.loopStart && raw >= audio.loopStart
                    ? audio.loopStart : 0.0;
                const double hi = audio.loopEnd > audio.loopStart && raw < audio.loopEnd
                    ? audio.loopEnd : audio.length;
                next = std::clamp(next, lo, hi);
            }
        }
        lastTime = now;
        lastRaw = raw;
        previous = audio;
        displayed = next;
        return next;
    }

private:
    AudioPresentationPosition previous;
    double lastTime = 0;
    double lastRaw = 0;
    double displayed = 0;
};

} // namespace waveform_render
