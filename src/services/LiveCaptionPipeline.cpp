#include "LiveCaptionPipeline.h"

#include <QPointer>
#include <QMetaObject>

#include "audio/SpeechSegmenter.h"
#include "services/RecorderService.h"
#include "services/TranscriptionService.h"
#include "services/WorkflowManager.h"
#include "sherpa/StreamingEngine.h"
#include "ui/models/LiveCaptionModel.h"

LiveCaptionPipeline::LiveCaptionPipeline(AudioRecorderService* recorder, WorkflowManager* workflow,
                                         TranscriptionService* transcription, QObject* parent)
    : QObject(parent), m_recorder(recorder), m_model(new LiveCaptionModel(this)), m_engine(new StreamingEngine())
{
    connect(recorder, &AudioRecorderService::audioChunk, m_engine, &StreamingEngine::acceptAudio);
    // 进度直接送到断句线程，不经界面线程
    connect(m_engine, &StreamingEngine::progressed, recorder->segmenter(), &SpeechSegmenter::onStreamProgress);
    connect(m_engine, &StreamingEngine::partialText, m_model, &LiveCaptionModel::setPartial);
    connect(m_engine, &StreamingEngine::modelReady, this, [this](const QString& repoId, bool ok) {
        m_recorder->setAudioTapEnabled(ok);
        emit modelReady(repoId, ok);
    });
    // 切点要在界面线程当场取（下一句交出时就变了），所以接收者是本对象而不是引擎。
    // clear() 也会发 epochChanged，紧接着的 restart 会盖过这次 cut
    connect(m_model, &LiveCaptionModel::epochChanged, this, [this](quint64 epoch) {
        const qint64 position = m_recorder->lastSentenceEnd();
        QMetaObject::invokeMethod(m_engine, [engine = m_engine, epoch, position]() { engine->cut(epoch, position); },
                                  Qt::QueuedConnection);
    });
    connect(recorder, &AudioRecorderService::voiceStarted, m_model, [this]() { m_model->setSpeaking(true); });
    connect(recorder, &AudioRecorderService::voiceStopped, m_model, [this]() { m_model->setSpeaking(false); });
    // utteranceAccepted 先于 transcribe 触发，此时这句已是 Pending
    connect(workflow, &WorkflowManager::utteranceAccepted, this, [this](quint64 id, bool merged) {
        m_utterance = id;
        m_model->onUtteranceReady(id);
        if (merged) m_model->discardStreamText(id);
    });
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

LiveCaptionPipeline::~LiveCaptionPipeline()
{
    delete m_engine;
}

void LiveCaptionPipeline::load(const QString& repoId, int numThreads)
{
    QMetaObject::invokeMethod(m_engine, [engine = m_engine, repoId, numThreads]() { engine->loadModel(repoId, numThreads); },
                              Qt::QueuedConnection);
}

void LiveCaptionPipeline::unload(bool blocking)
{
    m_recorder->setAudioTapEnabled(false);
    QMetaObject::invokeMethod(m_engine, &StreamingEngine::unloadModel,
                              blocking ? Qt::BlockingQueuedConnection : Qt::QueuedConnection);
}

void LiveCaptionPipeline::clear()
{
    m_model->clear();
    QMetaObject::invokeMethod(m_engine, [engine = m_engine, epoch = m_model->epoch()]() { engine->restart(epoch); },
                              Qt::QueuedConnection);
}

QString LiveCaptionPipeline::loadedRepoId() const
{
    return m_engine->loadedRepoId();
}
