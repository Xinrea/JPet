"""Render fixed JPet replies locally and check their SenseVoice transcriptions."""

import argparse
from difflib import SequenceMatcher
from pathlib import Path
import re
import time
import wave

import numpy as np
import onnxruntime as ort
from piper_tts.config import PhonemeType
from piper_tts.voice import PiperVoice
import sherpa_onnx
import soxr

from joi_corpus import ASR_RATE, RATE, load_recognizer
from train_joi import phonemes, pinyin_ids


REPLIES = (
    "好呀",
    "晚安明天见",
    "你好我是轴伊",
    "音量已经调到三十了",
    "读书任务已经加入队列",
    "现在你有一千二百五十点经验",
)
EXTRA_REPLIES = (
    "我在这里等你回来",
    "时间不早了快去休息吧",
    "今天有什么想和我分享的吗",
    "现在是下午三点十五分",
    "要不要再休息五分钟",
    "早上好今天也要加油哦",
)
# Kept separate from the sentences used for screening voice settings.
TIMBRE_CHECK = (
    "我帮你把提醒设好了",
    "要不要打开窗户透透气",
    "嗯，听起来还不错。",
    "已经这么晚了，快去睡吧",
    "你的任务还有五分钟就完成了",
    "你今天辛苦啦",
    "明天记得带好钥匙",
    "欢迎回来呀，今天过得怎么样",
    "等一下，我还没说完呢",
    "新衣服好看吗",
    "还有什么想聊的吗",
    "我想想，先从哪里开始呢",
)


def synthesize(voice, text):
    reading = phonemes(text)
    if voice.config.phoneme_type == PhonemeType.PINYIN:
        ids = pinyin_ids(reading, voice.config.phoneme_id_map)
        audio = voice.phoneme_ids_to_audio(ids)
        # Keep the model at its trained rate. JPet plays 24 kHz PCM.
        audio = soxr.resample(audio, voice.config.sample_rate, RATE)
        peak = np.max(np.abs(audio))
        if peak > 0:
            audio *= 0.85 / peak
        return audio
    if voice.config.sample_rate != RATE:
        raise ValueError("Unexpected character model sample rate")
    return np.concatenate([chunk.audio_float_array.ravel() for chunk in voice.synthesize(reading)])


def syllable_similarity(text, transcript):
    def syllables(value):
        hanzi = "".join(re.findall(r"[\u4e00-\u9fff]", value))
        return re.findall(r"[a-z]+[1-5]", phonemes(hanzi)) if hanzi else []

    return SequenceMatcher(None, syllables(text), syllables(transcript)).ratio()


def embedding(extractor, speech):
    stream = extractor.create_stream()
    stream.accept_waveform(ASR_RATE, speech)
    stream.input_finished()
    if not extractor.is_ready(stream):
        raise ValueError("Recording too short for speaker comparison")
    vector = np.asarray(extractor.compute(stream))
    return vector / np.linalg.norm(vector)


