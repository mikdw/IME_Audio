cmake_minimum_required(VERSION 3.14)

project(ImeAudio_Tests LANGUAGES CXX)

# 测试二进制同样会链接 macOS 平台层的 .mm 实现
if(APPLE)
    enable_language(OBJCXX)
endif()

include(FetchContent)

FetchContent_Declare(
  googletest
  URL https://github.com/google/googletest/archive/refs/tags/v1.14.0.tar.gz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)

set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

# Inherit settings from the parent project
include_directories(${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/third_party/rapidfuzz ${CMAKE_CURRENT_SOURCE_DIR}/support)

# Ensure Qt headers are visible for IDE/IntelliSense (Qt6::Core link handles this
# for the compiler, but some IDEs need explicit include dirs)
get_target_property(QT_CORE_INCLUDE_DIRS Qt6::Core INTERFACE_INCLUDE_DIRECTORIES)
if(QT_CORE_INCLUDE_DIRS)
    include_directories(${QT_CORE_INCLUDE_DIRS})
endif()

# ---- unified test binary ----
# All unit tests compiled into a single executable. Each test file keeps its own
# TEST/TestCase names (no collisions today); Add new *.cpp under unit/ and append
# it to SOURCES below. AUTOMOC is on so Q_OBJECT test helpers (e.g. task_queue_async_test)
# are moc'd correctly; it is a no-op for plain test files.
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(TEST_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/support/widget_app_environment.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/term_replace_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/language_script_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/dictionary_profiles_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/entry_check_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/glossary_import_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/glossary_matcher_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/text_postprocessor_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/extract_progress_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/task_queue_async_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/ollama_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/openai_provider_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/open_webui_provider_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/term_widget_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/ai_pipeline_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/ollama_models_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/text_polish_service_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/enhancement_fallback_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/translation_service_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/translation_routing_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/translation_model_store_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/language_catalog_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/model_benchmarks_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/model_licenses_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/worker_protocol_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/bergamot_worker_client_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/workflow_manager_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/shortcut_format_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/shortcut_edit_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/caption_position_picker_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/subtitle_format_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/single_instance_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/background_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/crash_history_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/leftovers_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/transcript_autosave_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/live_caption_model_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/hotword_selector_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/tts_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/tts_damaged_voice_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/voice_output_card_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/virtual_cable_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/homophone_matcher_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/ordered_results_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/settings_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/hotkey_persistence_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/hotkey_input_source_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/dictation_history_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/snippet_search_index_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/snippet_store_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/google_sheets_parse_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/dictation_pipeline_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/utterance_joiner_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/eou_tokenizer_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/audio_normalizer_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/segment_padding_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/speech_span_tracker_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/hold_recording_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/long_recording_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/caption_token_track_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/stream_fallback_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/transcript_line_model_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/transcript_store_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/file_task_model_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/ui_regression_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/tool_icon_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/control_bar_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/toggle_link_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/expand_panel_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/appearance_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/update_status_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/download_text_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/download_cancel_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/model_download_tracker_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/model_row_action_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/model_row_uninstall_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/media_link_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/gpu_variant_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/model_load_check_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/punct_model_state_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/file_run_model_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/file_backend_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/file_start_queue_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/gpu_runtime_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/firewall_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/docs_bridge_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/docs_extension_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/docs_bridge_delivery_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/mdx_dsp_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/mouse_hold_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/ui_font_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/ui_font_pages_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/permission_notice_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/infor_bar_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/window_font_fitter_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/live_tail_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/dedicated_ollama_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/auto_language_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/auto_language_translation_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/auto_language_ui_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/engine_recognizer_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/engine_live_speech_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/engine_file_audio_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/unit/file_transcription_pipeline_test.cpp
)

# Production translation units needed by the hermetic tests (logic decoupling:
# we link only the seams under test, not the whole app).
set(TEST_DEPS
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/snippets/SnippetSearchIndex.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/snippets/SnippetStore.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/snippets/SnippetStoreGoogle.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/TermsLibraryManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/dictionary/LanguageScript.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/dictionary/LanguageScript.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/dictionary/DictionaryProfiles.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/dictionary/DictionaryProfiles.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/dictionary/EntryCheck.cpp
    # 词典页：切换标签后右侧内容的回归（Q_OBJECT，.h 交给 AUTOMOC）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/pages/TermWidget.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/pages/TermWidget.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/models/TermListModel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/models/TermListModel.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/models/DictionaryProfileModel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/models/DictionaryProfileModel.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/delegates/TermCardDelegate.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/delegates/TermCardDelegate.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/delegates/DictionaryProfileDelegate.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/delegates/DictionaryProfileDelegate.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/DictionaryProfileDialog.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/DictionaryProfileDialog.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/dictionary/DictionaryLanguages.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/dictionary/DictionaryLanguages.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/dictionary/GlossaryMatcher.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/dictionary/GlossaryMatcher.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/dictionary/EntryCheck.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/dictionary/GlossaryImport.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/dictionary/GlossaryImport.h
    # 批量导入窗口（Q_OBJECT，.h 交给 AUTOMOC）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/BatchImportDialog.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/BatchImportDialog.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/hotword/PinyinTable.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/hotword/HotwordSelector.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/hotword/HomophoneMatcher.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/eou/EouTokenizer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/TextPostProcessor.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/sherpa/AutoLanguage.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/AutoModeRules.cpp
    # 转录服务：识别器经 ISherpaRecognizer 注入假实现，不需要 sherpa 运行库（Q_OBJECT，.h 交给 AUTOMOC）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/TranscriptionService.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/TranscriptionService.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/tts/PcmConvert.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/tts/TtsVoices.cpp
    # 朗读引擎与音色安装用真代码，sherpa 的 C 接口用假实现顶替，抛异常的情形由它模拟（Q_OBJECT，.h 交给 AUTOMOC）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/tts/TtsVoiceFiles.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/tts/SherpaTtsEngine.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/tts/SherpaTtsEngine.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/tts/TtsVoiceInstaller.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/tts/TtsVoiceInstaller.h
    ${CMAKE_CURRENT_SOURCE_DIR}/support/fake_sherpa_tts.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/VoiceOutputCard.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/VoiceOutputCard.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/call/VirtualCable.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/audio/AudioNormalizer.cpp
    # 断句判定与流式 token 分句（纯逻辑）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/audio/SpeechSpanTracker.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/sherpa/CaptionTokenTrack.cpp
    # 长录音切分与拼接、切点打分（纯逻辑）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/audio/PauseCut.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/sherpa/LongRecording.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/utils/ExtractTool.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/utils/AppPaths.cpp
    # SingleInstanceGuard 是 Q_OBJECT，.h 也要交给 AUTOMOC
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/utils/SingleInstanceGuard.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/utils/Background.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/utils/CrashHistory.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/utils/Leftovers.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/utils/SingleInstanceGuard.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/utils/Logger.cpp
    # TextPolishService is a Q_OBJECT class; include its .cpp + header so AUTOMOC
    # generates the moc code and links it. Logger.cpp is needed (LOG_DEBUG usage).
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/TextPolishService.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/TextPolishService.h
    # 本地翻译入口与后端接口；Q_OBJECT 头交给 AUTOMOC
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/TranslationService.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/TranslationService.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/translation/ITranslationBackend.h
    # 纯语言路由与模型索引解析
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/translation/LanguageRouting.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/translation/LanguageRouting.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/installers/RemoteSettingsIndex.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/installers/RemoteSettingsIndex.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/installers/TranslationModelStore.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/installers/TranslationModelStore.h
    # 翻译模型安装：中途退出时清掉半截文件（Q_OBJECT，.h 交给 AUTOMOC）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/installers/TranslationModelInstaller.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/installers/TranslationModelInstaller.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/translation/BergamotWorkerClient.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/translation/BergamotWorkerClient.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/sherpa/LanguageCatalog.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/sherpa/ModelLoadCheck.cpp
    # 引擎进程的主程序一侧：模型表的判断由测试注入，不依赖 sherpa（Q_OBJECT，.h 交给 AUTOMOC）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/engine/EngineProtocol.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/engine/EngineRecognizer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/engine/EngineRecognizer.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/engine/EngineProcess.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/engine/EngineProcess.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/engine/EngineLiveSpeech.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/engine/EngineLiveSpeech.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/engine/EngineFileAudio.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/engine/EngineFileAudio.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/interfaces/file_audio.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/interfaces/live_speech.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/interfaces/local_recognizer.h
    # 模型基准：准确度分数换算与"可用"判定（纯逻辑）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/sherpa/ModelBenchmarks.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/sherpa/ModelLicenses.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/sherpa/LanguageCatalog.h
    # GPU 运行时状态机：检测结果 / 计算模式 / 实际 provider 的唯一真相（Q_OBJECT 交给 AUTOMOC）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/sherpa/GpuRuntime.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/sherpa/GpuRuntime.h
    # TextPolishService delegates to the provider layer; include those TUs so the
    # hermetic test links (parseOllamaTags is static, but factory/fetchModels need them).
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/textpolish/TextPolishProvider.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/textpolish/TextPolishPrompts.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/textpolish/GeminiProvider.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/textpolish/OpenAiProvider.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/textpolish/OpenWebUiProvider.cpp
    # Ollama 模型下载：流式进度解析 + 卡片列表状态（Q_OBJECT，.h 交给 AUTOMOC）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/ollama/OllamaClient.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/ollama/OllamaClient.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/ollama/DedicatedOllama.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/ollama/DedicatedOllama.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/ModelComboBox.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/ModelComboBox.h
    # ProcessManager.h holds Q_OBJECT classes (BaseTask / TaskQueueManager /
    # ExtractTask) and must be fed to AUTOMOC so the moc code is generated + linked.
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/utils/ProcessManager.h
    # 平台解耦的系统音频端点控制器（纯 C++，Win 下用 Core Audio COM）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/WorkflowManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/UtteranceJoiner.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/utils/Logger.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/interfaces/workflow_interfaces.h
    # 神经标点：SherpaPunctuator 封装 + SherpaConfig 的 shouldUseNeuralPunct 判定
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/config/ConfigManager.cpp
    # 字幕内容模型是 Q_OBJECT 类，.h 也要交给 AUTOMOC
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/models/LiveCaptionModel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/models/LiveCaptionModel.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/SettingsBinder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/SettingsBinder.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/models/DictationHistoryModel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/models/DictationHistoryModel.h
    # 实时转录稿子：每句一行的列表模型（Q_OBJECT，.h 交给 AUTOMOC）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/models/TranscriptLineModel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/models/TranscriptLineModel.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/models/TranscriptStore.cpp
    # 文件转录任务列表模型（Q_OBJECT，.h 交给 AUTOMOC）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/models/FileTaskModel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/models/FileTaskModel.h
    # 横条图标：按状态取色并把线条 SVG 渲染成指定颜色，用到 Qt6::Svg
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/ToolIcon.cpp
    # 悬浮窗悬停按钮、实时转录页选择行为的界面回归（Q_OBJECT，.h 交给 AUTOMOC）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/LiveOverlay.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/LiveOverlay.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/OverlayHistoryView.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/TranscriptListView.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/TranscriptListView.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/HoverMenuButton.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/HoverMenuButton.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/RevealHandle.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/RevealHandle.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/pages/LiveTranscriptWidget.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/LevelComboBox.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/pages/LiveTranscriptWidget.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/ThemedIcon.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/ThemedIcon.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/delegates/TranscriptLineDelegate.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/delegates/TranscriptLineDelegate.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/AnimatedCheckbox.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/AnimatedCheckbox.h
    # 横条：按工作流状态决定按钮可用性；悬浮窗的位置落点与窗口标志
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/ControlBarState.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/FloatingWindow.cpp
    # 外观：主题与语言键的映射（纯逻辑）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/Appearance.cpp
    # 关于页的更新状态（纯逻辑）与版本比较
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/models/UpdateStatusModel.cpp
    # 下载进度说明行与分组进度累计（纯逻辑）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/utils/DownloadText.cpp
    # 模型行内下载：状态跟踪、行点击区域、下载管理器的取消（Q_OBJECT 的头文件交给 AUTOMOC）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/models/ModelDownloadTracker.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/models/ModelDownloadTracker.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/delegates/ModelInfoDelegate.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/delegates/ModelInfoDelegate.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/utils/DownloadManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/utils/DownloadManager.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/utils/Downloader.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/utils/Downloader.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/UpdateManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/UpdateManager.h
    # 链接转录：链接白名单、yt-dlp 输出解析与失败归类（纯逻辑）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/media/MediaLink.cpp
    # 文件转录的流程：解码切段和识别由测试注入假实现（Q_OBJECT，.h 交给 AUTOMOC）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/FileTranscriptionPipeline.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/FileTranscriptionPipeline.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/media/SeparationModelManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/media/SeparationModelManager.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/media/YtDlpManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/media/YtDlpManager.h
    # 横条开关与设置页复选框的双向联动
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/ToggleLink.cpp
    # 横条本体是 Q_OBJECT，头文件交给 AUTOMOC
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/ControlBar.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/ControlBar.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/BubbleTip.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/BubbleTip.h
    # 横条的投影效果（Q_OBJECT）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/infobar/appleshadoweffect.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/infobar/appleshadoweffect.h
    # 展开面板（Q_OBJECT）：实时转录、词典与文件转录页由外部传入
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/ExpandPanel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/ExpandPanel.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/ShortcutEdit.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/ShortcutEdit.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/CaptionPositionPicker.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/CaptionPositionPicker.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/CaptionPreview.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/CaptionPreview.h
    # 话术表格导入：CSV / 表格解析是静态纯函数；xlsx 解压用到 QtCorePrivate 的 QZipReader
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/snippets/GoogleSheetsService.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/snippets/GoogleSheetsService.h
    # 随程序附带的 Chrome 扩展：资源文件交给 AUTORCC，测试导出结果
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/docs/DocsExtension.cpp
    # 文档输出的本机 WebSocket 服务：送达确认与补发
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/docs/DocsBridge.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/docs/DocsBridge.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/extension.qrc
    # 图标（悬浮窗按钮的测试要看画出来的是哪个）和内置拼音表（迟到末字按读音认领）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/res.qrc
    # 人声分离的 STFT / ISTFT（纯 DSP，用 kissfft）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/audio/separation/MdxDsp.cpp
    # 鼠标长按听写：手势识别（纯逻辑，不含钩子）、长按时间滑块、录音浮标（Q_OBJECT，.h 交给 AUTOMOC）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/MouseHoldGesture.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/MouseHoldGesture.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/HoldRecordingBadge.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/HoldRecordingBadge.h
    # 界面字体与字号：改写主题 QSS、缩放版面尺寸（Q_OBJECT，.h 交给 AUTOMOC）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/UiFont.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/UiFont.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/WindowFontFitter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/WindowFontFitter.h
    # 缺权限提示窗与启动授权引导（Q_OBJECT，.h 交给 AUTOMOC）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/PermissionNotice.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/PermissionNotice.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/SnippetPaster.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/SnippetPaster.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/InputInjectorPaste.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/PermissionGuideDialog.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/PermissionGuideDialog.h
    # 浮动提示条与叠放管理（Q_OBJECT，.h 交给 AUTOMOC）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/infobar/inforbar.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/infobar/inforbar.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/infobar/inforbarmanager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/infobar/inforbarmanager.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/infobar/inforposmanager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/infobar/painttool.cpp
    # 随字号缩放的页面与委托：文件任务卡片、话术树、话术设置页、表格导入窗口
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/delegates/FileTaskDelegate.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/delegates/FileTaskDelegate.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/delegates/SnippetTreeDelegate.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/delegates/SnippetTreeDelegate.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/models/SnippetTreeModel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/models/SnippetTreeModel.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/pages/SnippetWidget.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/pages/SnippetWidget.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/SnippetContextMenu.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/SnippetContextMenu.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/GoogleSheetsDialog.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/controls/GoogleSheetsDialog.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/PrefixWatcher.h
    # 模型列表控件本身用真代码；它的数据模型依赖 sherpa，用测试里的假实现顶替（见 fake_model_info_model.cpp）
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/pages/ModelListWidget.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/pages/ModelListWidget.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/models/ModelInfoModel.h
    ${CMAKE_CURRENT_SOURCE_DIR}/support/fake_model_info_model.cpp
)

# 平台层实现按宿主平台选取，与主程序一致（ProcessManager.h 的 moc 代码引用
# runElevatedBlocking，InputInjector 的桩/实现同理，缺一个都会链接失败）。
# 目录与扩展名来自 cmake/Platform.cmake，与 src/ 是同一份。
set(_test_platform_root ${CMAKE_CURRENT_SOURCE_DIR}/../src/platform)
# ForegroundWindow：横条右键菜单要记住并恢复前台窗口
foreach(_mod InputInjector Elevation Permissions Firewall ForegroundWindow PrefixWatcher ProcessGroup)
    list(APPEND TEST_DEPS
        "${_test_platform_root}/${IMEAUDIO_PLATFORM_DIR}/${_mod}_${IMEAUDIO_PLATFORM_DIR}.${IMEAUDIO_PLATFORM_EXT}")
endforeach()

# 断句分类器的概率对照只在 Windows 编：运行时动态加载 onnxruntime.dll，不需要链接
if(WIN32)
    list(APPEND TEST_DEPS
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/eou/EouClassifier.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/audio/separation/OrtRuntime.cpp)
endif()

add_executable(imeaudio_tests ${TEST_SOURCES} ${TEST_DEPS})
target_compile_definitions(imeaudio_tests PRIVATE TEST_VAD_MODEL="${CMAKE_BINARY_DIR}/sherpa/vad/silero_vad_v6.onnx")
if(TARGET ime_engine)
    add_dependencies(imeaudio_tests ime_engine)   # 有几条测试要启动真的引擎程序
endif()
# 朗读引擎只用 sherpa 的头文件，不链接它的库
set_source_files_properties(
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/tts/SherpaTtsEngine.cpp ${CMAKE_CURRENT_SOURCE_DIR}/support/fake_sherpa_tts.cpp
    PROPERTIES INCLUDE_DIRECTORIES ${CMAKE_SOURCE_DIR}/third_party/sherpa-onnx/include)
target_compile_definitions(imeaudio_tests PRIVATE IMEAUDIO_SHERPA_HAS_TTS)   # 假接口是能合成的
if(WIN32)
    target_link_libraries(imeaudio_tests onnxruntime_headers)
endif()

# 与主程序共用同一份预编译头（Qt 公共头）：测试把 src/ 里一大批源文件又编了一遍，
# 每个 cpp 重复解析 Qt 头是最大的开销。IMEAUDIO_USE_PCH 在 src/CMakeLists.txt 里定义，这里沿用开关。
if(IMEAUDIO_USE_PCH AND COMMAND target_precompile_headers)
    target_precompile_headers(imeaudio_tests PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${CMAKE_SOURCE_DIR}/src/pch.h>")
endif()


if(WIN32)
    target_link_libraries(imeaudio_tests 
        gtest 
        gtest_main 
        Qt6::Core 
        Qt6::Widgets 
        Qt6::Network 
        Qt6::WebSockets
        Qt6::Multimedia 
        Qt6::Concurrent
        Qt6::CorePrivate
        Qt6::Svg
        kissfft
        qhotkey
        imeaudio_archive
        imm32
    )
elseif(APPLE)
    # 平台层的 .mm 实现所需框架，必须与 src/CMakeLists.txt 保持一致。
    target_link_libraries(imeaudio_tests 
        gtest 
        gtest_main 
        Qt6::Core 
        Qt6::Widgets 
        Qt6::Network 
        Qt6::WebSockets
        Qt6::Multimedia 
        Qt6::Concurrent
        Qt6::CorePrivate
        Qt6::Svg
        kissfft
        qhotkey
        imeaudio_archive
        "-framework ApplicationServices"
        "-framework AVFoundation"
        "-framework AppKit"
        "-framework CoreAudio"
        "-framework CoreFoundation"
    )
else()
    target_link_libraries(imeaudio_tests 
        gtest 
        gtest_main 
        Qt6::Core 
        Qt6::Widgets 
        Qt6::Network 
        Qt6::WebSockets
        Qt6::Multimedia 
        Qt6::Concurrent
        Qt6::CorePrivate
        Qt6::Svg
        kissfft
        qhotkey
        imeaudio_archive
    )
endif()

# 界面回归测试用 QWindowSystemInterface 改屏幕分辨率
target_link_libraries(imeaudio_tests Qt6::GuiPrivate)

# 测试不链接 sherpa-onnx 运行库，但编进来的 GpuRuntime.cpp 要读 sherpa 版本宏（见 cmake/SherpaOnnx.cmake），
# 所以只取目标上的编译定义，不取库
target_compile_definitions(imeaudio_tests PRIVATE $<TARGET_PROPERTY:sherpa_onnx_headers,INTERFACE_COMPILE_DEFINITIONS>)
target_compile_definitions(imeaudio_tests PRIVATE IME_AUDIO_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
target_compile_definitions(imeaudio_tests PRIVATE IME_AUDIO_RESOURCES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../resources")

# 专用翻译服务的测试用假 Ollama。单独放一个目录：旁边那份叫 llama-server 的拷贝不能落进主程序的输出目录
add_executable(fake_ollama ${CMAKE_CURRENT_SOURCE_DIR}/support/fake_ollama.cpp)
target_link_libraries(fake_ollama Qt6::Core Qt6::Network)
set_target_properties(fake_ollama PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/fake_ollama")
add_custom_command(TARGET fake_ollama POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:fake_ollama>
            $<TARGET_FILE_DIR:fake_ollama>/llama-server${CMAKE_EXECUTABLE_SUFFIX})
add_dependencies(imeaudio_tests fake_ollama)
target_compile_definitions(imeaudio_tests PRIVATE IME_AUDIO_FAKE_OLLAMA="$<TARGET_FILE:fake_ollama>")

# 真的崩给自动重开看：放进一个假的 .app 里，重开程序换成只记下参数的脚本
if(APPLE)
    add_executable(crash_probe ${CMAKE_CURRENT_SOURCE_DIR}/support/crash_probe.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/platform/mac/AppLifecycle_mac.mm
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/utils/Background.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/utils/Logger.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/utils/Logger.h)
    target_link_libraries(crash_probe Qt6::Core "-framework AppKit")
    set_target_properties(crash_probe PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/CrashProbe.app/Contents/MacOS")
    add_dependencies(imeaudio_tests crash_probe)
    target_compile_definitions(imeaudio_tests PRIVATE IME_AUDIO_CRASH_PROBE="$<TARGET_FILE:crash_probe>")
endif()
target_compile_definitions(imeaudio_tests PRIVATE IME_AUDIO_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

# Register with CTest (gtest_discover_tests enumerates each TEST case as a CTest entry)
include(GoogleTest)
# 默认的 POST_BUILD 会在链接后立刻运行测试程序来枚举用例；VS 的 RelWithDebInfo 输出目录里没有 Qt DLL，
# 程序启动即 0xc0000135（缺 DLL）导致整个构建失败。改到 ctest 运行时再枚举，构建阶段不启动测试程序。
gtest_discover_tests(imeaudio_tests DISCOVERY_MODE PRE_TEST)
