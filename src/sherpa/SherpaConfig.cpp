#include "HotwordPrompt.h"
#include "SherpaConfig.h"
#include <QFileInfo>
#include <QFile>
#include <QCoreApplication>
#include <QDir>
#include <QHash>
#include <QSet>
#include <QDebug>
#include "installers/CudaPlatform.h"
#include "sherpa/LanguageCatalog.h"
#include "sherpa/ModelBenchmarks.h"
#include "sherpa/ModelLoadCheck.h"
#include "sherpa/GpuVariant.h"
#include "utils/AppPaths.h"
#include "utils/Logger.h"



namespace InstallMarker {

    namespace {
        QString markerPath(const QString& modelDir)
        {
            return QDir(modelDir).absoluteFilePath(QStringLiteral(".installing"));
        }
    }

    bool isInstalled(const QString& modelDir)
    {
        return QFileInfo(modelDir).isDir() && !QFile::exists(markerPath(modelDir));
    }

    bool isIncomplete(const QString& modelDir)
    {
        return QFileInfo(modelDir).isDir() && QFile::exists(markerPath(modelDir));
    }

    bool markInstalling(const QString& modelDir)
    {
        if (!QDir().mkpath(modelDir)) return false;
        QFile marker(markerPath(modelDir));
        if (marker.exists()) return true;
        return marker.open(QIODevice::WriteOnly);
    }

    void markComplete(const QString& modelDir)
    {
        QFile::remove(markerPath(modelDir));
    }

}

QString ModelConfigFactory::getSherpaRoot()
{
    return AppPaths::sherpaRoot();
}

QString ModelConfigFactory::getSherpaModel()
{
    return AppPaths::sherpaModelsDir();
}


QUrl ModelConfigFactory::getHfUrl(const QString& repoId, const QString& subfolder, const QString& filename) {
    // "@后缀" 只用于区分同一仓库里的多份权重（各自的 id 与安装目录），不属于 HF 地址
    QString path = repoId.section('@', 0, 0) + "/resolve/main";
    if (!subfolder.isEmpty() && subfolder != ".") {
        path += "/" + subfolder;
    }
    return QUrl("https://huggingface.co/" + path + "/" + filename);
}

QString ModelConfigFactory::buildLocalPath(const QString& repoId, const QString& subfolder, const QString& filename) {
    QString repoName = repoId.split("/").last();
    QString modelPath = getSherpaModel();
    QString path = subfolder.isEmpty() ? 
        modelPath + "/" + repoName + "/" + filename : 
        modelPath + "/" + repoName + "/" + subfolder + "/" + filename;
    return path;
}

QString ModelConfigFactory::getTokensPath(const QString& repoId) {
    QString path = buildLocalPath(repoId, "", "tokens.txt");
	return path;
}

QString ModelConfigFactory::getModelPath(const QString& repoId, const QString& subfolder, const QString& filename) {
	return buildLocalPath(repoId, subfolder, filename);
}

sherpa_onnx::cxx::OfflineRecognizerConfig ModelConfigFactory::buildParaformer(
    const QString& repoId,
    const QString& modelFile,
    const QString& tokensFile,
    int numThreads)
{
    sherpa_onnx::cxx::OfflineRecognizerConfig config;
    config.model_config.tokens = getModelPath(repoId, "", tokensFile).toStdString();
    config.model_config.paraformer.model = getModelPath(repoId, "", modelFile).toStdString();
    config.model_config.num_threads = numThreads;
    return config;
}

sherpa_onnx::cxx::OfflineRecognizerConfig ModelConfigFactory::buildSenseVoice(
    const QString& repoId,
    const QString& modelFile,
    const QString& tokensFile,
    const QString& language,
    bool useItn,
    int numThreads)
{
    sherpa_onnx::cxx::OfflineRecognizerConfig config;
    config.model_config.tokens = getModelPath(repoId, "", tokensFile).toStdString();
    config.model_config.sense_voice.model = getModelPath(repoId, "", modelFile).toStdString();
    config.model_config.sense_voice.language = language.toStdString();
    config.model_config.sense_voice.use_itn = useItn;
    config.model_config.num_threads = numThreads;
    return config;
}

sherpa_onnx::cxx::OfflineRecognizerConfig ModelConfigFactory::buildOfflineTransducer(
    const QString& repoId,
    const QString& encoderFile,
    const QString& decoderFile,
    const QString& joinerFile,
    const QString& tokensSubfolder,  
    const QString& modelSubfolder,  
    int maxActivePaths,
    int numThreads)
{
    sherpa_onnx::cxx::OfflineRecognizerConfig config;
    config.max_active_paths = maxActivePaths;
    config.model_config.tokens = getModelPath(repoId, tokensSubfolder, "tokens.txt").toStdString();
    config.model_config.transducer.encoder = getModelPath(repoId, modelSubfolder, encoderFile).toStdString();
    config.model_config.transducer.decoder = getModelPath(repoId, modelSubfolder, decoderFile).toStdString();
    config.model_config.transducer.joiner = getModelPath(repoId, modelSubfolder, joinerFile).toStdString();
    config.model_config.num_threads = numThreads;
    return config;
}


sherpa_onnx::cxx::OnlineRecognizerConfig ModelConfigFactory::buildOnlineTransducer(
    const QString& repoId,
    const QString& encoderFile,
    const QString& decoderFile,
    const QString& joinerFile,
    int maxActivePaths,
    int numThreads)
{
    sherpa_onnx::cxx::OnlineRecognizerConfig config;
    config.max_active_paths = maxActivePaths;
    config.model_config.tokens = getModelPath(repoId, "", "tokens.txt").toStdString();
    config.model_config.transducer.encoder = getModelPath(repoId, "", encoderFile).toStdString();
    config.model_config.transducer.decoder = getModelPath(repoId, "", decoderFile).toStdString();
    config.model_config.transducer.joiner = getModelPath(repoId, "", joinerFile).toStdString();
    config.model_config.num_threads = numThreads;
    return config;
}


sherpa_onnx::cxx::OfflineRecognizerConfig ModelConfigFactory::buildNemoCtc(
    const QString& repoId, const QString& modelFile, int numThreads)
{
    sherpa_onnx::cxx::OfflineRecognizerConfig config;
    config.model_config.tokens = getTokensPath(repoId).toStdString();
    config.model_config.nemo_ctc.model = getModelPath(repoId, "", modelFile).toStdString();
    config.model_config.num_threads = numThreads;
    return config;
}


sherpa_onnx::cxx::OfflineRecognizerConfig ModelConfigFactory::buildWhisper(
    const QString& repoId, const QString& name, const QString& languageCode, int numThreads)
{
    sherpa_onnx::cxx::OfflineRecognizerConfig config;
    if (!languageCode.isEmpty() && !name.endsWith(QLatin1String(".en")))
        config.model_config.whisper.language = languageCode.toStdString();
    // 官方仓库的文件名带 "<name>-" 前缀；自托管的微调模型（如 KB-Whisper）用 encoder.int8.onnx 等朴素文件名，name 留空
    const QString prefix = name.isEmpty() ? QString() : name + QLatin1Char('-');
    config.model_config.tokens = getModelPath(repoId, "", prefix + "tokens.txt").toStdString();
    config.model_config.whisper.encoder = getModelPath(repoId, "", prefix + "encoder.int8.onnx").toStdString();
    config.model_config.whisper.decoder = getModelPath(repoId, "", prefix + "decoder.int8.onnx").toStdString();
    config.model_config.num_threads = numThreads;
    return config;
}

sherpa_onnx::cxx::OfflineRecognizerConfig ModelConfigFactory::buildMoonshine(
    const QString& repoId, const MoonshineFiles& files, int numThreads)
{
    // 空文件名保持空串：sherpa 据此区分 v1（四文件）与 v2（merged decoder）
    auto path = [&](const QString& file) {
        return file.isEmpty() ? std::string() : getModelPath(repoId, "", file).toStdString();
    };
    sherpa_onnx::cxx::OfflineRecognizerConfig config;
    config.model_config.tokens = path(files.tokensFile);
    config.model_config.moonshine.preprocessor = path(files.preprocessorFile);
    config.model_config.moonshine.encoder = path(files.encoderFile);
    config.model_config.moonshine.uncached_decoder = path(files.uncachedDecoderFile);
    config.model_config.moonshine.cached_decoder = path(files.cachedDecoderFile);
    config.model_config.moonshine.merged_decoder = path(files.mergedDecoderFile);
    config.model_config.num_threads = numThreads;
    return config;
}

sherpa_onnx::cxx::OfflineRecognizerConfig ModelConfigFactory::buildFireRedAsr(
    const QString& repoId,
    const FireRedAsrFiles& files,
    int numThreads)
{
    sherpa_onnx::cxx::OfflineRecognizerConfig config;
    config.model_config.tokens = getModelPath(repoId, "", files.tokensFile).toStdString();
    config.model_config.fire_red_asr.encoder = getModelPath(repoId, "", files.encoderFile).toStdString();
    config.model_config.fire_red_asr.decoder = getModelPath(repoId, "", files.decoderFile).toStdString();
    config.model_config.num_threads = numThreads;
    return config;
}

sherpa_onnx::cxx::OfflineRecognizerConfig ModelConfigFactory::buildDolphinCtc(const QString& repoId, bool useInt8, int numThreads)
{
    sherpa_onnx::cxx::OfflineRecognizerConfig config;
    config.model_config.tokens = getModelPath(repoId, "", "tokens.txt").toStdString();
    config.model_config.dolphin.model = getModelPath(repoId, "", useInt8 ? "model.int8.onnx" : "model.onnx").toStdString();
    config.model_config.num_threads = numThreads;
    return config;
}


sherpa_onnx::cxx::OfflineRecognizerConfig ModelConfigFactory::buildZipformerCtcOffline(
    const QString& repoId, const QString& modelFile, int numThreads)
{
    sherpa_onnx::cxx::OfflineRecognizerConfig config;
    config.model_config.tokens = getModelPath(repoId, "", "tokens.txt").toStdString();
    config.model_config.zipformer_ctc.model = getModelPath(repoId, "", modelFile).toStdString();
    config.model_config.num_threads = numThreads;
    return config;
}

sherpa_onnx::cxx::OnlineRecognizerConfig ModelConfigFactory::buildZipformerCtcStreaming(
    const QString& repoId, const QString& modelFile, int numThreads)
{
    std::string tokenFilePath = getModelPath(repoId, "", "tokens.txt").toStdString();
    std::string modelFilePath = getModelPath(repoId, "", modelFile).toStdString();

    sherpa_onnx::cxx::FeatureConfig featConfig;
    featConfig.sample_rate = 16000;
    featConfig.feature_dim = 80;

    sherpa_onnx::cxx::OnlineRecognizerConfig config;
    config.feat_config = featConfig;
    config.model_config.tokens = tokenFilePath;
    config.model_config.zipformer2_ctc.model = modelFilePath;
    config.model_config.num_threads = numThreads;
    return config;
}

