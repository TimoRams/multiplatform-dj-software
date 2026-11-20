#pragma once

#include "library/devices/rekordbox/RekordboxTypes.h"
#include <functional>

namespace rekordbox {

// Changes cue tags and supported constant-tempo beat grids.
// BPM changes also update matching library BPM fields in the same transaction.
// Audio, waveform tags and unrelated metadata are never edited.
class AnalysisWriter final
{
public:
    struct Result : ReadResult {
        QByteArray revision;
    };

    [[nodiscard]] static QByteArray revision(const QString& mountPath, const Track& track);
    [[nodiscard]] static bool hasPendingTransaction(const QString& mountPath);
    [[nodiscard]] static bool isStaticGrid(const QVector<Beat>& beats);
    [[nodiscard]] Result write(const QString& mountPath, const Track& track,
                               const QByteArray& expectedRevision, const Analysis& desired,
                               qint64 gridDeltaMs, const std::function<bool()>& authorized, int bpm100 = 0) const;
    // Explicit, authorized recovery only. Readers never repair a USB as a side effect.
    [[nodiscard]] ReadResult recover(const QString& mountPath,
                                     const std::function<bool()>& authorized) const;
};

} // namespace rekordbox
