#include "CrashHistory.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringList>

namespace {
constexpr qint64 kLogTailBytes = 300 * 1024;

QStringList readLines(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
}

bool writeFile(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(bytes) == bytes.size();
}

QStringList recordDirs(const QString& dir)
{
    return QDir(dir).entryList({ QStringLiteral("????????_??????") }, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
}
}

CrashHistory::CrashHistory(const QString& dataDir)
    : m_dir(QDir(dataDir).absoluteFilePath(QStringLiteral("crashes"))) {}

bool CrashHistory::add(const Crash& crash)
{
    QDir().mkpath(m_dir);
    const QString recentFile = QDir(m_dir).filePath(QStringLiteral("reopened"));
    const qint64 now = crash.time.toSecsSinceEpoch();
    QStringList recent;
    for (const QString& line : readLines(recentFile)) {
        const qint64 age = now - line.toLongLong();
        // 系统时间往回调过的不算，否则会一直不肯重开
        if (age >= 0 && age < kReopenWindowSec) recent << line;
    }
    const bool reopen = recent.size() < kMaxReopens;
    if (reopen) recent << QString::number(now);
    // 记不下来就不重开：否则没法限制次数
    const bool counted = writeFile(recentFile, recent.join(QLatin1Char('\n')).toUtf8());
    writeFile(QDir(m_dir).filePath(QStringLiteral("unreported")),
              QStringLiteral("%1 %2").arg(now).arg(crash.activity).toUtf8());
    return reopen && counted;
}

std::optional<CrashHistory::Crash> CrashHistory::takeUnreported()
{
    const QString path = QDir(m_dir).filePath(QStringLiteral("unreported"));
    const QStringList lines = readLines(path);
    if (lines.isEmpty()) return std::nullopt;
    QFile::remove(path);
    const QStringList fields = lines.first().split(QLatin1Char(' '));
    bool ok = false;
    const qint64 time = fields.value(0).toLongLong(&ok);
    if (!ok) return std::nullopt;
    return Crash{ QDateTime::fromSecsSinceEpoch(time), fields.value(1).toInt() & (Dictating | Listening) };
}

QString CrashHistory::recordDir(const Crash& crash) const
{
    return QDir(m_dir).filePath(crash.time.toString(QStringLiteral("yyyyMMdd_HHmmss")));
}

bool CrashHistory::saveReport(const Crash& crash, const QString& reportsDir, const QString& program) const
{
    const QFileInfoList reports = QDir(reportsDir).entryInfoList({ program + QStringLiteral("-*.ips") }, QDir::Files, QDir::Time);
    for (const QFileInfo& report : reports) {
        const qint64 after = crash.time.secsTo(report.lastModified());
        if (after < -10 || after > 180) continue;
        const QString dir = recordDir(crash);
        const QString target = QDir(dir).filePath(report.fileName());
        return QFile::exists(target) || (QDir().mkpath(dir) && QFile::copy(report.absoluteFilePath(), target));
    }
    return false;
}

bool CrashHistory::saveLog(const Crash& crash, const QString& logFile) const
{
    QFile log(logFile);
    const QString dir = recordDir(crash);
    if (!log.open(QIODevice::ReadOnly) || !QDir().mkpath(dir)) return false;
    log.seek(qMax<qint64>(0, log.size() - kLogTailBytes));
    const bool ok = writeFile(QDir(dir).filePath(QStringLiteral("voice_ime.log")), log.readAll());

    const QStringList dirs = recordDirs(m_dir);
    for (qsizetype i = 0; i < dirs.size() - kMaxRecords; ++i) QDir(QDir(m_dir).filePath(dirs[i])).removeRecursively();
    return ok;
}

bool CrashHistory::hasRecords() const
{
    return !recordDirs(m_dir).isEmpty();
}
