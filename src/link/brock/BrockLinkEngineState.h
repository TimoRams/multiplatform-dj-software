#pragma once

#include <optional>

#include "link/brock/BrockLinkProtocol.h"

class DjEngine;

namespace brocklink {

// Reads the shareable beat state of a local deck (instance and slot are
// filled in by the manager).
std::optional<DeckState> sampleDeck(DjEngine* engine);

} // namespace brocklink
