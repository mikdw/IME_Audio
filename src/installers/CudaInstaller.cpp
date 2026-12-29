#include "CudaInstaller.h"
#include "utils/FileVersion.h"
#include <QLibrary>



CudaInstaller::CudaInstaller(QNetworkAccessManager* nam, SherpaInstaller* sherpaInstaller, QObject* parent) : QObject(parent)
{
    m_cudaDownloader = new DownloadManager(nam, this);   // 要有父对象：退出时才会析构，下到一半的 .part 才会清掉
    m_taskManager = new TaskQueueManager(this);
    m_sherpaInstaller = sherpaInstaller;

    connect(m_cudaDownloader, &DownloadManager::groupFileProgress, this, &CudaInstaller::onGroupFileProgress);
    connect(m_cudaDownloader, &DownloadManager::groupFileFinished, this, &CudaInstaller::onGroupFileFinished);
    connect(m_cudaDownloader, &DownloadManager::groupFileError, this, &CudaInstaller::onGroupFileError);
    connect(m_cudaDownloader, &DownloadManager::groupFinished, this, &CudaInstaller::onGroupFinished);
}

CudaInstaller::~CudaInstaller() {}

void CudaInstaller::setEnvironment() {
    if (!cudaPlatformSpec().installable) {
        return;
    }
    QString cudnnBinDir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/CUDNN/v9.x/bin";
    if (!QFile::exists(cudnnBinDir)) {
        return;
    }
    QString path = qEnvironmentVariable("PATH");
    QString nativeCudnnPath = QDir::toNativeSeparators(cudnnBinDir);

    if (!path.contains(nativeCudnnPath, Qt::CaseInsensitive)) {
        qputenv("PATH", (nativeCudnnPath + ";" + path).toLocal8Bit());
    }
}

GpuDetectionResult CudaInstaller::detectGpuEnvironment(bool requireCudnn)
{
    GpuDetectionResult result;
    const CudaPlatformSpec& spec = cudaPlatformSpec();
    if (!spec.detectable) {
        result.failReason = tr("CUDA is not available on this platform");
        return result;
    }

    QString gpuName;
    if (!detectNvidiaGpuPresent(&gpuName)) {
        result.hasNvidiaGpu = false;
        result.failReason = tr("NVIDIA GPU or driver not detected");
        return result;
    }
    result.hasNvidiaGpu = true;
    result.gpuName = gpuName;

    bool cudartLoaded = false;
    for (const auto& cand : spec.cudartCandidates) {
        QLibrary lib(cand.libName);
        if (lib.load()) {
            if (lib.resolve("cudaGetDeviceCount") != nullptr) {
                result.hasCudaRuntime = true;
                result.cudaRuntimeVersion = cand.version;
                cudartLoaded = true;
                lib.unload();
                break;
            }
            lib.unload();
        }
    }

    if (!cudartLoaded) {
        result.hasCudaRuntime = false;
        result.failReason = QString("Detected NVIDIA GPU, but no available CUDA Runtime (cudart) found. Please ensure CUDA Toolkit is installed or download the corresponding backend.");
        return result;
    }

    if (requireCudnn) {
        bool cudnnLoaded = false;
        for (const auto& name : spec.cudnnCandidates) {
            QLibrary lib(name);
            if (lib.load()) {
                if (lib.resolve("cudnnGetVersion") != nullptr) {
                    cudnnLoaded = true;
                    lib.unload();
                    break;
                }
                lib.unload();
            }
        }
        result.hasCudnn = cudnnLoaded;
        if (!cudnnLoaded) {
            result.failReason = tr("Detected CUDA Runtime, but no available cuDNN found. GPU acceleration requires additional cuDNN installation.");
        }
    }

    {
        QString dllPath = QCoreApplication::applicationDirPath() + QDir::separator() + spec.ortCudaProviderLib;
        result.hasOrtCudaProvider = QFile::exists(dllPath);

        // provider 与 onnxruntime.dll 版本不一致时 sherpa 会悄悄回退 CPU 且日志仍写 provider=cuda，故判为未就绪让用户重装
        if (result.hasOrtCudaProvider) {
            const QString ortVersion = fileVersion(QCoreApplication::applicationDirPath() + "/onnxruntime.dll");
            const QString providerVersion = fileVersion(dllPath);
            if (!ortVersion.isEmpty() && !providerVersion.isEmpty() && ortVersion != providerVersion) {
                LOG_WARN(QString("GPU detection: onnxruntime.dll %1 does not match %2 %3")
                             .arg(ortVersion, spec.ortCudaProviderLib, providerVersion));
                result.hasOrtCudaProvider = false;
            }
        }

    }

    result.isFullyReady = result.hasNvidiaGpu && result.hasCudaRuntime
        && result.hasOrtCudaProvider
        && (!requireCudnn || result.hasCudnn);
    return result;
}

