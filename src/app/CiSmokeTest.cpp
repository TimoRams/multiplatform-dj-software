#include "deck/DjEngine.h"
#include "deck/sync/DeckSync.h"
#include "audio/AudioEngine.h"
#include "waveform/WaveformAnalyzer.h"
#include "waveform/WaveformCache.h"
#include "audio/formats/AudioFormats.h"
#include "audio/SamplerController.h"
#include "app/AutomixController.h"
#include "app/MixerControl.h"
#include "audio/RenderModeRouter.h"
#include "audio/device/AudioDeviceService.h"
#include "audio/cache/AudioPageCache.h"
#include "ApplicationBootstrap.h"
#include "controllers/flx10/Flx10ControllerIdentity.h"
#include "domain/TrackData.h"
#include "fx/FxManager.h"
#include "app/ControlClock.h"
#include "app/SettingsManager.h"
#include "library/LibraryDatabase.h"
#include "library/LibraryFolderSync.h"
#include "library/LibraryAnalysisManager.h"
#include "library/LibraryPreviewPlayer.h"
#include "library/LibraryTableModel.h"
#include "stems/StemTrackData.h"
#include "stems/StemSeparationService.h"
#include "stems/Utf8Path.h"
#include "waveform/render/ScrollingWaveformItem.h"
#include <QThread>
#include <QElapsedTimer>
#include "controllers/midi/MidiControllerManager.h"
#include "controllers/midi/ParameterStore.h"

#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QGuiApplication>
#include <QMetaProperty>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QProcess>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QUrl>
#include <QStandardPaths>
#include <QtGlobal>
#include <cmath>
#include <algorithm>
#include <cstdio>
#include <memory>

namespace {
class SmokeStemInference final : public brockdj::stems::StemInference
{
public:
    bool separate(const float*, const float*, float* output, std::string&) override
    {
        std::fill_n(output, kModelStems * 2 * kWindow, 0.0f);
        return true;
    }
};

int fail(const QString& message)
{
    std::fprintf(stderr, "[ci-smoke] %s\n", qPrintable(message));
    return 1;
}

bool testM4aAudio(const QString& fixtures, QString& error)
{
    if (fixtures.isEmpty()) return true;
    const auto require = [&](bool ok, const QString& message) {
        if (!ok) error = message;
        return ok;
    };
    QTemporaryDir directory;
    if (!require(directory.isValid(), "Cannot create M4A test directory")) return false;
    juce::AudioFormatManager formats;
    brockdj::audio::registerAudioFormats(formats);
    AudioPageCache cache(4 * 1024 * 1024);
    ControlClock clock;
    const auto routing = std::array{AudioEngine::masterFirstChannel(), AudioEngine::boothFirstChannel(),
                                    AudioEngine::headphonesFirstChannel()};
    const auto restoreRouting = qScopeGuard([&] { AudioEngine::setOutputRouting(routing[0], routing[1], routing[2]); });
    AudioEngine::setOutputRouting(1, 0, 3);
    LibraryPreviewPlayer player(clock, cache);
    player.prepareToPlay(512, 48000);
    constexpr int expectedSamples = 112137;
    constexpr int rate = 48000;
    for (const auto& fixture : {QStringLiteral("stereo-aac.m4a"), QStringLiteral("stereo-alac.m4a")}) {
        const bool lossless = fixture.contains(QLatin1String("alac"));
        const auto path = directory.filePath(QStringLiteral("M4A \u00dcberpr\u00fcfung ") + fixture.toUpper());
        if (!require(QFile::copy(QDir(fixtures).filePath(fixture), path), "M4A fixture unavailable: " + fixture))
            return false;
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(juce::File(path.toStdString())));
        if (!require(reader && reader->numChannels == 2 && reader->sampleRate == rate
                     && std::abs(reader->lengthInSamples - expectedSamples) <= (lossless ? 0 : 1024),
                     "M4A stereo, sample rate or duration is incorrect: " + fixture)) return false;

        const int length = static_cast<int>(reader->lengthInSamples);
        juce::AudioBuffer<float> pcm(2, length);
        for (int first = 0; first < length; first += 4093) {
            if (!require(reader->read(&pcm, first, std::min(4093, length - first), first, true, true),
                         "Sequential M4A read failed: " + fixture)) return false;
        }
        double errorSum = 0;
        for (int i = 2048; i < 8192; ++i) {
            const double t = double(i) / rate;
            const double expected = 0.37 * std::sin(juce::MathConstants<double>::twoPi * (173 * t + 8 * t * t))
                + 0.10 * std::sin(juce::MathConstants<double>::twoPi * 719 * t);
            const double delta = pcm.getSample(0, i) - expected;
            errorSum += delta * delta;
        }
        const double rmsError = std::sqrt(errorSum / (8192 - 2048));
        if (!require(pcm.getMagnitude(1, 0, length) > 0.15f && rmsError < (lossless ? 2e-6 : 0.075),
                     QStringLiteral("M4A PCM mismatch for %1 (RMS error %2)").arg(fixture).arg(rmsError)))
            return false;

        // Playback pages and analysis can seek in either direction and can
        // request blocks crossing codec frame boundaries or the end of a file.
        juce::AudioBuffer<float> page(2, 257);
        for (const int seek : {71113, 13001, 1024, 42091, length - 125, length + 4096}) {
            if (!require(reader->read(&page, 0, page.getNumSamples(), seek, true, true),
                         QStringLiteral("Cannot seek M4A %1 to %2").arg(fixture).arg(seek))) return false;
            double sum = 0;
            for (int channel = 0; channel < 2; ++channel) {
                for (int i = 0; i < page.getNumSamples(); ++i) {
                    const float expected = seek + i < length ? pcm.getSample(channel, seek + i) : 0.f;
                    const double delta = page.getSample(channel, i) - expected;
                    sum += delta * delta;
                }
            }
            if (!require(std::sqrt(sum / (2 * page.getNumSamples())) < (lossless ? 1e-7 : 0.045),
                         QStringLiteral("M4A seek disagrees with sequential PCM for %1 at %2").arg(fixture).arg(seek)))
                return false;
        }

        const auto track = cache.openTrack({path});
        if (!require(track.isValid() && cache.requestPage(track, 2, AudioCachePriority::PlaybackReadAhead)
                     && cache.waitForPageRange(track, 2, 2, std::chrono::seconds(3)), "M4A playback cache failed: " + fixture))
            return false;
        {
            const auto cached = cache.tryGetPage(track, 2);
            if (!require(cached && cached->channelCount == 2 && cached->validSampleCount > 0
                         && std::abs(cached->channelData(0)[0] - pcm.getSample(0, int(cached->firstSample))) < 0.06f,
                         "M4A playback cache did not receive aligned audio")) return false;
        }

        player.preview(path);
        QElapsedTimer timer;
        timer.start();
        while (!player.isPlaying() && player.error().isEmpty() && timer.elapsed() < 3000) {
            QCoreApplication::processEvents();
            QThread::msleep(1);
        }
        if (!require(player.isPlaying() && player.durationSec() > 2.0,
                     QStringLiteral("Library preview failed to load %1. %2").arg(fixture, player.error())))
            return false;
        player.stop();
        cache.releaseTrack(track, AudioCacheReleaseMode::WaitForReader);
    }

    QFile damaged(directory.filePath(QStringLiteral("corrupt.m4a")));
    if (!require(damaged.open(QIODevice::WriteOnly) && damaged.write("missing MP4 atoms") > 0,
                 "Could not create corrupt M4A test")) return false;
    damaged.close();
    std::unique_ptr<juce::AudioFormatReader> badReader(
        formats.createReaderFor(juce::File(damaged.fileName().toStdString())));
    return require(!badReader, "Corrupt M4A file was accepted");
}

