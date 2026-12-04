#!/usr/bin/env python3
"""Generate reference timestamps and optional frontend fixtures with upstream Beat This!."""

import argparse
import importlib.metadata
import json
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("audio", type=Path)
    parser.add_argument("checkpoint", type=Path, help="Local official Small or Full checkpoint")
    parser.add_argument("output", type=Path, help="Timestamp JSON for BrockDJ --upstream-reference")
    parser.add_argument("--features", type=Path, help="Optionally store the reference log-mel and logits as NPZ")
    args = parser.parse_args()
    if not args.checkpoint.is_file():
        parser.error("Pass a local checkpoint file")
    if importlib.metadata.version("beat-this") != "1.1.0":
        parser.error("Use upstream beat-this 1.1.0")

    import numpy as np
    import soxr
    import torch

    from beat_this.inference import split_predict_aggregate, load_model
    from beat_this.model.postprocessor import Postprocessor
    from beat_this.preprocessing import load_audio, LogMelSpect

    signal, sample_rate = load_audio(str(args.audio), "float32")
    if signal.ndim > 1:
        signal = signal.mean(axis=-1)
    if sample_rate != 22050:
        signal = soxr.resample(signal, sample_rate, 22050)
    torch.set_num_threads(1)
    frontend = LogMelSpect()
    model = load_model(str(args.checkpoint))
    with torch.inference_mode():
        features = frontend(torch.from_numpy(signal))
        logits = split_predict_aggregate(features, 1500, 6, "keep_first", model)
        beats, downbeats = Postprocessor()(logits["beat"], logits["downbeat"])
    result = {"beats": beats.tolist(), "downbeats": downbeats.tolist()}
    if len(beats) > 1:
        result["bpm"] = float(60 / np.median(np.diff(beats)))
    args.output.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    if args.features:
        np.savez_compressed(args.features, mel=features.numpy(),
                            beat=logits["beat"].numpy(), downbeat=logits["downbeat"].numpy())


if __name__ == "__main__":
    main()
