# Beat and phrase counters

A grid can begin after silence or with a pickup. The first stored beat,
the first downbeat and sample zero can therefore differ. A BPM tag alone
cannot establish a musical position.

DjEngine::beatDisplayInfo reads the audible playhead and a shared immutable
marker snapshot. PhraseCounter.h performs a binary search with half a sample
of boundary tolerance. A seek, loop wrap, cue jump or reversal re-evaluates
the same timeline. No previous deck counter is carried forward.

Storage still uses contiguous bar numbers, with zero preceding bar one.
The old UI treated zero as the last bar of an eight-bar phrase. The waveform
also hid non-positive bars. The shared display conversion now shows
**−2, −1, 1, 2**. A pickup in stored bar zero belongs to display bar −1.
Positive imported numbers survive unchanged. The conversions never affect
Sync, cue times, loops, database values or export.

Explicit pre-roll beats are authoritative. For a grid starting with bar one
within one beat of audio start, the renderer and counter can extend the first
interval into negative transport time. These are display-only count-in marks.
Unmarked silence in the file before the first beat stays neutral.

The deck shows four beat indicators when the current section lacks phrase
annotations. With annotations, the eight blocks represent progress through
the detected span, which can have any length. Local bars reset at its
boundary, independently of global numbering. The current representation
supports four beats per bar. Estimated bar alignment does not create trusted
downbeat flags in the stored grid. A section countdown rounds remaining beats
up to whole bars. During analysis the progress display takes precedence.

Run the phrase_counter, qml_component, deck_transport and ci_runtime_smoke
tests to exercise marker boundaries, settings, USB reloads and publication.