bool testLiveDeckFeatures(QString& error)
{
    QTemporaryDir directory;
    auto& settings = SettingsManager::getInstance();
    juce::PropertiesFile::Options options;
    options.applicationName = "live-deck-test"; options.filenameSuffix = ".xml";
    options.folderName = directory.path().toStdString(); options.osxLibrarySubFolder = "Application Support";
    settings.getAppProperties().setStorageParameters(options);
    settings.setLoadLock(true); settings.setAutoCueEnabled(false);
    SetRecorder fixture;
    fixture.configure(48000);
    if (!fixture.startRecording(directory.path())) { error = fixture.error(); return false; }
    juce::AudioBuffer<float> tone(2, 512);
    for (int ch = 0; ch < 2; ++ch) juce::FloatVectorOperations::fill(tone.getWritePointer(ch), 0.1f, 512);
    for (int i = 0; i < 192; ++i) fixture.capture(tone, 512);
    fixture.stopRecording();
    if (!fixture.error().isEmpty()) { error = fixture.error(); return false; }
    LibraryDatabase database;
    if (!database.open()) { error = "live feature database failed to open"; return false; }
    AudioDeviceService devices;
    AudioPageCache cache(32 * 1024 * 1024);
    AudioEngine bus(cache);
    ControlClock clock;
    engine::sync::SyncCoordinator sync;
    bus.prepareToPlay(512, 48000);
    bool ok = true;
    const auto require = [&](bool condition, const char* message) {
        if (!condition && ok) {
            error = QString::fromLatin1(message);
            ok = false;
        }
        return condition;
    };
    require(!database.lastManualBackupTime().isValid(),
            "a new library must not report a manual backup from its mirrors");
    {
        const int master = AudioEngine::masterFirstChannel();
        const int booth = AudioEngine::boothFirstChannel();
        const int headphones = AudioEngine::headphonesFirstChannel();
        AudioEngine::setOutputRouting(1, 3, 5);
        juce::AudioBuffer<float> output(6, 512);
        std::array<float, 512> microphone;
        microphone.fill(0.2f);
        AudioEngine::setMicrophone(1.0f, false, false, false, false);
        bus.renderWithMicrophone({&output, 0, 512}, microphone.data());
        require(output.getMagnitude(0, 0, 512) > 0.19f
                    && output.getMagnitude(2, 0, 512) < 1e-6f,
                "Microphone must reach Master independently of Booth");
        AudioEngine::setMicrophone(1.0f, false, true, true, false);
        bus.renderWithMicrophone({&output, 0, 512}, microphone.data());
        require(output.getMagnitude(2, 0, 512) > 0.19f,
                "Enabling the microphone Booth route must pass input");
        AudioEngine::setMicrophone(1.0f, true, false, false, false);
        bus.renderWithMicrophone({&output, 0, 512}, microphone.data());
        require(output.getMagnitude(0, 0, 512) < 1e-6f,
                "Muted microphone must stay silent");
        bus.renderWithMicrophone({&output, 0, 512}, nullptr);
        require(AudioEngine::microphonePeak() == 0.0f,
                "Missing microphone input must reset the meter");
        AudioEngine::setOutputRouting(master, booth, headphones);
    }
    const auto wait = [&](auto predicate) {
        QElapsedTimer timer; timer.start();
        while (!predicate() && timer.elapsed() < 8000) { QCoreApplication::processEvents(); QThread::msleep(1); }
        return predicate();
    };
    {
        const QString first = directory.filePath(QStringLiteral("autoplay-z-first.wav"));
        const QString second = directory.filePath(QStringLiteral("autoplay-a-second.wav"));
        const QString ignored = directory.filePath(QStringLiteral("unrelated.wav"));
        const QString missing = directory.filePath(QStringLiteral("autoplay-missing.wav"));
        if (!require(QFile::copy(fixture.filePath(), first) && QFile::copy(fixture.filePath(), second)
                     && database.addTrack("autoplay-first", "Autoplay Z", "Test artist", 2, first)
                     && database.addTrack("autoplay-second", "Autoplay A", "Test artist", 2, second)
                     && database.addTrack("autoplay-missing", "Autoplay M", "Test artist", 2, missing)
                     && database.addTrack("unrelated", "Unrelated", "Test artist", 2, ignored),
                     "Auto Play fixtures could not be created"))
            return false;
        LibraryTableModel model;
        model.setDatabase(&database);
        model.setFilterText(QStringLiteral("autoplay"));
        model.setSort(QStringLiteral("title"), false);
        if (!require(wait([&] { return model.rowCount() == 3 && model.filePathAtRow(0) == first; }),
                     "Auto Play did not see the filtered descending library order")) {
            error += QStringLiteral(" (count=%1, first=%2)").arg(model.rowCount()).arg(model.filePathAtRow(0));
            return false;
        }
        AudioPageCache automixCache(32 * 1024 * 1024);
        AudioEngine automixBus(automixCache);
        ControlClock automixClock;
        engine::sync::SyncCoordinator automixSync;
        automixBus.prepareToPlay(512, 48000);
        DjEngine a(devices, automixCache, automixBus.deck(0), automixClock, automixSync, 0);
        DjEngine b(devices, automixCache, automixBus.deck(1), automixClock, automixSync, 1);
        const auto shutdownDecks = qScopeGuard([&] {
            a.prepareForShutdown();
            b.prepareForShutdown();
            automixBus.releaseResources();
            a.releaseTransportReaders();
            b.releaseTransportReaders();
        });
        ParameterStore parameters;
        MixerControl mixer;
        mixer.setDecks(&a, &b, nullptr, nullptr);
        mixer.attachParameterStore(&parameters);
        mixer.setCrossfaderAssignment("deckB", "T");
        bool incomingLoaded = false;
        double incomingBpmAtPlay = 0.0;
        AutomixController autoplay;
        autoplay.attach(&a, &b, &mixer, &database, nullptr);
        QObject::connect(&b, &DjEngine::trackLoaded, &autoplay, [&] {
            incomingLoaded = b.trackFilePath() == second;
        });
        if (!require(autoplay.startVisibleList(model.playbackRows(), -1), "Auto Play did not enable"))
            return false;
        model.setSort(QStringLiteral("title"), true);   // Must not reorder a running session.
        autoplay.stopAutomaticTicksForTesting();
        if (!require(wait([&] {
                         if (!incomingLoaded) autoplay.tick();
                         return a.isPlaying() && incomingLoaded;
                     })
                        && a.trackFilePath() == first && mixer.crossfaderLocked(),
                     "Auto Play did not start in the captured order, preload or skip the missing file"))
            return false;
        const auto crossfaderPosition = [&] { return mixer.crossfaderState().value("position").toFloat(); };
        const float initial = crossfaderPosition();
        mixer.setCrossfaderPosition(0.7f);
        parameters.setParameter(QStringLiteral("crossfader"), 0.9f);
        if (!require(crossfaderPosition() == initial, "Manual UI or MIDI moved the locked crossfader"))
            return false;
        a.getTrackData()->setBpmData(120.0, 0, 48000);
        b.getTrackData()->setBpmData(112.0, 0, 48000);
        a.setTempoPercent(5.0);
        QObject::connect(&b, &DjEngine::playingChanged, &autoplay, [&] {
            if (b.isPlaying())
                incomingBpmAtPlay = b.getCurrentBpm();
        });
        a.setPosition(0.0);
        autoplay.mixNow();
        autoplay.tick();
        if (!require(autoplay.state() == QStringLiteral("mixing") && b.isPlaying()
                        && std::abs(incomingBpmAtPlay - 126.0) < 0.001,
                     "Auto Play did not match the incoming BPM before playback"))
            return false;
        a.setPosition(0.75);
        autoplay.tick();
        if (!require(b.getCurrentBpm() > 112.0 && b.getCurrentBpm() < 126.0
                        && std::abs(a.getCurrentBpm() - 126.0) < 0.001,
                     "Auto Play did not ease the incoming tempo back while holding outgoing BPM"))
            return false;
        a.setPosition(1.0);
        autoplay.tick();
        if (!require(autoplay.currentDeck() == QStringLiteral("B") && b.isPlaying()
                        && !a.isPlaying() && crossfaderPosition() == 1.0f
                        && std::abs(b.getCurrentBpm() - 112.0) < 0.001,
                     "Auto Play did not finish its transition at the outgoing endpoint"))
            return false;
        b.setPosition(1.0);
        autoplay.tick();
        autoplay.tick();
        require(!autoplay.enabled() && !mixer.crossfaderLocked() && !b.isPlaying()
                    && mixer.crossfaderState().value("assignB").toString() == QStringLiteral("T"),
                "Auto Play must stop at the end of the list and restore manual routing");
        parameters.setParameter(QStringLiteral("crossfader"), 0.75f);
        require(crossfaderPosition() == 0.5f, "MIDI crossfader input stayed locked after Auto Play");
        mixer.setCrossfaderAssignment("deckB", "B");
        mixer.setCrossfaderPosition(0.0f);
    }
    {
        const QString id = QStringLiteral("relink-fixture");
        const QString oldPath = directory.filePath(QStringLiteral("missing track.wav"));
        const QString replacement = directory.filePath(QStringLiteral("restored # track.wav"));
        const bool fixtureReady = QFile::copy(fixture.filePath(), replacement)
            && database.addTrack(id, QStringLiteral("Moved track"), QStringLiteral("Test artist"), 2, oldPath);
        if (!require(fixtureReady, "local track repair fixture creation failed"))
            return false;
        const QUrl fileUrl = QUrl::fromLocalFile(replacement);
        require(database.relinkTrackFile(id, oldPath, fileUrl.toString())
                    && wait([&] { return database.trackIdForFilePath(replacement) == id; })
                    && database.trackIdForFilePath(oldPath).isEmpty(),
                "local track repair must update the path while preserving the track ID");
        const QString corrupt = directory.filePath(QStringLiteral("unreadable.wav"));
        QFile invalid(corrupt);
        if (invalid.open(QIODevice::WriteOnly))
            invalid.write("not audio");
        invalid.close();
        require(database.relinkTrackFile(id, replacement, QUrl::fromLocalFile(corrupt).toString())
                    && wait([&] { return !database.healthBusy(); })
                    && database.trackIdForFilePath(replacement) == id
                    && database.trackIdForFilePath(corrupt).isEmpty(),
                "local track repair must reject unreadable audio and keep the previous path");
    }
    {
        DjEngine deck(devices, cache, bus.deck(0), clock, sync, 0);
        QQmlEngine progressEngine;
        progressEngine.rootContext()->setContextProperty(QStringLiteral("deckUnderTest"), &deck);
        QQmlComponent progressComponent(&progressEngine);
        progressComponent.setData(R"(
            import QtQml
            QtObject {
                readonly property bool analyzing: deckUnderTest.trackData.analyzing
                readonly property real analysisProgress: deckUnderTest.trackData.analysisProgress
                readonly property int stemsState: deckUnderTest.stemsState
                readonly property real stemsProgress: deckUnderTest.stemsProgress
            }
        )", QUrl());
        std::unique_ptr<QObject> progressProbe(progressComponent.create());
        if (!progressProbe) {
            error = QStringLiteral("deck progress QML probe failed: %1")
                        .arg(progressComponent.errorString());
            return false;
        }
        deck.getTrackData()->reportAnalysisProgress(0.42, true);
        QCoreApplication::processEvents();
        require(progressProbe->property("analyzing").toBool()
                    && std::abs(progressProbe->property("analysisProgress").toDouble() - 0.42) < 1e-9,
                "QML did not receive the live deck analysis progress");
        deck.getTrackData()->reportAnalysisProgress(1.0, false);
        QCoreApplication::processEvents();
        require(!progressProbe->property("analyzing").toBool()
                    && progressProbe->property("analysisProgress").toDouble() == 1.0
                    && progressProbe->property("stemsState").toInt() == deck.stemsState()
                    && progressProbe->property("stemsProgress").toDouble() == deck.stemsProgress(),
                "QML did not receive completed analysis or initial stem state");
        deck.setLibraryDatabase(&database);
        deck.loadTrack(fixture.filePath());
        if (!require(wait([&] { return deck.hasTrack(); }), "local deck fixture did not load")) return false;
        if (qEnvironmentVariableIsSet("BROCKDJ_SMOKE_WAVEFORM_CAPTURE")) {
            QQuickWindow window;
            window.resize(480, 160);
            window.setColor(Qt::black);
            auto* clip = new QQuickItem(window.contentItem());
            clip->setSize(QSizeF(480, 160));
            clip->setClip(true);
            auto* waveform = new ScrollingWaveformItem(clip);
            waveform->setSize(QSizeF(480, 160));
            waveform->setEngine(&deck);
            TrackData::BeatMarker downbeat;
            downbeat.positionSec = 0.0;
            downbeat.isDownbeat = true;
            downbeat.beatInBar = 1;
            deck.getTrackData()->publishWaveformOverview(256, 128,
                                                          QVector<TrackData::RgbWaveformFrame>(32));
            window.show();
            const auto checkNumbers = [&](const std::vector<TrackData::BeatMarker>& grid,
                                          const char* failure) {
                deck.getTrackData()->setBpmData(120.0, 0, 48000, grid);
                for (const bool split : {false, true}) {
                    clip->setHeight(split ? 80 : 160);
                    waveform->setClipUpperHalf(split);
                    if (!require(wait([&] {
                        waveform->requestUpdate();
                        const auto capture = window.grabWindow();
                        if (capture.isNull())
                            return false;
                        const double scale = capture.width() / 480.0;
                        const double bottom = clip->height();
                        return std::all_of(grid.begin(), grid.end(), [&](const auto& beat) {
                            const double markerX = waveform->width() * waveform->playheadPosition()
                                + beat.positionSec * waveform->effectivePixelsPerSecond();
                            for (int y = int((bottom - 16) * scale); y < int((bottom - 2) * scale); ++y) {
                                for (int x = int((markerX - 32) * scale); x < int((markerX - 4) * scale); ++x) {
                                    const auto pixel = capture.pixelColor(x, y);
                                    if (pixel.red() > 230 && pixel.green() > 230 && pixel.blue() > 230)
                                        return true;
                                }
                            }
                            return false;
                        });
                    }), failure)) return false;
                }
                return true;
            };
            waveform->setPixelsPerPoint(2.0f);
            downbeat.barNumber = 1;
            auto secondDownbeat = downbeat;
            secondDownbeat.positionSec = 96.0 / waveform->effectivePixelsPerSecond();
            secondDownbeat.barNumber = 49;
            if (!checkNumbers({downbeat, secondDownbeat}, "bar one or colliding bar number did not render"))
                return false;
            waveform->setPixelsPerPoint(0.006f);
            downbeat.barNumber = 2;
            if (!checkNumbers({downbeat}, "sparse bar number did not render at wide zoom"))
                return false;
            downbeat.barNumber = -1;
            waveform->setPixelsPerPoint(2.0f);
            secondDownbeat.barNumber = 1;
            if (!checkNumbers({secondDownbeat}, "next positive bar label did not render"))
                return false;
            deck.getTrackData()->setBpmData(120.0, 0, 48000, {downbeat, secondDownbeat});
            if (!require(wait([&] {
                    const auto labels = waveform->beatLabels();
                    return labels.size() == 1 && labels.front().toMap().value("text") == QStringLiteral("1");
                }), "nonpositive bars must not be exposed as timeline numbers"))
                return false;
        }
        {
            LibraryPreviewPlayer preview(clock, cache);
            preview.prepareToPlay(512, 44100);
            const int master = AudioEngine::masterFirstChannel();
            const int booth = AudioEngine::boothFirstChannel();
            const int headphones = AudioEngine::headphonesFirstChannel();
            AudioEngine::setOutputRouting(1, 3, 5);
            const double deckPosition = deck.getPosition();
            const auto cancelled = preview.beginMomentaryPreview(fixture.filePath(), 0.25);
            preview.endMomentaryPreview(cancelled);
            const auto current = preview.beginMomentaryPreview(fixture.filePath(), 0.5);
            preview.endMomentaryPreview(cancelled);
            require(current > cancelled && wait([&] { return preview.isPlaying(); })
                        && std::abs(preview.progress() - 0.5) < 1e-5,
                    "momentary preview must follow the current request and selected track position");
            require(preview.destination() == AuxAudioDestination::Headphones
                        && std::abs(deck.getPosition() - deckPosition) < 1e-5,
                    "momentary preview must leave the main transport untouched");
            juce::AudioBuffer<float> headphoneBuffer(2, 512);
            juce::AudioBuffer<float> scratch(2, 512);
            headphoneBuffer.clear();
            const double startPosition = preview.positionSec();
            preview.mixIntoOutputs(headphoneBuffer, scratch, 0, 512);
            require(std::abs(preview.positionSec() - startPosition - 512.0 / 44100.0) < 0.0002,
                    "preview position must advance at the headphone device rate");
            preview.endMomentaryPreview(current);
            require(!preview.isPlaying(), "releasing momentary preview must stop it");
            AudioEngine::setOutputRouting(master, booth, headphones);
        }
        {
            const int master = AudioEngine::masterFirstChannel();
            const int booth = AudioEngine::boothFirstChannel();
            const int headphones = AudioEngine::headphonesFirstChannel();
            AudioEngine::setOutputRouting(1, 3, 5);
            AudioEngine::setMasterVolume(1.0f);
            deck.setVolume(0.0);
            deck.setLibraryPlayback(true);
            deck.play();
            juce::AudioBuffer<float> output(6, 512);
            for (int block = 0; block < 8; ++block)
                bus.getNextAudioBlock({&output, 0, 512});
            const double libraryPosition = deck.getPosition();
            require(libraryPosition > 0.04 && output.getMagnitude(0, 0, 512) > 0.09f
                        && output.getMagnitude(2, 0, 512) < 1e-6f,
                    "Library Deck 1 must play through Master with the channel fader down");
            deck.setLibraryPlayback(false);
            for (int block = 0; block < 8; ++block)
                bus.getNextAudioBlock({&output, 0, 512});
            require(deck.hasTrack() && deck.isPlaying() && deck.getPosition() > libraryPosition
                        && output.getMagnitude(0, 0, 512) < 1e-6f,
                    "returning to Performance must preserve the playing deck and restore the mixer");
            deck.pause();
            deck.setPosition(0.0f);
            deck.setVolume(1.0);
            AudioEngine::setOutputRouting(master, booth, headphones);
        }
        const QString samplerDirectory = directory.filePath("Sampler");
        const QString sourceSample = directory.filePath("sample-source.wav");
        require(QFile::copy(fixture.filePath(), sourceSample), "sampler source fixture copy failed");
        {
            SamplerController sampler(bus.sampler(), clock, samplerDirectory);
            sampler.attachDecks({&deck, nullptr, nullptr, nullptr}, &sync, nullptr);
            const int oldMaster = AudioEngine::masterFirstChannel(), oldBooth = AudioEngine::boothFirstChannel(), oldHeadphones = AudioEngine::headphonesFirstChannel();
            AudioEngine::setOutputRouting(1,3,2); sampler.setCue(true);
            require(!sampler.cue() && sampler.error().contains("headphone"), "sampler cue accepts an overlapping output assignment");
            AudioEngine::setOutputRouting(1,3,5); sampler.setCue(true);
            require(sampler.cue(), "sampler cue rejects a valid separate headphone pair");
            sampler.setCue(false); AudioEngine::setOutputRouting(oldMaster,oldBooth,oldHeadphones);
            sampler.probeFile(sourceSample);
            require(wait([&] { return !sampler.fileInfo().value("loading").toBool(); })
                && sampler.fileInfo().value("waveform").toList().size() == 192,
                "asynchronous source overview is unavailable before sampler import");
            sampler.loadFile(0, sourceSample, 0, 1, 120, true, true, "Loop fixture", "#40a0e0", 0.5);
            require(wait([&] { return sampler.slotList().first().toMap().value("loaded").toBool(); }), "sampler import failed");
            auto entry = sampler.slotList().first().toMap();
            require(entry.value("name") == "Loop fixture" && entry.value("loop").toBool()
                && entry.value("sync").toBool(), "sampler import lost mode/name/sync metadata");
            sampler.loadFile(0, directory.filePath("invalid.wav"));
            require(wait([&] { return !sampler.slotList().first().toMap().value("state").toString().contains("LOADING"); }), "failed sampler import did not finish");
            require(sampler.slotList().first().toMap().value("loaded").toBool(), "failed import destroyed prior playable sample");
            sampler.edit(0, "Edited loop", "#80b040", 0.7, true, true, 120, 0.1, 0.9);
            require(wait([&] { return sampler.slotList().first().toMap().value("loaded").toBool(); }), "sampler trim edit failed");
            {
                const auto initial = sampler.beginEditor(3);
                const auto session = initial.value("session").toULongLong();
                require(session != 0, "editor session did not open");
                sampler.setEditorFile(session, sourceSample);
                require(wait([&] { return !sampler.editorBusy(); }) && sampler.editorError().isEmpty(), "editor source probe failed");
                QVariantMap draft {{"name", "Editor loop"}, {"color", "#40a0e0"}, {"gain", 1.0},
                    {"loop", true}, {"sync", true}, {"bpm", 120.0}, {"start", 0.1}, {"end", 0.8}};
                AudioEngine::setOutputRouting(1,3,5);
                sampler.previewEditor(session, draft);
                require(wait([&] { return !sampler.previewLoading(); }) && sampler.previewPlaying(), "editor headphone preview did not prepare");
                juce::AudioBuffer<float> previewOutput(6,512);
                for (int i = 0; i < 4; ++i) bus.getNextAudioBlock({&previewOutput,0,512});
                require(previewOutput.getMagnitude(4,0,512) > 0.001f
                    && previewOutput.getMagnitude(0,0,512) == 0 && previewOutput.getMagnitude(2,0,512) == 0,
                    "editor preview leaks into master/booth or fails to reach headphones");
                sampler.stopEditorPreview();
                for (int i = 0; i < 4; ++i) bus.getNextAudioBlock({&previewOutput,0,512});
                require(!sampler.previewPlaying(), "editor preview did not stop");
                AudioEngine::setOutputRouting(oldMaster,oldBooth,oldHeadphones);
                bool saved = false;
                const auto completion = QObject::connect(&sampler, &SamplerController::editorFinished, &sampler,
                    [&](qulonglong token, bool success, const QString&) { if (token == session) saved = success; });
                sampler.applyEditor(session,draft); sampler.setBank(2);
                require(wait([&] { return !sampler.editorBusy(); }) && saved, "editor save did not complete");
                QObject::disconnect(completion);
                require(!sampler.slotList()[3].toMap().value("loaded").toBool(), "bank change redirected editor save");
                sampler.setBank(0);
                require(sampler.slotList()[3].toMap().value("name") == "Editor loop", "editor did not save its original absolute slot");
                const auto cancelled = sampler.beginEditor(3).value("session").toULongLong();
                draft["name"] = "Discarded edit"; draft["start"] = 0.01; draft["end"] = 0.5;
                sampler.applyEditor(cancelled,draft); sampler.cancelEditor(cancelled);
                require(sampler.slotList()[3].toMap().value("name") == "Editor loop", "cancelling a save replaced the old sample");
                const auto capture = sampler.beginEditor(4).value("session").toULongLong();
                deck.setManualBpm(120); sampler.captureEditor(capture,0,1);
                require(wait([&] { return !sampler.editorBusy(); }) && sampler.editorError().isEmpty(), "editor capture preparation failed");
                sampler.cancelEditor(capture);
                require(!sampler.slotList()[4].toMap().value("loaded").toBool(), "cancelled capture modified a sampler slot");
            }
            {
                SamplerAudioEngine failedAudio;
                const auto failedDirectory = directory.filePath("failed-editor");
                SamplerController failed(failedAudio,clock,failedDirectory);
                failed.loadFile(0,sourceSample,0,0.5,120,false,false,"Keep this sample");
                require(wait([&] { return failed.slotList()[0].toMap().value("loaded").toBool(); }), "failed-write fixture did not load");
                require(QFile::remove(failedDirectory + "/banks.json") && QDir().mkpath(failedDirectory + "/banks.json"), "cannot create failed-write fixture");
                const auto session = failed.beginEditor(0).value("session").toULongLong();
                failed.applyEditor(session, {{"name","Do not commit"},{"color","#40a0e0"},{"gain",1.0},
                    {"loop",false},{"sync",false},{"bpm",120.0},{"start",0.0},{"end",0.5}});
                require(wait([&] { return !failed.editorBusy(); }) && !failed.editorError().isEmpty()
                    && failed.slotList()[0].toMap().value("name") == "Keep this sample"
                    && failed.slotList()[0].toMap().value("loaded").toBool(), "failed editor save destroyed previous sample/draft");
                failed.clearEditor(session);
                require(failed.slotList()[0].toMap().value("loaded").toBool(), "failed clear removed a playable sample");
                failed.cancelEditor(session);
                failed.setSequencerVelocity(0,63,55);
                failed.setSequencerLength(64);
                failed.setSequencerMuted(0,true);
                failed.setInternalBpm(139);
                failed.setBank(1);
                require(failed.sequencerSteps()[0].toList()[63].toInt() == 0
                    && failed.sequencerLength() == 16 && failed.bank() == 0
                    && !failed.sequencerTracks()[0].toMap()["muted"].toBool()
                    && failed.internalBpm() == 120 && !failed.error().isEmpty(),
                    "failed sequencer persistence must retain prior patterns, bank and tempo");
            }
            sampler.setBank(1); sampler.loadFile(2, sourceSample, 0, 0.5);
            require(wait([&] { return sampler.slotList()[2].toMap().value("loaded").toBool(); }), "second sampler bank did not load");
            sampler.setBank(0); sampler.setGain(0.63); sampler.setQuantize(4);
            sampler.setSequencerStep(0,0,true);
            sampler.setSequencerStep(0,4,true);
            sampler.setSequencerSwing(0.23);
            sampler.setSequencerLength(64);
            sampler.setSequencerVelocity(0,63,42);
            sampler.setSequencerMuted(2,true);
            sampler.setSequencerSolo(0,true);
            sampler.setInternalBpm(137);
            sampler.copySequencerPattern(2);
            sampler.setBank(2);
            require(sampler.sequencerLength() == 64
                && sampler.sequencerSteps()[0].toList()[63].toInt() == 42
                && !sampler.slotList()[0].toMap().value("loaded").toBool(),
                "pattern copy loses extended steps or copies sample assets");
            sampler.setBank(0);
            require(QFile::remove(sourceSample), "cannot remove original sample fixture");
        }
        {
            SamplerController restored(bus.sampler(), clock, samplerDirectory);
            require(wait([&] { return restored.slotList().first().toMap().value("loaded").toBool(); }), "sampler restart failed without original file");
            const auto entry = restored.slotList().first().toMap();
            require(entry.value("name") == "Edited loop" && std::abs(entry.value("start").toDouble() - 0.1) < 0.001
                && std::abs(entry.value("end").toDouble() - 0.9) < 0.001 && restored.quantize() == 4
                && std::abs(restored.gain() - 0.63) < 0.001
                && restored.sequencerPattern().first().toInt() == 17
                && restored.sequencerLength() == 64
                && restored.sequencerSteps()[0].toList()[63].toInt() == 42
                && restored.sequencerTracks()[2].toMap()["muted"].toBool()
                && restored.sequencerTracks()[0].toMap()["solo"].toBool()
                && restored.internalBpm() == 137
                && std::abs(restored.sequencerSwing() - 0.23) < 0.001,
                "sampler metadata/range/settings/sequencer pattern did not persist");
            require(wait([&] { return restored.slotList()[3].toMap().value("loaded").toBool(); })
                && restored.slotList()[3].toMap().value("name") == "Editor loop", "late cancelled editor result overwrote the persisted slot");
            restored.setBank(1);
            require(wait([&] { return restored.slotList()[2].toMap().value("loaded").toBool(); }), "sampler bank identity did not persist");
            restored.clear(2);
            require(!restored.slotList()[2].toMap().value("loaded").toBool(), "cleared sampler slot remains playable");
            restored.attachDecks({&deck, nullptr, nullptr, nullptr}, &sync, nullptr);
            deck.setManualBpm(120);
            restored.captureDeck(1, 0, 1);
            require(wait([&] { return restored.slotList()[1].toMap().value("loaded").toBool(); }), "capture from deck beat range failed");
            require(restored.slotList()[1].toMap().value("loop").toBool(), "captured beats did not become a loop");
            ParameterStore parameters;
            MidiControllerManager midi(&parameters, clock, nullptr, MidiControllerManager::HardwareAccess::Disabled);
            midi.connectSampler(&restored);
            midi.selectMapping("Built-in: DDJ-FLX10");
            QObject::connect(&parameters, &ParameterStore::parameterChanged, &restored, [&](const QString& id, float value) {
                if (id == "sampler_gain") restored.setMidiGainNormalized(value);
                if (id == "sampler_cue" && value >= 0.5f) restored.setCue(!restored.cue());
            });
            auto sendMidi = [&](const juce::MidiMessage& message) {
                static_cast<juce::MidiInputCallback&>(midi).handleIncomingMidiMessage(nullptr,message);
                QCoreApplication::processEvents();
            };
            const int midiMaster = AudioEngine::masterFirstChannel(), midiBooth = AudioEngine::boothFirstChannel(), midiHeadphones = AudioEngine::headphonesFirstChannel();
            AudioEngine::setOutputRouting(1,3,5); restored.setCue(false);
            sendMidi(juce::MidiMessage::noteOn(7,0x69,static_cast<juce::uint8>(127)));
            require(restored.cue(), "FLX10 sampler CUE press is unmapped");
            sendMidi(juce::MidiMessage::noteOn(7,0x69,static_cast<juce::uint8>(127)));
            require(restored.cue(), "repeated sampler CUE press toggled twice");
            sendMidi(juce::MidiMessage::noteOff(7,0x69)); require(restored.cue(), "sampler CUE release toggled state");
            restored.setCue(false); // Touch and MIDI share the actual state.
            sendMidi(juce::MidiMessage::noteOn(7,0x69,static_cast<juce::uint8>(127)));
            require(restored.cue(), "sampler CUE did not follow a touch change");
            sendMidi(juce::MidiMessage::noteOff(7,0x69));
            restored.setGain(0.75); restored.resetMidiPickup();
            sendMidi(juce::MidiMessage::controllerEvent(7,0x23,127));
            sendMidi(juce::MidiMessage::controllerEvent(7,0x03,127));
            require(std::abs(restored.gain()-0.75) < 0.001 && restored.midiPickupPending(), "FLX10 startup volume jumped before pickup");
            sendMidi(juce::MidiMessage::controllerEvent(7,0x03,64));
            sendMidi(juce::MidiMessage::controllerEvent(7,0x23,0));
            require(std::abs(restored.gain()-1.5*8192/16383.0) < 0.001 && !restored.midiPickupPending(), "FLX10 14-bit sampler volume/pickup failed");
            AudioEngine::setOutputRouting(1,3,2); restored.setCue(false);
            sendMidi(juce::MidiMessage::noteOn(7,0x69,static_cast<juce::uint8>(127)));
            require(!restored.cue(), "hardware sampler CUE bypasses headphone routing validation");
            sendMidi(juce::MidiMessage::noteOff(7,0x69));
            AudioEngine::setOutputRouting(midiMaster,midiBooth,midiHeadphones);
            restored.setQuantize(0);
            midi.selectPerformancePadMode("deckA", 3);
            midi.setPerformancePadPressed("deckA", 1, true);
            juce::AudioBuffer<float> renderedSample(2,512);
            for (int i = 0; i < 4; ++i) bus.getNextAudioBlock({&renderedSample,0,512});
            require(bus.sampler().state(9) == SamplerAudioEngine::Playing,
                "MIDI sampler pad depends on a deck connection or track instead of global sampler");

            const bool hadModelOverride = qEnvironmentVariableIsSet("BROCKDJ_STEM_MODEL");
            const QByteArray previousModelOverride = qgetenv("BROCKDJ_STEM_MODEL");
            const QString fakeModel = directory.filePath("invalid-stem-model.onnx");
            QFile modelFile(fakeModel);
            require(modelFile.open(QIODevice::WriteOnly) && modelFile.write("invalid model") > 0,
                    "stem controller fixture could not be written");
            modelFile.close();
            qputenv("BROCKDJ_STEM_MODEL", fakeModel.toUtf8());
            settings.setStemsEnabled(false);
            settings.setStemsGpuAcceleration(false);
            StemsController stemController(&settings);
            stemController.setLibraryDatabase(&database);
            deck.attachStemsController(&stemController);
            require(stemController.modelInstalled() && deck.stemsState() == 0,
                    "loaded deck separated despite auto stems being disabled");
            if (stemController.supported()) {
                require(!deck.separateStems() && deck.stemsState() == 0
                            && !deck.stemsError().isEmpty(),
                        "live stems disabled must reject an uncached deck request");
            }

            midi.connectDecks(&deck, nullptr, nullptr, nullptr);
            deck.setSlip(false);
            sendMidi(juce::MidiMessage::noteOn(1, 0x40, juce::uint8(127)));
            require(deck.slipActive(), "FLX10 SLIP press did not enable Slip");
            sendMidi(juce::MidiMessage::noteOn(1, 0x40, juce::uint8(127)));
            require(deck.slipActive(), "repeated FLX10 SLIP press toggled twice");
            sendMidi(juce::MidiMessage::noteOn(1, 0x40, juce::uint8(0)));
            require(deck.slipActive(), "FLX10 SLIP release changed Slip");
            sendMidi(juce::MidiMessage::noteOn(2, 0x40, juce::uint8(127)));
            sendMidi(juce::MidiMessage::noteOff(2, 0x40));
            require(deck.slipActive(), "another FLX10 MIDI channel changed Deck A Slip");
            sendMidi(juce::MidiMessage::noteOn(1, 0x40, juce::uint8(127)));
            require(!deck.slipActive(), "second FLX10 SLIP press did not disable Slip");
            sendMidi(juce::MidiMessage::noteOff(1, 0x40));
            sendMidi(juce::MidiMessage::noteOn(1, 0x15, juce::uint8(127)));
            require(deck.slipReverseActive(), "FLX10 SLIP REVERSE press did not start reverse");
            sendMidi(juce::MidiMessage::noteOff(1, 0x15));
            require(!deck.slipReverseActive() && !deck.slipActive(),
                    "FLX10 SLIP REVERSE release did not restore Slip state");
            sendMidi(juce::MidiMessage::noteOn(1, 0x40, juce::uint8(127)));
            require(deck.slipActive(), "FLX10 SLIP Note Off did not rearm the button");
            sendMidi(juce::MidiMessage::noteOff(1, 0x40));
            deck.setSlip(false);
            const auto priorTempo = deck.getTempoPercent();
            deck.setTempoPercent(8);
            require(std::abs(midi.flx10BeatFxDiagnostics().value("bpm").toDouble() - 129.60) < 0.01,
                    "the FLX10 display uses the selected deck's adjusted BPM");
            deck.setTempoPercent(priorTempo);
            FxManager colorRouting;
            midi.connectFxManager(&colorRouting);
            const auto reportPart = [&](int note, juce::uint8 state) {
                sendMidi(juce::MidiMessage::noteOn(7, note, state));
                sendMidi(juce::MidiMessage::noteOn(7, note, state));
            };
            const auto beforePart = deck.stemGains();
            require(colorRouting.soundColorStemMask() == 0x0f, "FX PART defaults to the full mix");
            reportPart(0x1c, 0);
            require(colorRouting.soundColorStemMask() == 0x07, "FX PART DRUMS OFF clears only Drums");
            reportPart(0x1d, 0);
            require(colorRouting.soundColorStemMask() == 0x01 && deck.stemGains() == beforePart,
                    "FX PART INST OFF clears Melody and Bass while preserving ACTIVE PART");
            reportPart(0x1b, 0);
            require(colorRouting.soundColorStemMask() == 0 && deck.stemGains() == beforePart,
                    "FX PART VOCAL OFF leaves the Color send dry without changing ACTIVE PART");
            reportPart(0x1b, 127);
            require(colorRouting.soundColorStemMask() == 0x01,
                    "FX PART VOCAL ON restores only Vocals");
            reportPart(0x20, 127);
            require(colorRouting.soundColorStemMask() == 0x01,
                    "unverified shifted FX PART binding leaves the send unchanged");
            reportPart(0x1c, 127);
            require(colorRouting.soundColorStemMask() == 0x09, "FX PART DRUMS ON restores the drum send");
            reportPart(0x1d, 127);
            require(colorRouting.soundColorStemMask() == 0x0f && deck.stemGains() == beforePart,
                    "FX PART INST ON restores full mix without changing ACTIVE PART");

            const auto stepFx = [&](int note) {
                sendMidi(juce::MidiMessage::noteOn(5, note, juce::uint8(127)));
                sendMidi(juce::MidiMessage::noteOff(5, note));
            };
            colorRouting.setEffectType(1, QStringLiteral("Echo"));
            colorRouting.setBeatDivision(1, 4.0f);
            stepFx(0x4b);
            require(colorRouting.beatDiv1() == 8.0f
                        && midi.flx10BeatFxDiagnostics().value("parameter").toString() == QStringLiteral("8"),
                    "Beat FX hardware and the LCD advance Echo past four beats");
            stepFx(0x4b);
            stepFx(0x4b);
            require(colorRouting.beatDiv1() == 16.0f, "Echo stops at sixteen beats");
            colorRouting.setEffectType(1, QStringLiteral("Mobius Tri"));
            colorRouting.setBeatDivision(1, 32.0f);
            stepFx(0x4b);
            require(midi.flx10BeatFxDiagnostics().value("parameter").toString() == QStringLiteral("+64"),
                    "Mobius Tri shows signed values above 32 beats");
            stepFx(0x4b);
            require(midi.flx10BeatFxDiagnostics().value("parameter").toString() == QStringLiteral("-64"),
                    "Mobius Tri wraps from the positive to the negative endpoint");
            colorRouting.setBeatDivision(1, -0.0625f);
            stepFx(0x4b);
            require(midi.flx10BeatFxDiagnostics().value("parameter").toString() == QStringLiteral("+1/16"),
                    "Mobius Tri skips zero between signed minimum steps");
            stepFx(0x4a);
            require(midi.flx10BeatFxDiagnostics().value("parameter").toString() == QStringLiteral("-1/16"),
                    "Mobius Tri signed minimum steps can be traversed in both directions");
            colorRouting.toggleBand(1, 0);
            colorRouting.toggleBand(1, 2);
            require(colorRouting.bandMask1() == 2 && colorRouting.bandMask2() == 7,
                    "Beat FX band buttons toggle the selected unit only");

            const auto noteDown = [](int note) { return juce::MidiMessage::noteOn(1, note, juce::uint8(127)); };
            const auto noteUp = [](int note) { return juce::MidiMessage::noteOff(1, note); };
            deck.pause();
            sendMidi(noteDown(0x17));
            sendMidi(noteUp(0x17));
            require(!deck.vinylJogEnabled(), "SHIFT + SLIP uses the dedicated CDJ mode note");
            sendMidi(noteDown(0x36));
            sendMidi(juce::MidiMessage::controllerEvent(1, 0x22, 65));
            sendMidi(juce::MidiMessage::controllerEvent(1, 0x23, 80));
            sendMidi(noteUp(0x36));
            require(!deck.isScrubbing() && !deck.isPlaying(), "CDJ touch and both top streams skip scratch and stay paused");
            sendMidi(noteDown(0x17));
            sendMidi(noteUp(0x17));
            require(deck.vinylJogEnabled(), "a second dedicated Vinyl press restores scratch mode");

            deck.storeCuePad(7);
            require(midi.flx10JogCues(1).cues[7].present && !midi.flx10JogCues(2).cues[7].present,
                    "a new native cue is isolated to its own deck");
            require(!midi.flx10PadOverview(1)[8].text.isEmpty(), "new hot cue appears in its actual pad slot");
            deck.clearCuePad(7);
            require(!midi.flx10JogCues(1).cues[7].present && midi.flx10PadOverview(1)[8].style == 0x3f,
                    "deleting a cue clears xx30 and xx39");
            midi.selectPerformancePadMode("deckA", static_cast<int>(MidiPadMode::PadFx));
            require(midi.flx10PadOverview(1)[6].text == "BACKSPIN"
                        && midi.flx10PadOverview(2)[0].text == "HOT CUE",
                    "native pad overview uses the selected mode and BrockDJ's actual pad dispatch");
            midi.selectPerformancePadMode("deckA", static_cast<int>(MidiPadMode::KeyShift));
            midi.stepPerformanceKeyShiftPage("deckA", 1);
            require(midi.flx10PadOverview(1)[1].text == "+4",
                    "native pad overview follows key-shift paging");
            const auto checkStemPads = [&](bool stemsAvailable) {
                for (const auto& [note, expected] : std::array<std::pair<int, QVariantList>, 3> {{
                         {0x0d, {1.0, 1.0, 1.0, 0.0}},
                         {0x0e, {0.0, 1.0, 1.0, 1.0}},
                         {0x0f, {1.0, 0.0, 0.0, 1.0}}}}) {
                    const QVariantList unity {1.0, 1.0, 1.0, 1.0};
                    sendMidi(juce::MidiMessage::noteOn(1, note, static_cast<juce::uint8>(127)));
                    sendMidi(juce::MidiMessage::noteOn(1, note, static_cast<juce::uint8>(127)));
                    sendMidi(juce::MidiMessage::noteOff(1, note));
                    require(deck.stemGains() == (stemsAvailable ? expected : unity),
                            "ACTIVE PART press must map to the correct stem group");
                    sendMidi(juce::MidiMessage::noteOn(1, note, static_cast<juce::uint8>(127)));
                    sendMidi(juce::MidiMessage::noteOff(1, note));
                    require(deck.stemGains() == unity, "ACTIVE PART can restore the group");
                }
                midi.selectPerformancePadMode("deckA", static_cast<int>(MidiPadMode::Stems));
                for (const int note : {0x00, 0x10, 0x20, 0x30, 0x70, 0x78}) {
                    deck.resetStemGains();
                    sendMidi(juce::MidiMessage::noteOn(8, note, static_cast<juce::uint8>(127)));
                    sendMidi(juce::MidiMessage::noteOff(8, note));
                    require(midi.deckAPadMode() == static_cast<int>(MidiPadMode::Stems),
                            "physical pad bank replaced the selected stems mode");
                    require(deck.stemGains().first().toDouble() == (stemsAvailable ? 0.0 : 1.0),
                            "physical stem pad did not respect cache availability");
                    deck.resetStemGains();
                    for (int effect = 0; effect < 4; ++effect) {
                        sendMidi(juce::MidiMessage::noteOn(8, note + 4 + effect, static_cast<juce::uint8>(127)));
                        sendMidi(juce::MidiMessage::noteOff(8, note + 4 + effect));
                        require(deck.stemEffects()[effect].toBool() == stemsAvailable,
                                "physical lower-row pad did not select its assigned stem FX");
                        const QVariantList expectedGains = !stemsAvailable
                            ? QVariantList({1.0, 1.0, 1.0, 1.0})
                            : effect == 0 ? QVariantList({0.0, 1.0, 1.0, 1.0})
                            : effect == 3 ? QVariantList({1.0, 1.0, 1.0, 0.0})
                                          : QVariantList({1.0, 0.0, 0.0, 0.0});
                        require(deck.stemGains() == expectedGains,
                                "physical stem FX pad did not mute the matching upper pads");
                        sendMidi(juce::MidiMessage::noteOn(8, note + 4 + effect, static_cast<juce::uint8>(127)));
                        sendMidi(juce::MidiMessage::noteOff(8, note + 4 + effect));
                        require(!deck.stemEffects()[effect].toBool(), "second stem FX press did not restore dry playback");
                    }
                }
            };
            checkStemPads(false);
            // The input checks above run in cache-only mode. Exercise model
            // loading separately so a completed failure cannot alter pad state.
            if (stemController.supported()) {
                settings.setStemsEnabled(true);
                require(deck.stemsState() != 0,
                        "enabling auto stems did not queue the already loaded track");
                require(progressProbe->property("stemsState").toInt() == deck.stemsState()
                            && progressProbe->property("stemsProgress").toDouble() == deck.stemsProgress(),
                        "QML did not receive the live deck stem state");
                require(wait([&] {
                    clock.advanceForTesting(0.02);
                    return deck.stemsState() == static_cast<int>(brockdj::stems::StemJobState::Failed);
                }) && !deck.stemsError().isEmpty(),
                        "invalid model failure was not reported while live stems were enabled");
                settings.setStemsEnabled(false);
            } else {
                require(!deck.stemsError().isEmpty(),
                        "physical stems pad did not report that stems are unsupported");
            }
            sendMidi(juce::MidiMessage::noteOn(1, 0x1B, static_cast<juce::uint8>(127)));
            require(midi.deckAPadMode() == static_cast<int>(MidiPadMode::HotCue),
                    "physical pad-mode button did not exit stems mode");

            MidiFeedbackController feedback;
            int hotcueMessages = 0;
            std::array<int, 4> slipLedValues {-1, -1, -1, -1};
            feedback.setDecks(&deck, nullptr, nullptr, nullptr);
            feedback.setMidiSender([&](uint8_t status, uint8_t note, uint8_t value, const QString&) {
                if (status == 0x97 || status == 0x98)
                    ++hotcueMessages;
                if (status >= 0x90 && status <= 0x93 && note == 0x40)
                    slipLedValues[status - 0x90] = value;
                return true;
            });
            feedback.setEnabled(true);
            const bool previousSlip = deck.slipActive();
            deck.setSlip(true);
            feedback.refreshAll();
            require(slipLedValues == std::array<int, 4>{0x7f, 0, 0, 0},
                    "FLX10 native feedback did not light only the Slip-enabled deck");
            deck.setSlip(false);
            feedback.refreshDeckLeds(1);
            require(slipLedValues[0] == 0, "FLX10 native feedback did not turn the Slip LED off");
            deck.setSlip(previousSlip);
            hotcueMessages = 0;
            feedback.setHotcueFeedbackEnabled(1, false);
            feedback.refreshHotcuePads(1);
            require(hotcueMessages == 0, "hotcue feedback overwrote stems pad LEDs");
            feedback.setHotcueFeedbackEnabled(1, true);
            require(hotcueMessages == 16, "hotcue feedback did not resume after stems mode");
            deck.attachStemsController(nullptr);
            if (stemController.supported()) {
                const QString stemSource = fixture.filePath();
                const QVariantMap track {{ "filePath", stemSource }, { "title", "Preanalysis fixture" }};
                stemController.preanalyzeTracks({ track, track,
                    QVariantMap {{ "filePath", QUrl::fromLocalFile(stemSource).toString() }},
                    QVariantMap {{ "filePath", directory.filePath("missing-preanalysis.wav") },
                                  { "title", "Missing fixture" }} });
                require(stemController.preanalysisRunning() && stemController.preanalysisTotal() == 2,
                        "stem preanalysis did not deduplicate canonical paths and file URLs");
                require(wait([&] { return !stemController.preanalysisRunning(); })
                            && stemController.preanalysisCompleted() == 2
                            && stemController.preanalysisFailed() == 2
                            && stemController.preanalysisProgress() == 1.0
                            && !stemController.error().isEmpty()
                            && !stemController.hasCachedStems(stemSource),
                        "stem preanalysis did not finish failures, continue its queue, or report real progress");
                stemController.preanalyzeTrack(stemSource);
                stemController.preanalyzeTrack(stemSource);
                require(stemController.preanalysisTotal() == 1,
                        "adding a duplicate to a running stem queue inflated its total");
                stemController.cancelPreanalysis();
                require(!stemController.preanalysisRunning() && stemController.preanalysisTotal() == 0
                            && stemController.preanalysisProgress() == 0.0,
                        "cancelling stem preanalysis did not clear its queue and status");
                stemController.preanalyzeTracks({});
                require(!stemController.preanalysisRunning() && !stemController.error().isEmpty(),
                        "empty stem preanalysis selection was not reported");
                brockdj::stems::StemSeparationService cacheFixture(
                    { brockdj::stems::pathFromUtf8(QDir(QStandardPaths::writableLocation(
                        QStandardPaths::CacheLocation)).filePath("stems").toStdString()) },
                    [](std::string&) { return std::make_unique<SmokeStemInference>(); });
                auto cachedStatus = std::make_shared<brockdj::stems::StemJobStatus>();
                cacheFixture.submitPreanalysis(stemSource.toStdString(), cachedStatus);
                require(wait([&] {
                    return cachedStatus->state.load() == brockdj::stems::StemJobState::Ready;
                }), "stem cache fixture did not complete");
                stemController.refreshCacheSize();
                require(wait([&] { return stemController.hasCachedStems(stemSource); })
                            && stemController.cacheSizeMb() > 0.0,
                        "prepared track was not included in the asynchronous controller cache inventory");
                stemController.preanalyzeTrack(stemSource);
                require(wait([&] { return !stemController.preanalysisRunning(); })
                            && stemController.preanalysisCompleted() == 1
                            && stemController.preanalysisFailed() == 0
                            && stemController.preanalysisProgress() == 1.0,
                        "cached preanalysis did not skip the invalid inference model");
                // Run the same MIDI mappings with prepared stems. Cache-only
                // mode must allow these pads without starting the invalid model.
                deck.attachStemsController(&stemController);
                require(deck.separateStems() && wait([&] {
                    clock.advanceForTesting(0.02);
                    return deck.stemsState() == static_cast<int>(brockdj::stems::StemJobState::Ready);
                }), "the deck did not load prepared stems with live analysis disabled");
                checkStemPads(true);
                deck.resetStemGains();
                midi.selectPerformancePadMode("deckA", static_cast<int>(MidiPadMode::HotCue));
                deck.attachStemsController(nullptr);

                const auto cachePath = QString::fromStdString(brockdj::stems::pathToUtf8(
                    cacheFixture.cacheFileFor(stemSource.toStdString())));
                QFile cachedFile(cachePath);
                require(cachedFile.open(QIODevice::ReadWrite)
                            && cachedFile.seek(cachedFile.size() - 1)
                            && cachedFile.write("\x7f", 1) == 1,
                        "cached preanalysis corruption fixture could not be written");
                cachedFile.close();
                stemController.preanalyzeTrack(stemSource);
                require(wait([&] {
                    return !stemController.preanalysisRunning() && !stemController.hasCachedStems(stemSource);
                }) && stemController.preanalysisFailed() == 1,
                        "controller skipped invalid cached payloads or retained a false ready badge");
                cachedStatus = std::make_shared<brockdj::stems::StemJobStatus>();
                cacheFixture.submitPreanalysis(stemSource.toStdString(), cachedStatus);
                require(wait([&] {
                    return cachedStatus->state.load() == brockdj::stems::StemJobState::Ready
                        && stemController.hasCachedStems(stemSource);
                }), "controller did not observe a cache installed by the worker");
                require(QFile::remove(cachePath)
                            && wait([&] { return !stemController.hasCachedStems(stemSource); }),
                        "externally removed cache retained a stale ready badge");
                cacheFixture.shutdown();
                settings.setStemsGpuAcceleration(true);
                require(settings.stemsGpuAcceleration(),
                        "GPU stems preference did not persist");
                settings.setStemsGpuAcceleration(false);
            }
            if (stemController.supported()) {
                const auto oldPreference = settings.getUiState(QStringLiteral("stemsModel"));
                qunsetenv("BROCKDJ_STEM_MODEL");
                settings.setUiState(QStringLiteral("stemsModel"), QStringLiteral("htdemucs"));
                StemsController selectable(&settings);
                const auto standardCache = selectable.service()->cacheFileFor(fixture.filePath().toStdString());
                selectable.selectModel(1);
                require(wait([&] { return !selectable.switchingModel(); })
                            && selectable.service() && selectable.selectedModelIndex() == 1
                            && selectable.modelPath().endsWith(QStringLiteral("/htdemucs_ft.onnx"))
                            && !selectable.downloading()
                            && selectable.service()->cacheFileFor(fixture.filePath().toStdString()) != standardCache,
                        "fine-tuned stems did not use an independent cache or were downloaded on selection");
                StemsController reopened(&settings);
                require(reopened.selectedModelIndex() == 1 && reopened.modelPath() == selectable.modelPath(),
                        "stem model selection was not restored from settings");
                const auto legacyCache = selectable.service()->cacheFileFor(fixture.filePath().toStdString());
                selectable.selectModel(2);
                require(wait([&] { return !selectable.switchingModel(); })
                            && selectable.service() && selectable.selectedModelIndex() == 2
                            && selectable.modelSizeLabel() == QStringLiteral("662 MB")
                            && selectable.modelPath().endsWith(QStringLiteral("/htdemucs_ft_drums_fp16weights.onnx"))
                            && !selectable.downloading() && !selectable.modelInstalled()
                            && selectable.service()->cacheFileFor(fixture.filePath().toStdString()) != legacyCache,
                        "FT specialists did not use their own cache and on-demand installation");
                selectable.selectModel(0);
                require(wait([&] { return !selectable.switchingModel(); }) && selectable.service()
                            && selectable.service()->cacheFileFor(fixture.filePath().toStdString()) == standardCache,
                        "switching back to standard stems did not preserve the existing cache");
                settings.setUiState(QStringLiteral("stemsModel"), oldPreference);
            }
            settings.setStemsEnabled(true);
            if (hadModelOverride)
                qputenv("BROCKDJ_STEM_MODEL", previousModelOverride);
            else
                qunsetenv("BROCKDJ_STEM_MODEL");
        }
        {
            const QString legacyDirectory = directory.filePath("legacy-sampler");
            require(QDir().mkpath(legacyDirectory), "legacy sampler directory could not be created");
            QFile manifest(legacyDirectory + "/banks.json");
            require(manifest.open(QIODevice::WriteOnly)
                && manifest.write(R"({"version":1,"patterns":[17],"slots":[]})") > 0,
                "legacy sampler manifest could not be written");
            manifest.close();
            SamplerAudioEngine legacyAudio;
            {
                SamplerController legacy(legacyAudio,clock,legacyDirectory);
                require(legacy.sequencerPattern()[0].toInt() == 17
                    && legacy.sequencerLength() == 16
                    && legacy.sequencerSteps()[0].toList()[0].toInt() == 127,
                    "legacy sixteen-step patterns did not migrate at full velocity");
                legacy.setSequencerVelocity(0,63,55);
            }
            SamplerController migrated(legacyAudio,clock,legacyDirectory);
            require(migrated.sequencerSteps()[0].toList()[63].toInt() == 55
                && migrated.sequencerPattern()[0].toInt() == 17,
                "migrated extended pattern did not survive restart");
        }
        {
            // CDJ-3000 BEAT LOOP / SLIP LOOP on a real loaded deck.
            deck.pause();
            deck.clearLoop();
            deck.setSlip(false);
            // The fixture is ~2 s at 120 BPM (about four beats).
            deck.setBeatLoop(1.0);
            require(deck.loopActive() && std::abs(deck.loopLengthBeats() - 1.0) < 0.05,
                "BEAT LOOP did not engage a one-beat loop");
            deck.setBeatLoop(2.0);
            require(deck.loopActive() && std::abs(deck.loopLengthBeats() - 2.0) < 0.05,
                "BEAT LOOP did not resize the active loop");
            deck.setBeatLoop(2.0);
            require(!deck.loopActive(), "pressing the active BEAT LOOP length did not exit it");
            {
                juce::AudioBuffer<float> audio(2, 512);
                for (const bool quantize : {false, true}) {
                    deck.setQuantizeEnabled(quantize);
                    deck.setBeatLoop(0.5);
                    deck.setBeatLoop(1.0);
                    bus.deck(0).getNextAudioBlock({&audio, 0, 512});
                    clock.advanceForTesting(0.02);
                    require(deck.audibleLoopActive(), "rapid Beat Loop pads must reach the audio callback");
                    deck.setBeatLoop(1.0);
                    bus.deck(0).getNextAudioBlock({&audio, 0, 512});
                    clock.advanceForTesting(0.02);
                    require(!deck.audibleLoopActive(), "Beat Loop exit must reach the audio callback");
                }
                deck.setQuantizeEnabled(false);
            }
            deck.clearLoop();
            deck.setBeatLoop(32.0);
            require(deck.loopActive() && deck.loopLengthBeats() < 31.0,
                "BEAT LOOP fixture must be clipped by the track end");
            deck.setBeatLoop(32.0);
            require(!deck.loopActive(), "a BEAT LOOP clipped by the track end could not be exited");
            deck.clearLoop();
            deck.beginSlipLoop(0.5);
            require(deck.slipLoopActive() && deck.loopActive() && deck.slipActive(),
                "SLIP LOOP did not engage a slipped roll");
            deck.endSlipLoop();
            require(!deck.slipLoopActive() && !deck.loopActive() && !deck.slipActive(),
                "SLIP LOOP release left the roll or slip engaged");
            deck.setSlip(true);
            deck.beginSlipLoop(1.0);
            deck.endSlipLoop();
            require(deck.slipActive() && !deck.loopActive(),
                "SLIP LOOP did not restore the user's slip state");
            deck.setSlip(false);
            require(!deck.syncKeyTo(nullptr) && !deck.syncKeyTo(&deck),
                "KEY SYNC accepted an invalid partner");
            require(!deck.instantDoubleFrom(nullptr) && !deck.instantDoubleFrom(&deck),
                "INSTANT DOUBLE accepted an invalid source");
        }
        deck.play();
        require(deck.isPlaying(), "live fixture must have play intent");
        deck.loadTrack(directory.filePath("missing.wav"));
        require(deck.trackLoadError().contains("Load lock") && deck.hasTrack(), "load lock did not protect a playing deck");
        deck.ejectTrack();
        require(deck.hasTrack(), "eject bypassed load lock");
        deck.pause();
        deck.storeMemoryCue("Intro");
        require(deck.memoryCues().size() == 1, "memory cue storage failed");
        deck.renameMemoryCue(0, "Renamed");
        require(deck.memoryCues().first().toMap().value("label") == "Renamed", "memory cue rename failed");
        deck.storeSavedLoop(0);
        deck.setSavedLoopArmed(0, true);
        require(deck.savedLoops().first().toMap().value("armed").toBool(), "saved loop did not arm");
        deck.play();
        juce::AudioBuffer<float> rendered(2, 512);
        // The real callback completes the initial normal-playback handoff.
        // Advancing only the control clock leaves that handoff pending forever.
        for (int block = 0; block < 32 && bus.deck(0).renderModeRouter().normalPlaybackHandoffPending(); ++block)
            bus.getNextAudioBlock({&rendered, 0, 512});
        clock.advanceForTesting(0.02);
        require(deck.loopActive(), "entering an armed region did not activate its loop");
        deck.clearLoop(); clock.advanceForTesting(0.02);
        require(!deck.loopActive(), "leaving an active loop immediately retriggered it");
        deck.pause();
        {
            const QString oldKey = deck.trackKey();
            auto result = deck.getTrackData()->createAnalysisSeed();
            result.detectedKey = oldKey == "9A" ? "10A" : "9A";
            result.complete = result.validated = true;
            const QString id = database.trackIdForFilePath(fixture.filePath());
            deck.play();
            if (!require(database.requestAnalysisPersistence(id, result, LibraryDatabase::AnalysisWriter::Library)
                         && wait([&] { return !deck.analysisReloadNotice().isEmpty(); })
                         && deck.isPlaying() && deck.trackKey() == oldKey,
                         "a library update must leave the playing deck on its loaded analysis")) return false;
            deck.loadTrack(fixture.filePath());
            require(!deck.analysisReloadNotice().isEmpty(), "load lock must preserve the reload notice");
            deck.pause();
            int visualClears = 0;
            const auto cleared = QObject::connect(deck.getTrackData(), &TrackData::dataCleared,
                                                  &deck, [&] { ++visualClears; });
            deck.loadTrack(directory.filePath("missing-replacement.wav"));
            const bool failed = wait([&] { return deck.trackLoadError().contains("missing-replacement.wav"); });
            QObject::disconnect(cleared);
            require(failed && visualClears == 0 && deck.hasTrack(),
                    "a failed replacement must keep the loaded track and its waveform");
            deck.loadTrack(fixture.filePath());
            if (!require(wait([&] { return deck.analysisReloadNotice().isEmpty(); })
                         && deck.trackKey() == result.detectedKey,
                         "reloading must show the stored key and clear the notice")) return false;
        }
        auto request = QVariantMap{{"readOnlyExternal", true}, {"sourceType", "rekordboxDevice"},
            {"sourceId", "fixture-usb"}, {"trackId", "rekordbox:fixture-usb:1"},
            {"filePath", fixture.filePath()}, {"title", "Imported One"}};
        deck.loadExternalTrack(request);
        if (!require(wait([&] { return deck.readOnlyExternalTrack(); }), "external fixture did not load")) return false;
        deck.storeMemoryCue("External memory");
        deck.storeSavedLoop(0); deck.setSavedLoopArmed(0, true);
        request["trackId"] = "rekordbox:fixture-usb:2"; request["title"] = "Imported Two";
        deck.loadExternalTrack(request);
        if (!require(wait([&] { return deck.trackTitle() == "Imported Two"; }), "second external fixture did not load")) return false;
        require(deck.memoryCues().isEmpty(), "external supplemental data leaked into another track");
        request["trackId"] = "rekordbox:fixture-usb:1"; request["title"] = "Imported One";
        deck.loadExternalTrack(request);
        if (!require(wait([&] { return deck.trackTitle() == "Imported One"; }), "external fixture did not reload")) return false;
        require(deck.memoryCues().size() == 1 && deck.memoryCues().first().toMap().value("label") == "External memory",
                "external memory cue did not restore from local supplemental data");
        require(deck.savedLoops().first().toMap().value("armed").toBool(), "external active-loop flag did not persist");
        deck.deleteMemoryCue(0);
        require(deck.memoryCues().isEmpty(), "memory cue deletion failed");

        settings.setUsbLibraryWriteEnabled(true);
        request["trackId"] = "rekordbox:fixture-usb:static"; request["title"] = "USB static grid";
        request["usbEditSession"] = "native-grid-fixture";
        QVariantList usbBeats;
        for (int i = 0; i < 4; ++i)
            usbBeats.append(QVariantMap{{"positionSec", 0.2 + i * 0.5}, {"bpm", 120.0}, {"beatInBar", i + 1}});
        request["beats"] = usbBeats;
        deck.loadExternalTrack(request);
        if (!require(wait([&] { return deck.trackTitle() == "USB static grid"; }), "static USB grid fixture did not load")) return false;
        deck.setQuantizeEnabled(false);
        deck.setPosition(0.2 / deck.getDuration());
        deck.setBeatLoop(1.0);
        const double loopStart = deck.loopInPosition();
        const double loopEnd = deck.loopOutPosition();
        deck.beatJump(1.0);
        require(deck.loopActive() && std::abs(deck.loopInPosition() - loopStart - 0.5) < 0.001
                    && std::abs(deck.loopOutPosition() - loopEnd - 0.5) < 0.001,
                "Beat Jump must move both boundaries of an active loop");
        deck.clearLoop();
        deck.setPosition(0.9);
        deck.play();
        juce::AudioBuffer<float> endAudio(2, 512);
        bus.deck(0).getNextAudioBlock({&endAudio, 0, 512});
        clock.advanceForTesting(0.02);
        require(std::isfinite(deck.visualBeatPhase()), "playing deck provides a beatmatch phase");
        deck.setPosition(1.0);
        require(deck.isPlaying() && !std::isfinite(deck.visualBeatPhase()),
                "beatmatch phase is unavailable at track end with PLAY still armed");
        deck.pause();
        deck.setPosition(0.9);
        deck.doubleBpm();
        require(deck.testEmergencyLoop() && deck.isPlaying(), "Emergency Loop test arms the cache guard");
        juce::AudioBuffer<float> emergencyAudio(2, 512);
        for (int block = 0; block < 48 && !deck.emergencyLoopActive(); ++block) {
            bus.deck(0).getNextAudioBlock({&emergencyAudio, 0, 512});
            clock.advanceForTesting(0.02);
        }
        require(deck.emergencyLoopActive() && deck.audibleLoopActive(),
                "Emergency Loop test reaches the same audio-thread recovery used for USB removal");
        deck.pause();
        deck.clearLoop();
        require(!deck.emergencyLoopActive(), "clearing the loop must clear Emergency Loop state");
        deck.halveBpm();
        const auto staticBefore = deck.getTrackData()->getBeatGrid();
        require(deck.externalGridShiftAllowed(), "authorized static USB grid is not shiftable");
        deck.doubleBpm();
        require(deck.getTrackData()->getBpm() == 240, "static USB BPM doubling failed");
        deck.halveBpm();
        require(deck.getTrackData()->getBpm() == 120, "static USB BPM halving failed");
        deck.setManualBpm(135);
        if (!require(deck.getTrackData()->getBpm() == 135
                    && std::abs(deck.getTrackData()->getBeatGrid().front().positionSec
                                - staticBefore.front().positionSec) < 0.0005,
                "static USB BPM commands did not retain the first grid anchor")) {
            error += QStringLiteral(" (BPM=%1, anchor=%2, expected=%3, status=%4)")
                .arg(deck.getTrackData()->getBpm())
                .arg(deck.getTrackData()->getBeatGrid().front().positionSec, 0, 'g', 14)
                .arg(staticBefore.front().positionSec, 0, 'g', 14).arg(deck.usbEditStatus());
            return false;
        }
        require(deck.beatgridLocked(), "explicit USB BPM editing lost the analysis lock");
        const auto beforeShift = deck.getTrackData()->getBeatGrid();
        int usbWrites = 0;
        QVariantMap usbEdit;
        QObject::connect(&deck, &DjEngine::usbEditsRequested, &deck,
            [&](const QString&, quint64, const QVariantMap& changes) { ++usbWrites; usbEdit = changes; });
        deck.nudgeBeatgridMs(10);
        const auto shiftedGrid = deck.getTrackData()->getBeatGrid();
        require(usbWrites == 1 && usbEdit.value("gridOffsetMs").toLongLong() == 10
                    && !usbEdit.value("cuesModified").toBool()
                    && shiftedGrid.size() == beforeShift.size(),
                "static USB grid shift did not queue a grid-only save");
        for (std::size_t i = 0; i < shiftedGrid.size(); ++i)
            require(std::abs(shiftedGrid[i].positionSec - beforeShift[i].positionSec - 0.01) < 1e-9
                        && shiftedGrid[i].beatInBar == beforeShift[i].beatInBar,
                    "static USB grid shift changed spacing or bar numbering");
        deck.storeHotCue(0);
        require(usbEdit.value("cuesModified").toBool()
                    && usbEdit.value("hotCues").toList().size() == 1,
                "USB hot cue creation was not queued");
        deck.clearHotCue(0);
        require(usbEdit.value("cuesModified").toBool()
                    && usbEdit.value("hotCues").toList().isEmpty(),
                "returning to the initial USB cue layout lost the deletion");
        request["trackId"] = "rekordbox:fixture-usb:dynamic"; request["title"] = "USB dynamic grid";
        auto tempoChange = usbBeats[1].toMap(); tempoChange["bpm"] = 125.0; usbBeats[1] = tempoChange;
        request["beats"] = usbBeats;
        request["phrases"] = QVariantList{
            QVariantMap{{"label", "Intro 2"}, {"startTime", 0.7}, {"endTime", 1.2}, {"colorHex", "#4A86C5"}},
            QVariantMap{{"label", "Chorus 1"}, {"startTime", 1.2}, {"endTime", 1.7}, {"colorHex", "#E0533D"}},
        };
        deck.loadExternalTrack(request);
        if (!require(wait([&] { return deck.trackTitle() == "USB dynamic grid"; }), "dynamic USB grid fixture did not load")) return false;
        const auto phrases = deck.currentSegments();
        require(phrases.size() == 2 && phrases.front().toMap().value("label") == "Intro 2"
                    && std::abs(phrases.front().toMap().value("startTime").toDouble() - 0.7) < 0.0001
                    && std::abs(phrases.back().toMap().value("endTime").toDouble() - 1.7) < 0.0001,
                "imported phrases must retain their exact off-downbeat boundaries");
        deck.setPosition(0.9 / deck.getDuration());
        require(wait([&] {
                    const auto info = deck.beatDisplayInfo();
                    return info.value("segmentLabel") == "Intro 2" && info.value("nextSegmentLabel") == "Chorus 1"
                        && info.value("barsToNextSegment").toInt() == 1;
                }), "phrase counter did not use the imported sections");
        const auto dynamicBefore = deck.getTrackData()->getBeatGrid();
        const int writesBefore = usbWrites;
        deck.nudgeBeatgridMs(10); deck.nudgeBeatgridBeats(1); deck.setDownbeatAtPosition(0.4);
        deck.doubleBpm(); deck.halveBpm(); deck.setManualBpm(130); deck.setBeatgridLocked(false);
        require(!deck.externalGridShiftAllowed() && deck.externalGridEditMessage().contains("Dynamic")
                    && deck.beatgridLocked() && usbWrites == writesBefore
                    && deck.getTrackData()->getBeatGrid().size() == dynamicBefore.size(),
                "dynamic USB grid editing was not blocked at the native API");
        const auto dynamicAfter = deck.getTrackData()->getBeatGrid();
        for (std::size_t i = 0; i < dynamicBefore.size() && i < dynamicAfter.size(); ++i)
            require(dynamicBefore[i].positionSec == dynamicAfter[i].positionSec,
                    "a controller command shifted a dynamic USB grid");
        settings.setUsbLibraryReadEnabled(false);
        request["title"] = "Disabled USB read";
        deck.loadExternalTrack(request);
        require(deck.trackTitle() == "USB dynamic grid", "direct external loading bypassed the USB read setting");
        settings.setUsbLibraryReadEnabled(true);
        settings.setUsbLibraryWriteEnabled(false);
        request["trackId"] = "rekordbox:fixture-usb:without-phrases";
        request["title"] = "USB without phrases";
        request.remove("phrases");
        deck.loadExternalTrack(request);
        require(wait([&] { return deck.trackTitle() == "USB without phrases"; })
                    && deck.currentSegments().isEmpty(),
                "USB track without phrases retained the previous track's sections");
        deck.setPosition(.25 / deck.getDuration());
        require(wait([&] {
            const auto info = deck.beatDisplayInfo();
            return info.value("valid").toBool() && info.value("beatInBar").toInt() == 1
                && info.value("barNumber").toInt() == 1 && info.value("segmentLabel").toString().isEmpty();
        }), "USB grid did not start on the first imported downbeat");
        deck.play();
        require(wait([&] {
                    const auto state = deck.prepareUsbEject(QStringLiteral("fixture-usb"));
                    return state.has_value() && state->isEmpty();
                }) && deck.externalCacheReady() && deck.isPlaying(),
                "USB eject must wait for a complete cache while playback continues");
        deck.externalSourceUnavailable(QStringLiteral("fixture-usb"));
        require(deck.isPlaying() && deck.hasTrack() && !deck.usbRemovalNotice().isEmpty(),
                "confirmed USB removal must preserve the cached track and show a notice");
        deck.pause();
        deck.prepareForShutdown();
        bus.releaseResources();
        deck.releaseTransportReaders();
    }
    database.shutdown(true);
    const auto backupTime = database.lastManualBackupTime();
    require(backupTime.isValid(), "manual shutdown backup was not published");
    {
        LibraryDatabase reopened;
        if (require(reopened.open(), "cannot reopen library after manual backup")) {
            require(reopened.lastManualBackupTime() == backupTime,
                    "manual backup timestamp must survive reopening");
            reopened.shutdown(false);
            require(reopened.lastManualBackupTime() == backupTime,
                    "automatic mirror maintenance must not change the manual backup timestamp");
        }
    }
    settings.getAppProperties().closeFiles();
    return ok;
}

