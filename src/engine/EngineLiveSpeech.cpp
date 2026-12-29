#include "EngineLiveSpeech.h"

#include <QElapsedTimer>
#include <QFile>
#include <QTimer>
#include <algorithm>
#include <vector>

#include "EngineProcess.h"
#include "audio/PauseCut.h"
#include "config/AppConfig.h"
#include "utils/Logger.h"

using EngineProtocol::Message;
using EngineProtocol::Type;

EngineLiveSpeech::EngineLiveSpeech(QString enginePath, const AppConfig& config, std::function<QString()> vadPath, QObject* parent)
    : LiveSpeech(parent), m_config(config), m_vadPath(std::move(vadPath)), m_silenceMs(config.effectiveSilenceTimeoutMs())
{
    m_engine = new EngineProcess(std::move(enginePath), { QStringLiteral("--live") }, this);
    connect(m_engine, &EngineProcess::received, this, &EngineLiveSpeech::onMessage);
    connect(m_engine, &EngineProcess::gone, this, &EngineLiveSpeech::onEngineGone);
    connect(m_engine, &EngineProcess::unusable, this, &EngineLiveSpeech::onEngineUnusable);

    m_watchdog = new QTimer(this);
    m_watchdog->setInterval(1000);
    connect(m_watchdog, &QTimer::timeout, this, [this]() { tick(); });

    m_idleTimer = new QTimer(this);
    m_idleTimer->setSingleShot(true);
    m_idleTimer->setInterval(kIdleExitMs);
    connect(m_idleTimer, &QTimer::timeout, this, [this]() { exitIfIdle(); });
}

EngineLiveSpeech::~EngineLiveSpeech() = default;

qint64 EngineLiveSpeech::enginePid() const { return m_engine->pid(); }
void EngineLiveSpeech::startEngine() { m_engine->start(); }
void EngineLiveSpeech::send(const Message& message) { m_engine->send(message); }
void EngineLiveSpeech::killEngine() { m_engine->kill(); }
void EngineLiveSpeech::waitEngine(int ms) { m_engine->wait(ms); }

qint64 EngineLiveSpeech::nowMs() const
{
    QElapsedTimer t;
    t.start();
    return t.msecsSinceReference();
}

qint64 EngineLiveSpeech::samples(int ms) const
{
    return qint64(ms) * m_config.audio.sampleRate / 1000;
}

// ---- 启动与结束 ----

void EngineLiveSpeech::start()
{
    m_running = true;
    m_captionReady = false;
    m_scorer = Scorer::None;
    m_scoreAsked = 0;
    m_deferred.clear();
    m_deferredGone.reset();
    m_speaking = false;
    m_segmentedTo = m_captionedTo = m_bufferBegin;
    m_replayEnd = bufferEnd();
    m_segmentStallSec = m_captionStallSec = 0;
    m_watchdog->start();
    startEngine();
    if (!m_running) return;   // 没启动起来，已经收过尾了

    sendDetector();
    if (!m_captionRepo.isEmpty()) sendCaptionLoad();
    const qsizetype step = qsizetype(samples(kReplayChunkMs)) * 2;
    for (qsizetype at = 0; at < m_buffer.size(); at += step)
        sendAudio(m_buffer.mid(at, step), m_bufferBegin + at / 2);
}

void EngineLiveSpeech::stop()
{
    m_watchdog->stop();
    m_idleTimer->stop();
    m_detector = Detector::None;
    m_captionReady = false;
    m_waiting = 0;
    m_scorer = Scorer::None;
    m_scoreAsked = 0;
    m_deferred.clear();
    m_deferredGone.reset();
    if (std::exchange(m_running, false)) killEngine();
}

void EngineLiveSpeech::exitIfIdle()
{
    if (!m_running || m_inUse || !m_captionRepo.isEmpty()) return;
    LOG_DEBUG("Live engine idle, process stopped");
    stop();
}

void EngineLiveSpeech::sendDetector()
{
    Message m;
    m.type = Type::Detector;
    m.vadPath = m_vadPath();
    m.voiceThreshold = m_config.audio.voiceThreshold;
    m.silenceMs = m_silenceMs;
    m.minRecordMs = m_config.audio.minRecordMs;
    m.maxSegmentMs = m_config.audio.maxSegmentMs;
    m_detector = Detector::Pending;
    m_segmentStallSec = 0;
    send(m);
}