sherpa_onnx::cxx::OfflineRecognizerConfig ModelConfigFactory::buildNemoTransducer(
    const QString& repoId,
    const QString& encoderFile, const QString& decoderFile, const QString& joinerFile,
    const QString& tokensSubfolder, const QString& modelSubfolder,
    int numThreads)
{
    sherpa_onnx::cxx::FeatureConfig featConfig;
    featConfig.sample_rate = 16000;
    featConfig.feature_dim = 80;

    sherpa_onnx::cxx::OfflineRecognizerConfig config;
    config.feat_config = featConfig;
    config.max_active_paths = 4;
    config.model_config.tokens = getModelPath(repoId, tokensSubfolder, "tokens.txt").toStdString();
    config.model_config.transducer.encoder = getModelPath(repoId, modelSubfolder, encoderFile).toStdString();
    config.model_config.transducer.decoder = getModelPath(repoId, modelSubfolder, decoderFile).toStdString();
    config.model_config.transducer.joiner = getModelPath(repoId, modelSubfolder, joinerFile).toStdString();
    config.model_config.num_threads = numThreads;
    return config;
}

sherpa_onnx::cxx::OnlineRecognizerConfig ModelConfigFactory::buildParaformerStreaming(
    const QString& repoId,
    const QString& encoderFile, const QString& decoderFile,
    int numThreads)
{
    sherpa_onnx::cxx::OnlineRecognizerConfig config;
    config.model_config.tokens = getModelPath(repoId, "", "tokens.txt").toStdString();
    config.model_config.paraformer.encoder = getModelPath(repoId, "", encoderFile).toStdString();
    config.model_config.paraformer.decoder = getModelPath(repoId, "", decoderFile).toStdString();
    config.model_config.num_threads = numThreads;
    return config;
}

sherpa_onnx::cxx::OfflineRecognizerConfig ModelConfigFactory::buildTeleSpeechCtc(
    const QString& repoId, const QString& modelFile, int numThreads)
{
    sherpa_onnx::cxx::OfflineRecognizerConfig config;
    config.model_config.tokens = getModelPath(repoId, "", "tokens.txt").toStdString();
    config.model_config.telespeech_ctc = getModelPath(repoId, "", modelFile).toStdString();
    config.model_config.num_threads = numThreads;
    return config;
}

sherpa_onnx::cxx::OfflineRecognizerConfig ModelConfigFactory::buildWenetCtcOffline(
    const QString& repoId, const QString& modelFile, int numThreads)
{
    sherpa_onnx::cxx::OfflineRecognizerConfig config;
    config.model_config.tokens = getModelPath(repoId, "", "tokens.txt").toStdString();
    config.model_config.wenet_ctc.model = getModelPath(repoId, "", modelFile).toStdString();
    config.model_config.num_threads = numThreads;
    return config;
}

sherpa_onnx::cxx::OfflineRecognizerConfig ModelConfigFactory::buildOmnilingualAsr(
    const QString& repoId, const QString& modelFile, int numThreads)
{
    sherpa_onnx::cxx::OfflineRecognizerConfig config;
    config.model_config.tokens = getModelPath(repoId, "", "tokens.txt").toStdString();
    config.model_config.omnilingual.model = getModelPath(repoId, "", modelFile).toStdString();
    config.model_config.num_threads = numThreads;
    return config;
}

sherpa_onnx::cxx::OnlineRecognizerConfig ModelConfigFactory::buildTOneCtcStreaming(
    const QString& repoId, const QString& modelFile,int numThreads)
{
    sherpa_onnx::cxx::OnlineRecognizerConfig config;
    config.model_config.tokens = getModelPath(repoId, "", "tokens.txt").toStdString();
    config.model_config.t_one_ctc.model = getModelPath(repoId, "", modelFile).toStdString();
    config.model_config.num_threads = numThreads;
    return config;
}


sherpa_onnx::cxx::OfflineRecognizerConfig ModelConfigFactory::buildFunasrNano(
    const QString& repoId,
    const FunasrFiles& files,
    int numThreads)
{
    sherpa_onnx::cxx::OfflineRecognizerConfig config;
	config.model_config.funasr_nano.hotwords = files.hotwords.toStdString();
    config.model_config.funasr_nano.embedding = getModelPath(repoId, "", files.embeddingFile).toStdString();
    config.model_config.funasr_nano.encoder_adaptor = getModelPath(repoId, "", files.encoderAdaptorFile).toStdString();
    config.model_config.funasr_nano.llm = getModelPath(repoId, "", files.llmFile).toStdString();

    QString tokenizerJsonPath = getModelPath(repoId, files.tokenizerSubfolder, files.tokenizerJsonFile);
    getModelPath(repoId, files.tokenizerSubfolder, files.mergesFile);
    getModelPath(repoId, files.tokenizerSubfolder, files.vocabFile);

    QFileInfo tokenizerFileInfo(tokenizerJsonPath);
    QString tokenizerDir = tokenizerFileInfo.absolutePath();

    config.model_config.funasr_nano.tokenizer = tokenizerDir.toStdString();
    config.model_config.num_threads = numThreads;
    return config;
}


sherpa_onnx::cxx::OfflineRecognizerConfig ModelConfigFactory::buildQwen3Asr(
    const QString& repoId,
    const Qwen3AsrFiles& files,
    int numThreads)
{
    QString folderName = repoId.split("/")[1];
    QString modelDir = getSherpaModel() + "/" + folderName;

    sherpa_onnx::cxx::OfflineRecognizerConfig config;
    config.model_config.qwen3_asr.tokenizer = QDir(modelDir).filePath(files.tokenizer).toStdString();
    config.model_config.qwen3_asr.encoder = QDir(modelDir).filePath(files.encoderFile).toStdString();
    config.model_config.qwen3_asr.decoder = QDir(modelDir).filePath(files.decoderFile).toStdString();
    config.model_config.qwen3_asr.conv_frontend = QDir(modelDir).filePath(files.convFile).toStdString();
    config.model_config.qwen3_asr.hotwords = files.hotwords.toStdString();

    config.model_config.num_threads = numThreads;
    return config;
}

sherpa_onnx::cxx::OfflineRecognizerConfig ModelConfigFactory::buildCanary(
    const QString& repoId,
    const CanaryFiles& files,
    int numThreads)
{
    sherpa_onnx::cxx::OfflineRecognizerConfig config;

    config.model_config.canary.encoder = getModelPath(repoId, "", files.encoderFile).toStdString();
    config.model_config.canary.decoder = getModelPath(repoId, "", files.decoderFile).toStdString();
    config.model_config.canary.src_lang = files.srcLang.toStdString();
    config.model_config.canary.tgt_lang = files.tgtLang.toStdString();
    config.model_config.canary.use_pnc = files.usePnc;

    config.model_config.tokens = getTokensPath(repoId).toStdString();
    config.model_config.num_threads = numThreads;
    return config;
}

sherpa_onnx::cxx::OfflineRecognizerConfig ModelConfigFactory::buildFireRedAsrCtc(
    const QString& repoId, const QString& modelFile, int numThreads)
{
    sherpa_onnx::cxx::OfflineRecognizerConfig config;
    config.model_config.tokens = getTokensPath(repoId).toStdString();
    config.model_config.fire_red_asr_ctc.model = getModelPath(repoId, "", modelFile).toStdString();
    config.model_config.num_threads = numThreads;
    return config;
}

// Cohere Transcribe：encoder 的外部权重 .data 由 onnxruntime 按 .onnx 所在目录自动加载，这里不用传
sherpa_onnx::cxx::OfflineRecognizerConfig ModelConfigFactory::buildCohereTranscribe(
    const QString& repoId, const CohereTranscribeFiles& files, const QString& languageCode, int numThreads)
{
    sherpa_onnx::cxx::OfflineRecognizerConfig config;
    config.model_config.tokens = getModelPath(repoId, "", files.tokensFile).toStdString();
    config.model_config.cohere_transcribe.encoder = getModelPath(repoId, "", files.encoderFile).toStdString();
    config.model_config.cohere_transcribe.decoder = getModelPath(repoId, "", files.decoderFile).toStdString();
    config.model_config.cohere_transcribe.language = languageCode.toStdString();
    config.model_config.cohere_transcribe.use_punct = files.usePunct;
    config.model_config.cohere_transcribe.use_itn = files.useItn;
    config.model_config.num_threads = numThreads;
    return config;
}

// 语言名 → 代码统一由 LanguageCatalog 提供；这里只列各模型支持的代码
QString ModelConfigFactory::cohereLanguageCode(const QString& languageName)
{
    static const QSet<QString> kSupported = {"en", "fr", "de", "it", "es", "pt", "el", "nl", "pl", "zh", "ja", "ko", "vi", "ar"};
    const QString code = LanguageCatalog::codeOf(languageName);
    return kSupported.contains(code) ? code : QString();
}

QString ModelConfigFactory::senseVoiceLanguageCode(const QString& languageName)
{
    static const QSet<QString> kSupported = {"zh", "en", "ja", "ko", "yue"};
    const QString code = LanguageCatalog::codeOf(languageName);
    return kSupported.contains(code) ? code : QStringLiteral("auto");
}


