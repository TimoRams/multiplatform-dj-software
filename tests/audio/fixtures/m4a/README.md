# M4A decoder fixtures

Both files contain 112,137 stereo frames at 48 kHz, encoded from synthetic
24-bit PCM. The samples use time `t = frame / 48000` and the following
formulas:

```text
Left  = 0.37 * sin(2*pi*(173*t + 8*t*t)) + 0.10 * sin(2*pi*719*t)
Right = 0.23 * sin(2*pi*(307*t + 3*t*t)) - 0.08 * sin(2*pi*809*t)
```

`stereo-alac.m4a` uses Apple Lossless. `stereo-aac.m4a` uses AAC-LC and
contains a synthetic PNG as attached cover art. The smoke test checks
PCM and random seeks through the application reader, cache and Library
preview, using copies with uppercase extensions and Unicode filenames.
The AAC PCM has approximately 0.049 RMS error against the original samples
in the test window when decoded by the FFmpeg CLI. The AAC comparison allows
lossy compression error, while the ALAC comparison uses 24-bit precision.