void EngineLiveSpeech::sendCaptionLoad()
{
    Message m;
    m.type = Type::CaptionLoad;
    m.repoId = m_captionRepo;
    m.threads = m_captionThreads;
    m_captionReady = false;
    m_captionStallSec = 0;
    send(m);
    sendSimple(Type::CaptionRestart, m_epoch);
}

void EngineLiveSpeech::sendAudio(const QByteArray& pcm, qint64 position)
{
    Message m;
    m.type = Type::Audio;
    m.position = position;
    m.segment = m_segment;
    m.audio = pcm;
    send(m);
}

void EngineLiveSpeech::sendSimple(Type type, quint64 epoch)
{
    Message m;
    m.type = type;
    m.epoch = epoch;
    send(m);
}

// ---- 断句 ----

void EngineLiveSpeech::reloadDetector(int silenceMs)
{
    m_silenceMs = silenceMs;
    m_detectorProven = false;
    if (m_fallback) return;   // 这次录音已经不用引擎了，下次录音再带上新设置
    if (m_running) {
        sendDetector();
    } else if (m_config.effectiveContinuousMode() && QFile::exists(m_vadPath())) {
        start();   // 先准备好，按下录音时不用等；一直不录音就会自己退出
        if (m_running) m_idleTimer->start();
    }
}

bool EngineLiveSpeech::ensureDetector(int silenceMs)
{
    if (m_running && m_detector == Detector::Ready) {
        m_inUse = m_admitted = true;
        return true;
    }
    m_silenceMs = silenceMs;
    if (!QFile::exists(m_vadPath())) {
        LOG_ERROR(QString("VAD model not found: %1").arg(m_vadPath()));
        emit errorOccurred(QStringLiteral("录音启动失败"), QStringLiteral("VAD 模型缺失，正在自动下载，请稍候重试"));
        return false;
    }
    m_inUse = true;
    m_fallback = false;   // 用户重新开始录音：再试一次
    m_crashTimes.clear();
    if (!m_running) start();
    else if (m_detector != Detector::Pending) sendDetector();
    // 同样的设置之前加载成功过，只是空闲时进程退出了：不等，录音会排队
    if (m_detectorProven && !m_fallback) {
        m_admitted = true;
        return true;
    }
    m_starting = true;
    waitUntil(kStartWaitMs, [this] { return m_detector != Detector::Pending; });
    m_starting = false;
    if (m_detector == Detector::Failed) {   // 已经提示过
        leaveSession();
        return false;
    }
    // 还没加载完就先录着，录音会排队；引擎打不开或连续崩溃时按固定长度切句，也照常录
    m_admitted = true;
    return true;
}

bool EngineLiveSpeech::waitUntil(int ms, const std::function<bool()>& done)
{
    flushDeferred();   // 引擎可能在打分时已经没了，不先处理就会白等
    const qint64 deadline = nowMs() + ms;
    while (!done()) {
        const qint64 left = deadline - nowMs();
        if (left <= 0 || !m_running) return false;
        waitEngine(int(left));
    }
    return true;
}

void EngineLiveSpeech::acceptAudio(const QByteArray& pcm, qint64 position, bool segment)
{
    if (pcm.isEmpty() || (!segment && m_captionRepo.isEmpty())) return;
    m_inUse = true;
    m_segment = segment;
    if (segment) m_admitted = true;
    if (m_buffer.isEmpty() || position != bufferEnd()) {
        m_buffer.clear();
        m_bufferBegin = position;
        m_speechSeen = false;
        m_segmentedTo = m_captionedTo = m_heardTo = position;
    }
    m_buffer.append(pcm);

    if (m_fallback) {
        if (!segment) {
            m_buffer.clear();
            return;
        }
        reportSpeaking(true);   // 听不出有没有人说话了，当作一直在说，免得被当成安静而自动停止
        cutByLength();
        return;
    }
    if (!segment) trimBuffer(bufferEnd() - samples(kCaptionKeepMs));
    if (m_running) sendAudio(pcm, position);
    else start();
}