namespace {
const std::pair<QString, ModelDescriptor> kParakeetV3 =
    {"csukuangfj/sherpa-onnx-nemo-parakeet-tdt-0.6b-v3-int8",
        {ModelArch::NemoTransducer, "Nemo Transducer (多语言)"}};
// 以下四个是各语言专用模型，FLEURS test 实测（sherpa-onnx 1.13.8）均明显超过 Omnilingual 1B：
// 丹麦语 90.6 / 80.6、立陶宛语 91.5 / 77.2、瑞典语 92.1 / 82.1、克罗地亚语 81.7 / 68.9。
// 仓库由本项目托管（int8 导出 + 词表 + 许可证说明）；丹麦语 parakeet 的许可证是 NVIDIA Open Model License，随仓库附全文
const std::pair<QString, ModelDescriptor> kParakeetDanish =
    {"Sporer/sherpa-onnx-parakeet-rnnt-110m-da-dk-int8",
        {ModelArch::NemoTransducer, "NeMo Parakeet RNNT 110M (丹麦语)"}};
const std::pair<QString, ModelDescriptor> kParakeetLithuanian =
    {"Sporer/sherpa-onnx-parakeet-tdt-0.6b-lt-v4-int8",
        {ModelArch::NemoTransducer, "Parakeet TDT 0.6B (立陶宛语)"}};
const std::pair<QString, ModelDescriptor> kKbWhisperSmallSwedish =
    {"Sporer/sherpa-onnx-kb-whisper-small-int8",
        {ModelArch::Whisper, WhisperFiles{.name = ""}, "KB-Whisper small (瑞典语)"}};
// 海地克里奥尔语社区微调 Whisper，均用 CMU 语料训练，经 tools/asr_bench/export_hf_whisper.py 转换
const std::pair<QString, ModelDescriptor> kWhisperSmallHaitianMk =
    {"Sporer/sherpa-onnx-whisper-small-haitian-misterkissi-int8",
        {ModelArch::Whisper, WhisperFiles{.name = ""}, "Whisper small 海地语 (misterkissi)"}};
const std::pair<QString, ModelDescriptor> kWhisperMediumHaitian =
    {"Sporer/sherpa-onnx-whisper-medium-haitian-phatjmo-int8",
        {ModelArch::Whisper, WhisperFiles{.name = ""}, "Whisper medium 海地语 (phatjmo)"}};
const std::pair<QString, ModelDescriptor> kWhisperSmallHaitian =
    {"Sporer/sherpa-onnx-whisper-small-haitian-int8",
        {ModelArch::Whisper, WhisperFiles{.name = ""}, "Whisper small 海地语 (ZeeshanGeoPk)"}};
const std::pair<QString, ModelDescriptor> kFastConformerCroatian =
    {"Sporer/sherpa-onnx-stt-hr-fastconformer-hybrid-large-pc-int8",
        {ModelArch::NemoTransducer, "NeMo FastConformer (克罗地亚语)"}};
const std::pair<QString, ModelDescriptor> kNemoFastConformer10Lang =
    {"csukuangfj/sherpa-onnx-nemo-fast-conformer-transducer-be-de-en-es-fr-hr-it-pl-ru-uk-20k",
        {ModelArch::NemoTransducer,
         TransducerFiles{
             .modelSubfolder = "",
             .tokensSubfolder = "",
             .encoderFile = "encoder.onnx",
             .decoderFile = "decoder.onnx",
             .joinerFile = "joiner.onnx"
         }, "NeMo FastConformer Transducer (白/德/英/西/法/克罗地亚/意/波兰/俄/乌)"}};
const std::pair<QString, ModelDescriptor> kFunasrSenseVoice =
    {"csukuangfj/sherpa-onnx-sense-voice-funasr-nano-int8-2025-12-17",
        {ModelArch::SenseVoice, "SenseVoice (Funasr-Nano 多语言)"}};
const std::pair<QString, ModelDescriptor> kFunasrNano =
    {"csukuangfj/sherpa-onnx-funasr-nano-int8-2025-12-30", {ModelArch::FunasrNano}};
// GPU 变体（fp16）所在的 HF 账号；空串 = 还没上传，不登记变体，避免列表出现必然下载失败的选项
const QString kQwen3GpuOwner = "Sporer";
QString qwen3GpuRepo(const QString& size)
{
    return kQwen3GpuOwner.isEmpty() ? QString() : kQwen3GpuOwner + "/sherpa-onnx-qwen3-asr-" + size + "-fp16";
}

const std::pair<QString, ModelDescriptor> kQwen3Asr = [] {
    ModelDescriptor d{ModelArch::Qwen3Asr};
    d.gpuRepoId = qwen3GpuRepo("0.6B");
    return std::make_pair(QString("k2-fsa/sherpa-onnx-qwen3-asr-0.6B-int8-2026-03-25"), d);
}();

// GPU 变体是 CPU 行的"加速组件"，只登记进模型表供安装与加载；权重单文件按清单下载，无 .int8 后缀
struct GpuVariantRow {
    QString cpuRepoId;
    std::pair<QString, ModelDescriptor> row;
};
const std::vector<GpuVariantRow>& GpuVariantRows()
{
    static const std::vector<GpuVariantRow> rows = [] {
        std::vector<GpuVariantRow> r;
        if (kQwen3GpuOwner.isEmpty()) return r;
        Qwen3AsrFiles f;
        f.encoderFile = "encoder.onnx";
        f.decoderFile = "decoder.onnx";
        f.tokenizerFiles = {"merges.txt", "vocab.json", "tokenizer_config.json"};
        ModelDescriptor d{ModelArch::Qwen3Asr, f, "Qwen3-ASR 0.6B (GPU)"};
        d.gpuVariant = true;
        d.approxSizeMb = 1900;
        r.push_back({kQwen3Asr.first, {qwen3GpuRepo("0.6B"), d}});
        return r;
    }();
    return rows;
}
const std::pair<QString, ModelDescriptor> kWhisperBase =
    {"csukuangfj/sherpa-onnx-whisper-base",
        {ModelArch::Whisper, WhisperFiles{.name = "base"}, "Whisper_base (OpenAI/多语言)"}};
const std::pair<QString, ModelDescriptor> kOmnilingual300M =
    {"csukuangfj/sherpa-onnx-omnilingual-asr-1600-languages-300M-ctc-int8-2025-11-12",
        {ModelArch::OmnilingualAsr, SingleFileModelFiles{.modelFile = "model.int8.onnx"}, "Omnilingual (多语言) (small)"}};
// FireRedASR2 CTC 已测（中文 90.2 / RTF 0.58，粤语 92.3 / 0.66），准确度与速度都不如现有模型，未列入
// 约 2.9 GB，CPU 上偏慢，更适合文件转录；必须指定语种，没有自动识别
const std::pair<QString, ModelDescriptor> kCohereTranscribe =
    {"csukuangfj2/sherpa-onnx-cohere-transcribe-14-lang-int8-2026-04-01", {ModelArch::CohereTranscribe}};
// Cohere Transcribe 2.0 Nano（450M，int8，约 520 MB）：自行转成 sherpa 的 encoder/decoder 双图布局并托管。
// 只放进实测在 sherpa 1.13.x 下不低于 2B 的 9 个语种；中日会因字节回退 token 被逐个 ITN 清空而丢字，
// 希/波/阿被 sherpa 写死的每秒 6 token 上限截断，这五种语言升级 sherpa 前不要加。同样必须指定语种
const std::pair<QString, ModelDescriptor> kCohereNano =
    {"Sporer/sherpa-onnx-cohere-transcribe-2.0-nano-int8",
        {ModelArch::CohereTranscribe,
            CohereTranscribeFiles{
                .encoderFile = "encoder.onnx", .encoderDataFile = "encoder.onnx.data",
                .decoderFile = "decoder.onnx", .decoderDataFile = "decoder.onnx.data"},
            "Cohere Transcribe 2 Nano (多语言)"}};
const std::pair<QString, ModelDescriptor> kOmnilingual1B =
    {"csukuangfj/sherpa-onnx-omnilingual-asr-1600-languages-1B-ctc-int8-2025-11-12",
        {ModelArch::OmnilingualAsr, SingleFileModelFiles{.modelFile = "model.int8.onnx"}, "Omnilingual (多语言) (base)"}};
}

// 各语言表按 FLEURS 实测得分从高到低排列（首项为切换语言时的默认选中）。
// 表里列的是"能跑这门语言"的模型；实测准确度不够的由 UsableLanguageTables() 统一过滤，不必逐表手删
const std::vector<std::pair<QString, ModelDescriptor>>& ChineseModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        {"k2-fsa/sherpa-onnx-qwen3-asr-0.6B-int8-2026-03-25",
            {ModelArch::Qwen3Asr}},
        {"csukuangfj/sherpa-onnx-funasr-nano-int8-2025-12-30",
            {ModelArch::FunasrNano}},
        {"csukuangfj/sherpa-onnx-zipformer-ctc-zh-int8-2025-07-03",
            {ModelArch::ZipformerCtcOffline, SingleFileModelFiles{.modelFile = "model.int8.onnx"}}},
        {"csukuangfj/sherpa-onnx-sense-voice-zh-en-ja-ko-yue-2024-07-17",
            {ModelArch::SenseVoice}},
        {"csukuangfj/sherpa-onnx-paraformer-zh-2024-03-09",
            {ModelArch::Paraformer, SingleFileModelFiles{.modelFile = "model.int8.onnx"}}},
        {"zrjin/icefall-asr-zipformer-multi-zh-en-2023-11-22", {
            ModelArch::TransducerOffline,
            TransducerFiles{
                .modelSubfolder = "exp",
                .tokensSubfolder = "data/lang_bbpe_2000",
                .encoderFile = "encoder-epoch-34-avg-19.int8.onnx",
                .decoderFile = "decoder-epoch-34-avg-19.onnx",
                .joinerFile = "joiner-epoch-34-avg-19.int8.onnx"
            }
        }},
        kFunasrSenseVoice,
        kOmnilingual1B,        
        kOmnilingual300M,
        kWhisperBase,
        kCohereTranscribe,
    };
    return table;
}


const std::vector<std::pair<QString, ModelDescriptor>>& EnglishModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        {"csukuangfj/sherpa-onnx-whisper-small.en",
            {ModelArch::Whisper, WhisperFiles{.name = "small.en"}, "Whisper_small (OpenAI)"}},
        {"csukuangfj/sherpa-onnx-sense-voice-zh-en-ja-ko-yue-2024-07-17",
            {ModelArch::SenseVoice}},
        {"csukuangfj/sherpa-onnx-whisper-base.en",
            {ModelArch::Whisper, WhisperFiles{.name = "base.en"}, "Whisper_base (OpenAI)"}},
        {"csukuangfj/sherpa-onnx-paraformer-en-2024-03-09",
            {ModelArch::Paraformer, SingleFileModelFiles{.modelFile = "model.int8.onnx"}}},
        {"csukuangfj/sherpa-onnx-nemo-parakeet-tdt-0.6b-v3-int8",
            {ModelArch::NemoTransducer}},
        {"csukuangfj/sherpa-onnx-whisper-tiny.en",
            {ModelArch::Whisper, WhisperFiles{.name = "tiny.en"}, "Whisper_tiny (OpenAI)"}},
        {"csukuangfj/sherpa-onnx-nemo-fast-conformer-transducer-be-de-en-es-fr-hr-it-pl-ru-uk-20k",
            {ModelArch::NemoTransducer,
             TransducerFiles{
                 .modelSubfolder = "",             
                 .tokensSubfolder = "",
                 .encoderFile = "encoder.onnx",
                 .decoderFile = "decoder.onnx",
                 .joinerFile = "joiner.onnx"
             },"NeMo FastConformer Transducer (白/德/英/西/法/克罗地亚/意/波兰/俄/乌)"}},
        {"csukuangfj/sherpa-onnx-moonshine-base-en-int8",
            {ModelArch::Moonshine}},
        kFunasrSenseVoice,
        kFunasrNano,
        kOmnilingual1B,
        kOmnilingual300M,
        kWhisperBase,
        kCohereTranscribe,
        kCohereNano,
    };
    return table;
}


