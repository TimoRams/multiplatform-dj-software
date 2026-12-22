#pragma once

#include <QByteArray>

#include <optional>

#include "link/brock/BrockLinkProtocol.h"

class DjEngine;

namespace brocklink {

// Reads the shareable beat state of a local deck (instance and slot are
// filled in by the manager).
std::optional<DeckState> sampleDeck(DjEngine* engine);

// Compact waveform of the loaded track for other computers: qCompress'ed "BWV2", points per
// second (u16), count (u32), then per point min and max (i16), rms, bass, mid, treble (bytes). Empty while the
// track has no (complete) waveform.
inline constexpr int kWaveformPointsPerSecond = 600;
QByteArray buildWaveformOverview(DjEngine* engine);

} // namespace brocklink
