"""Local, non-commercial Mandarin ZipVoice-Distill + Vocos evaluation for JPet."""

import argparse
from importlib.metadata import distribution
import logging
from pathlib import Path
import shutil
import zipfile

import numpy as np
import onnxruntime as ort
from pypinyin import Style, lazy_pinyin
from pypinyin.contrib.tone_convert import to_finals_tone3, to_initials


RATE = 24000
HOP = 256
FFT = 1024
SOURCES = {
    "fm_decoder.onnx": "4510d4f5f049f14ef80207fca695e13c820e2cea61635f402954950bc62b1e3c",
    "text_encoder_int8.onnx": "f2de9a761a85e5ddd125dee6e05bad1c7ee92c11b83b4d775dab216a6aa41379",
    "tokens.txt": "ce98c1afc5f7a20c2484dffdd68a1fff0a4a2cc707328833750c4476c37cdbda",
}


def vocabulary(path):
    entries = (line.split("\t") for line in path.read_text(encoding="utf-8").splitlines())
    return {token: int(index) for token, index in entries}


def encode(text, vocab):
    """Emilia Mandarin phones: tagged initial followed by tone-bearing final."""
    text = text.strip().translate(str.maketrans("。！？；，：", ".!?;,:"))
    if not text:
        raise ValueError("Empty utterance")
    if text[-1] not in ".!?":
        text += "."
    phones = []
    for part in lazy_pinyin(text, style=Style.TONE3, neutral_tone_with_five=True,
                            tone_sandhi=True, errors=list):
        if part in ".!?;,:":
            phones.append(part)
        elif len(part) > 1 and part[-1] in "12345":
            initial = to_initials(part, strict=False)
            if initial:
                phones.append(initial + "0")
            phones.append(to_finals_tone3(part, strict=False, neutral_tone_with_five=True))
        elif not part.isspace():
            raise ValueError(f"Expected normalized Mandarin, got {part!r}")
    if not any(phone.endswith(tuple("12345")) for phone in phones):
        raise ValueError("No speech tokens")
    try:
        return np.array([[vocab[phone] for phone in phones]], dtype=np.int64)
    except KeyError as error:
        raise ValueError(f"Unsupported Mandarin phone: {error.args[0]}") from error


