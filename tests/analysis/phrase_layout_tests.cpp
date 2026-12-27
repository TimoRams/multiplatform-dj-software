#include "analysis/PhraseLayout.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace brockdj::structure;

namespace {

int failures = 0;

void expect(const char* name, bool ok)
{
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", name);
        ++failures;
    }
}

std::string names(const std::vector<LayoutPart>& parts)
{
    std::string s;
    for (const auto& p : parts) {
        if (!s.empty()) s += ' ';
        s += p.label;
    }
    return s;
}

std::vector<double> gridOf(double barSec, double duration)
{
    std::vector<double> downbeats;
    for (double t = 0; t < duration; t += barSec) downbeats.push_back(t);
    return downbeats;
}

struct Row { double start, end; const char* model; float activation; double rms, low; bool vocal; };

LayoutSection section(const Row& r)
{
    LayoutSection s;
    s.start = r.start; s.end = r.end; s.label = r.model; s.modelLabel = r.model;
    s.activation = r.activation; s.rms = r.rms; s.low = r.low; s.vocal = r.vocal;
    s.hasEnergy = std::string(r.model) != "Silence";
    if (!s.hasEnergy) s.label = "Silence";
    return s;
}

bool onBars(double t, double barSec, double multiple)
{
    const double units = t / (barSec * multiple);
    return std::abs(units - std::round(units)) < 1e-6;
}

} // namespace

