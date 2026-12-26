"""Adapt the fixed Mandarin speaker in a local ZipVoice-Distill evaluation bundle."""

import argparse
import csv
import json
from pathlib import Path
import random
import shutil
import time

import numpy as np
import onnx
from onnx import numpy_helper
import torch

from compare_joi import load_vocos
from train_joi import check_digest, examples
from zipvoice_joi import reference_features, vocabulary


class StableProjection(torch.nn.Module):
    """ZipVoice's eval-mode Swoosh + linear, with stable gradients at large inputs."""

    def __init__(self, layer):
        super().__init__()
        self.weight, self.bias = layer.weight, layer.bias
        self.shift, self.offset = {"SwooshL": (4.0, 0.035), "SwooshR": (1.0, 0.313261687)}[layer.activation]

    def forward(self, x):
        # The upstream CPU fallback masks exp() overflow after it occurs. That
        # protects inference but still gives NaN in ExpBackward on real speech.
        activated = torch.nn.functional.softplus(x - self.shift) - 0.08 * x - self.offset
        return torch.nn.functional.linear(activated, self.weight, self.bias)


def matched_biases(network, graph):
    """Only optimize biases that can be written back into the packed ONNX verbatim."""
    params = dict(network.named_parameters())
    selected = {}
    for tensor in graph.initializer:
        key = tensor.name.removesuffix(".fp16")
        if not key.startswith("fm_decoder.") or not key.endswith(".bias") or key not in params:
            continue
        stored = numpy_helper.to_array(tensor)
        parameter = params[key]
        if not np.array_equal(parameter.detach().cpu().numpy().astype(stored.dtype), stored):
            raise ValueError(f"Different base model: {tensor.name}")
        selected[tensor.name] = parameter.requires_grad_(True)
    if not selected:
        raise ValueError("No matching flow decoder biases")
    return selected


def save_biases(model, biases, path, strength=1.0, stage_strengths=None):
    """Apply the speaker update once, optionally varying it across Zipformer stages."""
    stages = set()
    for tensor in model.graph.initializer:
        if tensor.name in biases:
            amount = strength
            if stage_strengths is not None and tensor.name.startswith("fm_decoder.encoders."):
                stage = int(tensor.name.split(".")[2])
                if not 0 <= stage < len(stage_strengths):
                    raise ValueError(f"Unexpected Zipformer stage: {stage}")
                stages.add(stage)
                amount = stage_strengths[stage]
            original = numpy_helper.to_array(tensor)
            learned = biases[tensor.name].detach().cpu().numpy()
            values = (original.astype(np.float32) * (1 - amount) + learned * amount).astype(original.dtype)
            if not np.isfinite(values).all():
                raise ValueError(f"Non-finite bias: {tensor.name}")
            tensor.CopyFrom(numpy_helper.from_array(values, tensor.name))
    if stage_strengths is not None and len(stages) != len(stage_strengths):
        raise ValueError("Not all requested Zipformer stages have matching biases")
    onnx.checker.check_model(model)
    temporary = path.with_suffix(".partial")
    onnx.save(model, temporary)
    temporary.replace(path)


def prepare(network, vocos, base, corpus, scores, exclude):
    vocab = vocabulary(base / "tokens.txt")
    eligible = {Path(path).name for path, _ in examples([corpus], False, scores)}
    with np.load(base / "reference.npz", allow_pickle=False) as data:
        prompt = torch.from_numpy(data["features"])
        prefix = data["tokens"][0].tolist()
    clips = []
    with (corpus / "review.csv").open(encoding="utf-8-sig", newline="") as handle:
        for row in csv.DictReader(handle):
            if row["wav"] not in eligible or row["wav"] in exclude:
                continue
            seconds = float(row["end"]) - float(row["start"])
            if not 1.8 <= seconds <= 6 or float(row["contrast_db"]) < 30:
                continue
            features, ids = reference_features(vocos, vocab, corpus / "wav" / row["wav"], row["text"])
            clean = torch.cat((prompt, torch.from_numpy(features)), dim=1)
            text, _ = network.forward_text_train([prefix + ids[0].tolist()], torch.tensor([clean.size(1)]))
            clips.append((row["wav"], clean, text))
    return prompt, clips


def loss(network, prompt, clip, rng):
    # Fit the flow on real continuations. The reference is visible to the
    # network, but predicting its frames must not contribute to the loss.
    _, clean, text = clip
    noise = torch.randn(clean.shape, generator=rng)
    t = torch.rand((), generator=rng) * 0.85
    condition = torch.zeros_like(clean)
    condition[:, :prompt.size(1)] = prompt
    velocity = network.forward_fm_decoder(t, torch.lerp(noise, clean, t), text, condition,
                                          guidance_scale=torch.tensor(3.0))
    return (velocity - (clean - noise))[:, prompt.size(1):].square().mean()