def measure_bundle(directory, archive):
    """Measure local transfer size including the Mandarin frontend, not a release artifact."""
    with zipfile.ZipFile(archive, "x", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as bundle:
        for name in ("text_encoder_int8.onnx", "decoder.onnx", "vocos.onnx", "tokens.txt", "reference.npz"):
            bundle.write(directory / name, name)
        for entry in distribution("pypinyin").files:
            if (entry.suffix in {".py", ".json", ".txt"} and not entry.is_absolute()
                    and ".." not in entry.parts):
                bundle.write(entry.locate(), str(entry))
        bundle.writestr("NOTICE.txt", (
            "Local evaluation only. Contains private speaker features. Do not redistribute.\n"
            "Quantized ZipVoice-Distill (k2-fsa, CC-BY-NC): https://huggingface.co/k2-fsa/ZipVoice\n"
            "Vocos mel 24 kHz (MIT): https://huggingface.co/charactr/vocos-mel-24khz\n"
        ))
        print("Uncompressed bytes:", sum(entry.file_size for entry in bundle.infolist()))
    print("Compressed bytes:", archive.stat().st_size)


def export_vocos(vocos, path):
    """Export the entire waveform path, including inverse STFT, to CPU ONNX."""
    import torch
    from torch.nn import functional as F

    class Waveform(torch.nn.Module):
        def __init__(self):
            super().__init__()
            self.backbone = vocos.backbone
            self.projection = vocos.head.out
            # Real and imaginary basis vectors of irfft. Transposed convolution
            # overlap-adds the windowed frames without complex ONNX operators.
            eye = torch.eye(FFT // 2 + 1)
            basis = torch.fft.irfft(torch.cat([eye, 1j * eye]), n=FFT)
            window = vocos.head.istft.window
            self.register_buffer("basis", (basis * window)[:, None, :])
            self.register_buffer("envelope", window.square()[None, None, :])

        def forward(self, mel):
            log_mag, phase = self.projection(self.backbone(mel)).transpose(1, 2).chunk(2, dim=1)
            mag = log_mag.exp().clamp_max(100)
            spectrum = torch.cat([mag * phase.cos(), mag * phase.sin()], dim=1)
            waveform = F.conv_transpose1d(spectrum, self.basis, stride=HOP, padding=FFT // 2)
            weights = F.conv_transpose1d(torch.ones_like(mag[:, :1]), self.envelope,
                                         stride=HOP, padding=FFT // 2)
            return waveform[:, 0] / weights[:, 0]

    torch.onnx.export(Waveform().eval(), torch.zeros(1, 100, 64), str(path), opset_version=17,
                      input_names=["mel"], output_names=["audio"], dynamo=False,
                      dynamic_axes={"mel": {2: "frames"}, "audio": {1: "samples"}})


def reference_features(vocos, vocab, path, transcript):
    """Compute one aligned (mel, token) pair without re-exporting the networks."""
    import soundfile as sf
    import torch

    audio, rate = sf.read(path, dtype="float32")
    if (rate != RATE or audio.ndim != 1 or not RATE <= len(audio) <= 10 * RATE
            or not np.isfinite(audio).all() or not np.any(audio)):
        raise ValueError("Expected 1–10 seconds of mono 24 kHz speech")
    ids = encode(transcript, vocab)
    # Use the ZipVoice training mel floor, not Vocos's default. These features
    # still carry the speaker's voice and words; keep them local like the WAV.
    samples = torch.from_numpy(audio * (0.1 / np.sqrt(np.mean(audio ** 2))))
    mel = vocos.feature_extractor.mel_spec(samples[None]).clamp_min(1e-7).log()
    return (mel.transpose(1, 2) * 0.1).numpy(), ids


def build(args):
    import onnx
    import torch
    from onnxruntime.quantization.matmul_nbits_quantizer import MatMulNBitsQuantizer
    from compare_joi import load_vocos
    from pack_joi import pack
    from train_joi import check_digest

    for name, digest in SOURCES.items():
        check_digest(args.source / name, digest)
    torch.set_num_threads(4)
    vocos = load_vocos(args.vocos)
    features, ids = reference_features(vocos, vocabulary(args.source / "tokens.txt"),
                                       args.reference, args.transcript)
    args.out.mkdir(parents=True, exist_ok=False)
    np.savez(args.out / "reference.npz", tokens=ids, features=features)
    for name in ("text_encoder_int8.onnx", "tokens.txt"):
        shutil.copyfile(args.source / name, args.out / name)

    logging.getLogger("onnxruntime.quantization.matmul_nbits_quantizer").setLevel(logging.WARNING)
    quantizer = MatMulNBitsQuantizer(str(args.source / "fm_decoder.onnx"), bits=4,
                                    block_size=32 if args.fine_blocks else 64,
                                    is_symmetric=not args.fine_blocks, accuracy_level=4)
    quantizer.process()
    decoder = quantizer.model.model
    pack(decoder)
    onnx.save(decoder, args.out / "decoder.onnx")
    path = args.out / "vocos.onnx"
    export_vocos(vocos, path)
    model = onnx.load(path)
    pack(model)
    onnx.save(model, path)
    for file in sorted(args.out.iterdir()):
        print(file.name, file.stat().st_size)
    if args.archive:
        measure_bundle(args.out, args.archive)


class ZipVoice:
    def __init__(self, directory, threads=6):
        def session(name, count):
            options = ort.SessionOptions()
            options.intra_op_num_threads = count
            options.add_session_config_entry("session.intra_op.allow_spinning", "0")
            return ort.InferenceSession(str(directory / name), options, providers=["CPUExecutionProvider"])

        self.vocab = vocabulary(directory / "tokens.txt")
        self.encoder = session("text_encoder_int8.onnx", 2)
        self.decoder = session("decoder.onnx", threads)
        self.vocoder = session("vocos.onnx", 2)
        with np.load(directory / "reference.npz", allow_pickle=False) as prompt:
            self.prompt = prompt["features"]
            self.tokens = prompt["tokens"]
            self.guidance = float(prompt.get("guidance", 3.0))

    def synthesize(self, text, seed, steps=8):
        tokens = encode(text, self.vocab)
        if tokens.size > 128 or steps < 1:
            raise ValueError("Expected one short sentence and a positive step count")
        frames = self.prompt.shape[1]
        # The exported encoder applies speed to prompt + reply, not just reply.
        # Ensure short replies have enough frames without stretching the prompt.
        estimate = frames * tokens.size / self.tokens.size
        speed = (frames + estimate) / (frames + max(estimate, 90))
        condition, = self.encoder.run(None, {
            "tokens": tokens, "prompt_tokens": self.tokens,
            "prompt_features_len": np.array(frames, np.int64), "speed": np.array(speed, np.float32),
        })
        speech = np.zeros_like(condition)
        speech[:, :frames] = self.prompt
        x = np.random.default_rng(seed).standard_normal(condition.shape, dtype=np.float32)
        times = np.linspace(0, 1, steps + 1, dtype=np.float32)
        times = times / (2 - times)
        for t, dt in zip(times, np.diff(times)):
            velocity, = self.decoder.run(None, {
                "t": np.asarray(t), "x": x, "speech_condition": speech,
                "text_condition": condition, "guidance_scale": np.array(self.guidance, np.float32),
            })
            x += velocity * dt
        mel = x[:, frames:, :].transpose(0, 2, 1) * 10
        audio, = self.vocoder.run(None, {"mel": mel})
        return audio[0] * (0.85 / max(np.max(np.abs(audio)), 1e-7))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--vocos", type=Path, required=True)
    parser.add_argument("--reference", type=Path, required=True)
    parser.add_argument("--transcript", required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--fine-blocks", action="store_true",
                        help="Use asymmetric groups of 32 for the voice adaptation experiments")
    parser.add_argument("--archive", type=Path, help="Local size-check ZIP including the pypinyin resources")
    build(parser.parse_args())
