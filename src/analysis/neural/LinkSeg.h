#pragma once

#include <QString>
#include <array>
#include <functional>
#include <span>
#include <vector>

namespace juce { class AudioFormatReader; }

namespace analysis::linkseg {

enum Label { Silence, Verse, Chorus, Intro, Outro, Instrumental, Bridge, Unknown };
inline constexpr int classCount = Unknown;
inline constexpr std::array classNames {"Silence", "Verse", "Chorus", "Intro", "Outro", "Instrumental", "Bridge", "Unknown"};

struct Section {
    double start = 0.0;
    double end = 0.0;
    Label label = Silence;
    float boundaryActivation = -1.f;
    int firstRow = 0;
    int endRow = 0;
    std::array<float, classCount> meanLogits {};
    std::array<float, classCount> meanSoftmax {};
    std::array<float, classCount> voteShare {};
};

struct Result {
    std::vector<Section> sections;
    QString error;
    // Row-major section pairs, fraction of cross-section beat links
    // voting for the same function in a different section (class 1).
    std::vector<float> repeatedRole;
};

inline constexpr int melSize = 64;
inline constexpr int windowSamples = 16382;
inline constexpr const char* modelId = "linkseg-7c-b15f9d9-native1";
inline constexpr std::size_t productionWindowLimit = 512;

std::vector<double> quantizeBeats(std::span<const double> beats, double duration,
                                  std::size_t maxWindows = productionWindowLimit);
void melWindow(std::span<const float, windowSamples> pcm,
               std::span<float, melSize * melSize> output);
std::vector<Section> decode(std::span<const float> bound, std::span<const float> label,
                            std::span<const double> beats, double duration);
std::vector<float> repeatedRoleLinks(std::span<const float> logits,
                                     std::span<const Section> sections, std::size_t beats);
Result analyze(juce::AudioFormatReader& reader, std::span<const double> beats, double duration,
               const std::function<bool()>& cooperate, const std::function<bool()>& cancelled,
               const std::function<void(bool, double)>& progress = {});
int smokeTest(int argc, char** argv);

} // namespace analysis::linkseg
