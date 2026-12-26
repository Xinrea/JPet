"""Train a compact Mandarin Piper VITS voice from reviewed joi_corpus.py runs."""

import argparse
import csv
import hashlib
import json
import math
from pathlib import Path
import re
import time

from pypinyin import Style, lazy_pinyin

from joi_corpus import RATE


# Piper text mode reads one symbol at a time. Tone digits delimit syllables.
SYMBOLS = "_^$abcdefghijklmnopqrstuvwxyz12345"
CHAOWEN_CONFIG = "b113b4047cd92e1ba0f05c4dedc61d1403d6ac83d0b3bd19fefbc51bd2af68c7"
CHAOWEN_WEIGHTS = "fb886f95b818e23c3325e7efcef1a1b1ab3f0c6aa67e57f79fa107a3f08a19c1"


def phonemes(text):
    if not re.fullmatch(r"[\u4e00-\u9fff]+", text):
        raise ValueError(f"Use spoken Chinese without punctuation: {text!r}")
    syllables = lazy_pinyin(text, style=Style.TONE3, neutral_tone_with_five=True,
                            tone_sandhi=True)
    if len(syllables) != len(text) or not all(re.fullmatch("[a-z]+[1-5]", s) for s in syllables):
        raise ValueError(f"Check pronunciation: {text!r} -> {syllables}")
    return "".join(syllables)


def pinyin_ids(reading, symbols):
    """Piper Mandarin pads syllables, not individual letters or phones."""
    ids = list(symbols["^"])
    syllables = re.findall(r"[a-z]+[1-5]", reading)
    if not syllables or "".join(syllables) != reading:
        raise ValueError(f"Invalid pinyin: {reading!r}")
    for syllable in syllables:
        initial, final, tone = re.fullmatch(r"(zh|ch|sh|[bpmfdtnlgkhjqxrzcswy])?([a-z]+)([1-5])",
                                           syllable).groups()
        for token in (initial or "Ø", final, tone, "_"):
            ids.extend(symbols[token])
    ids.extend(symbols["$"])
    return ids


def check_digest(path, digest):
    with path.open("rb") as handle:
        if hashlib.file_digest(handle, "sha256").hexdigest() != digest:
            raise ValueError(f"Unexpected SHA-256 for {path}")