def speaker_reference(extractor, path):
    """Give each reference utterance equal weight regardless of duration."""
    paths = sorted(path.glob("*.wav")) if path.is_dir() else [path]
    if not paths:
        raise ValueError(f"No reference WAVs: {path}")
    vectors = []
    for wav in paths:
        with wave.open(str(wav), "rb") as handle:
            if handle.getnchannels() != 1 or handle.getsampwidth() != 2:
                raise ValueError(f"Expected mono PCM16 reference: {wav}")
            audio = np.frombuffer(handle.readframes(handle.getnframes()), "<i2").astype(np.float32) / 32768
            vectors.append(embedding(extractor, soxr.resample(audio, handle.getframerate(), ASR_RATE)))
    center = np.mean(vectors, axis=0)
    norm = np.linalg.norm(center)
    if not np.isfinite(norm) or norm == 0:
        raise ValueError("Invalid speaker reference")
    return center / norm


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("model", type=Path, help="Piper ONNX file or local ZipVoice experiment directory")
    parser.add_argument("--steps", type=int, choices=(4, 6, 8), help="ZipVoice decoding steps (default 8)")
    parser.add_argument("--sensevoice", type=Path, required=True)
    parser.add_argument("--utmos", type=Path, help="Optional local UTMOS22 strong ONNX naturalness predictor")
    parser.add_argument("--campplus", type=Path, help="Optional sherpa-onnx speaker embedding model")
    parser.add_argument("--reference", type=Path, help="Mono PCM16 WAV or directory of same-speaker WAVs")
    prompts = parser.add_mutually_exclusive_group()
    prompts.add_argument("--extended", action="store_true", help="Include six additional everyday replies")
    prompts.add_argument("--timbre-check", action="store_true", help="Use the separate Mandarin ZipVoice test set")
    parser.add_argument("--repeat", type=int, default=1, help="Repeat the set to average stochastic synthesis")
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if args.repeat < 1:
        parser.error("Use a positive repeat count")
    if bool(args.campplus) != bool(args.reference):
        parser.error("Use --campplus and --reference together")
    is_zipvoice = args.model.is_dir()
    if is_zipvoice:
        from zipvoice_joi import ZipVoice
        voice = ZipVoice(args.model)
    else:
        if args.steps or args.timbre_check:
            parser.error("--steps and --timbre-check are only available for ZipVoice")
        voice = PiperVoice.load(args.model)
    recognizer = load_recognizer(args.sensevoice)
    mos = None
    if args.utmos:
        options = ort.SessionOptions()
        options.intra_op_num_threads = 2
        mos = ort.InferenceSession(str(args.utmos), options, providers=["CPUExecutionProvider"])
    extractor = None
    if args.campplus:
        config = sherpa_onnx.SpeakerEmbeddingExtractorConfig(model=str(args.campplus))
        extractor = sherpa_onnx.SpeakerEmbeddingExtractor(config)
        reference = speaker_reference(extractor, args.reference)
    args.out.mkdir(parents=True, exist_ok=False)
    scores = []
    naturalness = []
    similarities = []
    replies = REPLIES + EXTRA_REPLIES if args.extended else REPLIES
    first_seed = 2027
    if args.timbre_check:
        replies = TIMBRE_CHECK
        first_seed = 9500
    for index, text in enumerate(replies * args.repeat, 1):
        start = time.monotonic()
        if is_zipvoice:
            audio = voice.synthesize(text, seed=first_seed + index - 1, steps=args.steps or 8)
        else:
            audio = synthesize(voice, text)
        elapsed = time.monotonic() - start
        if not audio.size or not np.isfinite(audio).all() or not np.any(audio):
            raise ValueError(f"Invalid model output for {text}")
        with wave.open(str(args.out / f"{index:02}.wav"), "wb") as handle:
            handle.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
            handle.writeframes((np.clip(audio, -1, 1) * 32767).astype("<i2").tobytes())
        speech = soxr.resample(audio, RATE, ASR_RATE)
        if mos:
            naturalness.append(mos.run(["mos"], {"wave": speech[None, :]})[0].item())
        if extractor:
            similarities.append(embedding(extractor, speech) @ reference)
        stream = recognizer.create_stream()
        stream.accept_waveform(ASR_RATE, speech)
        recognizer.decode_stream(stream)
        scores.append(syllable_similarity(text, stream.result.text))
        print(f"{index:02} {audio.size / RATE:.2f}s RTF={elapsed * RATE / audio.size:.3f} "
              f"{text} -> {stream.result.text or '（未识别）'}")
    print(f"Mean tone-marked syllable similarity: {np.mean(scores):.1%}")
    if naturalness:
        print(f"Mean predicted UTMOS22: {np.mean(naturalness):.2f}")
    if similarities:
        print(f"Mean speaker cosine similarity: {np.mean(similarities):.3f}")


if __name__ == "__main__":
    main()
