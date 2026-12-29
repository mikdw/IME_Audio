# 引擎进程 ime_engine：把 sherpa 放到主程序之外跑（目前只有 macOS，见 src/platform/*/LocalRecognizer_* 和 LiveSpeech_*、FileAudio_*）。
# 只编识别、断句、实时字幕和文件解码要用到的源文件、只链 Qt Core：它常驻内存，不能带上界面库。
#   imeaudio_deploy_engine(<t>)   # 构建后复制到主程序旁
# 依赖 SherpaOnnx.cmake、OnnxRuntime.cmake、FFmpeg.cmake、LibArchive.cmake。
include_guard(GLOBAL)

if(APPLE)
    set(_engine_src "${CMAKE_SOURCE_DIR}/src")
    add_executable(ime_engine
        "${CMAKE_SOURCE_DIR}/tools/ime_engine/main.cpp"
        "${CMAKE_SOURCE_DIR}/tools/ime_engine/engine.qrc"
        "${_engine_src}/engine/EngineProtocol.cpp"
        "${_engine_src}/services/interfaces/workflow_interfaces.h"
        "${_engine_src}/services/interfaces/local_recognizer.h"
        "${_engine_src}/sherpa/SherpaManager.h" "${_engine_src}/sherpa/SherpaManager.cpp"
        "${_engine_src}/sherpa/SherpaPunctuator.h" "${_engine_src}/sherpa/SherpaPunctuator.cpp"
        "${_engine_src}/sherpa/SherpaConfig.h" "${_engine_src}/sherpa/SherpaConfig.cpp"
        "${_engine_src}/sherpa/RecognizerLoader.cpp"
        "${_engine_src}/sherpa/AutoLanguage.cpp"
        "${_engine_src}/sherpa/LanguageCatalog.cpp"
        "${_engine_src}/sherpa/LongRecording.cpp"
        "${_engine_src}/sherpa/ModelBenchmarks.cpp"
        "${_engine_src}/sherpa/ModelLoadCheck.cpp"
        "${_engine_src}/sherpa/ModelLoadNotice.cpp"
        "${_engine_src}/sherpa/CaptionTokenTrack.cpp"
        "${_engine_src}/sherpa/StreamingEngine.h" "${_engine_src}/sherpa/StreamingEngine.cpp"
        "${_engine_src}/audio/PauseCut.cpp"
        "${_engine_src}/audio/SpeechScan.cpp"
        "${_engine_src}/audio/SpeechSegmenter.h" "${_engine_src}/audio/SpeechSegmenter.cpp"
        "${_engine_src}/audio/SpeechSpanTracker.cpp"
        "${_engine_src}/services/interfaces/live_speech.h"
        "${_engine_src}/services/InProcessLiveSpeech.h" "${_engine_src}/services/InProcessLiveSpeech.cpp"
        "${_engine_src}/services/eou/EouClassifier.cpp"
        "${_engine_src}/services/eou/EouTokenizer.cpp"
        "${_engine_src}/services/interfaces/file_audio.h"
        "${_engine_src}/audio/FileAudioWork.cpp"
        "${_engine_src}/audio/AudioFileDecoder.cpp"
        "${_engine_src}/audio/separation/MdxDsp.cpp"
        "${_engine_src}/audio/separation/MdxSeparator.cpp"
        "${_engine_src}/audio/separation/OrtRuntime.cpp"
        "${_engine_src}/services/UtteranceJoiner.cpp"
        "${_engine_src}/services/hotword/PinyinTable.cpp"
        "${_engine_src}/translation/LanguageRouting.cpp"
        "${_engine_src}/utils/AppPaths.cpp"
        "${_engine_src}/utils/Background.cpp"
        "${_engine_src}/utils/CrashHistory.cpp"
        "${_engine_src}/utils/DiagnosticsFiles.cpp"
        "${_engine_src}/utils/ExtractTool.cpp"
        "${_engine_src}/utils/Logger.h" "${_engine_src}/utils/Logger.cpp")
    target_include_directories(ime_engine PRIVATE "${_engine_src}")
    set_target_properties(ime_engine PROPERTIES AUTOUIC OFF)
    target_link_libraries(ime_engine PRIVATE Qt${QT_VERSION_MAJOR}::Core sherpa_onnx onnxruntime_headers kissfft imeaudio_archive
        "-framework Foundation" "-framework CoreML" "-framework CoreAudio"
        "-framework AudioToolbox" "-framework AudioUnit")
    imeaudio_link_ffmpeg(ime_engine)
    # 和主程序放在一起时用它带的那份 Qt
    set_target_properties(ime_engine PROPERTIES BUILD_RPATH "@executable_path/../Frameworks")
    target_link_options(ime_engine PRIVATE -Wl,-dead_strip)
endif()

function(imeaudio_deploy_engine target)
    if(NOT TARGET ime_engine)
        return()
    endif()
    add_dependencies(${target} ime_engine)
    # 下面的复制只在重新链接主程序时才执行：只改了引擎时也要触发，否则软件里留着旧引擎
    set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "$<TARGET_FILE:ime_engine>")
    # 放进 Contents/MacOS 才会被 codesign 当作 bundle 内的可执行文件签名
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:ime_engine>" "$<TARGET_FILE_DIR:${target}>/ime_engine"
        COMMENT "Copying ime_engine to output directory")
endfunction()
