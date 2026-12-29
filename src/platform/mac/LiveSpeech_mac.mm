#include "services/LiveSpeechFactory.h"

#include <QCoreApplication>
#include <QDir>

#include "audio/SpeechScan.h"
#include "engine/EngineLiveSpeech.h"

// 原因见 LocalRecognizer_mac.mm。和正式识别分开两个进程：字幕出错不打断识别
LiveSpeech* createLiveSpeech(const AppConfig& config, QObject* parent)
{
    return new EngineLiveSpeech(QDir(QCoreApplication::applicationDirPath()).absoluteFilePath("ime_engine"), config,
                                [&config] { return SpeechScan::modelPath(config); }, parent);
}
