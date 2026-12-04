#pragma once

#include "analysis/AnalysisOptions.h"

#include <QString>
#include <QVariantMap>
#include <functional>
#include <vector>

namespace juce { class AudioFormatReader; }

namespace analysis::beat_this {

struct Window {
    int start;
    int frames;
};

struct Prediction {
    std::vector<float> beatLogits;
    std::vector<float> downbeatLogits;
    int windows = 0;
    qint64 resampledSamples = 0;
    double frontendSeconds = 0.0;
    double inferenceSeconds = 0.0;
    QString error;
};

struct Peaks {
    std::vector<double> beats;
    std::vector<double> downbeats;
};

inline constexpr int melBands = 128;
inline constexpr int framesPerSecond = 50;
inline constexpr int windowFrames = 1500;
inline constexpr int borderFrames = 6;

QString modelPath(BeatEngine engine);
QString installedFullPath();
bool available();
bool fullInstalled();
const char* fullUrl();
const char* fullHash();
inline constexpr qint64 fullBytes = 83162700;

std::vector<Window> windows(int frames);
Peaks decode(const Prediction& prediction);
std::vector<float> extractFeatures(juce::AudioFormatReader& reader, int firstFrame, int count);
enum class WindowStage { Features, Waiting, Model, Inference };
using WindowStatus = std::function<void(WindowStage, int current, int total)>;

Prediction analyze(juce::AudioFormatReader& reader, BeatEngine engine,
                   const std::function<bool()>& cooperate,
                   const std::function<void(double)>& progress = {},
                   const std::function<bool()>& cancelled = {}, const WindowStatus& status = {});
QString runtimeVersion();
QVariantMap lastDiagnostics();
void publishDiagnostics(QVariantMap diagnostics);
int runTool(int argc, char** argv);

} // namespace analysis::beat_this
