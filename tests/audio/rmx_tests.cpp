#include "audio/rmx/RmxProcessor.h"

#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

using namespace brockdj::rmx;

namespace {
int g_failures = 0;
void require(bool ok, const char* what) { if (!ok) { std::printf("FAIL: %s\n", what); ++g_failures; } }

constexpr double kRate = 48000;
constexpr int kBlock = 256;

struct Run { std::vector<float> l, r; };

// Renders `seconds` of audio through a fresh processor. `source(i)` gives the input, `control(block, processor, state)`
// may change the state or trigger hits between blocks.
Run render(double seconds, const std::function<float(long)>& source, RmxState state,
           const std::function<void(int, RmxProcessor&, RmxState&)>& control = {}, double bpm = 120)
{
    RmxProcessor p;
    p.prepare(kRate, kBlock);
    p.setClock(bpm, 0);
    p.setState(state);
    Run out;
    std::vector<float> l(kBlock), r(kBlock);
    long index = 0;
    const int blocks = static_cast<int>(seconds * kRate / kBlock);
    for (int b = 0; b < blocks; ++b) {
        if (control) { control(b, p, state); p.setState(state); }
        for (int i = 0; i < kBlock; ++i, ++index) l[static_cast<std::size_t>(i)] = r[static_cast<std::size_t>(i)] = source(index);
        p.process(l.data(), r.data(), kBlock);
        out.l.insert(out.l.end(), l.begin(), l.end());
        out.r.insert(out.r.end(), r.begin(), r.end());
    }
    return out;
}
float sine(long i, double hz, float amp = 0.5f) { return amp * static_cast<float>(std::sin(2.0 * 3.14159265358979 * hz * static_cast<double>(i) / kRate)); }
float rms(const std::vector<float>& v, std::size_t from, std::size_t to)
{
    double sum = 0; to = std::min(to, v.size());
    for (std::size_t i = from; i < to; ++i) sum += static_cast<double>(v[i]) * v[i];
    return to > from ? static_cast<float>(std::sqrt(sum / static_cast<double>(to - from))) : 0.0f;
}
float peak(const std::vector<float>& v, std::size_t from, std::size_t to)
{
    float p = 0; to = std::min(to, v.size());
    for (std::size_t i = from; i < to; ++i) p = std::max(p, std::abs(v[i]));
    return p;
}
std::size_t at(double seconds) { return static_cast<std::size_t>(seconds * kRate); }

// Strikes counted over 4 beats (2 s at 120 BPM). touch: finger down from the start; the finger leaves after `lift` seconds.
unsigned repeatsOver4Beats(float position, bool hold, double lift, bool touchAtAll = true, bool holdLate = false, PadSource pad = PadSource::Kick)
{
    RmxProcessor p;
    p.prepare(kRate, kBlock);
    p.setClock(120, 0);
    RmxState s; s.pad = pad; s.quantize = true; s.padPosition = position; s.padHold = hold && !holdLate;
    std::vector<float> l(kBlock), r(kBlock);
    const int blocks = static_cast<int>(2.0 * kRate / kBlock);
    for (int b = 0; b < blocks; ++b) {
        const double t = b * kBlock / kRate;
        s.padTouched = touchAtAll && t < lift;
        if (holdLate && t >= 0.1) s.padHold = true;
        p.setState(s);
        std::fill(l.begin(), l.end(), 0.0f); std::fill(r.begin(), r.end(), 0.0f);
        p.process(l.data(), r.data(), kBlock);
    }
    return p.repeatHits();
}
} // namespace

