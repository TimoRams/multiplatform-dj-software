#pragma once

#include <QObject>
#include <QString>
#include "app/ControlClock.h"
#include "audio/AudioEngine.h"
#include "audio/cache/AudioCacheTypes.h"
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>

#include <juce_audio_basics/juce_audio_basics.h>

class QQuickImageProvider;
class AudioPageCache;
class CachedPlaybackAudioSource;

class LibraryPreviewPlayer : public QObject, public IAuxAudioEndpoint
{
    Q_OBJECT
    Q_PROPERTY(bool playing READ isPlaying NOTIFY playingChanged)
    Q_PROPERTY(QString currentPath READ currentPath NOTIFY currentPathChanged)
    Q_PROPERTY(double durationSec READ durationSec NOTIFY durationChanged)
    Q_PROPERTY(double positionSec READ positionSec NOTIFY positionChanged)
    Q_PROPERTY(double progress READ progress NOTIFY positionChanged)

public:
    explicit LibraryPreviewPlayer(ControlClock& controlClock,
                                  AudioPageCache& cache,
                                  QObject* parent = nullptr);
    ~LibraryPreviewPlayer() override;
    static QQuickImageProvider* createWaveformImageProvider();

    [[nodiscard]] bool isPlaying() const { return m_playing.load(std::memory_order_relaxed); }
    [[nodiscard]] QString currentPath() const;
    [[nodiscard]] double durationSec() const { return m_durationSec.load(std::memory_order_relaxed); }
    [[nodiscard]] double positionSec() const { return m_positionSec.load(std::memory_order_relaxed); }
    [[nodiscard]] double progress() const;

    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(double level READ level WRITE setLevel NOTIFY levelChanged)
    QString error() const { return m_error; }
    double level() const { return m_level.load(std::memory_order_relaxed); }
    void setLevel(double value);
    AuxAudioDestination destination() const noexcept override
    {
        return AuxAudioDestination::Headphones;
    }
    Q_INVOKABLE void preview(const QString& filePath);
    Q_INVOKABLE void stop();
    Q_INVOKABLE double beginMomentaryPreview(const QString& filePath, double progress);
    Q_INVOKABLE void endMomentaryPreview(double token);
    Q_INVOKABLE void togglePreview(const QString& filePath);
    Q_INVOKABLE void seekSeconds(double positionSec);
    Q_INVOKABLE void seekProgress(double progress);

    void prepareToPlay(int samplesPerBlockExpected, double sampleRate);
    void releaseResources();
    void mixIntoOutputs(juce::AudioBuffer<float>& headphoneBuf,
                        juce::AudioBuffer<float>& scratch,
                        int startSample,
                        int numSamples) noexcept;
    void prepareAuxAudio(int maximumBlockSize, double sampleRate) override;
    void releaseAuxAudio() override;
    void mixAuxAudio(juce::AudioBuffer<float>& headphoneBuffer,
                     juce::AudioBuffer<float>& scratchBuffer,
                     int numberOfSamples) noexcept override;

signals:
    void errorChanged();
    void levelChanged();
    void playingChanged();
    void currentPathChanged();
    void durationChanged();
    void positionChanged();

private:
    double startPreview(const QString& filePath, double progress);
    void prepareReaderLocked();
    void finishPreviewLocked();
    void waitForAudioReaders() const noexcept;
    void startPositionTimer();
    void stopPositionTimer();
    void pollPosition();

    AudioPageCache& m_cache;
    AudioCacheHandle m_cacheHandle;
    std::unique_ptr<CachedPlaybackAudioSource> m_readerSource;
    std::unique_ptr<juce::ResamplingAudioSource> m_resampler;
    int m_blockSize = 0;
    double m_outputSampleRate = 0.0;
    std::atomic<juce::int64> m_pendingSeek { -1 };
    std::atomic<CachedPlaybackAudioSource*> m_audioReader { nullptr };
    mutable std::atomic<std::uint32_t> m_activeAudioReaders { 0 };
    std::atomic<std::uint64_t> m_loadGeneration { 0 };

    mutable std::mutex m_mutex;
    ControlClock::Registration m_clockRegistration;
    bool m_positionPollingEnabled = false;
    QString m_currentPath;
    std::atomic<bool> m_playing { false };
    std::atomic<double> m_durationSec { 0.0 };
    std::atomic<double> m_positionSec { 0.0 };
    std::atomic<bool> m_prepared { false };

    QString m_error;
    std::atomic<double> m_level { 0.72 };
};
