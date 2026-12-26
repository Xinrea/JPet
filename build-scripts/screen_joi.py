"""Score experimental training clips offline without changing manual approvals."""

import argparse
import csv
from pathlib import Path
import re

import torch
import torchaudio
from funasr.models.campplus.model import CAMPPlus, extract_feature


def load_audio(path):
    audio, rate = torchaudio.load(str(path))
    return torchaudio.functional.resample(audio.mean(dim=0), rate, 16000)


@torch.inference_mode()
def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--campplus", type=Path, required=True)
    parser.add_argument("--reference", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("corpora", nargs="+", type=Path)
    args = parser.parse_args()
    torch.set_num_threads(3)
    speaker = CAMPPlus()
    speaker.load_state_dict(torch.load(args.campplus, map_location="cpu", weights_only=True))
    speaker.eval()
    reference = speaker(extract_feature([load_audio(args.reference)])[0])
    temp = args.out.with_suffix(".partial")
    if args.out.exists():
        parser.error("Choose a new output file")
    with temp.open("x", encoding="utf-8", newline="") as handle:
        writer = csv.writer(handle)
        writer.writerow(["wav", "text", "similarity"])
        for corpus in args.corpora:
            with (corpus / "review.csv").open(encoding="utf-8-sig", newline="") as source:
                for row in csv.DictReader(source):
                    if row["approved"] or row["flags"]:
                        continue
                    name = row["wav"]
                    if not re.fullmatch(r"[0-9a-f]{16}-\d+\.wav", name):
                        raise ValueError(f"Unexpected clip name: {name!r}")
                    audio = load_audio(corpus / "wav" / name)
                    embedding = speaker(extract_feature([audio])[0])
                    score = torch.cosine_similarity(embedding, reference).item()
                    writer.writerow([name, row["text"], f"{score:.5f}"])
    temp.rename(args.out)


if __name__ == "__main__":
    main()