const std::vector<std::pair<QString, ModelDescriptor>>& Qwen3AsrModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        {"k2-fsa/sherpa-onnx-qwen3-asr-0.6B-int8-2026-03-25",
            {ModelArch::Qwen3Asr}},
    };
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& MultiLingualModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        {"csukuangfj/sherpa-onnx-dolphin-base-ctc-multi-lang-int8-2025-04-02",
            {ModelArch::DolphinCtc, "Dolphin CTC (base)"}},
        {"csukuangfj/sherpa-onnx-dolphin-small-ctc-multi-lang-int8-2025-04-02",
            {ModelArch::DolphinCtc, "Dolphin CTC (small)"}},
    };
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& RussianModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        {"csukuangfj/sherpa-onnx-nemo-transducer-giga-am-v3-russian-2025-12-16",
                {ModelArch::NemoTransducer, TransducerFiles{
                .modelSubfolder = "",
                .tokensSubfolder = "",
                .encoderFile = "encoder.int8.onnx",
                .decoderFile = "decoder.onnx",
                .joinerFile = "joiner.onnx"
                }, "Nemo Transducer v3"}},
        {"csukuangfj/sherpa-onnx-nemo-transducer-punct-giga-am-v3-russian-2025-12-16",
                {ModelArch::NemoTransducer, TransducerFiles{
                .modelSubfolder = "",
                .tokensSubfolder = "",
                .encoderFile = "encoder.int8.onnx",
                .decoderFile = "decoder.onnx",
                .joinerFile = "joiner.onnx"
                }, "Nemo Transducer (带标点)"}},
        {"csukuangfj/sherpa-onnx-nemo-ctc-giga-am-v2-russian-2025-04-19",
                {ModelArch::NemoCtc, SingleFileModelFiles{.modelFile = "model.int8.onnx"},"Nemo CTC v2"}},
        {"csukuangfj/sherpa-onnx-nemo-ctc-giga-am-v3-russian-2025-12-16",
                {ModelArch::NemoCtc, SingleFileModelFiles{.modelFile = "model.int8.onnx"}, "Nemo CTC v3"}},
        {"csukuangfj/sherpa-onnx-nemo-transducer-giga-am-v2-russian-2025-04-19",
                {ModelArch::NemoTransducer, TransducerFiles{
                .modelSubfolder = "",
                .tokensSubfolder = "",
                .encoderFile = "encoder.int8.onnx",
                .decoderFile = "decoder.onnx",
                .joinerFile = "joiner.onnx"
                },"Nemo Transducer v2"}},
        {"csukuangfj/sherpa-onnx-nemo-transducer-giga-am-russian-2024-10-24",
                {ModelArch::NemoTransducer, TransducerFiles{
                .modelSubfolder = "",
                .tokensSubfolder = "",
                .encoderFile = "encoder.int8.onnx",
                .decoderFile = "decoder.onnx",
                .joinerFile = "joiner.onnx"
                }, "Nemo Transducer v1"}},
        {"alphacep/vosk-model-ru",
                {ModelArch::NemoTransducer, TransducerFiles{
                .modelSubfolder = "am-onnx",
                .tokensSubfolder = "lang",
                .encoderFile = "encoder.int8.onnx",
                .decoderFile = "decoder.int8.onnx",
                .joinerFile = "joiner.int8.onnx"
                },"Nemo Transducer (base)"}},
        {"csukuangfj/sherpa-onnx-nemo-ctc-giga-am-russian-2024-10-24",
                {ModelArch::NemoCtc, SingleFileModelFiles{.modelFile = "model.int8.onnx"},"Nemo CTC v1"}},
        {"csukuangfj/sherpa-onnx-nemo-parakeet-tdt-0.6b-v3-int8",
                {ModelArch::NemoTransducer, "Nemo Transducer (多语言)"}},
        {"csukuangfj/sherpa-onnx-whisper-base",
                {ModelArch::Whisper, WhisperFiles{.name = "base"}, "Whisper_base (OpenAI/多语言)"}},
        kNemoFastConformer10Lang,
        kOmnilingual1B,
        kOmnilingual300M,
    };
    return table;
}



const std::vector<std::pair<QString, ModelDescriptor>>& CantoneseModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        // 2025-09-09 版实为 ASLP-lab WSYue 粤语微调，会把日/韩语识别成粤语，只放在粤语下
        {"csukuangfj/sherpa-onnx-sense-voice-zh-en-ja-ko-yue-int8-2025-09-09",
            {ModelArch::SenseVoice, "SenseVoice 粤语 (WSYue)"}},
        {"csukuangfj/sherpa-onnx-wenetspeech-yue-u2pp-conformer-ctc-zh-en-cantonese-int8-2025-09-10",
            {ModelArch::WenetCtcOffline, SingleFileModelFiles{.modelFile = "model.int8.onnx"}}},
        {"zrjin/icefall-asr-mdcc-zipformer-2024-03-11", {
            ModelArch::TransducerOffline,
            TransducerFiles{
                .modelSubfolder = "exp",
                .tokensSubfolder = "data/lang_char",
                // 仓库只有 epoch-45-avg-35；旧的 epoch-12-avg-8 文件名会 404
                .encoderFile = "encoder-epoch-45-avg-35.int8.onnx",
                .decoderFile = "decoder-epoch-45-avg-35.onnx",
                .joinerFile = "joiner-epoch-45-avg-35.int8.onnx"
            }
        }},
        kFunasrSenseVoice,
        kFunasrNano,
        kOmnilingual1B,
        kOmnilingual300M,
    };
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& JapaneseModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        {"csukuangfj/sherpa-onnx-sense-voice-zh-en-ja-ko-yue-2024-07-17",
            {ModelArch::SenseVoice}},
        {"reazon-research/reazonspeech-k2-v2", {
            ModelArch::TransducerOffline,
            TransducerFiles{
                .modelSubfolder = "",
                .tokensSubfolder = "",
                .encoderFile = "encoder-epoch-99-avg-1.onnx",
                .decoderFile = "decoder-epoch-99-avg-1.onnx",
                .joinerFile = "joiner-epoch-99-avg-1.onnx"
            }
        }},
        {"csukuangfj/sherpa-onnx-whisper-base",
            {ModelArch::Whisper, WhisperFiles{.name = "base"}, "Whisper_base (OpenAI/多语言)"}},
        kFunasrSenseVoice,
        kFunasrNano,
        kOmnilingual1B,
        kOmnilingual300M,
        kCohereTranscribe,
    };
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& KoreanModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        {"csukuangfj/sherpa-onnx-sense-voice-zh-en-ja-ko-yue-2024-07-17",
            {ModelArch::SenseVoice}},
        {"csukuangfj/sherpa-onnx-whisper-base",
            {ModelArch::Whisper, WhisperFiles{.name = "base"}, "Whisper_base (OpenAI/多语言)"}},
        kFunasrSenseVoice,
        kFunasrNano,
        kOmnilingual1B,
        kOmnilingual300M,
        kCohereTranscribe,
        kCohereNano,
    };
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& ThaiModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        {"yfyeung/icefall-asr-gigaspeech2-th-zipformer-2024-06-20", {
            ModelArch::TransducerOffline,
            TransducerFiles{
                .modelSubfolder = "exp",
                .tokensSubfolder = "data/lang_bpe_2000",
                .encoderFile = "encoder-epoch-12-avg-5.int8.onnx",
                .decoderFile = "decoder-epoch-12-avg-5.onnx",
                .joinerFile = "joiner-epoch-12-avg-5.int8.onnx"
            }
        }},
        kFunasrSenseVoice,
        kFunasrNano,
        kOmnilingual1B,
        kOmnilingual300M,
        kWhisperBase,
    };
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& VietnameseModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        {"csukuangfj/sherpa-onnx-zipformer-vi-int8-2025-04-20", {
            ModelArch::TransducerOffline,
            TransducerFiles{
                .modelSubfolder = "", .tokensSubfolder = "",
                .encoderFile = "encoder-epoch-12-avg-8.int8.onnx",
                .decoderFile = "decoder-epoch-12-avg-8.onnx",
                .joinerFile = "joiner-epoch-12-avg-8.int8.onnx"
            }
        }},
        {"csukuangfj/sherpa-onnx-whisper-base",
            {ModelArch::Whisper, WhisperFiles{.name = "base"}, "Whisper_base (OpenAI/多语言)"}},
        kFunasrSenseVoice,
        kFunasrNano,
        kOmnilingual1B,
        kOmnilingual300M,
        kCohereTranscribe,
        kCohereNano,
    };
    return table;
}



const std::vector<std::pair<QString, ModelDescriptor>>& TibetanModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        {"csukuangfj/sherpa-onnx-whisper-base",
            {ModelArch::Whisper, WhisperFiles{.name = "base"}, "Whisper_base (OpenAI/多语言)"}},
        kOmnilingual1B,
        kOmnilingual300M,
    };
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& ArabicModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        {"LukeJacob2023/sherpa-onnx-stt_ar_fastconformer_hybrid_large_pc",
            {ModelArch::NemoTransducer, TransducerFiles{
                .modelSubfolder = "",
                .tokensSubfolder = "",
                .encoderFile = "encoder.onnx",
                .decoderFile = "decoder.onnx",
                .joinerFile = "joiner.onnx"
            }}},
        kFunasrSenseVoice,
        kFunasrNano,
        kOmnilingual1B,
        kOmnilingual300M,
        kWhisperBase,
        kCohereTranscribe,
    };
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& GermanModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        {"csukuangfj/sherpa-onnx-nemo-transducer-stt_de_fastconformer_hybrid_large_pc-int8",
            {ModelArch::NemoTransducer}},
        {"csukuangfj/sherpa-onnx-nemo-parakeet-tdt-0.6b-v3-int8",
            {ModelArch::NemoTransducer, "Nemo Transducer (多语言)"}},
        {"csukuangfj/sherpa-onnx-nemo-stt_de_fastconformer_hybrid_large_pc-int8",
            {ModelArch::NemoCtc, SingleFileModelFiles{.modelFile = "model.int8.onnx"}}},
        {"csukuangfj/sherpa-onnx-whisper-base",
            {ModelArch::Whisper, WhisperFiles{.name = "base"}, "Whisper_base (OpenAI/多语言)"}},
        kNemoFastConformer10Lang,
        kOmnilingual1B,
        kOmnilingual300M,
        kCohereTranscribe,
        kCohereNano,
    };
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& GeorgianModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        kOmnilingual1B,
        {"LukeJacob2023/sherpa-onnx-stt_ka_fastconformer_hybrid_large_pc",
            {ModelArch::NemoTransducer, TransducerFiles{
                .modelSubfolder = "",
                .tokensSubfolder = "",
                .encoderFile = "encoder.onnx",
                .decoderFile = "decoder.onnx",
                .joinerFile = "joiner.onnx"
            }}},
        // 上面 NVIDIA 官方模型的社区微调版（lukab/ka-fastconformer，CC-BY-4.0），导出成 fp32 ONNX；
        // 同一 FLEURS 集 WER 16.4% 对 18.2%，速度相同；int8 量化会掉到 19.0%，所以只提供 fp32
        {"Sporer/sherpa-onnx-stt_ka_fastconformer_hybrid_large_pc_lukab",
            {ModelArch::NemoTransducer, TransducerFiles{
                .modelSubfolder = "",
                .tokensSubfolder = "",
                .encoderFile = "encoder.onnx",
                .decoderFile = "decoder.onnx",
                .joinerFile = "joiner.onnx"
            }}},
        kOmnilingual300M,
        kWhisperBase,
    };
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& ArmenianModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        kOmnilingual1B,
        {"LukeJacob2023/sherpa-onnx-fastconformer-hybrid-arm-as",
            {ModelArch::NemoTransducer, TransducerFiles{
                .modelSubfolder = "",
                .tokensSubfolder = "",
                .encoderFile = "encoder.onnx",
                .decoderFile = "decoder.onnx",
                .joinerFile = "joiner.onnx"
            }}},
        kOmnilingual300M,
        kWhisperBase,
    };
    return table;
}

