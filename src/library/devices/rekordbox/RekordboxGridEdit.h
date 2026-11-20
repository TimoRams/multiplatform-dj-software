#pragma once
#include "library/devices/rekordbox/RekordboxTypes.h"
#include <cmath>

namespace rekordbox {
struct StaticGridResult : ReadResult { QVector<Beat> beats; };

// BPM edits anchor the first imported beat and retain its bar phase. Unlike a
// pure nudge, the beat count changes so the new constant grid covers the track.
inline StaticGridResult retimeStaticGrid(const QVector<Beat>& source, int bpm100,
                                         double durationSec, qint64 deltaMs = 0)
{
    StaticGridResult result;
    if (source.size() < 2 || bpm100 < 2000 || bpm100 > 30000
        || !std::isfinite(durationSec) || durationSec <= 0 || durationSec > 4'000'000) {
        result.error = QStringLiteral("USB BPM must be between 20 and 300 on a supported static grid");
        return result;
    }
    const qint64 first = qRound64(source.front().positionSec * 1000) + deltaMs;
    const qint64 end = qRound64(durationSec * 1000);
    const double step = 6'000'000.0 / bpm100;
    if (first < 0 || first >= end) {
        result.error = QStringLiteral("Static grid anchor would be outside the USB track");
        return result;
    }
    const auto count = static_cast<qint64>(std::floor((end - first) / step)) + 1;
    if (count < 2 || count > 2'000'000) {
        result.error = QStringLiteral("Static USB grid has an unsupported beat count");
        return result;
    }
    result.beats.reserve(count);
    for (qint64 i = 0; i < count; ++i) {
        const double time = qRound64(first + i * step) / 1000.0;
        result.beats.append({time, bpm100 / 100.0, int((source.front().beatInBar - 1 + i) % 4) + 1});
    }
    result.ok = true;
    return result;
}
} // namespace rekordbox