bool testSoundColorAdjust(QString& error)
{
    FxManager manager;
    manager.setSoundColorParam(0.83f);
    manager.setSoundColorAdjustEnabled(false);
    for (const auto* mode : {"Space", "D.Echo", "Crush", "Pitch", "Noise", "Sweep", "Filter"}) {
        manager.setSoundColorMode(QString::fromLatin1(mode));
        const float automatic = manager.effectiveSoundColorParam();
        manager.setSoundColorParam(0.0f);
        if (!(automatic > 0.0f && automatic < 1.0f)
            || manager.effectiveSoundColorParam() != automatic) {
            error = QStringLiteral("disabled Sound Color Adjust depends on its hidden value");
            return false;
        }
        manager.setSoundColorParam(1.0f);
        if (manager.effectiveSoundColorParam() != automatic) {
            error = QStringLiteral("hidden Sound Color Adjust still changes the effect");
            return false;
        }
    }
    manager.setSoundColorMode(QStringLiteral("Pitch"));
    if (std::abs(1.0f + 35.0f * manager.effectiveSoundColorParam() - 12.0f) > 0.001f) {
        error = QStringLiteral("single-knob Sound Color Pitch does not span one octave");
        return false;
    }
    manager.setSoundColorParam(0.83f);
    manager.setSoundColorAdjustEnabled(true);
    if (manager.effectiveSoundColorParam() != 0.83f) {
        error = QStringLiteral("re-enabling Sound Color Adjust lost its manual value");
        return false;
    }

    QTemporaryDir directory;
    if (!directory.isValid()) {
        error = QStringLiteral("cannot create Sound Color settings fixture");
        return false;
    }
    auto& settings = SettingsManager::getInstance();
    auto& properties = settings.getAppProperties();
    juce::PropertiesFile::Options options;
    options.applicationName = "sound-color-adjust-test";
    options.filenameSuffix = ".xml";
    options.folderName = directory.path().toStdString();
    options.osxLibrarySubFolder = "Application Support";
    if (!options.getDefaultFile().isAChildOf(juce::File(directory.path().toStdString()))) {
        error = QStringLiteral("Sound Color settings fixture escaped its temporary directory");
        return false;
    }
    properties.setStorageParameters(options);
    if (!settings.soundColorAdjustEnabled()) {
        error = QStringLiteral("Sound Color Adjust compatibility default is disabled");
        return false;
    }
    for (const bool enabled : {false, true}) {
        settings.setSoundColorAdjustEnabled(enabled);
        properties.closeFiles();
        if (settings.soundColorAdjustEnabled() != enabled) {
            error = QStringLiteral("Sound Color Adjust setting did not survive a settings reload");
            properties.closeFiles();
            return false;
        }
    }
    properties.closeFiles();
    return true;
}

