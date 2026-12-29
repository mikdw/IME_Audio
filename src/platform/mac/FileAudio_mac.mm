#include "services/FileAudioFactory.h"

#include <QCoreApplication>
#include <QDir>

#include "engine/EngineFileAudio.h"

// 坏的音视频文件、坏的模型都可能让第三方库直接结束所在的进程，所以放进单独的进程
FileAudio* createFileAudio(QObject* parent)
{
#ifdef IMEAUDIO_ENGINE_HAS_FFMPEG   // 由 src/CMakeLists.txt 按引擎进程链没链上 FFmpeg 定义
    constexpr bool canDecode = true;
#else
    constexpr bool canDecode = false;
#endif
    return new EngineFileAudio(QDir(QCoreApplication::applicationDirPath()).absoluteFilePath("ime_engine"), canDecode, parent);
}
