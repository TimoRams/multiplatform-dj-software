#include "waveform/render/WaveformTileRasterizer.h"
#include "waveform/WaveformLineStore.h"
#include "waveform/WaveformFilters.h"
#include "waveform/WaveformLineBuilder.h"
#include "waveform/render/WaveformSignal.h"
#include "stems/StemWaveformOverlay.h"

#include <QCoreApplication>
#include <QColor>
#include <QImage>
#include <QFile>
#include <QPainter>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <iostream>
#include <mutex>
#include <numbers>
#include <optional>
#include <thread>

namespace {
bool require(bool condition, const char* message)
{
    if (!condition)
        std::cerr << "FAIL: " << message << '\n';
    return condition;
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    bool ok = true;
    std::mutex readyMutex;
    std::condition_variable readyCondition;

    const auto cacheOverride = qgetenv("BROCKDJ_WAVEFORM_CACHE_MB");
    qputenv("BROCKDJ_WAVEFORM_CACHE_MB", "1");
    {
        waveform_render::WaveformTileRasterizer configuredRasterizer([] {});
        ok &= require(configuredRasterizer.stats().cacheBudgetBytes
                          == waveform_render::WaveformTileRasterizer::kMinimumCacheBytes,
                      "tile-cache environment override was not clamped safely");
    }
    qunsetenv("BROCKDJ_WAVEFORM_CACHE_MB");

    WaveformLineStore store;
    constexpr std::uint32_t totalLines = 256'000;
    store.reset(77, totalLines);
    constexpr int requestedTiles = 80;
    constexpr std::uint32_t populatedChunkIndex = requestedTiles - 1;
    auto populatedLines = std::make_shared<std::vector<WaveformLine>>(
        WaveformLineStore::kChunkSize);
    for (std::size_t index = 0; index < populatedLines->size(); ++index) {
        auto& line = (*populatedLines)[index];
        line.minimum = static_cast<std::int16_t>(-9000 - index % 3000);
        line.maximum = static_cast<std::int16_t>(11000 + index % 3000);
        line.rms = 220;
        line.bass = 232;
        line.mid = 96;
        line.treble = 48;
        line.flags = waveform_line_flags::kAvailable
            | waveform_line_flags::kFinal;
    }
    ok &= require(store.publish({
                      77, populatedChunkIndex,
                      populatedChunkIndex * WaveformLineStore::kChunkSize,
                      WaveformLineStore::kChunkSize, totalLines,
                      std::move(populatedLines)})
                      == WaveformLineStore::PublishResult::Accepted,
                  "populated render benchmark chunk must publish");
    const auto snapshot = store.snapshot();

    for (int iteration = 0; iteration < 24; ++iteration) {
        std::atomic<int> callbacks{0};
        {
            waveform_render::WaveformTileRasterizer retiring([&] { ++callbacks; });
            retiring.setActiveTrackGeneration(snapshot->trackGeneration);
            if (iteration % 3 == 1)
                retiring.setWorkEnabled(false);
            if (iteration % 3 == 2) {
                const auto span = waveform_render::renderTileSpan(
                    populatedChunkIndex, 1.0, totalLines);
                const auto key = waveform_render::WaveformTileRasterizer::makeKey(
                    *snapshot, populatedChunkIndex, span, 1.0, 128, 1.0);
                retiring.request({key, span, snapshot, 1.0, 128.0, 1.0, 0.0});
            }
        }
        const auto completedCallbacks = callbacks.load();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        ok &= require(callbacks.load() == completedCallbacks,
                      "raster callback outlived idle, suspended or queued worker destruction");
    }

    // Elevated audio pressure rejects disposable raster requests synchronously;
    // re-enabling accepts only a freshly published current-view request.
    {
        waveform_render::WaveformTileRasterizer pressureRasterizer([&] {
            readyCondition.notify_all();
        });
        pressureRasterizer.setActiveTrackGeneration(snapshot->trackGeneration);
        const auto pressureSpan = waveform_render::renderTileSpan(
            populatedChunkIndex, 1.0, totalLines);
        const auto pressureKey = waveform_render::WaveformTileRasterizer::makeKey(
            *snapshot, populatedChunkIndex, pressureSpan, 1.0, 128, 1.0);
        pressureRasterizer.setWorkEnabled(false);
        pressureRasterizer.request({pressureKey, pressureSpan, snapshot,
                                    1.0, 128.0, 1.0, 0.0});
        const auto suspendedStats = pressureRasterizer.stats();
        ok &= require(!suspendedStats.workEnabled
                          && suspendedStats.pendingRequests == 0
                          && suspendedStats.rasterizedTiles == 0,
                      "render-pressure tier accepted disposable raster work");

        pressureRasterizer.setWorkEnabled(true);
        pressureRasterizer.request({pressureKey, pressureSpan, snapshot,
                                    1.0, 128.0, 1.0, 0.0});
        std::shared_ptr<const waveform_render::RasterizedRenderTile> resumedTile;
        std::unique_lock lock(readyMutex);
        ok &= require(readyCondition.wait_for(
                          lock, std::chrono::seconds(2), [&] {
                              resumedTile = pressureRasterizer.find(pressureKey);
                              return static_cast<bool>(resumedTile);
                          }),
                      "raster work did not resume with a fresh viewport request");
    }

    // Muted stems: the full mix is drawn grey and only the audible share keeps
    // its colour. All stems muted therefore leaves only neutral grey pixels.
    {
        auto stemData = std::make_shared<brockdj::stems::StemTrackData>(
            77, static_cast<double>(snapshot->linesPerSecond), totalLines);
        for (std::int64_t sample = 0; sample < stemData->length(); ++sample)
            stemData->accumulateEnvelope(sample, {0.2f, 0.1f, 0.05f, 0.02f});
        auto overlay = std::make_shared<brockdj::stems::StemWaveformOverlay>();
        overlay->data = stemData;
        overlay->gains = {0.0f, 0.0f, 0.0f, 0.0f};
        overlay->revision = brockdj::stems::stemWaveformOverlayRevision(
            77, overlay->gains, stemData->playbackEnvelopeEpoch());

        waveform_render::WaveformTileRasterizer stemRasterizer([&] {
            readyCondition.notify_all();
        });
        stemRasterizer.setActiveTrackGeneration(snapshot->trackGeneration);
        const auto span = waveform_render::renderTileSpan(
            populatedChunkIndex, 1.0, totalLines);
        const auto plainKey = waveform_render::WaveformTileRasterizer::makeKey(
            *snapshot, populatedChunkIndex, span, 1.0, 128, 1.0);
        auto stemKey = waveform_render::WaveformTileRasterizer::makeKey(
            *snapshot, populatedChunkIndex, span, 1.0, 128, 1.0,
            0, 0xff101114u, waveform_visual::kDefaultRenderStyle, overlay->revision);
        ok &= require(!(plainKey == stemKey)
                          && waveform_render::canKeepDisplayedRenderTile(plainKey, stemKey),
                      "the displayed tile survives a stem update while its replacement is pending");
        auto refreshedKey = stemKey;
        ++refreshedKey.sourceRevision;
        ok &= require(!waveform_render::currentRenderTileKey(plainKey, refreshedKey)
                          && waveform_render::canKeepDisplayedRenderTile(plainKey, refreshedKey),
                      "progressive audio revisions keep the last visible detail without treating it as current");
        ++refreshedKey.trackGeneration;
        ok &= require(!waveform_render::canKeepDisplayedRenderTile(plainKey, refreshedKey),
                      "a new track never inherits a displayed tile");
        refreshedKey = stemKey;
        ++refreshedKey.tileIndex;
        ok &= require(!waveform_render::canKeepDisplayedRenderTile(plainKey, refreshedKey),
                      "a reused pool slot cannot display a different timeline region");
        refreshedKey = stemKey;
        ++refreshedKey.physicalPixelsPerLineMicros;
        ok &= require(!waveform_render::canKeepDisplayedRenderTile(plainKey, refreshedKey),
                      "detail at a different raster scale cannot be reused as the same tile");
        refreshedKey = stemKey;
        ++refreshedKey.visualStyleRevision;
        ok &= require(!waveform_render::canKeepDisplayedRenderTile(plainKey, refreshedKey),
                      "a different waveform style cannot reuse the same tile");
        stemRasterizer.request({plainKey, span, snapshot, 1.0, 128.0, 1.0, 0.0});
        stemRasterizer.request({stemKey, span, snapshot, 1.0, 128.0, 1.0, 1.0, overlay});
        std::shared_ptr<const waveform_render::RasterizedRenderTile> plainTile, stemTile;
        {
            std::unique_lock lock(readyMutex);
            ok &= require(readyCondition.wait_for(
                              lock, std::chrono::seconds(2), [&] {
                                  plainTile = stemRasterizer.find(plainKey);
                                  stemTile = stemRasterizer.find(stemKey);
                                  return plainTile && stemTile;
                              }),
                          "muted-stem tile did not rasterize");
        }
        if (plainTile && stemTile)
            ok &= require(plainTile->image == stemTile->image,
                          "pending stem audio retains the original waveform even when envelope data is complete");
        stemData->markAllFinal();
        overlay = std::make_shared<brockdj::stems::StemWaveformOverlay>(*overlay);
        overlay->revision = brockdj::stems::stemWaveformOverlayRevision(
            77, overlay->gains, stemData->playbackEnvelopeEpoch());
        stemKey = waveform_render::WaveformTileRasterizer::makeKey(
            *snapshot, populatedChunkIndex, span, 1.0, 128, 1.0,
            0, 0xff101114u, waveform_visual::kDefaultRenderStyle, overlay->revision);
        stemTile.reset();
        stemRasterizer.request({stemKey, span, snapshot, 1.0, 128.0, 1.0, 2.0, overlay});
        {
            std::unique_lock lock(readyMutex);
            ok &= require(readyCondition.wait_for(lock, std::chrono::seconds(2), [&] {
                stemTile = stemRasterizer.find(stemKey);
                return static_cast<bool>(stemTile);
            }), "audio-ready waveform did not refresh after envelope publication");
        }
        if (plainTile && stemTile) {
            int plainColoured = 0, stemColoured = 0, stemGrey = 0;
            const auto classify = [](const QImage& image, int& coloured, int* grey) {
                for (int y = 0; y < image.height(); ++y)
                    for (int x = 0; x < image.width(); ++x) {
                        const QColor c = image.pixelColor(x, y);
                        if (c.alpha() < 32)
                            continue;
                        const int spread = std::max({c.red(), c.green(), c.blue()})
                            - std::min({c.red(), c.green(), c.blue()});
                        if (spread > 40)
                            ++coloured;
                        else if (grey)
                            ++*grey;
                    }
            };
            classify(plainTile->image, plainColoured, nullptr);
            classify(stemTile->image, stemColoured, &stemGrey);
            ok &= require(plainColoured > 0, "unmuted tile keeps its spectral colours");
            ok &= require(stemColoured == 0 && stemGrey > 0,
                          "fully muted stems must render the waveform grey");
        }
    }

    waveform_render::WaveformTileRasterizer rasterizer([&] {
        readyCondition.notify_all();
    });
    rasterizer.setActiveTrackGeneration(snapshot->trackGeneration);

    for (int index = 0; index < requestedTiles; ++index) {
        const auto span = waveform_render::renderTileSpan(index, 1.0, totalLines);
        const auto key = waveform_render::WaveformTileRasterizer::makeKey(
            *snapshot, index, span, 1.0, 256, 1.0);
        rasterizer.request({key, span, snapshot, 1.0, 256.0, 1.0,
                            static_cast<double>(index)});

        std::unique_lock lock(readyMutex);
        ok &= require(readyCondition.wait_for(
                          lock, std::chrono::seconds(2), [&] {
                              return rasterizer.stats().rasterizedTiles
                                  >= static_cast<std::uint64_t>(index + 1);
                          }),
                      "tile worker did not complete a bounded request");
        if (!ok)
            break;
    }

    const auto stats = rasterizer.stats();
    ok &= require(stats.cacheBudgetBytes
                      == waveform_render::WaveformTileRasterizer::defaultCacheByteBudget(),
                  "tile cache did not report the platform budget");
    ok &= require(stats.cacheBytes <= stats.cacheBudgetBytes,
                  "long scrolling exceeded the tile-cache byte budget");
    ok &= require(stats.cacheEntries
                      <= waveform_render::WaveformTileRasterizer::kMaximumCacheEntries,
                  "long scrolling exceeded the tile-cache entry budget");
    ok &= require(stats.rasterizedTiles == requestedTiles,
                  "every unique tile should be rasterized exactly once");

    const auto newestKey = waveform_render::WaveformTileRasterizer::makeKey(
        *snapshot, requestedTiles - 1,
        waveform_render::renderTileSpan(requestedTiles - 1, 1.0, totalLines),
        1.0, 256, 1.0);
    const auto newestTile = rasterizer.find(newestKey);
    ok &= require(static_cast<bool>(newestTile),
                  "most recently rasterized tile was not retained");
    ok &= require(newestTile && newestTile->hasAnySourceData
                      && newestTile->renderedColumns
                          == waveform_render::kRenderTilePhysicalWidth,
                  "real source tile did not use every physical display column");
    std::cout << "waveform tile benchmark: worst=" << stats.worstRasterUsec
              << " us, cache=" << stats.cacheBytes << " bytes, entries="
              << stats.cacheEntries << '\n';

    auto overviewSamples = std::make_shared<std::vector<
        waveform_render::OverviewSample>>(128);
    for (auto& sample : *overviewSamples) {
        sample.rms = 0.5f;
        sample.bass = 0.8f;
        sample.mid = 0.25f;
    }
    const waveform_render::OverviewRenderKey overviewKey{
        snapshot->trackGeneration, 1234, 512, 128,
        0, totalLines, totalLines};
    rasterizer.requestOverview({overviewKey, overviewSamples});
    std::shared_ptr<const waveform_render::RasterizedOverview> overview;
    {
        std::unique_lock lock(readyMutex);
        ok &= require(readyCondition.wait_for(
                          lock, std::chrono::seconds(2), [&] {
                              overview = rasterizer.findOverview(overviewKey);
                              return static_cast<bool>(overview);
                          }),
                      "fallback overview was not rasterized promptly");
    }
    ok &= require(overview && !overview->image.isNull(),
                  "fallback overview must provide visible pixels");
    WaveformLineStore oneSidedStore;
    constexpr std::uint32_t oneSidedLineCount = 1024;
    oneSidedStore.reset(99, oneSidedLineCount);
    auto oneSidedLines = std::make_shared<std::vector<WaveformLine>>(
        oneSidedLineCount);
    for (std::size_t index = 0; index < oneSidedLines->size(); ++index) {
        auto& line = (*oneSidedLines)[index];
        if (index < oneSidedLines->size() / 2) {
            line.minimum = 1200;
            line.maximum = 4800;
        } else {
            line.minimum = -4800;
            line.maximum = -1200;
        }
        line.rms = 220;
        line.bass = 240;
        line.mid = 120;
        line.treble = 60;
        line.flags = waveform_line_flags::kAvailable;
    }
    ok &= require(oneSidedStore.publish({
                      99, 0, 0, oneSidedLineCount, oneSidedLineCount,
                      std::move(oneSidedLines)})
                      == WaveformLineStore::PublishResult::Accepted,
                  "one-sided raster fixture was rejected");
    const auto oneSidedSnapshot = oneSidedStore.snapshot();
    rasterizer.setActiveTrackGeneration(oneSidedSnapshot->trackGeneration);
    const auto oneSidedSpan = waveform_render::renderTileSpan(
        0, 1.0, oneSidedLineCount);
    const auto oneSidedKey = waveform_render::WaveformTileRasterizer::makeKey(
        *oneSidedSnapshot, 0, oneSidedSpan, 1.0, 256, 1.0);
    rasterizer.request({oneSidedKey, oneSidedSpan, oneSidedSnapshot,
                        1.0, 256.0, 1.0, 0.0});
    std::shared_ptr<const waveform_render::RasterizedRenderTile> oneSidedTile;
    {
        std::unique_lock lock(readyMutex);
        ok &= require(readyCondition.wait_for(
                          lock, std::chrono::seconds(2), [&] {
                              oneSidedTile = rasterizer.find(oneSidedKey);
                              return static_cast<bool>(oneSidedTile);
                          }),
                      "one-sided render tile was not rasterized promptly");
    }
    constexpr QRgb detailBackground = 0xff101114u;
    const auto detailImageX = [](int corePhysicalX) {
        return corePhysicalX
            + waveform_render::kRenderTileFilterGutterPhysicalPixels;
    };
    ok &= require(oneSidedTile
                      && oneSidedTile->image.pixel(detailImageX(0), 115)
                          != detailBackground
                      && oneSidedTile->image.pixel(detailImageX(0), 126)
                          == detailBackground,
                  "positive-only extrema were incorrectly extended to zero");
    ok &= require(oneSidedTile
                      && oneSidedTile->image.pixel(detailImageX(600), 140)
                          != detailBackground
                      && oneSidedTile->image.pixel(detailImageX(600), 129)
                          == detailBackground,
                  "negative-only extrema were incorrectly extended to zero");
    ok &= require(oneSidedTile
                      && oneSidedTile->image.pixel(detailImageX(1), 115)
                          != detailBackground,
                  "full-resolution detail inserted an artificial horizontal gap");

    // Image-level precision regression. A complete detail tile must aggregate
    // every physical column that intersects the track, regardless of zoom or
    // DPR. The former alternating empty-column mask was a spatial carrier that
    // aliased into thick/thin bands during subpixel scrolling.
    const std::array<double, 4> zoomLevels{0.08, 0.22, 1.0, 10.0};
    const std::array<double, 6> devicePixelRatios{1.0, 1.25, 1.5, 1.75, 2.0, 3.0};
    for (const double zoom : zoomLevels) {
        for (const double dpr : devicePixelRatios) {
            const double physicalPixelsPerLine = zoom * dpr;
            constexpr double logicalHeight = 256.0;
            const int physicalHeight = std::max(
                1, static_cast<int>(std::ceil(logicalHeight * dpr)));
            const auto preciseSpan = waveform_render::renderTileSpan(
                0, physicalPixelsPerLine, oneSidedLineCount);
            const auto preciseKey = waveform_render::WaveformTileRasterizer::makeKey(
                *oneSidedSnapshot, 0, preciseSpan, physicalPixelsPerLine,
                physicalHeight, dpr);
            rasterizer.request({preciseKey, preciseSpan, oneSidedSnapshot,
                                physicalPixelsPerLine, logicalHeight, dpr, 0.0});
            std::shared_ptr<const waveform_render::RasterizedRenderTile> preciseTile;
            {
                std::unique_lock lock(readyMutex);
                ok &= require(readyCondition.wait_for(
                                  lock, std::chrono::seconds(2), [&] {
                                      preciseTile = rasterizer.find(preciseKey);
                                      return static_cast<bool>(preciseTile);
                                  }),
                              "zoom/DPR precision tile was not rasterized");
            }
            if (!preciseTile)
                continue;
            ok &= require(preciseTile->image.width()
                              == waveform_render::kRenderTileTexturePhysicalWidth
                              && preciseTile->span.physicalWidth()
                                  == waveform_render::kRenderTilePhysicalWidth,
                          "zoom changed the physical detail texture width");
            std::uint64_t expectedColumns = 0;
            bool everyActiveColumnHasInk = true;
            for (int x = 0; x < preciseTile->span.physicalWidth(); ++x) {
                const bool active
                    = waveform_render::physicalStrokeIntersectsTrack(
                        preciseSpan.physicalBegin + x, physicalPixelsPerLine,
                        oneSidedLineCount);
                expectedColumns += active ? 1u : 0u;
                if (!active)
                    continue;
                bool hasInk = false;
                for (int y = 0; y < preciseTile->image.height(); ++y) {
                    if (preciseTile->image.pixel(detailImageX(x), y)
                        != detailBackground) {
                        hasInk = true;
                        break;
                    }
                }
                everyActiveColumnHasInk = everyActiveColumnHasInk && hasInk;
            }
            ok &= require(expectedColumns > 0
                              && preciseTile->renderedColumns == expectedColumns
                              && everyActiveColumnHasInk,
                          "zoom/DPR failed to adapt detail to physical pixels");
        }
    }
    ok &= require(waveform_render::bestAvailableCoverage(false, true)
                      == waveform_render::WaveformCoverage::Fallback,
                  "missing high-resolution data must retain fallback coverage");
    ok &= require(waveform_render::bestAvailableCoverage(true, true)
                      == waveform_render::WaveformCoverage::HighResolution,
                  "ready high-resolution tiles must cover the fallback");
    ok &= require(waveform_render::detailTileMayBeDisplayed(true, true)
                      && !waveform_render::detailTileMayBeDisplayed(false, true)
                      && !waveform_render::detailTileMayBeDisplayed(true, false),
                  "a tile with real audio must display once its key is current");
    // Regression: a tile whose source lines are all present must be publishable
    // as complete detail immediately — detail that is READY is never withheld
    // waiting for some later analysis milestone. Holding ready detail back
    // (combined with correctly suppressing the magnified fallback) leaves the
    // deck showing nothing at all, which is strictly worse than showing the
    // real, already-available waveform.
    {
        WaveformLineStore readyStore;
        constexpr std::uint32_t readyLineCount
            = 2 * WaveformLineStore::kChunkSize;
        readyStore.reset(201, readyLineCount);
        auto readyLines = std::make_shared<std::vector<WaveformLine>>(
            WaveformLineStore::kChunkSize);
        for (auto& line : *readyLines) {
            line.minimum = -8000;
            line.maximum = 8000;
            line.rms = 200; line.bass = 200; line.mid = 80; line.treble = 40;
            line.flags = waveform_line_flags::kAvailable;
        }
        ok &= require(readyStore.publish({
                          201, 0, 0, WaveformLineStore::kChunkSize,
                          readyLineCount, std::move(readyLines)})
                          == WaveformLineStore::PublishResult::Accepted,
                      "ready-detail fixture was rejected");
        auto adjacentLines = std::make_shared<std::vector<WaveformLine>>(
            WaveformLineStore::kChunkSize);
        for (auto& line : *adjacentLines) {
            line.minimum = -14'000;
            line.maximum = 14'000;
            line.rms = 200;
            line.bass = 70;
            line.mid = 170;
            line.treble = 235;
            line.flags = waveform_line_flags::kAvailable;
        }
        ok &= require(readyStore.publish({
                          201, 1, WaveformLineStore::kChunkSize,
                          WaveformLineStore::kChunkSize, readyLineCount,
                          std::move(adjacentLines)})
                          == WaveformLineStore::PublishResult::Accepted,
                      "adjacent filter-gutter fixture was rejected");
        const auto readySnapshot = readyStore.snapshot();
        rasterizer.setActiveTrackGeneration(readySnapshot->trackGeneration);
        const auto readySpan = waveform_render::renderTileSpan(
            0, 1.0, readyLineCount);
        const auto readyKey = waveform_render::WaveformTileRasterizer::makeKey(
            *readySnapshot, 0, readySpan, 1.0, 256, 1.0);
        rasterizer.request({readyKey, readySpan, readySnapshot,
                            1.0, 256.0, 1.0, 0.0});
        std::shared_ptr<const waveform_render::RasterizedRenderTile> readyTile;
        {
            std::unique_lock lock(readyMutex);
            ok &= require(readyCondition.wait_for(
                              lock, std::chrono::seconds(2), [&] {
                                  readyTile = rasterizer.find(readyKey);
                                  return static_cast<bool>(readyTile);
                              }),
                          "ready-detail tile was not rasterized promptly");
        }
        ok &= require(readyTile && readyTile->hasAnySourceData
                          && readyTile->hasCompleteSourceData,
                      "fully populated source lines must publish as complete detail");
        if (readyTile) {
            const int centreY = readyTile->image.height() / 2;
            bool continuousCoverage = true;
            for (int x = 0; x < readyTile->span.physicalWidth(); ++x) {
                continuousCoverage = continuousCoverage
                    && readyTile->image.pixel(detailImageX(x), centreY)
                        != detailBackground;
            }
            ok &= require(continuousCoverage,
                          "constant waveform changed coverage across pixel phases");

            // The hidden filter texels must contain the actual adjacent audio,
            // not a repeated/clamped edge. That gives bilinear sampling the
            // same two columns on both sides of a texture boundary.
            const auto adjacentSpan = waveform_render::renderTileSpan(
                1, 1.0, readyLineCount);
            const auto adjacentKey
                = waveform_render::WaveformTileRasterizer::makeKey(
                    *readySnapshot, 1, adjacentSpan, 1.0, 256, 1.0);
            rasterizer.request({adjacentKey, adjacentSpan, readySnapshot,
                                1.0, 256.0, 1.0, 0.0});
            std::shared_ptr<const waveform_render::RasterizedRenderTile>
                adjacentTile;
            {
                std::unique_lock lock(readyMutex);
                ok &= require(readyCondition.wait_for(
                                  lock, std::chrono::seconds(2), [&] {
                                      adjacentTile = rasterizer.find(adjacentKey);
                                      return static_cast<bool>(adjacentTile);
                                  }),
                              "adjacent filter-gutter tile was not rasterized");
            }
            bool seamlessGutters = static_cast<bool>(adjacentTile);
            if (adjacentTile) {
                const int coreWidth = readyTile->span.physicalWidth();
                for (int y = 0; y < readyTile->image.height(); ++y) {
                    seamlessGutters = seamlessGutters
                        && readyTile->image.pixel(
                               detailImageX(coreWidth - 1), y)
                            == adjacentTile->image.pixel(0, y)
                        && readyTile->image.pixel(
                               detailImageX(coreWidth), y)
                            == adjacentTile->image.pixel(detailImageX(0), y);
                }
            }
            ok &= require(seamlessGutters,
                          "linear filtering saw a clamped tile-edge seam");
        }
    }

    {
        constexpr double closeScale = 8.0;
        constexpr std::uint32_t chunkSize = 128;
        constexpr std::uint32_t lineCount = 2 * chunkSize;
        constexpr std::uint64_t generation = 225;
        WaveformLineStore closeStore;
        closeStore.reset(generation, lineCount, WaveformLineStore::kCanonicalLinesPerSecond, chunkSize);
        rasterizer.setActiveTrackGeneration(generation);
        const auto publish = [&](std::uint32_t index, std::int16_t peak) {
            auto lines = std::make_shared<std::vector<WaveformLine>>(chunkSize);
            for (auto& line : *lines)
                line = {static_cast<std::int16_t>(-peak), peak, 200, 190, 110, 90,
                        waveform_line_flags::kAvailable};
            for (std::size_t i = 0; i < lines->size(); ++i) {
                auto& line = (*lines)[i];
                line.bass = i < 32 ? 230 : 10;
                line.mid = 30;
                line.treble = i < 32 ? 10 : 230;
            }
            return closeStore.publish({generation, index, index * chunkSize, chunkSize,
                                       lineCount, std::move(lines)});
        };
        const auto raster = [&](std::int64_t index, double scale, QRgb background = 0xff101114u,
                                waveform_visual::WaveformRenderStyle style = waveform_visual::WaveformRenderStyle::Rgb) {
            const auto source = closeStore.snapshot();
            const auto span = waveform_render::renderTileSpan(index, scale, lineCount);
            const auto key = waveform_render::WaveformTileRasterizer::makeKey(
                *source, index, span, scale, 128, 1.0, 0, background, style);
            rasterizer.request({key, span, source, scale, 128.0, 1.0, 0.0});
            std::shared_ptr<const waveform_render::RasterizedRenderTile> tile;
            std::unique_lock lock(readyMutex);
            readyCondition.wait_for(lock, std::chrono::seconds(2), [&] {
                tile = rasterizer.find(key);
                return static_cast<bool>(tile);
            });
            return tile;
        };
        ok &= require(publish(0, 4000) == WaveformLineStore::PublishResult::Accepted,
                      "close-zoom source fixture was not published");
        const auto before = raster(0, closeScale);
        constexpr int seam = waveform_render::kRenderTilePhysicalWidth;
        ok &= require(before && before->image.pixel(detailImageX(seam), 64) == detailBackground,
                      "an interpolated gutter must not draw into an unavailable source line");
        ok &= require(publish(1, 24000) == WaveformLineStore::PublishResult::Accepted,
                      "close-zoom neighbouring source fixture was not published");
        const auto left = raster(0, closeScale);
        const auto right = raster(1, closeScale);
        const auto zoomContrast = raster(1, closeScale, 0u, waveform_visual::WaveformRenderStyle::EqColor);
        const auto normalContrast = raster(0, 1.0, 0u, waveform_visual::WaveformRenderStyle::EqColor);
        ok &= require(before && left && right && before->key != left->key,
                      "publishing a neighbouring source line invalidates the close-zoom tile");
        if (left && right) {
            const auto topInk = [&](int x) {
                const auto& image = x < seam ? left->image : right->image;
                const int imageX = detailImageX(x < seam ? x : x - seam);
                for (int y = 0; y < image.height(); ++y) {
                    if (image.pixel(imageX, y) != detailBackground)
                        return y;
                }
                return image.height();
            };
            bool continuousRamp = true;
            for (int x = seam - 3; x <= seam + 3; ++x)
                continuousRamp &= topInk(x) < topInk(x - 1);
            ok &= require(continuousRamp && topInk(seam + 4) == topInk(seam + 8),
                          "close zoom draws a monotone ramp between measured levels without overshoot");
            bool gutterMatches = true;
            for (int y = 0; y < left->image.height(); ++y)
                gutterMatches &= left->image.pixel(detailImageX(seam), y)
                    == right->image.pixel(detailImageX(0), y);
            ok &= require(gutterMatches, "the interpolated contour agrees across tile boundaries");
        }
        if (zoomContrast && normalContrast) {
            const int closeX = detailImageX(40);
            const int closeFill = qAlpha(zoomContrast->image.pixel(closeX, 64));
            const int normalFill = qAlpha(normalContrast->image.pixel(detailImageX(chunkSize + 5), 64));
            const auto strongestEdge = [&](int begin, int end) {
                int alpha = 0;
                for (int y = begin; y < end; ++y) {
                    const auto pixel = zoomContrast->image.pixel(closeX, y);
                    if (qAlpha(pixel) != 0)
                        alpha = std::max(alpha, qAlpha(pixel));
                }
                return alpha;
            };
            if (!(closeFill > 0 && closeFill * 4 < normalFill * 3
                  && strongestEdge(0, 64) > closeFill + 40 && strongestEdge(65, 128) > closeFill + 40))
                std::cerr << "close/normal fill and edges: " << closeFill << ' ' << normalFill
                          << ' ' << strongestEdge(0, 64) << ' ' << strongestEdge(65, 128) << '\n';
            ok &= require(closeFill > 0 && closeFill * 4 < normalFill * 3
                              && strongestEdge(0, 64) > closeFill + 40
                              && strongestEdge(65, 128) > closeFill + 40,
                          "deep zoom emphasizes both contours over the fill without weakening normal zoom");
        } else {
            ok &= require(false, "normal and deep-zoom contrast fixture tiles are required");
        }
        const auto detailSource = closeStore.snapshot();
        const auto detailSpan = waveform_render::renderTileSpan(0, closeScale, lineCount);
        auto detailKey = waveform_render::WaveformTileRasterizer::makeKey(
            *detailSource, 0, detailSpan, closeScale, 128, 1.0, 0, 0u);
        ++detailKey.sourceRevision;
        auto detailPeaks = std::make_shared<QVector<TrackData::PeakFrame>>(
            lineCount * 8, TrackData::PeakFrame{12, 118});
        rasterizer.request({detailKey, detailSpan, detailSource, closeScale, 128.0,
                            1.0, 0.0, {}, detailPeaks});
        {
            std::unique_lock lock(readyMutex);
            ok &= require(readyCondition.wait_for(lock, std::chrono::seconds(2),
                              [&] { return static_cast<bool>(rasterizer.find(detailKey)); }),
                          "signed peak tile becomes ready");
        }
        if (const auto detail = rasterizer.find(detailKey)) {
            const int x = detailImageX(40);
            int inkPixels = 0;
            for (int y = 0; y < detail->image.height() / 2; ++y)
                inkPixels += qAlpha(detail->image.pixel(x, y)) > 0;
            ok &= require(inkPixels > 0 && inkPixels <= 3 && qAlpha(detail->image.pixel(x, 64)) == 0,
                          "the detail waveform draws a thin signed trace between wide extrema");
        }

        auto wavePeaks = std::make_shared<QVector<TrackData::PeakFrame>>();
        wavePeaks->reserve(lineCount * 8);
        for (std::uint32_t index = 0; index < lineCount * 8; ++index) {
            const auto value = static_cast<qint8>(std::lround(75.0 * std::sin(index * 0.095)));
            wavePeaks->push_back({value, value});
        }
        ++detailKey.sourceRevision;
        rasterizer.request({detailKey, detailSpan, detailSource, closeScale, 128.0,
                            1.0, 0.0, {}, wavePeaks});
        {
            std::unique_lock lock(readyMutex);
            ok &= require(readyCondition.wait_for(lock, std::chrono::seconds(2),
                              [&] { return static_cast<bool>(rasterizer.find(detailKey)); }),
                          "oscillating signal path becomes ready");
        }
        if (const auto wave = rasterizer.find(detailKey)) {
            bool followsSignal = true;
            for (const int column : {16, 49, 82}) {
                int inkAbove = 0, inkBelow = 0;
                for (int y = 0; y < wave->image.height(); ++y) {
                    if (qAlpha(wave->image.pixel(detailImageX(column), y)) > 0) {
                        if (y < 64)
                            ++inkAbove;
                        else
                            ++inkBelow;
                    }
                }
                const bool positive = std::sin(column * 0.095) > 0.0;
                followsSignal &= positive ? inkAbove > 0 && inkAbove <= 3 && inkBelow == 0
                                          : inkBelow > 0 && inkBelow <= 3 && inkAbove == 0;
            }
            ok &= require(followsSignal, "the one-pixel signal trace follows positive and negative crests");
            double flankWidth = 0.0;
            for (int x = 28; x <= 39; ++x)
                flankWidth += qAlpha(wave->image.pixel(detailImageX(x), 64)) / 245.0;
            ok &= require(std::abs(flankWidth - 0.9) < 0.15,
                          "the steep zero crossing stays as thin as a horizontal trace");
            const auto capture = qEnvironmentVariable("BROCKDJ_SIGNAL_TRACE_CAPTURE");
            if (!capture.isEmpty())
                ok &= require(wave->image.save(capture), "save the signal trace comparison image");
        }

        // A constant signal must be drawn once, without a second outline.
        for (const double dpr : {1.0, 2.0}) {
            for (const double zoom : {1.8, 2.1, 2.4, 10.0 / 0.22}) {
                const double scale = zoom * 0.22 * dpr;
                const auto span = waveform_render::renderTileSpan(0, scale, lineCount);
                auto key = waveform_render::WaveformTileRasterizer::makeKey(
                    *detailSource, 0, span, scale, int(128 * dpr), dpr, 0, 0u);
                key.sourceRevision ^= 0x78ab;
                auto flat = std::make_shared<QVector<TrackData::PeakFrame>>(
                    lineCount * 8, TrackData::PeakFrame{65, 65});
                rasterizer.request({key, span, detailSource, scale, 128.0, dpr, 0.0, {}, flat});
                std::unique_lock lock(readyMutex);
                readyCondition.wait_for(lock, std::chrono::seconds(2),
                                        [&] { return static_cast<bool>(rasterizer.find(key)); });
                const auto tile = rasterizer.find(key);
                if (!require(tile != nullptr, "constant trace is ready")) {
                    ok = false;
                    continue;
                }
                double thickness = 0.0;
                for (int y = 0; y < tile->image.height(); ++y)
                    thickness += qAlpha(tile->image.pixel(detailImageX(40), y)) / (245.0 * dpr);
                ok &= require(std::abs(thickness - 0.85) < 0.08,
                              "trace keeps the same logical thickness across zoom and display scales");
            }
        }

        // A decaying 80 Hz kick with a short transient between pixel boundaries.
        auto kick = std::make_shared<QVector<TrackData::PeakFrame>>();
        for (int i = 0; i < int(lineCount) * 8; ++i) {
            const double t = (i % 960) / 9600.0;
            const auto v = static_cast<qint8>(std::lround(108 * std::exp(-20 * t)
                * std::sin(2 * std::numbers::pi * 80 * t)));
            kick->push_back({v, v});
        }
        (*kick)[243] = {0, 127};
        for (double scale : {0.25, 0.396, 0.462, 0.528, 0.792, 0.924, 0.9999, 1.0, 1.056, 2.0, 5.0, 10.0}) {
            const auto span = waveform_render::renderTileSpan(0, scale, lineCount);
            auto key = waveform_render::WaveformTileRasterizer::makeKey(
                *detailSource, 0, span, scale, 128, 1.0, 0, 0u);
            key.sourceRevision ^= 0x1234;
            rasterizer.request({key, span, detailSource, scale, 128.0, 1.0, 0.0, {}, kick});
            std::unique_lock lock(readyMutex);
            readyCondition.wait_for(lock, std::chrono::seconds(2),
                                    [&] { return static_cast<bool>(rasterizer.find(key)); });
            const auto tile = rasterizer.find(key);
            if (!require(tile != nullptr, "kick waveform is ready")) {
                ok = false;
                continue;
            }
            const auto& image = tile->image;
            const auto ink = [&](int x, int first, int end) {
                for (int y = first; y < end; ++y)
                    if (qAlpha(image.pixel(detailImageX(x), y)) > 0)
                        return true;
                return false;
            };
            const int crest = static_cast<int>(30 * scale / 8);
            const int trough = static_cast<int>(90 * scale / 8);
            const auto strongestColor = [&](int x) {
                QColor color(Qt::transparent);
                for (int y = 0; y < image.height(); ++y) {
                    const auto pixel = image.pixelColor(detailImageX(x), y);
                    if (pixel.alpha() > color.alpha())
                        color = pixel;
                }
                return color;
            };
            const auto bass = strongestColor(crest);
            const auto treble = strongestColor(static_cast<int>(48 * scale));
            ok &= require(bass.red() > bass.blue() + 100 && treble.blue() > treble.red() + 100,
                          "RGB body and joined trace retain local bass and treble colors across zoom");
            // The stroke can extend half a pen width beyond the zero
            // crossing. Only count solid coverage on the opposite side.
            const auto solidInk = [&](int x, int first, int end) {
                for (int y = first; y < end; ++y)
                    if (qAlpha(image.pixel(detailImageX(x), y)) >= 123)
                        return true;
                return false;
            };
            ok &= require(ink(crest, 0, 64) && !solidInk(crest, 64, 128)
                          && ink(trough, 65, 128) && !solidInk(trough, 0, 63),
                          "kick follows both polarities without filling to zero");
            if (scale == 0.9999) {
                const auto edge = strongestColor(31);
                ok &= require(std::abs(edge.red() - bass.red()) < 12
                              && std::abs(edge.blue() - bass.blue()) < 12,
                              "a fractional treble overlap cannot recolor the last bass pixel");
            }
            if (scale >= 1 && scale <= 5)
                ok &= require(ink(static_cast<int>(243 * scale / 8), 0, 17),
                              "subpixel attack survives intermediate zoom");
            const auto capture = qEnvironmentVariable("BROCKDJ_KICK_CAPTURE");
            if (!capture.isEmpty())
                ok &= require(image.save(capture + QString::number(scale) + ".png"),
                              "save kick waveform");
        }

    }

    // The raw capture option accepts 48 kHz stereo native-endian signed 16-bit
    // PCM, e.g. mpg123 -s libs/signalsmith-stretch/web/demo/loop.mp3.
    {
        using namespace waveform_render;
        using Style = waveform_visual::WaveformRenderStyle;
        constexpr int count = 12000;
        constexpr int rate = 48000;
        constexpr int samples = count * 40;
        std::vector<float> left(samples), right(samples);
        const auto music = qEnvironmentVariable("BROCKDJ_TEST_PCM");
        if (!music.isEmpty()) {
            QFile file(music);
            if (!file.open(QIODevice::ReadOnly))
                return 1;
            const auto bytes = file.readAll();
            if (bytes.size() < 4)
                return 1;
            for (int i = 0; i < samples; ++i) {
                std::array<qint16, 2> stereo;
                std::memcpy(stereo.data(), bytes.constData() + (i % (bytes.size() / 4)) * 4, 4);
                left[i] = stereo[0] / 32768.f;
                right[i] = stereo[1] / 32768.f;
            }
        } else {
            for (int i = 0; i < samples; ++i) {
                const double t = double(i) / rate;
                const double phase = 2 * std::numbers::pi * 750 * t;
                if (i < 4096)
                    left[i] = 0.18 + 0.55 * std::sin(phase);
                else if (t < 1)
                    left[i] = 0.65 * std::sin(2 * std::numbers::pi * (55 + 2500 * t) * t);
                else if (t < 2)
                    left[i] = std::sin(phase) > 0 ? 0.5 : -0.5;
                else if (t < 3)
                    left[i] = 0.35 * std::asin(std::sin(phase));
                right[i] = -left[i];
            }
            right[400] = -1;
        }
        auto pcm = std::make_shared<PcmWindow>();
        pcm->rate = rate;
        pcm->channelCount = 2;
        pcm->channels = {left, right};
        auto peaks = std::make_shared<QVector<TrackData::PeakFrame>>();
        auto lines = std::make_shared<std::vector<WaveformLine>>(count);
        waveform::filters::FiltState state;
        const auto filters = waveform::filters::BandCoefficients::forSampleRate(rate);
        for (int i = 0; i < count; ++i) {
            float low = 1, high = -1;
            waveform_visual::BandPower power;
            for (int bin = 0; bin < 8; ++bin) {
                float a = 1, b = -1;
                for (int j = 0; j < 5; ++j) {
                    const int index = i * 40 + bin * 5 + j;
                    const float v = std::abs(left[index]) >= std::abs(right[index])
                        ? left[index] : right[index];
                    a = std::min(a, v);
                    b = std::max(b, v);
                    auto& z = state.channels[0];
                    const float upper = filters.midHighPass.process(v, z.midHighPass);
                    power.add({filters.bass.process(v, z.bass), filters.midLowPass.process(upper, z.midLowPass),
                               filters.treble.process(v, z.treble), v});
                }
                low = std::min(low, a);
                high = std::max(high, b);
                peaks->push_back({qint8(a * 127), qint8(b * 127)});
            }
            const auto bands = power.amplitudes();
            const auto pack = [](float value) { return quint8(255 * std::min(value, 1.f)); };
            (*lines)[i] = {qint16(low * 32767), qint16(high * 32767), pack(bands.rms),
                pack(bands.bass), pack(bands.mid), pack(bands.treble), waveform_line_flags::kAvailable};
        }
        // Match the deck's 150 Hz band measurements and linear colour
        // sampling between successive spectral centres.
        QVector<TrackData::SpectralWaveformPoint> spectral;
        for (int first = 0; first < count; first += 8) {
            waveform_visual::BandPower power;
            for (int i = first; i < first + 8; ++i) {
                const auto& line = (*lines)[i];
                power.add({line.bass / 255.f, line.mid / 255.f, line.treble / 255.f, line.rms / 255.f});
            }
            const auto v = power.amplitudes();
            spectral.push_back({0, v.rms, v.bass, v.mid, v.treble});
        }
        for (int i = 0; i < count; ++i) {
            auto& line = (*lines)[i];
            const auto v = waveform::interpolateSpectral(spectral, i, count);
            line.bass = quint8(v.bass * 255);
            line.mid = quint8(v.mid * 255);
            line.treble = quint8(v.treble * 255);
        }
        WaveformLineStore source;
        source.reset(881, count, 1200, count);
        ok &= require(source.publish({881, 0, 0, count, count, lines})
                      == WaveformLineStore::PublishResult::Accepted, "PCM fixture published");
        if (!cacheOverride.isEmpty() && qEnvironmentVariableIsSet("BROCKDJ_BENCH_DEEP_ZOOM"))
            qputenv("BROCKDJ_WAVEFORM_CACHE_MB", cacheOverride);
        WaveformTileRasterizer worker([&] { readyCondition.notify_all(); });
        qunsetenv("BROCKDJ_WAVEFORM_CACHE_MB");
        worker.setActiveTrackGeneration(881);
        const auto snapshot = source.snapshot();
        const auto render = [&](double scale, Style style, double dpr = 1.0, int tile = 0) {
            const auto span = renderTileSpan(tile, scale, count);
            auto key = WaveformTileRasterizer::makeKey(*snapshot, tile, span, scale,
                int(128 * dpr), dpr, 0, 0u, style);
            key.pcmId = scale > 1.25 ? 19 : 0;
            worker.request({key, span, snapshot, scale, 128., dpr, 0, {}, peaks,
                            key.pcmId ? pcm : nullptr, rate});
            std::unique_lock lock(readyMutex);
            readyCondition.wait_for(lock, std::chrono::seconds(3),
                                    [&] { return static_cast<bool>(worker.find(key)); });
            const auto ready = worker.find(key);
            if (!ready)
                return QImage{};
            return ready->image;
        };
        const auto directory = qEnvironmentVariable("BROCKDJ_SIGNAL_DIR");
        for (const auto style : {Style::Rgb, Style::EqColor, Style::ThreeBand}) {
            for (double scale : {80., 10., 4., 2., 1.26, 1.24, 0.528, 0.462, 0.396, 0.22, 0.12, 0.086}) {
                const auto image = render(scale, style);
                ok &= require(!image.isNull(), "waveform at each density is ready");
                if (!directory.isEmpty() && !image.isNull()) {
                    QImage capture(image.size(), QImage::Format_RGB32);
                    capture.fill(0xff101114u);
                    QPainter painter(&capture);
                    painter.drawImage(0, 0, image);
                    painter.end();
                    ok &= require(capture.save(directory + QString("/%1-%2.png").arg(int(style)).arg(scale)),
                                  "save the spectral comparison");
                }
            }
        }
        {
            QImage occupancy(2, 128, QImage::Format_ARGB32_Premultiplied);
            occupancy.fill(Qt::transparent);
            SignalDensity bins(128);
            for (int i = 0; i < 10; ++i)
                bins.add(21, i == 0 ? 50 : 27, 1);
            bins.composite(occupancy, 0, {255, 60, 30}, 1);
            bins.add(80, 83, 1);
            bins.composite(occupancy, 1, {90, 160, 255}, 1);
            ok &= require(qAlpha(occupancy.pixel(0, 25)) > qAlpha(occupancy.pixel(0, 45))
                          && qAlpha(occupancy.pixel(0, 45)) > 0 && !occupancy.pixel(0, 64)
                          && !occupancy.pixel(1, 25) && occupancy.pixel(1, 82),
                          "density retains sparse attacks without zero fill or carryover");
        }
        if (music.isEmpty()) {
            for (const auto dpr : {1., 1.25, 1.5, 1.75, 2.}) {
                const auto image = render(80 * dpr, Style::Rgb, dpr);
                if (image.isNull()) {
                    ok = false;
                    continue;
                }
                const auto centroid = [&](int sample) {
                    const int x = 1 + qRound(sample * 2 * dpr);
                    double sum = 0, weight = 0;
                    for (int y = 0; y < image.height(); ++y) {
                        const int alpha = qAlpha(image.pixel(x, y));
                        sum += (y + 0.5) * alpha;
                        weight += alpha;
                    }
                    return weight ? sum / (weight * dpr) : -1.;
                };
                const auto layout = verticalMarkerLayout(128);
                const double scale = 64 - layout.waveformInset;
                for (int sample : {16, 48, 80, 112})
                    ok &= require(std::abs(centroid(sample) - (64 - left[sample] * scale)) < 0.9,
                                  "signed PCM extrema retain phase and DC offset at fractional DPR");
            }
            const auto signal = render(80, Style::Rgb);
            if (!signal.isNull()) {
                bool impulse = false;
                for (int y = 108; y < 128; ++y)
                    impulse |= qAlpha(signal.pixel(801, y)) > 0;
                ok &= require(impulse, "single right-channel transient survives at its sample time");
            }
            const auto adjacent = render(80, Style::Rgb, 1., 1);
            bool same = !adjacent.isNull() && !signal.isNull();
            for (int y = 0; same && y < signal.height(); ++y)
                same = signal.pixel(1025, y) == adjacent.pixel(1, y);
            ok &= require(same, "PCM signal matches across the filter gutter");
            waveform_visual::BandEnergy bands{1, 0, 0, 1};
            const waveform_visual::EqProjection cut({-1, 0, 0});
            ok &= require(std::abs(cut.apply(bands) - 0.0501187) < 0.0001,
                          "cached EQ uses the deck's -26 dB cut");
        }
        if (qEnvironmentVariableIsSet("BROCKDJ_BENCH_DEEP_ZOOM")) {
            std::cout << "playback cache bytes=" << worker.stats().cacheBudgetBytes << '\n';
            for (double zoom : {110., 200., 80. / 0.22}) {
                const double scale = zoom * 0.22 * 2;
                const auto makeRequest = [&](int tile) {
                    const auto span = renderTileSpan(tile, scale, count);
                    auto key = WaveformTileRasterizer::makeKey(*snapshot, tile, span, scale,
                        384, 2, 0, 0u, Style::Rgb);
                    key.pcmId = 20;
                    auto slice = std::make_shared<PcmWindow>();
                    slice->rate = rate;
                    slice->channelCount = 2;
                    const double spp = 40 / scale;
                    slice->firstSample = std::max(0, int((span.physicalBegin - 2) * spp) - 1);
                    const auto length = int(std::ceil((span.physicalEnd + 2) * spp)) + 2 - slice->firstSample;
                    for (auto channel : pcm->channels)
                        slice->channels.push_back(channel.subspan(slice->firstSample, length));
                    return RenderTileRequest{key, span, snapshot, scale, 192., 2., 0, {}, peaks, slice, rate};
                };
                const auto before = worker.stats();
                const auto start = std::chrono::steady_clock::now();
                const double speed = scale * 1200;
                const int tiles = int(std::ceil(speed / kRenderTilePhysicalWidth));
                for (int tile = 1; tile <= tiles; ++tile) {
                    auto req = makeRequest(tile);
                    const auto key = req.key;
                    worker.request(std::move(req));
                    std::unique_lock lock(readyMutex);
                    ok &= require(readyCondition.wait_for(lock, std::chrono::seconds(3),
                        [&] { return static_cast<bool>(worker.find(key)); }), "deep zoom playback tile");
                }
                std::cout << "Retina zoom=" << zoom << " tiles/s=" << tiles << " worker-ms="
                          << (worker.stats().totalRasterUsec - before.totalRasterUsec) / 1000.
                          << " wall-ms=" << std::chrono::duration<double, std::milli>(
                              std::chrono::steady_clock::now() - start).count() << '\n';
                // Simulate 60-Hz scene sync. Only charge uploads that fit the
                // per-frame byte budget. The worker runs asynchronously.
                constexpr double width = 2560;
                const auto guard = playbackGuard(width, speed);
                constexpr int tileBytes = 1026 * 384 * 4;
                const int uploads = int(playbackUploadBytes(speed, 60., tileBytes) / tileBytes);
                std::array<int, kWaveformTilePoolSize> resident{};
                int missingFrames = 0;
                double anchor = -1.e9;
                int first = 0, last = 0;
                const auto epoch = std::chrono::steady_clock::now();
                for (int frame = 0; frame < 65; ++frame) {
                    std::this_thread::sleep_until(epoch + std::chrono::microseconds(frame * 1000000 / 60));
                    const double x = speed * (2. + frame / 60.);
                    if (x - anchor > guard.travel) {
                        anchor = x;
                        first = int(std::floor((x - guard.left) / 1024));
                        last = int(std::ceil((x + width + guard.right) / 1024)) - 1;
                        worker.retainWindow(first, last, x, x + width, 1);
                    }
                    std::vector<RenderTileRequest> requests;
                    for (int tile = first; tile <= last; ++tile) {
                        if (resident[renderTilePoolSlot(tile)] == tile)
                            continue;
                        auto req = makeRequest(tile);
                        req.priority = tileViewportPriority(req.span.physicalBegin,
                            req.span.physicalEnd, x, x + width, 1).rank;
                        requests.push_back(std::move(req));
                    }
                    std::sort(requests.begin(), requests.end(), [](const auto& a, const auto& b) {
                        return a.priority < b.priority;
                    });
                    int budget = uploads;
                    for (auto& req : requests) {
                        const int tile = int(req.key.tileIndex);
                        if (!worker.find(req.key))
                            worker.request(std::move(req));
                        else if (budget > 0) {
                            resident[renderTilePoolSlot(tile)] = tile;
                            --budget;
                        }
                    }
                    for (int tile = int(x / 1024); frame >= 5 && tile * 1024 < x + width; ++tile)
                        if (resident[renderTilePoolSlot(tile)] != tile) {
                            ++missingFrames;
                            break;
                        }
                }
                std::cout << "Retina zoom=" << zoom << " incomplete frames after warmup="
                          << missingFrames << "/60\n";
            }
        }
        const auto stats = worker.stats();
        std::cout << "signal tiles=" << stats.rasterizedTiles << " total=" << stats.totalRasterUsec
                  << " us max=" << stats.worstRasterUsec << " us\n";
    }

    // Regression: the coarse whole-track fallback overview must never be shown
    // magnified into fake detail. It carries a fixed texel count for the whole
    // track, so at ordinary deck zoom levels stretching it across the timeline
    // turns each aggregated sample into a broad smeared block — the "huge wide
    // blocks visible right after load, correct waveform only much later"
    // symptom. Only a view where the whole track roughly fits the viewport may
    // display it.
    {
        constexpr std::uint32_t fallbackTexels = 2048;
        // A 7-minute track at the canonical 1200 lines/s.
        constexpr std::uint32_t sevenMinuteLines = 7 * 60 * 1200;

        // Default deck zoom: ~54x magnification. Must be suppressed.
        const double deckZoomMagnification =
            waveform_render::fallbackOverviewMagnification(
                fallbackTexels, sevenMinuteLines, 0.22, 1.0);
        ok &= require(deckZoomMagnification > 10.0,
                      "test fixture no longer reproduces the magnified fallback");
        ok &= require(!waveform_render::fallbackOverviewMayRepresentDetail(
                          deckZoomMagnification),
                      "hugely magnified whole-track overview must not stand in for detail");

        // Fully zoomed out far enough that the track fits the texel budget.
        const double zoomedOutMagnification =
            waveform_render::fallbackOverviewMagnification(
                fallbackTexels, sevenMinuteLines,
                static_cast<double>(fallbackTexels)
                    / static_cast<double>(sevenMinuteLines),
                1.0);
        ok &= require(waveform_render::fallbackOverviewMayRepresentDetail(
                          zoomedOutMagnification),
                      "1:1 whole-track overview must remain usable as context");

        // DPR participates: the same logical zoom on a 2x display doubles the
        // physical stretch, so the budget has to be evaluated in physical px.
        const double retinaMagnification =
            waveform_render::fallbackOverviewMagnification(
                fallbackTexels, sevenMinuteLines,
                static_cast<double>(fallbackTexels)
                    / static_cast<double>(sevenMinuteLines),
                2.0);
        ok &= require(retinaMagnification > zoomedOutMagnification,
                      "device pixel ratio must scale fallback magnification");

        // Degenerate inputs must never report a usable fallback.
        ok &= require(!waveform_render::fallbackOverviewMayRepresentDetail(
                          waveform_render::fallbackOverviewMagnification(
                              0, sevenMinuteLines, 0.22, 1.0))
                      && !waveform_render::fallbackOverviewMayRepresentDetail(
                          waveform_render::fallbackOverviewMagnification(
                              fallbackTexels, 0, 0.22, 1.0))
                      && !waveform_render::fallbackOverviewMayRepresentDetail(
                          waveform_render::fallbackOverviewMagnification(
                              fallbackTexels, sevenMinuteLines, 0.0, 1.0)),
                      "degenerate fallback geometry must never be displayed");
    }

    // Regression: a guard-window rebase must not wait for one atomic batch.
    // Only two of six new-configuration tiles are deliberately made ready.
    // Those two publish immediately, old-scale keys are rejected per slot,
    // and the fallback covers every remaining slot.
    std::array<waveform_render::RenderTileKey, 6> requiredKeys{};
    std::array<std::optional<waveform_render::RenderTileKey>, 6> displayedKeys{};
    std::array<std::optional<waveform_render::RenderTileKey>, 6> preparedKeys{};
    for (std::size_t index = 0; index < requiredKeys.size(); ++index) {
        requiredKeys[index] = {
            77, 100 + index, static_cast<std::int64_t>(index),
            220'000, 256, 1000, 0, 1};
        auto oldScaleKey = requiredKeys[index];
        oldScaleKey.physicalPixelsPerLineMicros = 1'000'000;
        displayedKeys[index] = oldScaleKey;
    }
    preparedKeys[1] = requiredKeys[1];
    preparedKeys[4] = requiredKeys[4];
    int progressivelyPublished = 0;
    int rejectedOldConfiguration = 0;
    for (std::size_t index = 0; index < requiredKeys.size(); ++index) {
        const bool displayedIsCurrent = waveform_render::currentRenderTileKey(
            displayedKeys[index], requiredKeys[index]);
        const bool preparedIsCurrent = waveform_render::currentRenderTileKey(
            preparedKeys[index], requiredKeys[index]);
        if (preparedIsCurrent)
            ++progressivelyPublished;
        if (displayedKeys[index] && !displayedIsCurrent)
            ++rejectedOldConfiguration;
        const auto coverage = waveform_render::bestAvailableCoverage(
            displayedIsCurrent || preparedIsCurrent, true);
        ok &= require(coverage != waveform_render::WaveformCoverage::Missing,
                      "partial rebase exposed a slot without tile or fallback");
    }
    ok &= require(progressivelyPublished == 2,
                  "ready tiles must publish before the batch is complete");
    ok &= require(rejectedOldConfiguration == 6,
                  "old zoom/window tile keys must never survive a rebase");
    ok &= require(waveform_render::viewKeyFor(requiredKeys[0])
                      != waveform_render::viewKeyFor(*displayedKeys[0]),
                  "old and new zoom configurations shared one ViewKey");

    // Rebase workload used to compare serial and parallel rasterization. Queue
    // all slots together, as ScrollingWaveformItem does after crossing a guard.
    WaveformLineStore rebaseStore;
    constexpr std::uint32_t rebaseTileCount = 24;
    constexpr std::uint32_t rebaseLineCount = rebaseTileCount
        * waveform_render::kRenderTilePhysicalWidth;
    rebaseStore.reset(88, rebaseLineCount);
    const auto rebaseChunkCount = (rebaseLineCount
        + WaveformLineStore::kChunkSize - 1) / WaveformLineStore::kChunkSize;
    for (std::uint32_t chunkIndex = 0; chunkIndex < rebaseChunkCount; ++chunkIndex) {
        const auto firstLine = chunkIndex * WaveformLineStore::kChunkSize;
        const auto lineCount = std::min(
            WaveformLineStore::kChunkSize, rebaseLineCount - firstLine);
        auto lines = std::make_shared<std::vector<WaveformLine>>(lineCount);
        for (std::size_t lineIndex = 0; lineIndex < lines->size(); ++lineIndex) {
            auto& line = (*lines)[lineIndex];
            line.minimum = static_cast<std::int16_t>(-12'000 - lineIndex % 4'000);
            line.maximum = static_cast<std::int16_t>(14'000 + lineIndex % 4'000);
            line.rms = 220;
            line.bass = 220;
            line.mid = 110;
            line.treble = 55;
            line.flags = waveform_line_flags::kAvailable
                | waveform_line_flags::kFinal;
        }
        ok &= require(rebaseStore.publish({
                          88, chunkIndex, firstLine, lineCount,
                          rebaseLineCount, std::move(lines)})
                          == WaveformLineStore::PublishResult::Accepted,
                      "rebase benchmark chunk must publish");
    }
    const auto rebaseSnapshot = rebaseStore.snapshot();
    waveform_render::WaveformTileRasterizer rebaseRasterizer([&] {
        readyCondition.notify_all();
    });
    rebaseRasterizer.setActiveTrackGeneration(rebaseSnapshot->trackGeneration);
    const auto rebaseStarted = std::chrono::steady_clock::now();
    for (std::uint32_t tileIndex = 0; tileIndex < rebaseTileCount; ++tileIndex) {
        const auto span = waveform_render::renderTileSpan(
            tileIndex, 1.0, rebaseLineCount);
        const auto key = waveform_render::WaveformTileRasterizer::makeKey(
            *rebaseSnapshot, tileIndex, span, 1.0, 512, 1.0);
        rebaseRasterizer.request({key, span, rebaseSnapshot, 1.0, 512.0,
                                  1.0, static_cast<double>(tileIndex)});
    }
    {
        std::unique_lock lock(readyMutex);
        ok &= require(readyCondition.wait_for(
                          lock, std::chrono::seconds(5), [&] {
                              return rebaseRasterizer.stats().rasterizedTiles
                                  >= rebaseTileCount;
                          }),
                      "guard-window tile batch did not complete in time");
    }
    const auto rebaseElapsed = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - rebaseStarted).count();
    const auto rebaseStats = rebaseRasterizer.stats();
    ok &= require(rebaseStats.workerCount == 1,
                  "waveform rasterization must reserve CPU for realtime audio");
    ok &= require(rebaseStats.maximumConcurrentWorkers == 1,
                  "waveform rasterization exceeded its audio-safe worker budget");
    ok &= require(rebaseStats.pendingRequests == 0,
                  "completed tile batch left queued or in-flight requests");
    std::cout << "waveform 24-tile rebase: wall=" << rebaseElapsed
              << " us, worst=" << rebaseStats.worstRasterUsec
              << " us, total-worker=" << rebaseStats.totalRasterUsec
              << " us, workers=" << rebaseStats.workerCount
              << ", max-concurrent=" << rebaseStats.maximumConcurrentWorkers
              << '\n';
    return ok ? 0 : 1;
}
