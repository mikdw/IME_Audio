#include "AutoModeRules.h"
#include "sherpa/AutoLanguage.h"

#include <algorithm>

namespace AutoModeRules {

QString blocker(const AppConfig& config, bool engineCanTranslate)
{
    if (config.backend != AsrBackendKind::Sherpa)
        return QStringLiteral("自动识别语言只支持本地识别，请先在“转录设置”页把识别方式改为本地");
    if (config.polish.usesLocalTranslation())
        return QStringLiteral("本地离线翻译引擎不支持自动识别语言，请先在“润色翻译”页换成 AI 翻译引擎");
    if (!config.polish.cloudEngineConfigured() || !engineCanTranslate)
        return QStringLiteral("翻译引擎还没有配置好，请先在“润色翻译”页填写 API Key 或地址");
    return {};
}

QStringList recognitionRepos(const AppConfig& config, const QString& manualRepo)
{
    if (config.autoLanguageActive()) return AutoLanguage::modelsFor(config.sherpa.autoLanguage);
    return { manualRepo };
}

QString captionLanguage(const AppConfig& config)
{
    if (!config.autoLanguageActive()) return config.sherpa.languageModel;
    return config.sherpa.autoLanguage == QLatin1String("en") ? QStringLiteral("Chinese") : QString();
}

QString recordingOverride(const AppConfig& config, const QString& callMicrophone, const QString& listenDevice)
{
    if (!callMicrophone.isEmpty()) return callMicrophone;
    return config.autoLanguageActive() ? listenDevice : QString();
}

int downloadPercent(const QList<Download>& running)
{
    int total = 0, done = 0;
    for (const Download& d : running) {
        total += d.sizeMb;
        done += d.sizeMb * std::clamp(d.percent, 0, 100);
    }
    return total > 0 ? done / total : -1;
}

}
