# 轴伊单说话人 TTS 训练实验

JPet 使用第七版均衡音色（ZipVoice-Distill 和 Vocos，24 kHz 单声道），前四版 Piper VITS 仅供实验对照。
正常构建直接使用 `resources/models/zipvoice-distill-vocos-joi/`，无需运行本文的训练或导出命令。
除已确认授权的均衡版运行文件外，源录音、切片、转写、权重和检查点都不要提交。下面的 `build/joi-tts/` 已被 Git 忽略，
清理构建目录前要另行备份校对结果、WAV 和检查点。

## 环境

在仓库根目录运行。需要 Python 3.11、uv、ffmpeg、ffplay 和 C 编译器。
已有环境只需 `source build/joi-tts/venv/bin/activate`。以下为 macOS arm64 初始化步骤：

```sh
uv venv --python 3.11 build/joi-tts/venv
source build/joi-tts/venv/bin/activate
uv pip install 'sherpa-onnx==1.13.8' 'numpy==1.26.4' 'soxr==1.2.0' \
  'pypinyin==0.55.0' 'piper-tts[train]==1.9.2' 'torch==2.8.0' 'lightning==2.6.6'

# 该版本的 wheel 有训练代码，但不带训练所需的 Cython 对齐扩展。
(
  set -e
  cd "$VIRTUAL_ENV/lib/python3.11/site-packages/piper_tts/train/vits/monotonic_align"
  curl -fsSL https://raw.githubusercontent.com/OHF-Voice/piper1-gpl/v1.9.2/src/piper_tts/train/vits/monotonic_align/core.pyx -o core.pyx
  echo '79c45161d0e9cba9a1c97b644260885f79eac5d0e982e427c7157a9b1e2e1673  core.pyx' | shasum -a 256 -c -
  python setup.py build_ext --build-lib .
  mkdir -p monotonic_align
  cp piper_tts/train/vits/monotonic_align/core*.so monotonic_align/
  python -c 'from piper_tts.train.vits.monotonic_align import maximum_path'
)
python -B tests/joi_corpus_test.py
```

## 切句、转写与校对

```sh
python -B build-scripts/joi_corpus.py extract \
  --sensevoice "$HOME/Library/Application Support/JPet/models/sensevoice-int8-2025-09-09" \
  --out build/joi-tts/pilot "/Volumes/舰长礼物/202609舰长礼物/202609.mp3"
python -B build-scripts/joi_corpus.py review build/joi-tts/pilot
```

`extract` 可传多个录音，每次指定新目录。用随包 Silero VAD 切出 1.5–11 秒的片段，
SenseVoice 关闭数字规整，保留口语读法；`review.csv` 记录原文件、起止秒数、转写和风险标记。
每段另存为峰值归一化的 PCM16 WAV。只对解码后完全相同的录音去重，不要同时选同一期的不同压制版。
建议整期留出测试素材，不参与训练或调参。

`review` 从尚未决定的片段继续，逐条试听，输入汉字可修正后重听。`y` 保留、`n` 排除、
回车重播、`q` 退出，每次决定后自动保存。不要同时编辑同一份 CSV。
只保留轴伊单人、无配乐音效、无明显混响、无截字且文本完全对应的片段。
`background` 是短时音量对比不足，`clipping` 是疑似削波，`event` 是非纯语音分类，
`speed` 是语速异常，`text` 是转写含非汉字。没有标记也不能证明说话人正确或没有配乐。

## 可选：自动筛选的实验训练

没有人工校对时，可以先做独立实验。用本地 CAMPPlus 对比候选片段和已确认的参考音频，
输出余弦相似度，不修改 `review.csv`。筛选脚本在另一个已有 FunASR 的环境中运行
（实测 Python 3.9、FunASR 1.0.27、torch 和 torchaudio 2.5.1），无需将其安装到 Piper 环境。
`CAMPPLUS` 指向本地 `campplus_cn_common.bin`，`REFERENCE` 指向与随包音色对应的
202609 录音中 258.75–266.944 秒的单人 WAV。`radio` 和 `pilot` 是两个 `extract` 输出目录。

