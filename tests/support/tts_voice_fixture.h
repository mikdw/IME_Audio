#pragma once
// 朗读测试共用：造音色目录和音色压缩包，把下载改成读本地文件
#include <gtest/gtest.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QTemporaryDir>
#include <archive.h>
#include <archive_entry.h>

#include "services/tts/TtsVoiceInstaller.h"

namespace TtsFixture {
using Files = QMap<QString, QByteArray>;

inline const QByteArray kTokens = "_ 0\n^ 1\n  2\na 3\n\xe1\xb5\xbb 4\n";   // 第三行是空格这个符号，只剩编号

// 两张表，三个音素；最后一个在 phonindex 的第 300 个 2 字节处，一个字节放不下
inline QByteArray phontab()
{
    QByteArray bytes("\2\0\0\0", 4);
    const auto table = [&bytes](const char* name, const QList<int>& positions) {
        bytes += QByteArray(1, char(positions.size())) + QByteArray(3, '\0') + QByteArray(name).leftJustified(32, '\0');
        for (int at : positions) {
            QByteArray phoneme(16, '\0');
            phoneme[8] = char(at & 0xff);
            phoneme[9] = char(at >> 8);
            bytes += phoneme;
        }
    };
    table("base", { 0, 3 });
    table("en", { 300 });
    return bytes;
}

// 刚好够上面用
inline QByteArray phonindex() { return QByteArray(601, 'i'); }

inline Files piperVoice(const QByteArray& model = "good model")
{
    return { { "en_US-amy-medium.onnx", model }, { "tokens.txt", kTokens },
             { "espeak-ng-data/phontab", phontab() }, { "espeak-ng-data/phonindex", phonindex() },
             { "espeak-ng-data/phondata", "phondata" }, { "espeak-ng-data/intonations", "intonations" },
             { "espeak-ng-data/en_dict", QByteArray("dict\x07\0", 6) }, { "espeak-ng-data/lang/gmw/en", "name English" } };
}

inline Files lexiconVoice()
{
    return { { "model.onnx", "good model" }, { "tokens.txt", kTokens }, { "lexicon.txt", "a a\n" },
             { "date.fst", "rule" }, { "number.fst", "rule" } };
}

inline void writeFile(const QString& path, const QByteArray& bytes)
{
    ASSERT_TRUE(QDir().mkpath(QFileInfo(path).absolutePath()));
    QFile f(path);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    ASSERT_EQ(f.write(bytes), bytes.size());
}

inline void writeVoice(const QString& dir, const Files& files)
{
    QDir(dir).removeRecursively();
    for (auto it = files.cbegin(); it != files.cend(); ++it) writeFile(dir + '/' + it.key(), it.value());
}

inline QByteArray readFile(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

// 与发布的音色包一样：外面套一层目录，bzip2 压缩
inline void writePackage(const QString& path, const Files& files)
{
    archive* a = archive_write_new();
    archive_write_set_format_pax_restricted(a);
    archive_write_add_filter_bzip2(a);
    ASSERT_EQ(archive_write_open_filename(a, QFile::encodeName(path).constData()), ARCHIVE_OK);
    for (auto it = files.cbegin(); it != files.cend(); ++it) {
        archive_entry* e = archive_entry_new();
        archive_entry_set_pathname(e, ("voice/" + it.key()).toUtf8().constData());
        archive_entry_set_size(e, it.value().size());
        archive_entry_set_filetype(e, AE_IFREG);
        archive_entry_set_perm(e, 0644);
        archive_write_header(a, e);
        archive_write_data(a, it.value().constData(), size_t(it.value().size()));
        archive_entry_free(e);
    }
    archive_write_free(a);
}

inline QStringList entriesIn(const QString& dir)
{
    return QDir(dir).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden);
}

// 压不动的内容：压缩包够大，截断的位置才落在模型中间，解压也才需要一点时间
inline QByteArray noise(int size)
{
    QByteArray bytes(size, '\0');
    quint32 x = 1;
    for (char& c : bytes) { x = x * 1664525u + 1013904223u; c = char(x >> 24); }
    return bytes;
}

// 不联网：下载请求改成读 dir 里同名的文件，没有这个文件就是下载失败
class LocalNam : public QNetworkAccessManager {
public:
    QString dir;
    int requests = 0;

    void serve(const QString& voiceId, const QByteArray& package) { writeFile(dir + '/' + voiceId + ".tar.bz2", package); }
    void serve(const QString& voiceId, const Files& files) { writePackage(dir + '/' + voiceId + ".tar.bz2", files); }

protected:
    QNetworkReply* createRequest(Operation op, const QNetworkRequest& request, QIODevice* data) override
    {
        ++requests;
        return QNetworkAccessManager::createRequest(op, QNetworkRequest(QUrl::fromLocalFile(dir + '/' + request.url().fileName())), data);
    }
};

// 音色目录换成临时的，不碰用户装好的音色
struct TempVoices {
    TempVoices()
    {
        nam.dir = tmp.filePath("remote");
        QDir().mkpath(nam.dir);
        TtsVoiceInstaller::setVoicesRoot(tmp.filePath("tts"));
    }
    ~TempVoices() { TtsVoiceInstaller::setVoicesRoot({}); }

    QTemporaryDir tmp;
    LocalNam nam;
};
}
