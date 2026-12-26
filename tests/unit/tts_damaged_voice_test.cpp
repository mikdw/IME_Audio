#include <gtest/gtest.h>

#include <QElapsedTimer>
#include <QTemporaryDir>
#include <memory>

#include "fake_sherpa_tts.h"
#include "pump_until.h"
#include "services/tts/SherpaTtsEngine.h"
#include "services/tts/TtsVoiceFiles.h"
#include "tts_voice_fixture.h"

using namespace TtsFixture;

namespace {
QString damagedIn(const QString& dir, const Files& files)
{
    writeVoice(dir, files);
    const QString bad = TtsVoiceFiles(dir).damaged();
    return bad.isEmpty() ? bad : QDir(dir).relativeFilePath(bad);
}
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
    // 用词典的音色允许重复的符号和空行，真的音色包里就有
    Files repeated = lexiconVoice();
    repeated["tokens.txt"] = kTokens + "a 5\n\n";
    EXPECT_EQ(damagedIn(tmp.filePath("vits-zh-aishell3"), repeated), QString());
}

// 解压用的临时目录、符号链接指向的目录，名字都看不出是哪个音色
TEST(TtsVoiceFilesTest, VoiceIdDoesNotHaveToBeTheDirectoryName)
{
    QTemporaryDir tmp;
    writeVoice(tmp.filePath("staged"), { { "model.onnx", "good model" }, { "tokens.txt", kTokens } });
    EXPECT_EQ(TtsVoiceFiles(tmp.filePath("staged"), "vits-coqui-de-css10").damaged(), QString());
    EXPECT_NE(TtsVoiceFiles(tmp.filePath("staged"), "vits-piper-en_US-amy-medium").damaged(), QString());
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
    for (const QByteArray& tokens : { kTokens.chopped(3), kTokens + "b", kTokens + "b x\n", kTokens + "a b 5\n", QByteArray("\n\n"),
                                      kTokens + "a 5\n", kTokens + "\n", kTokens.chopped(8) + QByteArray(8, '\0') }) {
        Files files = piperVoice();
        files["tokens.txt"] = tokens;
        EXPECT_EQ(damagedIn(tmp.path(), files), QString("tokens.txt")) << tokens.toStdString();
    }
    // 逐字符发音的音色同样不允许重复
    EXPECT_EQ(damagedIn(tmp.filePath("vits-mms-tha"), { { "model.onnx", "good model" }, { "tokens.txt", kTokens + "a 5\n" } }),
              QString("tokens.txt"));
    // 用词典的音色只宽容重复和空行
    Files wide = lexiconVoice();
    wide["tokens.txt"] = kTokens + "a b 5\n";
    EXPECT_EQ(damagedIn(tmp.filePath("vits-zh-aishell3"), wide), QString("tokens.txt"));
}

// MeloTTS 的读法是几个音素加同样多个声调，最后一行凑不成对时 sherpa 直接结束进程；别的词典少半行没有关系
TEST(TtsVoiceFilesTest, FindsUnreadableLexicon)
{
    QTemporaryDir tmp;
    const auto damagedWith = [&tmp](const char* voice, const QByteArray& lexicon) {
        Files files = lexiconVoice();
        files["lexicon.txt"] = lexicon;
        return damagedIn(tmp.filePath(voice), files);
    };
    const QByteArray whole = "hello h e l 7 8 9\nhi h i 7 8\n";
    for (const char* voice : { "vits-melo-tts-en", "vits-zh-aishell3" }) {
        const bool melo = QByteArray(voice).contains("melo");
        EXPECT_EQ(damagedWith(voice, whole), QString()) << voice;
        EXPECT_EQ(damagedWith(voice, whole.chopped(1)), QString()) << voice;
        for (int cut : { 3, 7 }) EXPECT_EQ(damagedWith(voice, whole.chopped(cut)), melo ? QString("lexicon.txt") : QString()) << voice << cut;
        EXPECT_EQ(damagedWith(voice, whole.chopped(5) + QByteArray(5, '\0')), QString("lexicon.txt")) << voice;
        EXPECT_EQ(damagedWith(voice, "\n"), QString("lexicon.txt")) << voice;
    }
}

