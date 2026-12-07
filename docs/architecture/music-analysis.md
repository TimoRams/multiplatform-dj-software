# Music Analysis 2.0

BrockDJ runs rhythm and structure analysis in the existing track worker.
The Classic engine keeps its DSP beat analysis. With Hybrid Small or
Full selected, Beat This! proposes beats and downbeats, and the same
worker fits the persistent beatgrid. Hybrid then uses LinkSeg for
functional sections on that grid. Classic structure analysis remains
available when the neural backend is disabled or cannot analyze a track.

## Rhythm

The two neural backends share BrockDJ's bounded 22,050 Hz mono reader.
It preserves the Beat This! frontend's original reflection boundary
handling and supports LinkSeg's edge padding. Each frontend retains its
own feature and timing contract. Both read from the same existing JUCE
reader. Audio decoding is currently repeated for their distinct passes.

The hybrid grid fitter repairs short, nearly integer-multiple gaps on a
dynamic grid when the two adjacent intervals on either side agree. It
interpolates within the gap and retains the original neural downbeat
votes on the reconstructed pulse indices. The stable-tempo path still
fits a constant phase and tempo to the full track. Centered terminal
inference frames outside the playable interval are excluded. Imported and locked
grids use the existing protection and revision checks. The current
persistent beat marker format still uses four positions per bar.

## Functional sections and phrases

LinkSeg classifies Silence, Verse, Chorus, Intro, Outro, Instrumental
and Bridge in that order. The reference decoder selects boundary peaks,
computes beat midpoints and combines frame-level class votes inside
each section. The native decoder keeps those times, including off-grid
boundaries. On an independent run of the pinned preprocessing and
TypeScript decoder with the 22,050 Hz mono conversion of Jamendo's
`03 - castaway`, all 17 labels matched BrockDJ's reference vote and the
largest section boundary difference was 7.1 microseconds.

The original model produced Instrumental votes inside annotated singing.
LinkSeg learns section function from the full mix. Its Instrumental
class does not directly measure the predominance or continuity of vocals.
The voting decoder also discards the alternative scores after choosing a
label. BrockDJ retains the original vote, mean raw logits and mean
softmax values and evaluates sustained stem evidence separately.

### Vocal evidence and classification

The analysis worker reads the current deck's published stem envelope when
it matches the source audio. Deck and Library analysis can also reuse the
active stem model's disk cache. Cache reads verify header, source sample
rate, length and the existing full payload checksum in bounded chunks.
Music analysis does not start stem inference automatically.

At approximately 50 ms source-timeline resolution, the analyzer measures
relative vocal and accompaniment energy against a track-relative level
floor. It discounts weaker energy that follows the accompaniment at
nearly constant gain. Coverage, the longest uninterrupted voice event
and the longest run including short syllable gaps distinguish sustained
vocals from short samples and chops. Unready ranges interrupt the runs.
The same timeline can be queried by beat, bar and section. This evidence
represents audible vocals, including singing and spoken or rapped
vocals. It does not identify a vocalist or distinguish those styles.

Sustained evidence reduces Instrumental's candidate score. A different
functional label requires sufficient direct support from the model or
support from a similar repeated section together with a plausible
original candidate. The repetition check uses class 1 of the LinkSeg
pairwise head (same function in a different section), harmonic profile,
onset strength, broadband level and low-band energy. The training code
uses the sum of same-segment and same-function relations as the link
target. The evidence and scores are heuristic and uncalibrated. A
conflict without a supported alternative produces Unknown.

Semantic function, the DSP arrangement estimate, voice state and
rhythmic and energy measurements are stored independently. A vocal
Chorus can carry the Drop arrangement estimate. An instrumental
Chorus keeps its functional label. Developer Tools can show the
persisted classification and evidence for each loaded deck.

When stem evidence is unavailable, the vocal state is Unknown and the
reference vote remains in use. For previously analyzed tracks, run
analysis again after stem preanalysis finishes. SMAD CRNN is a candidate
for an offline full-mix detector with separate singing and speech
classes. Its four-second output and published training/evaluation
conditions still need validation on DJ music and short chops. Elemusic
VoiceDetect requires an already-separated stem, so it cannot cover cache
misses. BrockDJ currently uses neither model in shipping analysis.

