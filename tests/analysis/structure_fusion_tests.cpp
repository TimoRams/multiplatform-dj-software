#include "analysis/internal/StructureFusion.h"
#include "analysis/SongParts.h"
#include "stems/StemTrackData.h"

#include <cmath>
#include <iostream>

namespace {
using namespace analysis;
using namespace analysis::linkseg;

int failures = 0;
void expect(bool condition, const char* message)
{
    if (condition) return;
    ++failures;
    std::cerr << "FAIL: " << message << '\n';
}

vocal::Timeline envelope(int variant)
{
    vocal::Timeline result;
    for (int i = 0; i < 160; ++i) {
        const double t = i * .05;
        const float music = .025f + .022f * static_cast<float>((i % 7) / 6.0);
        float voice = 0;
        bool available = true;
        switch (variant) {
        case 0: voice = i % 23 < 20 ? .009f + .003f * (i % 3) : 0; break; // vocal chorus
        case 1: voice = i % 9 < 7 ? .005f + .002f * (i % 5) : 0; break; // rap
        case 2: break; // instrumental break
        case 3: voice = i % 10 == 0 ? .045f : 0; break; // periodic chops
        case 4: voice = i > 18 && i < 35 ? .0012f : 0; break; // brief backing vocals
        case 5: voice = .07f * music; break; // model leakage proportional to accompaniment
        case 6: available = i < 91; voice = .012f; break; // unready stem blocks
        case 7: voice = i == 16 || i == 65 ? .008f : 0; break; // scattered artifacts
        case 8: voice = i % 5 < 3 ? .045f : 0; break; // dense short chops
        }
        result.frames.push_back({t, t + .05, voice / (music + voice), voice, music, available});
    }
    vocal::classifyFrames(result.frames);
    return result;
}

Result model(Label alternative, float alternativeScore, float alternativeVotes)
{
    Section section;
    section.end = 8.0;
    section.label = Instrumental;
    section.endRow = 16;
    section.voteShare[Instrumental] = .52f;
    section.voteShare[alternative] = alternativeVotes;
    section.meanSoftmax.fill((.5f - alternativeScore) / (classCount - 2));
    section.meanSoftmax[Instrumental] = .5f;
    section.meanSoftmax[alternative] = alternativeScore;
    return {{section}, {}, {0.f}};
}

QString evaluate(const Result& result, int signal)
{
    return fuseStructure(result, {}, {}, envelope(signal)).front().label;
}

void checkLiveTimeline()
{
    using namespace brockdj::stems;
    constexpr int rate = 22050;
    constexpr int length = rate * 8;
    auto stem = std::make_shared<StemTrackData>(1, rate, length);
    auto& rms = stem->rawEnvelopeForLoad();
    for (std::size_t bin = 0; bin < rms.size() / kStemCount; ++bin) {
        rms[bin * kStemCount + static_cast<int>(Stem::Vocals)] = bin * kEnvelopeBinSamples < 4 * rate ? 0 : 2100;
        rms[bin * kStemCount + static_cast<int>(Stem::Melody)] = 5000;
    }
    stem->markAllEnvelopeFinal();
    stem->markAllFinal();
    vocal::StemSource source;
    source.live = [stem] { return stem; };
    std::size_t received = 0;
    const auto timeline = vocal::readTimeline(source, rate, length, [] { return true; },
        [&](auto samples) { received += samples.size(); });
    expect(timeline.completePcm && received == stem->rawSamples().size(), "all live PCM reached the consumer");
    expect(!vocal::readTimeline(source, rate, length, [] { return false; }, [](auto) {}).completePcm,
           "cancelled live PCM must be discarded");
    std::vector<BeatMarker> grid;
    for (int i = 0; i <= 16; ++i) {
        BeatMarker beat;
        beat.positionSec = i * .5;
        beat.isDownbeat = i%4 == 0;
        beat.beatInBar = i%4+1;
        grid.push_back(beat);
    }
    TrackSegment part;
    part.label = "Chorus";
    part.endTime = 8;
    addVocalPhrases(part, grid, timeline);
    expect(part.phraseStarts == QVector<double>{4.} && part.label == "Chorus",
           "isolated vocal entry marks an interior phrase while preserving function");
    part.phraseStarts = {3.8};
    addVocalPhrases(part, grid, timeline);
    expect(part.phraseStarts == QVector<double>{3.8}, "preserve a nearby off-grid phrase");
    part.phraseStarts.clear();
    auto chopped = timeline;
    for (std::size_t i = 0; i < chopped.frames.size(); ++i)
        chopped.frames[i].active = i%6 == 0 && chopped.frames[i].start >= 4;
    addVocalPhrases(part, grid, chopped);
    expect(part.phraseStarts.empty(), "vocal chops should not cut phrases");
    grid[8].isDownbeat = false;
    addVocalPhrases(part, grid, timeline);
    expect(part.phraseStarts.empty(), "unsupported bar phase cannot create a vocal phrase");
    expect(timeline.summarize(0, 3.9).state == vocal::State::Instrumental,
           "vocal stem stays aligned before the entry");
    const auto beat = timeline.summarize(4.5, 5);
    const auto bar = timeline.summarize(4, 6);
    expect(beat.vocalCoverage > .95 && bar.activeSeconds > 1.95
               && timeline.summarize(4, 8).state == vocal::State::Continuous,
           "beat, bar and section aggregation shares the audio timeline");
    expect(vocal::readTimeline(source, rate * 2, length, [] { return true; }).frames.empty(),
           "mismatched audio metadata cannot produce vocal activity");
}

} // namespace

