# Using stems

[← Overview](../README.md) · [Installation](installation.md)


BrockDJ splits a track into **vocals, melody, bass and drums** with the
HT-Demucs model running locally through ONNX Runtime. On the deck's **STEMS**
pad page, blue pads 1–4 toggle vocals, melody, bass and drums. Orange pads
5–8 toggle Vocal Echo, Instrumental Echo, Instrumental Braker and Drums Echo.
Press an FX pad again to restore dry playback. Instrumental FX affect melody,
bass and drums together, leaving vocals playing; drums echo leaves the other
three stems playing. Overlapping instrumental/drums FX replace each other;
vocal echo can run alongside them. The brake slows and fades only the
instrumental, without stopping the deck. Echo tails fade over eight beats;
the brake stops over two beats (0.3–2 seconds). A finished tail leaves its
selected part muted until restored. FX switch off their corresponding top-row
pads and grey those parts in the waveform. Switching an upper pad back on
restores only that stem and removes it from the FX group; other affected stems
remain off. The FX pad clears automatically when its last stem is restored.
Switching the FX pad off restores the remaining parts to their previous states;
parts manually muted before the FX stay muted. FX on an entirely muted group
do nothing. Resetting stems or loading a new track clears FX.

Separation runs in the background and starts at the playhead when a track is
loaded. Sections that are not separated yet play the normal mix. The pad tab
shows `STEMS WAIT` until the playhead is covered, then the progress in percent.
While a change is pending, the pad page explicitly says **ORIGINAL MIX**;
affected pads have an amber pending state and a `WAIT` label. These are queued
selections, not a claim that the corresponding audio is already silent.
Waveforms retain the original appearance wherever audio stems are not ready,
even if their display envelope has already been analysed.
A selected FX pad also shows `WAIT` while it is pending. Track progress does
not mean that the section currently playing is ready; a mute or FX starts
automatically once that section is prepared. On a modern laptop CPU the
first separated audio is usually ready a few seconds after loading, while a
full track can take a few minutes, depending on the hardware.

For gigs, prepare tracks in advance: **Stems Preanalysis** in the library
separates the current view in the background, shows its progress in the bar
at the top and marks finished tracks with a green **S**. Results are cached on disk (up to 8 GB, oldest entries removed
first), so prepared tracks are ready immediately.

**Setting up stems:**

1. Build BrockDJ normally. CMake downloads and verifies the pinned Microsoft
   ONNX Runtime package during configuration.
2. In **Settings → Stems**, select a model and choose **Install model**.
   BrockDJ verifies each downloaded file before installation. Progress,
   cancellation and retry are available on the same page. Separation runs
   locally after installation.

   - **HTDemucs v4** (166 MB) is the default for live separation.
   - **HTDemucs v4 FT (4 specialists)** (662 MB) runs a fine-tuned network for
     each stem. Retrying installation reuses any specialists already downloaded.
   - **HTDemucs v4 FT (legacy)** (811 MB) keeps the original combined export and
     its previously prepared stems available.

   FT takes longer and uses more memory. Each option keeps its own 8 GB stem
   cache. Switching models cancels the previous preanalysis queue and resets
   the decks' stem controls without interrupting playback.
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

For fine-tuned separation with Intel GPU acceleration, choose **HTDemucs v4 FT
(4 specialists)**. On the tested Intel Core Ultra 5 125H with OpenVINO EP 1.8.1,
the legacy export fell back to CPU because the provider could not compile its
Fourier convolution. **Active backend** shows the result for the selected model.

Live separation and preanalysis use the selected model. Preparing tracks avoids
temporary returns to the original mix while new stems are being calculated.
Melody now uses the model's own melody output. Earlier versions reconstructed
it from the original mix, which could add vocal residuals. Old prepared stems
need to be analysed again; the application automatically uses a new cache
identity. No model download is needed. Even the corrected model outputs can
contain separation artifacts, including vocal remnants in melody.

Details are in [docs/architecture/stems.md](architecture/stems.md).
