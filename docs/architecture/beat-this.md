# Beat This! in BrockDJ

Beat This! supplies beat and downbeat evidence to the Track Analysis job. BrockDJ publishes a validated grid through the same TrackData and library database used by Classic DSP. Phrase analysis consumes that grid with its existing audio features. Beat This! itself does not classify drops, verses, or other song parts.

## Models and operation

- **Hybrid AI – Small** is the default when the bundled model is available. It works offline. The application ships the 10,555,642-byte `small0` export. An explicit Classic or Full selection is retained; builds without the model default to Classic DSP.
- **Hybrid AI – Full** uses the 83,162,700-byte `final0` export. Install or remove the model in **Settings → Track Analysis**. Downloads are explicit, cancellable, size-checked, SHA-256 verified and atomically installed. Choosing an absent Full model prompts for a download. The previous engine
  stays selected until successful installation. A successful download activates
  Full. Removing Full selects Small if available. Both models run with the CPU execution provider.
- On deck load, an automatic local grid from another engine is upgraded in the background when Hybrid is selected. Phrases are recomputed on the resulting grid; valid key and waveform data are reused. The track context menu names the selected engine and offers a one-track Small override when a different engine is selected. Edited, locked and imported grids stay protected, including against results already in flight.
- The Library shows the current step, the model and inference window, and the final beatgrid outcome. A failed model attempt displays its reason and the resulting Classic fallback or retained grid. The completion message appears after the database acknowledges the write.
- When inference or grid validation fails, the worker retains a previously analyzed grid or runs Classic DSP. The stored fingerprint keeps the actual origin and the attempted Hybrid configuration separately, so deck loads do not keep retrying the same fallback. Explicit reanalysis can retry. The first neural grid appears during playback as soon as it is ready. Replacing an existing grid during playback, or publishing one during a scratch, waits for idle transport. The phrase strip can show new boundaries in the meantime.
- The development-only environment overrides `BROCKDJ_BEAT_THIS_SMALL_PATH` and `BROCKDJ_BEAT_THIS_FULL_PATH` point to local copies of the pinned ONNX models. All copies pass the same checksum verification. The **Neural Beat Analysis** developer panel shows the last attempt and can copy its JSON report.

## Frontend, predictions and grid fitting

The frontend averages decoded channels and works in bounded PCM blocks with full FIR support across read boundaries. It uses a portable, centered windowed-sinc resampler. Upstream uses SoXR, so cross-rate numerical equality depends on the resampler. At 22,050 Hz the native frontend uses the same periodic Hann window, centered reflection padding, FFT normalization, magnitude spectrum, 128 unnormalized Slaney bands and `ln(1 + 1000 × magnitude)` compression. Short inputs use repeated reflect padding.

Each prediction window is at most 1500 frames. The scheduler pads the input borders with six zero frames where required, shifts the final window back, trims the edge logits and preserves the earlier prediction in overlaps. The minimal decoder uses the upstream seven-frame peak neighborhood, positive-logit threshold, adjacent-peak averaging and nearest-beat association for downbeats.

The fitter uses an iteratively reweighted pulse lattice for stable tempi and keeps the model's source-timeline markers and local tempo nodes for consistently changing tempi. Onset evidence contributes to grid confidence. Neural downbeats set bar phase after repeated agreement with the existing four-beat representation. When model downbeats disagree, the existing DSP accent detector can establish the phase. The fit publishes no downbeat flags when both signals are weak. Fit confidence describes agreement with observations and DSP evidence.

The beat fingerprint records the selected analysis profile, BPM range, actual model identity and pipeline version. Model changes leave waveform, key, artwork and stem caches alone. The beat fingerprint is independent of the key fingerprint. Raw neural logits are transient.

## Runtime and CPU budget

The two Beat This! sessions and HTDemucs use one telemetry-disabled ONNX Runtime environment. Beat This! runs with one intra-op thread, no spinning and a single in-flight inference window across jobs. A waiting Stem Separation window takes precedence over the next Beat This! window. HTDemucs retains its existing scoped CPU thread budget and optional acceleration configuration. The analysis job yields to playback pressure at PCM block and window boundaries. ONNX releases oversized attention buffers at the end of each window. No new work runs in the audio callback. On Linux, if the OS denies JUCE’s explicit thread scheduling attributes, the analysis worker inherits the process scheduler and lowers its priority inside the worker.

## Provenance and reproduction

