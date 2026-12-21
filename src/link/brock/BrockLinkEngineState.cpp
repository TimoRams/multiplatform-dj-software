#include "BrockLinkEngineState.h"

#include <algorithm>

#include "TrackData.h"
#include "deck/DjEngine.h"
#include "deck/PhraseCounter.h"

namespace brocklink {

std::optional<DeckState> sampleDeck(DjEngine* engine)
{
    if (!engine)
        return std::nullopt;
    DeckState state;
    state.hasTrack = engine->hasTrack();
    state.playing = engine->isPlaying();
    // What sync itself sees (audible position, not the smoothed display one).
    const auto sync = engine->sampleSyncInput();
    state.positionSec = sync.audiblePositionSeconds;
    state.tempoRatio = engine->getTempoRatio();
    state.effectiveBpm = sync.effectiveBpm;
    state.beatPhase = sync.beatPhase;
    state.barPosition = sync.barPosition;
    state.keylockLatencySec = sync.keylockLatencySeconds;
    // The sender's own beat strip is drawn from its display position. Sending the
    // difference lets every computer draw remote decks the way the sender sees them,
    // so equal audible timing also looks equal on every screen.
    state.visualLeadSec = std::clamp(engine->getVisualPosition() - sync.audiblePositionSeconds, -0.5, 0.5);
    state.title = engine->trackTitle();
    TrackData* track = engine->getTrackData();
    if (!track || !state.hasTrack)
        return state;
    state.trackBpm = sync.trackBpm > 0.0 ? sync.trackBpm : track->getBpm();
    const double sampleRate = track->getSampleRate();
    state.downbeatSec = sampleRate > 0
        ? static_cast<double>(track->getFirstBeatSample()) / sampleRate : 0.0;
    // Nearest downbeat at or before the playhead keeps the regular grid the
    // peer extrapolates accurate around the playhead.
    const auto snapshot = track->getBeatGridSnapshot();
    const auto& grid = *snapshot;
    auto it = std::upper_bound(grid.cbegin(), grid.cend(), state.positionSec,
        [](double second, const TrackData::BeatMarker& m) { return second < m.positionSec; });
    while (it != grid.cbegin()) {
        --it;
        if (it->isDownbeat || it->beatInBar == 1) {
            state.downbeatSec = it->positionSec;
            state.downbeatBar = brockdj::phrase::displayBar(it->barNumber);
            break;
        }
    }
    return state;
}

} // namespace brocklink
