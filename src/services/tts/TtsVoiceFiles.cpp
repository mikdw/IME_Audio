#include "TtsVoiceFiles.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QtEndian>

namespace {
QByteArray contentOf(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// 断电后常见的是文件还在，内容是空的或全是 0；要查的这几种文件开头 4 字节都不会全是 0
bool hasContent(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return false;
    const QByteArray head = file.read(4);
    return head.size() == 4 && head != QByteArray(4, '\0');
}

// 词典的规则段以这两个字节收尾。后半截没了或成了 0，sherpa 会越界读，时好时崩
bool dictComplete(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) && file.seek(qMax<qint64>(0, file.size() - 2)) && file.readAll() == QByteArray("\x07\0", 2);
}

// phonindex 至少要有多大才够 phontab 用；phontab 自己就不完整时为 -1。
// phontab：开头 4 字节里第一个是表数；每张表 4 字节（第一个是音素数）+ 32 字节表名 + 每个音素 16 字节，
// 其中第 8、9 字节是它在 phonindex 里的位置，以 2 字节为单位。位置超出 phonindex 时 sherpa 会崩溃或死循环
qint64 phonindexSizeNeeded(const QByteArray& phontab)
{
    const auto* p = reinterpret_cast<const uchar*>(phontab.constData());
    if (phontab.size() < 4) return -1;
    qint64 needed = 0;
    qsizetype at = 4;
    for (int table = 0; table < p[0]; ++table) {
        if (at + 36 > phontab.size() || p[at + 4] == 0) return -1;   // 没有表名：后面是断电后补的 0
        const int phonemes = p[at];
        at += 36;
        if (at + phonemes * 16 > phontab.size()) return -1;
        for (int i = 0; i < phonemes; ++i, at += 16) needed = qMax(needed, qint64(qFromLittleEndian<quint16>(p + at + 8)) * 2 + 1);
    }
    return needed;
}
}

TtsVoiceFiles::TtsVoiceFiles(const QString& voiceDir, const QString& voiceId)
    : dir(voiceDir), id(voiceId.isEmpty() ? QDir(voiceDir).dirName() : voiceId)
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
    if (tokens.isEmpty() || !tokensReadable()) return d.filePath("tokens.txt");
    if (!lexicon.isEmpty() && !lexiconReadable()) return lexicon;
    for (const QString& f : QStringList{ model } + ruleFsts) {
        if (!hasContent(f)) return f;
    }
    if (!espeakDir.isEmpty()) return damagedInEspeak();
    // 逐字符发音的音色（coqui、mms）两样都不带，其余的缺了就没法把文字变成音素
    const bool byCharacter = id.startsWith(QLatin1String("vits-coqui-")) || id.startsWith(QLatin1String("vits-mms-"));
    return lexicon.isEmpty() && !byCharacter ? d.filePath("espeak-ng-data") : QString();
}

// 每行是“符号 编号”；符号是空格的那一行只剩编号。只拒绝 sherpa 读到就会结束进程的写法
bool TtsVoiceFiles::tokensReadable() const
{
    const QByteArray content = contentOf(tokens);
    if (content.trimmed().isEmpty() || content.contains('\0')) return false;
    // 用词典的音色允许重复和空行，另外两种（espeak-ng-data、逐字符）不允许；空行在它们看来也是空格
    const bool unique = !espeakDir.isEmpty() || lexicon.isEmpty();
    QSet<QByteArray> seen;
    QList<QByteArray> lines = content.split('\n');
    if (lines.last().isEmpty()) lines.removeLast();   // 最后一个换行之后不算一行
    for (const QByteArray& line : std::as_const(lines)) {
        const QList<QByteArray> fields = line.simplified().split(' ');
        const bool blank = fields.last().isEmpty();
        bool number = false;
        fields.last().toInt(&number);
        if ((!number && !blank) || fields.size() > 2) return false;
        const QByteArray symbol = fields.size() == 2 ? fields.first() : QByteArray(" ");
        if (unique && seen.contains(symbol)) return false;
        seen.insert(symbol);
    }
    return true;
}

// 每行是一个词和它的读法。截断一般只是少几个词；MeloTTS 的读法是几个音素加同样多个声调，凑不成对时 sherpa 会结束进程
bool TtsVoiceFiles::lexiconReadable() const
{
    const QByteArray content = contentOf(lexicon).trimmed();
    if (content.isEmpty() || content.contains('\0')) return false;
    if (!id.startsWith(QLatin1String("vits-melo-"))) return true;
    const QByteArray last = content.mid(content.lastIndexOf('\n') + 1);   // 截断只会伤到最后一行
    return last.simplified().count(' ') % 2 == 0;
}

QString TtsVoiceFiles::damagedInEspeak() const
{
    const QDir d(espeakDir);
    for (const char* name : { "phontab", "phonindex", "phondata", "intonations" }) {
        if (!hasContent(d.filePath(QLatin1String(name)))) return d.filePath(QLatin1String(name));
    }
    const QString phontab = d.filePath("phontab"), phonindex = d.filePath("phonindex");
    const qint64 phonindexNeeded = phonindexSizeNeeded(contentOf(phontab));
    if (phonindexNeeded < 0) return phontab;
    const QByteArray index = contentOf(phonindex);
    if (index.size() < phonindexNeeded || index.contains(QByteArray(64, '\0'))) return phonindex;   // 好文件里没有这么长的一串 0
    for (const QString& dict : d.entryList({ "*_dict" }, QDir::Files)) {
        if (!dictComplete(d.filePath(dict))) return d.filePath(dict);
    }
    // 语言文件缺了、空了不会崩溃，但读不出声音
    bool anyLanguage = false;
    QDirIterator languages(d.filePath("lang"), QDir::Files, QDirIterator::Subdirectories);
    while (languages.hasNext()) {
        const QString f = languages.next();
        if (!hasContent(f)) return f;
        anyLanguage = true;
    }
    return anyLanguage ? QString() : d.filePath("lang");
}
