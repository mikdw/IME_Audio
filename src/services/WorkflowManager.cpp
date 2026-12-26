#include "WorkflowManager.h"
#include "utils/Logger.h"
#include "InputInjector.h"
#include "utils/PlatformPermissions.h"
#include <QMetaObject>
#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include "utils/AppPaths.h"
#include <algorithm>
#include <utility>

// 流程：加载模型 → 录音 → 转录（非 continue 模式是停止后转录，转完关窗；continue 模式转完继续录音，无声则自动停止）→ 打印

namespace {

// 排查识别效果用：设置环境变量 IMEAUDIO_DUMP_UTTERANCES=1 后，每句送去识别的音频都存成 WAV，
// 可以直接听 VAD 切出来的句子是否完整（句首被吃、切在词中间等）。默认关闭，不影响正常使用
bool dumpUtterancesEnabled() {
    static const bool enabled = qEnvironmentVariableIntValue("IMEAUDIO_DUMP_UTTERANCES") != 0;
    return enabled;
}

void dumpUtterance(quint64 id, const QByteArray& pcm, int sampleRate, int channels, int bitsPerSample) {
    const QString dir = QDir(AppPaths::dataDir()).absoluteFilePath("debug_utterances");
    QDir().mkpath(dir);
    const QString path = QDir(dir).absoluteFilePath(
        QString("%1_%2.wav").arg(QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss_zzz")).arg(id));
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        LOG_WARN(QString("Dump utterance failed: %1").arg(path));
        return;
    }
    QDataStream out(&file);
    out.setByteOrder(QDataStream::LittleEndian);
    const quint32 dataSize = static_cast<quint32>(pcm.size());
    file.write("RIFF");
    out << quint32(36 + dataSize);
    file.write("WAVEfmt ");
    out << quint32(16) << quint16(1) << quint16(channels) << quint32(sampleRate)
        << quint32(sampleRate * channels * bitsPerSample / 8) << quint16(channels * bitsPerSample / 8)
        << quint16(bitsPerSample);
    file.write("data");
    out << dataSize;
    file.write(pcm);
    LOG_DEBUG(QString("Utterance #%1 dumped: %2 (%3 s)").arg(id).arg(path)
                  .arg(double(pcm.size()) / (sampleRate * channels * bitsPerSample / 8), 0, 'f', 2));
}

}

WorkflowManager::WorkflowManager(const AppConfig &config, QObject *parent) : QObject(parent), m_config(config) {
    m_clock.start();
    m_holdTimer.setSingleShot(true);
    connect(&m_holdTimer, &QTimer::timeout, this, [this]() {
        LOG_DEBUG("Held utterance released: no speech within the merge gap");
        releaseHeld();
    });
}

void WorkflowManager::initialize(IRecorder *recorder,
                                ITranscription *transcription,
                                ISherpaModel* sherpManager)
{
    m_recorder = recorder;
    m_transcription = transcription;
    m_sherpaManager = sherpManager;

    connect(m_sherpaManager, &ISherpaModel::modelLoadFinished, this, &WorkflowManager::onModelLoadFinished);
    connect(m_recorder, &IRecorder::errorOccurred, this, &WorkflowManager::onRecorderError);
    connect(m_recorder, &IRecorder::microphoneDenied, this, &WorkflowManager::microphoneDenied);
    connect(m_recorder, &IRecorder::utteranceReady, this, &WorkflowManager::onUtteranceReady);
    connect(m_transcription, &ITranscription::transcriptionFinished, this, &WorkflowManager::onUtteranceTranscribed);
    connect(m_transcription, &ITranscription::transcriptionPending, this,
            [this](quint64 seq, const QString& source, const QString& language) {
        if (const quint64 id = m_sequenceIds.value(seq)) emit utteranceRecognized(id, source);
        emit utterancePending(seq, source, language);
        settleSequence(seq);
    });
    connect(m_transcription, &ITranscription::transcriptionTranslated, this,
            [this](quint64 seq, const QString& source, const QString& finalText, const QString& language) {
                emit utteranceTranslated(seq, source, finalText, language);
                settleSequence(seq);
            });
    // VAD 要静音满「断句静音时长」才报说话结束，实际停顿要把这段加回去
    connect(m_recorder, &IRecorder::voiceStarted, this, [this]() {
        m_gapBeforeSpeechMs = m_lastVoiceStopMs < 0
            ? -1 : int(m_clock.elapsed() - m_lastVoiceStopMs) + m_config.effectiveSilenceTimeoutMs();
        m_speechStarted = true;
        m_holdTimer.stop();
    });
    connect(m_recorder, &IRecorder::voiceStopped, this, [this]() {
        m_lastVoiceStopMs = m_clock.elapsed();
        // 开口后又被当成噪声丢掉时不会有下一段，从这里重新计时
        if (m_held) m_holdTimer.start(std::max(0, kMergeMaxGapMs - m_config.effectiveSilenceTimeoutMs()));
    });
}

void WorkflowManager::start() { startRecording(); }
void WorkflowManager::stop() { stopRecording(); }

// 停止时录音层会同步交出最后一段音频，置标志让 onUtteranceReady 丢掉它
void WorkflowManager::cancel()
{
    m_discarding = true;
    stopRecording();
    m_discarding = false;
}

void WorkflowManager::applyRecorderConfig()
{
    if (m_recorder) m_recorder->updateConfig();
}

void WorkflowManager::preloadModel(const AppConfig& cfg)
{
    if (m_preloadHeld) {
        LOG_INFO("Model preload postponed until the file transcription ends");
        m_preloadWaiting = true;
        return;
    }
    if (m_sherpaManager) m_sherpaManager->loadModelAsync(cfg, false);
}

void WorkflowManager::setPreloadHeld(bool held)
{
    m_preloadHeld = held;
    if (held || !std::exchange(m_preloadWaiting, false)) return;
    // 期间可能已改用云端识别，那就用不上本地模型了
    if (!m_sherpaManager || m_config.backend != AsrBackendKind::Sherpa) return;
    // reloadModel 比较设置：同一个模型只换了语言也会重新加载。但显卡版刚装好时设置没有变，它看不出来，
    // 所以它认为不用动时再走一遍普通预加载，由那边按实际该用的仓库判断
    if (!m_sherpaManager->reloadModel(m_config)) preloadModel(m_config);
}

void WorkflowManager::togglePause()
{
    if (!m_recorder) return;
    if (m_recorder->isPaused()) m_recorder->resume();
    else m_recorder->pause();
}

WorkflowState WorkflowManager::state() const
{
    return m_currentState;
}

void WorkflowManager::startRecording() {
    if (m_currentState != WorkflowState::Idle) return;
    LOG_DEBUG("Start Recording");
    m_stopRequested = false;
    m_accessibilityReported = false;
    m_joiner.reset();
    m_utteranceGaps.clear();
    m_utteranceAudio.clear();
    m_sequenceIds.clear();
    m_settledEarly.clear();
    m_held.reset();
    m_holdTimer.stop();
    m_lastVoiceStopMs = -1;
    m_gapBeforeSpeechMs = -1;
    m_speechStarted = false;
    transitionTo(WorkflowState::Loading, WorkflowEvent::StartRequested);
    m_sherpaManager->pauseIdleTimer();

    if (!m_recorder->startListening()) {
        abortRecording(WorkflowEvent::ErrorOccurred);
        return;
    }

    if (m_config.backend == AsrBackendKind::Sherpa) {
        bool initiated = m_sherpaManager->reloadModel(m_config);
        if (!initiated) {
            proceedToRecording();
        }
    } else {
        proceedToRecording();
    }
}

void WorkflowManager::proceedToRecording() {
    if (m_currentState != WorkflowState::Loading) return; 
    if (m_config.backend == AsrBackendKind::Sherpa && !m_sherpaManager->isModelLoaded()) {
        LOG_ERROR("Model load failed");
        abortRecording(WorkflowEvent::ModelLoadFailed);
        return;
    }
    transitionTo(WorkflowState::Recording, WorkflowEvent::ModelLoaded);
}

void WorkflowManager::abortRecording(WorkflowEvent evt) {
    transitionTo(WorkflowState::Error, evt);
    m_recorder->stopListening();
    m_sherpaManager->resumeIdleTimer();
    m_pending = 0;
    m_utteranceIds.clear();
    m_utteranceGaps.clear();
    m_utteranceAudio.clear();
    m_sequenceIds.clear();
    m_settledEarly.clear();
    releaseHeld();
    transitionTo(WorkflowState::Idle, WorkflowEvent::ErrorHandled);
}

void WorkflowManager::onModelLoadFinished(bool ok) {
    if (ok) LOG_INFO("Model load completed");
    else LOG_ERROR("Model load failed");
    if (m_currentState != WorkflowState::Loading) return;
    // 预加载没完又换了模型：先完成的是上一次的，这时中止会让录音无声无息地停掉
    if (m_sherpaManager->loadPending()) return;
    // 界面卡过一阵时，两次的结果会一起到，先处理的 ok 是上一次的，所以看现在到底有没有装好
    if (m_sherpaManager->isModelLoaded()) proceedToRecording();
    else abortRecording(WorkflowEvent::ModelLoadFailed);
}

void WorkflowManager::onRecorderError(const QString& title, const QString& cause) {
    LOG_ERROR("Recorder error, see the entries above");
    emit errorOccurred(title, cause);
}

void WorkflowManager::stopRecording() {
    if (m_currentState != WorkflowState::Recording &&
        m_currentState != WorkflowState::Transcribing &&
        m_currentState != WorkflowState::Processing &&
        m_currentState != WorkflowState::Loading) return;
    LOG_DEBUG("Stop Recording");

    m_stopRequested = true;
    transitionTo(WorkflowState::Stopping, WorkflowEvent::StopRequested);
    m_recorder->stopListening();
    m_sherpaManager->resumeIdleTimer();

    if (m_pending == 0) {
        // 最后一段已同步交出并与扣着的段合并时 m_pending 不为 0，走转录完成那边
        releaseHeld();
        if (!m_discarding) finishJoin();
        transitionTo(WorkflowState::Idle, WorkflowEvent::AllTranscribed);
    }
}

void WorkflowManager::onUtteranceReady(const QByteArray& pcmData, int sampleRate) {
    if (m_currentState == WorkflowState::Idle || m_currentState == WorkflowState::Error) {
        LOG_WARN(QString("Utterance dropped, not recording (%1 bytes)").arg(pcmData.size()));
        return;
    }
    if (m_discarding) {
        LOG_DEBUG(QString("Utterance discarded by cancel (%1 bytes)").arg(pcmData.size()));
        return;
    }
    LOG_DEBUG(QString("Utterance captured, size: %1 bytes").arg(pcmData.size()));

    int gapMs = m_speechStarted ? m_gapBeforeSpeechMs : 0;
    m_speechStarted = false;
    Audio audio { pcmData, sampleRate, false };
    if (m_held) {
        m_holdTimer.stop();
        const qint64 bytesPerSec = qint64(sampleRate) * m_config.audio.channels * m_config.audio.bitsPerSample / 8;
        const qint64 totalMs = bytesPerSec > 0 ? (m_held->audio.pcm.size() + pcmData.size()) * 1000 / bytesPerSec : 0;
        if (gapMs <= kMergeMaxGapMs && totalMs <= kMergeMaxMs && m_held->audio.sampleRate == sampleRate) {
            LOG_INFO(QString("Merging held utterance with the next one (gap %1 ms, %2 ms total)").arg(gapMs).arg(totalMs));
            audio = { m_held->audio.pcm + pcmData, sampleRate, true, m_held->text, m_held->id };
            gapMs = m_held->gapMs;
            m_held.reset();
        } else {
            releaseHeld();
        }
    }

    m_pending++;
    const quint64 id = ++m_nextUtteranceId;
    m_utteranceIds.enqueue(id);
    m_utteranceGaps.enqueue(gapMs);
    m_utteranceAudio.enqueue(audio);
    emit utteranceAccepted(id, audio.merged);
    if (dumpUtterancesEnabled()) dumpUtterance(id, audio.pcm, sampleRate, m_config.audio.channels, m_config.audio.bitsPerSample);
    transitionTo(WorkflowState::Transcribing, WorkflowEvent::UtteranceCaptured);
    // 要在 transcribe 之前取号：它可能在调用里就发出信号
    if (const auto seq = m_transcription->nextSequence()) m_sequenceIds.insert(*seq, id);
    m_transcription->transcribe(audio.pcm, sampleRate, m_config.audio.channels, m_config.audio.bitsPerSample);
}

void WorkflowManager::onUtteranceTranscribed(bool success, const QString& rawText, const QString& finalText, const QString& errorMsg) {
    if (m_pending > 0) m_pending--;
    const quint64 id = m_utteranceIds.isEmpty() ? 0 : m_utteranceIds.dequeue();
    const int gapMs = m_utteranceGaps.isEmpty() ? 0 : m_utteranceGaps.dequeue();
    const Audio audio = m_utteranceAudio.isEmpty() ? Audio{} : m_utteranceAudio.dequeue();
    // 已经结算过的这一句，下面不再结算
    const quint64 row = m_settledEarly.remove(id) ? 0 : id;
    emit utteranceRecognized(id, success ? rawText : QString());
    emit utteranceFinished(success ? finalText : QString(), id);
    if (dumpUtterancesEnabled())
        LOG_DEBUG(QString("Utterance #%1 raw=\"%2\" final=\"%3\"").arg(id).arg(rawText, finalText));

    if (success) {
        if (!finalText.isEmpty()) {
            LOG_DEBUG(QString("Transcription success (%1 chars)").arg(finalText.size()));
            if (!tryHold(rawText, finalText, audio, gapMs, row)) {
                deliver(finalText, gapMs);
                settle(audio.heldId);
                settle(row);
            }
            transitionTo(WorkflowState::Processing, WorkflowEvent::UtteranceTranscribed);
        }
        else {
            LOG_WARN(QString("Transcription returned empty text (raw %1 chars)").arg(rawText.size()));
            if (!audio.heldText.isEmpty()) deliver(audio.heldText, gapMs);
            settle(audio.heldId);
            settle(row);
        }
    }
    else {
        if (!audio.heldText.isEmpty()) deliver(audio.heldText, gapMs);
        settle(audio.heldId);
        settle(row);
        emit errorOccurred(tr("语音识别失败"), errorMsg);
        LOG_WARN("Transcription failed, see the entries above");
        transitionTo(WorkflowState::Processing, WorkflowEvent::UtteranceTranscribed);
    }

    if (m_pending == 0) {
        if (m_stopRequested) finishJoin();
        auto state = m_currentState == WorkflowState::Stopping ? WorkflowState::Recording : WorkflowState::Idle;
        transitionTo(state, WorkflowEvent::AllTranscribed);
    }else if (m_currentState != WorkflowState::Stopping) {
        transitionTo(WorkflowState::Processing, WorkflowEvent::UtteranceTranscribed);
    }
}

// 只有输出端接句；历史、实时转录页仍按句显示
void WorkflowManager::deliver(const QString& finalText, int gapMs) {
    injectJoined(finalText, gapMs);
    emit transcriptionResultReady(finalText);
}

void WorkflowManager::settle(quint64 id) {
    if (id != 0) emit utteranceSettled(id);
}

void WorkflowManager::settleSequence(quint64 seq) {
    const quint64 id = m_sequenceIds.take(seq);
    if (id == 0) return;
    m_settledEarly.insert(id);
    settle(id);
}

bool WorkflowManager::tryHold(const QString& rawText, const QString& finalText, const Audio& audio, int gapMs, quint64 id) {
    // 后面已有段在识别时不扣：合并要拿下一段的音频，而它已经单独送出去了。
    // 翻译开着也不扣：译文在识别服务里已经发出（界面、朗读），合并会重复
    if (!m_completionScorer || audio.merged || audio.pcm.isEmpty()
        || m_pending > 0 || m_stopRequested || m_config.polish.translateEnabled
        || m_config.autoLanguageActive())   // 自动模式逐句判语言、逐句翻译，合并同样会重复
        return false;
    const float p = m_completionScorer(rawText.isEmpty() ? finalText : rawText);
    if (p < 0.f || p >= kHoldBelow) return false;
    LOG_INFO(QString("Utterance held as incomplete (p=%1)").arg(p, 0, 'f', 3));
    m_held = Held{ finalText, audio, gapMs, id };
    if (!m_speechStarted) {
        // 停顿按 VAD 报告的说话结束算，它已经比真实停顿晚了「断句静音时长」
        const qint64 sinceStop = m_lastVoiceStopMs < 0 ? 0 : m_clock.elapsed() - m_lastVoiceStopMs;
        const qint64 waitMs = kMergeMaxGapMs - m_config.effectiveSilenceTimeoutMs() - sinceStop;
        if (waitMs <= 0) {
            releaseHeld();
            return true;
        }
        m_holdTimer.start(int(waitMs));
    }
    return true;
}

void WorkflowManager::releaseHeld() {
    m_holdTimer.stop();
    if (!m_held) return;
    const Held held = *m_held;
    m_held.reset();
    deliver(held.text, held.gapMs);
    settle(held.id);
}

void WorkflowManager::injectJoined(const QString& text, int gapMs) {
    onInjectText(m_joiner.join(text, gapMs));
}

void WorkflowManager::finishJoin() {
    const QString tail = m_joiner.finish();
    if (!tail.isEmpty()) onInjectText(tail);
}

void WorkflowManager::onInjectText(const QString& text) {
    if (text.isEmpty()) return;
    // 自动模式听的是电脑里播放的对话，结果绝不能打进别的软件，Google 文档也不送；不依赖界面开关
    if (m_config.autoLanguageActive()) return;
    // 过滤器要先于开关：Google 文档输出写的是被绑定的标签页，不是前台窗口，
    // "输入到前台"关掉时它仍应收到结果
    if (m_injectFilter && m_injectFilter(text)) return;
    if (!m_injectEnabled) {
        LOG_DEBUG("Inject skipped: inject to foreground is off");
        return;
    }
    m_injectQueue.enqueue(text);
    processInjectQueue();
}

void WorkflowManager::processInjectQueue() {
    if (m_injecting || m_injectQueue.isEmpty()) return;

    m_injecting = true;
    QString text = m_injectQueue.dequeue();

    const bool ok = m_injector ? m_injector(text) : InputInjector::inject(text, InputInjector::defaultMode());
    if (!ok) {
        LOG_WARN(QString("InputInjector failed (%1 chars)").arg(text.size()));
        if (m_accessibilityProbe() == PlatformPermissions::Status::Denied) {
            // 连续听写时每句都会失败，只报第一次；文字已由注入层留在剪贴板
            if (!m_accessibilityReported) {
                m_accessibilityReported = true;
                emit accessibilityDenied();
            }
        } else {
            emit injectFailed(text);
        }
    }

    m_injecting = false;
    if (!m_injectQueue.isEmpty()) {
        QMetaObject::invokeMethod(this, &WorkflowManager::processInjectQueue, Qt::QueuedConnection);
    }
}

bool WorkflowManager::canTransition(WorkflowState from, WorkflowEvent evt, WorkflowState &out) const {
    using S = WorkflowState; using E = WorkflowEvent;
    out = from;
    switch (evt) {
    case E::StartRequested:      if (from == S::Idle)        { out = S::Loading; return true; } break;
    case E::ModelLoaded:         if (from == S::Loading)     { out = S::Recording; return true; } break;
    case E::ModelLoadFailed:     if (from == S::Loading)     { out = S::Error; return true; } break;
    case E::UtteranceCaptured:   if (from == S::Recording)   { out = S::Transcribing; return true; }
                                 if (from == S::Processing)  { out = S::Transcribing; return true; }
                                 if (from == S::Stopping)    { out = S::Transcribing; return true; }
                                 if (from == S::Transcribing){ out = S::Transcribing; return true; } break;
    case E::UtteranceTranscribed:if (from == S::Transcribing){ out = S::Processing; return true; }
                                 if (from == S::Processing)  { out = S::Processing; return true; } break;
    case E::AllTranscribed:      if (from == S::Stopping)    { out = S::Idle; return true; }   
                                 if (from == S::Idle)        { out = S::Idle; return true; }
                                 if (m_config.effectiveContinuousMode() && !m_stopRequested && (from == S::Recording || from == S::Transcribing || from == S::Processing)) { out = S::Recording; return true;};
                                 if (from == S::Recording || from == S::Transcribing || from == S::Processing) { out = S::Idle; return true; } break;
    case E::StopRequested:       if (from == S::Recording || from == S::Transcribing || from == S::Processing || from == S::Loading) { out = S::Stopping; return true; } break;
    case E::ErrorOccurred:       { out = S::Error; return true; } break;
    case E::ErrorHandled:        if (from == S::Error)       { out = S::Idle; return true; } break;
    }
    return false;
}

void WorkflowManager::transitionTo(WorkflowState newState, WorkflowEvent evt) {
    WorkflowState target = newState;
    if (!canTransition(m_currentState, evt, target)) {
        LOG_WARN(QString("Illegal transition ignored: %1 --%2--> %3")
                     .arg(static_cast<int>(m_currentState))
                     .arg(static_cast<int>(evt))
                     .arg(static_cast<int>(newState)));
        return;
    }
    if (m_currentState == target) return;
    m_currentState = target;
    emit stateChanged(m_currentState);
}
