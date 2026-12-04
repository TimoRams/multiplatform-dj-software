#include "audio/formats/AudioFormats.h"
#include "LibraryPreviewPlayer.h"

#include "audio/cache/AudioPageCache.h"
#include "deck/DjEngine.h"
#include "waveform/WaveformCache.h"
#include "waveform/WaveformVisualStyle.h"
#include "audio/cache/CachedPlaybackAudioSource.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <QtConcurrent/QtConcurrent>
#include <QFutureWatcher>
#include <QPainter>
#include <QQuickImageProvider>
#include <QUrl>
#include <algorithm>
#include <cmath>
#include <thread>

namespace {

class PreviewWaveformImages final : public QQuickImageProvider
{
public:
    PreviewWaveformImages()
        : QQuickImageProvider(QQuickImageProvider::Image, ForceAsynchronousImageLoading) {}

    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override
    {
        WaveformCache::RenderInfo info;
        const auto revision = id.lastIndexOf(QLatin1Char('/'));
        const QString path = QUrl::fromPercentEncoding(id.left(revision).toUtf8());
        if (!WaveformCache::inspectRenderCache(path, DjEngine::WAVEFORM_POINTS_PER_SECOND, &info, false)
            || info.overview.isEmpty()) {
            QImage empty(1, 1, QImage::Format_ARGB32_Premultiplied);
            empty.fill(Qt::transparent);
            if (size)
                *size = empty.size();
            return empty;
        }

        const int width = requestedSize.width() > 0 ? std::clamp(requestedSize.width(), 96, 576) : 384;
        constexpr int height = 32;
        QImage image(width, height, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        if (size)
            *size = image.size();
        QPainter painter(&image);

        const auto count = info.overview.size();
        for (int x = 0; x < width; ++x) {
            const auto first = x * count / width;
            const auto end = std::max(first + 1, (x + 1) * count / width);
            float peak = 0.0f;
            float rms = 0.0f;
            float weight = 0.0f;
            waveform_visual::BandEnergy bands;
            for (auto index = first; index < end; ++index) {
                const auto& frame = info.overview[index];
                const float frameWeight = std::max(0.001f, frame.rms);
                peak = std::max(peak, frame.peak);
                rms += frame.rms;
                weight += frameWeight;
                bands.bass += frame.bass * frameWeight;
                bands.mid += frame.mid * frameWeight;
                bands.treble += frame.treble * frameWeight;
            }
            if (peak <= 0.001f)
                continue;
            const float energy = waveform_visual::foldedEnergy(rms / static_cast<float>(end - first), peak);
            const auto color = waveform_visual::color({
                bands.bass / weight, bands.mid / weight, bands.treble / weight, energy});
            const int amplitude = std::max(1, qRound(waveform_visual::logarithmicAmplitude(energy) * (height - 2)));
            painter.setPen(QColor(color[0], color[1], color[2]));
            painter.drawLine(x, height - 1 - amplitude, x, height - 1);
        }
        return image;
    }
};

struct LoadedPreview
{
    std::shared_ptr<juce::AudioFormatReader> reader;
    double startSec = 0.0;
    QString path;
};

LoadedPreview loadPreviewFile(const QString& filePath)
{
    LoadedPreview result;
    result.path = filePath;

    juce::AudioFormatManager formatManager;
    brockdj::audio::registerAudioFormats(formatManager);

    juce::File file(filePath.toStdString());
    if (!file.existsAsFile())
        return result;

    result.reader.reset(formatManager.createReaderFor(file));
    if (!result.reader && file.hasFileExtension(".mp0"))
        result.reader.reset(formatManager.createReaderFor(file.createInputStream()));
    if (!result.reader)
        return result;

    const double len = result.reader->lengthInSamples
                           / std::max(1.0, result.reader->sampleRate);
    result.startSec = std::clamp(len * 0.25, 0.0, std::max(0.0, len - 1.0));
    if (len > 30.0)
        result.startSec = std::max(result.startSec, 30.0);
    result.startSec = std::min(result.startSec, std::max(0.0, len - 0.5));

    return result;
}

} // namespace

QQuickImageProvider* LibraryPreviewPlayer::createWaveformImageProvider()
{
    return new PreviewWaveformImages;
}

LibraryPreviewPlayer::LibraryPreviewPlayer(ControlClock& controlClock,
                                           AudioPageCache& cache,
                                           QObject* parent)
    : QObject(parent)
    , m_cache(cache)
{
    ControlClock::Callbacks callbacks;
    callbacks.statistics = [this](const ControlTickContext&) {
        if (m_positionPollingEnabled)
            pollPosition();
    };
    m_clockRegistration = controlClock.registerCallbacks(std::move(callbacks));
}

LibraryPreviewPlayer::~LibraryPreviewPlayer()
{
    stop();
}

QString LibraryPreviewPlayer::currentPath() const
{
    std::lock_guard lock(m_mutex);
    return m_currentPath;
}

double LibraryPreviewPlayer::progress() const
{
    const double dur = m_durationSec.load(std::memory_order_relaxed);
    if (dur <= 0.0)
        return 0.0;
    return std::clamp(m_positionSec.load(std::memory_order_relaxed) / dur, 0.0, 1.0);
}

void LibraryPreviewPlayer::prepareToPlay(int samplesPerBlockExpected, double sampleRate)
{
    std::lock_guard lock(m_mutex);
    m_audioReader.store(nullptr, std::memory_order_release);
    waitForAudioReaders();
    m_blockSize = samplesPerBlockExpected;
    m_outputSampleRate = sampleRate;
    prepareReaderLocked();
    m_prepared.store(true, std::memory_order_release);
    m_audioReader.store(m_readerSource.get(), std::memory_order_release);
}

void LibraryPreviewPlayer::prepareReaderLocked()
{
    m_resampler.reset();
    if (!m_readerSource || m_blockSize <= 0 || m_outputSampleRate <= 0.0)
        return;

    const double ratio = m_cacheHandle.sampleRate() / m_outputSampleRate;
    if (std::abs(ratio - 1.0) > 1e-6) {
        m_resampler = std::make_unique<juce::ResamplingAudioSource>(m_readerSource.get(), false, 2);
        m_resampler->setResamplingRatio(ratio);
        m_resampler->prepareToPlay(m_blockSize, m_outputSampleRate);
    } else {
        m_readerSource->prepareToPlay(m_blockSize, m_outputSampleRate);
    }
}

void LibraryPreviewPlayer::releaseResources()
{
    stopPositionTimer();
    std::lock_guard lock(m_mutex);
    finishPreviewLocked();
    m_blockSize = 0;
    m_outputSampleRate = 0.0;
    m_prepared.store(false, std::memory_order_release);
}

void LibraryPreviewPlayer::prepareAuxAudio(int maximumBlockSize, double sampleRate)
{
    prepareToPlay(maximumBlockSize, sampleRate);
}

void LibraryPreviewPlayer::releaseAuxAudio()
{
    releaseResources();
}

void LibraryPreviewPlayer::mixAuxAudio(juce::AudioBuffer<float>& headphoneBuffer,
                                       juce::AudioBuffer<float>& scratchBuffer,
                                       int numberOfSamples) noexcept
{
    mixIntoOutputs(headphoneBuffer, scratchBuffer, 0, numberOfSamples);
}

void LibraryPreviewPlayer::startPositionTimer()
{
    m_positionPollingEnabled = true;
}

void LibraryPreviewPlayer::stopPositionTimer()
{
    m_positionPollingEnabled = false;
}

void LibraryPreviewPlayer::pollPosition()
{
    bool playing = false;
    double pos = 0.0;
    double len = 0.0;
    {
        std::lock_guard lock(m_mutex);
        if (!m_playing.load(std::memory_order_relaxed) || !m_readerSource) {
            stopPositionTimer();
            return;
        }
        playing = true;
        pos = static_cast<double>(m_readerSource->getNextReadPosition())
            / std::max(1.0, m_cacheHandle.sampleRate());
        len = static_cast<double>(m_cacheHandle.lengthInSamples())
            / std::max(1.0, m_cacheHandle.sampleRate());
        m_positionSec.store(pos, std::memory_order_relaxed);
        if (len > 0.0)
            m_durationSec.store(len, std::memory_order_relaxed);
    }

    emit positionChanged();

    if (len > 0.0 && pos >= len - 0.02) {
        stop();
        return;
    }

    if (!playing && m_playing.load(std::memory_order_relaxed))
        stop();
}

void LibraryPreviewPlayer::finishPreviewLocked()
{
    m_playing.store(false, std::memory_order_release);
    m_audioReader.store(nullptr, std::memory_order_release);
    waitForAudioReaders();
    if (m_resampler)
        m_resampler->releaseResources();
    else if (m_readerSource)
        m_readerSource->releaseResources();
    m_resampler.reset();
    m_readerSource.reset();
    m_pendingSeek.store(-1, std::memory_order_relaxed);
    m_cache.releaseTrack(m_cacheHandle);
    m_cacheHandle = {};
    m_currentPath.clear();
    m_durationSec.store(0.0, std::memory_order_relaxed);
    m_positionSec.store(0.0, std::memory_order_relaxed);
}

void LibraryPreviewPlayer::waitForAudioReaders() const noexcept
{
    while (m_activeAudioReaders.load(std::memory_order_acquire) != 0)
        std::this_thread::yield();
}

void LibraryPreviewPlayer::setLevel(double value)
{
    if (!std::isfinite(value)) return;
    m_level.store(std::clamp(value, 0.0, 1.0), std::memory_order_relaxed);
    emit levelChanged();
}

void LibraryPreviewPlayer::preview(const QString& filePath)
{
    if (!filePath.isEmpty() && currentPath() == filePath && isPlaying()) {
        stop();
        return;
    }
    startPreview(filePath, -1.0);
}

double LibraryPreviewPlayer::beginMomentaryPreview(const QString& filePath, double progress)
{
    if (!std::isfinite(progress))
        return 0;
    return startPreview(filePath, std::clamp(progress, 0.0, 1.0));
}

void LibraryPreviewPlayer::endMomentaryPreview(double token)
{
    if (token > 0 && token == static_cast<double>(m_loadGeneration.load(std::memory_order_acquire)))
        stop();
}

double LibraryPreviewPlayer::startPreview(const QString& filePath, double progress)
{
    m_error.clear();
    if (AudioEngine::headphonesFirstChannel() <= 0
        || (AudioEngine::masterFirstChannel() > 0 && std::abs(AudioEngine::headphonesFirstChannel() - AudioEngine::masterFirstChannel()) < 2)
        || (AudioEngine::boothFirstChannel() > 0 && std::abs(AudioEngine::headphonesFirstChannel() - AudioEngine::boothFirstChannel()) < 2)) {
        m_error = QStringLiteral("Assign a separate headphone output before previewing");
        emit errorChanged();
        return 0;
    }
    emit errorChanged();
    if (filePath.isEmpty())
        return 0;

    stop();
    const auto loadGeneration = m_loadGeneration.fetch_add(1, std::memory_order_acq_rel) + 1;

    auto* watcher = new QFutureWatcher<LoadedPreview>(this);
    connect(watcher, &QFutureWatcher<LoadedPreview>::finished, this,
            [this, watcher, loadGeneration, progress]() {
        const LoadedPreview loaded = watcher->result();
        watcher->deleteLater();

        if (loadGeneration != m_loadGeneration.load(std::memory_order_acquire)) return;
        if (!loaded.reader) {
            m_error = QStringLiteral("Preview could not open this track"); emit errorChanged(); return;
        }

        auto cacheHandle = m_cache.openTrack({loaded.path});
        if (!cacheHandle.isValid()) {
            m_error = QStringLiteral("Preview could not prepare this track"); emit errorChanged(); return;
        }
        auto readerSource = std::make_unique<CachedPlaybackAudioSource>(m_cache, cacheHandle);
        const double duration = static_cast<double>(cacheHandle.lengthInSamples())
            / std::max(1.0, cacheHandle.sampleRate());
        const double start = progress >= 0.0 ? progress * duration : loaded.startSec;
        readerSource->setCommandedReadPosition(static_cast<juce::int64>(
            std::llround(start * cacheHandle.sampleRate())));

        {
            std::lock_guard lock(m_mutex);
            finishPreviewLocked();
            m_cacheHandle = cacheHandle;
            m_readerSource = std::move(readerSource);
            prepareReaderLocked();
            m_currentPath = loaded.path;
            m_durationSec.store(static_cast<double>(m_cacheHandle.lengthInSamples())
                                    / std::max(1.0, m_cacheHandle.sampleRate()),
                                std::memory_order_relaxed);
            m_positionSec.store(start, std::memory_order_relaxed);
            m_audioReader.store(m_readerSource.get(), std::memory_order_release);
            m_playing.store(true, std::memory_order_release);
        }

        startPositionTimer();
        emit playingChanged();
        emit currentPathChanged();
        emit durationChanged();
        emit positionChanged();
    });

    watcher->setFuture(QtConcurrent::run(loadPreviewFile, filePath));
    return static_cast<double>(loadGeneration);
}

void LibraryPreviewPlayer::togglePreview(const QString& filePath)
{
    preview(filePath);
}

void LibraryPreviewPlayer::stop()
{
    m_loadGeneration.fetch_add(1, std::memory_order_acq_rel);
    bool changed = false;
    stopPositionTimer();
    {
        std::lock_guard lock(m_mutex);
        if (m_playing.load(std::memory_order_relaxed) || !m_currentPath.isEmpty()) {
            finishPreviewLocked();
            changed = true;
        }
    }
    if (changed) {
        emit playingChanged();
        emit currentPathChanged();
        emit durationChanged();
        emit positionChanged();
    }
}

void LibraryPreviewPlayer::seekSeconds(double positionSec)
{
    bool moved = false;
    {
        std::lock_guard lock(m_mutex);
        if (!m_readerSource)
            return;

        const double len = static_cast<double>(m_cacheHandle.lengthInSamples())
            / std::max(1.0, m_cacheHandle.sampleRate());
        if (len <= 0.0)
            return;

        positionSec = std::clamp(positionSec, 0.0, len);
        const auto sample = static_cast<juce::int64>(std::llround(positionSec * m_cacheHandle.sampleRate()));
        m_readerSource->prefetchForSeek(sample);
        m_pendingSeek.store(sample, std::memory_order_release);

        m_positionSec.store(positionSec, std::memory_order_relaxed);
        moved = true;
    }
    if (moved)
        emit positionChanged();
}

void LibraryPreviewPlayer::seekProgress(double progress)
{
    const double dur = m_durationSec.load(std::memory_order_relaxed);
    if (dur <= 0.0)
        return;
    seekSeconds(std::clamp(progress, 0.0, 1.0) * dur);
}

void LibraryPreviewPlayer::mixIntoOutputs(juce::AudioBuffer<float>& headphoneBuf,
                                          juce::AudioBuffer<float>& scratch,
                                          int startSample,
                                          int numSamples) noexcept
{
    if (numSamples <= 0 || !m_playing.load(std::memory_order_relaxed))
        return;

    m_activeAudioReaders.fetch_add(1, std::memory_order_acq_rel);
    auto* reader = m_audioReader.load(std::memory_order_acquire);
    if (!reader || !m_prepared.load(std::memory_order_acquire)) {
        m_activeAudioReaders.fetch_sub(1, std::memory_order_release);
        return;
    }

    if (scratch.getNumSamples() < numSamples || scratch.getNumChannels() < 2) {
        m_activeAudioReaders.fetch_sub(1, std::memory_order_release);
        return;
    }

    scratch.clear(0, 0, numSamples);
    scratch.clear(1, 0, numSamples);
    juce::AudioSourceChannelInfo info(&scratch, 0, numSamples);
    const auto seek = m_pendingSeek.exchange(-1, std::memory_order_acq_rel);
    if (seek >= 0) {
        reader->setCommandedReadPosition(seek);
        if (m_resampler)
            m_resampler->flushBuffers();
    }
    if (m_resampler)
        m_resampler->getNextAudioBlock(info);
    else
        reader->getNextAudioBlock(info);
    m_positionSec.store(static_cast<double>(reader->getNextReadPosition())
                            / std::max(1.0, m_cacheHandle.sampleRate()),
                        std::memory_order_relaxed);

    const float gain = static_cast<float>(m_level.load(std::memory_order_relaxed));
    headphoneBuf.addFrom(0, startSample, scratch, 0, 0, numSamples, gain);
    headphoneBuf.addFrom(1, startSample, scratch, 1, 0, numSamples, gain);
    m_activeAudioReaders.fetch_sub(1, std::memory_order_release);
}
