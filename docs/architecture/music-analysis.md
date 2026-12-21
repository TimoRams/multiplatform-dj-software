# Music analysis

BrockDJ runs rhythm and structure analysis in the existing track worker.
The Classic engine keeps its DSP beat analysis. With Hybrid Small or
Full selected, Beat This! proposes beats and downbeats, and the same
worker fits the persistent beatgrid. Hybrid then uses LinkSeg for
functional sections on that grid. Classic structure analysis remains
available when the neural backend is disabled or cannot analyze a track.

## Adaptive analysis changes

For a mixed library start with Electronic, Allround (65–190 BPM) and
Hybrid AI Small. Settings → Analyse provides independent tempo presets,
manual bounds and a Standard button. Existing saved profile ranges take
precedence. Use the wider 48–255 preset when appropriate. A narrow
preset can exclude the correct tempo. Jobs capture options at enqueue time.

The analysis worker computes the Electronic DSP hypothesis once and reuses
it for fallback. The selected Beat This! model supplies independent peaks.
A four-pass robust fit downweights displaced beats beyond 10 ms. The fitter
compares octave alternatives when the independent tempo estimate
and repeated downbeat spacing support the change. A second lattice seeded
from repeated bar intervals can recover from cumulative indexing errors
caused by extra peaks in an intro. It must cover at least 90% of both the
detected and expected beats within 45 ms. This recovery requires four-pulse
bars. Stable transient offsets can adjust the entire lattice at sub-frame
resolution. Dynamic fitting checks sustained drift across groups of local
intervals.

Developer diagnostics include the DSP and median neural BPM, subdivision,
removed peaks, phase refinement and fit information. These agreement
measures have no calibrated probability interpretation. See the
[display origin rules](phrase-counter.md) and [key analysis](electronic-analysis.md).
The phrase detector also compares recurring bar patterns at several scales.
The LinkSeg class map and reference decoder are unchanged.

Schema 20 adds an optional JSON column Tracks.key_evidence. Earlier rows
read as empty maps. The edma-regions-v1 payload stores major then minor
correlations (C through B), alternatives, margins and stable regions in
source seconds. Manual grid writes leave the key and its evidence alone.
The hybrid beat fingerprint advances to v3. No batch rewrite runs during
migration. Explicit reanalysis is appropriate for older failed imports.

For JUCE floating-point MP3 readers a partially decoded final block can
report failure after zero-filling its tail. The shared analysis reader
checks the prefix up to the final two MPEG frames. Earlier read errors
remain failures. This applies to the waveform, feature and neural readers.
The playback driver and audio callback are unchanged.

## Measurements and limitations

Local Linux x86-64, Core Ultra 5 125H, RelWithDebInfo, Qt 6.12.1,
ONNX Runtime 1.31.1 CPU, small0, one run per revision. The five-minute
120 BPM synthetic fixture had 600 beats and 150 downbeats on both
revisions. Beat F1 at 20 ms and downbeat F1 at 70 ms stayed at 1.
The initial refit reduced matched beat RMS from 0.530 ms to 0 ms on this
exact lattice. The 24 synthetic major/minor triads already passed before
the changes. No real-world accuracy improvement can be inferred.

| Synthetic benchmark | Before | Initial refit |
|---|---:|---:|
| BPM | 120.000244 | 120.000000 |
| Cold neural pass + fit, s | 19.31 | 19.23 |
| Warm neural pass + fit, s | 18.00 | 17.44 |
| Separate DSP pass, s | 11.46 | 11.84 |
| Whole benchmark, s | 49.02 | 48.93 |
| Peak RSS, KiB | 836108 | 838904 |

The benchmark runs DSP once and the neural path twice. These are elapsed
measurements subject to machine load. For a separate local 208 s MP3
regression the original neural read aborted and the DSP fallback returned
213.74 BPM. After tail handling and bar recovery Small returned 87.0003
BPM in 19.97 s and Full returned 86.9964 BPM in 27.06 s. Process peak
RSS was 837604 and 956812 KiB respectively. Both produced 512 preview
bins. This file has no independent ground truth and is excluded from
accuracy metrics. No audio or predictions for that file are distributed.

Run the following on an isolated test profile. The optional smoke input is
copied into a temporary directory. Use a metrical file expected to produce
a Small grid. The scoring tool also accepts a single GiantSteps annotation
with --giantsteps key or --giantsteps tempo.

    BrockDJ --beat-this-benchmark --synthetic
    BrockDJ --structure-analysis "$audio" --check-overview > result.json
    BROCKDJ_TEST_ANALYSIS_AUDIO="$audio" BrockDJ --ci-runtime-smoke-test
    python3 scripts/analysis/score-structure.py reference.json result.json

