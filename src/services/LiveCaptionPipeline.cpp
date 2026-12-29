#include "LiveCaptionPipeline.h"

#include <QPointer>

#include "services/RecorderService.h"
#include "services/TranscriptionService.h"
#include "services/WorkflowManager.h"
#include "services/interfaces/live_speech.h"
#include "ui/models/LiveCaptionModel.h"

LiveCaptionPipeline::LiveCaptionPipeline(AudioRecorderService* recorder, WorkflowManager* workflow,
                                         TranscriptionService* transcription, QObject* parent)
    : QObject(parent), m_recorder(recorder), m_model(new LiveCaptionModel(this)), m_live(recorder->liveSpeech())
{
    connect(m_live, &LiveSpeech::partialText, m_model, &LiveCaptionModel::setPartial);
    connect(m_live, &LiveSpeech::captionsReady, this, &LiveCaptionPipeline::modelReady);
    // 切点要在界面线程当场取（下一句交出时就变了），所以不能排队到引擎再取。
    // clear() 也会发 epochChanged，紧接着的 restart 会盖过这次 cut
    connect(m_model, &LiveCaptionModel::epochChanged, this, [this](quint64 epoch) {
        const qint64 position = m_recorder->lastSentenceEnd();
        const qint64 begin = m_recorder->lastSentenceBegin();
        m_live->cutCaptions(epoch, position, begin);
    });
    connect(recorder, &AudioRecorderService::voiceStarted, m_model, [this]() { m_model->setSpeaking(true); });
    connect(recorder, &AudioRecorderService::voiceStopped, m_model, [this]() { m_model->setSpeaking(false); });
    // utteranceAccepted 先于 transcribe 触发，此时这句已是 Pending
    connect(workflow, &WorkflowManager::utteranceAccepted, this, [this](quint64 id, bool merged) {
        m_utterance = id;
        m_model->onUtteranceReady(id);
        m_epochs.insert(id, m_model->epoch() - 1);
        if (merged) m_model->discardStreamText(id);
    });
    connect(workflow, &WorkflowManager::utteranceRecognized, this, [this](quint64 id, const QString& text) {
        const auto it = m_epochs.constFind(id);
        if (it == m_epochs.constEnd() || text.isEmpty()) return;
        m_live->setFinalText(it.value(), text);
    });
    connect(workflow, &WorkflowManager::utteranceFinished, this,
            [this](const QString&, quint64 id) { m_epochs.remove(id); });
    connect(workflow, &WorkflowManager::utteranceFinished, m_model,
            [this](const QString& text, quint64 id) { m_model->onTranscribed(id, text); });
    connect(workflow, &WorkflowManager::utteranceSettled, m_model, &LiveCaptionModel::markRow);
    // 停止后丢掉的噪声、按太短取消的录音都不会有结果，回到空闲时一并撤掉
    connect(workflow, &WorkflowManager::stateChanged, m_model, [this](WorkflowState state) {
        if (state == WorkflowState::Idle) m_model->dropLiveText();
    });
    transcription->setHotwordHintProvider([this]() { return m_model->pendingText(); });
    transcription->setStreamTextProvider([this]() -> std::function<QString()> {
        // 识别结果可能在字幕模型删掉之后才回来（退出时）
        return [model = QPointer<LiveCaptionModel>(m_model), id = m_utterance]() {
            return model ? model->takeStreamText(id) : QString();
        };
    });
}

void LiveCaptionPipeline::load(const QString& repoId, int numThreads)
{
    m_live->loadCaptions(repoId, numThreads);
}

void LiveCaptionPipeline::unload(bool blocking)
{
    m_live->unloadCaptions(blocking);
}

void LiveCaptionPipeline::forgetFailure()
{
    m_live->forgetCaptionFailure();
}

void LiveCaptionPipeline::clear()
{
    m_model->clear();
    m_live->restartCaptions(m_model->epoch());
}

QString LiveCaptionPipeline::loadedRepoId() const
{
    return m_live->captionRepoId();
}
