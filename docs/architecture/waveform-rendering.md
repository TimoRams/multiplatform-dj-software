# Waveform rendering

The waveform analyzer publishes neutral peak geometry and full-scale RMS measurements. The renderer selects a presentation from those measurements. Track analysis and the three waveform style identifiers remain independent.

## Measurements

The previous preview treated the mean absolute value as bass and sample differences as treble. Its mono downmix could also cancel opposite-polarity stereo. Preview, priority analysis and the sequential pass now use the same per-channel filter bank. The strongest channel contributes to each band's instantaneous measurement, so panned signals remain visible.

The bank uses two-pole Butterworth low- and high-pass sections at 180 Hz and 3 kHz. Midrange uses the lower high-pass followed by the upper low-pass. The crossovers are clamped below Nyquist. Transitions overlap around each cutoff, and the band outputs are amplitude measurements rather than a reconstruction of the original audio. Filters are causal, so a frequency envelope can exhibit attack settling and a short decay. Unfiltered PCM supplies the peak geometry and its timing.

Preview bins take a bounded, centered sample window and prime the filters on preceding audio. This retains the one-window-per-bin seek budget. Sparse sampling of long files can miss a transient outside those windows. The progressive and sequential publication paths supply the detailed waveform as the rest of the track is decoded. Desktop columns combine RMS in power units, while packed controller columns retain their existing peak-weighted aggregation and color encoder.

## Presentation

- **RGB** uses broadband geometry and maps compressed relative band energy to spectral color. A separate violet mix handles simultaneous lows and highs. Color is interpolated between spectral centers and aggregated in power units across wider pixels.
- **Three-Band** uses independent signed filter outputs in the PCM view and measured band RMS layers at wider scales. Each layer has the same time origin. The rectified overview uses a common baseline.
- **EQ Color** uses the deck EQ settings in the tile key. Close views run the mixer filter bank on a short source window with preceding audio to settle its state. Cached views and the overview estimate amplitude and color from band energy and gain. This estimate cannot reproduce phase or exact crossover response. It excludes downstream effects.

## Detail and scrolling

Samples per physical pixel equal the source rate divided by the product of line rate and physical pixels per line. At 48 kHz, 1,200 lines per second and scale 80 on a 1× display, each sample spans two pixels. Each detail tile includes gutters for filtering. The scene graph moves cached textures at subpixel positions between tile changes. Rasterization and filtering run on workers. The software backend can consume the same images.

During regular playback, each scrolling scene advances at the signed audio rate using the screen refresh period for near-regular frames. A bounded correction keeps the display close to the latency-compensated transport position. The waveform and its markers inherit one translation. Seeks, direction changes, loop wraps and long stalls reset prediction. Scratching, search and the slip preview use their own positions directly. This adjustment is display-only and never feeds back into the audio clock. The waveform motion test injects deterministic timing variation at 60, 120 and 144 Hz.

The guarded window extends in the playback direction by up to 70 ms of travel beyond the visible edge when this exceeds the normal margin and the tile pool has room. It refreshes with a target of 45 ms remaining. Visible tiles take priority, followed by upcoming tiles. Moving the window drops obsolete requests and reprioritizes pending work. At high speed the per-frame upload allowance covers expected travel plus one tile, capped at 16 MiB by default or by `BROCKDJ_WAVEFORM_UPLOAD_BUDGET_MAX_MB`. The usual adaptive budget still applies at low speed. Pausing and reversing update the window immediately.

1. With up to 10 samples per physical pixel, available PCM supplies the whole signal. The item pins decoded pages for visible windows and requests missing data asynchronously. The interim peak view stays usable during a seek. The stroke joins signed sample positions with straight segments and computes antialiased coverage for a width of 0.85 logical pixels. The stronger of the first two channels supplies the signed amplitude at each instant. Opposite-polarity channels remain visible, though a change of dominant channel can introduce a discontinuity.
2. Between 10 and 32 samples per pixel a smooth weight blends the PCM and cached images in premultiplied space. The fine cache contains signed 8-bit minimum and maximum pairs at 9,600 Hz for tracks up to ten minutes. Larger deferred cache reads can load this section independently. Long tracks and incomplete analyses can use the 1,200 Hz geometry. Peak pairs do not encode every sample or its exact position.
3. Between 12 and 100 samples per pixel the cached trace progressively gains density shading. Overlapping signed intervals contribute to the opacity of each vertical region. This approximates the distribution of crossings from subintervals. A sparse excursion need not fill the space down to zero. The independent track overview uses aggregated RMS and peaks.

Normal detail tiles composite over the background. Stem shader sources retain premultiplied transparency. Changing zoom, EQ or color does not require decoding the entire track or repeating spectral analysis.

