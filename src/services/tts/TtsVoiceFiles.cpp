#include "TtsVoiceFiles.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

namespace {
// 每行是“符号 编号”；空格的那一行只剩编号。与 sherpa 的读法一致，读不下去的它会结束进程
bool tokensReadable(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return false;
    int count = 0;
    while (!file.atEnd()) {
        const QByteArray line = file.readLine().simplified();
        if (line.isEmpty()) continue;
        const QList<QByteArray> fields = line.split(' ');
        bool number = false;
        fields.last().toInt(&number);
        if (!number || fields.size() > 2) return false;
        ++count;
    }
    return count > 0;
}

// 断电后常见的是文件还在，内容是空的或全是 0；这几个文件的开头都不会是 0
bool hasContent(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return false;
    const QByteArray head = file.read(4);
    return head.size() == 4 && head != QByteArray(4, '\0');
}
}

TtsVoiceFiles::TtsVoiceFiles(const QString& voiceDir) : dir(voiceDir)
{
    const QDir d(voiceDir);
    const auto path = [&d](const char* name) { return d.exists(QLatin1String(name)) ? d.filePath(QLatin1String(name)) : QString(); };

    // 有 fp32 就不用 int8：部分包里的 model.int8.onnx 只是占位文件，加载它会让进程崩溃
    const QStringList models = d.entryList({ "*.onnx" }, QDir::Files);
    if (!models.isEmpty()) model = d.filePath(models.first());
    for (const QString& f : models) {
        if (!f.contains(QLatin1String("int8"))) { model = d.filePath(f); break; }
    }
    tokens = path("tokens.txt");
    espeakDir = path("espeak-ng-data");
    lexicon = path("lexicon.txt");
    // 中文音色带数字、日期等读法规则，不传会把数字跳过
    for (const QString& f : d.entryList({ "*.fst" }, QDir::Files)) ruleFsts << d.filePath(f);
}

QString TtsVoiceFiles::damaged() const
{
    const QDir d(dir);
    if (model.isEmpty()) return d.filePath("*.onnx");
    if (tokens.isEmpty() || !tokensReadable(tokens)) return d.filePath("tokens.txt");
    for (const QString& f : QStringList{ model, lexicon } + ruleFsts) {
        if (!f.isEmpty() && !hasContent(f)) return f;
    }
    if (espeakDir.isEmpty()) {
        // 逐字符发音的音色（coqui、mms）两样都不带，其余的缺了就没法把文字变成音素
        const QString name = d.dirName();
        const bool byCharacter = name.startsWith(QLatin1String("vits-coqui-")) || name.startsWith(QLatin1String("vits-mms-"));
        return lexicon.isEmpty() && !byCharacter ? d.filePath("espeak-ng-data") : QString();
    }
    for (const char* name : { "phontab", "phonindex", "phondata", "intonations" }) {
        const QString f = QDir(espeakDir).filePath(QLatin1String(name));
        if (!hasContent(f)) return f;
    }
    return {};
}
