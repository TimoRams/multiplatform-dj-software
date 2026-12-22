#include "BrockLinkEngineState.h"

#include <algorithm>
#include <cmath>

#include "TrackData.h"
#include "deck/DjEngine.h"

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
            state.downbeatBar = it->barNumber;
            break;
        }
    }
    return state;
}

QByteArray buildWaveformOverview(DjEngine* engine)
{
    TrackData* track = engine ? engine->getTrackData() : nullptr;
    const auto snapshot = engine && engine->hasTrack() && track ? track->getWaveformLineStoreSnapshot() : nullptr;
    if (!snapshot || !snapshot->chunks || snapshot->totalLineCount == 0 || snapshot->linesPerSecond == 0)
        return {};
    const std::uint32_t perPoint = std::max<std::uint32_t>(1, snapshot->linesPerSecond / kWaveformPointsPerSecond);
    const std::uint32_t points = (snapshot->totalLineCount + perPoint - 1) / perPoint;
    if (points == 0 || points > static_cast<std::uint32_t>(kWaveformPointsPerSecond) * 60 * 30) // 30 minutes
        return {};
    QByteArray body;
    body.reserve(static_cast<qsizetype>(points) * 8);
    const auto put16 = [&body](int v) {
        body.append(char(v & 0xFF)).append(char((v >> 8) & 0xFF));
    };
    std::uint32_t seen = 0;
    for (std::uint32_t p = 0; p < points; ++p) {
        int low = 0, high = 0;
        double rms = 0, bass = 0, mid = 0, treble = 0;
        std::uint32_t used = 0;
        const std::uint32_t end = std::min(snapshot->totalLineCount, (p + 1) * perPoint);
        for (std::uint32_t i = p * perPoint; i < end; ++i) {
            const auto chunk = snapshot->chunkAt(i / snapshot->chunkSize);
            if (!chunk || !chunk->lines || i < chunk->firstLineIndex || i - chunk->firstLineIndex >= chunk->lines->size())
                continue;
            const WaveformLine& line = (*chunk->lines)[i - chunk->firstLineIndex];
            if (!(line.flags & waveform_line_flags::kAvailable))
                continue;
            low = std::min(low, int(line.minimum));
            high = std::max(high, int(line.maximum));
            // Energies are combined as power, like the waveform itself does.
            rms += double(line.rms) * line.rms;
            bass += double(line.bass) * line.bass;
            mid += double(line.mid) * line.mid;
            treble += double(line.treble) * line.treble;
            ++used;
        }
        seen += used;
        const auto energy = [used](double power) {
            return used ? static_cast<char>(std::clamp(int(std::lround(std::sqrt(power / used))), 0, 255)) : char(0);
        };
        put16(low);
        put16(high);
        body.append(energy(rms));
        body.append(energy(bass));
        body.append(energy(mid));
        body.append(energy(treble));
    }
    if (seen < snapshot->totalLineCount / 2)
        return {}; // still being analysed
    QByteArray out("BWV2");
    const quint16 pps = kWaveformPointsPerSecond;
    out.append(char(pps & 0xFF)).append(char(pps >> 8));
    for (int shift = 0; shift < 32; shift += 8)
        out.append(char((points >> shift) & 0xFF));
    out.append(body);
    return qCompress(out, 3);
}

} // namespace brocklink