bool CudaInstaller::detectNvidiaGpuPresent(QString* gpuNameOut)
{
    const CudaPlatformSpec& spec = cudaPlatformSpec();
    if (!spec.detectable) {
        return false;
    }

    QProcess process;
    process.start(spec.nvidiaSmiExecutable, { "--query-gpu=name", "--format=csv,noheader" });

    if (!process.waitForStarted(1500)) {
        return false;
    }
    if (!process.waitForFinished(3000)) {
        process.kill();
        return false;
    }

    if (process.exitCode() != 0) {
        return false;
    }

    QString output = QString::fromUtf8(process.readAllStandardOutput()).trimmed();
    if (output.isEmpty()) {
        return false;
    }
    QString firstLine = output.split('\n').first().trimmed();
    if (gpuNameOut) *gpuNameOut = firstLine;
    return true;
}

void CudaInstaller::startDownload(const GpuDetectionResult& result)
{
    const CudaPlatformSpec& spec = cudaPlatformSpec();
    if (!spec.installable) {
        emit installGroupFinished(GROUP_ID, false, tr("CUDA installation is not supported on this platform"));
        return;
    }

    m_detail = result;
    emit statusChanged(QString(tr("Preparation for CUDA 12.6 offline installation package...")));
    QString downloadDir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (downloadDir.isEmpty()) {
        downloadDir = QStandardPaths::writableLocation(QStandardPaths::TempLocation);
    }

    m_cudaInstallerPath = QDir(downloadDir).filePath(spec.cudaInstallerFileName);
    QUrl cudaUrl(spec.cudaInstallerUrl);

    m_cudnnZipPath = QDir(downloadDir).filePath(spec.cudnnArchiveFileName);
    QUrl cudnnUrl(spec.cudnnArchiveUrl);

    m_sherpaZipPath = QDir(downloadDir).filePath(spec.sherpaArchiveFileName);
    QUrl sherpaUrl(spec.sherpaArchiveUrl);

    int count = 0;
    if (!result.hasCudaRuntime) {
        m_cudaDownloader->addGroupTask(GROUP_ID, "CUDA 12.6", cudaUrl, m_cudaInstallerPath);
        count++;
    }

    if (!result.hasCudnn) {
        m_cudaDownloader->addGroupTask(GROUP_ID, "CUDNN 9.6", cudnnUrl, m_cudnnZipPath);
        count++;
    }

    if (!result.hasOrtCudaProvider) {
        m_cudaDownloader->addGroupTask(GROUP_ID, "Sherpa Runtime", sherpaUrl, m_sherpaZipPath);
        count++;
    }

    emit installGroupStarted(GROUP_ID, "GPU", count);
}

void CudaInstaller::cancelDownload()
{
    m_cudaDownloader->cancelAll();
}

void CudaInstaller::onGroupFileProgress(const QString& groupId, const QString&, const QString& filename,
    qint64 received, qint64 total, int overallPercent)
{
    emit installFileProgress(groupId, filename, received, total, overallPercent);
}

void CudaInstaller::onGroupFileFinished(const QString& groupId, const QString&, const QString& filename)
{
    emit installFileFinished(groupId, filename);
}

