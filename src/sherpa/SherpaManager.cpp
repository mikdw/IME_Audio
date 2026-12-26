#include "SherpaManager.h"
#include <QFileInfo>
#include <QFile>
#include <QCoreApplication>
#include <QDir>
#include <QDebug>
#include <QTimer>
#include <QtConcurrent> 
#include "utils/Logger.h"
#include "utils/Diagnostics.h"
#include "utils/AppPaths.h"
#include <QElapsedTimer>
#include "utils/ExtractTool.h"
#include "config/ConfigManager.h"
#include "LanguageCatalog.h"
#include "ModelLoadCheck.h"
#include "audio/SpeechScan.h"


SherpaManager::SherpaManager(QObject* parent)
    : ISherpaRecognizer(parent), m_isLoaded(false)
{
    m_punctuator = new SherpaPunctuator(this);
    m_workerThread = QThread::create([this]() { workerLoop(); });
    m_workerThread->start();

    m_idleTimer = new QTimer(this);
    m_idleTimer->setSingleShot(true);
    m_idleTimer->setInterval(kIdleUnloadMs);
    connect(m_idleTimer, &QTimer::timeout, this, [this]() {
        // 停止录音就开始计时，很长的录音可能到点还没识别完，这时卸载整段文字就没了。
        // 先查队列再查是否在忙：任务出队和置忙在同一把锁里，反过来会漏掉刚好出队的那一个
        if (pendingCount() > 0 || isBusy()) {
            m_idleTimer->start();
            return;
        }
        LOG_INFO("Model idle over 30 minutes, auto-unloaded to free memory");
        unloadModel();
        emit idleUnloaded();
    });
}

SherpaManager::~SherpaManager(){
    unloadModel();
    shutdown();
}

void SherpaManager::shutdown()
{
    {
        QMutexLocker locker(&m_queueMutex);
        m_stopWorker = true;
        m_queueNotEmpty.wakeAll(); 
    }
    m_workerThread->wait(); 
    delete m_workerThread;
    m_workerThread = nullptr;
}

bool SherpaManager::isModelLoaded() const
{
    return m_isLoaded;
}

QString SherpaManager::loadedRepoId() const
{
    QMutexLocker locker(&m_recognizerMutex);
    return m_isLoaded ? m_currentRepoId : QString();
}

QStringList SherpaManager::loadedRepoIds() const
{
    QMutexLocker locker(&m_recognizerMutex);
    if (!m_isLoaded) return {};
    QStringList repos{ m_currentRepoId };
    if (m_specialRecognizer) repos << m_specialRepoId;
    return repos;
}

bool SherpaManager::isBusy() const
{
    return m_busyFlag;
}

int SherpaManager::pendingCount() const
{
    QMutexLocker locker(&m_queueMutex);
    return m_queue.size();
}

bool SherpaManager::loadPending() const
{
    QMutexLocker locker(&m_queueMutex);
    return m_loadsInFlight > 0;
}

void SherpaManager::unloadModel()
{
    if (m_idleTimer) m_idleTimer->stop();
    m_unloading = true;
    {
        QMutexLocker queueLocker(&m_queueMutex);
        for (const PendingTask& t : std::as_const(m_queue)) {
            if (t.type == TaskType::Load) --m_loadsInFlight;
        }
        m_queue.clear();
    }
    emit queueSizeChanged(0);
    while (isBusy()) {
        QThread::msleep(5);
    }
    m_unloading = false;

    {
        QMutexLocker locker(&m_recognizerMutex);
        releaseRecognizers();
        m_loadedProvider = GpuProvider::Unknown;
        m_loadedRequestedCuda = false;
    }

    m_punctuator->unload();
    LOG_DEBUG("Sherpa model unloaded, memory released.");
    LOG_INFO("Unload succeeded");
}

void SherpaManager::releaseRecognizers()
{
    m_isLoaded = false;
    m_offlineRecognizer.reset();
    m_onlineRecognizer.reset();
    m_specialRecognizer.reset();
    m_autoLanguage.clear();
    m_specialRepoId.clear();
    m_kind = RecognizerKind::None;
    m_streamHotwords = false;
    m_currentRepoId.clear();
}

bool SherpaManager::reloadModel(const AppConfig& config) {
    m_voiceThreshold = config.audio.voiceThreshold;
    const bool autoMode = config.autoLanguageActive();
    bool promptHotwords = false;
    if (!autoMode) {
        const QString repoId = ModelRegistry::FindByDisplayName(
            config.sherpa.languageModel,
            config.sherpa.localModelRepoId);

        if (repoId.isEmpty()) {
            LOG_WARN("No matching model found!");
            return false;
        }

        const ModelDescriptor* desc = ModelRegistry::Find(repoId);
        promptHotwords = desc && (desc->arch == ModelArch::FunasrNano || desc->arch == ModelArch::Qwen3Asr);
    }
    auto sameModel = [&config, autoMode, promptHotwords](const AppConfig& other) {
        if (other.autoLanguageActive() != autoMode
            || other.sherpa.threads != config.sherpa.threads
            || other.sherpa.useGpu != config.sherpa.useGpu) return false;
        // 自动模式用哪些模型只由组合决定，和手动选的语言、模型无关
        if (autoMode) return other.sherpa.autoLanguage == config.sherpa.autoLanguage;
        return (!promptHotwords || other.sherpa.hotwords == config.sherpa.hotwords)
            && other.sherpa.languageModel == config.sherpa.languageModel
            && other.sherpa.localModelRepoId == config.sherpa.localModelRepoId;
    };

    // 有加载在途时以最后那次为准：已加载的马上会被它换掉（文件转录与自动模式来回切时就是这样）
    {
        QMutexLocker locker(&m_queueMutex);
        if (m_loadsInFlight > 0) {
            // 启动预加载未完成时开始录音：再排一个加载会清掉已加载的识别器，直接等在途那次完成
            if (sameModel(m_lastLoadRequest)) {
                LOG_DEBUG("Model load already in flight, waiting for it.");
                return true;
            }
        } else if (m_isLoaded && sameModel(m_configCopy)) {
            LOG_DEBUG("The model has been loaded.");
            return false;
        }
    }

    loadModelAsync(config, true);
    return true;
}

