#include <gtest/gtest.h>
#include <QFile>
#include <QSettings>
#include <QTemporaryDir>

#include "config/ConfigManager.h"
#include "services/StreamFallback.h"
#include "sherpa/AutoLanguage.h"

namespace {

AutoLanguage::Input input(const QString& pair, const QString& tag, const QString& general,
                          const QString& special = {})
{
    AutoLanguage::Input in;
    in.pair = pair;
    in.senseVoiceTag = tag;
    in.senseVoiceText = general;
    in.specialText = special;
    in.seconds = 2.0;
    return in;
}

const QString kZh = QStringLiteral("<|zh|>");
const QString kEn = QStringLiteral("<|en|>");

}

// 判定和得分必须与拟合参数时的 Python 参考实现逐条一致。只比判定不够：多数词和系数单独改掉都不会翻转结论，得分会变
TEST(AutoLanguageTest, MatchesReferenceImplementationOnRecordedCases) {
    QFile file(QStringLiteral(IME_AUDIO_TEST_DATA_DIR "/auto_language_cases.tsv"));
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    int cases = 0;
    while (!file.atEnd()) {
        QString line = QString::fromUtf8(file.readLine());
        while (line.endsWith(u'\n') || line.endsWith(u'\r')) line.chop(1);
        if (line.isEmpty() || line.startsWith(u'#')) continue;
        const QStringList c = line.split(u'\t');
        ASSERT_EQ(c.size(), 10) << line.toStdString();

        AutoLanguage::Input in = input(c[0], c[1], c[3], c[4]);
        in.seconds = c[2].toDouble();
        in.meanLogProb = c[5].toDouble();
        in.tokenCount = c[6].toInt();
        const AutoLanguage::Decision d = AutoLanguage::decide(in);

        const QString expected = c[7] == QLatin1String("own") ? c[0] : c[7];
        EXPECT_EQ(d.language, expected) << line.toStdString();
        EXPECT_NEAR(d.score, c[9].toDouble(), 0.001) << line.toStdString();
        // 外语用专用模型的文字，中文和英语用 SenseVoice 的
        EXPECT_EQ(d.text, expected == c[0] ? c[4] : c[3]) << line.toStdString();
        ++cases;
    }
    EXPECT_EQ(cases, 168);
}

TEST(AutoLanguageTest, NothingHeardGivesNoLanguage) {
    for (const QString pair : { "en", "tl", "hi" }) {
        const auto d = AutoLanguage::decide(input(pair, kEn, QStringLiteral("。"), QStringLiteral(" . ")));
        EXPECT_TRUE(d.language.isEmpty()) << pair.toStdString();
        EXPECT_TRUE(d.text.isEmpty()) << pair.toStdString();
    }
    EXPECT_TRUE(AutoLanguage::decide(input("", kEn, "hello")).language.isEmpty());
}

TEST(AutoLanguageTest, EnglishPairUsesTagThenScript) {
    EXPECT_EQ(AutoLanguage::decide(input("en", kZh, "OK")).language, "zh");
    EXPECT_EQ(AutoLanguage::decide(input("en", QStringLiteral("<|yue|>"), "OK")).language, "zh");
    EXPECT_EQ(AutoLanguage::decide(input("en", QStringLiteral("<|ja|>"), QStringLiteral("我们用 Python 写代码"))).language, "zh");
    const auto d = AutoLanguage::decide(input("en", kEn, "we said 好 to them", "ignored"));
    EXPECT_EQ(d.language, "en");
    EXPECT_EQ(d.text, "we said 好 to them");
}

TEST(AutoLanguageTest, EmptyTextFallsBackToTheOtherRecognizer) {
    // 判为外语但专用模型没出字：按标签取 zh / en，文字用 SenseVoice 的
    auto d = AutoLanguage::decide(input("tl", kEn, "H.", ""));
    EXPECT_EQ(d.language, "en");
    EXPECT_EQ(d.text, "H.");
    d = AutoLanguage::decide(input("hi", kZh, QStringLiteral("x y"), ""));
    EXPECT_EQ(d.language, "zh");
    EXPECT_EQ(d.text, "x y");
    // SenseVoice 没出字：用专用模型的文字和组合里的外语
    d = AutoLanguage::decide(input("tl", kZh, "", "kahit na tatlong"));
    EXPECT_EQ(d.language, "tl");
    EXPECT_EQ(d.text, "kahit na tatlong");
    d = AutoLanguage::decide(input("hi", kEn, "", QStringLiteral("है")));
    EXPECT_EQ(d.language, "hi");
    EXPECT_EQ(d.text, QStringLiteral("है"));
}

TEST(AutoLanguageTest, ModelsForEachPair) {
    EXPECT_EQ(AutoLanguage::modelsFor("en").size(), 1);
    EXPECT_TRUE(AutoLanguage::modelsFor("tl").value(1).contains("stt_tl_fastconformer"));
    EXPECT_EQ(AutoLanguage::modelsFor("hi").value(1), "parismitaglobalsolutions/indicconformer-sherpa-onnx@hi");
    EXPECT_EQ(AutoLanguage::modelsFor("hi").value(0), AutoLanguage::modelsFor("en").value(0));
    // 下载前要告诉用户多大：每个会被下载的模型都得有大小
    for (const char* pair : { "en", "tl", "hi" })
        for (const QString& repoId : AutoLanguage::modelsFor(pair))
            EXPECT_GT(AutoLanguage::downloadSizeMb(repoId), 0) << repoId.toStdString();
    // 实际下载到的文件大小
    EXPECT_EQ(AutoLanguage::downloadSizeMb(AutoLanguage::modelsFor("tl").value(0)), 240);
    EXPECT_EQ(AutoLanguage::downloadSizeMb(AutoLanguage::modelsFor("tl").value(1)), 477);
    EXPECT_EQ(AutoLanguage::downloadSizeMb(AutoLanguage::modelsFor("hi").value(1)), 198);
    EXPECT_TRUE(AutoLanguage::modelsFor("fr").isEmpty());
}