int main()
{
    // "REHAB (Extended Mix)", 160 BPM: LinkSeg returned 26 sections for it.
    const Row rehab[] = {
        {0.00, 6.37, "Intro", -1.00f, 0.5281, 0.4690, false},
        {6.37, 23.62, "Intro", 0.00f, 0.4905, 0.4164, false},
        {23.62, 36.37, "Intro", 0.16f, 0.5253, 0.4298, false},
        {36.37, 47.62, "Intro", 0.17f, 0.4031, 0.2700, false},
        {47.62, 71.62, "Verse", 0.99f, 0.2364, 0.2056, false},
        {71.62, 84.37, "Verse", 0.98f, 0.2946, 0.1887, false},
        {84.37, 95.62, "Verse", 0.01f, 0.2673, 0.1045, false},
        {95.62, 108.37, "Verse", 0.85f, 0.6403, 0.6134, false},
        {108.37, 120.37, "Chorus", 0.04f, 0.6198, 0.5776, false},
        {120.37, 132.37, "Chorus", 0.26f, 0.6942, 0.6330, false},
        {132.37, 143.62, "Chorus", 0.01f, 0.6969, 0.6329, false},
        {143.62, 156.37, "Verse", 0.99f, 0.2675, 0.2253, false},
        {156.37, 167.62, "Verse", 0.01f, 0.3275, 0.2545, false},
        {167.62, 179.62, "Verse", 0.02f, 0.3359, 0.2479, false},
        {179.62, 191.62, "Verse", 0.48f, 0.2762, 0.1330, false},
        {191.62, 203.62, "Verse", 0.94f, 0.6444, 0.6192, false},
        {203.62, 216.37, "Chorus", 0.02f, 0.6343, 0.5942, false},
        {216.37, 227.62, "Chorus", 0.81f, 0.6871, 0.6351, false},
        {227.62, 240.37, "Chorus", 0.12f, 0.6473, 0.5909, false},
        {240.37, 252.37, "Chorus", 0.72f, 0.6737, 0.6288, false},
        {252.37, 264.37, "Chorus", 0.02f, 0.6565, 0.5964, false},
        {264.37, 287.62, "Outro", 0.97f, 0.6379, 0.6167, false},
        {287.62, 311.62, "Outro", 0.08f, 0.5027, 0.4262, false},
        {311.62, 323.62, "Outro", 0.08f, 0.5061, 0.4447, false},
        {323.62, 335.62, "Outro", 0.00f, 0.4645, 0.4027, false},
        {335.62, 338.60, "Silence", 0.45f, 0.0124, 0.0001, false},
    };
    constexpr double bar = 1.5;
    {
        std::vector<LayoutSection> input;
        for (const auto& r : rehab) input.push_back(section(r));
        const auto parts = layoutPhrases(input, gridOf(bar, 338.6), 338.6);
        std::fprintf(stderr, "rehab: %zu parts: %s\n", parts.size(), names(parts).c_str());
        for (const auto& p : parts)
            std::fprintf(stderr, "  %-9s %7.2f-%7.2f bars=%.1f\n", p.label.c_str(), p.start, p.end, (p.end - p.start) / bar);
        expect("rehab has few parts", parts.size() >= 5 && parts.size() <= 10);
        // A bass-less riser right before a drop may count as a build, but only a short one.
        std::string withoutBuilds;
        bool buildsShort = true;
        for (const auto& p : parts) {
            if (p.label == "Build") { buildsShort = buildsShort && (p.end - p.start) <= 16 * bar; continue; }
            if (!withoutBuilds.empty()) withoutBuilds += ' ';
            withoutBuilds += p.label;
        }
        expect("rehab names", withoutBuilds == "Intro Breakdown Drop Breakdown Drop Outro Silence" && buildsShort);
        bool grid = true;
        for (std::size_t i = 1; i + 1 < parts.size(); ++i) grid = grid && onBars(parts[i].start, bar, 8);
        expect("rehab boundaries sit on 8-bar points", grid);
        expect("rehab covers the track", parts.front().start == 0.0 && std::abs(parts.back().end - 338.6) < 1e-6);
        bool contiguous = true;
        for (std::size_t i = 1; i < parts.size(); ++i) contiguous = contiguous && parts[i].start == parts[i - 1].end;
        expect("rehab parts are contiguous", contiguous);
        // The merged boundaries stay available as phrase starts.
        std::size_t inner = 0;
        for (const auto& p : parts) inner += p.innerStarts.size();
        expect("merged boundaries become phrase starts", inner >= 8);
    }

    // A boundary two beats off the grid snaps; a weak one goes to the 8-bar point.
    {
        const auto downbeats = gridOf(bar, 400);
        expect("strong boundary snaps to 4 bars", std::abs(snapBoundary(47.62, 0.99f, downbeats, bar) - 48.0) < 1e-6);
        expect("weak boundary snaps to 8 bars", std::abs(snapBoundary(23.62, 0.1f, downbeats, bar) - 24.0) < 1e-6);
        expect("far from any phrase: nearest bar", std::abs(snapBoundary(19.6, 0.1f, downbeats, bar) - 19.5) < 1e-6);
        expect("no grid: unchanged", snapBoundary(23.62, 0.9f, {}, bar) == 23.62);
    }

    // Without energy data labels are kept, equal neighbours merge.
    {
        std::vector<LayoutSection> input;
        const char* labels[] = {"Intro", "Drop", "Drop", "Breakdown", "Drop", "Outro"};
        for (int i = 0; i < 6; ++i) {
            LayoutSection s; s.start = i * 24.0; s.end = (i + 1) * 24.0; s.label = labels[i];
            input.push_back(s);
        }
        const auto parts = layoutPhrases(input, gridOf(bar, 144), 144);
        expect("labels are kept without energy", names(parts) == "Intro Drop Breakdown Drop Outro");
        expect("merged drop keeps its inner boundary", parts[1].innerStarts.size() == 1 && parts[1].innerStarts[0] == 48.0);
    }

    // Short parts are absorbed; a short build stays.
    {
        std::vector<LayoutSection> input;
        const Row rows[] = {
            {0, 48, "Intro", -1, 0.4, 0.3, false},
            {48, 54, "Verse", 0.9f, 0.2, 0.1, false},   // 4 bars of quiet in the middle of a drop
            {54, 96, "Chorus", 0.1f, 0.7, 0.6, false},
        };
        for (const auto& r : rows) input.push_back(section(r));
        const auto parts = layoutPhrases(input, gridOf(bar, 96), 96);
        expect("short part is absorbed", parts.size() <= 2);

        std::vector<LayoutSection> withBuild;
        const Row buildRows[] = {
            {0, 48, "Intro", -1, 0.4, 0.3, false},
            {48, 96, "Verse", 0.9f, 0.2, 0.1, false},
            {96, 102, "Verse", 0.9f, 0.4, 0.3, false},   // 4-bar riser before the drop
            {102, 168, "Chorus", 0.9f, 0.7, 0.6, false},
            {168, 192, "Outro", 0.9f, 0.4, 0.3, false},
        };
        for (const auto& r : buildRows) withBuild.push_back(section(r));
        const auto built = layoutPhrases(withBuild, gridOf(bar, 192), 192);
        expect("short build stays", names(built).find("Build") != std::string::npos);
    }

    // Vocals turn a quiet part into a verse, a loud chorus-labelled part into a chorus.
    {
        std::vector<LayoutSection> input;
        const Row rows[] = {
            {0, 48, "Intro", -1, 0.4, 0.3, false},
            {48, 96, "Verse", 0.9f, 0.2, 0.1, true},
            {96, 144, "Chorus", 0.9f, 0.7, 0.6, true},
            {144, 192, "Verse", 0.9f, 0.2, 0.1, true},
            {192, 240, "Chorus", 0.9f, 0.7, 0.6, true},
            {240, 288, "Outro", 0.9f, 0.4, 0.3, false},
        };
        for (const auto& r : rows) input.push_back(section(r));
        const auto parts = layoutPhrases(input, gridOf(bar, 288), 288);
        expect("vocal tracks use verse and chorus", names(parts) == "Intro Verse Chorus Verse Chorus Outro");
    }

    // No contrast at all: no stream of drops.
    {
        std::vector<LayoutSection> input;
        for (int i = 0; i < 8; ++i) {
            LayoutSection s; s.start = i * 24.0; s.end = (i + 1) * 24.0; s.label = "Verse"; s.modelLabel = "Verse";
            s.hasEnergy = true; s.rms = 0.5; s.low = 0.5; s.activation = 0.1f;
            input.push_back(s);
        }
        const auto parts = layoutPhrases(input, gridOf(bar, 192), 192);
        expect("flat track stays one part", parts.size() == 1);
    }

    // Degenerate input.
    expect("empty", layoutPhrases({}, {}, 100).empty());

    if (failures == 0) std::puts("phrase_layout: all checks passed");
    return failures == 0 ? 0 : 1;
}