void EngineLiveSpeech::trimBuffer(qint64 position)
{
    const qint64 count = std::min(position, bufferEnd()) - m_bufferBegin;
    if (count <= 0) return;
    m_buffer.remove(0, qsizetype(count) * 2);
    m_bufferBegin += count;
}

QList<LiveSpeech::Sentence> EngineLiveSpeech::finishSession()
{
    QList<Sentence> out;
    bool answered = false;
    if (m_running && !m_fallback) {
        m_rest.clear();
        const quint64 id = m_waiting = ++m_nextId;
        Message m;
        m.type = Type::Finish;
        m.id = id;
        send(m);
        waitUntil(kFinishWaitMs, [this] { return m_waiting == 0; });
        answered = m_running && m_waiting == 0;
        if (answered) {
            out = std::exchange(m_rest, {});
        } else if (m_running) {
            LOG_ERROR("Live engine did not finish the recording in time, restarting it");
            if (m_scoreAsked) dropScorer();
            stop();
        }
    }
    if (!answered) out = takeRest();
    leaveSession();
    return out;
}

// 引擎没能给出结果：手里的录音整段交出去，宁可少断几句也不丢字
QList<LiveSpeech::Sentence> EngineLiveSpeech::takeRest()
{
    // 引擎已经听过、确定没人说话的不送，否则识别器会对着噪声编出字来
    const bool unheard = m_fallback || bufferEnd() - m_heardTo > samples(500);
    if (m_buffer.isEmpty() || (!m_speechSeen && !unheard)) return {};
    LOG_WARN(QString("Unsegmented recording handed over as one piece, %1 s")
                 .arg(double(m_buffer.size() / 2) / m_config.audio.sampleRate, 0, 'f', 1));
    return { { m_buffer, bufferEnd() } };
}

void EngineLiveSpeech::endSession()
{
    leaveSession();
}

void EngineLiveSpeech::leaveSession()
{
    m_inUse = false;
    m_admitted = false;
    m_fallback = false;
    m_buffer.clear();
    m_speechSeen = false;
    reportSpeaking(false);
    if (!m_running && !m_captionRepo.isEmpty()) start();   // 字幕模型先装好，下次录音不用等
    if (m_running) m_idleTimer->start();
}

bool EngineLiveSpeech::hearsSpeech(const QByteArray& pcm)
{
    if (!m_running || m_detector != Detector::Ready) return true;
    m_heard = true;
    m_waiting = ++m_nextId;
    Message m;
    m.type = Type::HearsSpeech;
    m.id = m_waiting;
    m.audio = pcm;
    send(m);
    if (!waitUntil(kHearWaitMs, [this] { return m_waiting == 0; }) && m_running) {
        LOG_ERROR("Live engine did not answer in time, restarting it");
        if (m_scoreAsked) dropScorer();
        stop();
        if (!m_captionRepo.isEmpty()) start();
    }
    return m_heard;
}

void EngineLiveSpeech::reportSpeaking(bool speaking)
{
    if (speaking == m_reportedSpeaking) return;
    m_reportedSpeaking = speaking;
    if (speaking) emit speechStarted();
    else emit speechEnded();
}

// ---- 字幕 ----

void EngineLiveSpeech::loadCaptions(const QString& repoId, int numThreads)
{
    if (repoId == m_captionRepo) return;
    if (repoId == m_badCaptionRepo && nowMs() - m_badCaptionAt < kCaptionCooldownMs) return;
    m_captionRepo = repoId;
    m_captionThreads = numThreads;
    if (m_running) sendCaptionLoad();
    else if (!m_fallback) start();
}

void EngineLiveSpeech::unloadCaptions(bool)
{
    if (m_captionRepo.isEmpty()) return;
    m_captionRepo.clear();
    m_captionReady = false;
    if (!m_running) return;
    // 没在录音就直接结束进程，内存全部还给系统。文件打开着也能删，不必等它放开
    if (m_inUse) {
        sendSimple(Type::CaptionUnload);
        loadScorerWhenReady();   // 它可能正等着字幕装好
    } else {
        stop();
    }
}

void EngineLiveSpeech::forgetCaptionFailure()
{
    m_badCaptionRepo.clear();
}

void EngineLiveSpeech::restartCaptions(quint64 epoch)
{
    m_epoch = epoch;
    if (m_running && !m_captionRepo.isEmpty()) sendSimple(Type::CaptionRestart, epoch);
}

