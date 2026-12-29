#pragma once
#include <QObject>
#include <QString>

#include "config/AppConfig.h"

class AudioRecorderService;
class LiveCaptionModel;
class LiveCaptionPipeline;
class QNetworkAccessManager;
class LocalRecognizer;
class TextPolishService;
class TranscriptionService;
class TranslationService;
class WorkflowManager;

// @brief
// "听对方"通道：独立的录音、识别模型和转录服务，与听写通道并行运行。
// 方向与听写相反（对方语言 → 我的语言），结果只给界面，从不输入前台窗口。
class ListenChannel : public QObject {
    Q_OBJECT
public:
    ListenChannel(QNetworkAccessManager* networkManager, TextPolishService* polish,
                  TranslationService* translation, QObject* parent = nullptr);
    bool start(const AppConfig& base, const QString& device);
    void stop();
    bool isActive() const;
    // 对方说话的实时字幕（流式模型装着时才有内容），供界面显示
    LiveCaptionModel* captionModel() const;
    // 删除模型前：查这条通道占着哪个流式模型，并让它放掉文件（通道继续听，断句只靠 VAD）
    QString streamingRepoId() const;
    void releaseStreamingModel();
    // 标点模型刚下载好：这条通道的识别模型装着的话补加载标点，识别模型本身不动
    void loadPunctuation();

signals:
    void pending(quint64 seq, const QString& sourceText);
    void translated(quint64 seq, const QString& sourceText, const QString& finalText);
    void resultReady(const QString& text);
    void activeChanged(bool active);
    void errorOccurred(const QString& title, const QString& cause);
    // “仅收听”时只有这条通道在录音，麦克风被拒要从这里报出去
    void microphoneDenied();

private:
    static AppConfig makeConfig(const AppConfig& base, const QString& device);

    AppConfig m_config;
    LocalRecognizer* m_sherpa = nullptr;
    AudioRecorderService* m_recorder = nullptr;
    TranscriptionService* m_transcription = nullptr;
    WorkflowManager* m_workflow = nullptr;
    LiveCaptionPipeline* m_caption = nullptr;
};
