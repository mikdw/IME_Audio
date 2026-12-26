#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QTemporaryDir>
#include <archive.h>
#include <archive_entry.h>
#include <memory>

#include "pump_until.h"
#include "services/tts/SherpaTtsEngine.h"
#include "services/tts/TtsVoiceFiles.h"
#include "services/tts/TtsVoiceInstaller.h"

namespace {
using Files = QMap<QString, QByteArray>;

const QByteArray kTokens = "_ 0\n^ 1\n  2\na 3\n\xe1\xb5\xbb 4\n";   // 第三行是空格这个符号，只剩编号

Files piperVoice(const QByteArray& model = "good model")
{
    return { { "en_US-amy-medium.onnx", model }, { "tokens.txt", kTokens },
             { "espeak-ng-data/phontab", "phontab" }, { "espeak-ng-data/phonindex", "phonindex" },
             { "espeak-ng-data/phondata", "phondata" }, { "espeak-ng-data/intonations", "intonations" },
             { "espeak-ng-data/en_dict", "dict" } };
}

Files lexiconVoice()
{
    return { { "model.onnx", "good model" }, { "tokens.txt", kTokens }, { "lexicon.txt", "a a\n" }, { "number.fst", "rule" } };
}

void writeFile(const QString& path, const QByteArray& bytes)
{
    ASSERT_TRUE(QDir().mkpath(QFileInfo(path).absolutePath()));
    QFile f(path);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    ASSERT_EQ(f.write(bytes), bytes.size());
}

void writeVoice(const QString& dir, const Files& files)
{
    QDir(dir).removeRecursively();
    for (auto it = files.cbegin(); it != files.cend(); ++it) writeFile(dir + '/' + it.key(), it.value());
}

QByteArray readFile(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

QString damagedIn(const QString& dir, const Files& files)
{
    writeVoice(dir, files);
    const QString bad = TtsVoiceFiles(dir).damaged();
    return bad.isEmpty() ? bad : QDir(dir).relativeFilePath(bad);
}

// 与发布的音色包一样：外面套一层目录，bzip2 压缩
void writePackage(const QString& path, const Files& files)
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

QStringList entriesIn(const QString& dir)
{
    return QDir(dir).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden);
}

// 把下载请求改成读本地文件，不联网
class LocalNam : public QNetworkAccessManager {
public:
    QString file;
    int requests = 0;

protected:
    QNetworkReply* createRequest(Operation op, const QNetworkRequest&, QIODevice* data) override
    {
        ++requests;
        return QNetworkAccessManager::createRequest(op, QNetworkRequest(QUrl::fromLocalFile(file)), data);
    }
};
}

TEST(TtsVoiceFilesTest, GoodVoicesPass)
{
    QTemporaryDir tmp;
    EXPECT_EQ(damagedIn(tmp.filePath("vits-piper-en_US-amy-medium"), piperVoice()), QString());
    EXPECT_EQ(damagedIn(tmp.filePath("vits-zh-aishell3"), lexiconVoice()), QString());
    // 逐字符发音的音色没有 espeak-ng-data，也没有词典
    for (const char* name : { "vits-coqui-bg-cv", "vits-mms-tha" })
        EXPECT_EQ(damagedIn(tmp.filePath(name), { { "model.onnx", "good model" }, { "tokens.txt", kTokens } }), QString()) << name;
    // Windows 换行
    Files crlf = piperVoice();
    crlf["tokens.txt"].replace("\n", "\r\n");
    EXPECT_EQ(damagedIn(tmp.filePath("vits-piper-crlf"), crlf), QString());
}

// 部分包里的 int8 模型只是占位的空文件，用不到它，不能因此说整个音色坏了
TEST(TtsVoiceFilesTest, IgnoresThePlaceholderInt8Model)
{
    QTemporaryDir tmp;
    Files files = piperVoice();
    files["a.int8.onnx"] = "";
    EXPECT_EQ(damagedIn(tmp.path(), files), QString());
    EXPECT_TRUE(TtsVoiceFiles(tmp.path()).model.endsWith("en_US-amy-medium.onnx"));
}

