#include <gtest/gtest.h>
#include <QNetworkAccessManager>

#include "config/AppConfig.h"
#include "services/TextPolishService.h"
#include "services/TranscriptionService.h"
#include "services/TranslationService.h"
#include "services/textpolish/TextPolishProvider.h"
#include "translation/ITranslationBackend.h"
#include "../support/pump_until.h"

// 自动识别语言模式下 TranscriptionService 的逐句翻译。识别器和翻译引擎用假实现，服务本身是真代码
namespace {

class FakeRecognizer : public ISherpaRecognizer {
public:
    bool reloadModel(const AppConfig&) override { return false; }
    void loadModelAsync(const AppConfig&, bool) override {}
    bool isModelLoaded() const override { return true; }
    void pauseIdleTimer() override {}
    void resumeIdleTimer() override {}
    void transcribeAsync(const QByteArray&, int, std::optional<QString>) override {}
    bool supportsUtteranceHotwords() const override { return false; }
    void hear(const QString& text, const QString& language) { emit utteranceTranscribed(true, text, {}, language); }
    void fail() { emit utteranceTranscribed(false, {}, "boom", {}); }
    void unload() { emit idleUnloaded(); }
};

struct Request {
    QString input;
    QString target;
    QString spoken;
    bool translateOnly = false;
    TextPolishProvider::ResultCallback done;
};

class DeferredProvider : public TextPolishProvider {
public:
    explicit DeferredProvider(QList<Request>& log) : m_log(log) {}
    bool supports(const TextPolishService::RequestParams&) const override { return true; }
    void polish(const QString& in, const TextPolishService::RequestParams& p,
                QNetworkAccessManager*, ResultCallback done) override {
        m_log << Request{ in, p.targetLang, p.spokenLanguage, p.translateOnly, std::move(done) };
    }
private:
    QList<Request>& m_log;
};

class CountingBackend : public ITranslationBackend {
public:
    void translate(qint64 id, const QString&, const QString& from, const QString& to) override {
        ++calls;
        pairs << from + ">" + to;
        emit translated(id, true, "local", {});
    }
    bool isAvailable(const QString&, const QString&) const override { return true; }
    int calls = 0;
    QStringList pairs;
};

class AutoTranslationTest : public ::testing::Test {
protected:
    void SetUp() override {
        config.sherpa.autoLanguage = "tl";
        config.sherpa.languageModel = "Japanese";
        config.polish.engine = AiEngine::Gemini;
        config.polish.editCurrent().key = "k";
        config.polish.editCurrent().model = "m";
        // 全局设置故意与自动模式要做的相反：都不该起作用
        config.polish.translateEnabled = false;
        config.polish.targetLang = QStringLiteral("日文");
        config.polish.enableAiEnhancement = true;

        polish.setProviderFactoryForTest([this](const TextPolishService::RequestParams&) {
            return std::make_unique<DeferredProvider>(requests);
        });
        service.setGlossaryProvider([this](const QString& source, const QString& target) {
            glossaryAsked << source + ">" + target;
            return QList<QPair<QString, QString>>{};
        });
        QObject::connect(&service, &ITranscription::transcriptionPending,
                         [this](quint64, const QString& source, const QString& language) {
                             pending << source + "|" + language;
                         });
        QObject::connect(&service, &ITranscription::transcriptionTranslated,
                         [this](quint64, const QString& source, const QString& text, const QString& language) {
                             translated << source + "|" + text + "|" + language;
                         });
        QObject::connect(&service, &ITranscription::transcriptionFinished,
                         [this](bool ok, const QString&, const QString& text, const QString&) {
                             finished << (ok ? text : QStringLiteral("<failed>"));
                         });
        QObject::connect(&service, &TranscriptionService::translationFailed,
                         [this](const QString&) { ++translationFailures; });
        QObject::connect(&service, &TranscriptionService::enhancementFailed,
                         [this](const QString&, bool) { ++enhancementFailures; });
    }

    // 声道填 2 跳过音量归一化，提交就是同步的
    void speak() { service.transcribe(QByteArray(320, 1), 16000, 2, 16); }
    void hear(const QString& text, const QString& language) {
        speak();
        recognizer.hear(text, language);
    }
    void reply(int i, const QString& text) { requests[i].done(true, text, {}); }
    void failRequest(int i) { requests[i].done(false, {}, "boom"); }

    AppConfig config;
    QNetworkAccessManager network;
    FakeRecognizer recognizer;
    TextPolishService polish{ &network };
    CountingBackend backend;
    TranslationService local{ &backend };
    TranscriptionService service{ &network, &recognizer, &polish, &local, config };
    QList<Request> requests;
    QStringList glossaryAsked, pending, translated, finished;
    int translationFailures = 0;
    int enhancementFailures = 0;
};

}