```sh
d=build/joi-tts
"$FUNASR_PYTHON" -B build-scripts/screen_joi.py --campplus "$CAMPPLUS" \
  --reference "$REFERENCE" --out "$d/speaker.csv" "$d/pilot" "$d/radio"
PYTORCH_ENABLE_MPS_FALLBACK=1 "$d/venv/bin/python" -Bu build-scripts/train_joi.py \
  --accelerator mps --experimental-scores "$d/speaker.csv" --epochs 1800 --batch-size 16 \
  --out "$d/experiment-01" "$d/pilot" "$d/radio" > "$d/experiment-01.log" 2>&1
```

实验模式只用尚未审核、无风险标记、相似度至少 0.60、短时音量对比至少 26 dB、最长 8 秒且
转写与打分时相同的片段。阈值是本批素材的经验选择，不保证音色一致或转写正确。实验权重
不得当作正式模型。`--accelerator mps` 要求系统能访问 Apple GPU，不会静默改用纯 CPU。

## 中文预训练微调（第二版）

第一版从零开始训练，回识别时即使绕过文字直接重建录音也有明显错读。第二版使用
[Chaowen medium](https://huggingface.co/datasets/rhasspy/piper-checkpoints/blob/f16dcde7404c7b4ffe45f919b1c25cd62f14b1b1/zh/zh_CN/chaowen/medium/MODEL_CARD)
的中文音素和多分辨率频谱判别器（MRD）。模型卡标注中文数据集为 CC0，底模基于 Hi-Fi TTS 92，
发布前仍需核对底模和音色授权。下载只涉及公开的预训练权重及配置，录音不上传。

```sh
d=build/joi-tts
base=https://huggingface.co/datasets/rhasspy/piper-checkpoints
path=f16dcde7404c7b4ffe45f919b1c25cd62f14b1b1/zh/zh_CN/chaowen/medium
curl -fsSL "$base/raw/$path/config.json" -o "$d/chaowen.json"
curl -fsSL "$base/resolve/$path/epoch%3D1999-step%3D88000.ckpt" -o "$d/chaowen.ckpt"
PYTORCH_ENABLE_MPS_FALLBACK=1 "$d/venv/bin/python" -Bu build-scripts/train_joi.py \
  --chaowen "$d/chaowen.ckpt" --accelerator mps --experimental-scores "$d/speaker.csv" \
  --epochs 100 --batch-size 16 --out "$d/experiment-02" "$d/pilot" "$d/radio" \
  > "$d/experiment-02.log" 2>&1
```

脚本校验两个文件的 SHA-256，严格匹配预训练权重，不恢复底模的优化器。训练和探针共用
`pinyin_ids`：每个音节按声母、韵母、声调、间隔编码（零声母用 `Ø`），不下载 g2pW。
训练保留底模的 22,050 Hz，试听时重采样为 24 kHz，不能仅改 WAV 头。日志中 `vocoder`
是三条留出录音整句重建的 mel 误差，不涉及文本预测。该值、回识别和音色相似度应分开看。

**固定发音模块对照**：在上面的微调命令中加 `--freeze-pronunciation`，输出改用
`experiment-03`。此模式锁定预训练的文本编码器和时长预测器（包括停用这两部分的 dropout），
只让其余模块学习音色和声学差异。必须从预训练模型开始，而不是训练后再换回原始发音权重。
续训时同样要带该选项。比较时保持语料、采样参数和测试句子一致。

## 试跑、训练与导出

```sh
# 两个 CPU 批次，只检查流程。可用未校对且没有标记的片段，不能用来评价声音。
python -B build-scripts/train_joi.py --smoke --out build/joi-tts/smoke build/joi-tts/pilot

# 正式训练只读取 approved=yes 的行。多批次语料目录以空格分隔。
python -B build-scripts/train_joi.py --out build/joi-tts/run1 build/joi-tts/pilot build/joi-tts/radio
# 保持数据、路径及训练参数不变，原命令加 --resume 从 last.ckpt 继续。

cd build/joi-tts/run1  # 验证流程时换成 smoke
python -m piper_tts.train.export_onnx --checkpoint best.ckpt --output-file joi.onnx
cd ../../..
python -B build-scripts/probe_joi.py build/joi-tts/run1/joi.onnx \
  --sensevoice "$HOME/Library/Application Support/JPet/models/sensevoice-int8-2025-09-09" \
  --out build/joi-tts/run1/replies
```

第二版导出时把 `run1` 替换为 `experiment-02`。保留原始 FP32 模型，可另存半精度权重版本：

```sh
p=build/joi-tts/experiment-02
python -B build-scripts/pack_joi.py "$p/joi.onnx" "$p/joi-small.onnx"
python -B build-scripts/probe_joi.py "$p/joi-small.onnx" \
  --sensevoice "$HOME/Library/Application Support/JPet/models/sensevoice-int8-2025-09-09" \
  --out "$p/packed-replies"
```

`pack_joi.py` 只压缩大权重，加载后仍用 FP32 计算，不承诺节省运行时内存。
对固定发音模块的中文模型，可给 `pack_joi.py` 加 `--low-noise` 另存一份试听版本：
在输出配置中将 `noise_scale` 从 0.5 降到 0.25，时长噪声 `noise_w` 从 0.333 降到 0.12，
语速不变。这会减少合成的随机变化，不是对录音进行降噪，需试听确认没有牺牲清晰度。
探针读取同名 `.onnx.json`，把六句固定回复合成为本机 WAV，打印实时率（RTF）和
SenseVoice 回识别结果。可加 `--utmos <utmos22_strong.onnx>` 使用本地
[UTMOS22](https://huggingface.co/OpenVoiceOS-Model-Exports/utmos-onnx/tree/417c324a2fbdaea0ed5db3c719ff108e18b8f019)
估算自然度，加 `--campplus <3dspeaker_speech_campplus_sv_zh-cn_16k-common.onnx> --reference "$REFERENCE"`
用 [sherpa-onnx 的 CAMPPlus](https://github.com/k2-fsa/sherpa-onnx/releases/tag/speaker-recongition-models)
比较参考音色。这个 ONNX 实现与筛选脚本的 FunASR 前处理有差别，不能直接混用分数。
生成含随机采样。最终对照用 `--extended --repeat 3`，在原六句之外再加六句日常回复，
每个模型共合成 36 条。指标仅供同组句子横向比较，不能证明没有电音或音色与本人相符。

## 第三版的电音与清晰度对照

固定发音版的输出在解码帧频（22,050 / 256 ≈ 86.13 Hz）的整数倍上有窄峰。
`--clarity` 在输出端加两个对称 FIR：分离 2.9 kHz 以上的频段，按一帧的间距提取重复分量，
抑制这些分量并将其余高频提升约 2.5 dB。滤波在模型内、重采样之前进行，不改训练权重，
不增加整句长度。与所有候选版本一样，播放前仍需峰值归一化。此选项默认关闭。

```sh
d=build/joi-tts
p="$d/experiment-03"
python -B build-scripts/pack_joi.py --low-noise --clarity "$p/joi.onnx" "$p/joi-clear.onnx"
python -B build-scripts/compare_joi.py "$p/low-noise" --out "$p/compare-clear"
```

`compare_joi.py` 读取同一批原始试听 WAV，不再调用合成器。每句先播原版 A，再播等均方根
音量的 B。离线对照要把修正分量转换回播放采样率，与直接在模型内滤波有少量重采样差异。
可选的 C 仅用于试听：用 [Vocos](https://huggingface.co/charactr/vocos-mel-24khz) 重建高频，
保留原始低频，不随 JPet 或 `joi-clear.onnx` 分发。

```sh
uv pip install 'torchaudio==2.8.0' 'vocos==0.1.0'
curl -fsSL https://huggingface.co/charactr/vocos-mel-24khz/resolve/0feb3fdd929bcd6649e0e7c5a688cf7dd012ef21/pytorch_model.bin -o "$d/vocos.bin"
python -B build-scripts/compare_joi.py "$p/low-noise" --vocos "$d/vocos.bin" --out "$p/compare-high"
```

## 只训练波形解码器（第四版实验）

B、C 两种后处理在试听中没有明显改善。下一轮从第三版低噪声模型的 `best.ckpt`
（第 87 轮）开始，不叠加后处理。用 `pilot` 的同一批参考音色录音，避免混入不同期电台
的底噪；在本轮留出 10 条做验证。它们可能用于过之前的整模型训练，不是独立测试集。

```sh
d=build/joi-tts
p="$d/experiment-04"
PYTORCH_ENABLE_MPS_FALLBACK=1 "$d/venv/bin/python" -Bu build-scripts/tune_joi_decoder.py \
  "$d/experiment-03/best.ckpt" "$d/pilot" --experimental-scores "$d/speaker.csv" \
  --out "$p" --steps 1000 --batch-size 6 --device mps
"$d/venv/bin/python" -B build-scripts/compare_joi.py "$d/experiment-03" \
  --decoder "$p/decoder.pt" --out "$p/comparison"
afplay "$p/comparison/decoder-ab.wav"
```

只缓存一次冻结编码器的均值和标准差。每个训练片段包含左右各 4 帧上下文，在中间 48 帧上
用三种窗口的频谱误差、特征匹配和对抗损失训练。每 50 步用固定的验证片段比较频谱误差，
保留最低误差的 `decoder.pt`（含第 0 步对照）。结束时将其写进原检查点副本，供 Piper
正常导出。这个 `best.ckpt` 只用于导出，不保存本轮判别器和优化器，不是续训快照。

`decoder-ab.wav` 对 12 条回复逐句先播旧版再播新版。每句只运行一次文本、时长和声学预测，
再把同一份特征交给两个解码器，匹配音量。`before/` 和 `after/` 留存各句。
验证误差下降并不等价于电音消失，是否采用仍取决于试听。

## 约 100 MB 的本地中文试听（第五版）

**只供本地非商业评估**。[ZipVoice 模型卡](https://huggingface.co/k2-fsa/ZipVoice#4-license)
标明预训练权重为 CC-BY-NC，不是仓库代码的 Apache-2.0。参考特征也保留了说话人的声音和原话，
本次只确认第七版均衡音色随 JPet 非商业分发；不要发布实验试听包或上传录音。

这一路不再训练 Piper。文本编码器用上游 INT8，流匹配解码器的矩阵权重按 64 个元素一组量化
为 INT4，其余大浮点权重用 FP16 存储。Vocos 直接从 100 维声学特征生成 24 kHz 波形，
不是在 Piper 输出上做高频修补。逆短时傅里叶变换和窗函数归一化都在 ONNX 内。

在上面的 Python 3.11 环境中：

```sh
uv pip install 'onnx==1.24.0' 'onnxruntime==1.32.0' 'onnx-ir==1.2.0' \
  'torchaudio==2.8.0' 'vocos==0.1.0'
d=build/joi-tts
src="$d/zip-source"
mkdir -p "$src"
url=https://huggingface.co/k2-fsa/ZipVoice/resolve/889dd609a42f0de9cf9aac335eae42677becb1b9/zipvoice_distill
for name in fm_decoder.onnx text_encoder_int8.onnx tokens.txt; do
  curl -fsSL "$url/$name" -o "$src/$name" || exit 1
done
curl -fsSL https://huggingface.co/charactr/vocos-mel-24khz/resolve/0feb3fdd929bcd6649e0e7c5a688cf7dd012ef21/pytorch_model.bin -o "$d/vocos.bin"
# 从第一版 pilot 切片取前三秒多，截止在「机器」后的停顿。也可改用其他单声道录音和对应转写。
ffmpeg -nostdin -v error -i "$d"/pilot/wav/*-4140000.wav -t 3.36 "$src/short.wav"
python -B build-scripts/zipvoice_joi.py --source "$src" --vocos "$d/vocos.bin" \
  --reference "$src/short.wav" --transcript '令人惊讶的是实现愿望的机器' \
  --out "$d/experiment-05" --archive "$d/joi-zipvoice-local.zip"
python -B build-scripts/probe_joi.py "$d/experiment-05" --steps 8 --extended --repeat 3 \
  --sensevoice "$HOME/Library/Application Support/JPet/models/sensevoice-int8-2025-09-09" \
  --out "$d/zip-eval-8"
```

脚本校验上游权重和词表的 SHA-256，`--archive` 只计算本地传输包大小，包含三个 ONNX、字音词表、
参考特征和 pypinyin 代码及字典；不含训练工具、Python 解释器、已有 ONNX Runtime 或评测用模型。
探针直接读取目录。`--steps 4` 可以比较低延迟方案；随机种子按句子序号固定。
Python 探针只支持已规范化的短中文句子。客户端另有数字改写、拼读字母、分段和打断逻辑；
实际速度请用[原生探针](voice-chat.md#验证)测量。

## 固定参考音色的偏置微调（第六版实验）

沿用第五版的非商业评估限制和同一段参考录音。只更新流匹配解码器中能与本地 ONNX
按名称、形状、存储精度和值匹配的偏置，不训练文本编码器、主矩阵和 Vocos。
训练用上游浮点权重，回写时只替换量化模型中对应的偏置，不给客户端增加模型文件。
训练代码需要上游 Python 源码，推理和原有 `probe_joi.py` 不需要。

```sh
set -e
d=build/joi-tts
src="$d/zip-source"
uv pip install 'safetensors==0.8.0'
rev=2f7326fbfe999a3ad179e3f1af82a424d4a62819
curl -fsSL "https://codeload.github.com/k2-fsa/ZipVoice/tar.gz/$rev" -o "$src/zipvoice.tar.gz"
echo "d0f04e4534f91b533f22cd52723855ff782aa5ff400e99a56a0726ca16e455bb  $src/zipvoice.tar.gz" | shasum -a 256 -c -
mkdir -p "$src/upstream"
tar -xzf "$src/zipvoice.tar.gz" -C "$src/upstream" --strip-components=1 \
  "ZipVoice-$rev/zipvoice" "ZipVoice-$rev/LICENSE"
url=https://huggingface.co/k2-fsa/ZipVoice/resolve/889dd609a42f0de9cf9aac335eae42677becb1b9/zipvoice_distill
for name in model.json model.safetensors; do
  curl -fsSL "$url/$name" -o "$src/$name"
done
# 使用更小的非对称量化组，减少压缩对说话人特征的影响。
python -B build-scripts/zipvoice_joi.py --source "$src" --vocos "$d/vocos.bin" \
  --reference "$src/short.wav" --transcript '令人惊讶的是实现愿望的机器' \
  --fine-blocks --out "$d/zip-base-32"
PYTHONPATH="$src/upstream" python -Bu build-scripts/tune_zipvoice_joi.py \
  "$d/zip-base-32" "$d/pilot" --source "$src" --vocos "$d/vocos.bin" \
  --experimental-scores "$d/speaker.csv" --exclude 3af6398a1dd86588-4140000.wav \
  --exclude 3af6398a1dd86588-12616672.wav --steps 100 --strength 0.45 --guidance 4.5 \
  --out "$d/experiment-06-timbre"
python -B build-scripts/probe_joi.py "$d/experiment-06-timbre" --steps 8 --extended --repeat 3 \
  --sensevoice "$HOME/Library/Application Support/JPet/models/sensevoice-int8-2025-09-09" \
  --out "$d/zip-eval-6"
python -B build-scripts/compare_joi.py "$d/zip-eval-8" --candidate "$d/zip-eval-6" \
  --out "$d/compare-05-06"
```

第一项 `--exclude` 排除参考音频所在的完整切片，第二项排除仅通过 FunASR 筛选、未通过
ONNX 筛选的另一条，使上述 `speaker.csv` 复现本轮用 ONNX 筛选所得的 117 条。自动筛选仍需
`--experimental-scores`，不传则只用人工确认的行。只保留 1.8–6 秒、音量对比至少 30 dB
的素材，留出 8 条，用相同的噪声和时间点每 50 步验证一次。验证损失包括未微调的第 0 步，
只用于筛选候选，不能当作音色相似度。最终应在量化后的实际模型上用相同台词及种子比较。
`--strength` 控制回写的偏置变化比例，`--guidance` 存到新目录的 `reference.npz`，旧版无此字段时
仍使用 3.0。`probe_joi.py --reference` 也可传同一说话人的 WAV 目录；各句等权聚合，比较时
不要混用不同参考集的相似度。`voice-ab.wav` 按句先播放第五版，再播放候选版，匹配均方根音量但保留原语速。

## 音色强度对照（第七版实验）

在第六版同一份 `zip-base-32`、训练切片和参考特征上比较三个方案。保留上节训练命令的输入，
只替换以下选项，勿把已微调的 `experiment-06-timbre` 当作训练底模：

```sh
# 分层方案：同一次 100 步微调，前几层保留更多底模特征，后几层保留更多音色变化。
--steps 100 --strength 0.45 --stage-strengths 0.30 0.40 0.50 0.65 0.75 --guidance 4.7 --out "$d/experiment-07-late"
# 延长训练对照：所有层使用同一比例。
--steps 200 --strength 0.55 --guidance 4.5 --out "$d/experiment-07-long"
# 均衡版：和延长训练版的参数相同，只在推理时加强引导。
--steps 200 --strength 0.55 --guidance 5 --out "$d/experiment-07-balanced"
```

`--stage-strengths` 的五个比例依次作用于 `fm_decoder.encoders.0` 到 `.4` 的偏置，
其余可训练偏置仍用 `--strength`。不传分层选项时保持原有的单一比例。试听包不需要额外权重。
所有方案均沿用 ZipVoice 预训练权重的非商业限制。对照时保持文本、种子、解码步数相同；
用没有参与微调的真人录音做主要参考，第三版合成录音只作为偏好的辅助参照。

除原有的 `--extended --repeat 3` 外，`--timbre-check` 用另外 12 句带有停顿、语气词的
日常对话复测，种子从 9500 开始。以下命令在两个目录生成配对 WAV，不改变原来的样音：

```sh
d=build/joi-tts
for model in experiment-06-timbre experiment-07-balanced; do
  python -B build-scripts/probe_joi.py "$d/$model" --steps 8 --timbre-check \
    --sensevoice "$HOME/Library/Application Support/JPet/models/sensevoice-int8-2025-09-09" \
    --out "$d/$model-check"
done
python -B build-scripts/compare_joi.py "$d/experiment-06-timbre-check" \
  --candidate "$d/experiment-07-balanced-check" --out "$d/compare-06-07"
```

## 导出随包均衡版

在上述 Python 环境中，使用试听确认过的原始文件和全新的输出目录：

```sh
d=build/joi-tts
python -B build-scripts/export_balanced_voice.py "$d/experiment-07-balanced" "$d/balanced-export"
diff -qr "$d/balanced-export" resources/models/zipvoice-distill-vocos-joi
```

导出脚本先校验五个输入的 SHA-256，再将大权重写成 ONNX 标准外部数据分片，
将 pypinyin 的词组和单字转换为音素 ID，并打包参考特征和许可说明。分片不能与其他版本混用。
换模型时需重新试听、核实授权、更新摘要及随包说明，再验证客户端实际合成。

## Piper 训练和接入注意事项

正式训练默认 1800 轮、批量 16，建议在有训练加速器的本地机器上执行。
每轮输出耗时和 `val_mel`，每 10 轮及正常结束时保存可续训的 `last.ckpt`。
`best.ckpt` 只保存验证集 `val_mel` 最低的权重，供导出。该指标不能代替真人试听。
未指定 `--chaowen` 时仍使用第一版的 `pypinyin` 带声调拼音，Piper `text` 模式逐字符编码；
不能直接把汉字交给模型。接入 JPet 还需在客户端复现中文读音处理、验证多音字和中英混读，
对照现有模型评估音色、可懂度、首句延迟和打断，再决定是否替换。无需把训练环境装进应用。
