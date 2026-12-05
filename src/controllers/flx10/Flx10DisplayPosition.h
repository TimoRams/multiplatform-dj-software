#pragma once

#include "audio/AudioPresentationClock.h"
#include "controllers/flx10/Flx10Protocol.h"

namespace flx10 {

inline double displayPosition(const AudioPresentationPosition& presentation,
                              std::uint64_t trackGeneration, double fallbackPosition,
                              double duration, double latency, double now,
                              bool playing, bool scratching, bool reverse,
                              bool fastSearch) noexcept
{
    if (playing && !scratching && !fastSearch && trackGeneration != 0
        && presentation.trackGeneration == trackGeneration) {
        return presentation.positionAt(now, latency);
    }
    return flx10_protocol::compensatedDisplayPosition(
        fallbackPosition, duration, latency, playing, scratching || fastSearch, reverse);
}

} // namespace flx10