// 孟加拉语：SayedShaun FastConformer-CTC 的 int8 转换（CC-BY-4.0），FLEURS 实测 WER 14.3%，优于 Omnilingual 1B 的 21.0%
const std::vector<std::pair<QString, ModelDescriptor>>& BengaliModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        {"Sporer/sherpa-onnx-nemo-fastconformer-ctc-bn-int8",
            {ModelArch::NemoCtc, SingleFileModelFiles{.modelFile = "model.int8.onnx"}, "Nemo CTC (Bengali)"}},
        kOmnilingual1B,
        kOmnilingual300M,
    };
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& TagalogModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        {"LukeJacob2023/sherpa-onnx-stt_tl_fastconformer_hybrid_large",
            {ModelArch::NemoTransducer, TransducerFiles{
                .modelSubfolder = "",
                .tokensSubfolder = "",
                .encoderFile = "encoder.onnx",
                .decoderFile = "decoder.onnx",
                .joinerFile = "joiner.onnx"
            }}},
        kOmnilingual1B,
        kOmnilingual300M,
        kQwen3Asr,   // FLEURS 实测 57.0，Qwen3-ASR 官方支持菲律宾语，排在 Omnilingual 之后
        kFunasrSenseVoice,
        kFunasrNano,
        kWhisperBase,
    };
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& FrenchModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        {"csukuangfj/sherpa-onnx-nemo-parakeet-tdt-0.6b-v3-int8",
            {ModelArch::NemoTransducer}},
        {"csukuangfj/sherpa-onnx-whisper-base",
            {ModelArch::Whisper, WhisperFiles{.name = "base"}, "Whisper_base (OpenAI/多语言)"}},
        kNemoFastConformer10Lang,
        kOmnilingual1B,
        kOmnilingual300M,
        kCohereTranscribe,
        kCohereNano,
    };
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& SpanishModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        {"csukuangfj/sherpa-onnx-nemo-parakeet-tdt-0.6b-v3-int8",
            {ModelArch::NemoTransducer}},
        {"csukuangfj/sherpa-onnx-nemo-fast-conformer-ctc-es-1424-int8",
            {ModelArch::NemoCtc, SingleFileModelFiles{.modelFile = "model.int8.onnx"}, "Nemo CTC"}},
        {"csukuangfj/sherpa-onnx-whisper-base",
            {ModelArch::Whisper, WhisperFiles{.name = "base"}, "Whisper_base (OpenAI/多语言)"}},
        kNemoFastConformer10Lang,
        kOmnilingual1B,
        kOmnilingual300M,
        kCohereTranscribe,
        kCohereNano,
    };
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& PortugueseBrazilianModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        {"csukuangfj/sherpa-onnx-nemo-parakeet-tdt-0.6b-v3-int8",
            {ModelArch::NemoTransducer, "Nemo Transducer (多语言)"}},
        {"csukuangfj/sherpa-onnx-nemo-transducer-stt_pt_fastconformer_hybrid_large_pc-int8",
            {ModelArch::NemoTransducer}},
        {"csukuangfj/sherpa-onnx-nemo-stt_pt_fastconformer_hybrid_large_pc-int8",
            {ModelArch::NemoCtc, SingleFileModelFiles{.modelFile = "model.int8.onnx"}}},
        {"csukuangfj/sherpa-onnx-whisper-base",
            {ModelArch::Whisper, WhisperFiles{.name = "base"}, "Whisper_base (OpenAI/多语言)"}},
        kFunasrSenseVoice,
        kFunasrNano,
        kOmnilingual1B,
        kOmnilingual300M,
        kCohereTranscribe,
        kCohereNano,
    };
    return table;
}


const std::vector<std::pair<QString, ModelDescriptor>>& ItalianModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        kParakeetV3,
        kNemoFastConformer10Lang,
        kQwen3Asr,
        kWhisperBase,
        kOmnilingual1B,
        kOmnilingual300M,
        kCohereTranscribe,
        kCohereNano,
    };
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& UkrainianModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        kNemoFastConformer10Lang,
        kParakeetV3,
        kOmnilingual1B,
        kOmnilingual300M,
        kWhisperBase,
    };
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& PolishModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        kNemoFastConformer10Lang,
        kParakeetV3,
        kQwen3Asr,
        kWhisperBase,
        kFunasrSenseVoice,
        kFunasrNano,
        kOmnilingual1B,
        kOmnilingual300M,
        kCohereTranscribe,
    };
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& DutchModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        kParakeetV3,
        kQwen3Asr,
        kWhisperBase,
        kFunasrSenseVoice,
        kFunasrNano,
        kOmnilingual1B,
        kOmnilingual300M,
        kCohereTranscribe,
        kCohereNano,
    };
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& TurkishModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        kQwen3Asr,
        kWhisperBase,
        kOmnilingual1B,
        kOmnilingual300M,
    };
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& IndonesianModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        {"csukuangfj/sherpa-onnx-streaming-zipformer-ar_en_id_ja_ru_th_vi_zh-2025-02-10", {
            ModelArch::TransducerOnline,
            TransducerFiles{
                .modelSubfolder = "",
                .tokensSubfolder = "",
                .encoderFile = "encoder-epoch-75-avg-11-chunk-16-left-128.int8.onnx",
                .decoderFile = "decoder-epoch-75-avg-11-chunk-16-left-128.onnx",
                .joinerFile = "joiner-epoch-75-avg-11-chunk-16-left-128.int8.onnx"
            }, "Zipformer 流式 (阿/英/印尼/日/俄/泰/越/中)"}},
        kQwen3Asr,
        kWhisperBase,
        kFunasrSenseVoice,
        kFunasrNano,
        kOmnilingual1B,
        kOmnilingual300M,
    };
    return table;
}

// 尼泊尔语：首选 Indic-Transcribe Canary（FLEURS 实测 WER 20.3%，约 1.5 GB，RTF 约 1.1，4 线程）；
// 其次 IndicConformer 600M 的尼泊尔语烘焙版（WER 23.9%，RTF 0.42）。
// Omnilingual（WER 31.5%+）和 Whisper（WER 约 100%，基本不可用）不再提供。
// 同样需要 sherpa-onnx 1.13.5 及以上。
// Canary 的 src/tgt 保持默认 "en"：sherpa C++ 只认 en/es/de/fr，tokens 里已把 <|en|> 对应成尼泊尔语
const std::vector<std::pair<QString, ModelDescriptor>>& NepaliModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        {"Sporer/sherpa-onnx-indic-canary-ne-int8",
            {ModelArch::Canary, CanaryFiles{.encoderDataFile = "encoder.int8.onnx.data"}, "Indic Canary (Nepali)"}},
        {"Sporer/sherpa-onnx-indic-conformer-600m-ctc-ne-int8",
            {ModelArch::NemoCtc, SingleFileModelFiles{.modelFile = "model.int8.onnx"}, "IndicConformer CTC (Nepali)"}},
        // 多语言版逐语种导出的仓库，体积最小、速度最快（WER 25.1%，RTF 0.24），低配机器的降级选择
        {"parismitaglobalsolutions/indicconformer-sherpa-onnx",
            {ModelArch::NemoCtc, SingleFileModelFiles{.modelFile = "ne/model.int8.onnx"}, "IndicConformer multilingual (Nepali)"}},
    };
    return table;
}

// 印地语：IndicConformer 600M 的 CTC 分支（已烘焙印地语词表掩码），FLEURS 实测 WER 10.9%，Omnilingual 1B 为 18.4%。
// 需要 sherpa-onnx 1.13.5 及以上，1.13.4 上部分句子会因归一化精度问题整句输出为空
// 备选两个 IndicConformer（同一 FLEURS 集 WER 11.5% / 12.2%，体积约 200 / 140 MB，比 645 MB 的默认模型小且快），
// 默认模型出问题时仍有同等准确度的选择
const std::vector<std::pair<QString, ModelDescriptor>>& HindiModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        {"Sporer/sherpa-onnx-indic-conformer-600m-ctc-hi-int8",
            {ModelArch::NemoCtc, SingleFileModelFiles{.modelFile = "model.int8.onnx"}, "IndicConformer CTC (Hindi)"}},
        // 多语言版逐语种导出的仓库，只下载印地语子目录和共用的 tokens.txt
        {"parismitaglobalsolutions/indicconformer-sherpa-onnx@hi",
            {ModelArch::NemoCtc, SingleFileModelFiles{.modelFile = "hi/model.int8.onnx"}, "IndicConformer multilingual (Hindi)"}},
        {"daxpatel235/sherpa-onnx-indicconformer-hi-ctc-int8",
            {ModelArch::NemoCtc, SingleFileModelFiles{.modelFile = "model.int8.onnx"}, "IndicConformer large (Hindi)"}},
        kQwen3Asr,
        kFunasrSenseVoice,
        kFunasrNano,
        kOmnilingual1B,
        kOmnilingual300M,
        kWhisperBase,
    };
    return table;
}

// 希伯来语：Whisper 实测 WER 65% 以上，只保留 Omnilingual
const std::vector<std::pair<QString, ModelDescriptor>>& HebrewModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        kOmnilingual1B,
        kOmnilingual300M,
        kWhisperBase,
    };
    return table;
}


const std::vector<std::pair<QString, ModelDescriptor>>& WhisperOmniModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        kOmnilingual1B,
        kOmnilingual300M,
        kWhisperBase,
    };
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& EuropeanMultiModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        kParakeetV3,
        kFunasrSenseVoice,
        kFunasrNano,
        kOmnilingual1B,
        kOmnilingual300M,
        kWhisperBase,
    };
    return table;
}

