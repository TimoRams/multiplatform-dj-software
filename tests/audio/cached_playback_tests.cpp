#include "audio/cache/CachedPlaybackAudioSource.h"
#include "StemAudioFixtures.h"

#include <QCoreApplication>
#include <QTemporaryDir>
#include <juce_audio_formats/juce_audio_formats.h>
#include <chrono>
#include <cmath>
#include <iostream>
#include <thread>

namespace {
bool require(bool v, const char* m) { if (!v) std::cerr << "FAIL: " << m << '\n'; return v; }
bool writeWave(const QString& path, double sr, int channels, int samples)
{
    juce::WavAudioFormat f;
    auto fs = std::make_unique<juce::FileOutputStream>(juce::File(path.toStdString()));
    if (!fs->openedOk()) return false;
    std::unique_ptr<juce::OutputStream> stream = std::move(fs);
    auto w = f.createWriterFor(stream, juce::AudioFormatWriterOptions{}.withSampleRate(sr)
        .withNumChannels(channels).withBitsPerSample(16));
    if (!w) return false;
    juce::AudioBuffer<float> b(channels, samples);
    for (int ch = 0; ch < channels; ++ch)
        for (int i = 0; i < samples; ++i)
            b.setSample(ch, i, static_cast<float>(0.2 * std::sin(2 * juce::MathConstants<double>::pi * (220 + ch * 100) * i / sr)));
    return w->writeFromAudioSampleBuffer(b, 0, samples);
}
bool waitPages(AudioPageCache& c, const AudioCacheHandle& h)
{
    c.requestRange(h, 0, h.pageCount() - 1, AudioCachePriority::PlaybackReadAhead);
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < until) {
        bool ready = true;
        for (int p = 0; p < h.pageCount(); ++p) ready &= static_cast<bool>(c.tryGetPage(h, p));
        if (ready) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}
bool waitPage(AudioPageCache& cache, const AudioCacheHandle& handle, std::int64_t pageIndex)
{
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < until) {
        if (cache.tryGetPage(handle, pageIndex))
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}
bool finite(const juce::AudioBuffer<float>& b) {
    for (int c=0;c<b.getNumChannels();++c) for(int i=0;i<b.getNumSamples();++i)
        if(!std::isfinite(b.getSample(c,i))) return false; return true;
}

bool checkStemPlayback(AudioPageCache& cache, const AudioCacheHandle& handle,
                       const AudioCacheHandle& otherHandle)
{
    using namespace brockdj::stems;
    bool ok = true;
    auto data = makeHalfVocalStemData(cache, handle);
    if (!require(static_cast<bool>(data), "stem playback fixture is resident"))
        return false;
    StemMixState state;
    state.publish(data);
    CachedPlaybackAudioSource reference(cache, handle), stemmed(cache, handle);
    stemmed.setStemMixState(&state);
    reference.setNextReadPosition(6000);
    stemmed.setNextReadPosition(6000);
    juce::AudioBuffer<float> original(2, 512), output(2, 512);
    const auto render = [&] {
        reference.getNextAudioBlock({&original, 0, 512});
        stemmed.getNextAudioBlock({&output, 0, 512});
    };
    const auto differsFrom = [&](float ratio, float tolerance) {
        for (int channel = 0; channel < 2; ++channel)
            for (int i = 0; i < 512; ++i)
                if (std::abs(output.getSample(channel, i)
                             - ratio * original.getSample(channel, i)) > tolerance)
                    return true;
        return false;
    };

    render();
    ok &= require(!differsFrom(1.0f, 0.0f), "unity stems preserve normal playback bit-for-bit");
    state.setGain(Stem::Vocals, 0.0f);
    render();
    ok &= require(std::abs(output.getSample(0, 0) - original.getSample(0, 0)) < 0.001f,
                  "normal playback starts a stem mute without a jump");
    render();
    render();
    ok &= require(!differsFrom(0.5f, 0.00004f), "vocal mute removes vocals in normal playback");

    state.resetGains();
    state.toggleEffect(2, 0.2, 0.0);
    reference.setNextReadPosition(24000);
    stemmed.setNextReadPosition(24000);
    render(); render(); render();
    ok &= require(!differsFrom(0.5f, 0.00004f),
                  "instrumental brake leaves vocals playing through the real cached audio callback");
    state.resetGains();
    render(); render(); render();
    ok &= require(!differsFrom(1.0f, 0.0f), "disabling stem FX restores the original callback audio");
    state.setGain(Stem::Vocals, 0.0f);
    render(); render(); render();

    for (auto* source : {&reference, &stemmed}) {
        source->setLoopRangeSamples(15000, 16000, 48000);
        source->setReverse(true);
        source->setCommandedReadPosition(15020);
    }
    render();
    ok &= require(!differsFrom(0.5f, 0.00004f), "stem mute follows reverse loop wrapping");

    auto partial = makeHalfVocalStemData(cache, handle, false);
    if (!require(static_cast<bool>(partial), "partial stem fixture is resident"))
        return false;
    partial->markFinal(0, kReadyBlockSamples);
    state.publish(partial);
    for (auto* source : {&reference, &stemmed}) {
        source->clearLoopRangeSamples();
        source->setReverse(false);
        source->setNextReadPosition(12000);
    }
    render();
    ok &= require(!differsFrom(0.0f, 0.0f), "unready regions keep muted vocals out of playback");

    partial->markFinal(kReadyBlockSamples, handle.lengthInSamples());
    render();
    render();
    render();
    ok &= require(!differsFrom(0.5f, 0.00004f),
                  "finishing live separation restores the selected mute without another gain edit");
    for (int block = 0; block < 20; ++block) {
        render();
        ok &= require(!differsFrom(0.5f, 0.00004f),
                      "completed live stems remain audible across readiness blocks");
    }

    if (!require(waitPages(cache, otherHandle), "other track pages are resident"))
        return false;
    CachedPlaybackAudioSource otherReference(cache, otherHandle), otherStemmed(cache, otherHandle);
    otherStemmed.setStemMixState(&state);
    const auto renderOther = [&] {
        otherReference.getNextAudioBlock({&original, 0, 512});
        otherStemmed.getNextAudioBlock({&output, 0, 512});
    };
    for (int block = 0; block < 3; ++block)
        renderOther();
    ok &= require(original.getMagnitude(0, 512) > 0.0f, "other track reference is audible");
    ok &= require(!differsFrom(0.0f, 0.0f), "foreign stem samples are ignored without bypassing the deck mute");
    state.resetGains();
    for (int block = 0; block < 3; ++block)
        renderOther();
    ok &= require(original.getMagnitude(0, 512) > 0.0f && !differsFrom(1.0f, 0.0f),
                  "resetting the deck mute restores the other track's original mix");
    return ok;
}
}