void SherpaManager::loadModelAsync(const AppConfig& config, bool isReload)
{
    m_voiceThreshold = config.audio.voiceThreshold;
    {
        QMutexLocker locker(&m_queueMutex);
        ++m_loadsInFlight;
        m_lastLoadRequest = config;
        m_queue.enqueue({ TaskType::Load, {}, 0, config, isReload });
        m_queueNotEmpty.wakeOne();
    }
    emit queueSizeChanged(pendingCount());
}

void SherpaManager::loadModel(const AppConfig& config, bool isReload)
{
    QMutexLocker locker(&m_recognizerMutex);
    if (config.autoLanguageActive()) {
        loadAutoModels(config, isReload);
        return;
    }
    // 切回普通模式：专用模型和按 auto 语种加载的 SenseVoice 都不能沿用
    if (!m_autoLanguage.isEmpty()) releaseRecognizers();

    QString repoId = ModelRegistry::FindByDisplayName(
        config.sherpa.languageModel,
        config.sherpa.localModelRepoId);

    if (repoId.isEmpty()) {
        LOG_WARN(QString("Model not found (languageModel=%1, localModelRepoId=%2)")
                     .arg(config.sherpa.languageModel, config.sherpa.localModelRepoId));
        return;
    }

    const QString selectedRepoId = repoId;
    repoId = ModelRegistry::ResolveForMode(selectedRepoId, config.sherpa.useGpu);
    if (repoId != selectedRepoId) {
        LOG_INFO(QString("Using GPU variant %1 for selected model %2").arg(repoId, selectedRepoId));
    }

    const QString modelDir = ModelConfigFactory::getSherpaModel() + "/" + repoId.split("/").last();
    LOG_DEBUG(QString("Model load | repo=%1 dir=%2 threads=%3 gpu=%4 reload=%5")
                  .arg(repoId, modelDir).arg(config.sherpa.threads).arg(config.sherpa.useGpu).arg(isReload));

    if (!SherpaInstaller::isInstalled(repoId)) {
        LOG_WARN(QString("Model not installed: %1").arg(modelDir));
        return;
    }
    // 旧版本解压压缩包类模型时没摊平，留下 X/X/：sherpa 在外层找不到文件，识别器悄悄失效、转录恒为空
    if (ExtractTool::flattenWrapper(modelDir, repoId.split("/").last()))
        LOG_WARN("Repaired nested model directory: " + modelDir);
    Diagnostics::logDirectoryListing("Model load | files", modelDir);

    const ModelDescriptor* desc = ModelRegistry::Find(repoId);
    bool punctuatorBound = ModelRegistry::shouldUseNeuralPunct(*desc, config.sherpa.languageModel);
    if (punctuatorBound) {
        QString punctDirName = ModelRegistry::NeuralPunctModel::sharedDir();
        if (ModelRegistry::NeuralPunctModel::installing) {
            LOG_INFO("Punctuation model is being installed, it will be loaded afterwards");
        }else if (!ModelRegistry::NeuralPunctModel::isInstalled()) {

            LOG_WARN(QString("Model or tokens file does not exist! %1").arg(punctDirName));
        }else {
            const bool punctLoaded = m_punctuator->load(punctDirName);
            ModelRegistry::NeuralPunctModel::broken = !punctLoaded;
            if (!punctLoaded) {
                LOG_WARN("Neural punctuation model failed to load; reverting to heuristic punctuation.");
                const auto notice = ModelLoadCheck::punctFailureNotice();
                emit loadFailed(notice.title, notice.cause);
            }
        }
    }else {
        m_punctuator->unload();
    }

    if (!isReload && m_isLoaded && m_currentRepoId == repoId) {
        LOG_DEBUG(QString("Model %1 already loaded, reusing cached recognizer.").arg(repoId));
        emit loadProviderResolved({repoId, m_loadedProvider, m_loadedRequestedCuda,
                                   m_loadedProvider != GpuProvider::Unknown});
        return;
    }

    // GPU 变体用 CUDA 且不回退 CPU：创建失败时要保住已加载的模型，所以成功后才释放旧的
    const bool keepOldOnFail = ModelRegistry::ShouldUseCuda(*desc, config.sherpa.useGpu);
    if (!keepOldOnFail) releaseRecognizers();

	QElapsedTimer loadTimer;
	loadTimer.start();
	auto result = ModelRegistry::GetConfig(repoId, config.sherpa);
	if (!result.isLoaded) {
	    // 模型列表里只有 CPU 版那一行（卸载时连 GPU 版一起删），所以报用户选的那个，不报 GPU 版
	    // 回界面线程再取语言名：启动时的加载早于翻译装好，在这里取到的是英文，和设置页上的对不上
	    QMetaObject::invokeMethod(this, [this, cudaFailed = result.cudaFailed, language = config.sherpa.languageModel,
	                                     model = ModelRegistry::Find(selectedRepoId)->displayName]() {
	        const auto notice = ModelLoadCheck::failureNotice(cudaFailed, LanguageCatalog::displayName(language), model);
	        emit loadFailed(notice.title, notice.cause);
	    }, Qt::QueuedConnection);
	    if (!keepOldOnFail) m_isLoaded = false;
	    LOG_ERROR(QString("Load failed: recognizer not created for %1 after %2 ms (dir=%3), "
	                      "see the recognizer creation error above and voice_ime.stderr.log")
	                  .arg(repoId).arg(loadTimer.elapsed()).arg(modelDir));
	    emit loadProviderResolved({repoId, GpuProvider::Unknown, result.requestedCuda, false});
	    return;
	}
	if (keepOldOnFail) releaseRecognizers();
	m_isLoaded = true;

    switch (result.kind)
    {
	case RecognizerKind::Offline:
        if (auto* pOffline = std::get_if<std::unique_ptr<sherpa_onnx::cxx::OfflineRecognizer>>(&result.recognizer)) {
            m_offlineRecognizer = std::move(*pOffline);
            m_kind = RecognizerKind::Offline;
        }
        else {
            LOG_WARN("Variant content does not match RecognizerKind::Offline!");
        }
		break;
	case RecognizerKind::Online:
        if (auto* pOnline = std::get_if<std::unique_ptr<sherpa_onnx::cxx::OnlineRecognizer>>(&result.recognizer)) {
            m_onlineRecognizer = std::move(*pOnline);
            m_kind = RecognizerKind::Online;
        }
        else {
            LOG_WARN("Variant content does not match RecognizerKind::Online!");
        }
		break;
    default:
        break;
    }

    if (m_isLoaded) {
        m_streamHotwords = desc->arch == ModelArch::Qwen3Asr;
        m_decodeLimit = ModelRegistry::DecodeLimitOf(desc->arch);
        m_currentRepoId = repoId;
        m_loadedProvider = result.provider;
        m_loadedRequestedCuda = result.requestedCuda;
        m_configCopy = config;
        LOG_DEBUG(QString("Model load | ok: %1 kind=%2 in %3 ms")
                      .arg(repoId).arg(static_cast<int>(m_kind)).arg(loadTimer.elapsed()));
        emit loadProviderResolved({repoId, result.provider, result.requestedCuda, true});
    } else {
        LOG_ERROR(QString("Model load | recognizer variant unusable for %1 (kind=%2)")
                      .arg(repoId).arg(static_cast<int>(result.kind)));
        emit loadProviderResolved({repoId, GpuProvider::Unknown, result.requestedCuda, false});
    }
}