TEST_F(AutoTranslationTest, ChineseGoesStraightToEnglish) {
    hear(QStringLiteral("我们出发了。"), "zh");
    ASSERT_EQ(requests.size(), 1);
    EXPECT_EQ(requests[0].target, QStringLiteral("英文"));
    EXPECT_TRUE(requests[0].translateOnly);
    EXPECT_EQ(requests[0].input, QStringLiteral("我们出发了。"));
    EXPECT_EQ(pending, QStringList{ QStringLiteral("我们出发了。|zh") });
    reply(0, "We are leaving.");
    EXPECT_EQ(requests.size(), 1);
    EXPECT_EQ(translated, QStringList{ QStringLiteral("我们出发了。|We are leaving.|zh") });
    EXPECT_EQ(finished, QStringList{ "We are leaving." });
    EXPECT_EQ(glossaryAsked, QStringList{ QStringLiteral("zh>英文") });
}

TEST_F(AutoTranslationTest, EnglishGoesStraightToSimplifiedChinese) {
    config.sherpa.autoLanguage = "en";
    hear("see you tomorrow.", "en");
    ASSERT_EQ(requests.size(), 1);
    EXPECT_EQ(requests[0].target, QStringLiteral("简体中文"));
    reply(0, QStringLiteral("我们明天再见面。"));
    EXPECT_EQ(translated, QStringList{ QStringLiteral("see you tomorrow.|我们明天再见面。|en") });
}

TEST_F(AutoTranslationTest, ForeignLanguageGoesStraightToSimplifiedChinese) {
    for (const QString language : { "tl", "hi" }) {
        config.sherpa.autoLanguage = language;
        requests.clear(); pending.clear(); translated.clear(); finished.clear(); glossaryAsked.clear();
        hear("kumain na tayo.", language);
        ASSERT_EQ(requests.size(), 1);
        EXPECT_EQ(requests[0].target, QStringLiteral("简体中文"));
        EXPECT_EQ(requests[0].spoken, language);
        EXPECT_EQ(requests[0].input, "kumain na tayo.");
        EXPECT_TRUE(requests[0].translateOnly);
        reply(0, QStringLiteral("我们现在去吃饭吧。"));
        EXPECT_EQ(requests.size(), 1);
        EXPECT_EQ(pending, QStringList{ "kumain na tayo.|" + language });
        EXPECT_EQ(translated, QStringList{ QStringLiteral("kumain na tayo.|我们现在去吃饭吧。|") + language });
        EXPECT_EQ(finished, QStringList{ QStringLiteral("我们现在去吃饭吧。") });
        EXPECT_EQ(glossaryAsked, QStringList{ language + QStringLiteral(">简体中文") });
    }
}

TEST_F(AutoTranslationTest, FailureKeepsTheSource) {
    hear("kumain na tayo.", "tl");
    failRequest(0);
    EXPECT_EQ(translationFailures, 1);
    EXPECT_EQ(translated, QStringList{ "kumain na tayo.|kumain na tayo.|tl" });
    EXPECT_EQ(finished, QStringList{ "kumain na tayo." });
}

TEST_F(AutoTranslationTest, TimeoutDeliversSourceAndIgnoresLateReply) {
    service.setTimeoutMsForTest(100);
    hear("kumain na tayo.", "tl");
    ASSERT_TRUE(pumpUntil([this] { return !finished.isEmpty(); }, 3000, 0));
    reply(0, QStringLiteral("迟到的译文"));
    EXPECT_EQ(finished, QStringList{ "kumain na tayo." });
    EXPECT_EQ(translated, QStringList{ "kumain na tayo.|kumain na tayo.|tl" });
    // 只翻译不润色，要说“翻译失败”，不能说成“润色失败”
    EXPECT_EQ(translationFailures, 1);
    EXPECT_EQ(enhancementFailures, 0);
}

// 一句识别失败、或模型被卸载，都不能卡住后面的句子
TEST_F(AutoTranslationTest, FailedSentencesDoNotBlockTheNextOnes) {
    speak();
    speak();
    recognizer.fail();
    recognizer.hear(QStringLiteral("好的。"), "zh");
    ASSERT_EQ(requests.size(), 1);
    reply(0, "All right.");
    EXPECT_EQ(finished, (QStringList{ "<failed>", "All right." }));

    speak();
    speak();
    recognizer.unload();
    EXPECT_EQ(finished.size(), 4);
    hear(QStringLiteral("再见。"), "zh");
    reply(1, "See you.");
    EXPECT_EQ(finished.last(), "See you.");
}

// 译文“嗯。”是对方的回答，不是要删的口头语
TEST_F(AutoTranslationTest, FillerWordsInTheTranslationAreKept) {
    hear("oo.", "tl");
    reply(0, QStringLiteral("嗯。"));
    hear("ah.", "tl");
    reply(1, QStringLiteral("啊，好的。"));
    // 短句不带句号是一直以来的规则
    EXPECT_EQ(finished, (QStringList{ QStringLiteral("嗯"), QStringLiteral("啊，好的。") }));
}

