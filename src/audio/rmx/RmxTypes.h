#pragma once

// State model of the RMX-style remix station (see docs/rmx.md for the behaviour it follows).
// Plain data, no JUCE/Qt: the controller edits it, the audio thread reads a copy.

namespace brockdj::rmx {

enum class SceneFx : int { None, BpfEcho, Echo, Noise, SpiralUp, ReverbUp,
                           HpfEcho, LpfEcho, CrushEcho, SpiralDown, ReverbDown, Count };
enum class IsolateFx : int { None, Isolator, CutAdd, TransRoll, GateDrive, Count };
enum class PadSource : int { Roll, Kick, Snare, Clap, HiHat, Count };
enum class ReleaseFx : int { VinylBrake, Echo, BackSpin, Count };
enum class Overdub : int { Off, Standby, Running };

struct RmxState {
    bool sourceInput = true;
    bool sourcePad = true;
    bool quantize = true;
    SceneFx scene = SceneFx::None;
    float sceneAmount = 0.0f;              // 0..1, 0 = dry
    float sub1 = 0.5f, sub2 = 0.5f;        // 0..1, 0.5 = centre
    IsolateFx isolate = IsolateFx::None;
    float low = 0.0f, mid = 0.0f, hi = 0.0f;   // -1..+1, 0 = neutral
    PadSource pad = PadSource::Roll;
    bool padTouched = false;
    bool padHold = false;
    float padPosition = 0.0f;              // 0..1 along the touch strip
    float padPitch = 0.0f;                 // -1..+1 (centre = original)
    float padLevel = 0.75f;
    Overdub overdub = Overdub::Off;
    ReleaseFx release = ReleaseFx::Echo;
    float lever = 0.0f;                    // 0 = rest, 1 = pulled all the way
    float outputLevel = 1.0f;
};

// The same button again switches the effect off, another one switches over.
inline void pressScene(RmxState& s, SceneFx fx) { s.scene = (s.scene == fx) ? SceneFx::None : fx; }
inline void pressIsolate(RmxState& s, IsolateFx fx) { s.isolate = (s.isolate == fx) ? IsolateFx::None : fx; }

// The release lever came back to rest: the effects of the other sections end (the knobs keep their place).
inline void onLeverReturned(RmxState& s)
{
    s.scene = SceneFx::None;
    s.isolate = IsolateFx::None;
    s.padHold = false;
    s.padTouched = false;
}

// Three lever stages, each with its own beat value.
inline int leverStage(float lever) { return lever < 0.34f ? 0 : lever < 0.67f ? 1 : 2; }

} // namespace brockdj::rmx