The design references cover separate arrangement and detail views, frequency-readable color choices, and distinct timeline annotations. [djay waveform guide](https://help.algoriddim.com/user-manual/djay-pro-mac/mixing/waveforms), [Traktor manual](https://docs.native-instruments.com/ni-tech-manuals/traktor-pro-manual/en/basic-usage-tutorials), [rekordbox manual](https://cdn.rekordbox.com/files/20221004201925/rekordbox6.6.5_manual_EN.pdf#page=73), [Engine DJ waveform modes](https://support.enginedj.com/support/solutions/articles/69000878658-engine-dj-5-0-release-notes).

Geometry revision 3 and line cache revision 7 invalidate old zero-anchored measurements. Visual style revision 8 identifies the updated tile rendering. The version 8 payload layout is unchanged. The beat grid and key versions are unchanged.

## Comparison and validation

The developer Component Gallery has a waveform comparison section. Load a track in Deck A to render all three styles together with a shared scrolling zoom and a centered/rectified overview toggle. The comparison uses the deck's real progressive data and stem state. Inspect samples per pixel, density weight, PCM tile count, backend, texture memory, uploads and worker timing here. Worker timing excludes scene presentation.

To capture the same initial segment at twelve scales in each style, run the following from the project root after building the tile test. The optional music input is interleaved stereo signed 16-bit native-endian PCM at 48 kHz. Short input loops to ten seconds.

```sh
mkdir -p build/waveform-synth build/waveform-music
BROCKDJ_SIGNAL_DIR=build/waveform-synth cmake-build-debug/BrockDJ_waveform_render_tile_tests
mpg123 -q -s libs/signalsmith-stretch/web/demo/loop.mp3 > build/waveform-loop.raw
BROCKDJ_TEST_PCM=build/waveform-loop.raw BROCKDJ_SIGNAL_DIR=build/waveform-music cmake-build-debug/BrockDJ_waveform_render_tile_tests
```

Add `BROCKDJ_BENCH_DEEP_ZOOM=1` to the music capture command to measure raster time for one second of playback at 110×, 200× and maximum zoom. Set `BROCKDJ_WAVEFORM_CACHE_MB=16` to exercise the smaller ARM cache. The test also simulates a 2560 × 384 physical pixel viewport at 60 Hz with asynchronous tile preparation and a byte budget for uploads. It counts incomplete frames after five startup frames. These timing results are diagnostic and exclude decoding, GPU execution and display presentation.

Files use `style-scale.png` with 0 for RGB, 1 for neutral EQ and 2 for Three-Band. Divide scale by 0.22 to obtain the relative deck zoom. Compare 0.528, 0.462 and 0.396 for the 2.4× to 1.8× transition. These are isolated tile captures. Measure frame pacing and overlay alignment separately in the running deck.

Set `BROCKDJ_WAVEFORM_CAPTURE` to an output directory and run `BrockDJ_waveform_visual_style_tests` to save detail tile and fallback overview PNGs for all three styles. The test uses fixed neutral input, dimensions and background. The detail PNG includes the tile's filter gutters. The overview PNG has a transparent background. This isolates styling and rasterization from decoder differences.

`BrockDJ_waveform_pipeline_benchmark` measures cold analysis and waveform readiness with generated audio by default. Set `BROCKDJ_WAVEFORM_BENCHMARK_TRACK` to a local licensed audio file for a real decoder workload, and `BROCKDJ_WAVEFORM_BENCHMARK_PLAYING_DECKS` to 2 or 4 to add simultaneous playback load. Run measurements outside a build and report the input, deck count and platform alongside the results.

### Windows ARM64 measurements

The Surface Pro X SQ1 measurements used the same generated 30-second stereo PCM fixture, simulated audio pressure and three alternating processes per baseline and redesign. Times are medians. The waveform-ready event represents the benchmark's completed waveform stage.

| Metric | Baseline | Redesign |
|---|---:|---:|
| Waveform-ready, two playback decks | 1,218 ms | 1,515 ms |
| End-to-end analysis, two playback decks | 7,327 ms | 7,019 ms |
| Waveform-ready, four playback decks | 1,199 ms | 1,231 ms |
| End-to-end analysis, four playback decks | 6,993 ms | 7,585 ms |
| Persisted waveform payload | 1,092,056 bytes | 1,092,056 bytes |
| Persisted waveform line sidecar | 186,024 bytes | 186,024 bytes |

The simulated playback cache reported zero starvation events in these runs. Waveform readiness and end-to-end analysis regress in some load configurations. The result does not measure live audio-device underruns, GPU utilization, display frame pacing, or first-preview latency.

The renderer fixture measured cold requests on the same SQ1. The numbers below are medians of nine alternating processes, including worker wakeup and cache insertion. They do not measure cached drawing or GPU frame time.

| Renderer request | Baseline | Redesign |
|---|---:|---:|
| RGB tile | 2.18 ms | 2.56 ms |
| Three-Band tile | 2.43 ms | 1.66 ms |
| EQ Color tile | 1.42 ms | 1.13 ms |
| RGB overview | 0.48 ms | 0.54 ms |
| Three-Band overview | 0.82 ms | 0.49 ms |
| EQ Color overview | 0.45 ms | 0.30 ms |
| Cache bytes for these six images | 1,181,952 | 1,181,952 |

The local captures and benchmark logs are under `build-windows-arm64/waveform-comparison`. The before-and-after contact sheet uses a fixed synthetic renderer fixture. Application captures exercise the Prepare and AIO views with generated audio. Real-track listening and visual checks, 60/120 Hz frame capture, hardware jog-display observation and Linux/macOS qualification remain separate validation work.