// 译文没有标点时按译文的语言补
TEST_F(AutoTranslationTest, TranslationPunctuationFollowsItsOwnLanguage) {
    hear(QStringLiteral("我们明天上午去开会。"), "zh");
    reply(0, "We have a meeting tomorrow morning");
    hear("may pulong tayo bukas ng umaga.", "tl");
    reply(1, QStringLiteral("我们明天上午要开会"));
    EXPECT_EQ(finished, (QStringList{ "We have a meeting tomorrow morning.", QStringLiteral("我们明天上午要开会。") }));
}

// 选了自动模式也不能拦下不需要翻译的文件转录；录音则要在开始前查出翻译模型不存在
TEST_F(AutoTranslationTest, ModelCheckBeforeAFileIgnoresAutoMode) {
    config.polish.engine = AiEngine::OpenWebUi;
    config.polish.editCurrent().url = "http://127.0.0.1:9";
    config.polish.editCurrent().key = "k";
    config.polish.editCurrent().model = "m";
    config.polish.translateEnabled = false;
    QList<ModelCheck> answers;
    const auto done = [&](ModelCheck check, const QString&) { answers << check; };
    service.checkTranslationModel(done, true);
    ASSERT_EQ(answers.size(), 1);
    EXPECT_EQ(answers[0], ModelCheck::Ok);
    service.checkTranslationModel(done);
    ASSERT_TRUE(pumpUntil([&] { return answers.size() == 2; }, 5000, 0));
    EXPECT_NE(answers[1], ModelCheck::Ok);   // 真的去查了（测试里的引擎答不上来），没有直接放行
}

TEST_F(AutoTranslationTest, ResultsStayInOrder) {
    hear("kumain na tayo.", "tl");
    hear(QStringLiteral("好的，没问题。"), "zh");
    reply(1, "No problem at all.");
    EXPECT_TRUE(finished.isEmpty());
    reply(0, QStringLiteral("我们现在去吃饭吧。"));
    EXPECT_EQ(finished, (QStringList{ QStringLiteral("我们现在去吃饭吧。"), "No problem at all." }));
}

TEST_F(AutoTranslationTest, LocalEngineKeepsSourceWithoutTranslating) {
    config.polish.engine = AiEngine::Local;
    config.polish.translateEnabled = true;
    config.polish.targetLang = QStringLiteral("英文");
    hear("kumain na tayo.", "tl");
    EXPECT_TRUE(requests.isEmpty());
    EXPECT_EQ(backend.calls, 0);
    EXPECT_EQ(finished, QStringList{ "kumain na tayo." });
}

// 录音中换成没配置好的引擎：原文和语言照常显示，并告诉用户为什么没有译文
TEST_F(AutoTranslationTest, UnusableEngineShowsTheSourceAndSaysWhy) {
    config.polish.editCurrent().key.clear();
    hear("kumain na tayo.", "tl");
    EXPECT_TRUE(requests.isEmpty());
    EXPECT_EQ(pending, QStringList{ "kumain na tayo.|tl" });
    EXPECT_EQ(translationFailures, 1);
    EXPECT_EQ(finished, QStringList{ "kumain na tayo." });
}

// 文件转录中途万一换上了自动模式的模型，结果也按文件处理：原文不能变成译文，也不上实时转录页
TEST_F(AutoTranslationTest, FileSegmentsAreNeverTreatedAsAutoSentences) {
    QStringList file;
    QObject::connect(&service, &TranscriptionService::fileSegmentFinished,
                     [&file](bool, const QString& raw, const QString&, const QString&) { file << raw; });
    config.polish.enableAiEnhancement = false;   // 润色照旧管用，这里只看翻译
    service.setFileMode(true);
    hear("kumain na tayo.", "tl");
    EXPECT_TRUE(requests.isEmpty());
    EXPECT_TRUE(pending.isEmpty());
    EXPECT_TRUE(translated.isEmpty());
    EXPECT_EQ(file, QStringList{ "kumain na tayo." });
}