// 丹麦语 / 立陶宛语 / 瑞典语：专用模型排在欧洲多语言模型前面（界面默认选第一行）
const std::vector<std::pair<QString, ModelDescriptor>>& DanishModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = [] {
        auto t = EuropeanMultiModels();
        t.insert(t.begin(), kParakeetDanish);
        return t;
    }();
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& LithuanianModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = [] {
        auto t = EuropeanMultiModels();
        t.insert(t.begin(), kParakeetLithuanian);
        return t;
    }();
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& SwedishModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = [] {
        auto t = EuropeanMultiModels();
        t.insert(t.begin(), kKbWhisperSmallSwedish);
        return t;
    }();
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& HaitianCreoleModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = [] {
        auto t = WhisperOmniModels();
        t.insert(t.begin(), {kWhisperSmallHaitianMk, kWhisperMediumHaitian, kWhisperSmallHaitian});
        return t;
    }();
    return table;
}

// 希腊语：欧洲多语言模型 + Cohere（Cohere 不支持共用该表的其它语种）
const std::vector<std::pair<QString, ModelDescriptor>>& GreekModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = [] {
        auto t = EuropeanMultiModels();
        t.push_back(kCohereTranscribe);
        return t;
    }();
    return table;
}

// Omnilingual 不覆盖（nn、sa），只有 Whisper
const std::vector<std::pair<QString, ModelDescriptor>>& WhisperOnlyModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        kWhisperBase,
    };
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& CroatianModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        kFastConformerCroatian,
        kParakeetV3,
        kNemoFastConformer10Lang,
        kFunasrSenseVoice,
        kFunasrNano,
        kOmnilingual1B,
        kOmnilingual300M,
        kWhisperBase,
    };
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& BelarusianModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        kNemoFastConformer10Lang,
        kOmnilingual1B,
        kOmnilingual300M,
        kWhisperBase,
    };
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& MalayModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        kFunasrSenseVoice,
        kFunasrNano,
        kOmnilingual1B,
        kOmnilingual300M,
        kWhisperBase,
    };
    return table;
}

const std::vector<std::pair<QString, ModelDescriptor>>& IrishModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        kFunasrSenseVoice,
        kFunasrNano,
        kOmnilingual1B,
        kOmnilingual300M,
    };
    return table;
}

const QVector<ModelRegistry::LanguageTableEntry>& LanguageTables() {
    static const QVector<ModelRegistry::LanguageTableEntry> tables = {
        {"Chinese",                &ChineseModels},
        {"English",                &EnglishModels},
        {"Cantonese",              &CantoneseModels},
        {"Japanese",               &JapaneseModels},
        {"Korean",                 &KoreanModels},
        {"French",                 &FrenchModels},
        {"German",                 &GermanModels},
        {"Spanish",                &SpanishModels},
        {"Portuguese",             &PortugueseBrazilianModels},
        {"Russian",                &RussianModels},
        {"Italian",                &ItalianModels},
        {"Arabic",                 &ArabicModels},
        {"Hindi",                  &HindiModels},
        {"Thai",                   &ThaiModels},
        {"Vietnamese",             &VietnameseModels},
        {"Indonesian",             &IndonesianModels},
        {"Turkish",                &TurkishModels},
        {"Polish",                 &PolishModels},
        {"Dutch",                  &DutchModels},
        {"Ukrainian",              &UkrainianModels},
        {"Hebrew",                 &HebrewModels},
        {"Georgian",               &GeorgianModels},
        {"Armenian",               &ArmenianModels},
        {"Tibetan",                &TibetanModels},
        {"Tagalog",                &TagalogModels},
        {"Afrikaans",              &WhisperOmniModels},
        {"Amharic",                &WhisperOmniModels},
        {"Assamese",               &WhisperOmniModels},
        {"Azerbaijani",            &WhisperOmniModels},
        {"Bashkir",                &WhisperOmniModels},
        {"Belarusian",             &BelarusianModels},
        {"Bulgarian",              &EuropeanMultiModels},
        {"Bengali",                &BengaliModels},
        {"Breton",                 &WhisperOmniModels},
        {"Bosnian",                &WhisperOmniModels},
        {"Catalan",                &WhisperOmniModels},
        {"Czech",                  &EuropeanMultiModels},
        {"Welsh",                  &WhisperOmniModels},
        {"Danish",                 &DanishModels},
        {"Greek",                  &GreekModels},
        {"Estonian",               &EuropeanMultiModels},
        {"Basque",                 &WhisperOmniModels},
        {"Persian",                &WhisperOmniModels},
        {"Finnish",                &EuropeanMultiModels},
        {"Faroese",                &WhisperOmniModels},
        {"Galician",               &WhisperOmniModels},
        {"Gujarati",               &WhisperOmniModels},
        {"Hausa",                  &WhisperOmniModels},
        {"Hawaiian",               &WhisperOmniModels},
        {"Croatian",               &CroatianModels},
        {"Haitian Creole",         &HaitianCreoleModels},
        {"Hungarian",              &EuropeanMultiModels},
        {"Icelandic",              &WhisperOmniModels},
        {"Javanese",               &WhisperOmniModels},
        {"Kazakh",                 &WhisperOmniModels},
        {"Khmer",                  &WhisperOmniModels},
        {"Kannada",                &WhisperOmniModels},
        {"Latin",                  &WhisperOmniModels},
        {"Luxembourgish",          &WhisperOmniModels},
        {"Lingala",                &WhisperOmniModels},
        {"Lao",                    &WhisperOmniModels},
        {"Lithuanian",             &LithuanianModels},
        {"Latvian",                &EuropeanMultiModels},
        {"Malagasy",               &WhisperOmniModels},
        {"Maori",                  &WhisperOmniModels},
        {"Macedonian",             &WhisperOmniModels},
        {"Malayalam",              &WhisperOmniModels},
        {"Mongolian",              &WhisperOmniModels},
        {"Marathi",                &WhisperOmniModels},
        {"Malay",                  &MalayModels},
        {"Maltese",                &EuropeanMultiModels},
        {"Burmese",                &WhisperOmniModels},
        {"Nepali",                 &NepaliModels},
        {"Norwegian Nynorsk",      &WhisperOnlyModels},
        {"Norwegian",              &WhisperOmniModels},
        {"Occitan",                &WhisperOmniModels},
        {"Punjabi",                &WhisperOmniModels},
        {"Pashto",                 &WhisperOmniModels},
        {"Romanian",               &EuropeanMultiModels},
        {"Sanskrit",               &WhisperOnlyModels},
        {"Sindhi",                 &WhisperOmniModels},
        {"Sinhala",                &WhisperOmniModels},
        {"Slovak",                 &EuropeanMultiModels},
        {"Slovenian",              &EuropeanMultiModels},
        {"Shona",                  &WhisperOmniModels},
        {"Somali",                 &WhisperOmniModels},
        {"Albanian",               &WhisperOmniModels},
        {"Serbian",                &WhisperOmniModels},
        {"Sundanese",              &WhisperOmniModels},
        {"Swedish",                &SwedishModels},
        {"Swahili",                &WhisperOmniModels},
        {"Tamil",                  &WhisperOmniModels},
        {"Telugu",                 &WhisperOmniModels},
        {"Tajik",                  &WhisperOmniModels},
        {"Turkmen",                &WhisperOmniModels},
        {"Tatar",                  &WhisperOmniModels},
        {"Urdu",                   &WhisperOmniModels},
        {"Uzbek",                  &WhisperOmniModels},
        {"Yiddish",                &WhisperOmniModels},
        {"Yoruba",                 &WhisperOmniModels},
        {"Irish",                  &IrishModels},
    };
    return tables;
}

namespace {
struct UsableLanguage {
    QString languageName;
    std::vector<const std::pair<QString, ModelDescriptor>*> models;
};

const std::vector<UsableLanguage>& UsableLanguageTables() {
    static const std::vector<UsableLanguage> tables = [] {
        std::vector<UsableLanguage> t;
        QStringList hidden;
        for (const auto& entry : LanguageTables()) {
            UsableLanguage lang{ entry.languageName, {} };
            for (const auto& pair : entry.getter()) {
                if (ModelBenchmarks::isUsable(entry.languageName, pair.first)) lang.models.push_back(&pair);
            }
            if (lang.models.empty()) {
                hidden << entry.languageName;
                continue;
            }
            t.push_back(std::move(lang));
        }
        if (!hidden.isEmpty())
            LOG_INFO(QString("Languages hidden, no model meets the accuracy bar: %1").arg(hidden.join(", ")));
        return t;
    }();
    return tables;
}
}