// 自动识别语言模式要的模型缺一个就整体失败：只剩一半时另一种语言会被悄悄认错
void SherpaManager::loadAutoModels(const AppConfig& config, bool isReload)
{
    const QString pair = config.sherpa.autoLanguage;
    if (!isReload && m_isLoaded && m_autoLanguage == pair) {
        LOG_DEBUG(QString("Auto language models already loaded (pair=%1)").arg(pair));
        emit loadProviderResolved({m_currentRepoId, m_loadedProvider, m_loadedRequestedCuda,
                                   m_loadedProvider != GpuProvider::Unknown});
        return;
    }

    releaseRecognizers();
    m_punctuator->unload();   // SenseVoice 自带标点；神经标点只认中英文

    const QStringList repos = AutoLanguage::modelsFor(pair);
    for (const QString& repoId : repos) {
        if (!SherpaInstaller::isInstalled(repoId)) {
            LOG_WARN(QString("Auto language (pair=%1): required model not installed: %2").arg(pair, repoId));
            return;
        }
    }

    QElapsedTimer loadTimer;
    loadTimer.start();
    std::vector<std::unique_ptr<sherpa_onnx::cxx::OfflineRecognizer>> recognizers;
    std::vector<DecodeLimit> limits;
    ModelRegistry::Result first;
    for (const QString& repoId : repos) {
        const QString name = repoId.split("/").last();
        const QString modelDir = ModelConfigFactory::getSherpaModel() + "/" + name;
        if (ExtractTool::flattenWrapper(modelDir, name))
            LOG_WARN("Repaired nested model directory: " + modelDir);
        Diagnostics::logDirectoryListing("Model load | files", modelDir);

        // 语种固定让 SenseVoice 自己判断：它给出的语种标签是判定的依据之一
        auto result = ModelRegistry::GetConfig(repoId, config.sherpa, false, QStringLiteral("auto"));
        auto* offline = std::get_if<std::unique_ptr<sherpa_onnx::cxx::OfflineRecognizer>>(&result.recognizer);
        if (!result.isLoaded || !offline) {
            LOG_ERROR(QString("Auto language (pair=%1): load failed for %2 (dir=%3), "
                              "see the recognizer creation error above and voice_ime.stderr.log")
                          .arg(pair, repoId, modelDir));
            emit loadProviderResolved({repoId, GpuProvider::Unknown, result.requestedCuda, false});
            const ModelDescriptor* desc = ModelRegistry::Find(repoId);
            // 回界面线程再取语言名，原因见 loadModel
            QMetaObject::invokeMethod(this, [this, code = repoId == repos[0] ? QStringLiteral("zh") : pair,
                                             model = desc ? desc->displayName : name]() {
                // 模型列表只列当前识别语言的模型，要先换过去才看得到
                const QString language = LanguageCatalog::displayName(LanguageCatalog::keyOfCode(code));
                emit loadFailed(QStringLiteral("自动识别语言的模型加载失败"),
                                QStringLiteral("模型文件可能已损坏。请到“转录设置”页把识别语言换成“%1”，在模型列表里卸载 %2，再重新选择组合下载")
                                    .arg(language, model));
            }, Qt::QueuedConnection);
            return;
        }
        recognizers.push_back(std::move(*offline));
        limits.push_back(ModelRegistry::DecodeLimitOf(ModelRegistry::Find(repoId)->arch));
        if (recognizers.size() == 1) {
            first.provider = result.provider;
            first.requestedCuda = result.requestedCuda;
        }
    }

    m_offlineRecognizer = std::move(recognizers[0]);
    m_decodeLimit = limits[0];
    m_currentRepoId = repos[0];
    if (recognizers.size() > 1) {
        m_specialRecognizer = std::move(recognizers[1]);
        m_specialLimit = limits[1];
        m_specialRepoId = repos[1];
    }
    m_kind = RecognizerKind::Offline;
    m_autoLanguage = pair;
    m_loadedProvider = first.provider;
    m_loadedRequestedCuda = first.requestedCuda;
    m_configCopy = config;
    m_isLoaded = true;
    LOG_DEBUG(QString("Model load | ok: auto language pair=%1 (%2) in %3 ms")
                  .arg(pair, repos.join(", ")).arg(loadTimer.elapsed()));
    emit loadProviderResolved({m_currentRepoId, first.provider, first.requestedCuda, true});
}

