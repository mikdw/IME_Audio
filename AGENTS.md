# AGENTS.md — ImeAudio 编码约定

Qt6 桌面语音输入法（Windows / macOS / Linux）。领域术语见 [CONTEXT.md](CONTEXT.md)，设计决策见 [docs/adr/](docs/adr/)。
新增代码必须贴合现有风格；下面每条都来自项目里已有的做法。

## 界面（UI）

- **标签页/页面写在 [src/app/MainWin.ui](src/app/MainWin.ui) 里**，不要在 C++ 里 `addTab` 或手工拼主窗口页面。
  - 例外（[ADR 0005](docs/adr/0005-control-bar-settings-switch.md)）：词典、文件转录页由代码创建，在横条展开面板与设置窗口标签页之间借用（`MainWin::movePagesTo`）；标签栏右侧的切换按钮是角落控件，Designer 不支持，只能在代码里加。
- 自定义控件在 .ui 中**提升（`<customwidget>`）**，参照 `TermWidget`、`NavListWidget`：
  - 控件提供 `explicit X(QWidget* parent = nullptr)` 默认构造，内部 `setupUi()` 用代码搭内部布局。
  - 依赖（服务、配置）由 `MainWin` 通过 setter 注入，例如 `ui->terms_widget->setTermsManager(...)`、
    `ui->file_transcribe_widget->setServices(...)`，写在 `MainWin::setupUiConnections()` 里。
- 控件对象名用 `snake_case`（`terms_widget`、`identification_log_edit`）。
- 自定义控件放 [src/ui/controls/](src/ui/controls/)。
- 列表类界面用 **Model + Delegate**：状态放 `QAbstractListModel`（如 `FileTaskModel`），
  卡片绘制放 `QStyledItemDelegate`（如 `FileTaskDelegate`），控件只负责编排。
  颜色取 `palette`，保证 light / gray / dark 主题都可读；只有成功/失败使用固定语义色。

## 错误通知

- 用户可见的错误统一走 `errorOccurred(title, cause)` 信号 → `MainWin::notify(...)` 弹窗，
  **title/cause 用中文**。不要在子模块里直接 `QMessageBox`。
- 详见 [docs/adr/global-error-notify-unified.md](docs/adr/global-error-notify-unified.md)。
- 排查用的信息写日志：`LOG_DEBUG / LOG_INFO / LOG_WARN / LOG_ERROR`（[src/utils/Logger.h](src/utils/Logger.h)），
  日志用英文。

## 多语言

- 界面文字用 `tr("English source")`，**源串用英文**；中文翻译写进
  [resources/translations/zh_CN.ts](resources/translations/zh_CN.ts)，英文对照写进 `qt_EN.ts`。
- `.ui` 里的标题同样是英文（如 `Theaurus`、`File Transcription`），翻译放在 `MainWin` 上下文里。
- 更新翻译用 [updateTS.bat](updateTS.bat)（`lupdate ... -no-obsolete`）。
- 例外：传给 `notify` 的 title/cause 和抛给用户的错误原因是中文字面量。

## 架构分层

- 依赖方向：`MainWin` → `WorkflowManager` → `IRecorder` / `ITranscription` / `ISherpaModel`
  （[src/services/interfaces/workflow_interfaces.h](src/services/interfaces/workflow_interfaces.h)）。
  工作流只依赖接口，便于测试注入假实现。
- 音频内部统一 **16-bit / 16 kHz / mono PCM**，云端后端才封装 WAV（`buildWavBytes`）。
- `TranscriptionService` 是统一转录入口，按 `AsrBackendKind` 分发（Sherpa / Groq / Gladia / Gemini）。
  后处理（术语替换、标点）经 `postProcess`，新功能复用它，不要另起一套。
- **听写结果会被注入前台窗口**。任何非听写来源（如文件转录）必须走独立通道
  （`TranscriptionService::setFileMode` + `fileSegmentFinished`），否则结果会被打进别的软件。
