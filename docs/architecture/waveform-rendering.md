# Waveform rendering

The waveform analyzer publishes neutral peak geometry and full-scale RMS measurements. The renderer selects a presentation from those measurements. Track analysis and the three waveform style identifiers remain independent.

## Measurements

The previous preview treated the mean absolute value as bass and sample differences as treble. Its mono downmix could also cancel opposite-polarity stereo. Preview, priority analysis and the sequential pass now use the same per-channel filter bank. The strongest channel contributes to each band's instantaneous measurement, so panned signals remain visible.

The bank uses two-pole Butterworth low- and high-pass sections at 180 Hz and 3 kHz. Midrange uses the lower high-pass followed by the upper low-pass. The crossovers are clamped below Nyquist. Transitions overlap around each cutoff, and the band outputs are amplitude measurements rather than a reconstruction of the original audio. Filters are causal, so a frequency envelope can exhibit attack settling and a short decay. Unfiltered PCM supplies the peak geometry and its timing.

Preview bins take a bounded, centered sample window and prime the filters on preceding audio. This retains the one-window-per-bin seek budget. Sparse sampling of long files can miss a transient outside those windows. The progressive and sequential publication paths supply the detailed waveform as the rest of the track is decoded. Desktop columns combine RMS in power units, while packed controller columns retain their existing peak-weighted aggregation and color encoder.

## Presentation

- **RGB** maps the measured band balance along saturated warm, green and cool anchors, with a separate blend for simultaneous lows and highs. The original signed peaks determine the translucent body. The RGB body uses fixed translucency and coverage from the measured peak geometry.
- **Three-Band** draws blue lows, amber mids and cool-white highs on a common scale. Each band has its own measured radius. In a rectified overview all three start at the same baseline. The same logarithmic compression applies to every band in overview mode.
- **EQ Color** emphasizes the dominant band with a simpler warm, gold and cool palette, using a single peak body. This describes the source track's spectrum. Deck EQ would require an independent, explicitly approximate gain overlay to avoid changing analysis or re-rasterizing on every control movement.

Overview and scrolling share spectral mapping. The one-sided RGB overview is driven primarily by RMS with a small peak contribution for attacks. At detailed zoom, RGB scrolling can draw a one-physical-pixel trace from the signed midpoints of high-resolution peak bins. Other zoom levels and tracks without the fine data use the canonical peak envelope. Normal detail tiles composite source-over an opaque base so they can replace the coarse overview. Stem shader sources retain premultiplied transparency. The shader adds the background and scales audible geometry using the existing stem energy model. The mixer signal, transport interpolation, worker queues, tile gutters and scene graph remain on their existing paths.

The design references cover separate arrangement and detail views, frequency-readable color choices, and distinct timeline annotations. [djay waveform guide](https://help.algoriddim.com/user-manual/djay-pro-mac/mixing/waveforms), [Traktor manual](https://docs.native-instruments.com/ni-tech-manuals/traktor-pro-manual/en/basic-usage-tutorials), [rekordbox manual](https://cdn.rekordbox.com/files/20221004201925/rekordbox6.6.5_manual_EN.pdf#page=73), [Engine DJ waveform modes](https://support.enginedj.com/support/solutions/articles/69000878658-engine-dj-5-0-release-notes).

Visual style revision 6 separates the direct RGB rendering from previous render keys. The earlier redesign advanced the spectral and overview section revisions and the persisted waveform line sidecar revision because their measurements changed. The RGB palette update reuses those measurements.

## Comparison and validation

The developer Component Gallery has a waveform comparison section. Load a track in Deck A to render all three styles together with a shared scrolling zoom and a centered/rectified overview toggle. The comparison uses the deck's real progressive data and stem state.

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