int main()
{
    const auto tone = [](long i) { return sine(i, 440.0); };

    // Rule 3 and the state helpers
    {
        RmxState s;
        pressScene(s, SceneFx::Echo); require(s.scene == SceneFx::Echo, "a scene button switches the effect on");
        pressScene(s, SceneFx::Echo); require(s.scene == SceneFx::None, "the same scene button again switches it off");
        pressScene(s, SceneFx::Echo); pressScene(s, SceneFx::Noise); require(s.scene == SceneFx::Noise, "another button changes the effect");
        s.isolate = IsolateFx::TransRoll; s.padHold = true; s.padTouched = true; s.low = -0.7f;
        onLeverReturned(s);
        require(s.scene == SceneFx::None && s.isolate == IsolateFx::None && !s.padHold && !s.padTouched,
                "the returning release lever switches scene, isolate and x-pad off");
        require(s.low == -0.7f, "the knobs keep their place when the lever returns");
        require(leverStage(0.1f) == 0 && leverStage(0.5f) == 1 && leverStage(0.9f) == 2, "the lever has three stages");
    }

    // All off: output = input
    {
        const auto run = render(0.5, tone, {});
        bool same = true;
        for (std::size_t i = 0; i < run.l.size(); ++i) if (std::abs(run.l[i] - tone(static_cast<long>(i))) > 1e-6f) same = false;
        require(same, "with everything off the output is the input");
    }

    // Every scene effect with its main knob at the left is inaudible; with the knob up it changes the sound
    for (int fx = 1; fx < static_cast<int>(SceneFx::Count); ++fx) {
        RmxState s; s.scene = static_cast<SceneFx>(fx); s.sceneAmount = 0.0f;
        const auto off = render(1.0, tone, s);
        double difference = 0;
        for (std::size_t i = at(0.3); i < off.l.size(); ++i) difference = std::max(difference, static_cast<double>(std::abs(off.l[i] - tone(static_cast<long>(i)))));
        const std::string name = "scene " + std::to_string(fx) + " with the main knob at zero leaves the sound alone";
        require(difference < 0.03, name.c_str());
        s.sceneAmount = 0.8f;
        const auto on = render(1.0, tone, s);
        double changed = 0;
        for (std::size_t i = at(0.3); i < on.l.size(); ++i) changed += std::abs(on.l[i] - tone(static_cast<long>(i)));
        const std::string name2 = "scene " + std::to_string(fx) + " changes the sound with the knob up";
        require(changed / static_cast<double>(on.l.size()) > 0.003, name2.c_str());
    }

    // NOISE makes sound without any input
    {
        RmxState s; s.scene = SceneFx::Noise; s.sceneAmount = 0.6f; s.sub1 = 0.8f;
        const auto run = render(0.6, [](long) { return 0.0f; }, s);
        require(rms(run.l, at(0.2), at(0.6)) > 0.01f, "noise is audible without any input");
        s.sourceInput = false; s.sourcePad = false;
        const auto both = render(0.6, [](long) { return 0.0f; }, s);
        require(rms(both.l, at(0.2), at(0.6)) > 0.01f, "noise does not depend on the FX source");
    }

    // ISOLATE
    {
        const auto mix = [](long i) { return sine(i, 100.0, 0.4f) + sine(i, 1000.0, 0.2f) + sine(i, 8000.0, 0.1f); };
        const float reference = rms(render(0.6, mix, {}).l, at(0.2), at(0.6));
        for (auto mode : {IsolateFx::Isolator, IsolateFx::CutAdd, IsolateFx::TransRoll, IsolateFx::GateDrive}) {
            RmxState s; s.isolate = mode;
            const float measured = rms(render(0.6, mix, s).l, at(0.2), at(0.6));
            const std::string name = "isolate mode " + std::to_string(static_cast<int>(mode)) + " with the knobs in the middle sounds like bypass";
            require(std::abs(measured / reference - 1.0f) < 0.06f, name.c_str());
        }
        RmxState s; s.isolate = IsolateFx::Isolator; s.low = -1.0f;
        const auto cutLow = render(0.6, [](long i) { return sine(i, 100.0, 0.5f); }, s);
        require(rms(cutLow.l, at(0.3), at(0.6)) < 0.03f, "isolator: low knob all the way left removes the bass");
        const auto keepHigh = render(0.6, [](long i) { return sine(i, 6000.0, 0.5f); }, s);
        require(rms(keepHigh.l, at(0.3), at(0.6)) > 0.25f, "isolator: low knob left leaves the highs alone");
        s = {}; s.isolate = IsolateFx::Isolator; s.hi = 1.0f;
        const auto boost = render(0.6, [](long i) { return sine(i, 6000.0, 0.25f); }, s);
        require(rms(boost.l, at(0.3), at(0.6)) > 0.25f * 0.7071f * 1.7f, "isolator: hi knob to the right is louder");

        // TRANS: the mid band is switched on and off with the beat
        s = {}; s.isolate = IsolateFx::TransRoll; s.mid = -0.3f;
        const auto trans = render(2.0, [](long i) { return sine(i, 1000.0, 0.5f); }, s);
        float minimum = 1, maximum = 0;
        for (std::size_t i = at(0.5); i + 600 < at(2.0); i += 600) { const float v = rms(trans.l, i, i + 600); minimum = std::min(minimum, v); maximum = std::max(maximum, v); }
        require(maximum > 0.25f && minimum < 0.03f, "trans: the band stutters in time with the beat");

        // ROLL: the band keeps repeating the captured piece after the input has stopped
        s = {}; s.isolate = IsolateFx::TransRoll;
        const auto roll = render(2.0, [](long i) { return i < static_cast<long>(kRate * 0.6) ? sine(i, 1000.0, 0.5f) : 0.0f; }, s,
            [](int block, RmxProcessor&, RmxState& state) { if (block == static_cast<int>(0.3 * kRate / kBlock)) state.mid = 0.5f; });
        require(rms(roll.l, at(1.4), at(1.9)) > 0.1f, "roll: the band is looped after the input has gone");
        const auto noRoll = render(2.0, [](long i) { return i < static_cast<long>(kRate * 0.6) ? sine(i, 1000.0, 0.5f) : 0.0f; }, {});
        require(rms(noRoll.l, at(1.4), at(1.9)) < 0.001f, "roll test input really stops");

        // GATE and DRIVE
        s = {}; s.isolate = IsolateFx::GateDrive; s.low = -0.9f;
        const auto gated = render(0.6, [](long i) { return sine(i, 100.0, 0.02f); }, s);
        require(rms(gated.l, at(0.3), at(0.6)) < 0.004f, "gate: a quiet band below the threshold is cut");
        s = {}; s.isolate = IsolateFx::GateDrive; s.mid = 0.8f;
        const auto driven = render(0.6, [](long i) { return sine(i, 1000.0, 0.3f); }, s);
        require(peak(driven.l, at(0.3), at(0.6)) > 0.2f && rms(driven.l, at(0.3), at(0.6)) > 0.3f * 0.7071f * 1.05f, "drive: the band gets denser");
    }

    // X-PAD
    {
        RmxState s; s.sourcePad = true;
        RmxProcessor probe;
        const auto silent = [](long) { return 0.0f; };
        const auto kick = render(0.4, silent, s, [](int block, RmxProcessor& p, RmxState&) { if (block == 4) p.hit(PadSource::Kick); });
        require(peak(kick.l, at(0.0), at(0.02)) < 1e-6f && peak(kick.l, at(0.03), at(0.3)) > 0.1f, "a drum button sounds without any input, right when pressed");
        s.quantize = true;
        const auto snare = render(0.4, silent, s, [](int block, RmxProcessor& p, RmxState&) { if (block == 4) p.hit(PadSource::Snare); });
        require(peak(snare.l, at(0.06), at(0.3)) > 0.1f, "a single hit ignores QUANTIZE");
        // touch strip with a drum selected: repeats while the finger is down, stops after
        s = {}; s.pad = PadSource::HiHat; s.padPosition = 0.05f; s.quantize = false;
        const auto repeats = render(1.5, silent, s, [](int block, RmxProcessor&, RmxState& state) {
            state.padTouched = block >= 4 && block < static_cast<int>(1.0 * kRate / kBlock); });
        int onsets = 0; float previous = 0;
        for (std::size_t i = at(0.1); i < at(0.9); i += 128) { const float now = rms(repeats.l, i, i + 128); if (now > 0.05f && now > 1.8f * previous) ++onsets; previous = now; }
        require(onsets >= 6, "the touch strip repeats the drum while the finger is down");
        require(peak(repeats.l, at(1.3), at(1.5)) < 0.01f, "the repeat stops when the finger goes away");
        s.padHold = true;
        const auto held = render(1.5, silent, s, [](int block, RmxProcessor&, RmxState& state) {
            state.padTouched = block >= 4 && block < static_cast<int>(0.5 * kRate / kBlock); });
        require(peak(held.l, at(1.2), at(1.5)) > 0.05f, "with HOLD the repeat goes on after the finger is gone");
        // pitch
        s = {}; s.pad = PadSource::Kick;
        const auto lowKick = render(0.5, silent, s, [](int block, RmxProcessor& p, RmxState& state) { state.padPitch = -1.0f; if (block == 2) p.hit(PadSource::Kick); });
        const auto highKick = render(0.5, silent, s, [](int block, RmxProcessor& p, RmxState& state) { state.padPitch = 1.0f; if (block == 2) p.hit(PadSource::Kick); });
        require(rms(lowKick.l, at(0.1), at(0.4)) > rms(highKick.l, at(0.1), at(0.4)) * 1.2f, "the pitch knob changes the tone of the drum (low pitch rings longer)");
        // FX SOURCE x-pad only: the track stays dry, the drum goes through the effect
        s = {}; s.sourceInput = false; s.scene = SceneFx::HpfEcho; s.sceneAmount = 0.9f;
        const auto dryTrack = render(0.6, [](long i) { return sine(i, 100.0, 0.4f); }, s);
        require(rms(dryTrack.l, at(0.3), at(0.6)) > 0.2f, "with only the x-pad as FX source the track passes dry");
        // ROLL: the track is sampled from the touch and looped
        s = {}; s.pad = PadSource::Roll; s.quantize = false; s.padPosition = 0.7f; s.padLevel = 1.0f;
        const auto looped = render(2.0, [](long i) { return i < static_cast<long>(kRate * 0.5) ? sine(i, 800.0, 0.5f) : 0.0f; }, s,
            [](int block, RmxProcessor&, RmxState& state) { state.padTouched = block >= static_cast<int>(0.2 * kRate / kBlock) && block < static_cast<int>(1.8 * kRate / kBlock); });
        require(rms(looped.l, at(1.2), at(1.6)) > 0.05f, "x-pad ROLL loops what the track played when it was touched");
        require(rms(looped.l, at(1.9), at(2.0)) < 0.01f, "the loop ends when the finger goes away");
    }


    // X-PAD drum repeat per the spec: fields 1..5 give 32 / 16 / 8 / 4 / 2 strikes in 4 beats
    {
        const float fields[5] = {0.1f, 0.3f, 0.5f, 0.7f, 0.9f};
        const unsigned expected[5] = {32, 16, 8, 4, 2};
        for (int f = 0; f < 5; ++f) {
            const unsigned got = repeatsOver4Beats(fields[f], false, 10.0);
            const std::string name = "strip field " + std::to_string(f + 1) + " strikes " + std::to_string(expected[f]) + " times in 4 beats (got " + std::to_string(got) + ")";
            require(got == expected[f], name.c_str());
        }
        require(repeatsOver4Beats(0.3f, false, 0.0) == 0, "no touch, no repeat");
        const unsigned released = repeatsOver4Beats(0.3f, false, 0.25);
        require(released >= 1 && released <= 3, "without HOLD the repeat stops when the finger leaves");
        require(repeatsOver4Beats(0.3f, true, 0.1) >= 15, "with HOLD the repeat goes on after the finger is gone");
        require(repeatsOver4Beats(0.3f, true, 0.0, false) == 0, "HOLD alone starts nothing");
        require(repeatsOver4Beats(0.3f, false, 0.0, false, true) == 0, "switching HOLD on without a finger starts nothing");
    }

    // The meter shows the signal also when everything is at its default (idle path)
    {
        RmxProcessor p; p.prepare(kRate, kBlock); p.setClock(120, 0); p.setState({});
        std::vector<float> l(kBlock), r(kBlock);
        for (int b = 0; b < 20; ++b) { for (int i = 0; i < kBlock; ++i) l[static_cast<std::size_t>(i)] = r[static_cast<std::size_t>(i)] = sine(b * kBlock + i, 440.0); p.process(l.data(), r.data(), kBlock); }
        require(p.outputPeak() > 0.3f, "the output meter shows the signal with the output level at its default");
    }

    // Tempo without a deck: the station runs on its own clock and takes a typed tempo
    {
        const auto count = [](double bpm) {
            RmxProcessor p; p.prepare(kRate, kBlock); p.setTempo(bpm);
            RmxState s; s.pad = PadSource::Kick; s.quantize = true; s.padPosition = 0.7f; s.padTouched = true;
            std::vector<float> l(kBlock), r(kBlock);
            for (int b = 0; b < static_cast<int>(4.0 * kRate / kBlock); ++b) { p.setState(s); std::fill(l.begin(), l.end(), 0.f); std::fill(r.begin(), r.end(), 0.f); p.process(l.data(), r.data(), kBlock); }
            return p.repeatHits();
        };
        const unsigned at120 = count(120), at150 = count(150);
        require(at120 >= 7 && at120 <= 9, "without any clock feed the station runs at its own tempo (4 s at 120 BPM = 8 quarter notes)");
        require(at150 >= 9 && at150 <= 11, "a typed tempo of 150 BPM is used (4 s = 10 quarter notes)");
    }

    // OVERDUB: a recorded hit comes back on the next round, and can be deleted
    {
        RmxState s; s.overdub = Overdub::Running; s.pad = PadSource::Snare;
        const auto silent = [](long) { return 0.0f; };
        const auto loop = render(4.5, silent, s, [](int block, RmxProcessor& p, RmxState&) { if (block == 20) p.hit(PadSource::Snare); });
        const double hitAt = 20.0 * kBlock / kRate;
        require(peak(loop.l, at(hitAt + 2.0 + 0.01), at(hitAt + 2.0 + 0.2)) > 0.05f, "overdub: the hit comes back after one 4-beat round (2 s at 120 BPM)");
        const auto deleted = render(4.5, silent, s, [](int block, RmxProcessor& p, RmxState&) {
            if (block == 20) p.hit(PadSource::Snare);
            if (block == 562) p.clearOverdub(PadSource::Snare); });
        require(peak(deleted.l, at(hitAt + 2.0 + 0.01), at(hitAt + 2.0 + 0.2)) > 0.05f && peak(deleted.l, at(hitAt + 4.0 + 0.01), at(hitAt + 4.0 + 0.2)) < 0.01f,
                "overdub: deleting one sound takes it out of the loop");
    }

    // RELEASE
    {
        RmxState s; s.release = ReleaseFx::VinylBrake;
        const auto tonePlay = [](long i) { return sine(i, 440.0, 0.5f); };
        const auto brake = render(4.0, tonePlay, s, [](int block, RmxProcessor&, RmxState& state) {
            state.lever = block >= 400 && block < 650 ? 1.0f : 0.0f; });
        // zero crossings per window drop while braking
        const auto crossings = [&](std::size_t from, std::size_t to) { int n = 0; for (std::size_t i = from + 1; i < to; ++i) if ((brake.l[i - 1] < 0) != (brake.l[i] < 0)) ++n; return n; };
        const int before = crossings(at(1.7), at(1.9)), during = crossings(at(2.3), at(2.5));
        require(during < before * 0.8, "vinyl brake: the sound slows down");
        require(peak(brake.l, at(3.6), at(4.0)) > 0.45f, "lever back: the original is there again");
        s.release = ReleaseFx::Echo;
        const auto echo = render(4.0, tonePlay, s, [](int block, RmxProcessor&, RmxState& state) {
            state.lever = block >= 400 && block < 650 ? 0.9f : 0.0f; });
        require(rms(echo.l, at(3.2), at(3.4)) < rms(echo.l, at(1.0), at(1.4)) * 0.8f, "release echo: only fading repeats are left, the original is gone");
        s.release = ReleaseFx::BackSpin;
        const auto spin = render(4.0, tonePlay, s, [](int block, RmxProcessor&, RmxState& state) {
            state.lever = block >= 400 && block < 650 ? 0.9f : 0.0f; });
        const auto spinCross = [&](std::size_t from, std::size_t to) { int n = 0; for (std::size_t i = from + 1; i < to; ++i) if ((spin.l[i - 1] < 0) != (spin.l[i] < 0)) ++n; return n; };
        require(spinCross(at(2.2), at(2.3)) > spinCross(at(1.7), at(1.8)) * 1.3, "back spin: it runs backwards fast at the start");
    }

    std::printf("rmx tests: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
