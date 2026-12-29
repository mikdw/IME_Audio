#pragma once
#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QUrl>

#include "SherpaConfig.h"
#include "utils/DownloadManager.h"
#include "utils/ProcessManager.h"

// @brief 本地模型的下载、解压与卸载。和识别（SherpaManager）分开：识别在引擎进程里跑，那边用不到下载
class SherpaInstaller : public QObject
{
    Q_OBJECT
public:
    explicit SherpaInstaller(QNetworkAccessManager* nam, QObject* parent = nullptr);
    void uninstallAll();
    void installModel(const QString& repoId);
    void cancelInstall(const QString& repoId);
    bool uninstallModel(const QString& repoId);
    void ensurePunctModel(const QString& repoId, bool autoModel);
    void ensureStreamingModel(const QString& language);

    void ensureVadModel();

    bool isInstalling(const QString& repoId) const;
    bool isWritingModels() const;   // 有下载或解压正在往模型目录里写；VAD、标点模型不在那里，不算
    static bool isInstalled(const QString& repoId);

signals:
    void installationFinished(bool ok, const QString& msg);
    
    void installGroupStarted(const QString& repoId, const QString& displayName, int totalFiles);
    void installGroupFinished(const QString& repoId, bool success, const QString& msg);
    // 用户主动取消（先于下载层报告"组失败"发出，界面据此不把它当成失败）
    void installCancelled(const QString& repoId);

    void installFileProgress(const QString& repoId, const QString& filename, qint64 recv, qint64 total, int overallPercent);
    void installFileFinished(const QString& repoId, const QString& filename);
    void installFileError(const QString& repoId, const QString& filename, const QString& error);

    void extractStarted(const QString& repoId, int totalLines);
    void extractProgress(const QString& repoId, int current, int total);
    void extractFinished(const QString& repoId, bool success);
    void extractFailed(const QString& repoId, const QString& cause);

    void loadModel(const QString& repoId, bool success, const QString& msg);

    // 伴随模型就绪：不走 loadModel，否则会误触发主模型预热和"模型加载成功"提示
    void streamingModelReady(const QString& repoId);

    void vadModelReady(bool success, const QString& msg);

private slots:
    void onGroupFileProgress(const QString& groupId, const QString& taskId, const QString& filename,
                            qint64 received, qint64 total, int overallPercent);
    void onGroupFileFinished(const QString& groupId, const QString& taskId, const QString& filename);
    void onGroupFileError(const QString& groupId, const QString& taskId, const QString& filename, const QString& error);
    void onGroupFinished(const QString& groupId, bool success);
    void onSherpaExtractFinished(const QString& groupId, bool ok, const QString& error = QString());

private:
    DownloadManager* m_downloadManager = nullptr;
    QHash<QString, ModelInstallManifest> m_activeManifests;
    QSet<QString> m_companionGroups;
    TaskQueueManager* m_extractQueue = nullptr;
};


struct DependencyResource {
    QString archiveName; 
    QUrl url;
    bool isCuda;
};

class SherpaDependencyManager : public QObject
{
    Q_OBJECT
public:
    explicit SherpaDependencyManager(QNetworkAccessManager* nam, QObject* parent = nullptr);
    void checkAndRepairDependencies(const QString& targetDir, bool useCuda, Downloader* downloader);

signals:
    void progress(const QString& msg, int percent);
    void finished(bool success, const QString& message);

private slots:
    void onDownloadFinished(const QString& path);
    void onDownloadError(const QString& err);

private:
    void startNext();

    QString m_targetDir;
    Downloader* m_downloader = nullptr;
    QList<DependencyResource> m_queue;
    int m_currentIndex = 0;
    bool m_isCuda = false;
};