- **macOS 上本地识别在单独的进程里跑**（`ime_engine`，入口 [tools/ime_engine/main.cpp](tools/ime_engine/main.cpp)）：第三方引擎崩了、卡死了只影响那个进程，
  主程序会重启它并重做没完成的句子。主程序一侧，正式识别是 `EngineRecognizer`，断句、实时字幕和“这句说完没有”的判断是 `EngineLiveSpeech`，文件转录的解码、分离人声和切段是 `EngineFileAudio`（每个文件起一个，做完就退出），各用一个进程；消息格式见 [src/engine/EngineProtocol.h](src/engine/EngineProtocol.h)。
  界面和工作流只认 `LocalRecognizer` 接口、用 `createLocalRecognizer()` 创建，不要直接用 `SherpaManager`；断句和实时字幕同理，只认 `LiveSpeech`、用 `createLiveSpeech()` 创建，不要直接用 `SpeechSegmenter` / `StreamingEngine`；文件转录只认 `FileAudio`、用 `createFileAudio()` 创建。在 Windows / Linux 上它们仍跑在主程序里。
  引擎进程只链 Qt Core，用到的源文件逐个列在 [cmake/ImeEngine.cmake](cmake/ImeEngine.cmake)，不要让它们依赖界面、网络或多媒体库。
  macOS 的主程序不链接 sherpa-onnx 和 FFmpeg，直接调用它们的源文件由 [src/CMakeLists.txt](src/CMakeLists.txt) 排除在外；新代码在主程序里直接用了，会链接失败。
- 模型加载/转录任务在 `SherpaManager` 的 worker 线程队列里**串行**执行；不要在界面线程直接调识别器。

## 跨平台

- 平台相关代码放 `src/platform/{win,mac,linux}/`，每个平台一份实现，
  由 [cmake/Platform.cmake](cmake/Platform.cmake) 定义平台目录，[src/CMakeLists.txt](src/CMakeLists.txt) 和 tests 共用（递归 glob 会排除 `/platform/`）。
  新增平台接口：在公共头声明，三个目录各写一份（mac 用 `.mm`）。
- **sherpa-onnx**：官方预编译库在 Linux 上与 C++ API 有 ABI 不匹配（`AddPunctuation` 链接失败）。
  标点模型走 `c-api.h` 的纯 C 接口，不要改回 C++ 封装，也不要靠切 `_GLIBCXX_USE_CXX11_ABI` 解决。
  其余识别/VAD 用 `cxx-api.h` 即可（其它符号已在 CI 通过）。
- 新增源文件（引擎进程用到的除外，见 `cmake/ImeEngine.cmake`）不需要改 CMake：`src/` 下 `*.cpp/*.h/*.ui` 都是 `GLOB_RECURSE CONFIGURE_DEPENDS`，重新配置即可。
- 第三方依赖与运行时资源各占一个 `cmake/*.cmake`（`SherpaOnnx`、`FFmpeg`、`VadModel`、`TranslateWorker`、`ImeEngine`、`DeployQt`），
  `src/CMakeLists.txt` 只负责目标本身；新增依赖照此另建模块，不要堆回 `src/CMakeLists.txt`。

## 代码风格

- 注释用中文，说明"为什么"；类头用 `// @brief` 简述职责。
- 命名：类 `PascalCase`，方法 `camelCase`，成员 `m_camelCase`，常量 `kPascalCase`。
- 优先使用信号槽与 `Qt::QueuedConnection` 跨线程通信；后台计算用 `Background::run` + `QFutureWatcher`，
  线程也一律经 [src/utils/Background.h](src/utils/Background.h) 创建（有测试检查）：异常跑出线程函数会结束整个程序。
  异常也不能穿过 Qt 的函数（官方 macOS 版 Qt 没有栈展开信息），槽里可能抛异常的代码要在槽内接住。
- 不引入新的第三方依赖前先确认；Qt 模块限于 CMake 已列出的（含 Multimedia、Concurrent）。

## 构建与验证

- 生成器为 Visual Studio（Windows）：`cmake --build build --config Release --target ImeAudio`，
  产物在 `app/Release/`。
- 改完必须编译通过再提交；涉及 UI 的改动需实际运行确认，编译通过不代表界面正常。
- 测试相关决策见 [docs/adr/0001-test-stack-selection.md](docs/adr/0001-test-stack-selection.md)。
- 提交 PR 前在 macOS 上跑一遍总验收：`python3 tools/check_before_pr.py`（编译、单元测试、弄崩各部分后看能否恢复、反复退出）；
  改到录音、断句、识别或内存时再单独跑一次 `--soak-hours 8`（按 8 倍速放录音，约 1 小时）。它在临时文件夹里跑，不碰正式安装的软件。

## Git

- **直接提交到 `main`**，不要开 feature 分支（其它分支只用于打版本号编译）。
- 提交信息：`type(scope): 中文说明`，如 `fix(linux): 用纯 C 接口绕开标点模型 AddPunctuation 的 ABI 不匹配`。
- 提交由用户明确要求后才执行。
