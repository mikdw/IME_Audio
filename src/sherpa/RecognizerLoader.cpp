// 按模型表真正创建识别器。单独一个文件：macOS 的主程序只查表，不能带上会调用引擎的代码
#include "SherpaConfig.h"

#include "HotwordPrompt.h"
#include "LanguageCatalog.h"
#include "ModelLoadCheck.h"
#include "installers/CudaPlatform.h"
#include "utils/Logger.h"

// LLM 型识别器的热词写进提示词，超出上限的会被截掉，记一条日志方便用户理解为什么后面的词不生效
static void logPromptHotwords(const QString& repoId, const QString& all, const QString& used) {
    if (used.isEmpty()) return;
    const int total = all.split('\n', Qt::SkipEmptyParts).size();
    const int kept = HotwordPrompt::count(used);
    if (kept < total)
        LOG_WARN(QString("Hotwords truncated for prompt-based model %1: using %2 of %3").arg(repoId).arg(kept).arg(total));
    else
        LOG_DEBUG(QString("Hotwords passed in prompt for %1: %2 words").arg(repoId).arg(kept));
}

ModelRegistry::Result ModelRegistry::GetConfig(const QString& repoId, const SherpaConfig& settings, bool allowHotwords,
                                               const QString& senseVoiceLanguage)
{
    const int numThreads = settings.threads;
    const bool useGpu = settings.useGpu;
    Result result;
    const ModelDescriptor* desc = ModelRegistry::Find(repoId);
    if (!desc) {
        LOG_ERROR(QString("Model not registered in ModelRegistry: %1").arg(repoId));
        return result;
    }
    if (desc->arch == ModelArch::Unsupported) {
        LOG_WARN(QString("This model only has a TorchScript(.pt) version, which is not supported by cxx-api: %1").arg(repoId));
        return result;
    }

    RecognizerKind kind = RecognizerKind::None;
    // 只有 GPU 变体才用 CUDA：int8 模型在 CUDA 后端没有算子内核，试了也是白试
    const bool wantCuda = ShouldUseCuda(*desc, useGpu) && cudaPlatformSpec().detectable;
    result.requestedCuda = wantCuda;
    if (useGpu && !desc->gpuVariant) {
        LOG_INFO(QString("Model is not a GPU variant, using CPU: %1").arg(repoId));
    }
    const QString damaged = ModelLoadCheck::damagedFile(ModelConfigFactory::getSherpaModel() + "/" + repoId.split("/").last());
    if (!damaged.isEmpty()) {
        LOG_ERROR(QString("Damaged model file (%1 bytes), recognizer not created: %2").arg(QFileInfo(damaged).size()).arg(damaged));
        return result;
    }

	QString hotwords = allowHotwords ? settings.hotwords : QString();
	float hotscores = settings.hotscores;

    RecognizerConfigVar configVar = std::monostate{};
    switch (desc->arch) {
    case ModelArch::Paraformer: {
        auto files = std::get<SingleFileModelFiles>(desc->files);
        configVar = ModelConfigFactory::buildParaformer(repoId, files.modelFile, files.tokensFile, numThreads);
        result.kind = RecognizerKind::Offline;
        break;
    }
    case ModelArch::TransducerOffline: {
        auto files = std::get<TransducerFiles>(desc->files);
        configVar = ModelConfigFactory::buildOfflineTransducer(
            repoId,
            files.encoderFile, files.decoderFile, files.joinerFile,
            files.tokensSubfolder, files.modelSubfolder, 4, numThreads);
        result.kind = RecognizerKind::Offline;
        break;
    }
    case ModelArch::TransducerOnline: {
        auto files = std::get<TransducerFiles>(desc->files);
        configVar = ModelConfigFactory::buildOnlineTransducer(repoId, files.encoderFile, files.decoderFile, files.joinerFile, 4, numThreads);
        result.kind = RecognizerKind::Online;
        break;
    }
    case ModelArch::NemoCtc: {
        auto files = std::get<SingleFileModelFiles>(desc->files);
        configVar = ModelConfigFactory::buildNemoCtc(repoId, files.modelFile, numThreads);
        result.kind = RecognizerKind::Offline;
        break;
    }
    case ModelArch::SenseVoice: {
        auto files = std::get<SenseVoiceFiles>(desc->files);
        // 自动判断语种在 1~2 秒的短句上经常判错（日语被识别成中文、韩语加噪时过半判错），
        // 锁定后基本消除，长句准确率不变。语种取当前选中的语言：同一仓库被多个语言表共用
        if (!senseVoiceLanguage.isEmpty()) {
            files.language = senseVoiceLanguage;
        } else if (files.language == QLatin1String("auto")) {
            files.language = ModelConfigFactory::senseVoiceLanguageCode(settings.languageModel);
            LOG_INFO(QString("SenseVoice language: %1, repo=%2").arg(files.language, repoId));
        }
        configVar = ModelConfigFactory::buildSenseVoice(repoId, files.modelFile, files.tokenFile, files.language, files.useItn, numThreads);
        result.kind = RecognizerKind::Offline;
        break;
    }
    case ModelArch::Whisper: {
        QString code = LanguageCatalog::codeOf(settings.languageModel);
        if (code == QLatin1String("jv")) code = QStringLiteral("jw");
        configVar = ModelConfigFactory::buildWhisper(repoId, std::get<WhisperFiles>(desc->files).name, code, numThreads);
        result.kind = RecognizerKind::Offline;
        break;
    }
    case ModelArch::Moonshine: {
        configVar = ModelConfigFactory::buildMoonshine(repoId, std::get<MoonshineFiles>(desc->files), numThreads);
        result.kind = RecognizerKind::Offline;
        break;
    }
    case ModelArch::FireRedAsr: {
        configVar = ModelConfigFactory::buildFireRedAsr(repoId, std::get<FireRedAsrFiles>(desc->files), numThreads);
        result.kind = RecognizerKind::Offline;
        break;
    }
    case ModelArch::DolphinCtc: {
        bool useInt8 = repoId.contains("int8");
        configVar = ModelConfigFactory::buildDolphinCtc(repoId, useInt8, numThreads);
        result.kind = RecognizerKind::Offline;
        break;
    }
    case ModelArch::ZipformerCtcOffline: {
        auto files = std::get<SingleFileModelFiles>(desc->files);
        configVar = ModelConfigFactory::buildZipformerCtcOffline(repoId, files.modelFile, numThreads);
        result.kind = RecognizerKind::Offline;
        break;
    }
    case ModelArch::ZipformerCtcStreaming: {
        auto files = std::get<SingleFileModelFiles>(desc->files);
        configVar = ModelConfigFactory::buildZipformerCtcStreaming(repoId, files.modelFile, numThreads);
        result.kind = RecognizerKind::Online;
        break;
    }
    case ModelArch::NemoTransducer: {
        auto files = std::get<TransducerFiles>(desc->files);
        configVar = ModelConfigFactory::buildNemoTransducer(
            repoId, files.encoderFile, files.decoderFile, files.joinerFile,
            files.tokensSubfolder, files.modelSubfolder, numThreads);
        result.kind = RecognizerKind::Offline;
        break;
    }
    case ModelArch::ParaformerStreaming: {
        auto files = std::get<ParaformerStreamingFiles>(desc->files);
        configVar = ModelConfigFactory::buildParaformerStreaming(repoId, files.encoderFile, files.decoderFile, numThreads);
        result.kind = RecognizerKind::Online;
        break;
    }
    case ModelArch::TeleSpeechCtc: {
        auto files = std::get<SingleFileModelFiles>(desc->files);
        configVar = ModelConfigFactory::buildTeleSpeechCtc(repoId, files.modelFile, numThreads);
        result.kind = RecognizerKind::Offline;
        break;
    }
    case ModelArch::WenetCtcOffline: {
        auto files = std::get<SingleFileModelFiles>(desc->files);
        configVar = ModelConfigFactory::buildWenetCtcOffline(repoId, files.modelFile, numThreads);
        result.kind = RecognizerKind::Offline;
        break;
    }
    case ModelArch::OmnilingualAsr: {
        auto files = std::get<SingleFileModelFiles>(desc->files);
        configVar = ModelConfigFactory::buildOmnilingualAsr(repoId, files.modelFile, numThreads);
        result.kind = RecognizerKind::Offline;
        break;
    }
    case ModelArch::TOneCtcStreaming: {
        auto files = std::get<SingleFileModelFiles>(desc->files);
        configVar = ModelConfigFactory::buildTOneCtcStreaming(repoId, files.modelFile, numThreads);
        result.kind = RecognizerKind::Online;
        break;
    }
    case ModelArch::FunasrNano: {
        auto files = std::get<FunasrFiles>(desc->files);
        files.hotwords = HotwordPrompt::build(hotwords);
        logPromptHotwords(repoId, hotwords, files.hotwords);
        configVar = ModelConfigFactory::buildFunasrNano(repoId, files, numThreads);
        result.kind = RecognizerKind::Offline;
        break;
    }
    case ModelArch::Canary: {
        auto files = std::get<CanaryFiles>(desc->files);
        configVar = ModelConfigFactory::buildCanary(repoId, files, numThreads);
        result.kind = RecognizerKind::Offline;
        break;
    }
    case ModelArch::FireRedAsrCtc: {
        auto files = std::get<SingleFileModelFiles>(desc->files);
        configVar = ModelConfigFactory::buildFireRedAsrCtc(repoId, files.modelFile, numThreads);
        result.kind = RecognizerKind::Offline;
        break;
    }
    case ModelArch::CohereTranscribe: {
        // 语种取当前选中的语言：同一仓库在多个语言表里共用一个描述符，不能写死在表里
        const QString languageName = settings.languageModel;
        const QString code = ModelConfigFactory::cohereLanguageCode(languageName);
        if (code.isEmpty()) {
            LOG_WARN(QString("Cohere Transcribe does not support language '%1': repo=%2").arg(languageName, repoId));
            return result;
        }
        configVar = ModelConfigFactory::buildCohereTranscribe(
            repoId, std::get<CohereTranscribeFiles>(desc->files), code, numThreads);
        result.kind = RecognizerKind::Offline;
        break;
    }
    case ModelArch::Qwen3Asr: {
        auto files = std::get<Qwen3AsrFiles>(desc->files);
        files.hotwords = HotwordPrompt::build(hotwords);
        logPromptHotwords(repoId, hotwords, files.hotwords);

        QString folderName = repoId.split("/")[1];
        QString modelDir = ModelConfigFactory::getSherpaModel() + "/" + folderName;
        if (!QFile::exists(modelDir)) {
            LOG_WARN(QString("Qwen3-ASR model files not found, please install the model first: %1").arg(repoId));
            return result; 
        }

        configVar = ModelConfigFactory::buildQwen3Asr(repoId, files, numThreads);
        result.kind = RecognizerKind::Offline;
        break;
    }
    default:
        LOG_WARN("The builder for this architecture has not yet been implemented.: repo=" + repoId);
        return result;
    }


    result.recognizer = std::visit([&](auto&& config) -> RecognizerPtrVar {
        using T = std::decay_t<decltype(config)>;
        if constexpr (std::is_same_v<T, std::monostate>) {
            return std::monostate{};
        } else {
            if (!hotwords.isEmpty() && SupportsHotwords(repoId)) {
                if constexpr (requires { config.hotwords_buf; }) {
                    config.hotwords_buf = hotwords.toStdString();
                }
                if constexpr (requires { config.hotwords_score; }) {
                    config.hotwords_score = hotscores;
                }
                if constexpr (requires { config.decoding_method; }) {
                    config.decoding_method = "modified_beam_search";
                }
                LOG_DEBUG(QString("Hotwords applied for arch=%1, score=%2").arg(int(desc->arch)).arg(hotscores));
            }
            else if (!hotwords.isEmpty()) {
                LOG_WARN(QString("Hotwords configured but architecture does not support contextual biasing, ignored: %1").arg(repoId));
            }

            // GPU 变体用 CUDA，失败不回退 CPU：回退会悄悄变慢，让用户误以为 GPU 在工作
            const char* provider = wantCuda ? "cuda" : "cpu";
            config.model_config.provider = provider;
            if (wantCuda) {
                try {
                    LOG_DEBUG("Creating recognizer with provider=cuda");
                    if constexpr (std::is_same_v<T, sherpa_onnx::cxx::OfflineRecognizerConfig>) {
                        auto r = std::make_unique<sherpa_onnx::cxx::OfflineRecognizer>(sherpa_onnx::cxx::OfflineRecognizer::Create(config));
                        LOG_INFO("Recognizer created, provider=cuda");
                        result.provider = GpuProvider::Cuda;
                        return r;
                    } else {
                        auto r = std::make_unique<sherpa_onnx::cxx::OnlineRecognizer>(sherpa_onnx::cxx::OnlineRecognizer::Create(config));
                        LOG_INFO("Recognizer created, provider=cuda");
                        result.provider = GpuProvider::Cuda;
                        return r;
                    }
                }
                catch (const std::exception& e) {
                    LOG_ERROR(QString("CUDA initialization failed (no CPU fallback): %1").arg(e.what()));
                    result.cudaFailed = true;
                    result.failReason = QString::fromUtf8(e.what());
                }
                catch (...) {
                    LOG_ERROR("CUDA initialization failed (no CPU fallback): unknown hardware/driver error");
                    result.cudaFailed = true;
                    result.failReason = QStringLiteral("unknown hardware/driver error");
                }
                return std::monostate{};
            }

            try {
                LOG_DEBUG("Creating recognizer with provider=cpu");
                if constexpr (std::is_same_v<T, sherpa_onnx::cxx::OfflineRecognizerConfig>) {
                    auto r = std::make_unique<sherpa_onnx::cxx::OfflineRecognizer>(sherpa_onnx::cxx::OfflineRecognizer::Create(config));
                    LOG_INFO("Recognizer created, provider=cpu");
                    result.provider = GpuProvider::Cpu;
                    return r;
                }
                else {
                    auto r = std::make_unique<sherpa_onnx::cxx::OnlineRecognizer>(sherpa_onnx::cxx::OnlineRecognizer::Create(config));
                    LOG_INFO("Recognizer created, provider=cpu");
                    result.provider = GpuProvider::Cpu;
                    return r;
                }
            }
            catch (const std::exception& e) {
                LOG_ERROR(QString("Failed to create recognizer on CPU: %1").arg(e.what()));
            }
            catch (...) {
                LOG_ERROR(QString("Failed to create recognizer on CPU due to an unknown error."));
            }
            return std::monostate{};
        }
    }, configVar);

    result.repoId = repoId;
    result.isLoaded = ModelLoadCheck::usable(result.recognizer);
    if (!result.isLoaded && !std::holds_alternative<std::monostate>(result.recognizer))
        LOG_ERROR(QString("Recognizer is empty, model files are missing or invalid: %1").arg(repoId));
    return result;
}
