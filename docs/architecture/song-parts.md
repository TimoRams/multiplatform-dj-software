# Song parts

For Hybrid analysis, [Music Analysis 2.0](music-analysis.md) describes the
LinkSeg section model and the separate content-derived phrase markers.
The following describes the existing Classic DSP classification.

`analysis/SongParts.h` labels the phrase segments from `SongStructure.h` as
Intro, Verse, Build, Drop, Breakdown, Outro or Silence using relative energy,
position and the energy trend between neighbouring phrases. The labels are
produced by `PhraseAnalyzer`, stored with the track and shown as a clickable
strip below the overview waveform (click = jump to the part).

Locally cached phrase maps from older analyzer versions are refreshed when
the track is loaded; imported rekordbox phrases are unchanged. Automix uses
the same labels to pick mix-in (Intro) and mix-out (Outro/Breakdown) points.
Library reanalysis refreshes the phrase display in loaded decks as soon as
the result is saved. Reloading the track applies its newly stored key and
beatgrid without changing either mid-playback.

With a beatgrid, the analyzer measures broadband and bass energy per bar.
A change that persists across the two bars on either side of a downbeat can
replace nearby four-bar boundaries before song parts are classified. This
also uses the actual downbeat positions on variable-tempo grids. The
Electronic profile measures broadband RMS across channels during its existing
audio pass. Without enough grid markers the analyzer uses time-based blocks.
Short sections with strong energy changes are kept. Material without audible contrast can receive a neutral
Section label. The classifier estimates musical roles from energy and cannot reliably
distinguish verse from chorus. A sustained change in the balance of mids and
highs can keep a boundary even when bass and loudness stay the same. Long,
uncertain spans are labelled Section rather than given a specific role, and
uniform material is not artificially split.

Both analysis profiles also sample pitch classes from their existing spectra.
Comparing four bars on either side of a downbeat can distinguish changes in
the harmonic material without treating each chord in a repeating progression
as a new phrase. Inferred boundaries do not imply a verse or chorus label.
When the pitch classes alone are similar, the analyzer also checks whether
the order of the bar profiles changes between two repeating four-bar patterns.
A simple rotation of the same pattern is not a new section. The comparison
uses the actual beatgrid timestamps, including on variable-tempo tracks.

Debug builds compile `TimeStretchProcessor.cpp` with `-O2`, otherwise the
unoptimised stretcher misses the realtime deadline and keylock falls back.
