#include "ModelLoadNotice.h"

#include "LanguageCatalog.h"
#include "SherpaConfig.h"

namespace {
QString selectedRepo(const AppConfig& config)
{
    return ModelRegistry::FindByDisplayName(config.sherpa.languageModel, config.sherpa.localModelRepoId);
}
}

bool ModelLoadNotice::modelExists(const AppConfig& config)
{
    return config.autoLanguageActive() || !selectedRepo(config).isEmpty();
}

bool ModelLoadNotice::sameModel(const AppConfig& a, const AppConfig& b)
{
    const bool autoMode = a.autoLanguageActive();
    if (b.autoLanguageActive() != autoMode
        || b.sherpa.threads != a.sherpa.threads
        || b.sherpa.useGpu != a.sherpa.useGpu) return false;
    // 自动模式用哪些模型只由组合决定，和手动选的语言、模型无关
    if (autoMode) return b.sherpa.autoLanguage == a.sherpa.autoLanguage;
    if (b.sherpa.languageModel != a.sherpa.languageModel
        || b.sherpa.localModelRepoId != a.sherpa.localModelRepoId) return false;
    // 这两类模型的热词写在提示词里，加载时就定了
    const ModelDescriptor* desc = ModelRegistry::Find(selectedRepo(a));
    const bool promptHotwords = desc && (desc->arch == ModelArch::FunasrNano || desc->arch == ModelArch::Qwen3Asr);
    return !promptHotwords || b.sherpa.hotwords == a.sherpa.hotwords;
}

ModelLoadCheck::Notice ModelLoadNotice::forRecognizer(const AppConfig& config, const QString& repoId, bool cudaFailed)
{
    if (config.autoLanguageActive()) {
        const QString pair = config.sherpa.autoLanguage;
        const QStringList repos = AutoLanguage::modelsFor(pair);
        const QString code = !repos.isEmpty() && repoId == repos.first() ? QStringLiteral("zh") : pair;
        const ModelDescriptor* desc = ModelRegistry::Find(repoId);
        // 模型列表只列当前识别语言的模型，要先换过去才看得到
        const QString language = LanguageCatalog::displayName(LanguageCatalog::keyOfCode(code));
        return { QStringLiteral("自动识别语言的模型加载失败"),
                 QStringLiteral("模型文件可能已损坏。请到“转录设置”页把识别语言换成“%1”，在模型列表里卸载 %2，再重新选择组合下载")
                     .arg(language, desc ? desc->displayName : repoId.split('/').last()) };
    }
    // 模型列表里只有 CPU 版那一行（卸载时连 GPU 版一起删），所以报用户选的那个，不报 GPU 版
    const ModelDescriptor* desc = ModelRegistry::Find(selectedRepo(config));
    return ModelLoadCheck::failureNotice(cudaFailed, LanguageCatalog::displayName(config.sherpa.languageModel),
                                         desc ? desc->displayName : config.sherpa.localModelRepoId);
}