bool testSharedSettingsMerge(QString& error)
{
    // Two running instances write one settings file: neither may lose the
    // other's changes.
    QTemporaryDir directory;
    auto& settings = SettingsManager::getInstance();
    auto& properties = settings.getAppProperties();
    juce::PropertiesFile::Options options;
    options.applicationName = "shared-settings-test";
    options.filenameSuffix = ".xml";
    options.folderName = directory.path().toStdString();
    options.osxLibrarySubFolder = "Application Support";
    options.millisecondsBeforeSaving = -1;
    properties.setStorageParameters(options);
    const juce::File file = properties.getUserSettings()->getFile();

    settings.setUiState("mergeA", "1");
    {
        // Another instance changes the file behind our back.
        juce::PropertiesFile other(file, options);
        other.setValue("UI/mergeB", "2");
        other.setValue("UI/mergeA", "other-wrote-this-too");
        other.save();
    }
    settings.setUiState("mergeC", "3"); // our write must keep B, and not resurrect an old A
    {
        juce::PropertiesFile check(file, options);
        if (check.getValue("UI/mergeB") != "2" || check.getValue("UI/mergeC") != "3") {
            error = QStringLiteral("a settings write lost another instance's change");
            properties.closeFiles();
            return false;
        }
    }
    if (settings.getUiState("mergeB") != QLatin1String("2")) {
        error = QStringLiteral("a change from another instance was not picked up");
        properties.closeFiles();
        return false;
    }
    properties.closeFiles();
    return true;
}