void EngineLiveSpeech::cutCaptions(quint64 epoch, qint64 position, qint64 audioBegin)
{
    m_epoch = epoch;
    if (!m_running || m_captionRepo.isEmpty()) return;
    Message m;
    m.type = Type::CaptionCut;
    m.epoch = epoch;
    m.position = position;
    m.begin = audioBegin;
    send(m);
}

void EngineLiveSpeech::setFinalText(quint64 epoch, const QString& text)
{
    if (!m_running || m_captionRepo.isEmpty()) return;
    Message m;
    m.type = Type::CaptionFinal;
    m.epoch = epoch;
    m.text = text;
    send(m);
}

// ---- 这句说完没有 ----

void EngineLiveSpeech::loadScorer(const QString& modelDir)
{
    m_scorerDir = modelDir;
    loadScorerWhenReady();
}

// 等断句和字幕模型都装好再装它：同时加载时出了事，分不清是谁的
void EngineLiveSpeech::loadScorerWhenReady()
{
    if (!m_running || m_scorerDir.isEmpty() || m_scorer != Scorer::None || m_detector != Detector::Ready
        || (!m_captionRepo.isEmpty() && !m_captionReady))
        return;
    m_scorer = Scorer::Loading;
    Message m;
    m.type = Type::ScorerLoad;
    m.modelPath = m_scorerDir;
    send(m);
}

float EngineLiveSpeech::completeProbability(const QString& text)
{
    if (!m_running || m_scorer != Scorer::Ready || m_scoring || m_scoreAsked || m_waiting || m_deferredGone)
        return -1.f;
    m_scoring = true;
    m_scoreAsked = ++m_nextId;
    m_score = -1.f;
    Message m;
    m.type = Type::Score;
    m.id = m_scoreAsked;
    m.text = text;
    send(m);
    const qint64 deadline = nowMs() + kScoreWaitMs;
    while (m_scoreAsked && !m_deferredGone) {
        const qint64 left = deadline - nowMs();
        if (left <= 0) {
            LOG_WARN("Live engine did not score the sentence in time");
            break;
        }
        waitEngine(int(left));
    }
    m_scoring = false;
    if (!m_deferred.isEmpty() || m_deferredGone)
        QMetaObject::invokeMethod(this, [this]() { flushDeferred(); }, Qt::QueuedConnection);
    return m_score;
}

void EngineLiveSpeech::flushDeferred()
{
    if (m_scoring) return;
    // 处理途中可能停掉引擎，那之后剩下的都不算数（stop / start 会清空）
    while (!m_deferred.isEmpty()) handle(m_deferred.takeFirst());
    if (const std::optional<QString> reason = std::exchange(m_deferredGone, std::nullopt)) onEngineGone(*reason);
}

void EngineLiveSpeech::dropScorer()
{
    LOG_ERROR(QString("Sentence completion model stopped the engine, not used any more: %1").arg(m_scorerDir));
    m_scorerDir.clear();
}

// ---- 引擎的消息 ----

void EngineLiveSpeech::onMessage(const Message& m)
{
    if (m.type == Type::Scored) {
        if (m.id != m_scoreAsked) return;
        m_scoreAsked = 0;
        m_score = m.score;
        return;
    }
    if (m_scoring) {
        m_deferred.append(m);
        return;
    }
    flushDeferred();
    if (m_running) handle(m);
}