int main()
{
    using enum vocal::State;
    const auto chorus = model(Chorus, .36f, .43f);
    expect(envelope(0).summarize(0, 8).state == Continuous, "sustained singing");
    expect(evaluate(chorus, 0) == QLatin1String("Chorus"), "strong chorus candidate with sustained singing");
    expect(evaluate(model(Verse, .36f, .42f), 1) == QLatin1String("Verse"), "rhythmic rap voice");
    expect(evaluate(chorus, 2) == QLatin1String("Instrumental"), "instrumental break");
    expect(evaluate(chorus, 3) == QLatin1String("Instrumental"), "brief periodic vocal chops");
    expect(evaluate(chorus, 8) == QLatin1String("Instrumental"), "dense chops without a sustained vocal");
    expect(envelope(4).summarize(0, 8).state == Sparse
               && evaluate(chorus, 4) == QLatin1String("Instrumental"), "brief backing vocals");
    expect(envelope(5).summarize(0, 8).leakageCoverage > .95
               && evaluate(chorus, 5) == QLatin1String("Instrumental"), "proportional accompaniment leakage");
    expect(envelope(6).summarize(0, 8).state == vocal::State::Unknown
               && evaluate(chorus, 6) == QLatin1String("Instrumental"), "unready stem intervals are explicit");
    expect(evaluate(chorus, 7) == QLatin1String("Instrumental"), "isolated separation artifacts");
    expect(evaluate(model(Bridge, .08f, .06f), 0) == QLatin1String("Unknown"),
           "vocal correlation cannot invent a musical function");
    const auto ambiguous = fuseStructure(model(Bridge, .08f, .06f), {}, {}, envelope(0));
    const auto loaded = toSongParts(ambiguous);
    expect(loaded.front().label == QLatin1String("Unknown")
               && loaded.front().structureEvidence == ambiguous.front().structureEvidence,
           "loading an explicitly ambiguous section preserves its label and evidence");
    const TrackSegment drop {QStringLiteral("Drop"), 0, 8};
    const auto fused = fuseStructure(chorus, {}, std::span(&drop, 1), envelope(0)).front();
    expect(fused.label == QLatin1String("Chorus")
               && fused.structureEvidence.value(QStringLiteral("arrangementFunction")).toString() == QLatin1String("Drop"),
           "drop arrangement coexists with a vocal chorus");
    auto instrumentalChorus = chorus;
    instrumentalChorus.sections.front().label = Chorus;
    expect(evaluate(instrumentalChorus, 2) == QLatin1String("Chorus"),
           "an instrumental chorus retains its semantic role");

    auto repeated = model(Chorus, .23f, .28f);
    repeated.sections.front().end = 4;
    auto peer = repeated.sections.front();
    peer.start = 4;
    peer.end = 8;
    peer.label = Chorus;
    peer.voteShare[Chorus] = .8f;
    repeated.sections.push_back(peer);
    repeated.repeatedRole = {0, .9f, .9f, 0};
    AnalysisFeatures texture;
    for (double t : {1.0, 5.0}) {
        auto& frame = texture.harmony.emplace_back();
        frame.timeSec = t;
        frame.pitchClasses[4] = 1.f;
    }
    expect(fuseStructure(repeated, texture, {}, envelope(0)).front().label == QLatin1String("Chorus"),
           "a similar repeated section supports a borderline alternative");
    texture.harmony.back().pitchClasses = {};
    texture.harmony.back().pitchClasses[6] = 1.f;
    expect(fuseStructure(repeated, texture, {}, envelope(0)).front().label == QLatin1String("Unknown"),
           "pairwise logits alone cannot establish repetition");
    checkLiveTimeline();
    return failures == 0 ? 0 : 1;
}
