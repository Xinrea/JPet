"""Export the approved v7 balanced voice for non-commercial JPet builds."""

import argparse
import base64
import json
from importlib.metadata import distribution
from pathlib import Path
import shutil

import numpy as np
from pypinyin.constants import PHRASES_DICT, PINYIN_DICT

from train_joi import check_digest
from zipvoice_joi import SOURCES, encode, vocabulary


def export_model(source, out):
    """Store large initializers as standard ONNX external data, in bounded files."""
    import onnx
    from onnx.external_data_helper import set_external_data

    target = out / source.name
    limit = 8 * 1024 * 1024
    if source.stat().st_size <= limit:
        shutil.copyfile(source, target)
        return
    model = onnx.load(source)
    shard = 0
    offset = 0
    for tensor in model.graph.initializer:
        size = len(tensor.raw_data)
        if size < 4096:
            continue
        if offset + size > limit:
            shard += 1
            offset = 0
        name = f"{source.stem}-{shard:02}.data"
        with (out / name).open("ab") as handle:
            handle.write(tensor.raw_data)
        set_external_data(tensor, location=name, offset=offset, length=size)
        tensor.ClearField("raw_data")
        offset += size
    target.write_bytes(model.SerializeToString())
    onnx.checker.check_model(str(target))


BALANCED = {
    "text_encoder_int8.onnx": SOURCES["text_encoder_int8.onnx"],
    "tokens.txt": SOURCES["tokens.txt"],
    "decoder.onnx": "d922402a841380cc83695e7cb883ceb26f240221cb647462df0575504b046c25",
    "vocos.onnx": "59fc152c26d8818c62a6375221220659ddc2ecdb97e8ba4b882b331c2295abe9",
    "reference.npz": "2c323bba788eb2cbaca77b441c821341ff3ea43a4d108a4543ee2f1a0d03e2f5",
}


def lexicon(vocab):
    # pypinyin segments Mandarin by longest phrase first, then applies tone
    # changes inside that phrase. Compute its phone IDs once, not at runtime.
    words = set(PHRASES_DICT)
    words.update(chr(code) for code in PINYIN_DICT)
    for word in sorted(words):
        try:
            ids = encode(word, vocab)[0, :-1]  # The sentence, not each word, gets a final period.
        except ValueError:
            continue  # Rare readings absent from the model's vocabulary.
        if ids.size:
            yield word, ids.tolist()
    # In settings replies 调 means "adjust" (tiáo), not the default diào.
    for suffix in "到成至为高低大小快慢亮暗":
        yield "调" + suffix, [vocab["t0"], vocab["iao2"], *encode(suffix, vocab)[0, :-1].tolist()]
    # Spell Latin abbreviations in Mandarin. Never pass plain letters to the
    # decoder as if they were phonetic transcriptions of English words.
    names = "诶 比 西 迪 伊 艾弗 吉 艾尺 爱 杰 开 艾勒 艾姆 恩 欧 皮 丘 阿尔 艾丝 提 优 维 达布流 艾克斯 歪 贼德"
    for letter, reading in zip("abcdefghijklmnopqrstuvwxyz", names.split(), strict=True):
        yield letter, encode(reading, vocab)[0, :-1].tolist()
    for char, token in zip(".,!?:;。，！？：；、…", ".,!?:;.,!?:;,.", strict=True):
        yield char, [vocab[token]]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("out", type=Path)
    args = parser.parse_args()
    for name, digest in BALANCED.items():
        check_digest(args.source / name, digest)
    vocab = vocabulary(args.source / "tokens.txt")
    with np.load(args.source / "reference.npz", allow_pickle=False) as data:
        config = {
            "format": "jpet-zipvoice-balanced/1",
            "guidance": float(data["guidance"]),
            "tokens": data["tokens"][0].tolist(),
            "features": base64.b64encode(data["features"].astype("<f4").tobytes()).decode("ascii"),
            "lexicon": dict(lexicon(vocab)),
        }
    args.out.mkdir(parents=True, exist_ok=False)
    for name in BALANCED:
        if name.endswith(".onnx"):
            export_model(args.source / name, args.out)
    package = distribution("pypinyin")
    notice = next(file for file in package.files if file.name == "LICENSE.txt")
    shutil.copyfile(notice.locate(), args.out / "pypinyin-LICENSE.txt")
    shutil.copyfile(Path(__file__).resolve().parents[1] / "resources/models/zipvoice-distill-vocos-joi/NOTICE.txt",
                    args.out / "NOTICE.txt")
    (args.out / "voice.json").write_text(json.dumps(config, ensure_ascii=False, separators=(",", ":")),
                                         encoding="utf-8")
    print(f"Prepared {len(config['lexicon'])} pronunciations in {args.out}")


if __name__ == "__main__":
    main()
