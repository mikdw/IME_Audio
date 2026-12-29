#include "SherpaManager.h"
#include <algorithm>
#include <QFileInfo>
#include <QFile>
#include <QCoreApplication>
#include <QDir>
#include <QDebug>
#include <QTimer>
#include "utils/Background.h"
#include "utils/Logger.h"
#include "utils/Diagnostics.h"
#include "utils/AppPaths.h"
#include <QElapsedTimer>
#include "utils/ExtractTool.h"
#include "ModelLoadCheck.h"
#include "ModelLoadNotice.h"
#include "audio/SpeechScan.h"
#include "audio/VadModelPath.h"


SherpaManager::SherpaManager(QObject* parent)
    : LocalRecognizer(parent), m_isLoaded(false)
{
    m_punctuator = new SherpaPunctuator(this);
    // 直接连接：两条通道、每次重新加载都会碰到同一份坏文件，只提示一次由共用的状态判断
    connect(this, &SherpaManager::punctLoadChecked, this, [this](bool ok) {
        if (!ModelRegistry::NeuralPunctModel::state.loadFinished(ok)) return;
        const auto notice = ModelLoadCheck::punctFailureNotice();
        emit loadFailed(notice.title, notice.cause);
    }, Qt::DirectConnection);
    // 回界面线程再拼提示，原因见 ModelLoadNotice::forRecognizer
    connect(this, &SherpaManager::recognizerLoadFailed, this,
            [this](const AppConfig& config, const QString& repoId, bool cudaFailed) {
        QMetaObject::invokeMethod(this, [this, config, repoId, cudaFailed]() {
            const auto notice = ModelLoadNotice::forRecognizer(config, repoId, cudaFailed);
            emit loadFailed(notice.title, notice.cause);
        }, Qt::QueuedConnection);
    }, Qt::DirectConnection);

    m_workerThread = Background::createThread("recognizer", [this]() { workerLoop(); });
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
    if (!ModelLoadNotice::modelExists(config)) {
        LOG_WARN("No matching model found!");
        return false;
    }

    // 有加载在途时以最后那次为准：已加载的马上会被它换掉（文件转录与自动模式来回切时就是这样）
    {
        QMutexLocker locker(&m_queueMutex);
        if (m_loadsInFlight > 0) {
            // 启动预加载未完成时开始录音：再排一个加载会清掉已加载的识别器，直接等在途那次完成
            if (ModelLoadNotice::sameModel(config, m_lastLoadRequest)) {
                LOG_DEBUG("Model load already in flight, waiting for it.");
                return true;
            }
        } else if (m_isLoaded && ModelLoadNotice::sameModel(config, m_configCopy)) {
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

    if (!ModelRegistry::IsInstalled(repoId)) {
        LOG_WARN(QString("Model not installed: %1").arg(modelDir));
        return;
    }
    // 旧版本解压压缩包类模型时没摊平，留下 X/X/：sherpa 在外层找不到文件，识别器悄悄失效、转录恒为空
    if (ExtractTool::flattenWrapper(modelDir, repoId.split("/").last()))
        LOG_WARN("Repaired nested model directory: " + modelDir);
    Diagnostics::logDirectoryListing("Model load | files", modelDir);

    const ModelDescriptor* desc = ModelRegistry::Find(repoId);
    bool punctuatorBound = m_punctuationEnabled && ModelRegistry::shouldUseNeuralPunct(*desc, config.sherpa.languageModel);
    if (punctuatorBound) {
        QString punctDirName = ModelRegistry::NeuralPunctModel::sharedDir();
        if (!ModelRegistry::NeuralPunctModel::isInstalled()) {

            LOG_WARN(QString("Model or tokens file does not exist! %1").arg(punctDirName));
        }else {
            // 已经装着时 load 不读文件，说明不了磁盘上那份是好是坏
            const bool alreadyLoaded = m_punctuator->isLoaded();
            if (!alreadyLoaded) emit loadStageStarted(ModelRegistry::NeuralPunctModel::repoId);
            const bool punctLoaded = m_punctuator->load(punctDirName);
            if (!punctLoaded) LOG_WARN("Neural punctuation model failed to load; reverting to heuristic punctuation.");
            if (!alreadyLoaded) emit punctLoadChecked(punctLoaded);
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
	emit loadStageStarted(repoId);
	auto result = ModelRegistry::GetConfig(repoId, config.sherpa);
	if (!result.isLoaded) {
	    emit recognizerLoadFailed(config, repoId, result.cudaFailed);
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
        ++m_loadSerial;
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
        if (!ModelRegistry::IsInstalled(repoId)) {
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

        emit loadStageStarted(repoId);
        // 语种固定让 SenseVoice 自己判断：它给出的语种标签是判定的依据之一
        auto result = ModelRegistry::GetConfig(repoId, config.sherpa, false, QStringLiteral("auto"));
        auto* offline = std::get_if<std::unique_ptr<sherpa_onnx::cxx::OfflineRecognizer>>(&result.recognizer);
        if (!result.isLoaded || !offline) {
            LOG_ERROR(QString("Auto language (pair=%1): load failed for %2 (dir=%3), "
                              "see the recognizer creation error above and voice_ime.stderr.log")
                          .arg(pair, repoId, modelDir));
            emit loadProviderResolved({repoId, GpuProvider::Unknown, result.requestedCuda, false});
            emit recognizerLoadFailed(config, repoId, false);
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
    ++m_loadSerial;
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

bool SherpaManager::transcribeSync(QByteArray pcmData, int sampleRate, const std::optional<QString>& hotwords, QString* outText, QString* outError, QString* outLanguage)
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
    // 几小时的录音这一份就有几百 MB，转换完就不再需要
    pcmData = QByteArray();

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
    const SpeechScan scan(vadModelPath(m_configCopy), m_voiceThreshold / 1000.0f, cancelled);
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
        emit progressed();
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
            if (offset % (10 * sampleRate) < n) emit progressed();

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
            // 逐个任务兜底：出错也要给出结果、线程继续干活，否则等结果的和 unloadModel 会一直等下去
            if (!Background::guarded("load model", [&]() { loadModel(task.config, task.isReload); })) m_isLoaded = false;
            {
                QMutexLocker locker(&m_queueMutex);
                --m_loadsInFlight;
            }
            if (m_isLoaded) armIdleTimer();
            emit modelLoadFinished(m_isLoaded);
            break;
        case TaskType::Transcribe: {
            QString text, error, language;
            bool success = false;
            if (!Background::guarded("transcribe", [&]() {
                    success = transcribeSync(std::move(task.pcmData), task.sampleRate, task.hotwords, &text, &error, &language);
                })) error = QStringLiteral("识别时程序内部出错");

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