def main():
    from safetensors.torch import load_model
    from zipvoice.models.modules.scaling import ActivationDropoutAndLinear
    from zipvoice.models.zipvoice_distill import ZipVoiceDistill
    from zipvoice.utils.scaling_converter import convert_scaled_to_non_scaled

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("base", type=Path, help="Unmodified experiment-05 directory")
    parser.add_argument("corpus", type=Path)
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--vocos", type=Path, required=True)
    parser.add_argument("--experimental-scores", type=Path)
    parser.add_argument("--exclude", action="append", default=[], help="Exclude a reference recording by file name")
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--steps", type=int, default=200)
    parser.add_argument("--strength", type=float, default=1.0, help="Fraction of the learned change to retain")
    parser.add_argument("--stage-strengths", type=float, nargs=5,
                        help="Override --strength for each of the five flow decoder stages, in order")
    parser.add_argument("--guidance", type=float, default=3.0, help="Inference guidance for the adapted speaker")
    args = parser.parse_args()
    if args.steps < 1 or args.out.exists():
        parser.error("Use positive steps and a fresh output directory")
    if not 0 < args.strength <= 1 or not 0 < args.guidance <= 5:
        parser.error("Use strength in (0, 1] and guidance in (0, 5]")
    if args.stage_strengths and not all(0 <= amount <= 1 for amount in args.stage_strengths):
        parser.error("Stage strengths must be in [0, 1]")
    torch.set_num_threads(5)
    torch.manual_seed(42)
    random.seed(42)
    weights = args.source / "model.safetensors"
    config = args.source / "model.json"
    check_digest(weights, "6a2580c60d47997be75e0b945740169efa2c151cb7f4f0c1b63ddd6ab76dd789")
    check_digest(config, "6aa1712ffa270a6f01885bdb51b2f466cf758e9489f62146faeb4113fc27dfaf")
    network = ZipVoiceDistill(**json.loads(config.read_text())["model"], vocab_size=360, pad_id=0)
    load_model(network, str(weights))
    network.eval().requires_grad_(False)
    convert_scaled_to_non_scaled(network, inplace=True)
    for name, layer in list(network.named_modules()):
        if isinstance(layer, ActivationDropoutAndLinear):
            network.set_submodule(name, StableProjection(layer))
    model = onnx.load(args.base / "decoder.onnx")
    biases = matched_biases(network, model.graph)
    with torch.no_grad():
        prompt, clips = prepare(network, load_vocos(args.vocos), args.base, args.corpus,
                                args.experimental_scores, set(args.exclude))
    if len(clips) < 20:
        parser.error("Need at least 20 eligible clips")
    random.shuffle(clips)
    validation, training = clips[:8], clips[8:]
    args.out.mkdir(parents=True)
    with np.load(args.base / "reference.npz", allow_pickle=False) as data:
        np.savez(args.out / "reference.npz", tokens=data["tokens"], features=data["features"],
                 guidance=np.float32(args.guidance))
    for name in ("tokens.txt", "text_encoder_int8.onnx", "vocos.onnx"):
        shutil.copyfile(args.base / name, args.out / name)
    with (args.out / "split.csv").open("x", newline="") as handle:
        writer = csv.writer(handle)
        for group, rows in (("validation", validation), ("train", training)):
            writer.writerows((group, row[0]) for row in rows)
    print(f"train={len(training)} validation={len(validation)} biases={sum(t.numel() for t in biases.values())}")
    optimizer = torch.optim.AdamW(biases.values(), lr=0.0005, weight_decay=0)
    rng = torch.Generator().manual_seed(42)
    start = time.monotonic()
    best = float("inf")
    best_biases = None
    for step in range(args.steps + 1):
        if step:
            optimizer.zero_grad(set_to_none=True)
            loss(network, prompt, random.choice(training), rng).backward()
            torch.nn.utils.clip_grad_norm_(biases.values(), 1, error_if_nonfinite=True)
            optimizer.step()
        if step % 50 == 0 or step == args.steps:
            with torch.no_grad():
                fixed = torch.Generator().manual_seed(123)
                score = np.mean([loss(network, prompt, clip, fixed).item() for clip in validation])
            if not np.isfinite(score):
                raise ValueError("Non-finite validation loss")
            print(f"step={step} validation={score:.6f} seconds={time.monotonic()-start:.1f}", flush=True)
            if score < best:
                best = score
                best_biases = {key: value.detach().clone() for key, value in biases.items()}
    # Always interpolate from the unmodified base, not from an earlier checkpoint.
    save_biases(model, best_biases, args.out / "decoder.onnx", args.strength, args.stage_strengths)


if __name__ == "__main__":
    main()