bool testUsbSettingsPersistence(QString& error)
{
    QTemporaryDir directory;
    auto& settings = SettingsManager::getInstance();
    auto& properties = settings.getAppProperties();
    juce::PropertiesFile::Options options;
    options.applicationName = "usb-access-test";
    options.filenameSuffix = ".xml";
    options.folderName = directory.path().toStdString();
    options.osxLibrarySubFolder = "Application Support";
    if (!directory.isValid() || !options.getDefaultFile().isAChildOf(juce::File(directory.path().toStdString()))) {
        error = "USB settings fixture escaped its temporary directory";
        return false;
    }
    properties.setStorageParameters(options);
    const auto check = [&](bool valid, const char* message) {
        if (!valid) error = QString::fromLatin1(message);
        return valid;
    };
    bool ok = check(settings.usbLibraryReadEnabled() && !settings.usbLibraryWriteEnabled(),
                    "USB settings defaults are not read-only");
    settings.setUsbLibraryWriteEnabled(true);
    properties.closeFiles();
    ok &= check(settings.usbLibraryWriteEnabled(), "USB write opt-in did not persist");
    settings.setUsbLibraryReadEnabled(false);
    properties.closeFiles();
    ok &= check(!settings.usbLibraryReadEnabled() && !settings.usbLibraryWriteEnabled(),
                "disabling USB reads did not revoke writes");
    settings.setUsbLibraryWriteEnabled(true);
    ok &= check(!settings.usbLibraryWriteEnabled(), "USB writes were enabled without reading");
    settings.setUsbLibraryReadEnabled(true);
    properties.closeFiles();
    ok &= check(settings.usbLibraryReadEnabled() && !settings.usbLibraryWriteEnabled(),
                "re-enabling USB reads silently re-enabled writing");
    properties.closeFiles();
    return ok;
}

