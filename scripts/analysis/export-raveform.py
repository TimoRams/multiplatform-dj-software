#!/usr/bin/env python3
"""Export the pinned Raveform fold-3 network and verify its raw logits on CPU."""

import argparse
import hashlib
import importlib
import json
import os
from pathlib import Path
import sys
import tarfile
from tempfile import TemporaryDirectory
import types

import numpy as np
import natten
import onnx
import onnxruntime
import torch
import torch.nn.functional as F
from omegaconf import OmegaConf


SOURCE_REVISION = "18e78903c0365147a2c5d4e5e57ebf88cb7d800e"
SOURCE_SHA256 = "39de8c78bded65b19c3c11d74af6df9d905aa58187ec40952bf57eb53efe48e5"
MODEL_REVISION = "379e5fd010b3fdd0ee8381ff8cbcfa51d70b5c19"
MODEL_SHA256 = "d7a7024367fab58137ed09600434555d07c7670e7987520644e7dc495d66b8ad"
OUTPUTS = ("logits_beat", "logits_downbeat", "logits_section", "logits_function")
OPSET = 17


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def axis_neighborhood(length, kernel, dilation, device):
    position = torch.arange(length, device=device)
    residue = position % dilation
    coordinate = position // dilation
    last_coordinate = (length - 1 - residue) // dilation
    start = torch.minimum(torch.clamp(coordinate - kernel // 2, min=0), last_coordinate - kernel + 1)
    neighbors = start[:, None] + torch.arange(kernel, device=device)
    return neighbors * dilation + residue[:, None], neighbors - coordinate[:, None] + kernel - 1


def gather_neighbors(values, kernel, dilation):
    batch, heads = values.shape[:2]
    if values.ndim == 4:
        length, channels = values.shape[-2:]
        indices, biases = axis_neighborhood(length, kernel, dilation, values.device)
        neighbors = values.index_select(2, indices.flatten()).reshape(batch, heads, length, kernel, channels)
        return neighbors, biases

    height, width, channels = values.shape[-3:]
    rows, row_biases = axis_neighborhood(height, kernel, dilation, values.device)
    cols, col_biases = axis_neighborhood(width, kernel, dilation, values.device)
    indices = rows[:, None, :, None] * width + cols[None, :, None, :]
    neighbors = values.flatten(2, 3).index_select(2, indices.flatten())
    return neighbors.reshape(batch, heads, height, width, kernel * kernel, channels), (row_biases, col_biases)


def dot_product(query, key, bias, kernel, dilation):
    neighbors, indices = gather_neighbors(key, kernel, dilation)
    if key.ndim == 4:
        relative_bias = bias.index_select(1, indices.flatten()).reshape(key.shape[1], key.shape[2], kernel)
    else:
        rows, cols = indices
        flat = rows[:, None, :, None] * (2 * kernel - 1) + cols[None, :, None, :]
        relative_bias = bias.flatten(1).index_select(1, flat.flatten())
        relative_bias = relative_bias.reshape(key.shape[1], key.shape[2], key.shape[3], kernel * kernel)
    return (query.unsqueeze(-2) * neighbors).sum(dim=-1) + relative_bias


def apply_attention(attention, value, kernel, dilation):
    neighbors, _ = gather_neighbors(value, kernel, dilation)
    return (attention.unsqueeze(-1) * neighbors).sum(dim=-2)


def dynamic_pad_1d(layer, values, frames):
    length = torch._shape_as_tensor(values)[1]
    padded = F.pad(values, (0, 0, 0, torch.clamp(layer.window_size - length, min=0)))
    # Always slice back to the original length, including zero-padding cases.
    return padded, (0, 0, 0, 1)


def dynamic_pad_2d(layer, values, height, width):
    shape = torch._shape_as_tensor(values)
    padded = F.pad(values, (0, 0, 0, torch.clamp(layer.window_size - shape[2], min=0),
                           0, torch.clamp(layer.window_size - shape[1], min=0)))
    return padded, (0, 0, 0, 1, 0, 1)


def network_modules(source):
    # Import the exact modeling files without the package's eager imports of
    # Demucs, madmom and training code. This exporter starts at spectrograms.
    for package, directory in (("allin1", source), ("allin1.models", source / "models")):
        module = types.ModuleType(package)
        module.__path__ = [str(directory)]
        sys.modules[package] = module
    return (importlib.import_module("allin1.models.allinone"),
            importlib.import_module("allin1.models.dinat"))


class Logits(torch.nn.Module):
    def __init__(self, model):
        super().__init__()
        self.model = model

    def forward(self, mel):
        output = self.model(mel)
        return tuple(getattr(output, name) for name in OUTPUTS)


def make_model(module, checkpoint):
    config = OmegaConf.create(checkpoint["config"])
    if (config.data.name, config.data.num_instruments, config.data.num_labels,
            config.dim_input, config.sample_rate, config.hop_size, config.demucs_model
            ) != ("raveform", 4, 11, 81, 44100, 441, "htdemucs"):
        raise ValueError("Unexpected configuration for the Raveform checkpoint")
    model = module.AllInOne(config)
    model.load_state_dict(checkpoint["state_dict"], strict=True)
    return Logits(model.eval())


def sample(frames, seed):
    return torch.rand(1, 4, frames, 81, generator=torch.Generator().manual_seed(seed)) * 4.0


def verify_session(model, reference, lengths):
    session_options = onnxruntime.SessionOptions()
    session_options.intra_op_num_threads = 2
    session = onnxruntime.InferenceSession(str(model), session_options, providers=["CPUExecutionProvider"])
    max_error = dict.fromkeys(OUTPUTS, 0.0)
    with torch.inference_mode():
        for frames in lengths:
            data = sample(frames, frames)
            original = reference(data)
            exported = session.run(list(OUTPUTS), {"spectrogram": data.numpy()})
            for name, actual, expected in zip(OUTPUTS, exported, original, strict=True):
                expected = expected.numpy()
                np.testing.assert_allclose(actual, expected, rtol=2e-4, atol=1e-4, err_msg=name)
                max_error[name] = max(max_error[name], float(np.max(np.abs(actual - expected))))
    return max_error


def convert(arguments, source, output):
    module, attention_module = network_modules(source)
    checkpoint = torch.load(arguments.checkpoint, map_location="cpu", weights_only=True)
    reference = make_model(module, checkpoint)
    # The reference model retains the original NATTEN function pointers.
    attention_module.natten1dqkrpb = attention_module.natten2dqkrpb = dot_product
    attention_module.natten1dav = attention_module.natten2dav = apply_attention
    export_model = make_model(module, checkpoint)
    for layer in export_model.modules():
        if isinstance(layer, attention_module.DinatLayer1d):
            layer.maybe_pad = types.MethodType(dynamic_pad_1d, layer)
        elif isinstance(layer, attention_module.DinatLayer2d):
            layer.maybe_pad = types.MethodType(dynamic_pad_2d, layer)
    dynamic_axes = {"spectrogram": {2: "frames"}, "logits_function": {2: "frames"}}
    dynamic_axes.update({name: {1: "frames"} for name in OUTPUTS[:3]})
    with torch.no_grad():
        torch.onnx.export(export_model, sample(128, 1), str(output), opset_version=OPSET,
                          input_names=["spectrogram"], output_names=list(OUTPUTS),
                          dynamic_axes=dynamic_axes, dynamo=False)
    model = onnx.load(output)
    onnx.checker.check_model(model)
    if any(node.domain not in ("", "ai.onnx") for node in model.graph.node):
        raise ValueError("Export contains custom operators")
    lengths = [17, 263, 10243]
    if arguments.long_frames:
        lengths.append(arguments.long_frames)
    errors = verify_session(output, reference, lengths)
    return {
        "id": "raveform-fold3-mrkbf2f8",
        "license": "MIT",
        "sourceUrl": f"https://github.com/mir-aidj/all-in-one/tree/{SOURCE_REVISION}",
        "checkpointUrl": (f"https://huggingface.co/taejunkim/allinone/resolve/{MODEL_REVISION}/"
                          "raveform-fold3-mrkbf2f8.pth"),
        "modelRevision": MODEL_REVISION,
        "sourceRevision": SOURCE_REVISION,
        "checkpointSha256": MODEL_SHA256,
        "sha256": digest(output),
        "bytes": output.stat().st_size,
        "opset": OPSET,
        "input": {"name": "spectrogram", "shape": [1, 4, "frames", 81], "dtype": "float32"},
        "referenceAudio": {
            "sampleRate": 44100, "hopSize": 441, "fftSize": 2048,
            "stemOrder": ["bass", "drums", "other", "vocals"], "stemModel": "htdemucs",
            "filter": "madmom logarithmic filterbank, normalized, 12 bands per octave, 30–17000 Hz",
        },
        "outputs": list(OUTPUTS),
        "natten": natten.__version__,
        "torch": torch.__version__,
        "onnx": onnx.__version__,
        "onnxruntime": onnxruntime.__version__,
        "testedFrameCounts": lengths,
        "maxAbsoluteLogitError": errors,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source_archive", type=Path, help="Pinned All-In-One GitHub tar.gz")
    parser.add_argument("checkpoint", type=Path, help="raveform-fold3-mrkbf2f8.pth from the pinned HF revision")
    parser.add_argument("output", type=Path)
    parser.add_argument("--long-frames", type=int, help="Test an additional spectrogram length")
    arguments = parser.parse_args()
    if digest(arguments.source_archive) != SOURCE_SHA256 or digest(arguments.checkpoint) != MODEL_SHA256:
        parser.error("The source archive or checkpoint differs from the pinned artifact")
    if arguments.output.suffix.lower() != ".onnx":
        parser.error("The output filename must end in .onnx")
    if arguments.long_frames is not None and arguments.long_frames < 1:
        parser.error("--long-frames must be positive")
    torch.set_num_threads(2)
    arguments.output.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=arguments.output.parent) as temporary:
        directory = Path(temporary)
        with tarfile.open(arguments.source_archive, "r:gz") as archive:
            archive.extractall(directory, filter="data")
        source = directory / f"all-in-one-{SOURCE_REVISION}" / "src" / "allin1"
        output = directory / "raveform.onnx"
        manifest = convert(arguments, source, output)
        sidecar = directory / "raveform.json"
        sidecar.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
        os.replace(output, arguments.output)
        os.replace(sidecar, arguments.output.with_suffix(".json"))
    print(json.dumps(manifest, indent=2))


if __name__ == "__main__":
    main()