void EngineLiveSpeech::handle(const Message& m)
{
    switch (m.type) {
    case Type::DetectorDone:
        m_detector = m.ok ? Detector::Ready : Detector::Failed;
        m_segmentStallSec = 0;
        m_detectorProven = m.ok;
        if (m.ok) {
            loadScorerWhenReady();
            return;
        }
        LOG_ERROR(QString("Live engine could not load the VAD model: %1").arg(m_vadPath()));
        if (m_admitted) {
            enterFallback(QStringLiteral("自动断句不可用"),
                          QStringLiteral("VAD 模型加载失败，这次录音改为按固定长度切句，文字不会丢"));
        } else if (m_starting) {   // 提前准备、不断句的录音都不打扰，开始录音时会再试
            emit errorOccurred(QStringLiteral("录音启动失败"), QStringLiteral("VAD 模型加载失败，请重新安装软件；仍然不行请查看日志"));
        }
        return;
    case Type::Speaking:
        m_speaking = m.ok;
        if (m.ok) {
            m_speechSeen = true;
            m_spokeTo = std::max(m_spokeTo, m_heardTo);
        }
        if (m_segmentedTo >= m_replayEnd) reportSpeaking(m.ok);
        return;
    case Type::Segmented:
        m_segmentStallSec = 0;
        m_segmentedTo = std::max(m_segmentedTo, m.position);
        m_heardTo = std::max(m_heardTo, m.position);
        if (m_segmentedTo >= m_replayEnd) reportSpeaking(m_speaking);
        if (m_speaking) {
            m_spokeTo = m_segmentedTo;
        } else if (m_segment) {
            trimBuffer(m_segmentedTo - samples(kQuietKeepMs));
            if (m_bufferBegin >= m_spokeTo) m_speechSeen = false;   // 有过一声响、没成句，早就过去了
        }
        return;
    case Type::Sentence:
        if (m.id != 0) {
            if (m.id == m_waiting) m_rest.append({ m.audio, m.position });
            return;
        }
        if (!m_inUse) return;
        trimBuffer(m.position);
        m_speechSeen = m_speaking;
        emit sentenceReady(m.audio, m.position);
        return;
    case Type::FinishDone:
        if (m.id == m_waiting) m_waiting = 0;
        return;
    case Type::Heard:
        if (m.id != m_waiting) return;
        m_heard = m.ok;
        m_waiting = 0;
        return;
    case Type::Captioned:
        m_captionStallSec = 0;
        m_captionedTo = std::max(m_captionedTo, m.position);
        return;
    case Type::CaptionDone:
        if (m.repoId != m_captionRepo) return;
        m_captionReady = m.ok;
        m_captionStallSec = 0;
        if (!m.ok) {
            m_captionRepo.clear();
            if (!m_inUse) m_idleTimer->start();
        }
        loadScorerWhenReady();
        emit captionsReady(m.repoId, m.ok);
        return;
    case Type::ScorerDone:
        m_scorer = m.ok ? Scorer::Ready : Scorer::None;
        if (!m.ok) m_scorerDir.clear();   // 原因引擎已写进日志
        return;
    case Type::Partial:
        emit partialText(m.epoch, m.text);
        return;
    default:
        return;
    }
}

// ---- 出故障 ----

void EngineLiveSpeech::onEngineGone(const QString& reason)
{
    if (!m_running) return;
    if (m_scoring) {
        m_deferredGone = reason;
        return;
    }
    flushDeferred();   // 没之前发出的消息先处理
    if (!m_running) return;
    m_running = false;
    m_watchdog->stop();
    m_detector = Detector::None;
    m_captionReady = false;
    const bool blameScorer = m_scorer == Scorer::Loading || std::exchange(m_scoreAsked, 0) != 0;
    m_scorer = Scorer::None;
    const bool answering = std::exchange(m_waiting, 0) != 0;
    LOG_ERROR(QString("Live engine stopped (%1), %2 s of recording pending").arg(reason)
                  .arg(double(m_buffer.size() / 2) / m_config.audio.sampleRate, 0, 'f', 1));

    const qint64 now = nowMs();
    // 出事的是这个模型，它不是必需的：不再用它，也不算在断句和字幕头上
    if (blameScorer) dropScorer();
    else m_crashTimes.append(now);
    m_crashTimes.removeIf([now](qint64 t) { return now - t >= kCrashWindowMs; });

    // 正在停止录音：不重启，由等着的那一方把手里的录音整段交出
    if (answering) return;

    if (m_crashTimes.size() >= kMaxCrashes) {
        dropCaptions();
        enterFallback(QStringLiteral("自动断句已暂停"),
                      QStringLiteral("断句引擎（VAD 模型）连续出错，这次录音改为按固定长度切句，文字不会丢。重新开始录音会再试一次"));
        return;
    }
    if (!blameScorer && m_crashTimes.size() == kMaxCrashes - 1) {
        // 字幕模型最大、也不是必需的，先怀疑它
        if (!m_captionRepo.isEmpty()) {
            dropCaptions();
        } else if (m_inUse && m_segment && !m_buffer.isEmpty()) {
            // 同一段录音两次弄崩：不再断它，整段交去识别
            const QList<Sentence> rest = takeRest();
            trimBuffer(rest.isEmpty() ? m_heardTo : bufferEnd());   // 听过、没人说话的部分不必再送
            m_speechSeen = false;
            for (const Sentence& s : rest) emit sentenceReady(s.pcm, s.end);
        }
    }
    if (m_running) return;
    if (m_inUse || !m_captionRepo.isEmpty()) start();
}

