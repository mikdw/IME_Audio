#pragma once
#include <QList>
#include <QString>

// @brief 可下载的朗读音色清单。加语言或音色只改 TtsVoices.cpp 里的表
enum class TtsGender { Unknown, Male, Female, Multi };

struct TtsVoice {
    QString id;         // sherpa-onnx tts-models 发布页的包名，也是安装目录名
    QString language;   // 语言代码
    QString name;       // 音色名
    TtsGender gender = TtsGender::Unknown;
};

namespace TtsVoices {
const QList<TtsVoice>& all();
QString languageName(const QString& code); 
QString downloadUrl(const TtsVoice& voice);
QString sampleText(const QString& code);  
// 音色文件坏了时告诉用户怎么重新下载。音色列表只列当前朗读语言的，不在列表里时给出 switchToLanguage
QString damagedCause(const TtsVoice& voice, const QString& switchToLanguage = {});
}