def examples(corpora, smoke, experimental_scores=None):
    selected = set()
    if experimental_scores:
        with experimental_scores.open(encoding="utf-8", newline="") as handle:
            for row in csv.DictReader(handle):
                if float(row["similarity"]) >= 0.60:
                    selected.add((row["wav"], row["text"]))
    seen = set()
    for corpus in corpora:
        with (corpus / "review.csv").open(encoding="utf-8-sig", newline="") as handle:
            for row in csv.DictReader(handle):
                if smoke:
                    if row["flags"] or row["approved"] not in ("", "yes"):
                        continue
                elif experimental_scores:
                    # Keep automatic candidates separate from human approvals and rejections.
                    if row["approved"] or row["flags"] or (row["wav"], row["text"]) not in selected:
                        continue
                    if float(row["contrast_db"]) < 26 or float(row["end"]) - float(row["start"]) > 8:
                        continue
                elif row["approved"] != "yes":
                    continue
                name = row["wav"]
                if not re.fullmatch(r"[0-9a-f]{16}-\d+\.wav", name):
                    raise ValueError(f"Unexpected clip name: {name!r}")
                if name in seen:
                    continue
                seen.add(name)
                wav = (corpus / "wav" / name).resolve(strict=True)
                yield str(wav), phonemes(row["text"].strip())
                if smoke and len(seen) == 12:
                    return


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("corpora", nargs="+", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--smoke", action="store_true",
                      help="Test two batches on unflagged clips, not a production model")
    mode.add_argument("--experimental-scores", type=Path,
                      help="Experiment only: use speaker-screened, unreviewed recordings")
    parser.add_argument("--accelerator", choices=["cpu", "mps", "cuda", "auto"])
    parser.add_argument("--chaowen", type=Path,
                        help="Fine-tune the pinned Mandarin base (chaowen.ckpt + chaowen.json)")
    parser.add_argument("--freeze-pronunciation", action="store_true",
                        help="Keep the Mandarin text encoder and duration predictor fixed during adaptation")
    parser.add_argument("--epochs", type=int, default=1800)
    parser.add_argument("--batch-size", type=int, default=16)
    parser.add_argument("--resume", action="store_true")
    args = parser.parse_args()
    if args.smoke and args.resume:
        parser.error("Use a fresh directory for a smoke test")
    if args.freeze_pronunciation and not args.chaowen:
        parser.error("--freeze-pronunciation needs the pretrained --chaowen model")
    if args.batch_size < 1 or args.epochs < 1:
        parser.error("Batch size and epoch count must be positive")
    rows = list(examples(args.corpora, args.smoke, args.experimental_scores))
    if len(rows) < 10:
        parser.error("Need at least 10 eligible clips in the requested mode")
    if args.chaowen:
        config_path = args.chaowen.with_suffix(".json")
        check_digest(config_path, CHAOWEN_CONFIG)
        config = json.loads(config_path.read_text(encoding="utf-8"))
        symbol_map = config["phoneme_id_map"]
        rows = [(path, reading, " ".join(map(str, pinyin_ids(reading, symbol_map))))
                for path, reading in rows]
    else:
        symbol_map = {c: [i] for i, c in enumerate(SYMBOLS)}

    import lightning as L
    import torch
    from lightning.pytorch.callbacks import ModelCheckpoint
    from piper_tts.train.vits.dataset import VitsDataModule
    from piper_tts.train.vits.lightning import VitsModel
    try:
        from piper_tts.train.vits import monotonic_align  # noqa: F401
    except ImportError as error:
        parser.error(f"Build Piper's alignment extension first (doc/joi-tts.md): {error}")

    class Progress(L.Callback):
        def on_train_epoch_start(self, trainer, pl_module):
            if args.freeze_pronunciation:
                # Lightning re-enables training mode after validation. Do not
                # add dropout noise to the frozen alignment targets.
                pl_module.model_g.enc_p.eval()
                pl_module.model_g.dp.eval()
            self.start = time.monotonic()

        def on_train_batch_end(self, trainer, pl_module, outputs, batch, batch_idx):
            if trainer.current_epoch == 0 and batch_idx % 5 == 0:
                print(f"First epoch: batch {batch_idx + 1}/{trainer.num_training_batches} "
                      f"after {time.monotonic() - self.start:.1f}s", flush=True)

        def on_train_epoch_end(self, trainer, pl_module):
            metrics = trainer.callback_metrics
            epoch = trainer.current_epoch + 1
            if not all(math.isfinite(float(metrics[k])) for k in ("loss_d", "loss_g", "val_mel")):
                raise RuntimeError(f"Non-finite loss at epoch {epoch}")
            vocoder = f" vocoder={metrics['val_vocoder_mel']:.4f}" if "val_vocoder_mel" in metrics else ""
            print(f"epoch={epoch} steps={trainer.global_step} val_mel={metrics['val_mel']:.4f} "
                  f"seconds={time.monotonic() - self.start:.1f}{vocoder}", flush=True)

    L.seed_everything(42)
    out = args.out
    csv_path = out / "metadata.csv"
    checkpoint = out / "last.ckpt"
    frozen = out / "freeze-pronunciation"
    if args.resume:
        if frozen.exists() != args.freeze_pronunciation:
            parser.error("Resume with the original --freeze-pronunciation setting")
        with csv_path.open(encoding="utf-8", newline="") as handle:
            if rows != list(map(tuple, csv.reader(handle, delimiter="|"))) or not checkpoint.is_file():
                parser.error("Resume needs the original dataset and last.ckpt")
    else:
        out.mkdir(parents=True, exist_ok=False)
        if args.freeze_pronunciation:
            frozen.touch()
        with csv_path.open("x", encoding="utf-8", newline="") as handle:
            csv.writer(handle, delimiter="|").writerows(rows)
    symbols = out / "symbols.json"
    symbols.write_text(json.dumps(symbol_map), encoding="utf-8")
    runtime_config = out / "joi.onnx.json"
    if args.chaowen:
        # Supply precomputed IDs, so training and inference use the same lightweight
        # pinyin frontend without downloading g2pW. Keep Piper's text-mode cache separate.
        runtime_config.write_text(json.dumps(config, ensure_ascii=False, indent=2), encoding="utf-8")
    common = dict(batch_size=2 if args.smoke else args.batch_size,
                  sample_rate=config["audio"]["sample_rate"] if args.chaowen else RATE,
                  num_symbols=config["num_symbols"] if args.chaowen else len(SYMBOLS), num_speakers=1)
    data = VitsDataModule(**common, csv_path=csv_path, cache_dir=out / "cache",
                          config_path=out / "cache/config.json" if args.chaowen else runtime_config,
                          voice_name="joi", espeak_voice="cmn",
                          dataset_type="phoneme_ids" if args.chaowen else "text",
                          phoneme_type="text", phonemes_path=symbols, trim_silence=False,
                          num_workers=0, num_test_examples=3 if args.chaowen else 0, length_bucketing=True)
    if args.chaowen:
        model = VitsModel(**common, use_mrd=True, learning_rate=5e-5, learning_rate_d=2.5e-5,
                          lr_final_ratio=0.25, mos_metric=None)
        if not args.resume:
            check_digest(args.chaowen, CHAOWEN_WEIGHTS)
            base = torch.load(args.chaowen, weights_only=True, map_location="cpu", mmap=True)
            model.load_state_dict(base["state_dict"], strict=True)
            del base
        if args.freeze_pronunciation:
            model.model_g.enc_p.requires_grad_(False)
            model.model_g.dp.requires_grad_(False)
    else:
        model = VitsModel(**common, hidden_channels=128, inter_channels=128, filter_channels=512,
                          n_layers=4, mos_metric=None)
    callbacks = [Progress(), ModelCheckpoint(dirpath=out, monitor="val_mel", mode="min",
                                            save_weights_only=True, filename="best",
                                            enable_version_counter=False)]
    if args.smoke:
        torch.set_num_threads(4)
    else:
        # Full optimizer state is ~655 MiB. Save periodically, not on every batch or
        # only when validation improves. Keep one resumable snapshot.
        callbacks.append(ModelCheckpoint(dirpath=out, filename="last", enable_version_counter=False,
                                         every_n_epochs=10))
    print(f"Training on {len(rows)} clips; experimental={bool(args.experimental_scores)}", flush=True)
    trainer = L.Trainer(
        default_root_dir=out, accelerator=args.accelerator or ("cpu" if args.smoke else "auto"), devices=1,
        max_epochs=1 if args.smoke else args.epochs, limit_train_batches=2 if args.smoke else 1.0,
        num_sanity_val_steps=0, enable_progress_bar=False, logger=False, callbacks=callbacks,
    )
    trainer.fit(model, datamodule=data, ckpt_path=checkpoint if args.resume else None)
    if not args.smoke and trainer.current_epoch % 10:
        trainer.save_checkpoint(checkpoint)
    print(f"{len(rows)} clips, {trainer.global_step} optimizer steps: {trainer.callback_metrics}")


if __name__ == "__main__":
    main()
