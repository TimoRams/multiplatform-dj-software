# Stems

With the optional model installed, BrockDJ separates a loaded track into
**VOCALS, MELODY, BASS and DRUMS** in the background. On the deck's **STEMS**
pad page, blue pads 1-4 mute/unmute the four stems. Orange pads 5-8 toggle
vocal echo, instrumental echo, instrumental brake and drums echo. A second
press restores dry playback. Instrumental means melody, bass and drums;
overlapping instrumental/drums effects replace each other. An FLX10's physical pad banks use
the same actions while the STEMS page is selected in the UI. A physical
pad-mode button switches back to its normal mode.

Separation runs locally in the background. Until the playhead's data is
available, the renderer applies the lowest effective stem gain to the
original mix. Unity gains therefore pass the original signal, and a mute,
solo or stem FX can briefly silence the deck. The pad page shows `WAIT`
and indicates reduced output when a selection is active. The selected mix
fades in when the section becomes available. On failure, the pad page
offers retry and lets the DJ explicitly reset the mix.

## Setup

The build uses SHA-256-pinned Microsoft ONNX Runtime packages. CMake stages
version 1.31.1 for Linux x64/ARM64, Apple Silicon and Windows x64/ARM64, and
version 1.23.2 for Intel macOS under `<build>/onnxruntime`. CPU inference is
available on every target. The macOS libraries also include CoreML and require
macOS 14.0 on Apple Silicon or 13.4 on Intel. BrockDJ disables ONNX Runtime
telemetry before initialization.

`BROCKDJ_ENABLE_STEMS=OFF` omits the runtime and separation entirely.
`BROCKDJ_REQUIRE_STEMS=ON` rejects builds without stems support.

In **Settings → Stems**, choose HTDemucs v4 (166 MB), HTDemucs v4 FT (4
specialists, 662 MB) or HTDemucs v4 FT (legacy, 811 MB), and click **Install
model**. Every file uses a pinned revision and SHA-256 check and is installed
atomically under `AppLocalDataLocation/models/`. The specialist option takes
drums, bass, melody and vocals from the corresponding four ONNX sessions. Each
FT option has its own cache directory. Model switches retire the previous
sessions on a worker.
`BROCKDJ_STEM_MODEL=/path/model.onnx` overrides the selector with a local model
for development. See `NOTICE` for MIT licence attribution.

The **Separate stems automatically when a track is loaded** setting is on by
default. Enabling it, or installing the model, also starts separation for
tracks already loaded. With auto separation off, using a stem pad starts a job.

## Loading prepared tracks

Live decks read and checksum-verify prepared stems on a dedicated cache worker.
Model startup and an in-flight separation window on another deck do not block
cache hits. The same gain-based fallback applies while the file is read and
verified.
A cache miss returns the job to the inference worker. Live deck requests retain
priority over library preanalysis, including while their cache probe is pending.
Analysis reuses its decode and resampling buffers between windows to reduce
allocation work; inference itself still depends on the model and hardware.

Live separation and library preanalysis use the same model, overlapping windows
and stored audio format. Preanalysis avoids the original-mix fallback because
all sections are already prepared. Melody uses the model's `Other` output,
rather than the residual obtained by subtracting the other stems from the mix.
This avoids assigning unmodelled vocal energy to melody. Separation errors in
the actual model outputs can still remain audible.

## Library preanalysis

Use **Stems Preanalysis** beside the ordinary analysis button to prepare the
current library, playlist, collection, USB view or folder. In narrow layouts
the button reads **Stems**. The track context menu prepares an individual
track. The button and a green line at the bottom of the top header show the
overall queue progress, including the current track. Clicking the running
button stops the queue without cancelling deck jobs.

Paths are deduplicated, and up to 4096 tracks can be queued. Already prepared
tracks are loaded and checksum-verified by the worker, without rerunning the
model; damaged caches are rebuilt. Decode, model and disk errors are reported,
counted as failed attempts, and do not prevent later tracks from being tried.
Live decks take priority between inference windows, so preanalysis can wait
while decks are separating. If a deck completes the same track in the
meantime, the waiting preanalysis reuses its cache instead of repeating the
remaining model windows.

