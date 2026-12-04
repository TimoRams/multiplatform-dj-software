#!/usr/bin/env python3
"""Development-only export and FP32 parity check for the official checkpoints."""

import argparse
import hashlib
import importlib.metadata
import json
from pathlib import Path
import sys

UPSTREAM_REVISION = "ad7974846029835307ba19a3d5cefbf40b243041"
OPSET = 17
CHECKSUMS = {
    "small0": "6074be2c4d490c5f6101fcc374a1ec72ae93456e23bb6019783b849f5dc7d47b",
    "final0": "b1b18bf501d55958e6b081f9370a09478b5985b879f18cfb73330db2dbbd90bd",
}
VERSIONS = {
    "beat-this": "1.1.0",
    "torch": "2.15.0",
    "torchaudio": "2.15.0",
    "onnx": "1.23.2",
    "onnxruntime": "1.23.2",
}


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("variant", choices=CHECKSUMS)
    parser.add_argument("checkpoint", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    if sys.version_info[:2] != (3, 12):
        parser.error("Use Python 3.12")
    for package, version in VERSIONS.items():
        found = importlib.metadata.version(package).split("+", 1)[0]
        if found != version:
            parser.error(f"{package} {version} required, found {found}")
    if sha256(args.checkpoint) != CHECKSUMS[args.variant]:
        parser.error("Official checkpoint checksum does not match")

    import onnx
    import onnxruntime as ort
    import numpy as np
    import torch
    from beat_this.inference import load_model

    torch.set_num_threads(1)

    class NativeContract(torch.nn.Module):
        def __init__(self):
            super().__init__()
            self.model = load_model(str(args.checkpoint), device="cpu")

        def forward(self, mel):
            result = self.model(mel)
            return result["beat"], result["downbeat"]

    model = NativeContract().eval()
    generator = torch.Generator().manual_seed(411)
    sample = torch.rand((1, 1500, 128), generator=generator, dtype=torch.float32)
    output_names = ["beat_logits", "downbeat_logits"]
    with torch.inference_mode():
        torch.onnx.export(
            model, (sample,), str(args.output), dynamo=False, opset_version=OPSET,
            input_names=["mel"], output_names=output_names,
            dynamic_axes={name: {1: "frames"} for name in ["mel", *output_names]},
        )
    onnx.checker.check_model(str(args.output))
    options = ort.SessionOptions()
    options.intra_op_num_threads = 1
    session = ort.InferenceSession(str(args.output), options, providers=["CPUExecutionProvider"])
    max_error = 0.0
    for frames in (62, 512, 1500):
        inputs = sample[:, :frames].contiguous()
        with torch.inference_mode():
            reference = model(inputs)
        outputs = session.run(output_names, {"mel": inputs.numpy()})
        for result, expected in zip(outputs, reference):
            error = float(np.max(np.abs(result - expected.numpy())))
            max_error = max(max_error, error)
            np.testing.assert_allclose(result, expected.numpy(), atol=1e-3, rtol=1e-4)
    print(json.dumps({
        "exportScript": 1,
        "upstreamRevision": UPSTREAM_REVISION,
        "checkpoint": args.variant,
        "checkpointSha256": CHECKSUMS[args.variant],
        "python": sys.version.split()[0],
        "versions": VERSIONS,
        "opset": OPSET,
        "bytes": args.output.stat().st_size,
        "sha256": sha256(args.output),
        "maxAbsLogitError": max_error,
    }, indent=2))


if __name__ == "__main__":
    main()
