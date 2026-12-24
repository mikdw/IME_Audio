#pragma once
#include <QHash>
#include <QObject>
#include <QString>

class AudioRecorderService;
class LiveCaptionModel;
class StreamingEngine;
class TranscriptionService;
class WorkflowManager;

// @brief 一条通道的实时字幕：持有流式引擎和字幕内容模型，接上录音、工作流与转录。
// 模型装着就一直识别（断句和空结果兜底都靠它），是否显示由界面决定。
class LiveCaptionPipeline : public QObject {
    Q_OBJECT
public:
    LiveCaptionPipeline(AudioRecorderService* recorder, WorkflowManager* workflow,
                        TranscriptionService* transcription, QObject* parent = nullptr);
    ~LiveCaptionPipeline() override;

    LiveCaptionModel* model() const { return m_model; }
    void load(const QString& repoId, int numThreads);
    // blocking：等引擎放掉模型文件（删除模型前）
    void unload(bool blocking = false);
    void clear();
    QString loadedRepoId() const;

signals:
    void modelReady(const QString& repoId, bool ok);

private:
    AudioRecorderService* m_recorder;
    LiveCaptionModel* m_model;
    StreamingEngine* m_engine;
    quint64 m_utterance = 0;   // 最近一次被工作流收下的句子
    QHash<quint64, quint64> m_epochs;   // 句子 id → 它在流式识别里的 epoch，等正式结果
};