The release artifacts are the published FP32 ONNX opset 17 conversion of Beat This! 1.1.0. BrockDJ verifies both files using the hashes in [manifest.json](../../assets/models/beat_this/manifest.json). The MIT notice ships with the model. The authors report that the training data includes copyrighted recordings and tracks under restrictive Creative Commons terms. [Upstream source and weights](https://github.com/CPJKU/beat_this/tree/ad7974846029835307ba19a3d5cefbf40b243041) · [Pinned ONNX conversion](https://huggingface.co/nilsbc/beat-this-onnx/tree/0d66b58ee1b3b42ec5e82334949626295f3ed82b)

`scripts/analysis/export-beat-this.py` reproduces the model contract from a local official checkpoint. It checks the original checkpoint hash, pinned development tools and logit parity under ONNX Runtime 1.23.2. It reports the newly generated artifact's own SHA-256. Updating a release input requires updating the model manifest and the pinned checksum after verification.

## Verification tools

```bash
./build/bin/BrockDJ --beat-this-smoke
./build/bin/BrockDJ --beat-this-smoke --reference-mel /path/to/logmel.onnx
./build/bin/BrockDJ --beat-this-benchmark --synthetic
./build/bin/BrockDJ --beat-this-benchmark /path/to/track.wav --annotations annotated.json
./build/bin/BrockDJ --beat-this-benchmark /path/to/track.wav --annotations annotated.json --full
```

Use the `logmel.onnx` from the pinned conversion revision with SHA-256
`f5afa499f5a42b05ea89a214561170cd4b76f92d67d3227f7c9833e8d79bbb43`.
The smoke test checks native features against the export at 22,050 Hz, tests block consistency at five source rates, and runs repeated CPU inference. The benchmark compares the Electronic Classic grid with raw neural predictions and the fitted grid. Annotation JSON accepts sorted `beats` and `downbeats` arrays in source seconds and an optional `bpm`. It reports beat F1 at 70 ms and 20 ms, downbeat F1 at 70 ms, matched RMS timing error and longest consecutive alignment. Realtime factor is processing seconds divided by source audio seconds. No version of BrockDJ needs Python to run these tools or analyze tracks.

To compare against upstream, generate a reference for the same audio and checkpoint with
`scripts/analysis/reference-beat-this.py track.wav small0.ckpt reference.json`. Pass
`--upstream-reference reference.json` to the benchmark together with the ground-truth
annotations. The reference tool can also generate a development NPZ with LogMel features
and logits. `--export-beat-analysis diagnostic.json` saves native logits, candidate
timestamps, fitted timestamps and timings from the benchmark. These diagnostic exports
contain no source PCM.

## Local validation

On Linux x86-64 with an Intel Core Ultra 5 125H, ONNX Runtime 1.31.1 and one
inference thread, the native frontend agreed with the pinned 22,050 Hz
reference over 32,640 mel values. The maximum absolute error was
`0.000160234`, with RMS error `0.000014952`. The 44.1, 48, 88.2 and 96 kHz
cases verified block consistency with the native resampler.

The final Linux x86-64 AppImage passed its application smoke test and
loaded the bundled Small model from the extracted AppImage resource path.
Small and Full executed on the shipping Linux runtime. Both artifacts also
executed at 62 and 1500 frames on Linux with ONNX Runtime 1.23.2 from the
package used for Intel macOS. This was a model/runtime test. Intel macOS
packaging and startup still need their own CI run.

The initial AppImage validation passed 71 of 72 regression tests, including
the real HTDemucs CPU and OpenGL stem waveform tests. The analysis worker
scheduler fallback subsequently fixed the `analysis_lifetime` MP0
overview/detail publication failure. The Library smoke test now reanalyzes
an already-analyzed track and verifies the Small model stage, the write
acknowledgment and the stored model fingerprint.
The feature-toggle combinations configured successfully, with targeted
compilation of their changed entry points. Full native builds were tested
with both features enabled.

A five-minute generated stereo rhythm at 48 kHz and 120 BPM provided known
beat and downbeat timestamps. This benchmark measured the neural stage
including the native frontend, ONNX and grid fitting. The shared Electronic
feature pass took 10.7–12.2 s in those runs.

| Path | Cold neural stage | Warm neural stage | Beat F1 at 20 ms | Downbeat F1 at 70 ms | Matched beat RMS |
| --- | ---: | ---: | ---: | ---: | ---: |
| Classic Electronic | 10.8–12.2 s including DSP features | — | 1.000 | 1.000 | 16.0 ms |
| Hybrid Small | 35.3 s | 39.3 s | 1.000 | 1.000 | 0.53 ms |
| Hybrid Full | 63.6 s | 55.6 s | 0.999 | 0.997 | 0.00 ms |

Peak process RSS was approximately 782 MiB for Small and 893 MiB for Full.
The figures include the Classic baseline in each process. Both models gave
approximately 120 BPM. The synthetic timing measurements do not establish
generalization across music genres. Representative annotated music, SoXR
numerical comparison at other rates, mixed playback/analysis load with
physical audio devices, and running the Python export/reference helpers in
the pinned development environment remain validation work.