// 文件转录途中改识别语言：模型不换，译文方向和替换规则也得继续按文件的语言
TEST_F(AutoTranslationTest, FileKeepsItsLanguageWhenSettingsChange) {
    QStringList file, translations;
    QObject::connect(&service, &TranscriptionService::fileSegmentFinished,
                     [&file](bool, const QString&, const QString& text, const QString&) { file << text; });
    const auto done = [&](bool ok, const QString& text, const QString&) { translations << (ok ? text : QStringLiteral("<failed>")); };
    service.setReplaceRulesProvider([](const QString& language) { return language == "en" ? QStringLiteral("cat=>dog") : QString(); });
    config.sherpa.autoLanguage.clear();
    config.sherpa.languageModel = "English";
    config.replaceRules = "cat=>dog";
    config.polish.enableAiEnhancement = false;
    config.polish.engine = AiEngine::Local;
    config.polish.translateEnabled = true;
    config.polish.targetLang = QStringLiteral("简体中文");
    service.setFileMode(true);
    service.setFileRecognition(config.backend, "English");
    hear("the cat sat.", "");
    service.translateForFile("the cat sat.", done);
    ASSERT_EQ(backend.pairs, QStringList{ "en>zh-Hans" });

    config.sherpa.languageModel = "Chinese";
    config.replaceRules = "sat=>stood";
    hear("the cat sat.", "");
    EXPECT_EQ(file, (QStringList{ "the dog sat.", "the dog sat." }));
    service.translateForFile("the cat sat.", done);
    EXPECT_EQ(backend.pairs, (QStringList{ "en>zh-Hans", "en>zh-Hans" }));
    EXPECT_EQ(translations, (QStringList{ "local", "local" }));

    // 听写仍跟着设置走
    service.setFileMode(false);
    config.polish.translateEnabled = false;
    hear("the cat sat.", "");
    EXPECT_EQ(finished, QStringList{ "the cat stood." });
}

// 云端翻译同时只发 3 句，排队的那句轮到时下一批可能已经换了语言：术语表按它入队时的语言取
TEST_F(AutoTranslationTest, QueuedFileTranslationKeepsTheLanguageItWasQueuedWith) {
    config.sherpa.autoLanguage.clear();
    config.sherpa.languageModel = "Chinese";
    config.polish.translateEnabled = true;
    service.setFileMode(true);
    service.setFileRecognition(config.backend, "English");
    for (int i = 0; i < 4; ++i) service.translateForFile("the cat sat.", [](bool, const QString&, const QString&) {});
    ASSERT_EQ(requests.size(), 3);
    service.setFileRecognition(config.backend, "Korean");
    reply(0, "ok");
    ASSERT_EQ(requests.size(), 4);
    EXPECT_EQ(glossaryAsked, QStringList(4, QStringLiteral("en>日文")));
}

// 标点按这一句的语言补，不按手动选的识别语言（这里是日语，会补全角句号）
TEST_F(AutoTranslationTest, PunctuationFollowsTheSentenceLanguage) {
    config.polish.engine = AiEngine::Local;
    hear("kumain na tayo", "tl");
    EXPECT_EQ(finished, QStringList{ "kumain na tayo." });
}

TEST_F(AutoTranslationTest, StreamFallbackDecidesLanguageByScript) {
    config.sherpa.autoLanguage = "en";
    service.setStreamTextProvider([] { return [] { return QStringLiteral("今天天气不错"); }; });
    hear("", "");
    ASSERT_EQ(requests.size(), 1);
    EXPECT_EQ(requests[0].target, QStringLiteral("英文"));
    EXPECT_EQ(pending, QStringList{ QStringLiteral("今天天气不错|zh") });
}

TEST_F(AutoTranslationTest, StreamFallbackIsOffForForeignPairs) {
    service.setStreamTextProvider([] { return [] { return QStringLiteral("some caption text"); }; });
    hear("", "");
    EXPECT_TRUE(requests.isEmpty());
    EXPECT_EQ(finished, QStringList{ "" });
}

// 保留口头语只针对译文；普通听写的原文照旧删掉
TEST_F(AutoTranslationTest, NormalDictationStillDropsFillerWords) {
    config.sherpa.autoLanguage.clear();
    config.sherpa.languageModel = "Chinese";
    config.polish.enableAiEnhancement = false;
    hear(QStringLiteral("嗯，我们明天上午去开会。"), "");
    EXPECT_EQ(finished, QStringList{ QStringLiteral("我们明天上午去开会。") });
}

TEST_F(AutoTranslationTest, NormalModeStillFollowsGlobalSettings) {
    config.sherpa.autoLanguage.clear();
    config.polish.enableAiEnhancement = false;
    config.polish.translateEnabled = true;
    hear(QStringLiteral("こんにちは。"), "");
    ASSERT_EQ(requests.size(), 1);
    EXPECT_EQ(requests[0].target, QStringLiteral("日文"));
    EXPECT_TRUE(requests[0].spoken.isEmpty());
    reply(0, "translated.");
    EXPECT_EQ(requests.size(), 1);
    EXPECT_EQ(pending, QStringList{ QStringLiteral("こんにちは。|") });
    EXPECT_EQ(translated, QStringList{ QStringLiteral("こんにちは。|translated.|") });
    EXPECT_EQ(glossaryAsked, QStringList{ QStringLiteral("ja>日文") });
}