QString SherpaManager::Detail::tag() const
{
    QString best;
    int chars = -1;
    for (auto it = tagChars.cbegin(); it != tagChars.cend(); ++it) {
        if (it.value() > chars) {
            best = it.key();
            chars = it.value();
        }
    }
    return best;
}

bool SherpaManager::transcribeSync(const QByteArray& pcmData, int sampleRate, const std::optional<QString>& hotwords, QString* outText, QString* outError, QString* outLanguage)
{
    QMutexLocker locker(&m_recognizerMutex);
    if (!m_isLoaded || m_kind == RecognizerKind::None) {
        LOG_WARN("Sherpa transcription failed: model not loaded");
        if (outError) *outError = QStringLiteral("模型尚未加载初始化");
        return false;
    }

    if (pcmData.isEmpty()) {
        LOG_WARN("Sherpa transcription failed: empty audio");
        if (outError) *outError = QStringLiteral("音频文件不存在");
        return false;
    }

    const int16_t* rawSamples = reinterpret_cast<const int16_t*>(pcmData.constData());
    const int count = pcmData.size() / 2;
    if (count == 0) return false;

    std::vector<float> samples(count);
    for (int i = 0; i < count; ++i)
        samples[i] = rawSamples[i] / 32768.0f;

    if (!m_autoLanguage.isEmpty())
        return transcribeAuto(samples, sampleRate, outText, outError, outLanguage);

    const Decoder decoder{ m_offlineRecognizer.get(), m_decodeLimit, m_currentRepoId };
    switch (m_kind) {
    case RecognizerKind::Offline:
        // 长录音分段时已逐段加过标点
        if (m_decodeLimit.maxSec > 0 && count > m_decodeLimit.maxSec * sampleRate)
            return decode(decoder, samples, sampleRate, hotwords, outText, outError);
        if (!decode(decoder, samples, sampleRate, hotwords, outText, outError)) return false;
        break;
    case RecognizerKind::Online:
        if (!transcribeOnline(samples, sampleRate, outText, outError)) return false;
        break;
    default:
        LOG_WARN("Sherpa transcription failed: unknown recognizer kind");
        if (outError) *outError = QStringLiteral("未知的识别器类型");
        return false;
    }
    if (outText) *outText = m_punctuator->punctuate(*outText);
    return true;
}

// 两个模型各识别一遍整段，再由 AutoLanguage 决定语言和用哪份文字
bool SherpaManager::transcribeAuto(const std::vector<float>& samples, int sampleRate, QString* outText, QString* outError, QString* outLanguage)
{
    // 不补静音时印地语模型常常只吐出几个字
    constexpr double kSpecialTailSeconds = 0.8;

    Detail general;
    AutoLanguage::Input input;
    input.pair = m_autoLanguage;
    input.seconds = double(samples.size()) / sampleRate;
    if (!decode({ m_offlineRecognizer.get(), m_decodeLimit, m_currentRepoId, 0, &general },
                samples, sampleRate, std::nullopt, &input.senseVoiceText, outError)) return false;
    input.senseVoiceTag = general.tag();

    if (m_specialRecognizer) {
        Detail special;
        if (!decode({ m_specialRecognizer.get(), m_specialLimit, m_specialRepoId, kSpecialTailSeconds, &special },
                    samples, sampleRate, std::nullopt, &input.specialText, outError)) return false;
        input.tokenCount = special.tokens;
        if (special.tokens > 0) input.meanLogProb = special.logProbSum / special.tokens;
    }

    const AutoLanguage::Decision decision = AutoLanguage::decide(input);
    LOG_DEBUG(QString("Auto language | pair=%1 tag=%2 -> %3 (score %4, %5 chars)")
                  .arg(m_autoLanguage, input.senseVoiceTag, decision.language)
                  .arg(decision.score, 0, 'f', 2).arg(decision.text.size()));
    if (outText) *outText = decision.text;
    if (outLanguage) *outLanguage = decision.language;
    return true;
}

bool SherpaManager::decode(const Decoder& decoder, const std::vector<float>& samples, int sampleRate, const std::optional<QString>& hotwords, QString* outText, QString* outError)
{
    if (decoder.limit.maxSec > 0 && samples.size() > decoder.limit.maxSec * sampleRate)
        return transcribeLong(decoder, samples, sampleRate, hotwords, outText, outError);
    return transcribeOffline(decoder, samples, sampleRate, hotwords, outText, outError);
}

bool SherpaManager::transcribeOffline(const Decoder& decoder, const std::vector<float>& samples, int sampleRate, const std::optional<QString>& hotwords, QString* outText, QString* outError, int maxTokens)
{
    if (!decoder.recognizer) {
        LOG_WARN("Sherpa transcription failed: offline recognizer not initialized");
        if (outError) *outError = QStringLiteral("离线识别器未初始化");
        return false;
    }

    try {
        auto stream = decoder.recognizer->CreateStream();
        // 空串也要设：流上的选项优先于加载时的全局热词，"这句没有相关词"就该不带热词，提示词更短也更快
        if (hotwords && m_streamHotwords)
            stream.SetOption("hotwords", hotwords->toUtf8().constData());
        if (maxTokens > 0) stream.SetOption("max_new_tokens", std::to_string(maxTokens).c_str());
        // 离线流只能送一次音频，静音要先拼在后面
        std::vector<float> padded;
        if (decoder.tailSeconds > 0) {
            padded = samples;
            padded.resize(samples.size() + static_cast<size_t>(decoder.tailSeconds * sampleRate), 0.0f);
        }
        const std::vector<float>& audio = padded.empty() ? samples : padded;
        stream.AcceptWaveform(sampleRate, audio.data(), static_cast<int32_t>(audio.size()));

        decoder.recognizer->Decode(&stream);
        auto result = decoder.recognizer->GetResult(&stream);

        if (result.text.empty()) {
            LOG_WARN(QString("Offline recognizer returned empty text (repo=%1, samples=%2)")
                .arg(decoder.repoId).arg(samples.size()));
        }

        QString text = QString::fromStdString(result.text);
        // LLM 型识别器偶尔越过结束符继续生成，其后都是幻觉
        const qsizetype end = text.indexOf(QLatin1String("<|endoftext|>"));
        if (end >= 0) text.truncate(end);
        if (decoder.detail) {
            decoder.detail->tagChars[QString::fromStdString(result.lang)] += int(text.trimmed().size());
            AutoLanguage::addLogProbs(QByteArray::fromStdString(result.json),
                                      &decoder.detail->logProbSum, &decoder.detail->tokens);
        }
        if (outText) *outText = text.trimmed();
        return true;
    }
    catch (const std::exception& e) {
        LOG_WARN(QString("Sherpa transcription failed: %1").arg(QString::fromLocal8Bit(e.what())));
        if (outError) *outError = QString::fromLocal8Bit(e.what());
        return false;
    }
}

