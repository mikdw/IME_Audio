#pragma once
#include <QList>
#include <QString>
#include <QStringList>
#include "config/AppConfig.h"

// @brief 自动识别语言模式在界面接线里要做的几个判断。从 MainWin 里抽出来单测
namespace AutoModeRules {

// 能不能用这个组合：返回空串表示可以，否则是给用户看的原因。
// 没有可用的翻译引擎时识别结果只有原文、连语言标签都没有，所以要在选中和开始录音时就拦住
QString blocker(const AppConfig& config, bool engineCanTranslate);

// 现在听写要用到的识别模型：自动模式由组合决定，否则是手动选的那一个（manualRepo，由调用方查模型表）
QStringList recognitionRepos(const AppConfig& config, const QString& manualRepo);

// 实时字幕按哪种语言挑流式模型，空串 = 不加载。自动模式下只有中英组合能用（中文那个模型中英都认）
QString captionLanguage(const AppConfig& config);

// 录音设备的临时覆盖，空串 = 用设置里的录音设备。
// 通话场景的真实麦克风优先；自动模式的声音来自电脑播放，页面上选了承载它的设备就录那个
QString recordingOverride(const AppConfig& config, const QString& callMicrophone, const QString& listenDevice);

struct Download {
    int sizeMb = 0;
    int percent = 0;
};
// 几个模型同时下载时的总进度，按大小加权；没有在下载的返回 -1
int downloadPercent(const QList<Download>& running);

}
