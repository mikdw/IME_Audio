#include "TtsVoiceInstaller.h"
#include "TtsVoiceFiles.h"
#include "utils/AppPaths.h"
#include "utils/DownloadManager.h"
#include "utils/ExtractTool.h"
#include "utils/Logger.h"

#include <QDir>
#include <QFile>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>

TtsVoiceInstaller::TtsVoiceInstaller(QNetworkAccessManager* nam, QObject* parent) : QObject(parent)
{
    m_downloads = new DownloadManager(nam, this);
    connect(m_downloads, &DownloadManager::taskProgress, this,
            [this](const QString&, qint64 received, qint64 total, double) {
                if (total > 0) emit progress(int(received * 100 / total));
            });
}

QString TtsVoiceInstaller::voiceDir(const QString& id)
{
    return QDir(AppPaths::sherpaRoot()).absoluteFilePath("tts/" + id);
}

bool TtsVoiceInstaller::isInstalled(const QString& id)
{
    const QDir dir(voiceDir(id));
    return dir.exists("tokens.txt") && !dir.entryList({ "*.onnx" }, QDir::Files).isEmpty();
}

bool TtsVoiceInstaller::setDamaged(const QString& id, bool damaged)
{
    if (m_damaged.contains(id) == damaged) return false;
    if (damaged) m_damaged.insert(id);
    else m_damaged.remove(id);
    return true;
}

bool TtsVoiceInstaller::isPending(const QString& id) const
{
    if (m_busyId == id) return true;
    for (const TtsVoice& v : m_queue) {
        if (v.id == id) return true;
    }
    return false;
}

void TtsVoiceInstaller::install(const TtsVoice& voice)
{
    if (isPending(voice.id)) return;
    if (isBusy()) {
        m_queue.append(voice);
        return;
    }
    m_busyId = voice.id;

    const QString archive = voiceDir(voice.id) + ".tar.bz2";
    QDir().mkpath(QFileInfo(archive).absolutePath());
    LOG_INFO(QString("Downloading TTS voice %1").arg(voice.id));
    m_downloads->addTask(
        QUrl(TtsVoices::downloadUrl(voice)), archive,
        [this, archive]() { extract(archive); },
        [this](const QString& error) {
            LOG_WARN(QString("TTS voice download failed: %1").arg(error));
            finish(false, QStringLiteral("下载失败，请检查网络：%1").arg(error));
        });
}

void TtsVoiceInstaller::extract(const QString& archive)
{
    emit progress(-1);
    const QString target = voiceDir(m_busyId);

    auto* watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher]() {
        const QString error = watcher->result();
        watcher->deleteLater();
        finish(error.isEmpty(), error.isEmpty() ? QString() : QStringLiteral("解压失败：%1").arg(error));
    });
    watcher->setFuture(QtConcurrent::run(&TtsVoiceInstaller::unpack, archive, target));
}

QString TtsVoiceInstaller::unpack(const QString& archive, const QString& target)
{
    QDir(target + ".partial").removeRecursively();   // 旧版本解压途中退出留下的
    QString error;
    const bool ok = ExtractTool::extractReplacing(archive, target, [](const QString& stagedDir) {
        const QString bad = TtsVoiceFiles(stagedDir).damaged();
        return bad.isEmpty() ? QString() : QStringLiteral("missing or damaged file: ") + QDir(stagedDir).relativeFilePath(bad);
    }, nullptr, &error);
    // 再装一次总是重新下载，坏的压缩包留着只占地方
    if (!ok) QFile::remove(archive);
    return ok ? QString() : error.isEmpty() ? QStringLiteral("unknown error") : error;
}

void TtsVoiceInstaller::finish(bool ok, const QString& cause)
{
    const QString id = m_busyId;
    m_busyId.clear();
    if (ok) setDamaged(id, false);
    emit finished(id, ok, cause);
    if (!isBusy() && !m_queue.isEmpty()) install(m_queue.takeFirst());
}