namespace {
// 文件名均对照 HuggingFace 仓库实际文件核实过。编码器/联合网络用 int8，解码器很小，用 fp32 精度更稳。
const std::vector<std::pair<QString, ModelDescriptor>>& StreamingCaptionModels() {
    static const std::vector<std::pair<QString, ModelDescriptor>> table = {
        {"csukuangfj/sherpa-onnx-streaming-zipformer-bilingual-zh-en-2023-02-20", {
            ModelArch::TransducerOnline,
            TransducerFiles{
                .modelSubfolder = "",
                .tokensSubfolder = "",
                .encoderFile = "encoder-epoch-99-avg-1.int8.onnx",
                .decoderFile = "decoder-epoch-99-avg-1.onnx",
                .joinerFile = "joiner-epoch-99-avg-1.int8.onnx"
            }, "Zipformer 流式 (中/英)"}},
        {"csukuangfj/sherpa-onnx-streaming-zipformer-en-2023-06-26", {
            ModelArch::TransducerOnline,
            TransducerFiles{
                .modelSubfolder = "",
                .tokensSubfolder = "",
                .encoderFile = "encoder-epoch-99-avg-1-chunk-16-left-128.int8.onnx",
                .decoderFile = "decoder-epoch-99-avg-1-chunk-16-left-128.onnx",
                .joinerFile = "joiner-epoch-99-avg-1-chunk-16-left-128.int8.onnx"
            }, "Zipformer 流式 (英)"}},
        {"k2-fsa/sherpa-onnx-streaming-zipformer-korean-2024-06-16", {
            ModelArch::TransducerOnline,
            TransducerFiles{
                .modelSubfolder = "",
                .tokensSubfolder = "",
                .encoderFile = "encoder-epoch-99-avg-1.int8.onnx",
                .decoderFile = "decoder-epoch-99-avg-1.onnx",
                .joinerFile = "joiner-epoch-99-avg-1.int8.onnx"
            }, "Zipformer 流式 (韩)"}},
        {"shaojieli/sherpa-onnx-streaming-zipformer-fr-2023-04-14", {
            ModelArch::TransducerOnline,
            TransducerFiles{
                .modelSubfolder = "",
                .tokensSubfolder = "",
                .encoderFile = "encoder-epoch-29-avg-9-with-averaged-model.int8.onnx",
                .decoderFile = "decoder-epoch-29-avg-9-with-averaged-model.onnx",
                .joinerFile = "joiner-epoch-29-avg-9-with-averaged-model.int8.onnx"
            }, "Zipformer 流式 (法)"}},
        // 上面 2023 版已被取代，仍保留登记：用户已下载的文件仍能被识别和卸载。
        {"csukuangfj/sherpa-onnx-streaming-paraformer-bilingual-zh-en", {
            ModelArch::ParaformerStreaming,
            ParaformerStreamingFiles{
                .encoderFile = "encoder.int8.onnx",
                .decoderFile = "decoder.int8.onnx"
            }, "Paraformer 流式 (中/英)"}},
        {"csukuangfj/sherpa-onnx-streaming-paraformer-trilingual-zh-cantonese-en", {
            ModelArch::ParaformerStreaming,
            ParaformerStreamingFiles{
                .encoderFile = "encoder.int8.onnx",
                .decoderFile = "decoder.int8.onnx"
            }, "Paraformer 流式 (粤/中/英)"}},
        {"csukuangfj/sherpa-onnx-streaming-zipformer-en-kroko-2025-08-06", {
            ModelArch::TransducerOnline,
            TransducerFiles{ .encoderFile = "encoder.onnx", .decoderFile = "decoder.onnx", .joinerFile = "joiner.onnx" },
            "Kroko 流式 (英)"}},
        {"csukuangfj/sherpa-onnx-streaming-zipformer-fr-kroko-2025-08-06", {
            ModelArch::TransducerOnline,
            TransducerFiles{ .encoderFile = "encoder.onnx", .decoderFile = "decoder.onnx", .joinerFile = "joiner.onnx" },
            "Kroko 流式 (法)"}},
        {"csukuangfj/sherpa-onnx-streaming-zipformer-de-kroko-2025-08-06", {
            ModelArch::TransducerOnline,
            TransducerFiles{ .encoderFile = "encoder.onnx", .decoderFile = "decoder.onnx", .joinerFile = "joiner.onnx" },
            "Kroko 流式 (德)"}},
        {"csukuangfj/sherpa-onnx-streaming-zipformer-es-kroko-2025-08-06", {
            ModelArch::TransducerOnline,
            TransducerFiles{ .encoderFile = "encoder.onnx", .decoderFile = "decoder.onnx", .joinerFile = "joiner.onnx" },
            "Kroko 流式 (西)"}},
        {"csukuangfj/sherpa-onnx-streaming-zipformer-small-ru-vosk-int8-2025-08-16", {
            ModelArch::TransducerOnline,
            TransducerFiles{ .encoderFile = "encoder.int8.onnx", .decoderFile = "decoder.onnx", .joinerFile = "joiner.int8.onnx" },
            "Vosk 流式 (俄)"}},
        {"csukuangfj2/sherpa-onnx-streaming-zipformer-bn-vosk-2026-02-09", {
            ModelArch::TransducerOnline,
            TransducerFiles{ .encoderFile = "encoder.onnx", .decoderFile = "decoder.onnx", .joinerFile = "joiner.onnx" },
            "Vosk 流式 (孟加拉)"}},
    };
    return table;
}

constexpr auto kMultiLangStreamingRepo =
    "csukuangfj/sherpa-onnx-streaming-zipformer-ar_en_id_ja_ru_th_vi_zh-2025-02-10";
} // namespace

QString ModelRegistry::StreamingModelFor(const QString& language)
{
    static const QHash<QString, QString> byLanguage = {
        // 中文选 Paraformer 而不是中文分数略高的 2025 CTC：后者完全不认英文，中英夹杂时英文词会丢
        {"Chinese",    "csukuangfj/sherpa-onnx-streaming-paraformer-bilingual-zh-en"},
        {"Cantonese",  "csukuangfj/sherpa-onnx-streaming-paraformer-trilingual-zh-cantonese-en"},
        {"English",    "csukuangfj/sherpa-onnx-streaming-zipformer-en-kroko-2025-08-06"},
        {"French",     "csukuangfj/sherpa-onnx-streaming-zipformer-fr-kroko-2025-08-06"},
        {"German",     "csukuangfj/sherpa-onnx-streaming-zipformer-de-kroko-2025-08-06"},
        {"Spanish",    "csukuangfj/sherpa-onnx-streaming-zipformer-es-kroko-2025-08-06"},
        {"Russian",    "csukuangfj/sherpa-onnx-streaming-zipformer-small-ru-vosk-int8-2025-08-16"},
        {"Bengali",    "csukuangfj2/sherpa-onnx-streaming-zipformer-bn-vosk-2026-02-09"},
        // 韩语模型约一半句子识别为空，但没有更好的候选，先保留
        {"Korean",     "k2-fsa/sherpa-onnx-streaming-zipformer-korean-2024-06-16"},
        {"Arabic",     kMultiLangStreamingRepo},
        {"Indonesian", kMultiLangStreamingRepo},
        {"Japanese",   kMultiLangStreamingRepo},
        {"Thai",       kMultiLangStreamingRepo},
        {"Vietnamese", kMultiLangStreamingRepo},
    };
    return byLanguage.value(language);
}

bool ModelRegistry::IsStreamingCompanion(const QString& repoId)
{
    if (repoId == QLatin1String(kMultiLangStreamingRepo)) return true;
    for (const auto& pair : StreamingCaptionModels()) {
        if (pair.first == repoId) return true;
    }
    return false;
}

const QMap<QString, ModelDescriptor>& ModelRegistry::Table()
{
    static const QMap<QString, ModelDescriptor> merged = [] {
        QMap<QString, ModelDescriptor> t;
        // 先放伴随模型：语言表里的同名条目（多语种流式模型）随后覆盖它，保持原有行为
        for (const auto& pair : StreamingCaptionModels()) {
            ModelDescriptor d = pair.second;
            d.hasBuiltinPunctuation = true;
            t.insert(pair.first, d);
        }
        for (const auto& entry : LanguageTables()) {
            const auto& sub = entry.getter();
            for (const auto& pair : sub) {
                ModelDescriptor d = pair.second;

                d.language = entry.languageName;   
                if (d.arch == ModelArch::SenseVoice || 
                    d.arch == ModelArch::Canary || 
                    d.arch == ModelArch::CohereTranscribe ||
                    d.arch == ModelArch::Qwen3Asr ||
                    d.arch == ModelArch::Whisper ||
                    d.arch == ModelArch::FunasrNano ||
                    pair.first.contains("parakeet-tdt-0.6b-v3")) {
                    d.hasBuiltinPunctuation = true;
                }
                t.insert(pair.first, d);
            }
        }
        // GPU 变体不在语言表里（不出现在列表），按它的 CPU 行补齐语言和标点属性后并入
        for (const auto& v : GpuVariantRows()) {
            ModelDescriptor d = v.row.second;
            const auto cpu = t.constFind(v.cpuRepoId);
            if (cpu != t.constEnd()) {
                d.language = cpu->language;
                d.hasBuiltinPunctuation = cpu->hasBuiltinPunctuation;
            }
            t.insert(v.row.first, d);
        }
        return t;
        }();
    return merged;
}

QString ModelRegistry::NeuralPunctModel::sharedDir()
{
    return ModelConfigFactory::getSherpaRoot() + "/punct-zh-en";
}

bool ModelRegistry::NeuralPunctModel::isInstalled()
{
    return QFileInfo::exists(sharedDir() + "/model.onnx");
}

bool ModelRegistry::shouldUseNeuralPunct(const ModelDescriptor& desc, const QString& language)
{
    if (desc.punctMode == PunctMode::Off) return false;
    if (desc.hasBuiltinPunctuation) return false;
    return language == "Chinese" || language == "English";
}

bool ModelRegistry::detectsLanguageAutomatically(const ModelDescriptor& desc, int coveredLanguageCount)
{
    if (coveredLanguageCount <= 1) return false;
    switch (desc.arch) {
    case ModelArch::Whisper:
    case ModelArch::CohereTranscribe:
    case ModelArch::Canary:
        return false;
    default:
        return true;
    }
}

const std::vector<std::pair<QString, QStringList>>& ModelRegistry::LanguageToModels()
{
    static const std::vector<std::pair<QString, QStringList>> table = [] {
        std::vector<std::pair<QString, QStringList>> t;
        t.reserve(UsableLanguageTables().size());

        for (const auto& entry : UsableLanguageTables()) {
            QStringList models;
            models.reserve(static_cast<int>(entry.models.size()));
            for (const auto* pair : entry.models) {
                models << pair->second.displayName;
            }
            t.emplace_back(entry.languageName, std::move(models));
        }
        return t;
        }();
    return table;
}

const ModelDescriptor* ModelRegistry::Find(const QString& repoId)
{
    auto it = Table().find(repoId);
    return it != Table().end() ? &it.value() : nullptr;
}

namespace {
QList<GpuVariant::Link> gpuLinks(const QMap<QString, ModelDescriptor>& table)
{
    QList<GpuVariant::Link> links;
    links.reserve(table.size());
    for (auto it = table.constBegin(); it != table.constEnd(); ++it)
        links.append({ it.key(), it.value().gpuRepoId, it.value().gpuVariant });
    return links;
}
}

bool ModelRegistry::IsGpuVariant(const QString& repoId)
{
    return GpuVariant::isGpuVariant(gpuLinks(Table()), repoId);
}

QString ModelRegistry::GpuVariantOf(const QString& cpuRepoId)
{
    return GpuVariant::gpuVariantOf(gpuLinks(Table()), cpuRepoId);
}

QString ModelRegistry::CpuVariantOf(const QString& gpuRepoId)
{
    return GpuVariant::cpuVariantOf(gpuLinks(Table()), gpuRepoId);
}

bool ModelRegistry::ShouldUseCuda(const ModelDescriptor& desc, bool globalUseGpu)
{
    return GpuVariant::shouldUseCuda(desc.gpuVariant, globalUseGpu);
}

namespace {
bool modelInstalled(const QString& repoId)
{
    return InstallMarker::isInstalled(ModelConfigFactory::getSherpaModel() + "/" + repoId.split("/").last());
}
}

QString ModelRegistry::ResolveForMode(const QString& repoId, bool useGpu)
{
    return GpuVariant::resolveForMode(gpuLinks(Table()), repoId, useGpu, modelInstalled);
}

bool ModelRegistry::IsInstalled(const QString& repoId)
{
    return modelInstalled(repoId);
}

bool ModelRegistry::IsSelectedInstalled(const SherpaConfig& settings)
{
    return GpuVariant::canLoad(gpuLinks(Table()), FindByDisplayName(settings.languageModel, settings.localModelRepoId),
                               settings.useGpu, modelInstalled);
}