TEST(TtsVoiceFilesTest, FindsMissingEmptyAndZeroedFiles)
{
    QTemporaryDir tmp;
    const QString dir = tmp.filePath("vits-piper-en_US-amy-medium");
    for (const QString& name : { "en_US-amy-medium.onnx", "tokens.txt", "espeak-ng-data/phontab", "espeak-ng-data/phonindex",
                                 "espeak-ng-data/phondata", "espeak-ng-data/intonations" }) {
        Files files = piperVoice();
        const qsizetype size = files[name].size();
        files[name] = "";
        EXPECT_EQ(damagedIn(dir, files), name);
        files[name] = QByteArray(size, '\0');
        EXPECT_EQ(damagedIn(dir, files), name);
        files.remove(name);
        EXPECT_EQ(damagedIn(dir, files), name.endsWith("onnx") ? QString("*.onnx") : name);
    }
    for (const QString& name : { "lexicon.txt", "number.fst" }) {
        Files files = lexiconVoice();
        files[name] = "";
        EXPECT_EQ(damagedIn(tmp.filePath("vits-zh-aishell3"), files), name);
    }
    // 发音数据整个没有
    EXPECT_EQ(damagedIn(dir, { { "model.onnx", "good model" }, { "tokens.txt", kTokens } }), QString("espeak-ng-data"));
}

// 音素表读不下去时 sherpa 直接结束进程
TEST(TtsVoiceFilesTest, FindsUnreadableTokens)
{
    QTemporaryDir tmp;
    for (const QByteArray& tokens : { kTokens.chopped(3), kTokens + "b", kTokens + "b x\n", kTokens + "a b 5\n", QByteArray("\n\n") }) {
        Files files = piperVoice();
        files["tokens.txt"] = tokens;
        EXPECT_EQ(damagedIn(tmp.path(), files), QString("tokens.txt")) << tokens.toStdString();
    }
}

class SherpaTtsEngineTest : public ::testing::Test {
protected:
    SherpaTtsEngineTest() : dir(tmp.filePath("vits-piper-en_US-amy-medium"))
    {
        // 信号从合成线程发出：以 engine 为接收者，排队回到本线程再记
        QObject::connect(&engine, &SherpaTtsEngine::voiceDamaged, &engine,
                         [this](qint64 tag, const QString& voiceDir) { damaged.append({ tag, voiceDir }); });
        QObject::connect(&engine, &SherpaTtsEngine::failed, &engine,
                         [this](qint64 tag, const QString& cause) { failed.append({ tag, cause }); });
        QObject::connect(&engine, &SherpaTtsEngine::voiceWorks, &engine,
                         [this](const QString& voiceDir) { works.append({ -1, voiceDir }); });
    }

    using Signals = QList<std::pair<qint64, QString>>;
    bool speak(qint64 tag, const Signals& expected)
    {
        const qsizetype before = expected.size();
        engine.synthesize({ dir, "hello", 0, 1.0f, tag });
        return pumpUntil([&] { return expected.size() > before; }, 5000);
    }

    QTemporaryDir tmp;
    QString dir;
    Signals damaged, failed, works;
    SherpaTtsEngine engine;   // 最后声明、最先析构：等合成线程结束后上面几项才没
};

// 模型被截断时创建接口抛异常：不能中止程序，换上好文件后不用重启就能读
TEST_F(SherpaTtsEngineTest, ExceptionWhileLoadingIsReportedAndRecoverable)
{
    writeVoice(dir, piperVoice("half"));
    ASSERT_TRUE(speak(7, damaged));
    EXPECT_EQ(damaged.first().first, 7);
    EXPECT_EQ(damaged.first().second, dir);
    EXPECT_EQ(works.size(), 0);

    writeVoice(dir, piperVoice());
    ASSERT_TRUE(speak(8, works));
    EXPECT_EQ(damaged.size(), 1);
    EXPECT_EQ(failed.size(), 0);
}

// 能加载、一合成就抛异常：坏的那个不能留在内存里，不然重新下载之后读的还是它
TEST_F(SherpaTtsEngineTest, ExceptionWhileSpeakingIsReportedAndRecoverable)
{
    writeVoice(dir, piperVoice("bad at run"));
    ASSERT_TRUE(speak(7, damaged));
    EXPECT_EQ(damaged.first().first, 7);

    writeVoice(dir, piperVoice());
    ASSERT_TRUE(speak(8, works));
    EXPECT_EQ(damaged.size(), 1);
    EXPECT_EQ(failed.size(), 0);
}