void CudaInstaller::onGroupFileError(const QString& groupId, const QString&, const QString& filename, const QString& error)
{
    emit installFileError(groupId, filename, error);
}

void CudaInstaller::onGroupFinished(const QString& groupId, bool success)
{
    if (!success) {
        emit installGroupFinished(groupId, false, tr("Download Error"));
        return;
    }
    else {
        emit installStarted();
        startInstall();
    }
}

void CudaInstaller::startInstall()
{
    emit statusChanged(tr("Starting installation sequence..."));
    connect(m_taskManager, &TaskQueueManager::allTasksFinished, this, [this](bool success, const QString& msg) {
        LOG_INFO("All tasks completed");
        LOG_DEBUG("Task All Complete");
        if (QFile::exists(m_cudaInstallerPath)) {
            QFile::remove(m_cudaInstallerPath);
        }
        if (QFile::exists(m_cudnnZipPath)) {
            QFile::remove(m_cudnnZipPath);
        }

        if (success) {
            // 运行库 DLL 已被本进程加载，新文件要重启后才生效
            finishInstallation(true, tr("Installation completed. Restart ImeAudio to enable GPU acceleration."));
        }
        else {
            finishInstallation(false, tr("Installation sequence failed: ") + msg);
        }
        });

    if (QFile::exists(m_cudaInstallerPath) && !m_detail.hasCudaRuntime) {
        ElevatedProcessTask* cudaTask = new ElevatedProcessTask(
            m_cudaInstallerPath, cudaPlatformSpec().cudaInstallerArgs, m_taskManager);
        connect(cudaTask, &ElevatedProcessTask::installProgress, this, [this](const QString& msg) { LOG_INFO(msg); });

        if (!m_detail.hasCudaRuntime) {
            m_taskManager->addTask(cudaTask);
        }
    }

    if (QFile::exists(m_cudnnZipPath) && !m_detail.hasCudnn) {
        QString cudnnInstallDir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/CUDNN/v9.x";
        QDir().mkpath(cudnnInstallDir);
        ExtractTask* cudnnTask = new ExtractTask(m_cudnnZipPath, cudnnInstallDir);
        connect(cudnnTask, &ExtractTask::extractStarted, this, [this](int total) { emit extractStarted(GROUP_ID, total); });
        connect(cudnnTask, &ExtractTask::extractProgress, this, [this](int cur, int tot) { emit extractProgress(GROUP_ID, cur, tot); });
        connect(cudnnTask, &ExtractTask::extractFinished, this, [this](bool ok) { emit extractFinished(GROUP_ID, ok); });
        if (!m_detail.hasCudnn) {
            m_taskManager->addTask(cudnnTask);
        }
    }

    if (QFile::exists(m_sherpaZipPath)) {

        ExtractOptions opts;
        opts.destinationDir = QCoreApplication::applicationDirPath();
        // 程序自带的 onnxruntime / sherpa-onnx DLL 本来就取自这个 CUDA 包，只缺 provider；
        // provider 启动时不加载，不存在被占用换不掉的问题
        opts.filter = [](const QFileInfo& fi) {
            return fi.fileName().startsWith("onnxruntime_providers_", Qt::CaseInsensitive);
            };
        ExtractExTask* sherpaTask = new ExtractExTask(m_sherpaZipPath, opts);
        connect(sherpaTask, &ExtractExTask::extractStarted, this, [this](int total) { emit extractStarted(GROUP_ID, total); });
        connect(sherpaTask, &ExtractExTask::extractProgress, this, [this](int cur, int tot) { emit extractProgress(GROUP_ID, cur, tot); });
        connect(sherpaTask, &ExtractExTask::extractFinished, this, [this](bool ok) { emit extractFinished(GROUP_ID, ok); });
        m_taskManager->addTask(sherpaTask);
    }
}

void CudaInstaller::finishInstallation(bool success, const QString& message)
{
    emit installFinished(success, success ? QString() : message);
}


