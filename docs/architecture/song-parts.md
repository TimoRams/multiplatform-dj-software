# Song parts

`analysis/SongParts.h` labels the phrase segments from `SongStructure.h` as
Intro, Verse, Build, Drop, Breakdown, Outro or Silence using relative energy,
position and the energy trend between neighbouring phrases. The labels are
produced by `PhraseAnalyzer`, stored with the track and shown as a clickable
strip below the overview waveform (click = jump to the part).

Legacy segments in the database without a part label are upgraded on load, so
re-analysis is not required. Automix uses the same labels to pick mix-in
(Intro) and mix-out (Outro/Breakdown) points.

With a beatgrid, the analyzer measures broadband and bass energy per bar.
A change that persists across the two bars on either side of a downbeat can
replace nearby four-bar boundaries before song parts are classified. This
also uses the actual downbeat positions on variable-tempo grids. The
Electronic profile measures broadband RMS across channels during its existing
audio pass. Without enough grid markers the analyzer uses time-based blocks.
Short sections with strong energy changes are kept. Material without audible contrast can receive a neutral
Section label. The classifier estimates structure from energy and cannot
reliably distinguish musical roles such as verse and chorus.

Debug builds compile `TimeStretchProcessor.cpp` with `-O2`, otherwise the
unoptimised stretcher misses the realtime deadline and keylock falls back.
