#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

#include "config/AppConfig.h"
#include "services/interfaces/file_audio.h"
#include "ui/format/SubtitleFormat.h"

class QAudioDecoder;
class QNetworkAccessManager;
class TranscriptionService;
class LocalRecognizer;
class YtDlpManager;
class SeparationModelManager;

// @brief 协调文件下载、解码、分段转录和翻译。
class FileTranscriptionPipeline : public QObject {
    Q_OBJECT
public:
    enum class State {
        Idle,
        Decoding,
        DownloadingModel,   // done = 下载百分比，total = 100
        Separating,         // done / total = 已处理块数 / 总块数
        Segmenting,
        Transcribing,
        Completed,
        Failed,
        NoSpeech,
        Cancelled
    };

    enum class Outcome {
        Done,
        Failed,
        NoSpeech,
        Cancelled
    };

    struct Job {
        int row = -1;
        quint64 runToken = 0;
        QString path;
        AppConfig config;
        bool separateVocals = false;
        bool keepModel = false;   // 沿用前面的文件用过的模型，不再加载，见 FileRunModel
    };

    explicit FileTranscriptionPipeline(QNetworkAccessManager* networkManager,
                                       TranscriptionService* transcription,
                                       LocalRecognizer* sherpa,
                                       FileAudio* audio,
                                       QObject* parent = nullptr);
    ~FileTranscriptionPipeline() override;

    static bool isDownloadSupported();
    quint64 enqueueDownload(const QString& url);
    void cancelDownload(quint64 id);
    void cancelDownloads();
    void releaseDownload(quint64 id);

    // 能不能分离人声，取决于有没有带 FFmpeg
    bool canSeparate() const;
    bool start(const Job& job);
    void cancel();

signals:
    void downloadToolStatus(const QString& text);
    void downloadProgress(quint64 id, int percent);
    void downloadTitle(quint64 id, const QString& title);
    void downloadFinished(quint64 id, bool ok, const QString& path,
                          const QString& title, const QString& error);

    void stateChanged(int row, FileTranscriptionPipeline::State state, int done, int total);
    void segmentReady(int row, const SubtitleCue& cue, const QString& text);
    void translationReady(quint64 runToken, int cue, const QString& language, const QString& text);
    void translationFailed(quint64 runToken, const QString& cause);
    // 人声分离完成：path 是临时 WAV，所有权交给界面（用完需删除）
    void vocalsReady(int row, const QString& path);
    void fileFinished(int row, FileTranscriptionPipeline::Outcome outcome, const QString& error);

private:
    // pcm 不为空：已经用 Qt 解好码
    void prepareAudio(const QByteArray& pcm = {});
    void startQtDecode();
    void readQtDecodeBuffer();
    void finishQtDecode();
    void onAudioProgress(FileAudio::Stage stage, int done, int total);
    void onAudioReady(const QList<FileAudio::Segment>& segments, const QString& error);
    void transcribeNext();
    void onSegmentFinished(bool ok, const QString& rawText,
                           const QString& finalText, const QString& error);
    void addCue(const QString& text, bool translate);
    void requestTranslation(int cue, const QString& text);
    void finish(Outcome outcome, const QString& error = {});
    void setState(State state, int done = 0, int total = 0);

    TranscriptionService* m_transcription = nullptr;
    LocalRecognizer* m_sherpa = nullptr;
    FileAudio* m_audio = nullptr;
    YtDlpManager* m_downloader = nullptr;
    SeparationModelManager* m_separationModel = nullptr;
    QString m_vocalsPath;       // 本次分离输出
    bool m_vocalsReady = false;
    bool m_preparing = false;   // m_audio 正在做这个文件
    QAudioDecoder* m_decoder = nullptr;
    Job m_job;
    QByteArray m_pcm;
    QList<FileAudio::Segment> m_segments;
    int m_nextSegment = 0;
    int m_cueCount = 0;
    int m_skippedCount = 0;     // 两次弄崩识别引擎、跳过的段
    bool m_active = false;
    bool m_cancelled = false;
    bool m_waitingSegment = false;
};

Q_DECLARE_METATYPE(FileTranscriptionPipeline::State)
Q_DECLARE_METATYPE(FileTranscriptionPipeline::Outcome)