// 录音超过模型一次能识别的长度：按停顿切开逐段识别，再拼成一个结果，对外仍是一次听写
bool SherpaManager::transcribeLong(const Decoder& decoder, const std::vector<float>& samples, int sampleRate, const std::optional<QString>& hotwords, QString* outText, QString* outError)
{
    // 识别要好几分钟，卸载模型或退出时不能让界面干等
    const auto cancelled = [this]() { return m_unloading || m_stopWorker; };
    const SpeechScan scan(SpeechScan::modelPath(m_configCopy), m_voiceThreshold / 1000.0f, cancelled);
    const auto pieces = LongRecording::split(samples, sampleRate, scan.speech(samples, sampleRate), decoder.limit);
    LOG_INFO(QString("Recording of %1 s exceeds the %2 s limit of %3, decoding in %4 pieces")
                 .arg(double(samples.size()) / sampleRate, 0, 'f', 1).arg(decoder.limit.maxSec)
                 .arg(decoder.repoId).arg(pieces.size()));

    const auto seconds = [sampleRate](const SampleRange& range) {
        return QString("%1 - %2 s").arg(double(range.begin) / sampleRate, 0, 'f', 2).arg(double(range.end) / sampleRate, 0, 'f', 2);
    };
    LongRecording::Steps steps;
    steps.recognize = [&](const SampleRange& range, QString* text) {
        const std::vector<float> piece(samples.begin() + range.begin, samples.begin() + range.end);
        if (!transcribeOffline(decoder, piece, sampleRate, hotwords, text, outError, decoder.limit.maxTokens)) return false;
        // 与连续听写一致：先逐段加标点再拼。反过来会在拼接补的逗号、句号旁边再加一个
        *text = m_punctuator->punctuate(*text);
        const QString entry = QString("Long recording | %1: %2 chars").arg(seconds(range)).arg(text->size());
        // 只空一段时整次结果照样有字，界面上看不出中间少了什么，只能靠日志查
        if (text->isEmpty()) LOG_WARN(entry);
        else LOG_DEBUG(entry);
        return true;
    };
    steps.hearsFaintSpeech = [&](const SampleRange& range) {
        const bool heard = scan.hearsFaintSpeech(samples, range, sampleRate);
        if (!heard) LOG_INFO(QString("Long recording | %1: no speech, skipped").arg(seconds(range)));
        return heard;
    };
    steps.cancelled = cancelled;

    const auto outcome = LongRecording::recognize(pieces, steps, outText);
    if (outcome == LongRecording::Outcome::Cancelled) {
        LOG_WARN("Long recording dropped: model is being unloaded");
        if (outError) *outError = QStringLiteral("模型已卸载");
    }
    return outcome == LongRecording::Outcome::Done;
}

bool SherpaManager::transcribeOnline(const std::vector<float>& samples, int sampleRate, QString* outText, QString* outError)
{
    if (!m_onlineRecognizer) {
        LOG_WARN("Sherpa transcription failed: online recognizer not initialized");
        if (outError) *outError = QStringLiteral("在线识别器未初始化");
        return false;
    }

    try {
        auto stream = m_onlineRecognizer->CreateStream();

        const int32_t chunkSize = static_cast<int32_t>(0.1 * sampleRate);
        int32_t offset = 0;
        const int32_t total = static_cast<int32_t>(samples.size());

        while (offset < total) {
            int32_t n = std::min(chunkSize, total - offset);
            stream.AcceptWaveform(sampleRate, samples.data() + offset, n);
            offset += n;

            while (m_onlineRecognizer->IsReady(&stream)) {
                m_onlineRecognizer->Decode(&stream);
            }
        }

        stream.InputFinished();
        while (m_onlineRecognizer->IsReady(&stream)) {
            m_onlineRecognizer->Decode(&stream);
        }

        auto result = m_onlineRecognizer->GetResult(&stream);
        if (outText) *outText = QString::fromStdString(result.text).trimmed();
        return true;
    }
    catch (const std::exception& e) {
        LOG_WARN(QString("Sherpa transcription failed: %1").arg(QString::fromLocal8Bit(e.what())));
        if (outError) *outError = QString::fromLocal8Bit(e.what());
        return false;
    }
}

void SherpaManager::transcribeAsync(const QByteArray& pcmData, int sampleRate, std::optional<QString> hotwords)
{
    if (pcmData.isEmpty()) return;
    // 不因模型未加载而丢弃：utterance 排在 Load 任务之后，worker 串行执行，避免 Loading 态说话被抛弃
    {
        QMutexLocker locker(&m_queueMutex);
        m_queue.enqueue({ TaskType::Transcribe, pcmData, sampleRate, {}, false, std::move(hotwords) });
        m_queueNotEmpty.wakeOne();
    }
    emit queueSizeChanged(pendingCount());
}

void SherpaManager::pauseIdleTimer()
{
    m_idlePaused = true;
    if (m_idleTimer) m_idleTimer->stop();
}

