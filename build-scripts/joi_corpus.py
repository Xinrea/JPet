"""Prepare local single-speaker training candidates. Never changes the source audio."""

import argparse
import csv
import hashlib
import os
from pathlib import Path
import re
import subprocess
import tempfile
import wave

import numpy as np
import sherpa_onnx
import soxr


RATE = 24000
ASR_RATE = 16000
VAD = Path(__file__).resolve().parents[1] / "resources/models/silero_vad.onnx"
FIELDS = ["wav", "text", "source", "start", "end", "event", "contrast_db", "flags", "approved"]


def load_recognizer(directory):
    return sherpa_onnx.OfflineRecognizer.from_sense_voice(
        model=str(directory / "model.int8.onnx"), tokens=str(directory / "tokens.txt"),
        num_threads=2, language="zh", use_itn=False,
    )


def segments(audio):
    config = sherpa_onnx.VadModelConfig()
    config.silero_vad.model = str(VAD)
    config.silero_vad.min_silence_duration = 0.32
    config.silero_vad.max_speech_duration = 15
    vad = sherpa_onnx.VoiceActivityDetector(config, buffer_size_in_seconds=60)
    for start in range(0, len(audio), 512):
        vad.accept_waveform(audio[start:start + 512])
        if start + 512 >= len(audio):
            vad.flush()
        while not vad.empty():
            segment = vad.front
            yield segment.start, min(len(audio), segment.start + len(segment.samples))
            vad.pop()


def quality(audio, text, event):
    # Dynamic range is only a noise-floor proxy, not proof of clean solo speech.
    frames = audio[:len(audio) // 480 * 480].reshape(-1, 480)
    levels = 10 * np.log10(1e-10 + np.mean(frames**2, axis=1))
    low, high = np.percentile(levels, [5, 85])
    flags = []
    if event != "<|Speech|>":
        flags.append("event")
    if high - low < 22:
        flags.append("background")
    if np.mean(np.abs(audio) >= 0.999) > 0.001:
        flags.append("clipping")
    if not re.fullmatch(r"[\u4e00-\u9fff]+", text):
        flags.append("text")
    if not 1.8 <= len(text) * RATE / len(audio) <= 6.5:
        flags.append("speed")
    return round(high - low, 1), ",".join(flags)


def prepare(path, out, recognizer, writer):
    raw = subprocess.check_output([
        "ffmpeg", "-nostdin", "-v", "error", "-i", str(path), "-map", "0:a:0",
        "-ac", "1", "-ar", str(RATE), "-f", "f32le", "-",
    ])
    audio = np.frombuffer(raw, dtype="<f4")
    speech = soxr.resample(audio, RATE, ASR_RATE)
    source = hashlib.sha256(raw).hexdigest()[:16]
    count = clean = 0
    seconds = 0.0
    for start, end in segments(speech):
        if not 1.5 <= (end - start) / ASR_RATE <= 11:
            continue
        name = f"{source}-{start}.wav"
        wav = out / "wav" / name
        if wav.exists():  # Identical decoded recording, possibly in another container.
            continue
        stream = recognizer.create_stream()
        stream.accept_waveform(ASR_RATE, speech[start:end])
        recognizer.decode_stream(stream)
        result = stream.result
        text = result.text.strip()
        clip = audio[start * RATE // ASR_RATE:end * RATE // ASR_RATE]
        contrast, flags = quality(clip, text, result.event)
        peak = np.max(np.abs(clip))
        if not peak:
            continue
        with wave.open(str(wav), "wb") as handle:
            handle.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
            handle.writeframes((clip * (0.85 * 32767 / peak)).astype("<i2").tobytes())
        writer.writerow([name, text, path.name, start / ASR_RATE, end / ASR_RATE,
                         result.event, contrast, flags, ""])
        count += 1
        if not flags:
            clean += 1
            seconds += len(clip) / RATE
    print(f"{path.name}: {count} clips; {clean} unflagged ({seconds / 60:.1f} min)", flush=True)


def review(corpus):
    path = corpus / "review.csv"
    with path.open(encoding="utf-8-sig", newline="") as handle:
        rows = list(csv.DictReader(handle))
    for index, row in enumerate(rows, 1):
        if row["approved"]:
            continue
        print(f"\n{index}/{len(rows)}  {row['source']}  {row['start']}–{row['end']} s  {row['flags']}")
        wav = (corpus / "wav" / row["wav"]).resolve()
        if wav.parent != (corpus / "wav").resolve() or wav.suffix != ".wav":
            raise ValueError(f"Unexpected audio path: {wav}")
        while True:
            print(row["text"], flush=True)
            subprocess.run(["ffplay", "-v", "error", "-nodisp", "-autoexit", str(wav)], check=True)
            answer = input("y 保留 / n 排除 / 输入校正后的汉字再试听 / 回车重播 / q 退出：").strip()
            if answer == "q":
                return
            if answer == "n" or (answer == "y" and re.fullmatch(r"[\u4e00-\u9fff]+", row["text"])):
                row["approved"] = "yes" if answer == "y" else "no"
                break
            if re.fullmatch(r"[\u4e00-\u9fff]+", answer):
                row["text"] = answer
            elif answer:
                print("请按读音写成汉字，不含数字、标点和空格。")
        # Keep the last complete CSV if interrupted during a write.
        with tempfile.NamedTemporaryFile("w", encoding="utf-8", newline="", dir=corpus, delete=False) as handle:
            writer = csv.DictWriter(handle, fieldnames=FIELDS)
            writer.writeheader()
            writer.writerows(rows)
        os.replace(handle.name, path)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    extract = commands.add_parser("extract")
    extract.add_argument("--sensevoice", type=Path, required=True)
    extract.add_argument("--out", type=Path, required=True)
    extract.add_argument("recordings", nargs="+", type=Path)
    commands.add_parser("review").add_argument("corpus", type=Path)
    args = parser.parse_args()
    if args.command == "review":
        review(args.corpus)
        return
    recognizer = load_recognizer(args.sensevoice)
    # Each run gets a new directory so a rerun cannot overwrite reviewed text.
    args.out.mkdir(parents=True, exist_ok=False)
    (args.out / "wav").mkdir()
    with (args.out / "review.csv").open("x", encoding="utf-8", newline="") as handle:
        writer = csv.writer(handle)
        writer.writerow(FIELDS)
        for path in args.recordings:
            prepare(path, args.out, recognizer, writer)
            handle.flush()


if __name__ == "__main__":
    main()
