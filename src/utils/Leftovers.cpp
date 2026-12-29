#include "Leftovers.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

#include "Logger.h"

namespace {

// 程序自己下载的压缩包，解压完就会删，还在就是没解压成。只认自己的名字，用户放的压缩包不动
bool isOurArchive(const QDir& dir, const QString& name)
{
    return name.endsWith(QLatin1String(".tar.bz2"))
        && (dir.dirName() == QLatin1String("tts") || name.startsWith(QLatin1String("sherpa-onnx-"))
            || name == QLatin1String("punct-zh-en.tar.bz2"));
}

int cleanDir(const QString& path, int depth)
{
    int handled = 0;
    const QDir dir(path);
    for (const QFileInfo& info : dir.entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot)) {
        const QString name = info.fileName();
        const QString full = info.absoluteFilePath();
        if (info.isSymLink()) continue;
        if (info.isFile()) {
            if ((name.endsWith(QLatin1String(".part")) || isOurArchive(dir, name)) && QFile::remove(full)) ++handled;
            continue;
        }
        if (name.endsWith(QLatin1String(".old"))) {
            // 换到一半：原有的已经挪开，新的还没放好，把原有的放回去。
            // 两个都在就不动：可能是用户自己留的备份；真是换剩下的，下次安装时 ExtractTool 会删
            const QString original = full.chopped(4);
            if (!QFileInfo::exists(original)) handled += QDir().rename(full, original);
            continue;
        }
        if (name.endsWith(QLatin1String(".new")) || name.endsWith(QLatin1String(".partial")) || name.startsWith(QLatin1String(".extract_"))
            || QFile::exists(full + QLatin1String("/.installing"))) {   // 模型没装完的标记，见 InstallMarker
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