void SherpaManager::resumeIdleTimer()
{
    m_idlePaused = false;
    if (m_idleTimer) m_idleTimer->start();
}

// 在 worker 线程调用：定时器属于主线程，且录音 / 文件转录期间不能武装，否则长任务会被空闲卸载打断。
void SherpaManager::armIdleTimer()
{
    QMetaObject::invokeMethod(this, [this]() {
        if (!m_idlePaused && m_isLoaded) m_idleTimer->start();
    }, Qt::QueuedConnection);
}

void SherpaManager::workerLoop()
{
    forever{
        PendingTask  task;

        {
            QMutexLocker locker(&m_queueMutex);
            while (m_queue.isEmpty() && !m_stopWorker) {
                m_queueNotEmpty.wait(&m_queueMutex);
            }
            if (m_stopWorker && m_queue.isEmpty()) {
                return;
            }
            task = m_queue.dequeue();
            m_busyFlag = true;
        }
        emit queueSizeChanged(pendingCount());

        switch (task.type) {
        case TaskType::Load:
            loadModel(task.config, task.isReload);
            {
                QMutexLocker locker(&m_queueMutex);
                --m_loadsInFlight;
            }
            if (m_isLoaded) armIdleTimer();
            emit modelLoadFinished(m_isLoaded);
            break;
        case TaskType::Transcribe: {
            QString text, error, language;
            bool success = transcribeSync(task.pcmData, task.sampleRate, task.hotwords, &text, &error, &language);

            emit utteranceTranscribed(success, text, error, success ? language : QString());
            break;
        }
        default: break;
        }

        {
            QMutexLocker locker(&m_queueMutex);
            m_busyFlag = false;
        }
    }
}


SherpaInstaller::SherpaInstaller(QNetworkAccessManager* nam, QObject* parent) : QObject(parent)
{
    m_extractQueue = new TaskQueueManager(this);
    connect(this, &SherpaInstaller::installationFinished, this, [this](bool ok, const QString& msg) { ok ? LOG_DEBUG(msg) : LOG_WARN(msg); });
    connect(this, &SherpaInstaller::installFileError, this, [](const QString& repoId, const QString& filename, const QString&) {
        LOG_WARN(QString("Model file download failed: %1 (%2)").arg(repoId, filename));
    });
    connect(this, &SherpaInstaller::installGroupFinished, this, [](const QString& repoId, bool success, const QString&) {
        if (success) LOG_INFO(QString("Model install finished: %1").arg(repoId));
        else LOG_ERROR(QString("Model install failed: %1").arg(repoId));
    });

    m_downloadManager = new DownloadManager(nam, this);   // 要有父对象：退出时才会析构，下到一半的 .part 才会清掉

    connect(m_downloadManager, &DownloadManager::groupFileProgress, this, &SherpaInstaller::onGroupFileProgress);
    connect(m_downloadManager, &DownloadManager::groupFileFinished, this, &SherpaInstaller::onGroupFileFinished);
    connect(m_downloadManager, &DownloadManager::groupFileError, this, &SherpaInstaller::onGroupFileError);
    connect(m_downloadManager, &DownloadManager::groupFinished, this, &SherpaInstaller::onGroupFinished);
}

bool SherpaInstaller::isInstalling(const QString& repoId) const
{
    return m_activeManifests.contains(repoId) || !m_downloadManager->tasksInGroup(repoId).isEmpty();
}

namespace {
QString modelDirFor(const QString& repoId)
{
    return ModelConfigFactory::getSherpaModel() + "/" + repoId.split("/").last();
}
}

bool SherpaInstaller::isInstalled(const QString& repoId)
{
    // 目录存在且没有"安装中"标记才算装好；下到一半被杀留下的目录不算（升级前装好的旧模型没有标记，仍算已安装）
    return InstallMarker::isInstalled(modelDirFor(repoId));
}

void SherpaInstaller::ensurePunctModel(const QString& repoId)
{
    using Punct = ModelRegistry::NeuralPunctModel;
    const ModelDescriptor* desc = ModelRegistry::Find(repoId);
    if (!desc) return;
    const bool used = ModelRegistry::shouldUseNeuralPunct(*desc, ConfigManager::instance().config().sherpa.languageModel);
    if (!ModelLoadCheck::punctNeedsDownload(used, Punct::isInstalled(), Punct::broken, Punct::installing)) return;

    // 坏的旧文件等新的下完再删（onGroupFinished）：下载失败时不至于连它也没了，它有可能只是一时加载不了
    Punct::installing = true;
    const QString groupName = "神经标点模型(zh-en)";
    LOG_INFO("Start downloading punctuation model...");
    // 先发“开始”再提交下载，原因见 installModel
    emit installGroupStarted(Punct::repoId, groupName, 1);
    m_downloadManager->addGroupTask(Punct::repoId, groupName, QUrl(Punct::archiveUrl), Punct::localPath);
}

void SherpaInstaller::ensureStreamingModel(const QString& language)
{
    const QString repoId = ModelRegistry::StreamingModelFor(language);
    if (repoId.isEmpty()) return;

    if (isInstalled(repoId)) {
        emit streamingModelReady(repoId);
        return;
    }
    if (isInstalling(repoId)) return;

    if (InstallMarker::isIncomplete(modelDirFor(repoId))) QDir(modelDirFor(repoId)).removeRecursively();

    ModelInstallManifest manifest = ModelRegistry::BuildManifest(repoId);
    if (manifest.files.empty()) {
        LOG_WARN(QString("Live caption model has no files to download: %1").arg(repoId));
        return;
    }
    LOG_INFO(QString("Downloading live caption model: %1").arg(repoId));
    if (!InstallMarker::markInstalling(modelDirFor(repoId))) LOG_WARN(QString("Cannot create model directory: %1").arg(repoId));
    m_companionGroups.insert(repoId);
    emit installGroupStarted(repoId, manifest.displayName, static_cast<int>(manifest.files.size()));
    for (const auto& f : manifest.files) {
        m_downloadManager->addGroupTask(repoId, manifest.displayName, f.sourceUrl, f.localPath);
    }
}