- [Pinned LinkSeg decoder](https://github.com/elicwhite/LinkSeg-web/blob/694d27356082712dc82a3e06dbf9c7d543c9e399/src/decode.ts)
- [LinkSeg link targets](https://github.com/morgan76/LinkSeg/blob/main/src/lightning_model.py)
- [SMAD model card](https://huggingface.co/duclvQ/smad)
- [Elemusic VoiceDetect model card](https://huggingface.co/elemusic/elemusic-voicedetect-v1)

Within an audible section, the existing DSP analyser contributes
content-supported phrase starts from sustained energy, spectral or
harmonic changes at bar boundaries. Its periodic grouping helps the
legacy classification and does not by itself produce internal phrase
markers. The two overview strips display the resulting phrase starts as
small ticks inside the coloured section. Existing jump actions remain
available on the section. A section boundary and a nearby phrase start
are shown once. The deck counter measures progress in beats between the
current detected phrase bounds when they are available.

The existing track-segment JSON stores optional `analysisSource`,
`boundaryActivation`, `phraseStarts` and `structureEvidence`. A LinkSeg boundary activation is
a raw score. Classification confidence is currently unavailable. Older
JSON remains readable, and phrase data has its own version. No waveform
or stem cache format changed. Existing imported phrases remain protected.

## Runtime and model distribution

Official builds verify and embed the pinned LinkSeg ONNX artifact. It is
available offline without model setup. The shared ONNX Runtime provides
CPU inference with a reusable one-thread LinkSeg session and bounded
frontend buffers. The packaging scripts execute CPU tests against the
final AppImage, macOS app and Windows layout. The source and weight
attribution are listed in [NOTICE](../../NOTICE) and in the embedded model
manifest. For an offline source build, provide the matching file via
`-DBROCKDJ_LINKSEG_MODEL=/path/to/linkseg_7c.onnx`. Classic-only builds
can set `-DBROCKDJ_ENABLE_LINKSEG=OFF` when LinkSeg is optional.

The network's pairwise intermediates make model size a poor indicator of
process memory. Production inference uses a maximum of 512 beat windows
and doubles the stride as needed, preserving track-wide context in a
single inference. This can lower timing resolution on long or dense
tracks. Beatgrid markers retain their full resolution. The model uses the
shared inference admission slot and releases temporary CPU allocations
after each run. Once admitted, the ONNX run holds the slot until it
finishes or is cancelled.

## Validation and evaluation

```sh
ctest --test-dir build-tests --output-on-failure -R 'linkseg_cpu|beat_this_cpu|electronic_analysis'
BrockDJ --beat-this-benchmark --synthetic
BrockDJ --structure-analysis /path/to/track.wav --classic > classic.json
BrockDJ --structure-analysis /path/to/track.wav > hybrid.json
python scripts/analysis/score-structure.py annotation.json classic.json hybrid.json
```

For vocal regression work, `--stem-cache` points the structure CLI at
an existing model-specific stem cache. The diagnostic-only
`--prepare-stems MODEL.onnx` uses the ordinary preanalysis service to
populate it, and `--vocal-timeline` includes the source-timed frames,
beats and bars. The CLI export contains derived evidence and no PCM.

```sh
BrockDJ --structure-analysis track.ogg --prepare-stems htdemucs_fp16weights.onnx \
  --stem-cache /tmp/stem-evaluation --vocal-timeline > revised.json
python scripts/analysis/score-structure.py --jamendo-vocals track.lab baseline.json revised.json
```

The scoring script accepts `beats`, `downbeats`, `bpm`, `sections`
with `start`, `end` and `label`, and `phraseStarts` for within-section
phrases. Times use absolute source seconds. Only present annotations
are scored. It reports beat and downbeat timing metrics, octave errors,
section boundary scores at 0.5 and 3 seconds, within-section phrase
scores at 0.5 and 2 seconds, and duration-weighted semantic accuracy
with per-class metrics. The native output includes the actual engine,
section provenance and elapsed time. Select `--full` with an installed
Full model to measure that variant.

Reference fixtures compare 22,050 Hz LinkSeg log-Mel values, beat time
requantization, all three ONNX model outputs and exact decoded sections.
On the development Linux x86-64 machine, the log-Mel fixture's maximum
absolute error was approximately 0.000021 dB. The Beat This! frontend
comparison against the pinned log-Mel export covered 32,640 bins
and measured a maximum absolute error of 0.0001603. Small and Full
both ran using ONNX Runtime 1.31.1 CPU. A separate single-thread
ONNX Runtime 1.20.1 tensor-only load test with CPU arena disabled took
5.18 seconds at 512 windows and used approximately 892 MiB peak process
RSS. The 1,500-window test took 51.62 seconds with approximately 4.85 GiB
peak process RSS. These are measurements of a development stress input,
with data decoding and feature preparation excluded.

On the Jamendo test track `03 - castaway`, the original decoder labelled
36.74 seconds of annotated vocals as Instrumental. Reanalysis using a
BrockDJ-generated HTDemucs v4 cache reduced this to 2.25 seconds. All
three Instrumental sections with at least 70% annotated vocals were
changed to Unknown with Continuous Vocals evidence. The two
lower-coverage sections retained Instrumental, and the section
boundaries were unchanged. On the 188–275 second excerpt of
`03 - Say me Good Bye`, the stem-aware and no-stem runs agreed on all
seven labels and boundaries. The Instrumental section in that excerpt
had zero seconds of annotated vocals. Jamendo annotates audible vocals, so these
figures measure vocal conflicts and do not validate Verse or Chorus
labels. [Jamendo Corpus for Singing Voice Detection](https://doi.org/10.5281/zenodo.2585988)

The previous and new hybrid fit both scored beat F1 1.0 at 20 ms,
downbeat F1 1.0 at 70 ms and 0.53 ms beat RMS error on the five-minute
120 BPM synthetic track. Tests for the new fitter also
remove a beat from a multi-tempo grid and verify its reconstructed time
and bar phase. These fixtures cannot establish accuracy on real music.
For musical evaluation, use licensed recordings with independently
verified annotations and separate development and test sets. Windows
ARM64 is outside the current release matrix.

## Raveform development export

`scripts/analysis/export-raveform.py` targets the pinned fold-3
Raveform checkpoint. All-In-One's reference frontend reads HTDemucs
stems in the order bass, drums, other, vocals and computes normalized
madmom spectral features at 44,100 Hz, a 441-sample hop and 81 bins per
frame. BrockDJ already has a 44,100 Hz HTDemucs v4 inference backend.
Its stored stem order and representation differ, so a future native
frontend must reorder the stems and measure PCM and spectrogram parity.
The export
accepts those spectrograms as FP32 with shape `[1, 4, frames, 81]`.
Its four outputs are raw beat, downbeat, boundary and 11-class function
logits.

The converter verifies the checkpoint and source hashes, replaces
NATTEN with standard ONNX tensor operations and requires CPU logit
parity with the original PyTorch network before writing a model
and manifest. This development tool needs PyTorch, ONNX and the
original NATTEN CPU extension. It is independent of installed BrockDJ
applications. The published embedding, labels and inference graph alone
are insufficient to validate a live backend. BrockDJ still needs parity
for the original spectrogram, stem source and order, and the native class
ordering before Raveform can contribute to analysis or be packaged.

The verified 3,787,715-byte opset 17 artifact matched the original
NATTEN-backed PyTorch model at 17, 263, 10,243 and 30,000 frames. Across
the four outputs, the maximum absolute difference was 0.00001097.
The combined Linux CPU export and comparison took about 49 seconds
and used about 2.03 GiB peak process RSS. That run exercises the network
on generated spectrogram tensors, with the audio frontend excluded.

For the development export, use Python 3.12 with CPU PyTorch 2.5.1,
NumPy 1.26.4, ONNX 1.17.0, ONNX Runtime 1.20.1, Hydra 1.3.2,
OmegaConf 2.3.0 and the CPU build of NATTEN 0.14.6. Pass the pinned
GitHub codeload archive and the unmodified checkpoint to the tool.

```sh
python scripts/analysis/export-raveform.py all-in-one.tar.gz raveform-fold3-mrkbf2f8.pth raveform.onnx --long-frames 30000
```

- [Pinned All-In-One sources](https://github.com/mir-aidj/all-in-one/tree/18e78903c0365147a2c5d4e5e57ebf88cb7d800e)
- [Pinned Raveform checkpoint](https://huggingface.co/taejunkim/allinone/tree/379e5fd010b3fdd0ee8381ff8cbcfa51d70b5c19)
- [Raveform research and annotation formats](https://mir-aidj.github.io/raveform/)