bool testAnalysisSettingsAndPersistence(QString& error)
{
    const auto require = [&error](bool value, const char* message) {
        if (!value && error.isEmpty()) error = QString::fromLatin1(message);
        return value;
    };
    QTemporaryDir directory;
    if (!require(directory.isValid(), "analysis fixture directory unavailable")) return false;
    auto& settings = SettingsManager::getInstance();
    auto& properties = settings.getAppProperties();
    properties.closeFiles();
    juce::PropertiesFile::Options storage;
    storage.applicationName = "analysis-test"; storage.filenameSuffix = ".xml";
    storage.folderName = directory.path().toStdString(); storage.osxLibrarySubFolder = "Application Support";
    if (!require(storage.getDefaultFile().isAChildOf(juce::File(directory.path().toStdString())), "analysis fixture escaped temporary directory")) return false;
    properties.setStorageParameters(storage);
    if (!require(settings.analysisProfile() == QLatin1String("electronic") && settings.analysisMinBpm() == 65
        && settings.analysisMaxBpm() == 190, "electronic analysis is not the broad-range default")) return false;
    settings.setAnalysisProfile(QStringLiteral("legacy"));
    settings.setAnalysisMinBpm(90); settings.setAnalysisMaxBpm(230);
    const auto queued = settings.analysisOptions();
    properties.closeFiles();
    if (!require(settings.analysisProfile() == QLatin1String("legacy") && settings.analysisMinBpm() == 90
        && settings.analysisMaxBpm() == 230, "analysis preferences did not survive reload")) return false;
    settings.setAnalysisProfile(QStringLiteral("electronic"));
    if (!require(settings.analysisMinBpm() == 65 && settings.analysisMaxBpm() == 190
        && queued.profile == analysis::AnalysisProfile::Legacy, "profiles or queued options contaminated one another")) return false;
    {
        int writes = 0;
        LibraryDatabase database;
        if (!require(database.open(), "analysis database migration failed")) return false;
        if (!require(database.addTrack("analysis-track", "Analysis", "Fixture", 10, directory.filePath("track.wav")), "analysis fixture track insertion failed")) return false;
        if (!require(database.addToFavorites("analysis-track"), "cannot favorite status fixture")) return false;
        const auto status = [&] {
            return database.getFavoriteTracks().value(0).toMap().value("libraryStatus").toString();
        };
        if (!require(status() == "unanalyzed", "a new track must show pending analysis")) return false;
        QObject::connect(&database, &LibraryDatabase::analysisUpdated, &database, [&](const QString&) { ++writes; });
        const auto wait = [&](int count) {
            QElapsedTimer timer; timer.start();
            while (writes < count && timer.elapsed() < 5000) {
                QCoreApplication::processEvents(); QThread::msleep(1);
            }
            return writes >= count;
        };
        analysis::AnalysisResult manual;
        manual.complete = manual.validated = true;
        manual.sections.phrase = 1;
        manual.bpm = 128; manual.sampleRate = 44100; manual.firstBeatSample = 8820;
        manual.detectedKey = "8A"; manual.beatFingerprint = "manual";
        manual.beatGrid.lockedByUser = manual.beatGrid.userModified = true;
        manual.beatGrid.type = TrackData::BeatGridType::ConstantTempo;
        for (int i = 0; i < 8; ++i) {
            TrackData::BeatMarker marker; marker.positionSec = .2 + i * 60.0 / 128;
            marker.beatInBar = i % 4 + 1; manual.beats.push_back(marker);
        }
        if (!require(database.requestAnalysisPersistence("analysis-track", manual) && wait(1), "manual grid fixture did not persist")) return false;
        if (!require(status() == "stale", "previous phrase version must be flagged")) return false;
        auto automatic = manual;
        automatic.bpm = 90; automatic.firstBeatSample = 100; automatic.sampleRate = 48000;
        automatic.beatGrid.lockedByUser = automatic.beatGrid.userModified = false;
        automatic.identity.optionsFingerprint = settings.analysisOptions().fingerprint();
        automatic.beatFingerprint = automatic.keyFingerprint = automatic.identity.optionsFingerprint;
        automatic.sections.beatGrid = 4; automatic.sections.key = 2;
        automatic.detectedKey = "9A";
        automatic.keyEvidence = {{"margin", .125}};
        if (!require(database.requestAnalysisPersistence("analysis-track", automatic) && wait(2), "automatic analysis did not persist")) return false;
        LibraryDatabase::AnalysisSnapshot snapshot;
        if (!require(database.tryGetAnalysisData("analysis-track", &snapshot) && snapshot.bpm == 128
            && snapshot.firstBeatSample == 8820 && snapshot.sampleRate == 44100 && snapshot.beatGrid.size() == 8
            && snapshot.beatGrid.front().positionSec == .2 && snapshot.beatFingerprint == "manual"
            && snapshot.key == "9A" && snapshot.keyEvidence.value("margin").toDouble() == .125
            && snapshot.keyFingerprint == automatic.keyFingerprint,
            "automatic analysis overwrote a protected grid or lost the new key provenance")) return false;

        auto lockedUpdate = manual;
        lockedUpdate.identity.optionsFingerprint = automatic.identity.optionsFingerprint;
        lockedUpdate.detectedKey = automatic.detectedKey;
        lockedUpdate.sections.phrase = analysis::AnalysisSectionVersions::current().phrase;
        lockedUpdate.phrases = {{QStringLiteral("Intro"), 0.0f, 5.0f, {}, 1.0f}};
        if (!require(database.requestAnalysisPersistence("analysis-track", lockedUpdate, LibraryDatabase::AnalysisWriter::Library)
                     && !database.requestAnalysisPersistence("analysis-track", manual)
                     && wait(3) && status() == "current",
                     "a refreshed locked track must become current and reject an older automatic write")) return false;
        // Collection health: the fixture's audio file was never written, so it is missing
        // until relocation finds it in a subfolder.
        QVariantMap healthResult;
        QObject::connect(&database, &LibraryDatabase::healthTaskFinished, &database,
                         [&](const QString&, const QVariantMap& result) { healthResult = result; });
        const auto waitHealth = [&] {
            QElapsedTimer timer; timer.start();
            while (database.healthBusy() && timer.elapsed() < 5000) {
                QCoreApplication::processEvents(); QThread::msleep(1);
            }
            return !database.healthBusy();
        };
        if (!require(database.collectionHealthSummary().value("missing").toInt() == 0
            && database.scanMissingFiles() && waitHealth()
            && status() == "missing" && healthResult.value("missing").toInt() == 1
            && database.collectionHealthSummary().value("missing").toInt() == 1,
            "missing-file scan did not flag the absent fixture")) return false;
        if (!require(database.setHealthIssueIgnored("analysis-track", "missing", true)
            && database.collectionHealthSummary().value("missing").toInt() == 0
            && database.collectionHealthSummary().value("missingIgnored").toInt() == 1
            && database.setHealthIssueIgnored("analysis-track", "missing", false),
            "health ignore marks are not applied")) return false;
        QDir(directory.path()).mkpath("moved");
        QFile moved(directory.filePath("moved/track.wav"));
        if (!require(moved.open(QIODevice::WriteOnly), "relocation fixture not writable")) return false;
        moved.close();
        if (!require(database.relocateMissingTracks(directory.path()) && waitHealth()
            && status() == "current" && healthResult.value("relocated").toInt() == 1
            && database.collectionHealthSummary().value("missing").toInt() == 0
            && database.trackIdForFilePath(directory.filePath("moved/track.wav")) == "analysis-track",
            "relocation did not repoint the missing track")) return false;

        // Rekordbox XML: enrich the known track, add a new one with a locked grid and playlist.
        QFile created(directory.filePath("moved/new track.wav"));
        if (!require(created.open(QIODevice::WriteOnly), "rekordbox fixture not writable")) return false;
        created.close();
        const QString knownUrl = QUrl::fromLocalFile(directory.filePath("moved/track.wav")).toEncoded();
        const QString newUrl = QUrl::fromLocalFile(directory.filePath("moved/new track.wav")).toEncoded();
        QFile xml(directory.filePath("rekordbox.xml"));
        if (!require(xml.open(QIODevice::WriteOnly), "rekordbox xml not writable")) return false;
        xml.write(QStringLiteral(
            "<DJ_PLAYLISTS><COLLECTION>"
            "<TRACK TrackID=\"1\" Name=\"Known\" Rating=\"255\" Tonality=\"Am\" TotalTime=\"10\" Location=\"%1\">"
            "<TEMPO Inizio=\"0.1\" Bpm=\"100\" Battito=\"1\"/>"
            "<POSITION_MARK Name=\"Drop\" Type=\"0\" Start=\"2.5\" Num=\"3\" Red=\"255\" Green=\"0\" Blue=\"0\"/></TRACK>"
            "<TRACK TrackID=\"2\" Name=\"Fresh\" Artist=\"RB\" TotalTime=\"10\" AverageBpm=\"120\" Location=\"%2\">"
            "<TEMPO Inizio=\"0.25\" Bpm=\"120\" Battito=\"1\"/>"
            "<POSITION_MARK Name=\"\" Type=\"0\" Start=\"0.25\" Num=\"-1\"/>"
            "<POSITION_MARK Name=\"L\" Type=\"4\" Start=\"1\" End=\"3\" Num=\"-1\"/></TRACK>"
            "</COLLECTION><PLAYLISTS><NODE Type=\"0\" Name=\"ROOT\">"
            "<NODE Type=\"1\" Name=\"Gig\" KeyType=\"0\"><TRACK Key=\"2\"/><TRACK Key=\"1\"/></NODE>"
            "</NODE></PLAYLISTS></DJ_PLAYLISTS>").arg(knownUrl, newUrl).toUtf8());
        xml.close();
        if (!require(database.importRekordboxXml(QUrl::fromLocalFile(xml.fileName()).toString()) && waitHealth()
            && healthResult.value("ok").toBool() && healthResult.value("added").toInt() == 1
            && healthResult.value("updated").toInt() == 1 && healthResult.value("grids").toInt() == 1
            && healthResult.value("cues").toInt() == 1 && healthResult.value("loops").toInt() == 1
            && healthResult.value("playlists").toInt() == 1,
            "rekordbox import result is wrong")) return false;
        const QString freshId = database.trackIdForFilePath(directory.filePath("moved/new track.wav"));
        LibraryDatabase::AnalysisSnapshot fresh;
        if (!require(!freshId.isEmpty() && database.tryGetAnalysisData(freshId, &fresh) && !fresh.isAnalyzed
            && fresh.beatGridInfo.lockedByUser && fresh.bpm == 120 && fresh.beatGrid.size() == 20
            && std::abs(fresh.beatGrid.front().positionSec - 0.25) < 1e-6
            && std::abs(database.mainCuePointForTrack(freshId) - 0.25) < 1e-6
            && database.savedLoopsForTrack(freshId).size() == 1,
            "rekordbox grid/cues were not imported for the new track")) return false;
        LibraryDatabase::AnalysisSnapshot known;
        if (!require(database.tryGetAnalysisData("analysis-track", &known) && known.bpm == 128
            && known.beatFingerprint == "manual"
            && database.getTrackMeta("analysis-track").value("rating").toInt() == 5
            && database.cuePointsForTrack("analysis-track").size() == 1,
            "rekordbox import overwrote the locked grid or missed metadata")) return false;

        // Library-only metadata edits: single and batch, change notifications and tags.
        {
            int metaChanges = 0;
            const QMetaObject::Connection metaConnection = QObject::connect(
                &database, &LibraryDatabase::trackMetaChanged, &database, [&metaChanges] { ++metaChanges; });
            const QVariantMap before = database.getTrackMeta("analysis-track");
            const bool single = database.updateTrackMetadata("analysis-track", {{"artist", "  Edited Artist "}, {"genre", "Techno"}});
            const QVariantMap edited = database.getTrackMeta("analysis-track");
            const int batch = database.updateTracksMetadata({"analysis-track", freshId, "no-such-track"},
                                                            {{"rating", 4}, {"color", "#40c040"}, {"energy", 9}});
            const QString tagId = database.createTag("Warm-up");
            const int tagged = database.addTagToTracks({"analysis-track", freshId}, tagId);
            QObject::disconnect(metaConnection);
            if (!require(single && edited.value("artist") == "Edited Artist" && edited.value("genre") == "Techno"
                && edited.value("title") == database.getTrackMeta("analysis-track").value("title"),
                "single metadata edit was not stored or changed the wrong field")) return false;
            if (!require(batch == 2 && database.getTrackMeta(freshId).value("rating").toInt() == 4
                && database.getTrackMeta("analysis-track").value("color") == "#40C040"
                && database.getTrackMeta("analysis-track").value("energy") == before.value("energy"),
                "batch metadata edit missed a track or accepted an invalid energy")) return false;
            if (!require(metaChanges >= 3, "metadata edits must announce each changed track")) return false;
            if (!require(tagged == 2 && database.getTagsForTrack(freshId).size() == 1
                && database.getTagsForTrack("analysis-track").size() == 1,
                "batch tagging failed")) return false;
            database.updateTrackMetadata("analysis-track", {{"artist", before.value("artist")}, {"genre", before.value("genre")}});
        }

        // Music folder sync: new files are added, moved files are found again with their data,
        // copies are not added twice, and nothing happens unless the user asks.
        {
            // A small tagged WAV: artist and title live in a RIFF INFO chunk, like in real files.
            const auto writeWav = [](const QString& path, int seconds, const QString& artist, const QString& title) {
                QDir().mkpath(QFileInfo(path).absolutePath());
                QFile file(path);
                if (!file.open(QIODevice::WriteOnly))
                    return false;
                QByteArray body;
                const auto le32 = [&body](quint32 v) { for (int i = 0; i < 4; ++i) body.append(char((v >> (8 * i)) & 0xff)); };
                const auto le16 = [&body](quint16 v) { body.append(char(v & 0xff)); body.append(char(v >> 8)); };
                const quint32 rate = 8000, bytes = rate * 2 * quint32(seconds);
                body += "WAVEfmt "; le32(16); le16(1); le16(1); le32(rate); le32(rate * 2); le16(2); le16(16);
                body += "data"; le32(bytes); body += QByteArray(int(bytes), '\0');
                QByteArray info("INFO");
                const auto addText = [&info](const char* id, const QString& text) {
                    QByteArray value = text.toUtf8() + '\0';
                    if (value.size() % 2) value += '\0';
                    info += id;
                    for (int i = 0; i < 4; ++i) info.append(char((quint32(value.size()) >> (8 * i)) & 0xff));
                    info += value;
                };
                addText("INAM", title);
                addText("IART", artist);
                body += "LIST";
                for (int i = 0; i < 4; ++i) body.append(char((quint32(info.size()) >> (8 * i)) & 0xff));
                body += info;
                QByteArray riff("RIFF");
                for (int i = 0; i < 4; ++i) riff.append(char((quint32(body.size()) >> (8 * i)) & 0xff));
                file.write(riff);
                file.write(body);
                file.close();
                // Looks like a finished download, not a file that is still being written.
                return file.open(QIODevice::ReadWrite)
                    && file.setFileTime(QDateTime::currentDateTime().addSecs(-3600), QFileDevice::FileModificationTime);
            };
            auto* sync = qobject_cast<LibraryFolderSync*>(database.folderSyncObject());
            const QString watch = directory.filePath("watch");
            const QString first = watch + "/Artist A/first song.wav";
            const QString second = watch + "/Artist B/second song.wav";
            const auto scan = [&sync]() {
                bool done = false;
                const auto connection = QObject::connect(sync, &LibraryFolderSync::scanningChanged, sync,
                                                         [&done, &sync] { if (!sync->scanning()) done = true; });
                sync->scanNow();
                QElapsedTimer timer;
                timer.start();
                while (!done && timer.elapsed() < 30000) {
                    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                    QThread::msleep(2);
                }
                QObject::disconnect(connection);
                return done;
            };
            if (!require(sync && !sync->enabled() && writeWav(first, 3, "Artist A", "First Song") && writeWav(second, 4, "Artist B", "Second Song"),
                         "folder sync must exist, be off by default and fixtures must be written")) return false;
            // Only the fixture folder: the default music folder belongs to whoever runs the test.
            for (const QString& folder : sync->folders()) sync->removeFolder(folder);
            sync->addFolder(watch);
            sync->addFolder(watch + "/Artist A");   // inside a watched folder: ignored
            if (!require(sync->folders().contains(watch) && database.trackIdForFilePath(first).isEmpty(),
                         "adding a folder must not import anything by itself")) return false;
            const bool firstScanDone = scan();
            if (!require(firstScanDone && !database.trackIdForFilePath(first).isEmpty()
                && !database.trackIdForFilePath(second).isEmpty()
                && sync->status().contains("2 new"), "the first scan must add both files")) return false;

            // The user's data stays with the track when its file moves.
            const QString firstId = database.trackIdForFilePath(first);
            const QString moved = watch + "/Artist B/first song.wav";
            if (!require(database.setTrackRating(firstId, 4) && QFile::rename(first, moved),
                         "folder sync move fixture")) return false;
            if (!require(scan() && database.trackIdForFilePath(moved) == firstId
                && database.trackIdForFilePath(first).isEmpty()
                && database.getTrackMeta(firstId).value("rating").toInt() == 4
                && sync->status().contains("0 new") && sync->status().contains("1 found again"),
                "a moved file must be found again and keep its rating")) return false;

            // Renamed as well as moved: the tags still identify the recording.
            const QString renamed = watch + "/Artist A/Totally Different Name.wav";
            if (!require(QFile::rename(moved, renamed), "folder sync rename fixture")) return false;
            if (!require(scan() && database.trackIdForFilePath(renamed) == firstId
                && database.trackIdForFilePath(moved).isEmpty()
                && database.getTrackMeta(firstId).value("rating").toInt() == 4
                && sync->status().contains("1 found again"),
                "a renamed file must be found again through its tags")) return false;

            // A copy of an intact track is not a second track.
            const QString copy = watch + "/copy of second.wav";
            if (!require(writeWav(copy, 4, "Artist B", "Second Song"), "folder sync copy fixture")) return false;
            if (!require(scan() && database.trackIdForFilePath(copy).isEmpty(),
                         "a copy of an intact track must not be added")) return false;

            // Settings are kept in the library; removing a folder stops it from being scanned.
            if (!require(database.getSetting("folderSync.folders").contains(watch)
                && database.getSetting("folderSync.enabled") == "0", "folder sync settings were not stored")) return false;
            sync->removeFolder(watch);
            if (!require(!sync->folders().contains(watch), "folder was not removed")) return false;
            // The later checks count the library's tracks: leave only what the test found before.
            if (!require(database.removeTrackFromLibrary(firstId)
                && database.removeTrackFromLibrary(database.trackIdForFilePath(second)),
                "folder sync fixtures could not be removed")) return false;
        }

        const auto waitForBatch = [](const LibraryAnalysisManager& manager) {
            QElapsedTimer timer;
            timer.start();
            while (manager.running() && timer.elapsed() < 20000) {
                QCoreApplication::processEvents();
                QThread::msleep(1);
            }
            return !manager.running();
        };
        {
            LibraryAnalysisManager batch;
            batch.setLibraryDatabase(&database);
            batch.analyzeAll(false);
            if (!require(waitForBatch(batch) && batch.total() == 1 && batch.completed() == 1
                         && batch.skipped() == 1 && batch.failed() == 0,
                         "missing-only batch must skip the empty file and exclude the analyzed track")) return false;
        }
#if BROCKDJ_HAS_BEAT_THIS
        const auto trackPath = directory.filePath(QStringLiteral("neural-reanalysis.wav"));
        const auto writeRhythm = [&] {
            constexpr int rate = 22050;
            juce::WavAudioFormat format;
            std::unique_ptr<juce::OutputStream> file = juce::File(trackPath.toStdString()).createOutputStream();
            if (!file) return false;
            auto writer = format.createWriterFor(file, juce::AudioFormatWriterOptions{}
                .withSampleRate(rate).withNumChannels(1).withBitsPerSample(16));
            if (!writer) return false;
            juce::AudioBuffer<float> samples(1, rate * 8);
            for (int i = 0; i < samples.getNumSamples(); ++i) {
                const double time = double(i) / rate;
                const double beat = std::fmod(time, 0.5);
                const double accent = std::fmod(time, 2.0) < .5 ? 1.0 : .65;
                samples.setSample(0, i, static_cast<float>(accent
                    * std::sin(juce::MathConstants<double>::twoPi * 80 * beat) * std::exp(-beat * 65)));
            }
            return writer->writeFromAudioSampleBuffer(samples, 0, samples.getNumSamples());
        };
        const auto trackId = QStringLiteral("neural-reanalysis");
        if (!require(writeRhythm() && database.addTrack(trackId, "Reanalysis", "Fixture", 8, trackPath),
                     "cannot create neural reanalysis fixture")) return false;
        {
            settings.setBeatAnalysisEngine(QStringLiteral("classic"));
            LibraryAnalysisManager batch;
            batch.setLibraryDatabase(&database);
            batch.analyzeAll(false);
            LibraryDatabase::AnalysisSnapshot stored;
            WaveformCache::RenderInfo renderInfo;
            const bool finished = waitForBatch(batch);
            if (!require(finished && batch.total() == 2 && batch.completed() == 2
                         && batch.skipped() == 1 && batch.failed() == 0
                         && database.tryGetAnalysisData(trackId, &stored) && stored.isAnalyzed
                         && WaveformCache::inspectRenderCache(trackPath, TrackData::WAVEFORM_POINTS_PER_SECOND, &renderInfo),
                         "missing-only batch must analyze available audio and write the deck waveform cache")) {
                qWarning() << "Batch finished:" << finished << "total:" << batch.total()
                           << "completed:" << batch.completed() << "skipped:" << batch.skipped()
                           << "failed:" << batch.failed() << "analyzed:" << stored.isAnalyzed
                           << "stage:" << batch.currentStage() << "last result:" << batch.lastResult();
                return false;
            }
        }
        auto seeded = automatic;
        seeded.beatFingerprint = analysis::AnalysisOptions{}.dspFingerprint();
        const auto nextWrite = writes + 1;
        if (!require(database.requestAnalysisPersistence(trackId, seeded) && wait(nextWrite),
                     "cannot seed a Classic grid for reanalysis")) return false;

        auto runLibraryAnalysis = [&](const QString& selection) {
            bool sawSaving = false;
            LibraryAnalysisManager manager;
            manager.setLibraryDatabase(&database);
            QObject::connect(&manager, &LibraryAnalysisManager::progressChanged, &manager, [&] {
                const auto stage = manager.currentStage();
                if (stage == QStringLiteral("Save analysis to library"))
                    sawSaving |= manager.running() && manager.currentProgress() < 1.0;
            });
            manager.analyzeTrack(trackId, trackPath, QStringLiteral("Reanalysis"), selection);
            QElapsedTimer timer;
            timer.start();
            while (manager.running() && timer.elapsed() < 20000) {
                QCoreApplication::processEvents();
                QThread::msleep(1);
            }
            LibraryDatabase::AnalysisSnapshot stored;
#if BROCKDJ_HAS_LINKSEG
            const auto sections = database.trackSegmentsForTrack(trackId);
            if (sections.empty() || !std::ranges::all_of(sections, [](const auto& segment) {
                    const auto row = segment.toMap();
                    const auto evidence = row.value(QStringLiteral("structureEvidence")).toMap();
                    return row.value(QStringLiteral("analysisSource")).toString().startsWith(QLatin1String("linkseg-7c-"))
                        && evidence.value(QStringLiteral("classification")).toMap()
                            .contains(QStringLiteral("originalLabel"))
                        && evidence.value(QStringLiteral("vocal")).toMap()
                            .contains(QStringLiteral("observedCoverage"));
                }))
                return false;
#endif
            return !manager.running() && manager.completed() == 1 && manager.failed() == 0
                && sawSaving && manager.lastResult().contains(QStringLiteral("Beat This! Small"))
                && database.tryGetAnalysisData(trackId, &stored)
                && stored.beatFingerprint.contains(QLatin1String(":beat-this-small0-"))
                && std::abs(stored.bpm - 120.0) < 1.0;
        };
        const auto previousCacheDir = qgetenv("XDG_CONFIG_HOME");
        qputenv("XDG_CONFIG_HOME", directory.path().toUtf8());
        properties.getUserSettings()->removeValue("UI/beatAnalysisEngine");
        const auto defaults = settings.analysisOptions();
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        WaveformAnalyzer::ResultPtr refreshed;
        {
            WaveformAnalyzer analyzer(&formats);
            analyzer.setCompletionCallback([&](bool completed, auto, const QString&, auto result) {
                if (completed)
                    refreshed = std::move(result);
            });
            analyzer.startAnalysis(trackPath, 0.0, 1, seeded, defaults, false, true);
            (void)analyzer.waitForThreadToExit(20000);
            analyzer.shutdownAndJoin();
        }
        const bool defaultUpgradeWorks = defaults.beatEngine == analysis::BeatEngine::Small
            && refreshed && refreshed->beatFingerprint == defaults.fingerprint()
            && std::abs(refreshed->bpm - 120.0) < 1.0 && !refreshed->phrases.empty();
        AudioDeviceService devices;
        AudioPageCache cache(16 * 1024 * 1024);
        AudioEngine bus(cache);
        ControlClock clock;
        engine::sync::SyncCoordinator sync;
        bus.prepareToPlay(512, 48000);
        DjEngine deck(devices, cache, bus.deck(0), clock, sync, 0);
        deck.loadTrack(trackPath);
        const auto waitDeck = [&](auto ready) {
            QElapsedTimer timer;
            timer.start();
            while (!ready() && timer.elapsed() < 20000) {
                QCoreApplication::processEvents();
                clock.advanceForTesting(0.004);
                QThread::msleep(1);
            }
            return ready();
        };
        const bool unanalysedTrackLoaded = waitDeck([&] { return deck.hasTrack(); })
            && deck.getTrackData()->getBeatGridSnapshot()->empty();
        deck.play();
        const bool firstGridWhilePlaying = unanalysedTrackLoaded
            && waitDeck([&] { return !deck.getTrackData()->getBeatGridSnapshot()->empty(); })
            && deck.isPlaying();
        deck.pause();
        deck.ejectTrack();
        deck.setLibraryDatabase(&database);
        deck.loadTrack(trackPath);
        const bool loaded = waitDeck([&] { return deck.hasTrack(); });
        deck.play();
        const bool phrasesWhilePlaying = loaded && waitDeck([&] { return !deck.currentSegments().isEmpty(); })
            && deck.isPlaying() && deck.getTrackData()->getBpm() == seeded.bpm;
        // Make it possible to distinguish the stored reanalysis from the phrase preview.
        deck.getTrackData()->setSegmentsData({{QStringLiteral("Old phrase"), 0.0f, 8.0f, {}, 1.0f}});
        settings.setBeatAnalysisEngine(QStringLiteral("classic"));
        const bool overrideWorks = runLibraryAnalysis(QStringLiteral("small"))
            && settings.beatAnalysisEngine() == QLatin1String("classic");
        const QVariantList storedPhrases = database.trackSegmentsForTrack(trackId);
        const bool reanalysisUpdatesPlayingDeck = deck.isPlaying() && !storedPhrases.isEmpty()
            && storedPhrases.front().toMap().value("label") != QStringLiteral("Old phrase")
            && deck.currentSegments() == storedPhrases && deck.getTrackData()->getBpm() == seeded.bpm;
        deck.pause();
        for (int tick = 0; tick < 5; ++tick)
            clock.advanceForTesting(0.004);
        const bool olderDeckResultDidNotWin = deck.currentSegments() == storedPhrases
            && deck.getTrackData()->getBpm() == seeded.bpm;
        settings.setBeatAnalysisEngine(QStringLiteral("small"));
        LibraryAnalysisManager batch;
        batch.setLibraryDatabase(&database);
        const bool alternateAdded = database.addTrack(trackId, "Reanalysis", "Fixture", 8,
                                                      directory.filePath("absent-first-location.wav"));
        // Re-seed with a different automatic grid so the batch has to replace
        // it, not just report success using the prior Small fingerprint.
        const auto batchSeedWrite = writes + 1;
        const bool seedStored = database.requestAnalysisPersistence(trackId, seeded) && wait(batchSeedWrite);
        batch.analyzeAll(true);
        LibraryDatabase::AnalysisSnapshot batchResult;
        const bool preferenceWorks = waitForBatch(batch) && alternateAdded && seedStored
            && batch.total() == 3 && batch.completed() == 3 && batch.skipped() == 2 && batch.failed() == 0
            && database.tryGetAnalysisData(trackId, &batchResult)
            && batchResult.beatFingerprint == settings.analysisOptions().fingerprint()
            && std::abs(batchResult.bpm - 120.0) < 1.0;
        deck.prepareForShutdown();
        bus.releaseResources();
        deck.releaseTransportReaders();
        if (previousCacheDir.isNull()) qunsetenv("XDG_CONFIG_HOME");
        else qputenv("XDG_CONFIG_HOME", previousCacheDir);
        if (!require(defaultUpgradeWorks, "default Hybrid must replace a seeded Classic grid and rebuild its phrases")
            || !require(firstGridWhilePlaying, "the first neural beatgrid must appear without pausing playback")
            || !require(phrasesWhilePlaying, "Hybrid phrases must appear during playback without changing the live grid")
            || !require(overrideWorks, "one-track AI override did not run and store Small independently of Settings")
            || !require(reanalysisUpdatesPlayingDeck, "stored reanalysis must replace old displayed phrases while playback continues")
            || !require(olderDeckResultDidNotWin, "pausing must not replace library reanalysis with an older deck result")
            || !require(preferenceWorks, "batch reanalysis did not replace the old grid using the available alternate location"))
            return false;
        // Optional end-to-end regression for a local recording. Analyze a
        // temporary copy so neither sidecar data nor a user's library changes.
        const auto source = qEnvironmentVariable("BROCKDJ_TEST_ANALYSIS_AUDIO");
        if (!source.isEmpty()) {
            const QString copy = directory.filePath("reference." + QFileInfo(source).suffix());
            const QString id = QStringLiteral("local-analysis-reference");
            if (!require(QFile::copy(source, copy) && database.addTrack(id, "Local", "Reference", 0, copy)
                         && database.addToFavorites(id), "Cannot stage local analysis reference")) return false;
            LibraryAnalysisManager manager;
            manager.setLibraryDatabase(&database);
            manager.analyzeTrack(id, copy, "Local", "small");
            QElapsedTimer timer;
            timer.start();
            while (manager.running() && timer.elapsed() < 240000) {
                QCoreApplication::processEvents();
                QThread::msleep(5);
            }
            WaveformCache::RenderInfo info;
            LibraryDatabase::AnalysisSnapshot data;
            const auto rows = database.getFavoriteTracks();
            const bool current = std::ranges::any_of(rows, [](const auto& value) {
                const auto row = value.toMap();
                return row.value("trackId") == "local-analysis-reference" && row.value("libraryStatus") == "current";
            });
            if (!require(!manager.running() && !manager.failed() && manager.completed() == 1,
                         "Library analysis failed for local audio")
                || !require(database.tryGetAnalysisData(id, &data) && data.bpm > 0
                            && data.beatFingerprint == settings.analysisOptions().fingerprint(),
                            "No hybrid grid stored for reference")
                || !require(WaveformCache::inspectRenderCache(copy, TrackData::WAVEFORM_POINTS_PER_SECOND,
                            &info, false) && !info.overview.isEmpty(), "Missing library preview")
                || !require(current, "Reference library row is stale")) return false;
            qInfo() << "Local reference" << data.bpm << info.overview.size() << "bins, current";
        }
#endif
    }
    properties.closeFiles();
    return true;
}

