#include "SherpaInstaller.h"
#include <algorithm>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include "config/ConfigManager.h"
#include "utils/ExtractTool.h"
#include "utils/Logger.h"

SherpaInstaller::SherpaInstaller(QNetworkAccessManager* nam, QObject* parent) : QObject(parent)
{
    m_extractQueue = new TaskQueueManager(this);
    connect(this, &SherpaInstaller::installationFinished, this, [this](bool ok, const QString& msg) { ok ? LOG_DEBUG(msg) : LOG_WARN(msg); });
    connect(this, &SherpaInstaller::installFileError, this, [](const QString& repoId, const QString& filename, const QString&) {
        LOG_WARN(QString("Model file download failed: %1 (%2)").arg(repoId, filename));
    });
    connect(this, &SherpaInstaller::installGroupFinished, this, [](const QString& repoId, bool success, const QString&) {
        if (success) LOG_INFO(QString("Model install finished: %1").arg(repoId));
        else LOG_ERROR(QString("Model install failed: %1").arg(repoId));
    });

    m_downloadManager = new DownloadManager(nam, this);   // 要有父对象：退出时才会析构，下到一半的 .part 才会清掉

    connect(m_downloadManager, &DownloadManager::groupFileProgress, this, &SherpaInstaller::onGroupFileProgress);
    connect(m_downloadManager, &DownloadManager::groupFileFinished, this, &SherpaInstaller::onGroupFileFinished);
    connect(m_downloadManager, &DownloadManager::groupFileError, this, &SherpaInstaller::onGroupFileError);
    connect(m_downloadManager, &DownloadManager::groupFinished, this, &SherpaInstaller::onGroupFinished);
}

bool SherpaInstaller::isInstalling(const QString& repoId) const
{
    return m_activeManifests.contains(repoId) || !m_downloadManager->tasksInGroup(repoId).isEmpty();
}

bool SherpaInstaller::isWritingModels() const
{
    if (!m_activeManifests.isEmpty()) return true;
    const QString root = ModelConfigFactory::getSherpaModel() + "/";
    const auto tasks = m_downloadManager->allTasks();
    return std::any_of(tasks.begin(), tasks.end(), [&root](const DownloadTask* t) { return t->savePath.startsWith(root); });
}

namespace {
QString modelDirFor(const QString& repoId)
{
    return ModelConfigFactory::getSherpaModel() + "/" + repoId.split("/").last();
}
}

bool SherpaInstaller::isInstalled(const QString& repoId)
{
    // 目录存在且没有"安装中"标记才算装好；下到一半被杀留下的目录不算（升级前装好的旧模型没有标记，仍算已安装）
    return InstallMarker::isInstalled(modelDirFor(repoId));
}

void SherpaInstaller::ensurePunctModel(const QString& repoId, bool autoModel)
{
    using Punct = ModelRegistry::NeuralPunctModel;
    const ModelDescriptor* desc = ModelRegistry::Find(repoId);
    if (!desc) return;
    const bool used = !autoModel && ModelRegistry::shouldUseNeuralPunct(*desc, ConfigManager::instance().config().sherpa.languageModel);
    if (!Punct::state.needsDownload(used, Punct::isInstalled())) return;

    Punct::state.installStarted();
    const QString groupName = "神经标点模型(zh-en)";
    LOG_INFO("Start downloading punctuation model...");
    // 先发“开始”再提交下载，原因见 installModel
    emit installGroupStarted(Punct::repoId, groupName, 1);
    m_downloadManager->addGroupTask(Punct::repoId, groupName, QUrl(Punct::archiveUrl), Punct::localPath);
}