A green **S** beside a track means a matching cache file exists. Badges are
derived from the cache inventory, not a permanent database flag; pruning,
clearing or deleting files removes them. The inventory checks headers and
file sizes; full payload integrity is checked when loading. Changing the
source file invalidates its cache key. A preanalysis job only succeeds when
its completed cache has been written and retained within the disk budget.

## Optional GPU acceleration

**Settings -> Stems -> Experimental GPU acceleration** is off by default.
Changes apply in the background at a model-window boundary; restarting BrockDJ is not required. The settings page reports the
backend actually selected after model loading and any CPU-fallback reason.
GPU initialization, model compilation or inference failures fall back to CPU;
missing acceleration never disables ordinary CPU stems.

Intel GPU compute uses a low-priority OpenCL queue and low queue throttle,
with compilation limited to two threads, to reduce contention with waveform
rendering and CPU driver polling. These are scheduling hints, not a guarantee
of smooth rendering on every driver. They can increase inference latency.
See the [OpenVINO GPU properties and performance checklist](https://docs.openvino.ai/2026/openvino-workflow/running-inference/inference-devices-and-modes/gpu-device.html).

Intel GPU compilation is cached under `CacheLocation/stems-inference/openvino/`
using OpenVINO's device/model-aware compiled cache. This is separate from the
per-track audio cache. The first preparation can be substantially slower than
later starts. Deleting the compiled cache is safe; OpenVINO rebuilds it.

- **Intel GPU, Linux/Windows x64:** requires ONNX Runtime 1.23+ and the Intel
  OpenCL GPU compute driver. Install the optional OpenVINO execution-provider
  plugin with Python 3.9+ using `python3 scripts/fetch-stems-openvino.py` (Windows:
  `python scripts/fetch-stems-openvino.py`). This installs the SHA-256-pinned
  1.8.1 plugin, OpenVINO/TBB libraries and license notices in the per-user
  `AppLocalDataLocation/stems-providers/openvino/`, without pip or changes to
  the CPU runtime. `--destination` overrides the installer path;
  `BROCKDJ_STEM_EP_LIBRARY` selects an alternative plugin library. Existing
  provider installations are not overwritten. Linux requires glibc 2.28+.
- **macOS:** uses CoreML with CPU/GPU compute units if the installed ONNX
  Runtime exposes that provider. CoreML support is not assumed on older Intel
  runtime builds. Native macOS inference has not been benchmarked here.
- **AMD/NVIDIA and Windows DirectML:** not implemented by this optional
  backend. The CPU path continues to work.

Unsupported operations may remain on CPU, and CPU/GPU transfers or initial
model compilation can outweigh GPU gains. This is an experimental opt-in,
not a guaranteed speedup or a fully GPU-resident model. The optional OpenVINO
package is not bundled in release artifacts; CPU stems remain self-contained
after installing the model.

The development Core Ultra 5 125H laptop exposed no Intel GPU compute device
to OpenVINO, despite having a render device. CPU fallback with the real model
was verified, but an iGPU speedup could not be measured without the compute
driver. An OpenVINO **CPU** probe took about 59 s to compile and 4.1 s per
window; it is deliberately not substituted for the normal CPU backend.
Increasing the CPU constant-folding limit to 16 MiB reduced a window from
about 4.8 to 3.9 s but raised peak RSS from about 2.5 to 5.9 GiB; this
configuration was rejected to preserve laptop stability.

## Design and performance

- One background worker shares one ONNX Runtime session across the decks
  and the preanalysis queue
  and prioritizes the playhead and playing decks. Distant unfinished windows
  behind the playhead do not block urgent work on another deck; a preceding
  window needed for the current overlap remains urgent. Inference threads are
  capped at four and run at reduced priority where supported. Runtime memory
  arenas and oversized graph constant folding are disabled or bounded to avoid
  retaining multi-gigabyte intermediate tensors.
- Tracks are processed in overlapping 7.8-second windows. Readiness is tracked
  in 4096-sample blocks. The edges of prepared ranges fade to the common-gain
  fallback. Newly available audio and gain changes fade over about 15 ms.
- All four model stems are stored as stereo int16, including `Other` as melody.
  Solo plays the selected model output; muted selections exclude the residual
  between the mix and summed model outputs. Equal gains retain the scaled
  original mix, so unity remains bit exact. Gain changes fade this residual
  with the lowest stem gain instead of assigning it to melody.
  At 48 kHz, the separated data alone uses about 44 MiB per track minute, per
  deck; the inference model and audio page cache require additional memory.
- The normal playback reader, keylock read-ahead and scratch resampler all use
  the stem mix. Scratch windows are refreshed and crossfaded on gain/readiness
  changes; no model inference, file I/O or blocking mutex runs in the callback.
- Completed tracks are cached in `CacheLocation/stems/*.bstem` and
  least-recently-used entries are pruned above 8 GiB. Cache loading also runs in
  the background; damaged entries are discarded and recomputed. The cache can
  be cleared in Settings.
- Loading/ejecting a track cancels its job and resets its gains. Track IDs
  prevent stale data from affecting the next track.

CPU separation can take several seconds and requires substantial RAM. On the
development Linux x86_64 machine, a 30-second real-model check took about 7 s
to load the model, another 5 s to the first separated audio and 24 s total to
separate the track after loading; peak memory was about 2.5 GiB for the test
process. Times and memory vary by runtime and hardware; slower CPUs, multiple
decks or seeking can leave the worker behind playback. This is not a claim of
latency or quality parity with Serato.

## Waveform display of muted stems

While any stem gain differs from unity, the scrolling and overview waveforms
draw the full mix in neutral grey and overlay the still-audible share in the
normal colours, so muted vocals or drums are visible at a glance.

- The separation worker accumulates a per-stem RMS envelope with one value
  per 64 samples, directly from each stored model output. Blocks of
  4096 samples are published atomically and independently of audio readiness.
  Renderers require both envelope and audio readiness for every displayed
  range. Their cache revisions include both publication epochs, and polling
  continues until both are complete. Unready ranges retain the original mix
  appearance. Pending pad edits show `WAIT` and indicate reduced output.
- The v4 cache stores and checksums all four audio stems and their envelopes.
  Library preanalysis prepares both, and cache hits publish them together.
  Earlier v2/v3 caches contain only three model outputs and cannot supply the
  actual melody. A new cache identity avoids reusing those entries; tracks
  require separation again. Old entries remain on disk until normal cache-budget
  pruning or an explicit cache clear.
- The audible share per column is `sqrt(sum(g^2 * E) / sum(E))`, treating stems
  as uncorrelated. On RHI backends (OpenGL, Vulkan, Metal and Direct3D), scrolling
  tiles contain the unchanged mix. Per-column energies are prepared even at
  unity gains, and a shader contracts the coloured waveform over a fading grey
  ghost. Gain changes update uniforms, not the tile cache, texture uploads or
  energy geometry. Missing envelope regions continue to display the mix.
- Scrolling and overview gains use a 180 ms ease-out transition. A new toggle
  retargets the current interpolated value immediately; transitions are never
  queued. Overview column energies and line aggregates are cached so animation
  does not repeatedly scan the track. The software scene-graph backend retains
  the CPU raster path and does not have the GPU path's upload-free guarantee.

## Verification

`stem_core` tests chunk scheduling, overlap, resampling, cache inventory,
preanalysis priority, cancellation, write failures and cache-budget failures
with a fake model, plus persisted envelopes, legacy cache rejection, model-output solos and rapid transition
retargeting. `stem_waveform_animation` captures actual GPU frames and checks a
partial transition, stem-specific grey shading, exact restoration after 40
rapid toggles, and unchanged texture-upload/energy-geometry counts. It requires
a window-system RHI backend and skips offscreen/software platforms; run it with
`QT_QPA_PLATFORM=xcb QSG_RHI_BACKEND=opengl` or `vulkan` on Linux.
Set `BROCKDJ_STEM_MODEL` to the verified model and run
`ctest --test-dir build -R '^stem_real_model$' --output-on-failure` for the
real inference check. Add `BROCKDJ_STEM_TEST_GPU=1` to exercise accelerator
selection and require an explicit reason for any CPU fallback. QML runtime
tests check the rendered progress fractions, start/stop actions, badges and
compact button; the app smoke test checks queue deduplication, failures,
cache reuse, corrupted payloads and external cache deletion.
`python3 tests/stems/openvino_install_tests.py` checks the optional installer,
including SHA mismatches, archive paths, notices and overwrite refusal.
Audio regression tests exercise
normal playback, reverse/loops, keylock read-ahead and scratching. The FLX10
MIDI routing is exercised without physical hardware; actual controller behavior
still requires an on-device check.

## Measuring inference performance

Build the opt-in benchmark without running the entire test suite:

```bash
cmake --build build --target BrockDJ_stem_inference_benchmark
./build/BrockDJ_stem_inference_benchmark --model /path/to/htdemucs_fp16weights.onnx --threads 4 --runs 3
```

For Intel GPU, also pass `--gpu-library /path/to/libonnxruntime_providers_openvino_plugin.so`
and `--gpu-config '{"GPU":{"NUM_STREAMS":"1","PERFORMANCE_HINT":"LATENCY","CACHE_DIR":"/tmp/brockdj-gpu-cache"}}'`.
Pass `--require-backend "OpenVINO Intel GPU"` to fail the benchmark if model
loading or an inference window falls back to CPU. For the four specialists,
repeat `--model` with the drums, bass, other and vocals file paths in that order.
Pass a single `--model /path/to/htdemucs_ft.onnx` for the legacy export.
Run twice to compare first-time preparation with cached startup. `--save-output`
writes the final four stereo stems as planar float32 in model order
(drums, bass, melody, vocals) for numerical comparisons.
The tool generates synthetic stereo audio, reports actual backend, model-load
latency, each 7.8-second window's inference time and peak RSS where available.
It does not download a model or measure audio-device/UI latency.

On a Core Ultra 5 125H, initial tests of the installed model with a synthetic
55 Hz stereo signal measured roughly 3.7–3.9 s per CPU window (four threads),
versus 1.2–1.4 s on the Intel GPU. GPU startup took about 30 s without a compiled
cache and 4.3 s when reusing it. CPU peak RSS was about 2.5 GiB; the cached GPU
run measured about 0.5 GiB process RSS (GPU allocations are not fully represented
by this counter). These are local inference measurements, not a Serato comparison
or a guarantee under live mixing load. Arena/memory-pattern and larger constant-
folding trials were not adopted: the small timing gains did not justify their
higher memory use (roughly 5–6 GiB in the tested configurations).

The persistent-cache benchmark produced identical GPU samples before/after cache
reuse for the generated test signal (maximum absolute difference 0). GPU versus
CPU relative RMS difference was about 0.36% on that signal; this does not assess
separation quality on real music. An EP-context export trial was not adopted
because it was unstable with the installed provider/model combination.

The four FT specialists processed a 7.8-second synthetic stereo window in
5.0–5.8 s on the same Intel iGPU with OpenVINO EP 1.8.1. The first preparation
took about 230 s and reloading with the compiled cache took about 29 s. The
legacy combined FT export failed GPU compilation on this configuration and
took about 23 s per window on the CPU.

Provider configuration follows the [OpenVINO plugin documentation](https://github.com/onnxruntime/onnxruntime-ep-openvino/blob/main/docs/QuickStart.md#provider-options):
cache and latency settings are supplied through `load_config` using OpenVINO
properties, rather than the ignored legacy `cache_dir` provider option.

## Stem pad effects

`StemMixState` publishes four FX toggles and beat timing through atomics.
`StemReadScope` remixes the selected stems before resampling/time stretching,
so cached playback, read-ahead and scratching share the same FX path. Echo
repeats the preceding beat with an exponential decay; the instrumental brake
reads a progressively slower, interpolated source position. Other stems keep
their normal source positions. FX start on ready audio, retain the original
mix while waiting, and never read unpublished stem samples. Toggle transitions
ramp over 15 ms. The audio callback allocates no buffers and takes no locks.
A completed tail stays muted until disengaged. Pad indicators reflect the
FX state. Effective top-row gains and waveform grey-out include FX mutes.
The audio path retains the underlying user gains so tails remain audible.
Each FX owns a subset of its stem group: manual upper-pad edits detach only
that stem, with per-stem 15 ms transitions; restoring the last affected part
clears the FX. Disengaging an FX preserves pre-existing manual mutes.
