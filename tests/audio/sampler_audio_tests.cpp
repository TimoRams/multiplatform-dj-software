#include "audio/DrumKit.h"
#include "audio/SamplerAudioEngine.h"
#include "audio/SamplerMidiPickup.h"
#include <chrono>
#include <juce_events/juce_events.h>
#include <cmath>
#include <set>
#include <iostream>
#include <thread>

namespace {
bool ok = true;
void require(bool condition, const char* message) { if (!condition) { std::cerr << "FAIL: " << message << '\n'; ok = false; } }
std::unique_ptr<SamplerSample> sample(bool loop, bool sync = false, double rate = 48000) {
    auto s = std::make_unique<SamplerSample>();
    s->sampleRate = rate; s->loop = loop; s->sync = sync; s->bpm = 120;
    s->pcm.setSize(2, static_cast<int>(rate * 2));
    for (int ch = 0; ch < 2; ++ch) for (int i = 0; i < s->pcm.getNumSamples(); ++i)
        s->pcm.setSample(ch, i, static_cast<float>(0.2 * std::sin(2 * juce::MathConstants<double>::pi * 440 * i / rate)));
    return s;
}
}
int main() {
    juce::ScopedJuceInitialiser_GUI runtime;
    SamplerMidiPickup pickup;
    require(!pickup.accept(1, 0.5) && pickup.pending(), "startup knob cannot jump the software level");
    require(pickup.accept(0.49, 0.5), "crossing the software level acquires the knob");
    require(pickup.accept(0.9, 0.49), "an acquired knob follows later movements");
    pickup.arm();
    require(!pickup.accept(0.8, 0.2), "a touch change rearms pickup without changing gain");
    require(pickup.accept(0.2, 0.2), "reaching the touched value acquires the knob again");
    pickup.disconnect(); require(!pickup.accept(0.9, 0.2), "reconnect forgets the previous physical position");
    SamplerAudioEngine engine;
    engine.prepare(256, 48000);
    juce::AudioBuffer<float> program(2, 256), cue(2, 256);
    double time = 0;
    auto render = [&](int size = 256) {
        program.clear(); cue.clear(); engine.render(program, cue, size, time); time += size/48000.0;
    };
    engine.publishClock({120, 0, 0, 1});
    engine.install(0, sample(true)); engine.setGain(1); engine.setCue(true);
    engine.trigger(0, 0);
    for (int i = 0; i < 4; ++i) render();
    require(engine.state(0) == SamplerAudioEngine::Playing, "independent sample starts with no deck");
    const auto played = engine.playback(0);
    require(played.valid && std::abs(played.positionSeconds - 1024.0 / 48000) < 1e-8
        && std::abs(played.durationSeconds - 2) < 1e-8, "progress reports actual rendered source frames and clip duration");
    require(engine.playback(0).positionSeconds == played.positionSeconds,
        "reading telemetry never advances playback");
    require(program.getMagnitude(0, 256) > 0.15, "sample has real audio");
    require(std::abs(program.getSample(0, 70) - cue.getSample(0, 70)) < 1e-6f, "unity program and cue match");
    engine.setGain(0);
    for (int i = 0; i < 3; ++i) render();
    require(program.getMagnitude(0, 256) == 0 && cue.getMagnitude(0, 256) > 0.15, "pre-fader cue remains when sampler level is zero");
    engine.trigger(0, 0);
    for (int i = 0; i < 3; ++i) render();
    require(engine.state(0) == SamplerAudioEngine::Ready, "second loop press stops");
    engine.setGain(1); engine.setCue(false);
    engine.install(0, sample(false)); engine.trigger(0, 0);
    for (int i = 0; i < 390; ++i) render();
    require(engine.state(0) == SamplerAudioEngine::Ready, "one-shot ends and frees voice");
    require(cue.getMagnitude(0, 256) == 0, "disabled cue stays silent");

    engine.release(); engine.prepare(256, 48000); time = 0;
    engine.install(0, sample(true)); engine.publishClock({120, 0.25, 0, 2}); engine.trigger(0, 1);
    int first = -1;
    for (int block = 0; block < 80; ++block) {
        render();
        for (int i = 0; i < 256; ++i) if (first < 0 && std::abs(program.getSample(0, i)) > 1e-7) first = block * 256 + i;
    }
    require(first >= 18000 && first <= 18002, "quantized start lands inside the correct audio block at the beat");
    for (const int size : {64,128}) {
        engine.stopAll(); for (int i = 0; i < 3; ++i) render();
        engine.publishClock({120,0.25,time,static_cast<std::uint64_t>(size)}); engine.trigger(0,1);
        int onset = -1;
        for (int frame = 0; frame < 20000; frame += size) {
            render(size);
            for (int i = 0; i < size; ++i) if (onset < 0 && std::abs(program.getSample(0,i)) > 1e-7) onset = frame + i;
        }
        require(onset >= 18000 && onset <= 18002, "quantized onset is stable at 64/128-frame device blocks");
    }
    engine.stopAll(); for (int i = 0; i < 3; ++i) render();
    require(program.getMagnitude(0,256) == 0, "STOP ALL silences every voice");
    for (int i = 0; i < 9; ++i) engine.install(i, sample(true));
    for (int i = 0; i < 8; ++i) engine.trigger(i, 0);
    render(); engine.trigger(8, 0); render();
    require(engine.state(8) == SamplerAudioEngine::Busy, "full loop bank rejects another voice instead of stealing a loop");
    for (int i = 0; i < 8; ++i) require(engine.state(i) == SamplerAudioEngine::Playing, "existing loops survive full capacity");
    engine.setGain(0); engine.setCue(false); for (int i = 0; i < 3; ++i) render();
    const auto bytesBeforePreview = engine.residentBytes();
    engine.installPreview(sample(true, false, 44100));
    for (int i = 0; i < 4; ++i) render();
    require(program.getMagnitude(0, 256) == 0 && cue.getMagnitude(0, 256) > 0.1,
        "editor preview reaches only the independent headphone bus with sampler cue and level off");
    for (int i = 0; i < 8; ++i) require(engine.state(i) == SamplerAudioEngine::Playing,
        "preview never consumes or steals any of eight performance voices");
    const auto preview = engine.previewPlayback();
    require(preview.valid && preview.positionSeconds > 0 && preview.durationSeconds == 2,
        "preview has source-rate-correct progress");
    require(engine.residentBytes() > bytesBeforePreview, "preview PCM is included in resident accounting");
    auto tinyPreview = sample(false);
    tinyPreview->pcm.setSize(2,2);
    for (int ch = 0; ch < 2; ++ch) juce::FloatVectorOperations::fill(tinyPreview->pcm.getWritePointer(ch),0.2f,2);
    engine.installPreview(std::move(tinyPreview)); render(64);
    require(cue.getMagnitude(0,64) < 0.35f, "replacing a preview with a two-frame clip keeps the old tail bounded");
    engine.stopPreview(); for (int i = 0; i < 4; ++i) render();
    require(!engine.previewPlaying() && cue.getMagnitude(0, 256) == 0, "preview stop fades to silence independently");
    engine.collectStoppedPreview();
    require(engine.residentBytes() == bytesBeforePreview, "stopped preview PCM is reclaimed on the control thread");
    engine.setGain(1);
    engine.install(0, {}); render();
    require(engine.state(0) == SamplerAudioEngine::Empty, "clearing a playing slot retires it safely");
    engine.install(0,sample(false)); engine.trigger(0,0); render();
    engine.install(8,sample(false)); engine.trigger(8,0); render();
    require(engine.state(0) == SamplerAudioEngine::Ready && engine.state(8) == SamplerAudioEngine::Playing,
        "full sampler replaces a one-shot while keeping all loop voices");
    engine.install(10,sample(false)); engine.trigger(10,0); engine.install(10,sample(false)); render();
    require(engine.state(10) == SamplerAudioEngine::Ready, "queued presses cannot start a replacement asset of another generation");
    engine.stopAll(); for (int i = 0; i < 3; ++i) render();

    {
        SamplerAudioEngine pending;
        pending.prepare(128, 48000); pending.install(0, sample(true, true));
        juce::AudioBuffer<float> bus(2,128), phones(2,128);
        pending.publishClock({120,0.25,0,10}); pending.trigger(0,4);
        bus.clear(); phones.clear(); pending.render(bus,phones,128,0);
        const auto before = pending.playback(0);
        require(before.state == SamplerAudioEngine::Pending && before.remainingBeats > 3.7
            && before.remainingBeats < 3.75, "pending telemetry counts down from the audio clock");
        pending.publishClock({100,7.5,128.0/48000,11});
        bus.clear(); phones.clear(); pending.render(bus,phones,128,128.0/48000);
        const auto after = pending.playback(0);
        require(after.state == SamplerAudioEngine::Pending && after.remainingBeats > 0.49
            && after.remainingBeats < 0.5 && bus.getMagnitude(0,128) == 0,
            "master handover reschedules queued onset and countdown without early audio");
        pending.stop(0); pending.render(bus,phones,128,256.0/48000);
        require(pending.state(0) == SamplerAudioEngine::Ready && pending.playback(0).remainingBeats == 0,
            "stopping a queued pad removes its countdown");
    }

    {
        SamplerAudioEngine sequencer;
        sequencer.prepare(128, 48000);
        auto kick = sample(false), hat = sample(false);
        for (int ch = 0; ch < 2; ++ch) {
            juce::FloatVectorOperations::fill(kick->pcm.getWritePointer(ch), 0.2f, kick->pcm.getNumSamples());
            juce::FloatVectorOperations::fill(hat->pcm.getWritePointer(ch), 0.1f, hat->pcm.getNumSamples());
        }
        sequencer.install(0, std::move(kick));
        sequencer.install(1, std::move(hat));
        sequencer.publishClock({120, 0, 0, 20});
        sequencer.setSequencerPattern(0, 0, 1u << 0);
        sequencer.setSequencerPattern(0, 1, 1u << 1);
        sequencer.setSequencerSwing(0.5f);
        sequencer.setSequencerEnabled(true);
        juce::AudioBuffer<float> bus(2, 128), phones(2, 128);
        double callbackTime = 0;
        auto renderSequence = [&] {
            bus.clear(); phones.clear(); sequencer.render(bus, phones, 128, callbackTime);
            callbackTime += 128.0 / 48000;
        };
        renderSequence();
        require(sequencer.state(0) == SamplerAudioEngine::Playing,
            "sequencer starts the first enabled sample step on the audio thread");
        for (int i = 0; i < 56; ++i) renderSequence();
        require(sequencer.state(1) == SamplerAudioEngine::Pending,
            "swing delays an odd sixteenth step while it waits on the audio clock");
        for (int i = 0; i < 20; ++i) renderSequence();
        require(sequencer.state(1) == SamplerAudioEngine::Playing,
            "swing-timed sample step starts at its scheduled beat");
        require(sequencer.sequencerStep() == 1,
            "sequencer publishes its current 16-step playhead");
        sequencer.setSequencerEnabled(false);
        sequencer.stopAll();
        for (int i = 0; i < 4; ++i) renderSequence();
        require(sequencer.state(0) == SamplerAudioEngine::Ready
            && sequencer.state(1) == SamplerAudioEngine::Ready,
            "sequencer stop and stop-all retire triggered voices");
        sequencer.release();
    }

    {
        bool deterministic = true, fullOnLastStep = true;
        int hits = 0;
        for (int bar = 0; bar < 2000; ++bar) {
            deterministic &= SamplerAudioEngine::fillVelocity(bar, 1, 3, 70, 100)
                == SamplerAudioEngine::fillVelocity(bar, 1, 3, 70, 100);
            fullOnLastStep &= SamplerAudioEngine::fillVelocity(bar, 3, bar % 8, 100, 90) > 0;
            hits += SamplerAudioEngine::fillVelocity(bar, 0, 2, 50, 100) > 0;
        }
        require(deterministic, "fill decisions are deterministic per bar, step and track");
        require(fullOnLastStep, "full density always fills the last sixteenth before the downbeat");
        require(hits > 300 && hits < 500, "fill density scales the hit probability");
        require(SamplerAudioEngine::fillVelocity(5, 3, 0, 0, 127) == 0
            && SamplerAudioEngine::fillVelocity(5, 3, 0, 100, 0) == 0,
            "fills stay silent without density or on empty tracks");
        require(SamplerAudioEngine::fillVelocity(7, 3, 0, 100, 100) <= 100,
            "fill hits never exceed the track's own peak velocity");

        auto positionAfterStep = [](int roll, int fillEvery, int targetStep, bool* fillActive) {
            SamplerAudioEngine sequencer;
            sequencer.prepare(128, 48000);
            sequencer.install(0, sample(false));
            sequencer.publishClock({120, 0, 0, 40});
            sequencer.setSequencerPattern(0, 0, 1u << 0);
            sequencer.setSequencerFill(fillEvery, 100);
            sequencer.setSequencerRoll(roll);
            sequencer.setSequencerEnabled(true);
            juce::AudioBuffer<float> bus(2, 128), phones(2, 128);
            int frames = 0;
            while (frames < targetStep * 6000 + 256) {
                bus.clear(); phones.clear();
                sequencer.render(bus, phones, 128, frames / 48000.0);
                frames += 128;
            }
            if (fillActive) *fillActive = sequencer.sequencerFillActive();
            const double position = sequencer.playback(0).positionSeconds;
            sequencer.setSequencerEnabled(false);
            sequencer.release();
            return position;
        };
        require(positionAfterStep(0, 0, 2, nullptr) > 0.2,
            "without roll an empty step leaves the first hit ringing");
        require(positionAfterStep(2, 0, 2, nullptr) < 0.05,
            "a two-step roll repeats the captured hit");
        bool fillActive = false;
        require(positionAfterStep(0, 0, 15, &fillActive) > 1.5 && !fillActive,
            "without fills the last beat stays empty");
        require(positionAfterStep(0, 1, 15, &fillActive) < 0.05 && fillActive,
            "an auto-fill adds a hit in the last beat of the bar");
    }

    {
        SamplerAudioEngine sequencer;
        sequencer.prepare(2048, 48000);
        sequencer.setGain(1);
        sequencer.setCue(true);
        for (int bank = 0; bank < 4; ++bank) {
            auto clip = sample(true);
            for (int ch = 0; ch < 2; ++ch)
                juce::FloatVectorOperations::fill(clip->pcm.getWritePointer(ch),
                    0.2f * (bank + 1), clip->pcm.getNumSamples());
            sequencer.install(bank * 8, std::move(clip));
            sequencer.setSequencerPattern(bank, 0, 1);
        }
        sequencer.publishClock({120, 0, 0, 30});
        sequencer.setSequencerEnabled(true);
        juce::AudioBuffer<float> bus(2, 2048), phones(2, 2048);
        int frames = 0;
        auto renderCount = [&](int count) {
            bus.clear(); phones.clear();
            sequencer.render(bus, phones, count, frames / 48000.0);
            frames += count;
        };
        auto renderTo = [&](int target) {
            while (frames < target) renderCount(std::min(1024, target - frames));
        };
        renderTo(12000);
        sequencer.setSequencerBank(1);
        require(sequencer.sequencerPendingBank() == 1 && sequencer.sequencerBank() == 0,
            "selecting a bank queues it without changing the running pattern");
        renderTo(95488);
        require(sequencer.sequencerBank() == 0 && sequencer.sequencerStep() == 15
            && sequencer.state(8) == SamplerAudioEngine::Ready,
            "all sixteen steps of the old pattern finish before switching");
        renderCount(1024);
        require(std::abs(bus.getSample(0, 500) - 0.2f) < 1e-5f
            && std::abs(bus.getSample(0, 1000) - 0.4f) < 1e-5f,
            "a pattern boundary inside a callback preserves old audio before the boundary");
        require(std::abs(bus.getSample(0, 1000) - phones.getSample(0, 1000)) < 1e-6f,
            "split callbacks preserve cue output offsets");
        require(sequencer.sequencerBank() == 1 && sequencer.sequencerPendingBank() == -1
            && sequencer.sequencerStep() == 0 && sequencer.state(0) == SamplerAudioEngine::Ready,
            "queued pattern starts at step one and retires old sequenced loops");
        sequencer.setSequencerBank(2);
        sequencer.setSequencerBank(1);
        require(sequencer.sequencerPendingBank() == -1, "selecting the running bank cancels the queue");
        sequencer.setSequencerBank(2);
        sequencer.setSequencerBank(3);
        sequencer.setSequencerLength(3, 32);
        renderTo(192001);
        require(sequencer.sequencerBank() == 3 && sequencer.state(16) == SamplerAudioEngine::Ready,
            "the latest queued bank wins without briefly playing superseded requests");
        sequencer.setSequencerBank(0);
        renderTo(288001);
        require(sequencer.sequencerBank() == 3 && sequencer.sequencerStep() == 16,
            "a 32-step pattern does not switch after only sixteen steps");
        renderTo(384001);
        require(sequencer.sequencerBank() == 0 && sequencer.sequencerStep() == 0,
            "long patterns switch at their own end");
        sequencer.stopAll();
        renderCount(1024);
        require(!sequencer.sequencerRunning() && sequencer.sequencerPendingBank() == -1,
            "stop-all also halts sequencing and clears queued status");
        const auto stats = sequencer.realtimeStats();
        require(stats.prepareCallsFromAudioThread == 0 && stats.bufferGrowthsFromAudioThread == 0
            && stats.blockingLockAttempts == 0, "pattern switching never prepares, grows or locks in the callback");
    }
    {
        SamplerAudioEngine sequencer;
        sequencer.prepare(1024, 48000); sequencer.setGain(1);
        for (int track = 0; track < 3; ++track) {
            auto clip = sample(true);
            for (int ch = 0; ch < 2; ++ch)
                juce::FloatVectorOperations::fill(clip->pcm.getWritePointer(ch), 0.2f, clip->pcm.getNumSamples());
            sequencer.install(track, std::move(clip));
        }
        sequencer.setSequencerLength(0, 64);
        sequencer.setSequencerVelocity(0, 0, 0, 32);
        sequencer.setSequencerVelocity(0, 1, 63, 127);
        sequencer.publishClock({120, 0, 0, 40}); sequencer.setSequencerEnabled(true);
        juce::AudioBuffer<float> bus(2, 1024), phones(2, 1024);
        int frames = 0;
        auto renderCount = [&](int count) {
            bus.clear(); phones.clear();
            sequencer.render(bus, phones, count, frames / 48000.0); frames += count;
        };
        renderCount(1024);
        renderCount(1024);
        require(std::abs(bus.getSample(0, 1000) - 0.2f * 32 / 127) < 1e-5f,
            "step velocity scales actual sample audio");
        sequencer.setSequencerTracks(0, 1, 0);
        renderCount(1024);
        require(sequencer.state(0) == SamplerAudioEngine::Ready,
            "mute fades an existing sequenced loop");
        sequencer.trigger(2, 0); sequencer.setSequencerTracks(0, 0, 2);
        renderCount(1024);
        require(sequencer.state(2) == SamplerAudioEngine::Playing,
            "solo only filters sequencer tracks, not manually played pads");
        while (frames < 378001) renderCount(std::min(1024, 378001 - frames));
        require(sequencer.sequencerStep() == 63 && sequencer.state(1) == SamplerAudioEngine::Playing,
            "step 64 is editable and plays without truncated masks");
        sequencer.setSequencerBank(1);
        sequencer.publishClock({120, 100, frames / 48000.0, 41});
        renderCount(1024);
        require(sequencer.sequencerBank() == 0 && sequencer.sequencerPendingBank() == 1
            && sequencer.sequencerStep() == 63,
            "clock handover preserves local pattern position and queued selection");
        while (frames < 384002) renderCount(std::min(1024, 384002 - frames));
        require(sequencer.sequencerBank() == 1, "queued change completes after handover without restarting the pattern");
    }
    {
        // Built-in drum synth: every voice exists, is finite, normalised, and sounds like what it is called.
        namespace drums = brockdj::drums;
        auto crossings = [](const std::vector<float>& x, std::size_t count) {
            int zero = 0;
            for (std::size_t i = 1; i < std::min(count, x.size()); ++i) if ((x[i - 1] < 0) != (x[i] < 0)) ++zero;
            return zero;
        };
        bool allFine = true;
        for (int kit = 0; kit < drums::kKits; ++kit)
            for (int pad = 0; pad < drums::kPads; ++pad) {
                const auto voice = drums::render(kit, pad);
                float peak = 0; bool finite = true;
                for (const float v : voice) { finite &= std::isfinite(v); peak = std::max(peak, std::abs(v)); }
                allFine &= finite && voice.size() > 2000 && peak > 0.85f && peak <= 0.91f && std::abs(voice.back()) < 0.01f;
            }
        require(allFine, "every drum voice of both kits is finite, normalised and ends silent");
        const auto kick = drums::render(0, 0), hat = drums::render(0, 3), kick909 = drums::render(1, 0);
        require(crossings(kick, 8000) < 60 && crossings(hat, 4000) > 300,
                "the kick is a low tone and the hat is bright noise");
        require(drums::render(0, 0) == kick && kick909 != kick && kick909.size() < kick.size(),
                "rendering is deterministic and the 909 kick is tighter than the 808");
        require(drums::render(0, 4).size() > drums::render(0, 3).size() * 3, "the open hat rings longer than the closed hat");
        const std::string wav = "/tmp/brockdj_drum_test.wav";
        require(drums::writeWav(wav, kick), "a drum voice can be written as a WAV file");
        std::remove(wav.c_str());
    }

    {
        // Electribe-style step locks and the motion sequence, rendered offline at 120 BPM (one step = 6000 samples).
        using Engine = SamplerAudioEngine;
        require(Engine::packLock({}) == 0 && Engine::unpackLock(0).probability == 100 && Engine::unpackLock(0).ratchet == 1,
                "an all-zero lock word is the default step");
        Engine::StepLock lock; lock.probability = 35; lock.pitch = -7; lock.gate = 5; lock.ratchet = 3;
        const auto back = Engine::unpackLock(Engine::packLock(lock));
        require(back.probability == 35 && back.pitch == -7 && back.gate == 5 && back.ratchet == 3, "step locks survive packing");
        require(Engine::unpackLock(0xffffffffu).probability >= 0 && Engine::unpackLock(0xffffffffu).ratchet <= 4,
                "a damaged lock word is clamped into range");

        auto burst = [](int length) {
            auto b = std::make_unique<SamplerSample>();
            b->sampleRate = 48000; b->pcm.setSize(2, length);
            for (int ch = 0; ch < 2; ++ch) juce::FloatVectorOperations::fill(b->pcm.getWritePointer(ch), 0.5f, length);
            return b;
        };
        // Renders `total` samples of a one-pad pattern (step 0 only) and returns the left channel.
        auto render = [&](Engine& e, int total) {
            std::vector<float> out;
            juce::AudioBuffer<float> bus(2, 128), phones(2, 128);
            double time = 0;
            for (int done = 0; done < total; done += 128) {
                bus.clear(); phones.clear(); e.render(bus, phones, 128, time); time += 128.0 / 48000;
                for (int i = 0; i < 128; ++i) out.push_back(bus.getSample(0, i));
            }
            return out;
        };
        auto bursts = [](const std::vector<float>& x, int from, int to) {
            int count = 0; bool on = false;
            for (int i = from; i < to && i < static_cast<int>(x.size()); ++i) {
                const bool loud = std::abs(x[static_cast<std::size_t>(i)]) > 1e-4f;
                if (loud && !on) ++count;
                on = loud;
            }
            return count;
        };
        auto active = [](const std::vector<float>& x, int from, int to) {
            int count = 0;
            for (int i = from; i < to && i < static_cast<int>(x.size()); ++i) if (std::abs(x[static_cast<std::size_t>(i)]) > 1e-4f) ++count;
            return count;
        };
        auto make = [&](int length, const Engine::StepLock& stepLock) {
            auto e = std::make_unique<Engine>();
            e->prepare(128, 48000);
            e->install(0, burst(length));
            e->publishClock({120, 0, 0, 30});
            e->setSequencerVelocity(0, 0, 0, 127);
            e->setSequencerLock(0, 0, 0, stepLock);
            e->setSequencerEnabled(true);
            return e;
        };

        { auto e = make(300, {}); const auto x = render(*e, 6000);
          require(bursts(x, 0, 6000) == 1, "a plain step plays exactly one hit"); e->release(); }
        { Engine::StepLock r; r.ratchet = 4; auto e = make(300, r); const auto x = render(*e, 6000);
          require(bursts(x, 0, 6000) == 4, "ratchet 4 plays four hits inside the step"); e->release(); }
        { Engine::StepLock r; r.probability = 0; auto e = make(300, r); const auto x = render(*e, 6000);
          require(bursts(x, 0, 6000) == 0, "probability 0 never plays the step"); e->release(); }
        { Engine::StepLock r; r.probability = 50; auto e = make(300, r);
          for (int step = 0; step < 16; ++step) { e->setSequencerVelocity(0, 0, step, 127); e->setSequencerLock(0, 0, step, r); }
          const int played = bursts(render(*e, 96000), 0, 96000);
          require(played >= 3 && played <= 13, "probability 50 plays roughly half of the steps"); e->release(); }
        { auto open = make(96000, {}); const auto a = render(*open, 6000);
          Engine::StepLock g; g.gate = 2; auto cut = make(96000, g); const auto b = render(*cut, 6000);
          require(active(a, 4000, 6000) > 1500 && active(b, 4000, 6000) == 0 && active(b, 0, 2500) > 1000,
                  "a gate lock cuts the hit after its length"); open->release(); cut->release(); }
        { auto plain = make(4800, {}); const auto a = render(*plain, 6000);
          Engine::StepLock up; up.pitch = 12; auto high = make(4800, up); const auto b = render(*high, 6000);
          require(active(b, 0, 6000) > 0 && active(b, 0, 6000) < active(a, 0, 6000) * 0.7,
                  "a +12 semitone lock plays the one-shot twice as fast"); plain->release(); high->release(); }
        {   // motion knobs: level and filter act on the whole sampler bus
            auto e = make(96000, {}); e->setSequencerEnabled(false);
            e->setSequencerEnabled(true);
            auto x = render(*e, 12000);
            require(std::abs(x[11000]) > 0.3f, "the sampler bus passes audio with neutral knobs");
            e->setMotionKnob(2, 0.0f, true); x = render(*e, 12000);
            require(std::abs(x[11000]) < 0.01f, "the level knob fades the sampler out");
            e->setMotionKnob(2, 1.0f, false); e->setMotionKnob(0, 1.0f, true); x = render(*e, 24000);
            require(std::abs(x.back()) < 0.05f, "the filter knob at full high-pass removes the held tone");
            e->setMotionKnob(0, 0.5f, false); x = render(*e, 12000);
            require(std::abs(x.back()) > 0.3f, "releasing the filter knob restores the sound");
            e->release();
        }
        {   // recording and playing back a motion lane
            auto e = make(96000, {});
            render(*e, 400);
            e->setMotionRecording(true); e->setMotionKnob(2, 0.25f, true);
            render(*e, 6000 * 4);
            e->setMotionKnob(2, 1.0f, false); e->setMotionRecording(false);
            require(e->motionStep(0, 2, 1) == 64 && e->motionStep(0, 2, 2) == 64, "touching a knob while recording writes the lane");
            require(e->motionStep(0, 0, 1) == -1, "untouched knobs record nothing");
            render(*e, 6000 * 20);
            require(std::abs(e->motionShown(2) - 0.25f) < 0.03f, "a recorded lane drives the knob value on playback");
            e->clearMotion(0, -1);
            render(*e, 6000 * 4);
            require(e->motionStep(0, 2, 1) == -1 && e->motionShown(2) > 0.9f, "clearing the lane gives control back to the knob");
            e->release();
        }
    }

    {
        SamplerAudioEngine sequencer;
        sequencer.prepare(1024, 48000);
        sequencer.publishClock({120, 0, 0, 50});
        sequencer.setSequencerEnabled(true);
        juce::AudioBuffer<float> bus(2, 1024), phones(2, 1024);
        int frames = 0;
        auto renderTo = [&](int target) {
            while (frames < target) {
                const int count = std::min(1024, target - frames);
                bus.clear(); phones.clear();
                sequencer.render(bus, phones, count, frames / 48000.0); frames += count;
            }
        };
        renderTo(1);
        sequencer.setSequencerLength(0, 32);
        renderTo(96001);
        require(sequencer.sequencerStep() == 0,
            "editing length waits for the original sixteen-step cycle to complete");
        sequencer.setSequencerBank(1);
        renderTo(192001);
        require(sequencer.sequencerBank() == 0 && sequencer.sequencerStep() == 16,
            "the following cycle uses the edited thirty-two-step length");
        renderTo(288001);
        require(sequencer.sequencerBank() == 1 && sequencer.sequencerStep() == 0,
            "a queued pattern respects the newly latched cycle length");
    }

    // Exercise the actual shared pitch-preserving pipeline with resident PCM.
    engine.install(0, sample(true, true, 44100));
    const double syncStartTime = time;
    engine.publishClock({144, 0, time, 3}); engine.trigger(0, 0);
    int crossings = 0; float previous = 0; int measuredFrames = 0;
    auto nextCallback = std::chrono::steady_clock::now();
    for (int block = 0; block < 600; ++block) {
        render();
        nextCallback += std::chrono::microseconds(5333);
        std::this_thread::sleep_until(nextCallback);
        if (block > 250) for (int i = 0; i < 256; ++i) {
            const float v = program.getSample(0, i);
            require(std::isfinite(v), "sync loop samples are finite");
            if (previous <= 0 && v > 0) ++crossings;
            previous = v; ++measuredFrames;
        }
    }
    const double frequency = crossings * 48000.0 / measuredFrames;
    std::cout << "sync-loop frequency=" << frequency << '\n';
    require(frequency > 430 && frequency < 450, "tempo-synced loop preserves 440 Hz pitch across source sample-rate conversion");

    // A running loop must survive both fast master-tempo moves and a master
    // handover without a seek, silence, or a discontinuity at a device block.
    const auto seedsBeforeSweep = engine.realtimeStats().keylockSeeds;
    require(seedsBeforeSweep > 0, "master sweep begins with a seeded keylock pipeline");
    double beat = (time - syncStartTime) * 144.0 / 60.0;
    float maximumStep = 0;
    int quietBlocks = 0;
    previous = program.getSample(0, 255);
    nextCallback = std::chrono::steady_clock::now();
    for (int block = 0; block < 240; ++block) {
        const double elapsed = block * 256.0 / 48000;
        const double halfPeriod = elapsed < 0.6 ? 0.05 : 0.2;
        const double phase = std::fmod(elapsed / halfPeriod, 2.0);
        const double triangle = phase <= 1 ? phase : 2 - phase;
        const double bpm = 120 * (0.84 + 0.32 * triangle);
        // A new master has its own beat origin as well as a clock generation.
        if (block == 120) beat += 0.35;
        engine.publishClock({bpm, beat, time, block < 120 ? 3u : 4u});
        render();
        beat += 256.0 / 48000 * bpm / 60;
        quietBlocks += program.getRMSLevel(0, 0, 256) < 0.04f;
        for (int i = 0; i < 256; ++i) {
            const float value = program.getSample(0, i);
            require(std::isfinite(value), "master-tempo sweep samples are finite");
            maximumStep = std::max(maximumStep, std::abs(value - previous));
            previous = value;
        }
        require(engine.state(0) == SamplerAudioEngine::Playing, "master handover keeps the sync loop playing");
        nextCallback += std::chrono::microseconds(5333);
        std::this_thread::sleep_until(nextCallback);
    }
    std::cout << "sampler master-sweep maximum-step=" << maximumStep << " quiet-blocks=" << quietBlocks << '\n';
    require(maximumStep < 0.035f, "master tempo and generation changes preserve sampler waveform continuity");
    require(quietBlocks == 0, "master tempo and generation changes preserve sampler envelope");
    require(engine.realtimeStats().keylockSeeds == seedsBeforeSweep,
        "master tempo and generation changes never reseed a playing sampler loop");
    const auto stats = engine.realtimeStats();
    require(stats.prepareCallsFromAudioThread == 0 && stats.resetCallsFromAudioThread == 0
        && stats.prewarmCallsFromAudioThread == 0 && stats.bufferGrowthsFromAudioThread == 0
        && stats.blockingLockAttempts == 0 && stats.keylockSeedsOnAudioThread == 0,
        "sampler pitch processing performs no preparation, buffer growth, locks or seeds on audio thread");
    std::atomic<bool> stopping {false}, finiteOutput {true};
    std::atomic<int> renderedBlocks {0};
    std::thread audio([&] {
        juce::AudioBuffer<float> bus(2,64), headphones(2,64);
        double callbackTime = time;
        while (!stopping.load()) {
            bus.clear(); headphones.clear(); engine.render(bus,headphones,64,callbackTime);
            callbackTime += 64.0/48000;
            renderedBlocks.fetch_add(1);
            for (int ch = 0; ch < 2; ++ch) for (int i = 0; i < 64; ++i)
                if (!std::isfinite(bus.getSample(ch,i))) finiteOutput.store(false);
        }
    });
    const auto replacementDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    for (int replacement = 0; replacement < 32; ++replacement) {
        const int before = renderedBlocks.load();
        auto asset = std::make_unique<SamplerSample>(); asset->pcm.setSize(2,2048); asset->loop = true;
        for (int ch = 0; ch < 2; ++ch) juce::FloatVectorOperations::fill(asset->pcm.getWritePointer(ch),0.05f,2048);
        engine.install(0,std::move(asset)); engine.trigger(0,0);
        while (renderedBlocks.load() <= before && std::chrono::steady_clock::now() < replacementDeadline)
            std::this_thread::yield();
        require(renderedBlocks.load() > before, "every replacement overlaps real audio callbacks");
    }
    stopping.store(true); audio.join();
    require(finiteOutput.load(), "concurrent sample replacement/retirement preserves finite audio output");
    engine.release();
    require(engine.state(0) == SamplerAudioEngine::Ready, "device release stops playback and retains sample");

    // Sample roll: the pad is struck again every roll length, on the clock, until the roll stops.
    {
        const auto hits = [](double beats, bool stopHalfway) {
            SamplerAudioEngine e;
            e.prepare(256, 48000);
            e.publishClock({120, 0, 0, 1});
            e.install(0, sample(false));
            e.setGain(1);
            e.startRoll(0, beats, false);
            juce::AudioBuffer<float> program(2, 256), cue(2, 256);
            double now = 0;
            int onsets = 0;
            bool quiet = true;
            for (int block = 0; block < 190; ++block) {     // about one second: two beats at 120 BPM
                if (stopHalfway && block == 95) e.stopRoll();
                program.clear(); cue.clear();
                e.render(program, cue, 256, now);
                now += 256 / 48000.0;
                for (int part = 0; part < 256; part += 32) {   // short windows: the gaps between hits are about 10 ms
                    const bool loud = program.getMagnitude(0, part, 32) > 0.05f;
                    if (loud && quiet) ++onsets;
                    quiet = !loud;
                }
            }
            return onsets;
        };
        const int eighths = hits(0.5, false), sixteenths = hits(0.25, false);
        require(eighths >= 3 && eighths <= 5, "a roll of half a beat strikes the pad about four times in two beats");
        require(sixteenths >= 7 && sixteenths <= 9, "a roll of a quarter beat strikes it about eight times");
        require(hits(0.25, true) <= 5, "stopping the roll ends the hits");
    }

    // The knobs of one pad (level, pitch, pan, filter, decay).
    {
        struct Result { float left = 0, right = 0, rms = 0; int distinct = 0; SamplerAudioEngine::State state = SamplerAudioEngine::Empty; };
        const auto run = [](const SamplerPartSound& sound, int warmBlocks, int totalBlocks) {
            SamplerAudioEngine e;
            e.prepare(256, 48000);
            e.publishClock({120, 0, 0, 1});
            e.install(0, sample(false));
            e.setGain(1);
            e.setPartSound(0, sound);
            e.trigger(0, 0);
            juce::AudioBuffer<float> program(2, 256), cue(2, 256);
            double now = 0;
            Result result;
            for (int block = 0; block < totalBlocks; ++block) {
                program.clear(); cue.clear();
                e.render(program, cue, 256, now);
                now += 256 / 48000.0;
                if (block >= warmBlocks && block < warmBlocks + 4) {
                    result.left = std::max(result.left, program.getMagnitude(0, 0, 256));
                    result.right = std::max(result.right, program.getMagnitude(1, 0, 256));
                    result.rms = std::max(result.rms, program.getRMSLevel(0, 0, 256));
                    std::set<int> seen;
                    for (int i = 0; i < 256; ++i) seen.insert(static_cast<int>(std::lround(program.getSample(0, i) * 10000)));
                    result.distinct = std::max(result.distinct, static_cast<int>(seen.size()));
                }
            }
            result.state = static_cast<SamplerAudioEngine::State>(e.state(0));
            return result;
        };
        const auto neutral = run({}, 30, 40);
        require(neutral.left > 0.15f && std::abs(neutral.left - neutral.right) < 0.01f,
                "a pad with neutral knobs plays unchanged and centred");
        SamplerPartSound sound;
        sound.level = 0.5f;
        const auto quiet = run(sound, 30, 40);
        require(std::abs(quiet.left / neutral.left - 0.5f) < 0.05f, "the level knob scales the pad");
        sound = {}; sound.pan = -1;
        const auto left = run(sound, 30, 40);
        require(left.right < 0.01f && left.left > neutral.left * 1.2f, "pan hard left silences the right channel");
        sound = {}; sound.pan = 1;
        const auto right = run(sound, 30, 40);
        require(right.left < 0.01f && right.right > neutral.right * 1.2f, "pan hard right silences the left channel");
        sound = {}; sound.filterType = SamplerPartSound::LowPass; sound.filter = 0;
        require(run(sound, 30, 40).left < neutral.left * 0.3f, "the low-pass with a closed cutoff cuts a 440 Hz tone");
        sound = {}; sound.filterType = SamplerPartSound::HighPass; sound.filter = 1;
        require(run(sound, 30, 40).left < neutral.left * 0.2f, "the high-pass with a high cutoff cuts a 440 Hz tone");
        sound = {}; sound.filterType = SamplerPartSound::HighPass; sound.filter = 0;
        require(std::abs(run(sound, 30, 40).left - neutral.left) < 0.01f, "the high-pass is open at the left end stop");
        sound = {}; sound.filterType = SamplerPartSound::LowPass; sound.filter = 1;
        require(std::abs(run(sound, 30, 40).left - neutral.left) < 0.01f, "the low-pass is open at the right end stop");
        // Band-pass: the cutoff picks the band. 440 Hz sits at cutoff 0.43 (20 Hz * 1000^c), far from 20 Hz and 20 kHz.
        sound = {}; sound.filterType = SamplerPartSound::BandPass; sound.filter = 0.43f;
        const auto inBand = run(sound, 30, 40);
        sound.filter = 0.05f;
        const auto belowBand = run(sound, 30, 40);
        sound.filter = 0.95f;
        const auto aboveBand = run(sound, 30, 40);
        require(inBand.left > neutral.left * 0.5f && belowBand.left < neutral.left * 0.2f && aboveBand.left < neutral.left * 0.2f,
                "the band-pass passes the band around its cutoff and cuts the rest");
        sound = {}; sound.attack = 1;
        require(run(sound, 0, 3).left < neutral.left * 0.2f, "a slow attack fades the sound in");
        sound = {}; sound.decay = 0;
        const auto decayed = run(sound, 60, 100);
        require(decayed.left < 0.01f && decayed.state == SamplerAudioEngine::Ready,
                "a short decay ends the sound early and frees the voice");
        sound = {}; sound.decay = 1;
        require(run(sound, 60, 100).state == SamplerAudioEngine::Playing, "full decay plays the whole sample");
        // Resonance: a high-pass set to the pitch of the tone rings loudly when the resonance is up.
        sound = {}; sound.filterType = SamplerPartSound::HighPass; sound.filter = 0.43f;
        const auto plain = run(sound, 30, 40);
        sound.reso = 1;
        require(run(sound, 30, 40).left > plain.left * 3, "the resonance knob boosts the filter at its cutoff");
        // Effects.
        sound = {}; sound.fx = SamplerPartSound::FxDrive; sound.fxAmount = 1;
        const auto driven = run(sound, 30, 40);
        require(driven.rms > neutral.rms * 1.3f && driven.left < 0.3f, "drive flattens the wave: louder on average, never beyond its ceiling");
        sound.fxAmount = 0;
        require(std::abs(run(sound, 30, 40).left - neutral.left) < 0.01f, "an effect with no amount leaves the pad alone");
        sound = {}; sound.fx = SamplerPartSound::FxCrush; sound.fxAmount = 1;
        const auto crushed = run(sound, 30, 40);
        require(crushed.distinct < 14 && neutral.distinct > 60, "crush reduces the number of different sample values");
        sound = {}; sound.fx = SamplerPartSound::FxRing; sound.fxAmount = 1;
        const auto ringed = run(sound, 30, 40);
        require(ringed.rms < neutral.rms * 0.85f && ringed.rms > neutral.rms * 0.4f, "ring modulation changes the tone");
        sound = {}; sound.decay = 0; sound.fx = SamplerPartSound::FxDelay; sound.fxAmount = 1;
        const auto echoed = run(sound, 72, 80);
        sound.fx = SamplerPartSound::FxOff;
        const auto dry = run(sound, 72, 80);
        require(echoed.left > 0.01f && dry.left < 0.005f, "the echo repeats a short sound after a dotted eighth");
        sound = {}; sound.pitch = 12;
        require(run(sound, 30, 260).state == SamplerAudioEngine::Ready
                    && run({}, 30, 260).state == SamplerAudioEngine::Playing,
                "an octave up plays the sample in half the time");
    }
    return ok ? 0 : 1;
}
