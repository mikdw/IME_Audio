#include "Diagnostics.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>

#include "Logger.h"

// 单独成文件：引擎进程只用得到这两个，不必为它们带上音频设备、权限等依赖
namespace Diagnostics {

void logFileState(const QString& label, const QString& path)
{
    const QFileInfo info(path);
    if (!info.exists()) {
        LOG_WARN(QString("%1: MISSING %2").arg(label, path));
        return;
    }
    if (info.isDir()) {
        LOG_DEBUG(QString("%1: dir ok %2 (readable=%3)").arg(label, path).arg(info.isReadable()));
        return;
    }
    LOG_DEBUG(QString("%1: %2 (%3 bytes, readable=%4)").arg(label, path).arg(info.size()).arg(info.isReadable()));
}

void logDirectoryListing(const QString& label, const QString& dir, int maxEntries)
{
    if (!QFileInfo(dir).isDir()) {
        LOG_WARN(QString("%1: directory missing %2").arg(label, dir));
        return;
    }

    const QDir root(dir);
    int count = 0;
    QDirIterator it(dir, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        if (++count > maxEntries) continue;
        LOG_DEBUG(QString("%1:   %2 (%3 bytes)").arg(label, root.relativeFilePath(it.filePath())).arg(it.fileInfo().size()));
    }

    if (count == 0) {
        LOG_WARN(QString("%1: directory is EMPTY %2 (extraction may have been interrupted)").arg(label, dir));
    } else if (count > maxEntries) {
        LOG_DEBUG(QString("%1:   ... and %2 more files").arg(label).arg(count - maxEntries));
    }
}

}