void SherpaInstaller::installModel(const QString& repoId)
{
    // 自动模式的模型用不上标点模型和手动语言的字幕模型：下载前只问过识别模型，别顺带下载没告诉用户的
    const AppConfig& cfg = ConfigManager::instance().config();
    if (!cfg.autoLanguageActive() || !AutoLanguage::modelsFor(cfg.sherpa.autoLanguage).contains(repoId)) {
        ensurePunctModel(repoId);
        if (cfg.liveCaptionEnabled.load()) ensureStreamingModel(cfg.sherpa.languageModel);
    }

    if (isInstalling(repoId)) return;

    const QString modelPath = modelDirFor(repoId);
    if (InstallMarker::isInstalled(modelPath)) {
        emit installGroupFinished(repoId, true, tr("%1 is exist.").arg(repoId));
        emit loadModel(repoId, true, tr("Download Complete"));
        return;
    }
    if (InstallMarker::isIncomplete(modelPath)) {
        LOG_WARN(QString("Removing incomplete model directory: %1").arg(modelPath));
        QDir(modelPath).removeRecursively();
    }

    ModelInstallManifest manifest = ModelRegistry::BuildManifest(repoId);
    if (!InstallMarker::markInstalling(modelPath)) LOG_WARN(QString("Cannot create model directory: %1").arg(modelPath));

    // 先发"开始"再提交下载：同步失败时"失败"会在 addGroupTask 里先发出，若"开始"在后会把行内状态盖回下载中
    if (!manifest.archiveUrl.isEmpty()) {
        m_activeManifests[repoId] = manifest;
        emit installGroupStarted(repoId, manifest.displayName, 1);
        m_downloadManager->addGroupTask(repoId, manifest.displayName, QUrl(manifest.archiveUrl), manifest.archiveLocalPath);
        return;
    }

    emit installGroupStarted(repoId, manifest.displayName, static_cast<int>(manifest.files.size()));
    for (const auto& f : manifest.files) {
        m_downloadManager->addGroupTask(repoId, manifest.displayName, f.sourceUrl, f.localPath);
    }
}

void SherpaInstaller::cancelInstall(const QString& repoId)
{
    if (m_downloadManager->tasksInGroup(repoId).isEmpty()) return;
    emit installCancelled(repoId);
    m_downloadManager->cancelGroup(repoId);
}

void SherpaInstaller::uninstallAll()
{
    QString sherpaModelRoot = ModelConfigFactory::getSherpaModel();
    QDir dir(sherpaModelRoot);
    if (dir.exists() && dir.removeRecursively()) {
        emit installationFinished(true, "Sherpa Uninstall Complete");
    }
    else {
        emit installationFinished(false, "Uninstall Error");
    }
}

bool SherpaInstaller::uninstallModel(const QString& repoId)
{
    QString sherpaModelRoot = ModelConfigFactory::getSherpaModel();
    QString repoName = repoId.split("/").last();
    QDir dir(sherpaModelRoot + "/" + repoName);
    if (!dir.exists() || dir.removeRecursively()) {
        LOG_INFO(QString("Uninstall succeeded: %1").arg(repoId));
        return true;
    }
    LOG_ERROR(QString("Uninstall failed: %1 (files may be in use)").arg(repoId));
    return false;
}

void SherpaInstaller::onGroupFileProgress(const QString& groupId, const QString&, const QString& filename,
    qint64 received, qint64 total, int overallPercent)
{
    emit installFileProgress(groupId, filename, received, total, overallPercent);
}

void SherpaInstaller::onGroupFileFinished(const QString& groupId, const QString&, const QString& filename)
{
    emit installFileFinished(groupId, filename);
}

void SherpaInstaller::onGroupFileError(const QString& groupId, const QString&, const QString& filename, const QString& error)
{
    emit installFileError(groupId, filename, error);
}


void SherpaInstaller::ensureVadModel()
{
    const QString vadGroup = ModelRegistry::VadModel::repoId;
    const QString path = ModelRegistry::VadModel::localPath;
    if (QFile::exists(path) || QFile::exists(AppPaths::vadModelFile())) {
        emit vadModelReady(true, tr("VAD model ready"));
        return;
    }

    if (isInstalling(vadGroup)) return;

    QDir().mkpath(QFileInfo(path).absolutePath());
    LOG_INFO("VAD model (silero_vad_v6.onnx) missing, auto-downloading...");

    const QString displayName = tr("VAD Voice Activity Model");
    m_downloadManager->addGroupTask(vadGroup, displayName, QUrl(ModelRegistry::VadModel::archiveUrl), path);
    emit installGroupStarted(vadGroup, displayName, 1);
}