bool testFxManagerControls(QString& error)
{
    const auto require = [&error](bool condition, const QString& message) {
        if (!condition && error.isEmpty())
            error = message;
        return condition;
    };
    FxManager manager;
    for (const int unit : {1, 2}) {
        manager.setUnitEnabled(unit, true);
        if (!require(manager.unitEnabled(unit)
                         && (unit == 1 ? manager.wetDry1() : manager.wetDry2()) == 0.0f,
                     QStringLiteral("FX cold-start enable changed zero mix")))
            return false;
        manager.setUnitEnabled(unit, false);
    }
    int deck1BChangedCount = 0;
    int deck2BChangedCount = 0;
    int deck1AChangedCount = 0;
    int unit1EnabledChangedCount = 0;
    int unit2EnabledChangedCount = 0;
    int unit1WetDryChangedCount = 0;
    int unit2WetDryChangedCount = 0;
    QObject::connect(&manager, &FxManager::deck1BChanged,
                     [&] { ++deck1BChangedCount; });
    QObject::connect(&manager, &FxManager::deck2BChanged,
                     [&] { ++deck2BChangedCount; });
    QObject::connect(&manager, &FxManager::deck1AChanged,
                     [&] { ++deck1AChangedCount; });
    QObject::connect(&manager, &FxManager::enabled1Changed,
                     [&] { ++unit1EnabledChangedCount; });
    QObject::connect(&manager, &FxManager::enabled2Changed,
                     [&] { ++unit2EnabledChangedCount; });
    QObject::connect(&manager, &FxManager::wetDry1Changed,
                     [&] { ++unit1WetDryChangedCount; });
    QObject::connect(&manager, &FxManager::wetDry2Changed,
                     [&] { ++unit2WetDryChangedCount; });

    const QMetaObject* const metaObject = manager.metaObject();
    const int deck1BPropertyIndex = metaObject->indexOfProperty("deck1B");
    const int deck2BPropertyIndex = metaObject->indexOfProperty("deck2B");
    const int enabledPropertyIndex = metaObject->indexOfProperty("enabled1");
    if (!require(deck1BPropertyIndex >= 0 && deck2BPropertyIndex >= 0 &&
                     enabledPropertyIndex >= 0,
                 QStringLiteral("FxManager QObject properties are missing")))
        return false;
    const QMetaProperty deck1BProperty =
        metaObject->property(deck1BPropertyIndex);
    const QMetaProperty deck2BProperty =
        metaObject->property(deck2BPropertyIndex);
    if (!require(deck1BProperty.isValid() && deck1BProperty.isWritable() &&
                     deck2BProperty.isValid() && deck2BProperty.isWritable(),
                 QStringLiteral("FxManager deck assignment property is not writable")) ||
        !require(enabledPropertyIndex >= 0 &&
                     !metaObject->property(enabledPropertyIndex).isWritable(),
                 QStringLiteral("FxManager enabled property is unexpectedly writable")))
        return false;

    deck1BProperty.write(&manager, true);
    deck1BProperty.write(&manager, true);
    deck2BProperty.write(&manager, true);
    deck2BProperty.write(&manager, true);
    manager.setDeckAssignment(1, 1, true);
    manager.setDeckAssignment(1, 1, true);
    if (!require(deck1BProperty.read(&manager).toBool() &&
                     deck2BProperty.read(&manager).toBool() &&
                     deck1BChangedCount == 1 && deck2BChangedCount == 1,
                 QStringLiteral("FX assignment properties/signals did not de-duplicate per unit")) ||
        !require(manager.deck1A() && deck1AChangedCount == 1,
                 QStringLiteral("setDeckAssignment did not de-duplicate assignment signals")))
        return false;

    manager.setEffectType(1, QStringLiteral("Echo"));
    manager.setEffectType(2, QStringLiteral("Reverb"));
    manager.setWetDry(1, 0.7f);
    manager.setWetDry(2, 0.4f);
    if (!require(manager.effectType1() == QStringLiteral("Echo") &&
                     manager.effectType2() == QStringLiteral("Reverb") &&
                     qFuzzyCompare(manager.wetDry1(), 0.7f) &&
                     qFuzzyCompare(manager.wetDry2(), 0.4f),
                 QStringLiteral("FX units did not retain independent type and mix state")) ||
        !require(!manager.enabled1() && !manager.enabled2() &&
                     unit1EnabledChangedCount == 0 && unit2EnabledChangedCount == 0,
                 QStringLiteral("setting FX type or mix implicitly enabled a unit")))
        return false;

    manager.setUnitEnabled(1, true);
    if (!require(manager.enabled1() && !manager.enabled2() &&
                     unit1EnabledChangedCount == 1 && unit2EnabledChangedCount == 0 &&
                     unit1WetDryChangedCount == 1 && unit2WetDryChangedCount == 1,
                 QStringLiteral("enabling unit 1 changed unit 2 or emitted unexpected signals")))
        return false;

    manager.setUnitEnabled(2, true);
    manager.setUnitEnabled(1, false);
    manager.setWetDry(1, 0.2f);
    if (!require(!manager.enabled1() && manager.enabled2() &&
                     unit1EnabledChangedCount == 2 && unit2EnabledChangedCount == 1 &&
                     qFuzzyCompare(manager.wetDry1(), 0.2f) &&
                     qFuzzyCompare(manager.wetDry2(), 0.4f) &&
                     unit1WetDryChangedCount == 2 && unit2WetDryChangedCount == 1,
                 QStringLiteral("FX unit enable and mix updates were not isolated")))
        return false;

    return true;
}

