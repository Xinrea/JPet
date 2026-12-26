"""Compare matched TTS renders, post-processing on fixed WAVs, or VITS decoders."""

import argparse
import json
from pathlib import Path

import numpy as np
from scipy import signal
import soundfile as sf
import soxr

from joi_corpus import RATE
from pack_joi import CROSSOVER, DECODER_RATE, HOP, clarity_kernels
from train_joi import check_digest


def clarity(audio):
    # A saved probe has already been resampled for playback. The packed model
    # does this filtering directly at the decoder rate, before conversion.
    x = soxr.resample(audio, RATE, DECODER_RATE)
    highpass, taps = clarity_kernels()
    kernel = np.zeros((len(taps) - 1) * HOP + 1, dtype=np.float32)
    kernel[::HOP] = taps
    high = signal.fftconvolve(x, highpass, mode="same")
    correction = signal.fftconvolve(high, kernel, mode="same")
    correction = soxr.resample(correction, DECODER_RATE, RATE)[:len(audio)]
    return audio + np.pad(correction, (0, len(audio) - len(correction)))


def load_vocos(weights):
    """Load the pinned 24 kHz mel vocoder locally, without HF runtime downloads."""
    import torch
    from vocos import Vocos
    from vocos.feature_extractors import MelSpectrogramFeatures
    from vocos.heads import ISTFTHead
    from vocos.models import VocosBackbone

    check_digest(weights, "97ec976ad1fd67a33ab2682d29c0ac7df85234fae875aefcc5fb215681a91b2a")
    model = Vocos(
        MelSpectrogramFeatures(sample_rate=RATE, n_fft=1024, hop_length=256, n_mels=100, padding="center"),
        VocosBackbone(input_channels=100, dim=512, intermediate_dim=1536, num_layers=8),
        ISTFTHead(dim=512, n_fft=1024, hop_length=256, padding="center"),
    )
    model.load_state_dict(torch.load(weights, weights_only=True, map_location="cpu"))
    return model.eval()


def high_band_renderer(weights):
    """Optional offline comparison only: Vocos reconstructs just the upper band."""
    import torch

    model = load_vocos(weights)
    lowpass = signal.firwin(257, CROSSOVER, fs=RATE)

    def render(audio):
        padded = np.pad(audio, (2048, 3072), mode="reflect")
        rebuilt = model(torch.from_numpy(padded)[None])[0].numpy()[2048:2048 + len(audio)]
        rebuilt = rebuilt * 10 ** (3.5 / 20)
        return rebuilt + signal.fftconvolve(audio - rebuilt, lowpass, mode="same")

    return render


def matched_pair(original, processed):
    # Equal RMS within each pair; scale both together if either would clip.
    # Different acoustic models may take different amounts of time to say the same text.
    levels = [np.sqrt(np.mean(x ** 2)) for x in (original, processed)]
    if not all(np.isfinite(level) and level > 0 for level in levels):
        raise ValueError("Empty or invalid waveform")
    processed = processed * (levels[0] / levels[1])
    scale = max(1, np.max(np.abs(processed)) / 0.95, np.max(np.abs(original)) / 0.95)
    return original / scale, processed / scale


def write_pair(output, a, b):
    output.write(a)
    output.write(np.zeros(int(0.4 * RATE)))
    output.write(b)
    output.write(np.zeros(RATE))


def read_probe(path):
    audio, rate = sf.read(path, dtype="float32")
    if rate != RATE or audio.ndim != 1:
        raise ValueError(f"Expected mono {RATE} Hz: {path}")
    return audio


def compare_decoders(source, weights, out):
    import torch
    from piper_tts.train.checkpoint import load_vits_model
    from probe_joi import EXTRA_REPLIES, REPLIES
    from train_joi import phonemes, pinyin_ids

    # Synthesize each latent only once. Two independent calls to infer() would
    # change durations and prosody, even with identical text and noise settings.
    torch.set_num_threads(4)
    config = json.loads((source / "joi-low-noise.onnx.json").read_text(encoding="utf-8"))
    settings = config["inference"]
    model = load_vits_model(source / "best.ckpt").model_g.eval()
    rate = config["audio"]["sample_rate"]
    torch.manual_seed(42)
    pairs = []
    with torch.inference_mode():
        for text in REPLIES + EXTRA_REPLIES:
            ids = pinyin_ids(phonemes(text), config["phoneme_id_map"])
            original, _, mask, (latent, *_) = model.infer(
                torch.tensor([ids]), torch.tensor([len(ids)]),
                noise_scale=settings["noise_scale"], noise_scale_w=settings["noise_w"],
                length_scale=settings["length_scale"])
            pairs.append((original.flatten().numpy(), latent * mask))

        model.dec.load_state_dict(torch.load(weights, map_location="cpu", weights_only=True))
        (out / "before").mkdir()
        (out / "after").mkdir()
        with sf.SoundFile(out / "decoder-ab.wav", "w", RATE, 1, subtype="PCM_16") as output:
            for index, (original, latent) in enumerate(pairs, 1):
                updated = model.dec(latent).flatten().numpy()
                a, b = matched_pair(soxr.resample(original, rate, RATE), soxr.resample(updated, rate, RATE))
                sf.write(out / "before" / f"{index:02}.wav", a, RATE)
                sf.write(out / "after" / f"{index:02}.wav", b, RATE)
                write_pair(output, a, b)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="Probe WAV directory or original training run for --decoder")
    parser.add_argument("--out", type=Path, required=True)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--vocos", type=Path, help="Also compare Vocos high-band reconstruction")
    mode.add_argument("--decoder", type=Path, help="Compare against a tuned decoder.pt before post-processing")
    mode.add_argument("--candidate", type=Path, help="Directory with the same numbered replies from a second model")
    args = parser.parse_args()
    if args.decoder:
        args.out.mkdir(parents=True, exist_ok=False)
        compare_decoders(args.source, args.decoder, args.out)
        return
    files = sorted(args.source.glob("[0-9][0-9]*.wav"))
    if not files:
        parser.error("No numbered probe WAVs found")
    if args.candidate:
        if [f.name for f in files] != sorted(f.name for f in args.candidate.glob("[0-9][0-9]*.wav")):
            parser.error("Render both models with the same probe set and repeat count")
        args.out.mkdir(parents=True, exist_ok=False)
        with sf.SoundFile(args.out / "voice-ab.wav", "w", RATE, 1, subtype="PCM_16") as output:
            for path in files:
                write_pair(output, *matched_pair(read_probe(path), read_probe(args.candidate / path.name)))
        return
    versions = {"B-clear": clarity}
    if args.vocos:
        versions["C-high"] = high_band_renderer(args.vocos)
    args.out.mkdir(parents=True, exist_ok=False)
    for name, render in versions.items():
        with sf.SoundFile(args.out / f"A-original-{name}.wav", "w", RATE, 1, subtype="PCM_16") as output:
            for path in files:
                audio = read_probe(path)
                write_pair(output, *matched_pair(audio, render(audio)))


if __name__ == "__main__":
    main()
