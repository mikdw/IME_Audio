#pragma once
#include <QWidget>
#include <QList>
#include "ui/models/FileTaskModel.h"
#include "config/AppConfig.h"
#include "services/FileRunModel.h"
#include "services/FileStartQueue.h"
#include "services/FileTranscriptionPipeline.h"
#include "services/textpolish/ModelPrecheck.h"

class QNetworkAccessManager;
class AnimatedCheckBox;
class QLabel;
class QListView;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class QTimer;
class TranscriptionService;
class LocalRecognizer;

// @brief
// 文件转录页：上半部分是文件卡片列表，下半部分预览所选文件的转录文本。
// 开启了翻译设置时，每段原文另外翻译，译文显示在预览右侧，可单独复制和导出。
class FileTranscribeWidget : public QWidget {
    Q_OBJECT
public:
    explicit FileTranscribeWidget(QWidget* parent = nullptr);

    void setServices(QNetworkAccessManager* networkManager, TranscriptionService* transcription,
                     LocalRecognizer* sherpa, const AppConfig* config);

    bool isBusy() const { return m_busy; }
    bool holdsLocalModel() const { return m_busy && m_run.holdsModel(); }
    // 与听写共用转录服务：听写期间下载完的任务先排着
    void setDictating(bool dictating);

signals:
    void errorOccurred(const QString& title, const QString& cause = {});
    // 批量转录开始 / 结束；横条据此在悬停提示里注明"转录中"
    void busyChanged(bool busy);
    // 这一批用着本地识别模型：期间不能换掉它。只用云端识别的不受影响
    void localModelInUse(bool inUse);

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void changeEvent(QEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    void setupUi();
    void retranslateUi();

    void chooseFiles();
    void addFiles(const QStringList& paths);
    QList<int> selectedRows() const;

    void addLinksClicked();
    void startDownloads(const QStringList& urls);
    void enqueueDownload(int row);
    void onLinkFinished(quint64 id, bool ok, const QString& path, const QString& title, const QString& error);
    void queueForTranscription(int row);
    QList<int> runnableRows(const QList<int>& candidates, bool includeDone = false);
    void updateAnimTimer();
    static QString exportBaseName(const FileTask& task);
    void removeSelected();
    // 分离出的人声是临时大文件，任务被清掉或重跑时立刻删除
    void discardVocals(int row);
    void clearAll();
    void clearCache();
    void showContextMenu(const QPoint& pos);
    void updatePreview();
    void updateTranslationPreview(const FileTask* task, bool sameFile);
    void updateButtons();
    void setBusy(bool busy);

    void transcribeClicked();
    // 用户点开始或重新转录
    void runCandidates(const QList<int>& candidates, bool includeDone = false);
    // 本地识别选的模型没下载好：提示用户并返回 true
    bool blockedByMissingModel();
    void startRun(const QList<int>& rows);
    // 把排着的任务开始转：先核对翻译模型，核对完接着 beginRun；正在核对或听写时不动
    void startQueued();
    void onTranslationModelChecked(ModelCheck check, const QString& model);
    void beginRun(const QList<int>& candidates);
    void startNextFile();
    void collectAppendedRows();
    void cancel();
    void finishFile(FileTask::State state, const QString& error = {});
    void finishAll();

    void onPipelineStateChanged(int row, FileTranscriptionPipeline::State state, int done, int total);
    void onPipelineSegmentReady(int row, const SubtitleCue& cue, const QString& text);
    void onPipelineTranslationReady(quint64 runToken, int cue, const QString& language, const QString& text);
    void onTranslationFailed(quint64 runToken, const QString& cause);
    void onPipelineFileFinished(int row, FileTranscriptionPipeline::Outcome outcome, const QString& error);

    void exportResults();
    void copyPreview();
    void copyTranslation();
    QString plainOutput(const FileTask& task, bool translation) const;
    static bool writeTextFile(const QString& path, const QString& text);
    static QString uniqueExportBase(const QString& dir, const QString& base, const QStringList& exts);

    TranscriptionService* m_transcription = nullptr;
    LocalRecognizer* m_sherpa = nullptr;
    const AppConfig* m_config = nullptr;
    FileTranscriptionPipeline* m_pipeline = nullptr;

    FileTaskModel* m_model = nullptr;
    QStackedWidget* m_listStack = nullptr;
    QListView* m_list = nullptr;
    QLabel* m_hintLabel = nullptr;
    QLabel* m_previewTitle = nullptr;
    QPlainTextEdit* m_preview = nullptr;
    QPlainTextEdit* m_translationPreview = nullptr;
    QString m_previewPath;   // 预览当前显示的文件，用来区分"同一文件内容更新"和"换了文件"
    QLabel* m_statusLabel = nullptr;
    QPushButton* m_addBtn = nullptr;
    QPushButton* m_addLinkBtn = nullptr;
    QPushButton* m_clearCacheBtn = nullptr;
    QPushButton* m_transcribeBtn = nullptr;
    QPushButton* m_exportBtn = nullptr;
    AnimatedCheckBox* m_exportTxtCheck = nullptr;
    AnimatedCheckBox* m_exportSrtCheck = nullptr;
    AnimatedCheckBox* m_separateCheck = nullptr;
    AnimatedCheckBox* m_timestampCheck = nullptr;
    AnimatedCheckBox* m_exportTranslationCheck = nullptr;
    QPushButton* m_copyBtn = nullptr;
    QPushButton* m_copyTranslationBtn = nullptr;
    QPushButton* m_openFolderBtn = nullptr;
    QTimer* m_animTimer = nullptr;   // 驱动"解码中"不确定进度条的重绘

    QList<int> m_runRows;
    FileRunModel m_run;        // 这一批用的语言和模型
    int m_runWatermark = 0;    // 批次开始时的行数；之后追加的行在队列清空时并入本批
    int m_currentRow = -1;
    int m_fileTotal = 0;
    int m_fileDone = 0;
    int m_okCount = 0;
    int m_failedCount = 0;
    int m_noSpeechCount = 0;
    QString m_lastError;
    QString m_lastExportDir;
    bool m_translationErrorShown = false;   // 同一批次翻译失败只弹一次，避免逐句弹窗
    bool m_translationActive = false;

    int m_linkFailed = 0;                   // 本轮下载失败的个数，全部下完时汇总提示一次
    QString m_lastLinkError;

    bool m_busy = false;
    bool m_dictating = false;
    FileStartQueue m_startQueue;            // 核对翻译模型期间、听写期间要转的都先排在这里
    bool m_fileActive = false;
    bool m_cancelled = false;
};
