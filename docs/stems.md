# Using stems

[← Overview](../README.md) · [Installation](installation.md)


BrockDJ splits a track into **vocals, melody, bass and drums** with the
HT-Demucs model running locally through ONNX Runtime. On the deck's **STEMS**
pad page, pads 1–4 mute a stem and pads 5–8 solo it. Muted parts fade to grey
in the waveform, so you can see what is still audible.

Separation runs in the background and starts at the playhead when a track is
loaded. Sections that are not separated yet play the normal mix. The pad tab
shows `STEMS WAIT` until the playhead is covered, then the progress in percent.
A selected solo pad also shows `WAIT` while it is pending. Track progress does
not mean that the section currently playing is ready; a mute or solo starts
automatically once that section is prepared. On a modern laptop CPU the
first separated audio is usually ready a few seconds after loading, while a
full track can take a few minutes, depending on the hardware.

For gigs, prepare tracks in advance: **Stems Preanalysis** in the library
separates the current view in the background, shows its progress in the bar
at the top and marks finished tracks with a green **S**. Results are cached on disk (up to 8 GB, oldest entries removed
first), so prepared tracks are ready immediately.

**Setting up stems:**

1. Build BrockDJ normally. ONNX Runtime is compiled from the pinned submodule
   along with the application; no separate SDK installation is needed.
2. Start BrockDJ and open **Settings → Stems → Install model**. This
   downloads and verifies the 166 MB HTDemucs model once. Progress, cancellation,
   errors and retry are available on this page. No model ships in the repository
   or application package, and separation runs locally after installation.
3. Load a track and open the **STEMS** pad page.

Stems need several GB of RAM while separating. Builds explicitly configured with `BROCKDJ_ENABLE_STEMS=OFF` run without stems.

GPU acceleration is experimental and off by default (**Settings → Stems →
Experimental GPU acceleration**, applies in the background). If it
fails, BrockDJ falls back to the CPU.

- **Intel iGPU on Linux:** install the OpenVINO plugin once with
  `python3 scripts/fetch-stems-openvino.py`.
- **macOS:** uses CoreML if the installed ONNX Runtime provides it.

Intel GPU preparation is cached after the first successful load, which reduces
later startup times. The first preparation can still take longer. GPU work runs
with low queue priority to leave room for the interface, but smoothness and
separation speed still depend on the GPU and driver.

Live separation and preanalysis use the same model. Preparing tracks avoids
temporary returns to the original mix; it does not use a higher-quality model.
Melody now uses the model's own melody output. Earlier versions reconstructed
it from the original mix, which could add vocal residuals. Old prepared stems
need to be analysed again; the application automatically uses a new cache
identity. No model download is needed. Even the corrected model outputs can
contain separation artifacts, including vocal remnants in melody.

Details are in [docs/architecture/stems.md](architecture/stems.md).
