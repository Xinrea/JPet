"""Store Piper weights as FP16 and optionally refine the Mandarin waveform."""

import argparse
import json
from pathlib import Path

import numpy as np
import onnx
from onnx import TensorProto, helper, numpy_helper
from scipy.signal import firwin


DECODER_RATE = 22050
HOP = 256
CROSSOVER = 2900


def clarity_kernels():
    # Restore some upper-band detail, except at harmonics of 22050 / 256 Hz.
    # The second FIR compares the same sample within adjacent decoder frames.
    # Fold the shelf gain and the periodic subtraction into one residual kernel.
    highpass = firwin(65, CROSSOVER, fs=DECODER_RATE, pass_zero=False)
    gain = 10 ** (2.5 / 20)
    window = np.hanning(31)
    residual = -0.27 * gain * window / window.sum()
    residual[len(window) // 2] += gain - 1
    return highpass.astype(np.float32), residual.astype(np.float32)


def add_clarity_filter(model):
    """Reduce decoder-frame buzz in the top band without moving the waveform."""
    graph = model.graph
    output = graph.output[0]
    rank = len(output.type.tensor_type.shape.dim)
    if (len(graph.output) != 1 or rank not in (3, 4) or
            output.type.tensor_type.elem_type != TensorProto.FLOAT or
            graph.node[-1].output[0] != output.name):
        raise ValueError("Expected a Piper float waveform with time on the last axis")

    def fir(source, name, taps, dilation):
        weights = taps.reshape([1] * (rank - 1) + [-1])
        graph.initializer.append(numpy_helper.from_array(weights, name + ".weight"))
        # Symmetric padding keeps both duration and phase, including short replies.
        pad = [0] * (rank - 3) + [dilation * (len(taps) // 2)]
        graph.node.append(helper.make_node(
            "Conv", [source, name + ".weight"], [name], pads=pad + pad,
            dilations=[1] * (rank - 3) + [dilation]))
        return name

    highpass, residual = clarity_kernels()
    graph.node[-1].output[0] = "joi.raw"
    high = fir("joi.raw", "joi.high", highpass, 1)
    correction = fir(high, "joi.correction", residual, HOP)
    graph.node.append(helper.make_node("Add", ["joi.raw", correction], [output.name]))
    onnx.checker.check_model(model)


def pack(model):
    graph = model.graph
    casts = []
    for tensor in graph.initializer:
        if tensor.data_type != TensorProto.FLOAT or np.prod(tensor.dims) < 1024:
            continue
        values = numpy_helper.to_array(tensor).astype(np.float16)
        if not np.isfinite(values).all():
            raise ValueError(f"Cannot represent {tensor.name} in FP16")
        # ORT folds these casts at session creation. In particular the decoder
        # still runs in FP32 and needs no half-precision CPU kernels.
        name = tensor.name
        tensor.CopyFrom(numpy_helper.from_array(values, name + ".fp16"))
        casts.append(helper.make_node("Cast", [tensor.name], [name], to=TensorProto.FLOAT))
    if not casts:
        raise ValueError("No FP32 weights to pack")
    nodes = list(graph.node)
    del graph.node[:]
    graph.node.extend(casts + nodes)
    onnx.checker.check_model(model)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("model", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--low-noise", action="store_true",
                        help="Reduce Mandarin sampling variation without changing speaking rate")
    parser.add_argument("--clarity", action="store_true",
                        help="Reduce frame-periodic peaks and lift upper frequencies on the 22050 Hz model")
    args = parser.parse_args()
    config = Path(str(args.model) + ".json")
    destination = Path(str(args.output) + ".json")
    if not config.is_file() or args.output.exists() or destination.exists():
        parser.error("Supply a Piper model with its .onnx.json and a new output path")
    settings = json.loads(config.read_text(encoding="utf-8"))
    if args.low_noise:
        if settings["phoneme_type"] != "pinyin":
            parser.error("The low-noise preset was tuned for Mandarin phoneme models")
        settings["inference"].update(noise_scale=0.25, noise_w=0.12)
    model = onnx.load(args.model)
    pack(model)
    if args.clarity:
        if (settings["phoneme_type"] != "pinyin" or settings["audio"]["sample_rate"] != DECODER_RATE
                or settings.get("hop_length") != HOP):
            parser.error("--clarity requires the 22050 Hz Mandarin model with a 256-sample hop")
        add_clarity_filter(model)
    onnx.save(model, args.output)
    destination.write_text(json.dumps(settings, ensure_ascii=False, indent=2), encoding="utf-8")
    print(f"{args.model.stat().st_size:,} -> {args.output.stat().st_size:,} bytes")


if __name__ == "__main__":
    main()