void SherpaInstaller::ensureStreamingModel(const QString& language)
{
    const QString repoId = ModelRegistry::StreamingModelFor(language);
    if (repoId.isEmpty()) return;

    if (isInstalled(repoId)) {
        emit streamingModelReady(repoId);
        return;
    }
    if (isInstalling(repoId)) return;

    if (InstallMarker::isIncomplete(modelDirFor(repoId))) QDir(modelDirFor(repoId)).removeRecursively();

    ModelInstallManifest manifest = ModelRegistry::BuildManifest(repoId);
    if (manifest.files.empty()) {
        LOG_WARN(QString("Live caption model has no files to download: %1").arg(repoId));
        return;
    }
    LOG_INFO(QString("Downloading live caption model: %1").arg(repoId));
    if (!InstallMarker::markInstalling(modelDirFor(repoId))) LOG_WARN(QString("Cannot create model directory: %1").arg(repoId));
    m_companionGroups.insert(repoId);
    emit installGroupStarted(repoId, manifest.displayName, static_cast<int>(manifest.files.size()));
    for (const auto& f : manifest.files) {
        m_downloadManager->addGroupTask(repoId, manifest.displayName, f.sourceUrl, f.localPath);
    }
}

void SherpaInstaller::installModel(const QString& repoId)
{
    // 自动模式的模型用不上标点模型和手动语言的字幕模型：下载前只问过识别模型，别顺带下载没告诉用户的。
    // 标点模型坏了的例外：已经提示过点正在用的模型会重下，听对方说话那条通道可能要用
    const AppConfig& cfg = ConfigManager::instance().config();
    const bool autoModel = cfg.autoLanguageActive() && AutoLanguage::modelsFor(cfg.sherpa.autoLanguage).contains(repoId);
    ensurePunctModel(repoId, autoModel);
    if (!autoModel && cfg.liveCaptionEnabled.load()) ensureStreamingModel(cfg.sherpa.languageModel);

    if (isInstalling(repoId)) return;

    const QString modelPath = modelDirFor(repoId);
    if (InstallMarker::isInstalled(modelPath)) {
        emit installGroupFinished(repoId, true, tr("%1 is exist.").arg(repoId));
        emit loadModel(repoId, true, tr("Download Complete"));
        return;
    }
    if (InstallMarker::isIncomplete(modelPath)) {
        LOG_WARN(QString("Removing incomplete model directory: %1").arg(modelPath));
        QDir(modelPath).removeRecursively();
    }

    ModelInstallManifest manifest = ModelRegistry::BuildManifest(repoId);
    if (!InstallMarker::markInstalling(modelPath)) LOG_WARN(QString("Cannot create model directory: %1").arg(modelPath));

    // 先发"开始"再提交下载：同步失败时"失败"会在 addGroupTask 里先发出，若"开始"在后会把行内状态盖回下载中
    if (!manifest.archiveUrl.isEmpty()) {
        m_activeManifests[repoId] = manifest;
        emit installGroupStarted(repoId, manifest.displayName, 1);
        m_downloadManager->addGroupTask(repoId, manifest.displayName, QUrl(manifest.archiveUrl), manifest.archiveLocalPath);
        return;
    }

    emit installGroupStarted(repoId, manifest.displayName, static_cast<int>(manifest.files.size()));
    for (const auto& f : manifest.files) {
        m_downloadManager->addGroupTask(repoId, manifest.displayName, f.sourceUrl, f.localPath);
    }
}

void SherpaInstaller::cancelInstall(const QString& repoId)
{
    if (m_downloadManager->tasksInGroup(repoId).isEmpty()) return;
    emit installCancelled(repoId);
    m_downloadManager->cancelGroup(repoId);
}

void SherpaInstaller::uninstallAll()
{
    QString sherpaModelRoot = ModelConfigFactory::getSherpaModel();
    QDir dir(sherpaModelRoot);
    if (dir.exists() && dir.removeRecursively()) {
        emit installationFinished(true, "Sherpa Uninstall Complete");
    }
    else {
        emit installationFinished(false, "Uninstall Error");
    }
}

bool SherpaInstaller::uninstallModel(const QString& repoId)
{
    QString sherpaModelRoot = ModelConfigFactory::getSherpaModel();
    QString repoName = repoId.split("/").last();
    QDir dir(sherpaModelRoot + "/" + repoName);
    if (!dir.exists() || dir.removeRecursively()) {
        LOG_INFO(QString("Uninstall succeeded: %1").arg(repoId));
        return true;
    }
    LOG_ERROR(QString("Uninstall failed: %1 (files may be in use)").arg(repoId));
    return false;
}

