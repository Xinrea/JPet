"""Run with the offline voice-training environment, not the application build."""

import csv
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

import numpy as np
import onnx
import onnxruntime as ort
from onnx import TensorProto, helper, numpy_helper

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "build-scripts"))
from compare_joi import clarity, matched_pair
from joi_corpus import FIELDS, RATE, quality, review
from pack_joi import add_clarity_filter, pack
from probe_joi import speaker_reference, syllable_similarity
from train_joi import examples, phonemes, pinyin_ids
from zipvoice_joi import ZipVoice, encode, vocabulary


class CorpusTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.corpus = Path(tmp.name)
        (self.corpus / "wav").mkdir()
        with (self.corpus / "review.csv").open("w", encoding="utf-8", newline="") as handle:
            writer = csv.DictWriter(handle, fieldnames=FIELDS)
            writer.writeheader()
            for i, flags in enumerate(["", "background", "", ""]):
                name = f"0123456789abcdef-{i}.wav"
                (self.corpus / "wav" / name).touch()
                writer.writerow(dict(wav=name, text="大家好", flags=flags,
                                     contrast_db=31, start=0, end=2))

    def test_review_is_resumable_and_training_requires_approval(self):
        self.assertEqual(list(examples([self.corpus], False)), [])
        with patch("joi_corpus.subprocess.run") as play:
            with patch("builtins.input", side_effect=["轴伊", "y", "n", "n", "q"]):
                review(self.corpus)
            play.reset_mock()
            with patch("builtins.input", return_value="q"):
                review(self.corpus)
            self.assertEqual(play.call_count, 1)
            self.assertTrue(play.call_args.args[0][-1].endswith("-3.wav"))
        rows = list(examples([self.corpus, self.corpus], False))
        self.assertEqual([p for _, p in rows], ["zhou2yi1"])
        self.assertEqual(len(list(examples([self.corpus], True))), 2)

    def test_screened_experiment_cannot_approve_or_override_reviews(self):
        scores = self.corpus / "speaker.csv"
        with scores.open("w", encoding="utf-8", newline="") as handle:
            writer = csv.writer(handle)
            writer.writerow(["wav", "text", "similarity"])
            for i in range(4):
                writer.writerow([f"0123456789abcdef-{i}.wav", "你好" if i == 2 else "大家好",
                                 0.59 if i == 3 else 0.8])
        self.assertEqual(len(list(examples([self.corpus], False, scores))), 1)
        self.assertEqual(list(examples([self.corpus], False)), [])
        with patch("joi_corpus.subprocess.run"), patch("builtins.input", side_effect=["n", "q"]):
            review(self.corpus)
        self.assertEqual(list(examples([self.corpus], False, scores)), [])

    def test_transcription_cannot_silently_drop_symbols(self):
        for bad in ("", "一二3", "试一下。", "B站"):
            with self.assertRaises(ValueError):
                phonemes(bad)
        self.assertEqual(phonemes("你好"), "ni2hao3")

    def test_mandarin_pads_once_per_syllable(self):
        symbols = {"^": [1], "$": [2], "_": [0], "zh": [18], "ou": [33],
                   "2": [65], "Ø": [3], "an": [34], "1": [64]}
        self.assertEqual(pinyin_ids("zhou2an1", symbols), [1, 18, 33, 65, 0, 3, 34, 64, 0, 2])
        for bad in ("", "zhou2?", "zhou2an", "zhou6"):
            with self.assertRaises(ValueError):
                pinyin_ids(bad, symbols)
        with self.assertRaises(KeyError):
            pinyin_ids("zhong1", symbols)

    def test_zipvoice_mandarin_uses_tagged_initial_and_toned_final(self):
        tokens = self.corpus / "tokens.txt"
        tokens.write_text(" \t3\n.\t10\nw0\t351\nan3\t171\nan1\t169\n", encoding="utf-8")
        vocab = vocabulary(tokens)
        self.assertEqual(vocab[" "], 3)
        for text in ("晚安", "晚安。"):
            self.assertEqual(encode(text, vocab).tolist(), [[351, 171, 169, 10]])
        for text in ("", "。", "晚安2", "hello", "你好"):
            with self.assertRaises(ValueError):
                encode(text, vocab)

    def test_zipvoice_discards_prompt_before_vocoding(self):
        voice = ZipVoice.__new__(ZipVoice)
        voice.vocab = {"w0": 351, "an3": 171, "an1": 169, ".": 10}
        voice.prompt = np.ones((1, 300, 100), dtype=np.float32)
        voice.tokens = np.ones((1, 30), dtype=np.int64)
        voice.guidance = 4.5
        voice.encoder, voice.decoder, voice.vocoder = Mock(), Mock(), Mock()
        condition = np.zeros((1, 390, 100), dtype=np.float32)
        voice.encoder.run.return_value = [condition]
        voice.decoder.run.return_value = [np.ones_like(condition)]
        voice.vocoder.run.return_value = [np.ones((1, 512), dtype=np.float32)]
        voice.synthesize("晚安", seed=42, steps=4)
        self.assertEqual(voice.decoder.run.call_count, 4)
        self.assertEqual(float(voice.decoder.run.call_args.args[1]["guidance_scale"]), 4.5)
        self.assertAlmostEqual(float(voice.encoder.run.call_args.args[1]["speed"]), 340 / 390)
        speech = voice.decoder.run.call_args.args[1]["speech_condition"]
        np.testing.assert_array_equal(speech[:, :300], voice.prompt)
        np.testing.assert_array_equal(speech[:, 300:], 0)
        self.assertEqual(voice.vocoder.run.call_args.args[1]["mel"].shape, (1, 100, 90))

    def test_voice_adaptation_only_updates_matching_decoder_biases(self):
        import torch
        from tune_zipvoice_joi import matched_biases, save_biases

        network = torch.nn.Module()
        network.fm_decoder = torch.nn.Linear(2, 2)
        network.requires_grad_(False)
        bias = network.fm_decoder.bias
        name = "fm_decoder.bias.fp16"
        params = [numpy_helper.from_array(bias.numpy().astype(np.float16), name),
                  numpy_helper.from_array(network.fm_decoder.weight.numpy(), "fm_decoder.weight")]
        model = helper.make_model(helper.make_graph([], "bias-test", [], [], params))
        selected = matched_biases(network, model.graph)
        self.assertEqual(list(selected), [name])
        self.assertFalse(network.fm_decoder.weight.requires_grad)
        with torch.no_grad():
            bias.add_(0.125)
        output = self.corpus / "decoder.onnx"
        save_biases(model, selected, output)
        updated, unchanged = onnx.load(output).graph.initializer
        np.testing.assert_array_equal(numpy_helper.to_array(updated), bias.detach().numpy().astype(np.float16))
        self.assertEqual(unchanged, params[1])
        with self.assertRaises(ValueError):
            matched_biases(network, helper.make_graph([], "different", [], [], params))

    def test_voice_adaptation_large_activations_have_finite_gradients(self):
        import torch
        from tune_zipvoice_joi import StableProjection

        for activation, shift, offset in (("SwooshL", 4, 0.035), ("SwooshR", 1, 0.313261687)):
            layer = torch.nn.Linear(1, 1)
            layer.activation = activation
            x = torch.tensor([[-1000.0], [0.0], [1000.0]], requires_grad=True)
            result = StableProjection(layer)(x)
            expected = layer(torch.logaddexp(torch.zeros_like(x), x - shift) - 0.08 * x - offset)
            torch.testing.assert_close(result, expected)
            result.sum().backward()
            self.assertTrue(torch.isfinite(x.grad).all())

    def test_stage_strengths_only_override_the_corresponding_decoder_stage(self):
        import torch
        from tune_zipvoice_joi import save_biases

        names = ["fm_decoder.out_proj.bias"] + [
            f"fm_decoder.encoders.{i}.layers.0.norm.bias.fp16" for i in range(5)]
        initial = [numpy_helper.from_array(np.array([1], dtype=np.float16), name) for name in names]
        model = helper.make_model(helper.make_graph([], "stage-test", [], [], initial))
        learned = {name: torch.tensor([3.0]) for name in names}
        path = self.corpus / "stages.onnx"
        save_biases(model, learned, path, strength=0.125, stage_strengths=[0, 0.25, 0.5, 0.75, 1])
        result = [numpy_helper.to_array(t).item() for t in onnx.load(path).graph.initializer]
        self.assertEqual(result, [1.25, 1, 1.5, 2, 2.5, 3])
        del learned[names[-1]]
        with self.assertRaises(ValueError):
            save_biases(model, learned, path, stage_strengths=[1] * 5)

    def test_tone_sensitive_probe(self):
        self.assertEqual(syllable_similarity("读书", "读输。"), 1)
        self.assertEqual(syllable_similarity("轴伊", "周一"), 0.5)
        self.assertEqual(syllable_similarity("好呀", ""), 0)

    def test_speaker_reference_gives_short_and_long_clips_equal_weight(self):
        import wave

        directory = self.corpus / "reference"
        directory.mkdir()
        with self.assertRaises(ValueError):
            speaker_reference(None, directory)
        for count in (16000, 48000):
            with wave.open(str(directory / f"{count}.wav"), "wb") as handle:
                handle.setparams((1, 2, 16000, 0, "NONE", "not compressed"))
                handle.writeframes(bytes(count * 2))
        with patch("probe_joi.embedding", side_effect=[np.array([1, 0]), np.array([0, 1])]):
            np.testing.assert_allclose(speaker_reference(None, directory), np.ones(2) / np.sqrt(2))

    def test_packing_preserves_float_io_and_small_parameters(self):
        weight = np.linspace(-1, 1, 1024, dtype=np.float32)
        graph = helper.make_graph(
            [helper.make_node("Mul", ["input", "weights"], ["product"]),
             helper.make_node("Add", ["product", "bias"], ["output"])],
            "packing",
            [helper.make_tensor_value_info("input", TensorProto.FLOAT, [1024])],
            [helper.make_tensor_value_info("output", TensorProto.FLOAT, [1024])],
            [numpy_helper.from_array(weight, "weights"), numpy_helper.from_array(weight[:1], "bias")],
        )
        model = helper.make_model(graph, opset_imports=[helper.make_opsetid("", 15)], ir_version=8)
        pack(model)
        self.assertEqual(model.graph.initializer[1].data_type, TensorProto.FLOAT)
        session = ort.InferenceSession(model.SerializeToString(), providers=["CPUExecutionProvider"])
        result, = session.run(None, {"input": np.ones_like(weight)})
        np.testing.assert_allclose(result, weight + weight[0], atol=0.00025)

    def test_clarity_preserves_timing_and_suppresses_high_frame_harmonics(self):
        for rank in (3, 4):
            shape = [1] * (rank - 1) + ["time"]
            graph = helper.make_graph(
                [helper.make_node("Identity", ["input"], ["output"])], "waveform",
                [helper.make_tensor_value_info("input", TensorProto.FLOAT, shape)],
                [helper.make_tensor_value_info("output", TensorProto.FLOAT, shape)])
            model = helper.make_model(graph, opset_imports=[helper.make_opsetid("", 15)], ir_version=8)
            add_clarity_filter(model)
            session = ort.InferenceSession(model.SerializeToString(), providers=["CPUExecutionProvider"])

            def filtered(x):
                samples = x.astype(np.float32).reshape([1] * (rank - 1) + [-1])
                result, = session.run(None, {"input": samples})
                self.assertEqual(result.shape, samples.shape)
                return result.ravel()

            np.testing.assert_array_equal(filtered(np.zeros(173)), 0)
            impulse = np.zeros(16384)
            impulse[8192] = 1
            response = filtered(impulse)
            self.assertEqual(np.argmax(response), 8192)
            spectrum = np.abs(np.fft.rfft(response))
            # At 22,050 Hz the 52nd decoder-frame harmonic is ~4,479 Hz.
            harmonic = 52 * len(impulse) // 256
            np.testing.assert_allclose(spectrum[:1000], 1, atol=0.005)
            self.assertLess(spectrum[harmonic], 1)
            self.assertGreater(spectrum[harmonic + 32], 1.25)

    def test_comparison_preserves_length_alignment_and_level(self):
        audio = np.zeros(RATE + 7, dtype=np.float32)
        audio[RATE // 2] = 0.99
        a, b = matched_pair(audio, clarity(audio))
        self.assertEqual(a.shape, b.shape)
        self.assertEqual(np.argmax(a), np.argmax(b))
        self.assertAlmostEqual(np.linalg.norm(a), np.linalg.norm(b), places=5)
        self.assertLess(max(np.max(np.abs(a)), np.max(np.abs(b))), 1)

    def test_two_voices_match_loudness_without_changing_tempo(self):
        a, b = matched_pair(np.full(300, 0.2), np.full(600, 0.4))
        self.assertEqual((len(a), len(b)), (300, 600))
        self.assertAlmostEqual(np.mean(a ** 2), np.mean(b ** 2))
        with self.assertRaises(ValueError):
            matched_pair(a, np.zeros_like(b))

    def test_decoder_crop_keeps_context_out_of_target(self):
        import torch
        from tune_joi_decoder import CONTEXT, FRAMES, HOP, batch, decode

        samples = torch.arange((FRAMES + 2 * CONTEXT + 6) * HOP, dtype=torch.float32)
        latent = samples.reshape(-1, HOP).T
        inputs, target = batch([(samples, latent, torch.ones_like(latent))], "cpu", validation=True)
        self.assertEqual(inputs.size(-1), FRAMES + 2 * CONTEXT)
        self.assertEqual(target.size(-1), FRAMES * HOP)
        result = decode(lambda z: z.transpose(1, 2).reshape(1, 1, -1), inputs)
        torch.testing.assert_close(result, target)

    def test_decoder_loss_is_finite_on_quiet_segments(self):
        import torch
        from tune_joi_decoder import spectral_loss

        quiet = torch.zeros(1, 1, 4096)
        self.assertEqual(spectral_loss(quiet, quiet).item(), 0)
        prediction = torch.zeros_like(quiet)
        prediction[..., 2048] = 0.1
        prediction.requires_grad_(True)
        loss = spectral_loss(prediction, quiet)
        self.assertGreater(loss.item(), 0)
        loss.backward()
        self.assertTrue(torch.isfinite(prediction.grad).all())

    def test_flags(self):
        audio = np.ones(2 * RATE, dtype=np.float32)
        _, flags = quality(audio, "123", "<|Music|>")
        self.assertEqual(set(flags.split(",")), {"background", "clipping", "event", "text", "speed"})
        audio[:RATE // 2] = 0
        _, flags = quality(audio * 0.3, "今天天气怎么样", "<|Speech|>")
        self.assertEqual(flags, "")


if __name__ == "__main__":
    unittest.main()
