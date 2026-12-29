#include "Leftovers.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

#include "Logger.h"

namespace {

int cleanDir(const QString& path, int depth)
{
    int handled = 0;
    const QDir dir(path);
    for (const QFileInfo& info : dir.entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot)) {
        const QString name = info.fileName();
        const QString full = info.absoluteFilePath();
        if (info.isSymLink()) continue;
        if (info.isFile()) {
            // 压缩包解压完就会删，还在就是没解压成
            if ((name.endsWith(QLatin1String(".part")) || name.endsWith(QLatin1String(".tar.bz2"))) && QFile::remove(full)) ++handled;
            continue;
        }
        if (name.endsWith(QLatin1String(".old"))) {
            // 换到一半：原有的已经挪开，新的还没放好，把原有的放回去
            const QString original = full.chopped(4);
            if (!QFileInfo::exists(original)) handled += QDir().rename(full, original);
            else handled += QDir(full).removeRecursively();
            continue;
        }
        if (name.endsWith(QLatin1String(".new")) || name.endsWith(QLatin1String(".partial")) || name.startsWith(QLatin1String(".extract_"))) {
            handled += QDir(full).removeRecursively();
            continue;
        }
        if (depth > 0) handled += cleanDir(full, depth - 1);
    }
    return handled;
}

}

int Leftovers::clean(const QStringList& roots)
{
    int handled = 0;
    for (const QString& root : roots) {
        if (QFileInfo(root).isDir()) handled += cleanDir(root, 4);
    }
    if (handled > 0) LOG_INFO(QString("Cleaned %1 leftovers from an unfinished download or extraction").arg(handled));
    return handled;
}