void SherpaInstaller::onGroupFileProgress(const QString& groupId, const QString&, const QString& filename,
    qint64 received, qint64 total, int overallPercent)
{
    emit installFileProgress(groupId, filename, received, total, overallPercent);
}

void SherpaInstaller::onGroupFileFinished(const QString& groupId, const QString&, const QString& filename)
{
    emit installFileFinished(groupId, filename);
}

void SherpaInstaller::onGroupFileError(const QString& groupId, const QString&, const QString& filename, const QString& error)
{
    emit installFileError(groupId, filename, error);
}


void SherpaInstaller::ensureVadModel()
{
    const QString vadGroup = ModelRegistry::VadModel::repoId;
    const QString path = ModelRegistry::VadModel::localPath;
    if (QFile::exists(path) || QFile::exists(AppPaths::vadModelFile())) {
        emit vadModelReady(true, tr("VAD model ready"));
        return;
    }

    if (isInstalling(vadGroup)) return;

    QDir().mkpath(QFileInfo(path).absolutePath());
    LOG_INFO("VAD model (silero_vad_v6.onnx) missing, auto-downloading...");

    const QString displayName = tr("VAD Voice Activity Model");
    m_downloadManager->addGroupTask(vadGroup, displayName, QUrl(ModelRegistry::VadModel::archiveUrl), path);
    emit installGroupStarted(vadGroup, displayName, 1);
}

void SherpaInstaller::onGroupFinished(const QString& groupId, bool success)
{
    const QString vadGroup = ModelRegistry::VadModel::repoId;
    if (groupId == vadGroup) {
        const QString msg = success ? tr("VAD model ready") : tr("VAD model download failed");
        if (!success) {
            QFile::remove(ModelRegistry::VadModel::localPath);
        }
        emit installGroupFinished(groupId, success, msg);
        emit vadModelReady(success, msg);
        return;
    }

    const QString puncGroup = ModelRegistry::NeuralPunctModel::repoId;
    if (groupId == puncGroup) {
        if (!success) {
            ModelRegistry::NeuralPunctModel::state.installFinished(false);
            emit installGroupFinished(puncGroup, false, tr("Neural punctuation model download failed"));
            return;
        }
        const QString archivePath = ModelRegistry::NeuralPunctModel::localPath;
        const QString targetDir = ModelRegistry::NeuralPunctModel::sharedDir();
        auto* task = new ExtractTask(archivePath, targetDir);
        task->setReplacing(QStringLiteral("model.onnx"));
        QObject::connect(task, &ExtractTask::extractStarted, this,
            [this, groupId](int total) { emit extractStarted(groupId, total); });
        QObject::connect(task, &ExtractTask::extractProgress, this,
            [this, groupId](int cur, int tot) { emit extractProgress(groupId, cur, tot); });
        QObject::connect(task, &ExtractTask::extractFinished, this,
            [this, groupId](bool ok) { emit extractFinished(groupId, ok); });
        QObject::connect(task, &BaseTask::taskFinished, this,
            [this, puncGroup](TaskResult result, const QString& message) {
                const bool ok = result == TaskResult::Success;
                ModelRegistry::NeuralPunctModel::state.installFinished(ok);
                if (!ok) {
                    emit extractFailed(puncGroup, QStringLiteral("可能是下载不完整、磁盘空间不足，或旧文件被占用。请稍后再点一下模型重新下载（%1）").arg(message));
                }
                emit installGroupFinished(puncGroup, ok, ok ? tr("Neural punctuation model ready") : tr("Neural punctuation decompression failed"));
            });
        m_extractQueue->addTask(task);
        return;
    }

    if (m_companionGroups.contains(groupId)) {
        m_companionGroups.remove(groupId);
        if (!success) {
            uninstallModel(groupId);
            emit installGroupFinished(groupId, false, tr("Download Error"));
            return;
        }
        InstallMarker::markComplete(modelDirFor(groupId));
        emit installGroupFinished(groupId, true, tr("Download Complete"));
        emit streamingModelReady(groupId);
        return;
    }

    if (!success) {
        // 压缩包类模型失败时 m_activeManifests 里还留着记录，不清掉 isInstalling 恒为真，重试会被挡住
        m_activeManifests.remove(groupId);
        uninstallModel(groupId);
        emit installGroupFinished(groupId, false, tr("Download Error"));
        return;
    }

    auto it = m_activeManifests.find(groupId);
    if (it == m_activeManifests.end()) {
        InstallMarker::markComplete(modelDirFor(groupId));
        emit installGroupFinished(groupId, true, tr("Download Complete"));
        emit loadModel(groupId, true, tr("Download Complete"));
        return;
    }

    LOG_DEBUG(QString("Extracting model archive: %1").arg(groupId));

    // 记录留到解压结束才删：isInstalling 要一直为真，否则这时再点一次会把正在解压的目录当残留删掉、重新下载
    auto* task = new ExtractTask(it->archiveLocalPath, it->archiveTargetDir);
    QObject::connect(task, &ExtractTask::extractStarted, this,
        [this, groupId](int total) { emit extractStarted(groupId, total); });
    QObject::connect(task, &ExtractTask::extractProgress, this,
        [this, groupId](int cur, int tot) { emit extractProgress(groupId, cur, tot); });
    QObject::connect(task, &ExtractTask::extractFinished, this,
        [this, groupId](bool ok) { emit extractFinished(groupId, ok); });
    QObject::connect(task, &BaseTask::taskFinished, this,
        [this, groupId](TaskResult result, const QString& message) {
            onSherpaExtractFinished(groupId, result == TaskResult::Success, message);
        });

    m_extractQueue->addTask(task);
}