bool testBeatFxFirstHardwareEngage(QString& error)
{
    ControlClock clock;
    ParameterStore store;
    FxManager fx;
    MidiControllerManager midi(&store, clock, nullptr,
                               MidiControllerManager::HardwareAccess::Disabled);
    midi.connectDecks(nullptr, nullptr, nullptr, nullptr);
    midi.connectFxManager(&fx);
    const auto send = [&store](const char* id, float value) {
        store.setMidiParameter(QString::fromLatin1(id), value);
    };
    const auto require = [&error](bool condition, const QString& message) {
        if (!condition && error.isEmpty())
            error = message;
        return condition;
    };
    if (!require(fx.soundColorMode() == QStringLiteral("None"),
                 QStringLiteral("Sound Color was selected at startup")))
        return false;
    midi.selectMapping(flx10::kMappingLabel);
    const auto sendWire = [&midi](juce::uint8 status, int note, int velocity) {
        const juce::uint8 bytes[] {status, static_cast<juce::uint8>(note),
                                  static_cast<juce::uint8>(velocity)};
        static_cast<juce::MidiInputCallback&>(midi).handleIncomingMidiMessage(
            nullptr, juce::MidiMessage(bytes, 3));
        QCoreApplication::sendPostedEvents(&midi, QEvent::MetaCall);
    };
    const auto sendColorWire = [&sendWire](int note, int velocity) { sendWire(0x96, note, velocity); };
    sendWire(0x94, 0x23, 0x7f);
    sendWire(0x94, 0x23, 0x00);
    sendWire(0x94, 0x24, 0x7f);
    sendWire(0x94, 0x11, 0x7f);
    const auto displayState = midi.flx10BeatFxDiagnostics();
    if (!require(fx.effectType1() == QStringLiteral("Reverb") && fx.deck1B()
                     && displayState.value("channel") == QStringLiteral("CH 2")
                     && displayState.value("parameter") == QStringLiteral("50%"),
                 QStringLiteral("FLX10 replay did not select Reverb, CH 2 and its percentage")))
        return false;
    sendWire(0x94, 0x46, 0x7f);
    sendWire(0x94, 0x47, 0x7f);
    if (!require(fx.enabled1(), QStringLiteral("alternate FX state note unexpectedly changed engagement")))
        return false;
    sendWire(0x94, 0x46, 0x00);
    if (!require(!fx.enabled1(), QStringLiteral("latched FX off message did not disable the unit")))
        return false;
    sendWire(0x94, 0x6b, 0x7f);
    sendWire(0x94, 0x6b, 0x00);
    QThread::msleep(250);
    sendWire(0x94, 0x6b, 0x7f);
    sendWire(0x94, 0x6b, 0x00);
    if (!require(fx.manualBpm1(), QStringLiteral("shifted BEAT plus did not tap a manual BPM")))
        return false;
    sendWire(0x94, 0x66, 0x7f);
    sendWire(0x94, 0x66, 0x00);
    if (!require(!fx.manualBpm1(), QStringLiteral("shifted BEAT minus did not restore automatic BPM")))
        return false;
    const QStringList colorModes {
        QStringLiteral("Space"), QStringLiteral("D.Echo"), QStringLiteral("Crush"),
        QStringLiteral("Pitch"), QStringLiteral("Noise"), QStringLiteral("Filter")
    };
    for (int note = 0; note < colorModes.size(); ++note) {
        sendColorWire(note, 127);
        if (!require(fx.soundColorMode() == colorModes[note],
                     QStringLiteral("Sound Color wire ON failed for %1").arg(colorModes[note])))
            return false;
        sendColorWire(note, 127);
        if (!require(fx.soundColorMode() == colorModes[note],
                     QStringLiteral("repeated Sound Color wire ON toggled off")))
            return false;
        sendColorWire(note, 0);
        if (!require(fx.soundColorMode() == QStringLiteral("None"),
                     QStringLiteral("Sound Color zero-velocity wire OFF was dropped")))
            return false;
    }
    sendColorWire(5, 127);
    sendColorWire(4, 127);
    sendColorWire(5, 0);
    if (!require(fx.soundColorMode() == QStringLiteral("Noise"),
                 QStringLiteral("late wire OFF for Filter cleared Noise")))
        return false;
    sendColorWire(4, 0);
    sendColorWire(3, 127);
    sendColorWire(3, 0);
    sendColorWire(3, 127);
    if (!require(fx.soundColorMode() == QStringLiteral("Pitch"),
                 QStringLiteral("Sound Color wire re-selection required two presses")))
        return false;
    sendColorWire(3, 0);
    if (!require(fx.soundColorMode() == QStringLiteral("None"),
                 QStringLiteral("Sound Color wire OFF left a mode selected")))
        return false;
    send("deckA_sound_color", 1.0f);
    if (!require(fx.soundColorMode() == QStringLiteral("None"),
                 QStringLiteral("turning an unassigned Color knob selected an effect")))
        return false;
    send("sound_color_fx_filter", 1.0f);
    if (!require(fx.soundColorMode() == QStringLiteral("Filter"),
                 QStringLiteral("Sound Color button failed to select Filter")))
        return false;
    send("sound_color_fx_filter", 1.0f);
    if (!require(fx.soundColorMode() == QStringLiteral("Filter"),
                 QStringLiteral("repeated Sound Color ON toggled off the selection")))
        return false;
    send("sound_color_fx_filter", 0.0f);
    if (!require(fx.soundColorMode() == QStringLiteral("None"),
                 QStringLiteral("Sound Color OFF failed to deselect")))
        return false;
    send("sound_color_fx_filter", 1.0f);
    if (!require(fx.soundColorMode() == QStringLiteral("Filter"),
                 QStringLiteral("Sound Color ON after OFF failed to select")))
        return false;
    send("sound_color_fx_noise", 1.0f);
    send("sound_color_fx_filter", 0.0f);
    if (!require(fx.soundColorMode() == QStringLiteral("Noise"),
                 QStringLiteral("previous Sound Color OFF cleared the new selection")))
        return false;
    send("sound_color_fx_crush", 1.0f);
    send("sound_color_fx_noise", 0.0f);
    if (!require(fx.soundColorMode() == QStringLiteral("Crush"),
                 QStringLiteral("Sound Color mode replacement failed")))
        return false;
    send("sound_color_fx_crush", 0.0f);
    send("beat_fx_select_2", 1.0f);
    send("beat_fx_channel_deck_a", 1.0f);
    send("beat_fx_level_depth", 0.7f);
    if (!require(!fx.enabled1(), QStringLiteral("hardware FX selectors/knob engaged the unit")))
        return false;

    // This is the cold-start path: wetDry1 is still zero, while the physical
    // knob has already reported 0.7. Its synchronous notification used to
    // replace the pending ON with the unit's old disabled state.
    send("beat_fx_on", 1.0f);
    if (!require(fx.enabled1() && midi.beatFxActive() && fx.deck1A()
                     && fx.effectType1() == QStringLiteral("Echo")
                     && qFuzzyCompare(fx.wetDry1(), 0.7f),
                 QStringLiteral("first hardware FX ON was cancelled before UI activation")))
        return false;
    send("beat_fx_on", 0.0f);
    send("beat_fx_level_depth", 0.3f);
    send("beat_fx_on", 1.0f);
    if (!require(fx.enabled1() && midi.beatFxActive()
                     && qFuzzyCompare(fx.wetDry1(), 0.3f),
                 QStringLiteral("hardware FX re-engage lost the new knob depth")))
        return false;
    fx.setUnitEnabled(1, false);
    fx.setWetDry1(0.0f);
    send("beat_fx_on", 1.0f);
    if (!require(fx.enabled1() && midi.beatFxActive() && fx.wetDry1() == 0.0f,
                 QStringLiteral("hardware FX ON raised zero UI depth")))
        return false;
    send("beat_fx_on", 0.0f);
    send("beat_fx_level_depth", 0.0f);
    send("beat_fx_on", 1.0f);
    if (!require(fx.enabled1() && midi.beatFxActive() && fx.wetDry1() == 0.0f,
                 QStringLiteral("hardware FX ON raised the knob's zero depth")))
        return false;
    send("beat_fx_level_depth", 0.0005f);
    if (!require(fx.enabled1() && qFuzzyCompare(fx.wetDry1(), 0.0005f),
                 QStringLiteral("fine hardware FX depth was replaced by a default")))
        return false;
    send("beat_fx_on", 0.0f);
    send("beat_fx_on", 1.0f);
    if (!require(fx.enabled1() && qFuzzyCompare(fx.wetDry1(), 0.0005f),
                 QStringLiteral("hardware FX re-engage raised fine depth")))
        return false;
    send("beat_fx_channel_master", 1.0f);
    send("beat_fx_level_depth", 0.4f);
    if (!require(fx.enabled1() && fx.masterFxUnit() == 1 && !fx.deck1A() && !fx.deck1B()
                     && !fx.deck1C() && !fx.deck1D(),
                 QStringLiteral("Master FX also left per-deck instances assigned")))
        return false;
    send("beat_fx_select_5", 1.0f);
    const float previousDivision = fx.beatDiv1();
    fx.setPrimaryParam(1, 0.01f);
    const QList<float> reverbSteps {0.01f, 0.10f, 0.25f, 0.50f, 0.75f, 0.90f, 1.0f};
    for (const float expected : reverbSteps) {
        if (expected != reverbSteps.front())
            send("beat_fx_beat_plus", 1.0f);
        if (!require(qFuzzyCompare(fx.primaryParam1(), expected)
                         && fx.beatDiv1() == previousDivision,
                     QStringLiteral("Reverb BEAT plus changed timing instead of percentage")))
            return false;
    }
    send("beat_fx_beat_plus", 1.0f);
    if (!require(fx.primaryParam1() == 1.0f,
                 QStringLiteral("Reverb percentage exceeded 100 percent")))
        return false;
    for (auto it = reverbSteps.crbegin() + 1; it != reverbSteps.crend(); ++it) {
        send("beat_fx_beat_minus", 1.0f);
        if (!require(qFuzzyCompare(fx.primaryParam1(), *it),
                     QStringLiteral("Reverb BEAT minus skipped a percentage step")))
            return false;
    }
    send("beat_fx_beat_minus", 1.0f);
    send("beat_fx_level_depth", 0.8f);
    send("beat_fx_on", 0.0f);
    send("beat_fx_on", 1.0f);
    if (!require(qFuzzyCompare(fx.primaryParam1(), 0.01f)
                     && qFuzzyCompare(fx.wetDry1(), 0.8f),
                 QStringLiteral("Reverb mix or ON overwrote its percentage")))
        return false;
    send("beat_fx_select_2", 1.0f);
    send("beat_fx_beat_plus", 1.0f);
    if (!require(fx.beatDiv1() > previousDivision,
                 QStringLiteral("Echo BEAT plus no longer controls timing")))
        return false;
    fx.setUnitEnabled(1, false);
    return require(!midi.beatFxActive(),
                   QStringLiteral("UI FX OFF did not update hardware-side state"));
}
}

int runCiSmokeTest(int argc, char* argv[], bool includeStartupTests)
{
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    if (qEnvironmentVariableIsEmpty("QT_QUICK_BACKEND"))
        qputenv("QT_QUICK_BACKEND", "software");
    qputenv("QT_QUICK_CONTROLS_STYLE", "Basic");

    QGuiApplication app(argc, argv);
    juce::ScopedJuceInitialiser_GUI juceRuntime;
    QCoreApplication::setApplicationName(QStringLiteral("BrockDJ CI smoke test"));
    QCoreApplication::setApplicationVersion(QStringLiteral(BROCKDJ_VERSION));

    QString fxManagerError;
    if (!testM4aAudio(qEnvironmentVariable("BROCKDJ_CI_M4A_FIXTURES"), fxManagerError))
        return fail(fxManagerError);
    if (!testLiveDeckFeatures(fxManagerError))
        return fail(fxManagerError);
    if (!testSoundColorAdjust(fxManagerError))
        return fail(fxManagerError);
    if (!testSharedSettingsMerge(fxManagerError))
        return fail(fxManagerError);
    if (!testUsbSettingsPersistence(fxManagerError))
        return fail(fxManagerError);
    if (!testAnalysisSettingsAndPersistence(fxManagerError))
        return fail(fxManagerError);
    if (!testFxManagerControls(fxManagerError))
        return fail(fxManagerError);
    if (!testBeatFxFirstHardwareEngage(fxManagerError))
        return fail(fxManagerError);

    const QString qmlResource = QStringLiteral(":/DJSoftware/src/qml/main.qml");
    if (!QFile::exists(qmlResource))
        return fail(QStringLiteral("embedded main QML resource is missing"));
    if (!QFile::exists(flx10::kMappingResource))
        return fail(QStringLiteral("embedded controller mapping resource is missing"));

    QQmlEngine qmlEngine;
    configureEmbeddedQmlEngine(qmlEngine);
    QQmlComponent component(&qmlEngine, QUrl(QStringLiteral("qrc%1").arg(qmlResource)));
    while (component.isLoading())
        QCoreApplication::processEvents();
    if (component.isError())
        return fail(QStringLiteral("main QML failed to load (Qt %1; import paths: %2):\n%3")
                        .arg(QString::fromLatin1(qVersion()),
                             qmlEngine.importPathList().join(QStringLiteral(", ")),
                             component.errorString()));

    QTemporaryDir temporaryDirectory;
    if (!temporaryDirectory.isValid())
        return fail(QStringLiteral("temporary directory creation failed"));

    const QString connectionName = QStringLiteral("brockdj_ci_smoke");
    {
        QSqlDatabase database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
        database.setDatabaseName(temporaryDirectory.filePath(QStringLiteral("library.sqlite")));
        if (!database.open())
            return fail(QStringLiteral("temporary SQLite database failed to open: %1")
                            .arg(database.lastError().text()));

        QSqlQuery query(database);
        if (!query.exec(QStringLiteral(
                "CREATE TABLE smoke_check (id INTEGER PRIMARY KEY, value TEXT NOT NULL)")))
            return fail(QStringLiteral("temporary SQLite initialization failed: %1")
                            .arg(query.lastError().text()));
        database.close();
    }
    QSqlDatabase::removeDatabase(connectionName);

    // CTest runs both startup scenarios as individually timed tests.
    if (!includeStartupTests)
        return 0;

    const auto runStartupSubprocess = [](const QString& flag, int timeoutMs,
                                         QString& error) {
        QProcess process;
        process.start(QCoreApplication::applicationFilePath(), {flag});
        if (!process.waitForStarted(5000)) {
            error = QStringLiteral("isolated startup smoke could not start: %1")
                        .arg(process.errorString());
            return false;
        }
        if (!process.waitForFinished(timeoutMs)) {
            process.terminate();
            if (!process.waitForFinished(2000)) {
                process.kill();
                process.waitForFinished(2000);
            }
            const QString output = QString::fromLocal8Bit(process.readAllStandardOutput())
                + QString::fromLocal8Bit(process.readAllStandardError());
            error = QStringLiteral("isolated startup smoke exceeded its deadline (%1):\n%2")
                        .arg(flag, output);
            return false;
        }
        if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
            error = QStringLiteral("isolated startup smoke failed (%1, code %2, crashed %3):\n%4")
                        .arg(flag).arg(process.exitCode())
                        .arg(process.exitStatus() == QProcess::CrashExit)
                        .arg(QString::fromLocal8Bit(process.readAllStandardOutput())
                             + QString::fromLocal8Bit(process.readAllStandardError()));
            return false;
        }
        return true;
    };

    QString startupSmokeError;
    if (!runStartupSubprocess(QStringLiteral("--ci-startup-smoke-test"), 35000,
                              startupSmokeError))
        return fail(startupSmokeError);
    if (!runStartupSubprocess(QStringLiteral("--ci-startup-early-close-test"), 35000,
                              startupSmokeError))
        return fail(startupSmokeError);

    qInfo().noquote() << "BrockDJ" << BROCKDJ_VERSION << BROCKDJ_BUILD_ARCH
                      << "package, startup-close, and early-close smoke tests passed";
    return 0;
}
