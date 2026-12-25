# CONTEXT.md — ImeAudio 领域术语表

> 纯 glossaries，不含实现细节。更新时机：每当一个术语在 grilling 会话中被确认。

## 录音 (AudioCapture)

- **AudioRecorderService** — 管理麦克风捕获、VAD 分段、频谱可视化的 Qt 服务类。
  不是录音文件（AudioFile），而是实时流式采集。
- **VAD (Voice Activity Detection)** — 语音活动检测。本项目使用 sherpa-onnx
  的 Silero VAD（v6.3，文件 silero_vad_v6.onnx）。用于判断"当前有人在说话"，驱动录音段的开始/结束。
  VAD ≠ ASR：VAD 仅检测有无语音，ASR 负责识别内容。
- **SpeechSegment** — VAD 检测到语音段后，由 `SpeechSegmenter`（连续模式断句器）输出的、
  裁剪好的 PCM 音频块。每个 SpeechSegment 代表一句话(utterance)。
- **切段残留 (leftover)** — 连续说话超过分段上限被强制切开时，切点之后的那段音频。
  它会拼到下一句开头；停止录音时随最后半句一起交出，不会丢。
- **长录音分段 (LongRecording)** — 一段音频超过本地模型单次识别上限时（多见于关掉自动监听后一口气说很久），
  `SherpaManager` 按停顿切开、逐段识别再拼回**一次**听写结果。≠ SpeechSegment：后者每段各出一个结果。
- **PCM (Pulse-Code Modulation)** — 未压缩音频格式。本项目内部统一使用
  16-bit little-endian, 16kHz, mono。外部 API(Groq/Gladia) 需要 WAV 封装。

## 转录 (ASR / SpeechRecognition)

- **ASR (Automatic Speech Recognition)** — 自动语音识别。本项目支持多种后端，
  通过 `AsrBackendKind` 枚举切换。
- **ASR 后端 (Backend)** — 识别引擎的具体实现：
  - `Sherpa` — 本地 onnxruntime (离线或在线流式)
  - `Gemini` — Google Gemini API (音频+文本一体)
  - `Groq` — Groq Whisper API (仅音频)
  - `Gladia` — Gladia API (仅音频)
- **TranscriptionResult** — 一次 ASR 调用的完整结果，包含 `rawText` (原始识别)、
  `finalText` (后处理后)、`errorMsg`。
- **postProcess** — 将 rawText 转为 finalText 的步骤：应用术语替换 + 自动加标点。

## 润色 (Polish / LLMRefinement)

- **Polish** — LLM (Gemini 或 OpenAI-compatible) 对转录文本的优化：去除口语词、
  修正自我修正、结构化整理、按样式重写。
- **AI 引擎 (aiEngine)** — `0 = Gemini`, `1 = OpenAI-compatible (本地/自訂)`, `2 = Ollama (本地)`, `3 = 本地离线翻译 (Bergamot)`, `4 = Open WebUI (只翻译)`。
  影响 API 端点和请求体构造。不是 ASR 后端，是后处理 LLM。`2 = Ollama` 复用 OpenAI-compatible
  的 `/v1/chat/completions` 路径（`isOllama` 标志），仅 base URL 指向本地 Ollama（默认
  `http://localhost:11434`），无需 API key。
- **TextPolishProvider** — 润色后端抽象接口（`src/services/textpolish/`）：`GeminiProvider` 走 Gemini
  `generateContent`，`OpenAiProvider` 走 OpenAI 兼容（含本地 Ollama）。`TextPolishService` 通过
  `createTextPolishProvider(params)` 工厂按 `aiEngine`/`isOllama` 选择实现，共享 prompt 逻辑在
  `TextPolishPrompts`。
