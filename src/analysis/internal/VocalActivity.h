#pragma once

#include <filesystem>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace brockdj::stems { class StemTrackData; }

namespace analysis::vocal {

enum class State { Unknown, Instrumental, Sparse, Continuous };

struct StemSource {
    std::filesystem::path file;
    std::filesystem::path cacheDirectory;
    std::function<std::shared_ptr<const brockdj::stems::StemTrackData>()> live;
};

struct Frame {
    double start = 0;
    double end = 0;
    float vocalShare = 0;
    float vocalEnergy = 0;
    float accompanimentEnergy = 0;
    bool available = false;
    bool active = false;
    bool leakage = false;
};

struct Summary {
    State state = State::Unknown;
    double observedCoverage = 0;
    double activeSeconds = 0;
    double vocalCoverage = 0;
    double longestRunSeconds = 0;
    double longestUninterruptedSeconds = 0;
    double meanActiveShare = 0;
    double leakageCoverage = 0;
};

struct Timeline {
    std::vector<Frame> frames;
    const char* source = "unavailable";
    bool completePcm = false;
    [[nodiscard]] Summary summarize(double start, double end) const;
};

// Exposed for deterministic tests and for consumers aggregating arbitrary
// source-timeline intervals, including beats, bars and structural sections.
void classifyFrames(std::vector<Frame>& frames);
Timeline readTimeline(const StemSource& source, double rate, std::int64_t samples,
                      const std::function<bool()>& cooperate,
                      const std::function<void(std::span<const std::int16_t>)>& pcm = {});
const char* stateName(State state);

} // namespace analysis::vocal