This revision adds no model weights or runtime dependencies. [Key-CNN](https://github.com/hendriks73/key-cnn)
remains a candidate pending ONNX and accuracy validation. [InceptionKeyNet](https://github.com/stefan-baumann/inceptionkeynet)
has no verified artifact approval here. [S-KEY](https://github.com/deezer/skey)
has research-only weight restrictions. No neural key model was bundled.
Variable meter, stem-conditioned keys, calibrated confidence, a native
Raveform frontend, loudness, chords, automatic cue suggestions and similarity
search remain open. No cross-platform or live audio stress results are implied.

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

## Local regression run

All 78 registered CTest cases passed in groups on Linux. The runtime
smoke test included a temporary copy of the MP3 and checked the stored
Small fingerprint, current library status and nonempty render-cache
overview. The graphics test required a display. The separate real-model
test required BROCKDJ_STEM_MODEL pointing at the HTDemucs weights with
the checksum from scripts/ci/fetch-stem-model.sh. Both passed on rerun.
The QML tests use a mock settings object. The Qt download method was
also exercised separately with a temporary output file and the real Full
artifact. This does not establish a successful download through every
packaged application's UI.

## Cached stem evidence and Prepare

Select **Electronic** and either hybrid model. Reanalyze a local track
with a complete stem cache. In Prepare, select the key beside the BPM
control. The map shows the library key, the estimated global key and
alternative in note notation, the regional timeline and source time
intervals. A highlighted row follows the playhead. Uncolored gaps mean
there was insufficient sustained evidence. Existing global keys and
metadata remain readable. A loaded deck with a pending library update
needs reloading to hydrate its new key data.

The LinkSeg-enabled analysis worker reads the vocal envelope and harmonic
evidence in one pass. StemSeparationService streams the existing planar
PCM through an optional observer during cache checksum verification.
Results are provisional until track identity, sample rate, length, cache
version, size and checksum checks pass. An already complete live stem
buffer can supply the same planes. Partial live coverage can still inform
vocal activity in ready ranges. It cannot provide harmonic evidence. This
path never starts separation or saves PCM in the library.

Stored planes are Vocals, Bass, Drums, Melody, each left then right.
StemHarmony skips drums and samples a 4096-point Hann window twice per
second per remaining channel at the source sample rate (16–192 kHz).
It keeps four-second summaries using the existing 36-bin profiles.
Independent channel magnitudes preserve antiphase material. Melody must
agree with vocals on key or bass on root. Parts below one percent of
the strongest part's window energy cannot be the supporting vote.
The full mix remains authoritative for the global key. A regional runner-up
can replace a single weaker disputed window only when supported by stems
and two matching original windows on each side. The pooled region must
still agree. The rules are conservative heuristics, with no calibrated
accuracy claim. The edma-regions-v2-stems diagnostics retain the individual
votes, source and repair count within schema 20. No migration is needed.

Within a LinkSeg section, a sustained change between instrumental and
continuous vocal activity can mark a phrase on a supported downbeat.
Two bars on each side must fit within the section. The adjacent sung beat
must have sufficient observed and active coverage. Existing close DSP
boundaries take precedence. The section label and timestamps stay intact.
The diagnostics record accepted entries and exits in vocalPhraseChanges.
This reuses the saved phraseStarts field and the existing display counter.

For a matched comparison, run the following twice with the same audio and
already completed stem cache, once per revision.

    BrockDJ --structure-analysis "$audio" --stem-cache "$cache" --vocal-timeline --check-overview

For the local 208 s regression track, the Small analysis took 20.72 s
before and 20.96 s after the stem extension, with peak process RSS 837480
and 837024 KiB. 14 of 52 windows had corroborating stem votes. No
regional change was warranted. The nine regions, global key, 87.0003 BPM
grid, downbeats, section phrases and overview size remained stable. These
are single-run observations. Synthetic tests exercise a corrected conflict,
unchanged real modulation, suppressed leakage, arbitrary chunk splits,
vocal chops, off-grid boundaries and a sustained vocal entrance.

For time-local evaluation, add an optional `keyRegions` array to an
independent reference JSON, for example
`{"keyRegions":[{"start":0,"end":16,"key":"C major"},{"start":16,"end":32,"key":"G"},{"start":32,"end":36,"key":"N"}]}`.
Use non-overlapping intervals in source seconds. Omit unannotated ranges.
Use N for an explicitly annotated absence of tonality.

    python3 scripts/analysis/score-structure.py reference.json before.json after.json
    python3 tests/analysis/test_score_structure.py

Known-key coverage, exact accuracy and weighted key agreement use the
duration of all annotated tonal intervals as denominator. Missing predictions
on those intervals earn no credit. Unknown accuracy measures abstention
on N intervals. Direct modulation scores compare adjacent key changes
at one and four seconds of tolerance. The local regression track has no
independent key annotations and is excluded from accuracy claims.