- **Style** — 润色的语气风格：`商務正式`, `日常口語`, `簡潔扼要`, `自訂 Prompt`。
  存储为 prompts/*.txt，由 `styleInstruction` 加载。
- **Replace Rules (replaceRules)** — 用户定义的词语替换规则，格式为
  `wrong=>correct` 用分号分隔。用于 postProcess 和 AI prompt 的字典指令。
  ≠ TermsLibrary（terms.tsv）：replaceRules 是手动输入的扁平字符串，
  TermsLibrary 是结构化 TSV 数据库。

- **专用翻译服务** — 本程序为翻译 / 润色单独起的一个 `ollama serve`（`DedicatedOllama`），关掉提示词缓存，
  与用户自己的 Ollama 共用模型目录。≠ 用户的 Ollama：后者是用户安装、自行运行的服务，本程序不改它的设置；
  专用翻译服务用不了时请求仍发给它。
- **纯文字版** — 只登记翻译模型的主模型文件、不带看图部件的派生模型（`imeaudio/text-only:<哈希前缀>`），
  和原模型共用同一份文件。不在模型列表里显示。

## 实时字幕 (Live Caption)

- **Live Caption（实时字幕）** — 说话时在悬浮窗里滚动显示的识别中文字。只显示、不注入前台窗口。
  与"听写结果"是两条通道：字幕走 `LiveCaptionModel`，注入仍走 `WorkflowManager`。
- **StreamingCaptionEngine** — 字幕用的流式识别引擎，自带线程和常驻识别流，产出中间结果（partial）。
  ≠ `SherpaManager`：后者负责正式转录，串行队列。
- **Streaming Companion（流式伴随模型）** — 为某种语言配的小型流式模型，随该语言的主模型一起下载，
  不出现在模型列表里。没有伴随模型的语言，字幕降级为句末才显示。
- **Epoch** — 字幕模型里每切出一句加一；流式引擎的中间结果带着自己的 epoch，不匹配即属于上一句，丢弃。
- **Pending / Final** — 字幕里一句话的状态：Pending（浅色，识别中）→ Final（深色，正式结果已到达）。

## 自动识别语言 (AutoLanguage)

- **自动识别语言模式** — 中文加一门外语（可夹英语）的对话，逐句判断语言并决定译向：中文→英语，外语→中文。
  ≠ 手动选语言：后者整场只用一种识别语言，目标语言固定。自动模式不改写手动选的设置，结果不注入前台窗口。
- **组合 (pair)** — 自动模式的取值：`en`（中文+英语）、`tl`（中文+菲律宾语）、`hi`（中文+印地语）。
- **专用模型** — `tl`、`hi` 组合里除 SenseVoice 外再识别一遍同一句的外语模型。
- **口语提示词** — 自动模式的翻译请求里说明原文是对话中的哪种语言的口语（`RequestParams::spokenLanguage`）；普通模式不说明，仍要求按字面直译。
- **语言标签** — 稿子里原文前的小标记（中 / 英 / 菲 / 印），存盘写作 `[hh:mm:ss tl]`。

## 输出 (Output / Injection)

- **InputInjector** — 将最终文本注入到活动窗口的类。使用 WinAPI 模拟输入。
- **AutoTool.exe** — 项目的可执行文件名。是 ImeAudio 在桌面环境的落地形态。
- **Continuous Mode** — 连续录音模式：VAD 检测到语音自动分段，每次 segment
  立即转录。≠ Manual Mode：手动按键开始/停止一次录音。

## 术语库 (TermsLibrary)

- **TermItem** — 术语条目：`wrong` (错误写法/发音)、`correct` (正确写法)、
  `aliases` (同义词/谐音)、`mode` (all/replace/ai/hotword)、`tags`, `notes`。
- **mode** — "all" 表示所有场合使用；"replace" 表示在 postProcess 中直接替换；
  "ai" 表示传给 LLM 作为字典；"hotword" 表示传给 ASR 热词。一个 TermItem 可以
  同时属于多个 mode。
- **术语同音纠错** — 识别结果里读音与某个术语相同或相近、写法却不同的片段，换成该术语的正确写法。
  ≠ Replace Rules：后者只匹配用户事先写明的错误写法。≠ HotwordSelector：后者在识别前挑热词，不改文字。
- **applyReplaceRules** — 静态方法：解析 `wrong=>correct;...` 字符串，按 wrong
  长度降序排序，占位符法一次性替换，避免二次替换。
- **HotwordSelector** — 按读音从词典里挑出和一句话最相关的热词（services/hotword/）。输入是实时字幕对这句的流式文字，
  不是离线识别结果；只有 Qwen3-ASR 能按句换热词（`OfflineStream::SetOption("hotwords")`），其余模型沿用加载时的全局热词。
  热词是 LLM 提示词的一部分，数量受序列长度限制，见 `HotwordPrompt`。
- **buildAllRules** — 从 TSV 构建 replaceRules + aiVocab + hotwords 三类规则串。

## 性能 (Performance / Resource)

- **资源占用基线 (Resource Baseline)** — CPU/内存的硬性阈值，用于 CI 回归检测。
  例如"待机状态下 ≤ XX MB"。每次 PR 需通过基线检查才合并。
- **Baseline Template** — 针对特定使用场景调校的 ASR/后端参数集合。例如
  "Meeting" (高准确度, 长上下文), "Email" (简洁风格), "CodeComment" (技术词表)。
  用于降低新用户配置门槛。