void SherpaInstaller::onSherpaExtractFinished(const QString& groupId, bool ok, const QString& error)
{
    m_activeManifests.remove(groupId);
    if (!ok) {
        LOG_ERROR(QString("Model extract failed: %1 (%2)").arg(groupId, error));
        // 先发原因再发"组失败"：界面在后者里用前者给出真实原因，而不是笼统的"请检查网络"
        emit extractFailed(groupId, error);
        emit installGroupFinished(groupId, false, tr("Extract Error"));
        return;
    }
    InstallMarker::markComplete(modelDirFor(groupId));
    emit installGroupFinished(groupId, true, tr("Download Complete"));
    emit loadModel(groupId, true, tr("Download Complete"));
}

SherpaDependencyManager::SherpaDependencyManager(QNetworkAccessManager* nam, QObject* parent)
    : QObject(parent)
{}

void SherpaDependencyManager::checkAndRepairDependencies(const QString& targetDir, bool useCuda, Downloader* downloader)
{
    m_targetDir = targetDir;
    m_downloader = downloader;
    m_isCuda = useCuda;
    m_currentIndex = 0;
    m_queue.clear();

    connect(m_downloader, &Downloader::finished, this, &SherpaDependencyManager::onDownloadFinished);
    connect(m_downloader, &Downloader::error, this, &SherpaDependencyManager::onDownloadError);
    startNext();
}

void SherpaDependencyManager::startNext()
{
    if (m_currentIndex >= m_queue.size()) {
        emit finished(true, "All dependencies downloaded successfully.");
        return;
    }

    const auto& dep = m_queue[m_currentIndex];
    QString savePath = QDir(m_targetDir).filePath(dep.archiveName);

    emit progress(QString("Downloading %1...").arg(dep.archiveName), 0);
    m_downloader->start(dep.url, savePath);
}


void SherpaDependencyManager::onDownloadFinished(const QString& path)
{
    emit progress("Extracting files...", 90);

    ExtractOptions opts;
    opts.destinationDir = m_targetDir;
    opts.filter = [](const QFileInfo& fi) {
        return fi.fileName().startsWith("onnx", Qt::CaseInsensitive);
        };
    QString error;
    if (ExtractTool::extractAndDeploy(path, opts, &error)) {
        m_currentIndex++;
        startNext();
    }else {
        emit finished(false, "Extraction failed: " + error);
    }
}

void SherpaDependencyManager::onDownloadError(const QString& err)
{
    emit finished(false, "Download failed: " + err);
}
