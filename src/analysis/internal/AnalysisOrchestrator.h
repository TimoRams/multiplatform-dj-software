#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>
#include <QString>

#include <functional>

#include "analysis/internal/AnalysisWorkingData.h"
#include "analysis/internal/VocalActivity.h"

namespace analysis_internal {

struct AnalysisOrchestratorInput
{
    juce::AudioFormatReader& reader;
    analysis::AnalysisWorkingData* trackData = nullptr;
    juce::Thread& thread;
    int pointsPerSecond = 600;
    juce::int64 totalSamples = 0;
    double sampleRate = 0.0;
    double duration = 0.0;
    bool haveFullWaveform = false;
    std::function<bool()> backgroundWorkPaused;
    analysis::AnalysisOptions options;
    bool analyzeBeatGrid = true;
    bool analyzeKey = true;
    bool analyzePhrases = true;
    analysis::vocal::StemSource vocalStems;
    std::function<void(const analysis::vocal::Timeline&)> vocalDiagnostics;
};

bool runAnalysisOrchestrator(const AnalysisOrchestratorInput& input);

} // namespace analysis_internal
