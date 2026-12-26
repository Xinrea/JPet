# 语音轮次检测模型

级联语音引擎在本机运行的 ONNX 模型，均取自 [Pipecat](https://github.com/pipecat-ai/pipecat) 随包发布的文件，未作修改。

| 文件 | 来源 | 许可 |
| --- | --- | --- |
| `silero_vad.onnx` | [Silero VAD](https://github.com/snakers4/silero-vad) v5，16 kHz | MIT |
| `smart-turn-v3.2-cpu.onnx` | [Smart Turn](https://github.com/pipecat-ai/smart-turn) v3.2，int8 量化 | BSD-2-Clause |

SHA-256：

```
1a153a22f4509e292a94e67d6f9b85e8deb25b4988682b7e174c65279d8788e3  silero_vad.onnx
2bb026316b14a660486a75b1733cd3fbab8c2fd0314dc9af7be49f8cca967e4f  smart-turn-v3.2-cpu.onnx
```

## 语音识别热词

`sensevoice-hotwords.txt` 随应用分发，每行是一个短语在 SenseVoice `tokens.txt` 中的 token，用空格分隔。
目前只有 `轴 伊`。应用用打过补丁的 sherpa-onnx CTC beam search 识别，beam=8、每 token 热词权重=12；
权重统一定义在 `src/VoiceSpeech.cpp`。增加词条时必须核对模型词表，不能直接粘贴未分词短语或注释。
当前不会加载聊天上下文，也不会将转写中的同音词强行替换；权重过高仍可能误伤普通近音词。

## 轴伊的声音

`zipvoice-distill-vocos-joi/` 是获授权随 JPet 分发的第七版均衡音色，使用轴伊 2026-09 录音素材。
ZipVoice-Distill 预训练权重限非商业使用，详见[来源、修改和许可](zipvoice-distill-vocos-joi/NOTICE.txt)。

- `text_encoder_int8.onnx`、`decoder.onnx`、`vocos.onnx` 和同目录的 `.data` 权重分片必须一起安装，不可改名。
- `voice.json` 含中文发音表、参考片段的音素和声学特征、引导强度；不含原始录音，但特征仍保留音色和语音内容。
- [离线导出说明](../../doc/joi-tts.md)；正常构建直接复制本目录，不需要训练环境。