// 交给 sherpa 就会结束整个程序的文件，不能交给它
TEST_F(SherpaTtsEngineTest, UnreadableFilesNeverReachSherpa)
{
    Files files = piperVoice("no tts");   // 真交过去会得到 failed，而不是 voiceDamaged
    files["tokens.txt"] = "";
    writeVoice(dir, files);
    ASSERT_TRUE(speak(7, damaged));
    EXPECT_EQ(failed.size(), 0);
}

// 运行库不含语音合成时，重新下载音色没有用
TEST_F(SherpaTtsEngineTest, RuntimeWithoutTtsIsNotADamagedVoice)
{
    writeVoice(dir, piperVoice("no tts"));
    ASSERT_TRUE(speak(7, failed));
    EXPECT_EQ(damaged.size(), 0);
    EXPECT_FALSE(failed.first().second.contains(QStringLiteral("下载")));
}

TEST(TtsVoiceUnpackTest, ReplacesADamagedVoice)
{
    QTemporaryDir tmp;
    const QString target = tmp.filePath("vits-piper-en_US-amy-medium"), package = tmp.filePath("a.tar.bz2");
    writeVoice(target, piperVoice("half"));
    writeFile(target + "/left-over.fst", "from the old voice");
    writeFile(target + ".partial/tokens.txt", "left by an older version");
    writePackage(package, piperVoice());

    EXPECT_EQ(TtsVoiceInstaller::unpack(package, target), QString());
    EXPECT_EQ(readFile(target + "/en_US-amy-medium.onnx"), QByteArray("good model"));
    EXPECT_FALSE(QFile::exists(target + "/left-over.fst"));
    EXPECT_EQ(entriesIn(tmp.path()), QStringList{ "vits-piper-en_US-amy-medium" });
}

// 下载不完整、内容不对：原有的不动，也不留下会被当成装好了的目录
TEST(TtsVoiceUnpackTest, BadPackageLeavesNothingBehind)
{
    QTemporaryDir tmp;
    const QString target = tmp.filePath("vits-piper-en_US-amy-medium"), package = tmp.filePath("a.tar.bz2");
    QByteArray noise;   // 压不动的内容，截断的位置才落在模型中间
    for (quint32 i = 0, x = 1; i < 200000; ++i) { x = x * 1664525u + 1013904223u; noise.append(char(x >> 24)); }
    Files big = piperVoice(noise);
    writePackage(package, big);
    const QByteArray whole = readFile(package);

    QList<QByteArray> packages{ "", "<html>404</html>" };
    for (int tenth = 1; tenth < 10; ++tenth) packages << whole.left(whole.size() * tenth / 10);
    for (const char* name : { "tokens.txt", "espeak-ng-data/phontab" }) {
        Files files = piperVoice();
        files.remove(name);
        writePackage(package, files);
        packages << readFile(package);
    }
    for (bool installed : { false, true }) {
        if (installed) writeVoice(target, piperVoice("old model"));
        for (const QByteArray& bytes : std::as_const(packages)) {
            writeFile(package, bytes);
            EXPECT_NE(TtsVoiceInstaller::unpack(package, target), QString()) << bytes.size();
            EXPECT_EQ(entriesIn(tmp.path()), installed ? QStringList{ "vits-piper-en_US-amy-medium" } : QStringList{}) << bytes.size();
            if (installed) EXPECT_EQ(readFile(target + "/en_US-amy-medium.onnx"), QByteArray("old model"));
        }
    }
}