// 发音数据只有一半时 sherpa 会死循环或崩溃；词典是空的读得不成样子，缺语言文件则读不出声音
TEST(TtsVoiceFilesTest, FindsBrokenPronunciationData)
{
    QTemporaryDir tmp;
    const auto damagedWith = [&tmp](const QString& name, const QByteArray& bytes) {
        Files files = piperVoice();
        files[name] = bytes;
        return damagedIn(tmp.path(), files);
    };
    for (int kept : { 4, 300, 600 })
        EXPECT_EQ(damagedWith("espeak-ng-data/phonindex", phonindex().first(kept)), QString("espeak-ng-data/phonindex")) << kept;
    for (int kept : { 4, 20, 40, 60, 71, 72, 100, 108, 123 })
        EXPECT_EQ(damagedWith("espeak-ng-data/phontab", phontab().first(kept)), QString("espeak-ng-data/phontab")) << kept;
    // 断电后常见的另一种：大小没变，后半截是 0
    EXPECT_EQ(damagedWith("espeak-ng-data/phontab", phontab().first(72) + QByteArray(52, '\0')), QString("espeak-ng-data/phontab"));
    for (int at : { 100, 537 })   // 中间缺一块和尾部缺一块；零星几个 0 是正常内容
        EXPECT_EQ(damagedWith("espeak-ng-data/phonindex", phonindex().replace(at, 64, QByteArray(64, '\0'))), QString("espeak-ng-data/phonindex")) << at;
    EXPECT_EQ(damagedWith("espeak-ng-data/phonindex", phonindex().replace(100, 5, QByteArray(5, '\0'))), QString());
    for (const QByteArray& dict : { QByteArray(), QByteArray("dict"), QByteArray("dict\x07"), QByteArray("dict\0\0", 6) })
        EXPECT_EQ(damagedWith("espeak-ng-data/en_dict", dict), QString("espeak-ng-data/en_dict")) << dict.toHex().toStdString();
    Files noLang = piperVoice();
    noLang.remove("espeak-ng-data/lang/gmw/en");
    EXPECT_EQ(damagedIn(tmp.path(), noLang), QString("espeak-ng-data/lang"));
    ASSERT_TRUE(QDir().mkpath(tmp.filePath("espeak-ng-data/lang/gmw")));   // 目录在，里面没有文件
    EXPECT_EQ(TtsVoiceFiles(tmp.path()).damaged(), tmp.filePath("espeak-ng-data/lang"));
    for (const QByteArray& content : { QByteArray(), QByteArray(12, '\0') })
        EXPECT_EQ(damagedWith("espeak-ng-data/lang/gmw/en", content), QString("espeak-ng-data/lang/gmw/en"));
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

// 音色带的文件都要交给 sherpa：少了词典读不出字，少了读法规则会跳过数字
TEST_F(SherpaTtsEngineTest, HandsAllTheVoiceFilesToSherpa)
{
    writeVoice(dir, lexiconVoice());
    ASSERT_TRUE(speak(7, works));
    FakeTtsFiles given = lastFakeTtsFiles();
    const std::string root = dir.toStdString();
    EXPECT_EQ(given.model, root + "/model.onnx");
    EXPECT_EQ(given.tokens, root + "/tokens.txt");
    EXPECT_EQ(given.lexicon, root + "/lexicon.txt");
    EXPECT_EQ(given.ruleFsts, root + "/date.fst," + root + "/number.fst");
    EXPECT_EQ(given.dataDir, "");

    dir = tmp.filePath("vits-piper-en_US-ryan-medium");
    writeVoice(dir, piperVoice());
    ASSERT_TRUE(speak(8, works));
    given = lastFakeTtsFiles();
    EXPECT_EQ(given.dataDir, dir.toStdString() + "/espeak-ng-data");
    EXPECT_EQ(given.lexicon + given.ruleFsts, "");
}

// 停掉的那一句不管是好是坏都不再出声、不再提示
TEST_F(SherpaTtsEngineTest, CancelledSentencesStaySilent)
{
    writeVoice(dir, piperVoice("half"));
    engine.synthesize({ dir, "hello", 0, 1.0f, 7 });
    engine.synthesize({ dir, "hello", 0, 1.0f, 8 });
    engine.cancel();
    const qsizetype before = damaged.size();
    EXPECT_FALSE(pumpUntil([&] { return damaged.size() > before + 1; }, 300));   // 正在合成的那一句可能已经发出去了
    writeVoice(dir, piperVoice());
    ASSERT_TRUE(speak(9, works));
    EXPECT_EQ(failed.size(), 0);
}

// 交给 sherpa 就会结束整个程序的文件，不能交给它
TEST_F(SherpaTtsEngineTest, UnreadableFilesNeverReachSherpa)
{
    Files files = piperVoice("rejected");   // 真交过去会得到 failed，而不是 voiceDamaged
    files["tokens.txt"] = "";
    writeVoice(dir, files);
    ASSERT_TRUE(speak(7, damaged));
    EXPECT_EQ(failed.size(), 0);
}

// 文件都在、sherpa 却不接受这份配置（例如路径里有它不认的字符）：重新下载音色没有用
TEST_F(SherpaTtsEngineTest, RejectedConfigIsNotADamagedVoice)
{
    writeVoice(dir, piperVoice("rejected"));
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
    writeFile(target + ".new/left-over.fst", "left by a crash while unpacking");
    writePackage(package, piperVoice());

    EXPECT_EQ(TtsVoiceInstaller::unpack(package, target), QString());
    EXPECT_EQ(readFile(target + "/en_US-amy-medium.onnx"), QByteArray("good model"));
    EXPECT_FALSE(QFile::exists(target + "/left-over.fst"));
    EXPECT_EQ(entriesIn(tmp.path()), QStringList{ "vits-piper-en_US-amy-medium" });
}

// 逐字符发音的音色本来就没有词典和 espeak-ng-data，不能在解压时被当成坏包
TEST(TtsVoiceUnpackTest, AcceptsVoicesWithoutPronunciationData)
{
    QTemporaryDir tmp;
    const QString package = tmp.filePath("a.tar.bz2");
    writePackage(package, { { "model.onnx", "good model" }, { "tokens.txt", kTokens } });
    EXPECT_EQ(TtsVoiceInstaller::unpack(package, tmp.filePath("vits-coqui-de-css10")), QString());
    writePackage(package, { { "model.onnx", "good model" }, { "tokens.txt", kTokens } });
    EXPECT_TRUE(TtsVoiceInstaller::unpack(package, tmp.filePath("vits-piper-en_US-amy-medium")).contains("espeak-ng-data"));
}

// 下载不完整、内容不对：原有的不动，也不留下会被当成装好了的目录
TEST(TtsVoiceUnpackTest, BadPackageLeavesNothingBehind)
{
    QTemporaryDir tmp;
    const QString target = tmp.filePath("vits-piper-en_US-amy-medium"), package = tmp.filePath("a.tar.bz2");
    writePackage(package, piperVoice(noise(200000)));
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

class TtsVoiceInstallerTest : public ::testing::Test, protected TempVoices {
protected:
    TtsVoiceInstallerTest()
    {
        installer = std::make_unique<TtsVoiceInstaller>(&nam);
        QObject::connect(installer.get(), &TtsVoiceInstaller::finished, installer.get(),
                         [this](const QString& id, bool ok, const QString& cause) { finished.append({ id, ok, cause }); });
    }

    struct Finished { QString id; bool ok; QString cause; };
    bool waitFinished(int count) { return pumpUntil([&] { return finished.size() >= count; }, 10000); }

    const TtsVoice amy{ "vits-piper-en_US-amy-medium", "en", "Amy", TtsGender::Female };
    const TtsVoice ryan{ "vits-piper-en_US-ryan-medium", "en", "Ryan", TtsGender::Male };
    QList<Finished> finished;
    std::unique_ptr<TtsVoiceInstaller> installer;
};

// 坏了的音色重新算作没下载，界面上才点得到下载；装好之后恢复，没装成还能再点
TEST_F(TtsVoiceInstallerTest, DamagedVoiceCanBeDownloadedAgain)
{
    const QString dir = TtsVoiceInstaller::voiceDir(amy.id);
    ASSERT_TRUE(dir.startsWith(tmp.path()));
    writeVoice(dir, piperVoice("half"));
    EXPECT_FALSE(installer->needsDownload(amy.id));
    EXPECT_TRUE(installer->setDamaged(amy.id, true));
    EXPECT_FALSE(installer->setDamaged(amy.id, true));
    EXPECT_TRUE(installer->needsDownload(amy.id));

    nam.serve(amy.id, "not an archive");
    installer->install(amy);
    ASSERT_TRUE(waitFinished(1));
    EXPECT_FALSE(finished.at(0).ok);
    EXPECT_TRUE(installer->needsDownload(amy.id));

    nam.serve(amy.id, piperVoice());
    installer->install(amy);
    ASSERT_TRUE(waitFinished(2));
    EXPECT_TRUE(finished.at(1).ok) << finished.at(1).cause.toStdString();
    EXPECT_FALSE(installer->needsDownload(amy.id));
    EXPECT_EQ(nam.requests, 2);
    EXPECT_EQ(readFile(dir + "/en_US-amy-medium.onnx"), QByteArray("good model"));
    EXPECT_EQ(entriesIn(tmp.filePath("tts")), QStringList{ amy.id });
}

// 一次装一个：前一个没装成也要接着装下一个，同一个不排两次
TEST_F(TtsVoiceInstallerTest, QueueContinuesAfterAFailure)
{
    nam.serve(amy.id, "not an archive");
    nam.serve(ryan.id, piperVoice());
    installer->install(amy);
    installer->install(ryan);
    installer->install(ryan);
    installer->install(amy);
    EXPECT_TRUE(installer->isPending(amy.id));
    EXPECT_TRUE(installer->isPending(ryan.id));

    ASSERT_TRUE(waitFinished(2));
    EXPECT_EQ(finished.at(0).id, amy.id);
    EXPECT_FALSE(finished.at(0).ok);
    EXPECT_EQ(finished.at(1).id, ryan.id);
    EXPECT_TRUE(finished.at(1).ok) << finished.at(1).cause.toStdString();
    EXPECT_FALSE(installer->isBusy());
    EXPECT_EQ(nam.requests, 2);
}

TEST_F(TtsVoiceInstallerTest, FailedDownloadCanBeRetried)
{
    installer->install(amy);   // 服务器上没有
    ASSERT_TRUE(waitFinished(1));
    EXPECT_FALSE(finished.at(0).ok);
    EXPECT_TRUE(finished.at(0).cause.startsWith(QStringLiteral("下载失败")));
    EXPECT_FALSE(installer->isPending(amy.id));

    nam.serve(amy.id, piperVoice());
    installer->install(amy);
    ASSERT_TRUE(waitFinished(2));
    EXPECT_TRUE(finished.at(1).ok) << finished.at(1).cause.toStdString();
}

// 解压途中退出：等解压线程停下再走，要么整个装好、要么原样不动
TEST_F(TtsVoiceInstallerTest, DestroyedWhileUnpacking)
{
    const QString dir = TtsVoiceInstaller::voiceDir(amy.id);
    writeVoice(dir, piperVoice("old model"));
    const QByteArray model = noise(4 * 1024 * 1024);   // 够解压好一会儿
    nam.serve(amy.id, piperVoice(model));
    installer->install(amy);
    ASSERT_TRUE(pumpUntil([&] { return QFile::exists(dir + ".new"); }, 10000, 0));   // 真的在解了，不只是线程刚启动
    ASSERT_EQ(finished.size(), 0);
    installer.reset();

    const QByteArray left = readFile(dir + "/en_US-amy-medium.onnx");
    EXPECT_TRUE(left == "old model" || left == model);
    EXPECT_FALSE(QFile::exists(dir + ".new"));
    pumpUntil([] { return false; }, 100);
    EXPECT_EQ(finished.size(), 0);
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