GpuVariant::GpuState ModelRegistry::GpuStateOf(const QString& cpuRepoId)
{
    return GpuVariant::gpuStateOf(gpuLinks(Table()), cpuRepoId, modelInstalled);
}

QStringList ModelRegistry::GetLanguages()
{
    QStringList langs;
    const auto& table = LanguageToModels();
    langs.reserve(static_cast<int>(table.size()));
    for (const auto& pair : table) {
        langs << pair.first; 
    }
    return langs;
}

QStringList ModelRegistry::GetModelsByLanguage(const QString& language)
{
    const auto& table = LanguageToModels();
    auto it = std::find_if(table.begin(), table.end(),
        [&language](const std::pair<QString, QStringList>& pair) {
            return pair.first == language;
        });
    return it != table.end() ? it->second : QStringList{};
}

QStringList ModelRegistry::GetLanguagesByModel(const QString& repoId)
{
    QStringList langs;
    const auto& table = LanguageToModels();
    for (const auto& pair : table) {
        if (pair.second.contains(repoId)) {
            langs << pair.first;
        }
    }
    return langs;
}

QList<ModelEntry> ModelRegistry::GetModelEntriesByLanguage(const QString& language)
{
    QList<ModelEntry> entries;
    for (const auto& langEntry : UsableLanguageTables()) {
        if (langEntry.languageName != language) continue;
        for (const auto* pair : langEntry.models) {
            entries.push_back({pair->second.displayName, pair->first});
        }
        break;
    }
    return entries;
}

QStringList ModelRegistry::GetLanguagesByRepo(const QString& repoId)
{
    QStringList langs;
    for (const auto& langEntry : UsableLanguageTables()) {
        for (const auto* pair : langEntry.models) {
            if (pair->first == repoId) {
                langs << langEntry.languageName;
                break;
            }
        }
    }
    return langs;
}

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

static bool ArchSupportsHotwords(ModelArch arch) {
    switch (arch) {
    case ModelArch::TransducerOnline:
    case ModelArch::TransducerOffline:
    case ModelArch::NemoTransducer:
    case ModelArch::ParaformerStreaming: 
        return true;
    default:
        return false; 
    }
}

// 依据 sherpa-onnx 1.13.8 源码和各模型的官方说明，升级 sherpa 或新增架构时要重新核对。
// 短音频模型的起切点统一取 Whisper 的硬上限（2950 帧，29.5 秒），没超过的录音照旧一次识别
DecodeLimit ModelRegistry::DecodeLimitOf(ModelArch arch)
{
    constexpr double kWindowSec = 29.5;
    switch (arch) {
    // 输入窗口固定 30 秒，sherpa 只取前 29.5 秒，其余丢弃
    case ModelArch::Whisper:
    // 不会硬截断，但官方只保证短音频：Canary、Omnilingual 限 40 秒，Cohere 超过 35 秒自行分段，
    // FireRedASR-AED 超过 60 秒可能编造内容，Moonshine 的训练片段最长 30 秒
    case ModelArch::Canary:
    case ModelArch::OmnilingualAsr:
    case ModelArch::CohereTranscribe:
    case ModelArch::FireRedAsr:
    case ModelArch::Moonshine:
        return { kWindowSec, kWindowSec };
    // 提示词、音频和输出文字共用 512 个位置，音频每秒占 13（Qwen3）或约 17 个（FunASR Nano），音频越长留给文字的越少：
    // 实测 Qwen3-ASR 34 秒只出得来开头三句，38 秒以上整段只剩 "language" 一个词。
    // Qwen3 另有输出上限，默认 128 个，语速快时 18 秒就用完，后面的话悄悄没了。15 秒加放宽到 256 个，两头都有富余
    case ModelArch::Qwen3Asr:
    case ModelArch::FunasrNano:
        return { kWindowSec, 15.0, 256 };
    // SenseVoice、CTC、Transducer、Paraformer 逐帧输出，不丢内容，但不能无限长：内存按长度的平方涨，
    // 实测 SenseVoice 3 分钟 1.3 GB、7.5 分钟 3.7 GB；WeNet、NeMo 类模型的位置编码只有 5000 帧，按源码推算 200 秒就用完。
    // 一次识别的中途不能叫停，取 2 分钟也让退出程序时不必久等
    default:
        return { 120.0, 120.0 };
    }
}

bool ModelRegistry::SupportsHotwords(const QString& repoId)
{
    const ModelDescriptor* desc = Find(repoId);
    return desc && ArchSupportsHotwords(desc->arch);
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
            if (!hotwords.isEmpty() && ArchSupportsHotwords(desc->arch)) {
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

const QString ModelRegistry::FindByDisplayName(const QString& language, const QString& displayName)
{
    for (const auto& langEntry : UsableLanguageTables()) {
        if (langEntry.languageName == language) {
            for (const auto* modelPair : langEntry.models) {
                if (modelPair->second.displayName == displayName) {
                    return modelPair->first;
                }
            }
        }
    }
    return nullptr;
}

ModelInstallManifest ModelRegistry::BuildManifest(const QString& repoId)
{
    ModelInstallManifest manifest;
    manifest.repoId = repoId;
    manifest.displayName = repoId.split("/").last();

    const ModelDescriptor* desc = Find(repoId);
    if (!desc) {
        LOG_ERROR(QString("Model not registered in ModelRegistry: %1").arg(repoId));
        return manifest;
    }

    auto addFile = [&](const QString& subfolder, const QString& filename) {
        ModelFileEntry entry;
        entry.subfolder = subfolder;
        entry.filename = filename;
        entry.sourceUrl = ModelConfigFactory::getHfUrl(repoId, subfolder, filename);
        entry.localPath = ModelConfigFactory::buildLocalPath(repoId, subfolder, filename);
        manifest.files.push_back(entry);
        };

    auto safeGet = [&](auto tag) -> decltype(tag) {
        using T = decltype(tag);
        if (auto* p = std::get_if<T>(&desc->files)) {
            return *p;
        }
        LOG_WARN(QString("ModelDescriptor.files type mismatch for %1, using default values").arg(repoId));
        return T{};
    };

    switch (desc->arch) {

    case ModelArch::Paraformer:
    case ModelArch::NemoCtc:
    case ModelArch::DolphinCtc:
    case ModelArch::ZipformerCtcOffline:
    case ModelArch::ZipformerCtcStreaming:
    case ModelArch::TeleSpeechCtc:
    case ModelArch::WenetCtcOffline:
    case ModelArch::OmnilingualAsr:
    case ModelArch::TOneCtcStreaming:
    case ModelArch::FireRedAsrCtc: {
        auto files = safeGet(SingleFileModelFiles{});
        addFile("", files.tokensFile);
        addFile("", files.modelFile);
        break;
    }

    case ModelArch::FireRedAsr: {
        auto files = safeGet(FireRedAsrFiles{});
        addFile("", files.tokensFile);
        addFile("", files.encoderFile);
        addFile("", files.decoderFile);
        break;
    }
    case ModelArch::TransducerOffline:
    case ModelArch::TransducerOnline:
    case ModelArch::NemoTransducer: {
        auto files = safeGet(TransducerFiles{});
        addFile(files.tokensSubfolder, "tokens.txt");
        addFile(files.modelSubfolder, files.encoderFile);
        addFile(files.modelSubfolder, files.decoderFile);
        addFile(files.modelSubfolder, files.joinerFile);
        break;
    }

    case ModelArch::SenseVoice: {
        auto files = safeGet(SenseVoiceFiles{});
        addFile("", files.tokenFile);
        addFile("", files.modelFile);
        break;
    }

    case ModelArch::ParaformerStreaming: {
        auto files = safeGet(ParaformerStreamingFiles{});
        addFile("", "tokens.txt");
        addFile("", files.encoderFile);
        addFile("", files.decoderFile);
        break;
    }

    case ModelArch::Whisper: {
        auto files = safeGet(WhisperFiles{});
        addFile("", files.name + "-encoder.int8.onnx");
        addFile("", files.name + "-decoder.int8.onnx");
        addFile("", files.name + "-tokens.txt");
        break;
    }

    case ModelArch::Moonshine: {
        auto files = safeGet(MoonshineFiles{});
        for (const QString& f : {files.tokensFile, files.preprocessorFile, files.encoderFile,
                                 files.uncachedDecoderFile, files.cachedDecoderFile, files.mergedDecoderFile}) {
            if (!f.isEmpty()) addFile("", f);
        }
        break;
    }

    case ModelArch::FunasrNano: {
        auto files = safeGet(FunasrFiles{});
        addFile("", files.embeddingFile);
        addFile("", files.encoderAdaptorFile);
        addFile("", files.llmFile);
        addFile(files.tokenizerSubfolder, files.tokenizerJsonFile);
        addFile(files.tokenizerSubfolder, files.mergesFile);
        addFile(files.tokenizerSubfolder, files.vocabFile);
        break;
    }

    case ModelArch::CohereTranscribe: {
        auto files = safeGet(CohereTranscribeFiles{});
        addFile("", files.tokensFile);
        addFile("", files.encoderFile);
        addFile("", files.encoderDataFile);
        addFile("", files.decoderFile);
        if (!files.decoderDataFile.isEmpty()) addFile("", files.decoderDataFile);
        break;
    }

    case ModelArch::Canary: {                
        auto files = safeGet(CanaryFiles{});
        addFile("", files.encoderFile);
        if (!files.encoderDataFile.isEmpty()) addFile("", files.encoderDataFile);
        addFile("", files.decoderFile);
        addFile("", files.tokensFile);
        break;
    }
    case ModelArch::Qwen3Asr: {
        auto files = safeGet(Qwen3AsrFiles{});
        if (files.archiveUrl.isEmpty()) {
            // GPU 变体：从仓库根目录逐个下载；.onnx 与 .onnx.data 必须在同一目录
            for (const auto& [sub, name] : GpuVariant::onnxFileList(
                     files.convFile, files.encoderFile, files.decoderFile, files.decoderDataFile,
                     files.tokenizer, files.tokenizerFiles))
                addFile(sub, name);
            break;
        }
        manifest.archiveUrl = files.archiveUrl;
        manifest.archiveLocalPath = ModelConfigFactory::getSherpaRoot() + "/" + files.archiveFileName;
        QDir().mkpath(ModelConfigFactory::getSherpaRoot());

        manifest.archiveExtractedDirName = files.extractedDirName;
        manifest.archiveTargetDir = ModelConfigFactory::getSherpaModel() + "/" + files.extractedDirName;
        QDir().mkpath(manifest.archiveTargetDir);
        break;
    }

    case ModelArch::Unsupported:
    default:
        LOG_WARN(QString("BuildManifest: unsupported or unmapped ModelArch for %1").arg(repoId));
        break;
    }

    return manifest;
}