static_assert(noexcept(std::declval<CachedPlaybackAudioSource&>().getNextAudioBlock(
    std::declval<const juce::AudioSourceChannelInfo&>())));

static bool testOverviewSeek(const QTemporaryDir& dir)
{
    const QString path = dir.filePath("overview.wav");
    constexpr auto pageSize = AudioPage::kSamplesPerChannel;
    if (!require(writeWave(path, 48000, 2, 40 * pageSize), "distant overview fixture"))
        return false;
    AudioPageCache cache(16 * 1024 * 1024);
    const auto handle = cache.openTrack({path});
    CachedPlaybackAudioSource source(cache, handle);
    bool ok = require(!source.prepareOverviewSeek(10 * pageSize, false, false),
                      "drag starts warming a cold target");
    ok &= require(waitPage(cache, handle, 10), "drag warms PCM before release");
    ok &= require(source.getNextReadPosition() == 0, "drag does not move the playback cursor");
    constexpr auto finalTarget = 28 * pageSize - 8;
    ok &= require(!source.prepareOverviewSeek(finalTarget, true, false),
                  "cold release is not ready to switch playback");
    ok &= require(cache.waitForPageRange(handle, 27, 29, std::chrono::seconds(5)),
                  "release warms the latest target and its forward window");
    ok &= require(source.prepareOverviewSeek(finalTarget, true, false)
                      && source.getNextReadPosition() == 0,
                  "ready target leaves the cursor alone until the transport seeks");
    juce::AudioBuffer<float> output(2, 512);
    source.setCommandedReadPosition(finalTarget);
    source.getNextAudioBlock({&output, 0, 512});
    ok &= require(source.cacheStats().starvationBlocks == 0
                      && output.getMagnitude(0, 512) > 0.1f
                      && source.getNextReadPosition() == finalTarget + 512,
                  "first audio block after release crosses the page boundary without a cache gap");
    return ok;
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv); bool ok = true; QTemporaryDir dir;
    if (app.arguments().contains(QStringLiteral("--overview-seek")))
        return testOverviewSeek(dir) ? 0 : 1;
    const QString stereo = dir.filePath("stereo.wav"), mono = dir.filePath("mono.wav");
    const QString highRate = dir.filePath("96k.wav"), ultraRate = dir.filePath("192k.wav");
    ok &= require(writeWave(stereo, 48000, 2, 50000), "stereo fixture");
    ok &= require(writeWave(mono, 44100, 1, 17000), "mono fixture");
    ok &= require(writeWave(highRate, 96000, 2, 17000), "96 kHz fixture");
    ok &= require(writeWave(ultraRate, 192000, 2, 17000), "192 kHz fixture");
    AudioPageCache cache(16 * 1024 * 1024);
    auto h = cache.openTrack({stereo});
    ok &= require(waitPages(cache, h), "pages ready");
    CachedPlaybackAudioSource source(cache, h);
    source.prepareToPlay(8192, 48000);
    for (int size : {64,128,256,512,1024,2048,4096,8192}) {
        juce::AudioBuffer<float> out(2, size); source.getNextAudioBlock({&out,0,size});
        ok &= require(finite(out), "forward blocks finite");
    }
    source.setNextReadPosition(16380);
    juce::AudioBuffer<float> cross(2, 8192); source.getNextAudioBlock({&cross,0,8192});
    ok &= require(source.getNextReadPosition() == 16380 + 8192, "cross-page position advances");
    source.setReverse(true); source.setCommandedReadPosition(20000); source.getNextAudioBlock({&cross,0,8192});
    ok &= require(source.getNextReadPosition() == 20000 - 8192, "reverse position retreats");
    source.setLoopRangeSamples(16000, 17000, 48000); source.setReverse(false);
    source.setNextReadPosition(16950); source.getNextAudioBlock({&cross,0,8192});
    ok &= require(source.getNextReadPosition() >= 16000 && source.getNextReadPosition() < 17000,
                  "forward loop wraps");
    source.setReverse(true); source.setCommandedReadPosition(16010); source.getNextAudioBlock({&cross,0,8192});
    ok &= require(source.getNextReadPosition() >= 16000 && source.getNextReadPosition() < 17000,
                  "reverse loop wraps");

    auto hm = cache.openTrack({mono}); ok &= require(waitPages(cache, hm), "mono ready");
    ok &= checkStemPlayback(cache, h, hm);
    CachedPlaybackAudioSource monoSource(cache, hm); juce::AudioBuffer<float> mo(2,512);
    monoSource.getNextAudioBlock({&mo,0,512}); ok &= require(finite(mo), "mono to stereo finite");
    for (const auto& path : {highRate, ultraRate}) {
        auto rateHandle = cache.openTrack({path});
        ok &= require(waitPages(cache, rateHandle), "high-rate pages ready");
        CachedPlaybackAudioSource rateSource(cache, rateHandle);
        rateSource.getNextAudioBlock({&mo,0,512});
        ok &= require(finite(mo), "high-rate playback finite");
        cache.releaseTrack(rateHandle);
    }

    AudioPageCache missCache(16 * 1024 * 1024); auto missH = missCache.openTrack({stereo});
    CachedPlaybackAudioSource miss(missCache, missH); cross.clear(); miss.getNextAudioBlock({&cross,0,8192});
    ok &= require(finite(cross) && miss.cacheStats().starvationBlocks > 0, "miss fades without I/O");
    ok &= require(waitPages(missCache, missH), "miss requests decode asynchronously");
    miss.setNextReadPosition(0); miss.getNextAudioBlock({&cross,0,8192});
    ok &= require(miss.cacheStats().recoveryEvents > 0, "recovery fades in");

    AudioPageCache seekCache(16 * 1024 * 1024);
    auto seekHandle = seekCache.openTrack({stereo});
    CachedPlaybackAudioSource seekSource(seekCache, seekHandle);
    constexpr juce::int64 seekTarget = AudioPage::kSamplesPerChannel * 2 + 128;
    seekSource.prefetchForSeek(seekTarget);
    ok &= require(waitPage(seekCache, seekHandle, 2),
                  "control-thread seek prefetch must warm the destination page");
    seekSource.setCommandedReadPosition(seekTarget);
    seekSource.getNextAudioBlock({&mo, 0, 512});
    ok &= require(seekSource.cacheStats().starvationBlocks == 0,
                  "prefetched mid-track cue must start without cache starvation");

    auto shared = cache.openTrack({stereo});
    ok &= require(shared.id() == h.id(), "two decks share cache entry");
    cache.releaseTrack(shared);
    ok &= require(source.cacheStats().diskReadsFromAudioThread == 0, "no RT disk reads");
    ok &= require(source.cacheStats().decoderCallsFromAudioThread == 0, "no RT decoder calls");

    source.setReverse(false); source.setNextReadPosition(-100);
    ok &= require(source.getNextReadPosition() == 0, "pre-roll clamps to zero");
    source.setLooping(false); source.setNextReadPosition(h.lengthInSamples()-100);
    source.getNextAudioBlock({&cross,0,8192});
    ok &= require(source.getNextReadPosition() == h.lengthInSamples(), "track end clamps");

    if (qEnvironmentVariableIsSet("BROCKDJ_PLAYBACK_BENCHMARK")) {
        source.setNextReadPosition(0); const auto start=std::chrono::steady_clock::now();
        for(int i=0;i<1000;++i){ source.setNextReadPosition((i*512)%40000); source.getNextAudioBlock({&mo,0,512}); }
        std::cout << "cached playback 512-block us=" << std::chrono::duration<double,std::micro>(
            std::chrono::steady_clock::now()-start).count()/1000 << '\n';
    }
    return ok ? 0 : 1;
}