void SherpaInstaller::onGroupFinished(const QString& groupId, bool success)
{
    const QString vadGroup = ModelRegistry::VadModel::repoId;
    if (groupId == vadGroup) {
        const QString msg = success ? tr("VAD model ready") : tr("VAD model download failed");
        if (!success) {
            QFile::remove(ModelRegistry::VadModel::localPath);
        }
        emit installGroupFinished(groupId, success, msg);
        emit vadModelReady(success, msg);
        return;
    }

    const QString puncGroup = ModelRegistry::NeuralPunctModel::repoId;
    if (groupId == puncGroup) {
        if (!success) {
            ModelRegistry::NeuralPunctModel::installing = false;
            emit installGroupFinished(puncGroup, false, tr("Neural punctuation model download failed"));
            return;
        }
        const QString archivePath = ModelRegistry::NeuralPunctModel::localPath;
        const QString targetDir = ModelRegistry::NeuralPunctModel::sharedDir();
        // 旧文件留着的话，解压出来的新文件挪不到它的位置，读到的还是旧的
        if (!QDir(targetDir).removeRecursively()) {
            LOG_ERROR(QString("Cannot remove the old punctuation model: %1").arg(targetDir));
            QFile::remove(archivePath);
            ModelRegistry::NeuralPunctModel::installing = false;
            emit extractFailed(puncGroup, QStringLiteral("旧的标点模型删不掉，可能被占用或没有权限：%1").arg(QDir::toNativeSeparators(targetDir)));
            emit installGroupFinished(puncGroup, false, tr("Neural punctuation decompression failed"));
            return;
        }
        ModelRegistry::NeuralPunctModel::broken = false;
        auto* task = new ExtractTask(archivePath, targetDir);
        QObject::connect(task, &ExtractTask::extractStarted, this,
            [this, groupId](int total) { emit extractStarted(groupId, total); });
        QObject::connect(task, &ExtractTask::extractProgress, this,
            [this, groupId](int cur, int tot) { emit extractProgress(groupId, cur, tot); });
        QObject::connect(task, &ExtractTask::extractFinished, this,
            [this, groupId](bool ok) { emit extractFinished(groupId, ok); });
        QObject::connect(task, &BaseTask::taskFinished, this,
            [this, puncGroup](TaskResult result, const QString& message) {
                const bool ok = result == TaskResult::Success;
                ModelRegistry::NeuralPunctModel::installing = false;
                if (!ok) emit extractFailed(puncGroup, message);
                emit installGroupFinished(puncGroup, ok, ok ? tr("Neural punctuation model ready") : tr("Neural punctuation decompression failed"));
            });
        m_extractQueue->addTask(task);
        return;
    }

    if (m_companionGroups.contains(groupId)) {
        m_companionGroups.remove(groupId);
        if (!success) {
            uninstallModel(groupId);
            emit installGroupFinished(groupId, false, tr("Download Error"));
            return;
        }
        InstallMarker::markComplete(modelDirFor(groupId));
        emit installGroupFinished(groupId, true, tr("Download Complete"));
        emit streamingModelReady(groupId);
        return;
    }

    if (!success) {
        // 压缩包类模型失败时 m_activeManifests 里还留着记录，不清掉 isInstalling 恒为真，重试会被挡住
        m_activeManifests.remove(groupId);
        uninstallModel(groupId);
        emit installGroupFinished(groupId, false, tr("Download Error"));
        return;
    }

    auto it = m_activeManifests.find(groupId);
    if (it == m_activeManifests.end()) {
        InstallMarker::markComplete(modelDirFor(groupId));
        emit installGroupFinished(groupId, true, tr("Download Complete"));
        emit loadModel(groupId, true, tr("Download Complete"));
        return;
    }

    const ModelInstallManifest& manifest = it.value();
    LOG_DEBUG(QString("Extracting model archive: %1").arg(groupId));

    const QString archivePath = manifest.archiveLocalPath;
    const QString targetDir = manifest.archiveTargetDir;
    m_activeManifests.remove(groupId);

    auto* task = new ExtractTask(archivePath, targetDir);
    QObject::connect(task, &ExtractTask::extractStarted, this,
        [this, groupId](int total) { emit extractStarted(groupId, total); });
    QObject::connect(task, &ExtractTask::extractProgress, this,
        [this, groupId](int cur, int tot) { emit extractProgress(groupId, cur, tot); });
    QObject::connect(task, &ExtractTask::extractFinished, this,
        [this, groupId](bool ok) { emit extractFinished(groupId, ok); });
    QObject::connect(task, &BaseTask::taskFinished, this,
        [this, groupId](TaskResult result, const QString& message) {
            onSherpaExtractFinished(groupId, result == TaskResult::Success, message);
        });

    m_extractQueue->addTask(task);
}

void SherpaInstaller::onSherpaExtractFinished(const QString& groupId, bool ok, const QString& error)
{
    if (!ok) {
        LOG_ERROR(QString("Model extract failed: %1 (%2)").arg(groupId, error));
        // 先发原因再发"组失败"：界面在后者里用前者给出真实原因，而不是笼统的"请检查网络"
        emit extractFailed(groupId, error);
        emit installGroupFinished(groupId, false, tr("Extract Error"));
        return;
    }
    InstallMarker::markComplete(modelDirFor(groupId));
    emit installGroupFinished(groupId, true, tr("Download Complete"));
    emit loadModel(groupId, true, tr("Download Complete"));
}

SherpaDependencyManager::SherpaDependencyManager(QNetworkAccessManager* nam, QObject* parent)
    : QObject(parent)
{}

void SherpaDependencyManager::checkAndRepairDependencies(const QString& targetDir, bool useCuda, Downloader* downloader)
{
    m_targetDir = targetDir;
    m_downloader = downloader;
    m_isCuda = useCuda;
    m_currentIndex = 0;
    m_queue.clear();

    connect(m_downloader, &Downloader::finished, this, &SherpaDependencyManager::onDownloadFinished);
    connect(m_downloader, &Downloader::error, this, &SherpaDependencyManager::onDownloadError);
    startNext();
}

void SherpaDependencyManager::startNext()
{
    if (m_currentIndex >= m_queue.size()) {
        emit finished(true, "All dependencies downloaded successfully.");
        return;
    }

    const auto& dep = m_queue[m_currentIndex];
    QString savePath = QDir(m_targetDir).filePath(dep.archiveName);

    emit progress(QString("Downloading %1...").arg(dep.archiveName), 0);
    m_downloader->start(dep.url, savePath);
}


void SherpaDependencyManager::onDownloadFinished(const QString& path)
{
    emit progress("Extracting files...", 90);

    ExtractOptions opts;
    opts.destinationDir = m_targetDir;
    opts.filter = [](const QFileInfo& fi) {
        return fi.fileName().startsWith("onnx", Qt::CaseInsensitive);
        };
    QString error;
    if (ExtractTool::extractAndDeploy(path, opts, &error)) {
        m_currentIndex++;
        startNext();
    }else {
        emit finished(false, "Extraction failed: " + error);
    }
}

void SherpaDependencyManager::onDownloadError(const QString& err)
{
    emit finished(false, "Download failed: " + err);
}