// 只少了结尾几个字节时内容可能已经全在：算成功也行，但算成功就必须是完整的
TEST(TtsVoiceUnpackTest, PackageCutNearTheEndIsNeverHalfInstalled)
{
    QTemporaryDir tmp;
    const QString target = tmp.filePath("vits-piper-en_US-amy-medium"), package = tmp.filePath("a.tar.bz2");
    const Files files = piperVoice(QByteArray(3000, 'm'));
    writePackage(package, files);
    const QByteArray whole = readFile(package);
    int installed = 0;
    for (qsizetype cut = 0; cut < whole.size(); cut += cut < 40 ? 1 : 16) {
        QDir(target).removeRecursively();
        writeFile(package, whole.chopped(cut));
        if (!TtsVoiceInstaller::unpack(package, target).isEmpty()) {
            EXPECT_EQ(entriesIn(tmp.path()), QStringList{}) << cut;
            continue;
        }
        ++installed;
        for (auto it = files.cbegin(); it != files.cend(); ++it) EXPECT_EQ(readFile(target + '/' + it.key()), it.value()) << cut;
    }
    EXPECT_GE(installed, 1);   // 完整的那份
}

// 坏了的音色重新算作没下载，界面上才点得到下载；装好之后恢复，没装成还能再点
TEST(TtsVoiceInstallerTest, DamagedVoiceCanBeDownloadedAgain)
{
    // 安装位置是固定的，用一个不会和真音色重名、测试完自动删掉的目录
    const QString root = QFileInfo(TtsVoiceInstaller::voiceDir("x")).absolutePath();
    const bool hadRoot = QDir(root).exists();
    ASSERT_TRUE(QDir().mkpath(root));
    {
        QTemporaryDir installed(root + "/vits-piper-test-XXXXXX"), tmp;
        ASSERT_TRUE(installed.isValid());
        const TtsVoice voice{ QDir(installed.path()).dirName(), "en", "Test", TtsGender::Unknown };
        writeVoice(installed.path(), piperVoice("half"));

        LocalNam nam;
        TtsVoiceInstaller installer(&nam);
        QList<std::pair<bool, QString>> finished;
        QObject::connect(&installer, &TtsVoiceInstaller::finished, &installer,
                         [&finished](const QString&, bool ok, const QString& cause) { finished.append({ ok, cause }); });
        EXPECT_FALSE(installer.needsDownload(voice.id));
        EXPECT_TRUE(installer.setDamaged(voice.id, true));
        EXPECT_FALSE(installer.setDamaged(voice.id, true));
        EXPECT_TRUE(installer.needsDownload(voice.id));

        nam.file = tmp.filePath("bad.tar.bz2");
        writeFile(nam.file, "not an archive");
        installer.install(voice);
        ASSERT_TRUE(pumpUntil([&] { return finished.size() == 1; }, 5000));
        EXPECT_FALSE(finished.at(0).first);
        EXPECT_TRUE(installer.needsDownload(voice.id));

        nam.file = tmp.filePath("good.tar.bz2");
        writePackage(nam.file, piperVoice());
        installer.install(voice);
        ASSERT_TRUE(pumpUntil([&] { return finished.size() == 2; }, 5000));
        EXPECT_TRUE(finished.at(1).first) << finished.at(1).second.toStdString();
        EXPECT_FALSE(installer.needsDownload(voice.id));
        EXPECT_EQ(nam.requests, 2);
        EXPECT_EQ(readFile(installed.path() + "/en_US-amy-medium.onnx"), QByteArray("good model"));
        EXPECT_FALSE(QFile::exists(installed.path() + ".tar.bz2"));
    }
    if (!hadRoot) QDir().rmdir(root);
}

TEST(TtsDamagedCauseTest, SaysWhichVoiceAndHowToDownloadAgain)
{
    const TtsVoice voice{ "vits-piper-hi_IN-rohan-medium", "hi", "Rohan", TtsGender::Male };
    const QString listed = TtsVoices::damagedCause(voice);
    for (const QString& part : { QStringLiteral("音色 Rohan"), QStringLiteral("可能已损坏"), QStringLiteral("识别和翻译不受影响"),
                                 QStringLiteral("“语音设置”页"), QStringLiteral("下载图标") })
        EXPECT_TRUE(listed.contains(part)) << qPrintable(part);
    EXPECT_FALSE(listed.contains(QStringLiteral("目标语言")));
    // 音色列表只列当前语言的
    EXPECT_TRUE(TtsVoices::damagedCause(voice, QStringLiteral("印地语 (hi)")).contains(QStringLiteral("先把翻译的目标语言换成“印地语 (hi)”")));
}
