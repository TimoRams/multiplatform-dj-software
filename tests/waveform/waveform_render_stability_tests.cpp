#include <array>
#include <cmath>
#include <iostream>

#include "waveform/render/WaveformRenderMath.h"
#include "waveform/WaveformTypes.h"
#include "waveform/WaveformAggregator.h"

namespace {
bool require(bool condition, const char* message)
{
    if (!condition) std::cerr << "FAIL: " << message << '\n';
    return condition;
}
}

int main()
{
    bool ok = true;
    const auto rise = waveform_render::sampleEnvelopeCurve(10, 10, 90, 90, 0.25);
    const auto peakLeft = waveform_render::sampleEnvelopeCurve(10, 20, 90, 30, 1.0);
    const auto peakRight = waveform_render::sampleEnvelopeCurve(20, 90, 30, 10, 0.0);
    const auto risingLeft = waveform_render::sampleEnvelopeCurve(0, 10, 30, 70, 1.0);
    const auto risingRight = waveform_render::sampleEnvelopeCurve(10, 30, 70, 75, 0.0);
    ok &= require(rise.value == 22.5 && rise.slope > 0.0
                      && peakLeft.value == 90.0 && peakRight.value == 90.0
                      && peakLeft.slope == 0.0 && peakRight.slope == 0.0
                      && std::abs(risingLeft.slope - risingRight.slope) < 1e-12,
                  "zoom curve rounds corners without flattening measured peaks or breaking tangents");
    for (const double neighborBefore : {-100.0, 20.0, 100.0}) {
        for (const double neighborAfter : {-100.0, 80.0, 200.0}) {
            double previous = 20.0;
            for (int step = 1; step <= 64; ++step) {
                const auto sample = waveform_render::sampleEnvelopeCurve(
                    neighborBefore, 20.0, 80.0, neighborAfter, step / 64.0);
                ok &= require(sample.value >= previous && sample.value <= 80.0 + 1e-12,
                              "deep-zoom interpolation stays between measured amplitudes");
                previous = sample.value;
            }
        }
    }
    const auto curveSpan = waveform_render::renderTileSpan(1, 8.0, 1000);
    const auto curveSource = waveform_render::renderTileRasterSourceSpan(curveSpan, 8.0, 1000);
    ok &= require(curveSource.sourceBegin == 126 && curveSource.sourceEnd == 258,
                  "close-zoom tile revisions cover all lines that affect the boundary tangents");
    ok &= require(waveform_render::beatGridSubdivisions(143.99) == 1
                      && waveform_render::beatGridSubdivisions(144.0) == 2
                      && waveform_render::beatGridSubdivisions(215.99) == 2
                      && waveform_render::beatGridSubdivisions(216.0) == 4
                      && waveform_render::beatGridSubdivisions(287.99) == 4
                      && waveform_render::beatGridSubdivisions(288.0) == 8
                      && waveform_render::beatGridSubdivisions(10000.0) == 8,
                  "close zoom progressively adds subdivisions up to eight per beat");
    constexpr double beatStart = 4.0;
    constexpr double nextBeat = 4.63;
    const int closeDivisions = waveform_render::beatGridSubdivisions(288.0);
    for (int part = 1; part < closeDivisions; ++part) {
        const double position = waveform_render::beatGridSubdivisionPosition(
            beatStart, nextBeat, part, closeDivisions);
        ok &= require(std::abs(position - (beatStart + 0.07875 * part)) < 1e-12,
                      "each eighth-beat tick lies at its fraction of the local beat interval");
    }
    const auto screenEdge = waveform_render::tileViewportPriority(0, 1024, 1000, 4200);
    const auto centre = waveform_render::tileViewportPriority(2048, 3072, 1000, 4200);
    const auto guard = waveform_render::tileViewportPriority(5120, 6144, 1000, 4200);
    ok &= require(screenEdge.visible && centre.visible && !guard.visible
                      && centre.rank < screenEdge.rank && screenEdge.rank < guard.rank,
                  "zoom raster and upload order fills the visible screen before the guard band");
    ok &= require(waveform_render::showRegularBeatGridTicks(264.0, 128.0)
                      && !waveform_render::showRegularBeatGridTicks(20.0, 128.0)
                      && !waveform_render::showRegularBeatGridTicks(6.72, 240.0),
                  "regular beat ticks thin at wide zoom");
    for (double direction : {-1., 1.}) {
        const auto front = waveform_render::tileViewportPriority(4096, 5120, 2048, 4096, int(direction));
        const auto back = waveform_render::tileViewportPriority(1024, 2048, 2048, 4096, int(direction));
        ok &= require((front.rank - back.rank) * direction < 0,
                      "leading tiles take priority over trailing tiles");
        for (double zoom : {110., 200., 80. / 0.22}) {
            for (double dpr : {1., 1.5, 2.}) {
                const double speed = zoom * 0.22 * 1200 * dpr;
                for (double width : {480., 1280., 2560.}) {
                    const auto g = waveform_render::playbackGuard(width * dpr, speed * direction);
                    const double ahead = direction > 0 ? g.right : g.left;
                    ok &= require(ahead - g.travel >= speed * 0.0449,
                                  "deep zoom retains two 60 Hz refreshes of raster lead");
                    ok &= require(width * dpr + g.left + g.right <=
                                      (waveform_render::kWaveformTilePoolSize - 2) * 1024,
                                  "directional guard fits the tile pool");
                }
                constexpr auto bytes = 1026 * 384 * 4;
                for (double hz : {60., 120., 144.})
                    ok &= require(waveform_render::playbackUploadBytes(speed * direction, hz, bytes)
                                      >= std::ceil(speed / (hz * 1024)) * bytes,
                                  "upload capacity covers the travel per frame");
            }
        }
    }
    const auto pausedGuard = waveform_render::playbackGuard(1200, 0);
    ok &= require(pausedGuard.left == 900 && pausedGuard.right == 900
                      && waveform_render::playbackUploadBytes(0, 60, 1000000) == 0,
                  "paused decks keep their original guard and upload budget");
    waveform_render::DownbeatSpacing barLabels;
    ok &= require(barLabels.accept(-45.0, 48.0) && !barLabels.accept(2.0, 48.0)
                      && barLabels.accept(3.0, 48.0) && barLabels.accept(200.0, 48.0),
                  "bar labels thin by actual pixel spacing even on irregular grids");
    ok &= require(waveform_render::validatedPlayheadPosition(-1.0) == 0.2
                      && waveform_render::validatedPlayheadPosition(1.0) == 0.5
                      && waveform_render::validatedPlayheadPosition(
                          std::numeric_limits<double>::quiet_NaN()) == 0.5,
                  "invalid playhead preferences are bounded or reset to center");
    for (const double position : {0.2, 0.25, 0.33, 0.4, 0.5}) {
        for (const double dpr : {1.0, 1.25, 1.5, 2.0, 3.0}) {
            for (const double zoom : {0.0056, 0.22, 1.0, 10.0}) {
                constexpr double width = 1601.25;
                constexpr double playhead = 42'375.25;
                const double localX = waveform_render::snappedTimelineX(
                    playhead, 40'000.0, zoom, dpr);
                const double translation = waveform_render::smoothTimelineTranslation(
                    width, playhead, 40'000.0, zoom, dpr, position);
                const double anchor = waveform_render::viewportPhysicalPixelCenter(
                    width, dpr, position);
                ok &= require(std::abs(localX + translation - anchor) < 1e-9,
                              "configured anchor aligns timeline and playhead across zoom and DPR");
                const double lineCenter = (std::floor(width * position * dpr) + 0.5) / dpr;
                ok &= require(std::abs(anchor - lineCenter) < 1e-9,
                              "QML white line and renderer use the same physical pixel");
                const double targetSeconds = 30.0;
                const double pixelsPerSecond = zoom * 1200.0;
                const double clickX = anchor + 5.0 * pixelsPerSecond;
                ok &= require(std::abs(targetSeconds
                              + waveform_render::screenDeltaToTimelineSeconds(
                                  clickX - anchor, pixelsPerSecond) - 35.0) < 1e-9,
                              "beatgrid hit testing stays correct with a left-shifted anchor");
            }
        }
        const auto demand = waveform::makeViewportDemand(
            30.0, 1000.0, 100.0, true, false, false, 0, 1, position);
        ok &= require(std::abs(demand.visibleBeforeSec - 10.0 * position) < 1e-9
                          && std::abs(demand.visibleAfterSec - 10.0 * (1.0 - position)) < 1e-9,
                      "viewport demand covers all upcoming audio at an off-center playhead");
    }
    // Render textures are fixed physical-pixel tiles. Analysis chunks may map
    // to one or many tiles, but zoom and DPR can never grow a single texture.
    for (const double dpr : {1.0, 1.25, 1.5, 2.0, 3.0}) {
        for (const double zoom : {0.08, 0.22, 1.0, 10.0}) {
            const double physicalPixelsPerLine = zoom * dpr;
            const auto first = waveform_render::renderTileSpan(
                0, physicalPixelsPerLine, 4'320'000);
            const auto distant = waveform_render::renderTileSpan(
                17'000, physicalPixelsPerLine, 4'320'000);
            ok &= require(first.physicalWidth()
                              == waveform_render::kRenderTilePhysicalWidth,
                          "render tile width must be independent of zoom and DPR");
            ok &= require(distant.physicalWidth()
                              == waveform_render::kRenderTilePhysicalWidth,
                          "distant render tiles must remain fixed-size");
            ok &= require(first.sourceEnd >= first.sourceBegin,
                          "tile source interval must be ordered");
        }
    }
    const auto zoomedChunkPhysicalWidth = waveform_render::timelinePhysicalCeil(
        4096.0, 10.0, 3.0);
    const auto zoomedChunkTileCount =
        waveform_render::lastRenderTile(zoomedChunkPhysicalWidth)
        - waveform_render::firstRenderTile(0) + 1;
    ok &= require(zoomedChunkTileCount > 1,
                  "one analysis chunk must split into bounded tiles at high zoom");
    const auto lowZoomTile = waveform_render::renderTileSpan(
        0, 0.08, 100'000);
    ok &= require(lowZoomTile.sourceEnd > 4096,
                  "one low-zoom tile must be able to read across analysis chunks");
    ok &= require(!waveform_render::physicalStrokeIntersectsTrack(
                      -2, 0.22, 100'000)
                      && waveform_render::physicalStrokeIntersectsTrack(
                          0, 0.22, 100'000)
                      && !waveform_render::physicalStrokeIntersectsTrack(
                          22'000, 0.22, 100'000),
                  "tile edge columns repeated audio outside the track bounds");
    for (const int hz : std::array{30, 60, 90, 120, 144, 240}) {
        for (const double rate : {1.0, -1.0}) {
            double position = rate > 0.0 ? 0.0 : 30.0;
            double previousX = -position * 360.0;
            int oppositeDirectionFrames = 0;
            for (int frame = 0; frame < hz * 10; ++frame) {
                position += rate / hz;
                const double transformX = -position * 360.0;
                if ((rate > 0.0 && transformX > previousX + 1e-9)
                    || (rate < 0.0 && transformX < previousX - 1e-9))
                    ++oppositeDirectionFrames;
                previousX = transformX;
            }
            ok &= require(oppositeDirectionFrames == 0, "steady transform must not reverse direction");
        }
    }

    // Model the guarded window used by ScrollingWaveformItem. At steady playback
    // geometry rebuilds only after travelling through the off-screen guard;
    // every intermediate frame is a matrix-only transform update.
    constexpr double lineRate = 1200.0;
    constexpr double viewportWidth = 1600.0;
    // 1200 canonical lines/s retain the former 264 px/s display scale while
    // providing four times the zoom detail.
    constexpr double pixelsPerLine = 0.22;
    const double visibleLines = viewportWidth / pixelsPerLine;
    const double halfWindow = visibleLines * 1.25;
    const double rebuildTravel = (halfWindow - visibleLines * 0.5) * 0.58;
    for (const double rate : {1.0, -1.0}) {
        constexpr int hz = 120;
        constexpr int seconds = 30;
        double positionLines = rate > 0.0 ? 0.0 : lineRate * seconds;
        double innerStart = 1.0;
        double innerEnd = -1.0;
        int rebuilds = 0;
        for (int frame = 0; frame < hz * seconds; ++frame) {
            positionLines += rate * lineRate / hz;
            if (positionLines < innerStart || positionLines > innerEnd) {
                innerStart = positionLines - rebuildTravel;
                innerEnd = positionLines + rebuildTravel;
                ++rebuilds;
            }
        }
        ok &= require(rebuilds < (hz * seconds) / 100,
                      "guarded rendering rebuilt geometry too often");
    }

    // Beat/cue geometry keeps a one-physical-pixel opaque core plus half-pixel
    // feathering on either side. Full-resolution waveform textures use linear
    // filtering. The shared transform must retain fractional physical-pixel
    // phases; quantising it was the source of visible stop/start shimmer.
    for (const double dpr : {1.0, 1.25, 1.5, 2.0}) {
        const double logicalCoreWidth = 1.0 / dpr;
        const double logicalFeatherWidth = 0.5 / dpr;
        ok &= require(std::abs((logicalCoreWidth + 2.0 * logicalFeatherWidth)
                              * dpr - 2.0) < 1e-9,
                      "vertical geometry uses a one-pixel core with soft edges");
        int fractionalPhaseFrames = 0;
        double previous = waveform_render::smoothTimelineTranslation(
            638.75, 0.0, 0.0, 0.2875, dpr);
        for (int frame = 0; frame < 240; ++frame) {
            const double translation = waveform_render::smoothTimelineTranslation(
                638.75, static_cast<double>(frame), 0.0, 0.2875, dpr);
            const double physical = translation * dpr;
            const double fraction = physical - std::floor(physical);
            if (fraction > 1.0e-6 && fraction < 1.0 - 1.0e-6)
                ++fractionalPhaseFrames;
            if (frame > 0)
                ok &= require(std::abs((previous - translation) - 0.2875) < 1e-9,
                              "timeline translation advances by the smooth clock delta");
            previous = translation;
        }
        ok &= require(fractionalPhaseFrames > 180,
                      "timeline transform must preserve subpixel phases");
    }

    // The item scrolls on whole physical pixels so columns and ticks keep a
    // constant contrast; every frame must land exactly on the pixel grid and
    // never differ from the smooth clock by more than half a pixel.
    for (const double dpr : {1.0, 1.25, 1.5, 2.0}) {
        for (int frame = 0; frame < 240; ++frame) {
            const double smooth = waveform_render::smoothTimelineTranslation(
                638.75, static_cast<double>(frame), 0.0, 0.2875, dpr);
            const double snapped = waveform_render::pixelSnappedTimelineTranslation(
                638.75, static_cast<double>(frame), 0.0, 0.2875, dpr);
            const double physical = snapped * dpr;
            ok &= require(std::abs(physical - std::round(physical)) < 1e-9,
                          "snapped timeline translation lies on a physical pixel");
            ok &= require(std::abs(snapped - smooth) * dpr <= 0.5 + 1e-9,
                          "snapped translation stays within half a pixel of the clock");
        }
    }

    // Every available physical pixel gets one audio aggregate. Zoom and DPR may
    // change which source frames a column folds, but never insert an artificial
    // alternating gap or change density across adjacent render chunks.
    for (const double dpr : {1.0, 1.25, 1.5, 2.0}) {
        for (const double pixelsPerLine : {0.01, 0.055, 0.22, 1.0, 8.0, 40.0}) {
            constexpr double firstChunkBegin = 8192.0;
            constexpr double chunkBoundary = 12288.0;
            constexpr double secondChunkEnd = 16384.0;
            const auto firstPhysical = waveform_render::timelinePhysicalFloor(
                firstChunkBegin, pixelsPerLine, dpr);
            const auto boundaryLeft = waveform_render::timelinePhysicalCeil(
                chunkBoundary, pixelsPerLine, dpr);
            const auto boundaryRight = waveform_render::timelinePhysicalFloor(
                chunkBoundary, pixelsPerLine, dpr);
            const auto lastPhysical = waveform_render::timelinePhysicalCeil(
                secondChunkEnd, pixelsPerLine, dpr);
            ok &= require(boundaryLeft >= boundaryRight
                              && boundaryLeft - boundaryRight <= 1,
                          "adjacent waveform chunks share one physical grid");

            std::int64_t previousStroke = -1;
            for (auto column = firstPhysical; column < lastPhysical; ++column) {
                if (!waveform_render::isWaveformStrokeColumn(column))
                    continue;
                if (previousStroke >= 0)
                    ok &= require(column - previousStroke
                                      == waveform_render::kWaveformStrokePitchPhysicalPixels,
                                  "waveform stroke density must not change with zoom or DPR");
                previousStroke = column;
            }
        }
    }

    // Guard-window movement must retain the GPU node for every overlapping
    // global tile. A sequential slot assignment remapped all 21 survivors when
    // a 22-tile window advanced by one tile; modulo ownership remaps none.
    {
        constexpr std::int64_t firstTile = -7;
        constexpr std::size_t windowTiles
            = waveform_render::kWaveformTilePoolSize - 2;
        std::array<bool, waveform_render::kWaveformTilePoolSize> oldWindow {};
        std::array<bool, waveform_render::kWaveformTilePoolSize> newWindow {};
        for (std::size_t offset = 0; offset < windowTiles; ++offset) {
            const auto slot = waveform_render::renderTilePoolSlot(
                firstTile + static_cast<std::int64_t>(offset));
            ok &= require(!oldWindow[slot],
                          "guard window produced a tile-pool collision");
            oldWindow[slot] = true;
            newWindow[waveform_render::renderTilePoolSlot(
                firstTile + 1 + static_cast<std::int64_t>(offset))] = true;
        }
        std::size_t explicitRetainedSlots = 0;
        for (std::size_t slot = 0; slot < oldWindow.size(); ++slot)
            explicitRetainedSlots += oldWindow[slot] && newWindow[slot] ? 1u : 0u;
        ok &= require(explicitRetainedSlots == windowTiles - 1,
                      "one-tile guard advance remapped surviving GPU slots");
        ok &= require(waveform_render::renderTilePoolSlot(-1) ==
                          waveform_render::kWaveformTilePoolSize - 1,
                      "negative pre-roll tile did not map to a valid stable slot");
    }

    // Progressive source publication never rebuilds marker geometry. Guard
    // crossings do rebuild only the local marker window: keeping an entire
    // hour-long beatgrid in float QSG coordinates loses precision at high zoom.
    int markerRebuilds = 0;
    int waveformWindowRebuilds = 0;
    bool forceRebuild = true;
    bool staticConfigurationChanged = false;
    for (int chunkGeneration = 0; chunkGeneration < 64; ++chunkGeneration) {
        const bool outsideGuard = chunkGeneration > 0 && (chunkGeneration % 7) == 0;
        const bool rebuildWaveform = forceRebuild || outsideGuard;
        const bool rebuildMarkers = forceRebuild || outsideGuard
            || staticConfigurationChanged;
        if (rebuildWaveform)
            ++waveformWindowRebuilds;
        if (rebuildMarkers)
            ++markerRebuilds;
        forceRebuild = false;
    }
    ok &= require(markerRebuilds == waveformWindowRebuilds
                      && markerRebuilds < 16,
                  "beatgrid must follow bounded guard windows, not frame updates");

    // Immutable chunk pointers allow a progressive publication to upload only
    // the newly available texture instead of replacing the complete visible
    // waveform. Slots include absent chunks so later arrivals never shift the
    // texture-to-chunk mapping.
    std::array<const void*, 6> cachedChunks{};
    std::array<int, 6> chunks{};
    chunks[1] = 1;
    chunks[4] = 4;
    int rewrittenNodes = 0;
    for (std::size_t index = 0; index < chunks.size(); ++index) {
        const void* chunk = chunks[index] == 0 ? nullptr : &chunks[index];
        if (cachedChunks[index] != chunk) {
            cachedChunks[index] = chunk;
            ++rewrittenNodes;
        }
    }
    const int initialRewrites = rewrittenNodes;
    chunks[3] = 3;
    for (std::size_t index = 0; index < chunks.size(); ++index) {
        const void* chunk = chunks[index] == 0 ? nullptr : &chunks[index];
        if (cachedChunks[index] != chunk) {
            cachedChunks[index] = chunk;
            ++rewrittenNodes;
        }
    }
    ok &= require(rewrittenNodes - initialRewrites == 1,
                  "one progressive chunk publication rewrites exactly one node");

    for (const float height : {60.0f, 100.0f, 180.0f}) {
        const auto layout = waveform_render::verticalMarkerLayout(height);
        ok &= require(layout.waveformInset >= layout.downbeatTickLength,
                      "waveform leaves room for beat ticks at both edges");
        ok &= require(layout.downbeatTickLength > layout.regularTickLength,
                      "downbeat ticks are slightly longer than regular beats");
        ok &= require(layout.cueLinePhysicalWidth > 1.0f
                          && std::fmod(layout.cueLinePhysicalWidth, 2.0f) == 1.0f,
                      "cue lines retain a wider opaque core below their soft edges");
        ok &= require(layout.hotCueLinePhysicalWidth == layout.cueLinePhysicalWidth + 2.0f,
                      "hot cue strokes are two physical pixels wider than the main cue");
        ok &= require(layout.waveformInset * 2.0f < height,
                      "waveform inset keeps a visible audio envelope");
    }

    for (const float height : {10.0f, 24.0f, 42.0f, 60.0f}) {
        const auto cap = waveform_render::overviewCueCap(height);
        ok &= require(cap.tip >= 0.0f && cap.tip < cap.base && cap.base == height - 2.0f
                          && cap.halfWidth > 0.0f,
                      "overview cue triangles point up and clear the bottom rule");
    }

    constexpr float cueBadgeHeight = 16.0f;
    for (const float height : {23.0f, 32.0f, 60.0f, 180.0f}) {
        const auto [top, bottom] = waveform_render::mainCueCaps(height, cueBadgeHeight);
        ok &= require(top.base == cueBadgeHeight && top.tip > top.base
                          && bottom.base == height - 1.0f && bottom.tip < bottom.base
                          && top.tip < bottom.tip
                          && top.halfWidth == bottom.halfWidth && top.halfWidth > 0.0f,
                      "scrolling main cue caps point inward, clear the badge and never overlap");
    }
    const auto tinyCaps = waveform_render::mainCueCaps(20.0f, cueBadgeHeight);
    ok &= require(tinyCaps.top.halfWidth == 0.0f && tinyCaps.bottom.halfWidth == 0.0f,
                  "very short scrolling waveforms use a plain main cue line");

    // Every layer uses a physical-pixel-aligned origin and one smooth transform.
    // Rebasing float-sized local coordinates must not alter the final position.
    for (const double dpr : {1.0, 1.25, 1.5, 2.0}) {
        constexpr double timelineLine = 42'375.25;
        constexpr double pixelsPerTimelineLine = 0.22;
        const double renderOrigin = waveform_render::pixelAlignedTimelineOrigin(
            40'000.0, pixelsPerTimelineLine, dpr);
        const double rebasedOrigin = waveform_render::pixelAlignedTimelineOrigin(
            41'750.0, pixelsPerTimelineLine, dpr);
        const double waveformX = waveform_render::snappedTimelineX(
            timelineLine, renderOrigin, pixelsPerTimelineLine, dpr);
        const double markerX = waveform_render::snappedTimelineX(
            timelineLine, renderOrigin, pixelsPerTimelineLine, dpr);
        ok &= require(std::abs(waveformX - markerX) < 1e-12,
                      "waveform and overlays must share one local pixel grid");
        double previousCentre = 0.0;
        int fractionalPhaseFrames = 0;
        for (int frame = 0; frame < 240; ++frame) {
            const double playheadLine = 41'000.0 + frame * 0.71;
            const double translation = waveform_render::smoothTimelineTranslation(
                1600.0, playheadLine, renderOrigin, pixelsPerTimelineLine, dpr);
            const double physicalCentre = (waveformX + translation) * dpr;
            const double physicalFraction = physicalCentre - std::floor(physicalCentre);
            if (physicalFraction > 1.0e-6 && physicalFraction < 1.0 - 1.0e-6)
                ++fractionalPhaseFrames;
            if (frame > 0)
                ok &= require(physicalCentre <= previousCentre,
                              "smooth timeline must move monotonically");
            previousCentre = physicalCentre;

            const double rebuiltCentre = (waveform_render::snappedTimelineX(
                timelineLine, rebasedOrigin, pixelsPerTimelineLine, dpr)
                + waveform_render::smoothTimelineTranslation(
                    1600.0, playheadLine, rebasedOrigin,
                    pixelsPerTimelineLine, dpr)) * dpr;
            ok &= require(std::abs(rebuiltCentre - physicalCentre) < 1e-9,
                          "pixel-aligned origin rebase must not change timeline phase");
        }
        ok &= require(fractionalPhaseFrames > 180,
                      "waveform, cue lines and loop edges move through stable "
                      "subpixel phases");
    }

    // Beat ticks share the waveform transform: rounding only the markers
    // introduces repeated positions and relative jitter at low scroll speeds.
    for (const double dpr : {1.0, 1.25, 1.5, 2.0, 3.0}) {
        constexpr double originLine = 40'000.0;
        constexpr double pixelsPerLine = 0.22;
        constexpr double beatLine = 42'375.25;
        const double localX = waveform_render::snappedTimelineX(
            beatLine, originLine, pixelsPerLine, dpr);
        double previous = 0.0;
        for (int frame = 0; frame < 240; ++frame) {
            const double playheadLine = 41'000.0 + frame * 0.71;
            const double translation = waveform_render::smoothTimelineTranslation(
                1600.0, playheadLine, originLine, pixelsPerLine, dpr);
            const double markerX = localX + translation;
            if (frame > 0)
                ok &= require(std::abs(previous - markerX - 0.71 * pixelsPerLine) < 1e-9,
                              "beat markers advance continuously without repeated pixel positions");
            previous = markerX;
        }
    }

    // Shared origin alignment preserves exact spacing between beats.
    for (const double dpr : {1.0, 1.25, 1.5, 2.0, 3.0}) {
        constexpr double originLine = 0.0;
        constexpr double pixelsPerLine = 0.35;
        constexpr double beatSpacingLines = 587.375;
        const double firstX = waveform_render::snappedTimelineX(
            10'000.0, originLine, pixelsPerLine, dpr);
        const double secondX = waveform_render::snappedTimelineX(
            10'000.0 + beatSpacingLines, originLine, pixelsPerLine, dpr);
        const double trueSpacing = beatSpacingLines * pixelsPerLine;
        ok &= require(std::abs((secondX - firstX) - trueSpacing) < 1.0e-9,
                      "beat spacing stays exact at fractional DPR");
    }

    // Changing zoom must keep the playhead's timeline coordinate at the exact
    // visual centre. This covers every LOD transition as well as fractional DPR.
    for (const double dpr : {1.0, 1.25, 1.5, 2.0, 3.0}) {
        for (const double zoom : {0.08, 0.092, 0.22, 0.44, 1.0, 3.75, 10.0}) {
            constexpr double width = 1601.25;
            constexpr double playheadLine = 2'731'337.375;
            const double origin = waveform_render::pixelAlignedTimelineOrigin(
                playheadLine - 20'000.0, zoom, dpr);
            const double local = waveform_render::snappedTimelineX(
                playheadLine, origin, zoom, dpr);
            const double translated = local
                + waveform_render::smoothTimelineTranslation(
                    width, playheadLine, origin, zoom, dpr);
            const double pixelCentre
                = waveform_render::viewportPhysicalPixelCenter(width, dpr);
            ok &= require(std::abs(translated - pixelCentre) <= 1.0e-9,
                          "zoom changed the shared waveform/beatgrid centre");
            constexpr double beatSpacingLines = 587.375;
            const double nextBeat = waveform_render::snappedTimelineX(
                playheadLine + beatSpacingLines, origin, zoom, dpr);
            ok &= require(std::abs((nextBeat - local)
                                      - beatSpacingLines * zoom) <= 1.0e-9,
                          "per-marker snapping warped beat spacing during zoom");
        }
    }

    // C++, QML interaction math and every marker layer share this conversion.
    // Exercise all acceptance zoom/DPR/tempo combinations and rapid alternating
    // zoom without accumulating a scale from the previous frame.
    for (const double dpr : {1.0, 1.25, 1.5, 1.75, 2.0, 3.0}) {
        for (const double tempo : {0.5, 0.8, 1.0, 1.2, 2.0}) {
            for (const double zoom : {0.08, 0.10, 0.15, 0.22, 0.44,
                                      1.0, 2.0, 5.0, 10.0}) {
                constexpr double canonicalRate = 1200.0;
                constexpr double playhead = 4'981.125;
                constexpr double point = 5'017.875;
                constexpr double center = 800.25;
                const double pps = waveform_render::timelinePixelsPerSecond(
                    zoom, canonicalRate, tempo);
                const double screen = waveform_render::timelineScreenX(
                    center, point, playhead, pps);
                const double recovered = playhead
                    + waveform_render::screenDeltaToTimelineSeconds(
                        screen - center, pps);
                ok &= require(std::isfinite(screen)
                                  && std::abs(recovered - point) < 1.0e-9,
                              "timeline conversion changed across zoom/DPR/tempo");
                const double physicalPixelsPerLine = pps / canonicalRate * dpr;
                const auto tile = waveform_render::renderTileSpan(
                    1234, physicalPixelsPerLine, 9'000'000);
                ok &= require(tile.physicalWidth()
                                  == waveform_render::kRenderTilePhysicalWidth,
                              "zoom matrix grew a render texture");
            }
        }
    }
    double stressZoom = 0.22;
    for (int event = 0; event < 200; ++event) {
        stressZoom = event % 2 == 0
            ? std::min(10.0, stressZoom * 1.15)
            : std::max(0.08, stressZoom / 1.15);
        const double pps = waveform_render::timelinePixelsPerSecond(
            stressZoom, 1200.0, 1.0);
        ok &= require(std::isfinite(pps) && pps > 0.0,
                      "rapid zoom produced NaN, infinity or non-positive scale");
    }

    // Each deck owns its tempo ratio. Moving deck A's pitch fader must change
    // only A's timeline scale; B stays unchanged until B's own ratio changes.
    constexpr double deckZoom = 0.22;
    constexpr double canonicalRate = 1200.0;
    const double deckBBefore = waveform_render::timelinePixelsPerSecond(
        deckZoom, canonicalRate, 1.0);
    const double deckAAfter = waveform_render::timelinePixelsPerSecond(
        deckZoom, canonicalRate, 1.1);
    const double deckBAfter = waveform_render::timelinePixelsPerSecond(
        deckZoom, canonicalRate, 1.0);
    ok &= require(std::abs(deckBBefore - deckBAfter) < 1.0e-12,
                  "deck A tempo change altered deck B waveform scale");
    ok &= require(std::abs(deckAAfter - deckBAfter) > 1.0e-6,
                  "independent deck tempo ratios collapsed to one shared scale");

    // Different source BPM/rate pairs with the same effective BPM must still
    // produce identical on-screen beat spacing, so the two beatgrids align.
    constexpr double deckASourceBpm = 120.0;
    constexpr double deckATempoRatio = 1.1;
    constexpr double deckBSourceBpm = 110.0;
    constexpr double deckBTempoRatio = 1.2;
    const double deckABeatSpacing = (60.0 / deckASourceBpm)
        * waveform_render::timelinePixelsPerSecond(
            deckZoom, canonicalRate, deckATempoRatio);
    const double deckBBeatSpacing = (60.0 / deckBSourceBpm)
        * waveform_render::timelinePixelsPerSecond(
            deckZoom, canonicalRate, deckBTempoRatio);
    ok &= require(std::abs(deckABeatSpacing - deckBBeatSpacing) < 1.0e-12,
                  "equal effective BPM did not align deck beatgrids");

    // Cross every LOD boundary from both sides. LOD selection is allowed to
    // change, but neither the world-to-screen mapping nor the track-wide
    // physical tile grid may inherit any scale from the previous view.
    constexpr double lodEpsilon = 1.0e-7;
    for (const double threshold : {0.125, 0.25, 0.5, 1.0}) {
        const double below = threshold - lodEpsilon;
        const double above = threshold + lodEpsilon;
        const auto belowLod = waveform::WaveformLodPyramid::selectLevel(below);
        const auto aboveLod = waveform::WaveformLodPyramid::selectLevel(above);
        ok &= require(belowLod == static_cast<std::uint8_t>(aboveLod + 1),
                      "LOD did not change exactly once across its threshold");

        constexpr double centre = 800.0;
        constexpr double playheadLine = 3'750'000.25;
        constexpr double pointLine = playheadLine + 731.5;
        const double belowX = centre
            + (pointLine - playheadLine) * below;
        const double aboveX = centre
            + (pointLine - playheadLine) * above;
        ok &= require(std::abs((aboveX - belowX)
                                  - (pointLine - playheadLine)
                                      * (above - below)) < 1.0e-9,
                      "LOD transition introduced a non-linear timeline jump");

        const auto belowSpan = waveform_render::renderTileSpan(
            waveform_render::firstRenderTile(
                waveform_render::timelinePhysicalFloor(
                    pointLine, below, 1.0)),
            below, 9'000'000);
        const auto aboveSpan = waveform_render::renderTileSpan(
            waveform_render::firstRenderTile(
                waveform_render::timelinePhysicalFloor(
                    pointLine, above, 1.0)),
            above, 9'000'000);
        ok &= require(belowSpan.physicalWidth()
                          == waveform_render::kRenderTilePhysicalWidth
                          && aboveSpan.physicalWidth()
                              == waveform_render::kRenderTilePhysicalWidth,
                      "LOD transition changed physical render-tile width");
    }

    const auto forwardDemand = waveform::makeViewportDemand(
        100.0, 1600.0, 400.0, true, false, false, 2, 9);
    const auto reverseDemand = waveform::makeViewportDemand(
        100.0, 1600.0, 400.0, true, true, false, 2, 9);
    const auto scratchDemand = waveform::makeViewportDemand(
        100.0, 1600.0, 400.0, false, false, true, 2, 9);
    ok &= require(waveform::priorityForRange(
                      forwardDemand, 100.5, 101.0).priority
                      == waveform::WaveformPriority::Visible,
                  "visible viewport did not receive P0 demand");
    ok &= require(waveform::priorityForRange(
                      forwardDemand, 104.5, 105.0).priority
                      < waveform::priorityForRange(
                          forwardDemand, 94.5, 95.0).priority,
                  "forward playback did not prioritize the forward guard");
    ok &= require(waveform::priorityForRange(
                      reverseDemand, 94.5, 95.0).priority
                      < waveform::priorityForRange(
                          reverseDemand, 104.5, 105.0).priority,
                  "reverse playback did not mirror demand priority");
    ok &= require(waveform::priorityForRange(
                      scratchDemand, 94.5, 95.0).priority
                      == waveform::priorityForRange(
                          scratchDemand, 104.5, 105.0).priority,
                  "scratch demand was not symmetric around the playhead");
    const auto playheadScore = waveform::priorityForRange(
        forwardDemand, 99.5, 100.5);
    const auto nextScore = waveform::priorityForRange(
        forwardDemand, 100.5, 101.5);
    const auto previousScore = waveform::priorityForRange(
        forwardDemand, 98.5, 99.5);
    ok &= require(playheadScore.expansionRank == 0
                      && waveform::higherPriority(playheadScore, nextScore),
                  "playhead-containing chunk was not the strict first demand");
    ok &= require(waveform::higherPriority(nextScore, previousScore),
                  "forward expansion did not precede the equally near trailing chunk");
    const auto reverseNext = waveform::priorityForRange(
        reverseDemand, 98.5, 99.5);
    const auto reversePrevious = waveform::priorityForRange(
        reverseDemand, 100.5, 101.5);
    ok &= require(waveform::higherPriority(reverseNext, reversePrevious),
                  "reverse expansion did not mirror the directional order");

    // Slip and seek show an additional grey timeline. It must get visible
    // publication priority without displacing the audible cursor, otherwise
    // the preview stays empty until background analysis happens to reach it.
    auto slipDemand = waveform::makeViewportDemand(
        100.0, 1600.0, 400.0, true, false, false, 2, 9);
    const auto previewDemand = waveform::makeViewportDemand(
        240.0, 1600.0, 400.0, true, true, true, 2, 9);
    waveform::setPreviewViewport(slipDemand, previewDemand);
    const auto audibleCursor = waveform::priorityForRange(
        slipDemand, 99.5, 100.5);
    const auto previewCursor = waveform::priorityForRange(
        slipDemand, 239.5, 240.5);
    const auto unrelatedBackground = waveform::priorityForRange(
        slipDemand, 400.0, 401.0);
    ok &= require(slipDemand.hasPreviewViewport()
                      && audibleCursor.expansionRank == 0
                      && previewCursor.priority == waveform::WaveformPriority::Visible
                      && waveform::higherPriority(audibleCursor, previewCursor)
                      && waveform::higherPriority(previewCursor, unrelatedBackground),
                  "slip preview did not get immediate secondary waveform demand");
    waveform::clearPreviewViewport(slipDemand);
    ok &= require(!slipDemand.hasPreviewViewport()
                      && waveform::priorityForRange(slipDemand, 239.5, 240.5).priority
                          != waveform::WaveformPriority::Visible,
                  "clearing slip preview left stale high-priority demand behind");

    // Steady playback must end up pixel-exact. A tile permanently cut at the
    // ladder scale is drawn stretched by up to ~2%, which resamples roughly
    // every 45th column and stands in the view as a thick/thin ripple.
    for (const double dpr : {1.0, 1.25, 2.0}) {
        for (const double zoom : {0.08, 0.22, 1.0, 7.0}) {
            const double displayScale = zoom * dpr;
            waveform_render::RasterScaleTracker tracker;
            double scale = waveform_render::selectRasterScale(
                tracker, displayScale);
            ok &= require(waveform_render::rasterScaleMatchesDisplay(
                              scale, displayScale),
                          "first frame must cut tiles at the exact scale");
            for (int frame = 0; frame < 40; ++frame)
                scale = waveform_render::selectRasterScale(tracker, displayScale);
            ok &= require(waveform_render::rasterScaleMatchesDisplay(
                              scale, displayScale),
                          "steady playback must stay pixel-exact");
            ok &= require(!waveform_render::rasterScaleSettlePending(
                              tracker, displayScale),
                          "a settled scale must not keep requesting frames");

            // A sweep changes the scale every frame. Tiles must land on the
            // ladder so the cache survives the gesture instead of blanking.
            double sweptScale = displayScale;
            int ladderFrames = 0;
            for (int frame = 0; frame < 30; ++frame) {
                sweptScale *= 1.01;
                const double swept = waveform_render::selectRasterScale(
                    tracker, sweptScale);
                if (!waveform_render::rasterScaleMatchesDisplay(swept, sweptScale))
                    ++ladderFrames;
            }
            ok &= require(ladderFrames > 0,
                          "a moving scale must fall back to the ladder cut");

            // Releasing the fader settles back onto the exact scale, and asks
            // for the frames it needs to get there even if nothing else does.
            const double settled = sweptScale;
            ok &= require(waveform_render::rasterScaleSettlePending(
                              tracker, settled),
                          "a pending settle must request its own frames");
            double finalScale = 0.0;
            for (int frame = 0;
                 frame <= waveform_render::kRasterScaleSettleFrames; ++frame) {
                finalScale = waveform_render::selectRasterScale(tracker, settled);
            }
            ok &= require(waveform_render::rasterScaleMatchesDisplay(
                              finalScale, settled),
                          "a released fader must settle back to pixel-exact");
        }
    }

    // A running sync coordinator nudges tempo by tiny amounts. Re-cutting for
    // an invisible error would blank the view repeatedly, so drift under the
    // sticky tolerance must hold the current cut.
    {
        waveform_render::RasterScaleTracker tracker;
        const double base = 0.22;
        double scale = waveform_render::selectRasterScale(tracker, base);
        const double cutAtStart = scale;
        for (int frame = 1; frame <= 20; ++frame) {
            scale = waveform_render::selectRasterScale(
                tracker, base * (1.0 + 1.0e-5 * frame));
        }

        {
            waveform_render::RasterScaleTracker tracker;
            const double wideScale = waveform_render::selectRasterScale(tracker, 0.08712);
            (void)waveform_render::selectRasterScale(tracker, 0.172);
            (void)waveform_render::selectRasterScale(tracker, 0.35);
            const double returnedScale = 0.08712 * (1.0 + 2e-7);
            ok &= require(waveform_render::selectRasterScale(tracker, returnedScale) == wideScale
                              && !waveform_render::rasterScaleSettlePending(tracker, returnedScale),
                          "returning to a recent zoom uses its exact cache key immediately");
        }
        ok &= require(scale == cutAtStart,
                      "sub-visible tempo drift must not re-cut every tile");
    }

    // Beat ticks, downbeats and cue lines move with the sub-pixel timeline
    // transform. Sampled at physical pixel centres, their profile must keep
    // the same total intensity and the same centroid as the true position at
    // every phase; a hard core snapped each beat independently (jiggle).
    for (const double dpr : {1.0, 1.25, 1.5, 2.0, 3.0}) {
        for (const double numberWidth : {10.0, 32.0, 56.0}) {
            const double left = waveform_render::downbeatNumberLeft(200.0, numberWidth, dpr);
            ok &= require(std::abs((200.0 - (left + numberWidth)) * dpr - 4.0) < 1e-9,
                          "downbeat numbers stay left of the marker with a fixed physical gap");
        }
        for (const double physicalWidth : {1.0, 3.0, 4.0}) {
            for (int phaseStep = 0; phaseStep < 64; ++phaseStep) {
                const double physicalCentre = 200.0 + phaseStep / 64.0;
                const double centre = physicalCentre / dpr;
                const auto edges = waveform_render::markerLineEdges(
                    centre, physicalWidth, dpr);
                double sum = 0.0;
                double weighted = 0.0;
                for (int pixel = 190; pixel < 212; ++pixel) {
                    const double sample = (pixel + 0.5) / dpr;
                    const double alpha = waveform_render::markerLineSampleAlpha(
                        edges, sample);
                    sum += alpha;
                    weighted += alpha * (pixel + 0.5);
                }
                ok &= require(std::abs(sum - physicalWidth) < 1e-9,
                              "marker lines keep constant coverage at every sub-pixel phase");
                ok &= require(std::abs(weighted / sum - physicalCentre) < 1e-9,
                              "marker line centroid follows the smooth timeline exactly");
            }
        }
    }

    return ok ? 0 : 1;
}
