#include "ModelLoadCheck.h"
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QStringList>

namespace ModelLoadCheck {

QString damagedFile(const QString& modelDir)
{
    // 只看识别要用的几类文件：目录里还有说明、测试音频等，坏了也不影响识别，不能因此拒绝加载
    static const QStringList kJson{ QStringLiteral("vocab.json"), QStringLiteral("tokenizer_config.json"),
                                    QStringLiteral("tokenizer.json") };
    static const QStringList kModelSuffixes{ QStringLiteral("onnx"), QStringLiteral("ort"), QStringLiteral("data") };

    QDirIterator it(modelDir, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const QFileInfo info = it.fileInfo();
        const QString name = info.fileName();
        const bool json = kJson.contains(name);
        if (!json && !kModelSuffixes.contains(info.suffix()) && !name.endsWith(QStringLiteral("tokens.txt"))
            && name != QStringLiteral("merges.txt")) continue;
        if (info.size() == 0) return info.filePath();
        if (!json) continue;
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly) || QJsonDocument::fromJson(file.readAll()).isNull()) return info.filePath();
    }
    return {};
}

}