TEST(AutoLanguageTest, LogProbsAreAccumulatedAcrossResults) {
    double sum = 0;
    int count = 0;
    AutoLanguage::addLogProbs(R"({"text":"a","ys_log_probs":[-0.5,-0.25]})", &sum, &count);
    AutoLanguage::addLogProbs(R"({"text":"b"})", &sum, &count);
    AutoLanguage::addLogProbs(R"({"ys_log_probs":[-1.0]})", &sum, &count);
    EXPECT_DOUBLE_EQ(sum, -1.75);
    EXPECT_EQ(count, 3);
}

TEST(AutoLanguageTest, StreamFallbackOnlyForEnglishPair) {
    EXPECT_TRUE(StreamFallback::allowed(AsrBackendKind::Sherpa, false));
    EXPECT_TRUE(StreamFallback::allowed(AsrBackendKind::Sherpa, false, "en"));
    EXPECT_FALSE(StreamFallback::allowed(AsrBackendKind::Sherpa, false, "tl"));
    EXPECT_FALSE(StreamFallback::allowed(AsrBackendKind::Sherpa, false, "hi"));
    EXPECT_EQ(AutoLanguage::scriptLanguage(QStringLiteral("今天天气不错")), "zh");
    EXPECT_EQ(AutoLanguage::scriptLanguage("nice to meet you"), "en");
}

TEST(AutoLanguageConfigTest, SilenceAndContinuousAreOverriddenOnlyWhenActive) {
    AppConfig c;
    c.audio.silenceTimeoutMs = 800;
    c.continuousMode = false;
    EXPECT_FALSE(c.autoLanguageActive());
    EXPECT_EQ(c.effectiveSilenceTimeoutMs(), 800);
    EXPECT_FALSE(c.effectiveContinuousMode());

    c.sherpa.autoLanguage = "tl";
    EXPECT_TRUE(c.autoLanguageActive());
    EXPECT_EQ(c.effectiveSilenceTimeoutMs(), 500);
    EXPECT_TRUE(c.effectiveContinuousMode());
    c.audio.silenceTimeoutMs = 300;   // 用户设得更短时照用户的
    EXPECT_EQ(c.effectiveSilenceTimeoutMs(), 300);

    c.backend = AsrBackendKind::Groq;
    c.audio.silenceTimeoutMs = 800;
    EXPECT_FALSE(c.autoLanguageActive());
    EXPECT_EQ(c.effectiveSilenceTimeoutMs(), 800);
    EXPECT_FALSE(c.effectiveContinuousMode());

    c.backend = AsrBackendKind::Sherpa;
    c.sherpa.autoLanguage = "fr";
    EXPECT_FALSE(c.autoLanguageActive());
}

TEST(AutoLanguageConfigTest, StoredUnderLiveTranscriptAndUnknownValueIsOff) {
    QTemporaryDir dir;
    const QString oldPath = ConfigManager::configFilePath();
    ConfigManager::setConfigFilePath(dir.filePath("auto.ini"));

    ConfigManager writer;
    writer.config().sherpa.autoLanguage = "hi";
    ASSERT_TRUE(writer.save());
    EXPECT_EQ(QSettings(ConfigManager::configFilePath(), QSettings::IniFormat).value("liveTranscript/autoLanguage").toString(), "hi");
    ConfigManager reader;
    reader.load();
    EXPECT_EQ(reader.config().sherpa.autoLanguage, "hi");

    QSettings(ConfigManager::configFilePath(), QSettings::IniFormat).setValue("liveTranscript/autoLanguage", "fr");
    reader.load();
    EXPECT_TRUE(reader.config().sherpa.autoLanguage.isEmpty());

    ConfigManager::setConfigFilePath(oldPath);
}

// SenseVoice 偶尔把中文短句标成日语、韩语。全是汉字才算中文，夹着假名的是没听懂的外语
TEST(AutoLanguageTest, ChineseMislabelledAsJapaneseIsStillChinese) {
    for (const QString pair : { "tl", "hi" }) {
        const auto d = AutoLanguage::decide(input(pair, QStringLiteral("<|ja|>"), QStringLiteral("对对对，我们明天上午去开会。"), "do"));
        EXPECT_EQ(d.language, "zh") << pair.toStdString();
        EXPECT_EQ(AutoLanguage::decide(input(pair, QStringLiteral("<|ko|>"), QStringLiteral("我们明天上午去开会。"))).language, "zh");
    }
    // 只听出数字、一个汉字都没有时不能当成中文
    EXPECT_EQ(AutoLanguage::decide(input("tl", QStringLiteral("<|ja|>"), "7.")).language, "en");
    AutoLanguage::Input in = input("tl", QStringLiteral("<|ja|>"), QStringLiteral("暗ピなから容人な。"), "ang pinakalayunin ng activities");
    in.meanLogProb = -0.1;
    in.tokenCount = 8;
    EXPECT_EQ(AutoLanguage::decide(in).language, "tl");
}
