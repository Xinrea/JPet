"""Refine a trained Joi waveform decoder on clean speech, without changing its input."""

import argparse
import csv
import json
from pathlib import Path
import random
import time

import numpy as np
import soundfile as sf
import soxr
import torch
from torch.nn import functional as F

from piper_tts.train.checkpoint import load_vits_model
from piper_tts.train.vits.losses import discriminator_loss, feature_loss, generator_loss
from piper_tts.train.vits.mel_processing import spectrogram_torch

from pack_joi import DECODER_RATE, HOP
from train_joi import examples


FRAMES = 48
CONTEXT = 4


@torch.no_grad()
def encode(encoder, path):
    audio, rate = sf.read(path, dtype="float32")
    if audio.ndim != 1:
        raise ValueError(f"Expected mono speech: {path}")
    samples = torch.from_numpy(soxr.resample(audio, rate, DECODER_RATE))
    samples /= samples.abs().max().clamp_min(1)
    spec = spectrogram_torch(samples[None], 1024, DECODER_RATE, HOP, 1024)
    frames = spec.size(-1)
    if frames < FRAMES + 2 * CONTEXT:
        raise ValueError(f"Recording too short: {path}")
    _, mean, logs, _ = encoder(spec, torch.tensor([frames]))
    return samples, mean[0], logs[0].exp()


def batch(clips, device, *, validation):
    # Keep the crop aligned to the real samples, but give the decoder context
    # outside it. Do not train it to produce artificial edges at each crop.
    inputs, targets = [], []
    length = FRAMES + 2 * CONTEXT
    for audio, mean, std in clips:
        limit = mean.size(-1) - length
        start = limit // 2 if validation else random.randint(0, limit)
        region = slice(start, start + length)
        z = mean[:, region]
        if not validation:
            # Include low-noise draws as well as the full posterior used by VITS.
            z = z + random.uniform(0.25, 1) * std[:, region] * torch.randn_like(z)
        inputs.append(z)
        offset = (start + CONTEXT) * HOP
        targets.append(audio[offset:offset + FRAMES * HOP])
    return torch.stack(inputs).to(device), torch.stack(targets).unsqueeze(1).to(device)


def spectral_loss(prediction, target):
    """Match both fine harmonics and short consonants, not just mel-band averages."""
    losses = []
    for size in (512, 1024, 2048):
        signals = torch.cat([prediction, target]).squeeze(1)
        stft = torch.stft(signals, size, hop_length=size // 4,
                          window=torch.hann_window(size, device=signals.device),
                          center=False, return_complex=True)
        generated, real = stft.abs().chunk(2)
        distance = torch.linalg.vector_norm(generated - real, dim=(1, 2))
        energy = torch.linalg.vector_norm(real, dim=(1, 2))
        convergence = (distance / energy.clamp_min(1)).mean()
        detail = F.l1_loss((generated + 1e-3).log(), (real + 1e-3).log())
        losses.append(convergence + detail)
    return torch.stack(losses).mean()


def decode(decoder, inputs):
    margin = CONTEXT * HOP
    return decoder(inputs)[:, :, margin:-margin]


def update(decoder, critics, optim_g, optim_d, inputs, target):
    prediction = decode(decoder, inputs)
    loss = 15 * spectral_loss(prediction, target)
    for critic in critics:
        critic.requires_grad_(False)
        _, fake, ref_features, features = critic(target, prediction)
        loss = loss + generator_loss(fake)[0] + feature_loss(ref_features, features)
    optim_g.zero_grad(set_to_none=True)
    loss.backward()
    torch.nn.utils.clip_grad_norm_(decoder.parameters(), 10, error_if_nonfinite=True)
    optim_g.step()

    optim_d.zero_grad(set_to_none=True)
    for critic in critics:
        critic.requires_grad_(True)
        real, fake, _, _ = critic(target, prediction.detach())
        discriminator_loss(real, fake)[0].backward()
    torch.nn.utils.clip_grad_norm_(critics.parameters(), 10, error_if_nonfinite=True)
    optim_d.step()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("checkpoint", type=Path)
    parser.add_argument("corpus", type=Path)
    parser.add_argument("--experimental-scores", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--device", choices=("cpu", "mps", "cuda"), default="cpu")
    parser.add_argument("--steps", type=int, default=1000)
    parser.add_argument("--batch-size", type=int, default=6)
    args = parser.parse_args()
    if args.steps < 1 or args.batch_size < 1:
        parser.error("Use positive steps and batch size")
    rows = list(examples([args.corpus], False, args.experimental_scores))
    if len(rows) < 10 + args.batch_size:
        parser.error("Need ten validation clips and at least one training batch")
    torch.set_num_threads(4)
    torch.manual_seed(42)
    random.seed(42)
    random.shuffle(rows)
    source = args.checkpoint.parent / "joi-low-noise.onnx.json"
    config = json.loads(source.read_text(encoding="utf-8"))
    model = load_vits_model(args.checkpoint).eval()
    if (config["audio"]["sample_rate"] != DECODER_RATE or config["hop_length"] != HOP
            or model.hparams.sample_rate != DECODER_RATE or model.hparams.hop_length != HOP
            or model.model_mrd is None):
        parser.error("Use the 22050 Hz Joi checkpoint with both discriminators")

    args.out.mkdir(parents=True, exist_ok=False)
    (args.out / "joi.onnx.json").write_text(json.dumps(config, ensure_ascii=False, indent=2), encoding="utf-8")
    with (args.out / "split.csv").open("x", encoding="utf-8", newline="") as handle:
        writer = csv.writer(handle)
        for index, (path, _) in enumerate(rows):
            writer.writerow(["validation" if index < 10 else "train", path])

    model.model_g.requires_grad_(False)
    clips = [encode(model.model_g.enc_q, path) for path, _ in rows]
    validation = batch(clips[:10], args.device, validation=True)
    training = clips[10:]
    decoder = model.model_g.dec.requires_grad_(True).to(args.device)
    critics = torch.nn.ModuleList([model.model_d, model.model_mrd]).to(args.device).train()
    optim_g = torch.optim.AdamW(decoder.parameters(), lr=5e-5, betas=(0.8, 0.99))
    optim_d = torch.optim.AdamW(critics.parameters(), lr=2.5e-5, betas=(0.5, 0.9))
    print(f"{len(training)} training clips, 10 validation, device={args.device}", flush=True)
    best = float("inf")
    started = time.monotonic()
    for step in range(args.steps + 1):
        if step:
            decoder.train()
            selected = random.sample(training, args.batch_size)
            update(decoder, critics, optim_g, optim_d, *batch(selected, args.device, validation=False))
        if step % 50 == 0 or step == args.steps:
            with torch.no_grad():
                score = spectral_loss(decode(decoder.eval(), validation[0]), validation[1]).item()
            if not np.isfinite(score):
                raise RuntimeError("Non-finite validation loss")
            print(f"step={step} spectral={score:.5f} seconds={time.monotonic() - started:.1f}", flush=True)
            if score < best:
                best = score
                torch.save(decoder.state_dict(), args.out / "decoder.pt")

    # Export only the selected decoder into a copy of the original weights-only
    # checkpoint. No optimizer state or updated discriminator is needed for inference.
    checkpoint = torch.load(args.checkpoint, map_location="cpu", weights_only=True)
    weights = torch.load(args.out / "decoder.pt", map_location="cpu", weights_only=True)
    for key, value in weights.items():
        checkpoint["state_dict"]["model_g.dec." + key] = value
    torch.save(checkpoint, args.out / "best.ckpt")


if __name__ == "__main__":
    main()