void EngineLiveSpeech::onEngineUnusable(const QString& reason)
{
    if (!m_running) return;
    LOG_ERROR(QString("Live engine cannot be used: %1 (%2)").arg(reason, m_engine->program()));
    stop();
    dropCaptions();
    enterFallback(QStringLiteral("自动断句无法启动"),
                  QStringLiteral("引擎程序打不开，录音改为按固定长度切句。请重启软件；仍然不行请重新安装"));
}

void EngineLiveSpeech::dropCaptions()
{
    if (m_captionRepo.isEmpty()) return;
    m_badCaptionRepo = std::exchange(m_captionRepo, QString());
    m_badCaptionAt = nowMs();
    LOG_ERROR(QString("Live captions disabled for a while: %1").arg(m_badCaptionRepo));
    emit captionsReady(m_badCaptionRepo, false);
}

void EngineLiveSpeech::enterFallback(const QString& title, const QString& cause)
{
    stop();
    m_crashTimes.clear();
    if (!m_inUse) return;   // 没在录音：什么都没耽误，下次录音再试
    m_fallback = true;
    if (!m_segment && !m_buffer.isEmpty()) {
        m_buffer.clear();   // 不断句的录音不受影响，只是没有字幕
        return;
    }
    emit errorOccurred(title, cause);
    if (m_buffer.isEmpty()) return;
    reportSpeaking(true);
    cutByLength();
}

void EngineLiveSpeech::cutByLength()
{
    const qint64 limit = samples(m_config.audio.maxSegmentMs);
    while (m_buffer.size() / 2 >= limit) {
        const auto* raw = reinterpret_cast<const int16_t*>(m_buffer.constData());
        std::vector<float> window(static_cast<size_t>(limit));
        std::transform(raw, raw + limit, window.begin(), [](int16_t v) { return v / 32768.0f; });
        const qint64 search = PauseCut::searchSamples(limit, m_config.audio.sampleRate);
        const auto cut = qint64(PauseCut::quietestPoint(window.data(), window.size(), size_t(limit - search),
                                                        m_config.audio.sampleRate));
        const QByteArray piece = m_buffer.left(qsizetype(cut) * 2);
        trimBuffer(m_bufferBegin + cut);
        emit sentenceReady(piece, m_bufferBegin);
    }
}

// 送去的录音迟迟没有进展就当作卡住。按秒表的跳数算，电脑睡眠的时间不计入
void EngineLiveSpeech::tick()
{
    if (!m_running) return;
    const bool loadingDetector = m_detector == Detector::Pending;
    const bool segmenting = m_detector == Detector::Ready && m_segment && m_inUse && m_segmentedTo < bufferEnd();
    const bool loadingCaptions = !m_captionRepo.isEmpty() && !m_captionReady;
    const bool captioning = m_captionReady && m_inUse && m_captionedTo < bufferEnd();
    m_segmentStallSec = loadingDetector || segmenting ? m_segmentStallSec + 1 : 0;
    m_captionStallSec = loadingCaptions || captioning ? m_captionStallSec + 1 : 0;

    const char* stuck = nullptr;
    if (m_segmentStallSec >= (loadingDetector ? kDetectorLimitSec : kSegmentLimitSec)) stuck = "segmentation";
    else if (m_captionStallSec >= (loadingCaptions ? kCaptionLoadLimitSec : kCaptionLimitSec)) stuck = "captions";
    if (!stuck) return;
    // 模型加载卡住：再试也一样，而且隔得太久凑不够次数，直接停用
    if (loadingCaptions && m_captionStallSec >= kCaptionLoadLimitSec) dropCaptions();
    killEngine();
    onEngineGone(QString("no progress in %1").arg(QLatin1String(stuck)));
}
