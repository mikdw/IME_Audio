#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTimer>
#include <csignal>

#include "engine/EngineProtocol.h"
#include "engine/EngineRecognizer.h"
#include "utils/AppPaths.h"

using EngineProtocol::Message;
using EngineProtocol::Type;

namespace {

const QString kPunct = QStringLiteral("punct");

AppConfig configFor(const QString& model)
{
    AppConfig c;
    c.sherpa.localModelRepoId = model;
    return c;
}

struct Punct {
    bool broken = false;
    int notices = 0;
};

EngineRecognizer::Models fakeModels(Punct* punct)
{
    EngineRecognizer::Models m;
    m.exists = [](const AppConfig& c) { return !c.sherpa.localModelRepoId.isEmpty(); };
    m.same = [](const AppConfig& a, const AppConfig& b) { return a.sherpa.localModelRepoId == b.sherpa.localModelRepoId; };
    m.loadNotice = [](const AppConfig& c, const QString& repo, bool) {
        return ModelLoadCheck::Notice{ QStringLiteral("load failed"), c.sherpa.localModelRepoId + '/' + repo };
    };
    m.punctRepoId = kPunct;
    m.punctLoadFinished = [punct](bool ok) {
        const bool notice = !ok && !punct->broken;
        punct->broken = !ok;
        if (notice) ++punct->notices;
        return notice;
    };
    m.punctBroken = [punct] { return punct->broken; };
    return m;
}

// 不启动真实进程：记录交给引擎的消息，回应由测试喂进来
class FakeEngine : public EngineRecognizer {
public:
    explicit FakeEngine(Punct* punct) : EngineRecognizer(QStringLiteral("engine"), fakeModels(punct)) {}

    QList<Message> sent;
    int starts = 0;
    int kills = 0;
    qint64 clock = 0;
    bool unusable = false;

    using EngineRecognizer::onEngineGone;
    using EngineRecognizer::onMessage;
    using EngineRecognizer::tick;

    int pings() const { return int(std::count_if(sent.begin(), sent.end(), [](const Message& m) { return m.type == Type::Ping; })); }
    void crash() { onEngineGone(QStringLiteral("test")); }

    void loadDone(bool ok = true, bool changed = true)
    {
        Message m;
        m.type = Type::LoadDone;
        m.id = sent.last().id;
        m.ok = ok;
        m.changed = changed;
        m.repoIds = { QStringLiteral("repo") };
        onMessage(m);
    }
    void result(const QString& text) { resultFor(sent.last().id, text); }
    void resultFor(quint64 id, const QString& text)
    {
        Message m;
        m.type = Type::Result;
        m.id = id;
        m.ok = true;
        m.text = text;
        onMessage(m);
    }
    void stage(const QString& repo)
    {
        Message m;
        m.type = Type::Stage;
        m.repoId = repo;
        onMessage(m);
    }

protected:
    void startEngine() override
    {
        ++starts;
        if (unusable) onEngineUnusable(QStringLiteral("test"));
    }
    void send(const Message& message) override { sent.append(message); }
    void killEngine() override { ++kills; }
    qint64 nowMs() const override { return clock; }
};

class EngineRecognizerTest : public ::testing::Test {
protected:
    EngineRecognizerTest() : engine(&punct)
    {
        QObject::connect(&engine, &ISherpaRecognizer::utteranceTranscribed,
                         [this](bool ok, const QString& text, const QString& error, const QString&) {
                             results << (ok ? text : QStringLiteral("!") + error);
                         });
        QObject::connect(&engine, &ISherpaModel::modelLoadFinished, [this](bool ok) { loads << ok; });
        QObject::connect(&engine, &LocalRecognizer::loadFailed, [this](const QString& title, const QString& cause) {
            notices << title + '|' + cause;
        });
    }

    void loadModel(const QString& name = QStringLiteral("A"))
    {
        engine.loadModelAsync(configFor(name), false);
        engine.loadDone();
        loads.clear();
    }
    void say(const char* pcm) { engine.transcribeAsync(QByteArray(pcm), 16000); }

    Punct punct;
    FakeEngine engine;
    QStringList results;
    QList<bool> loads;
    QStringList notices;
};

}

TEST(EngineProtocolTest, RoundTripsInArbitraryChunks)
{
    Message m;
    m.type = Type::Transcribe;
    m.id = 77;
    m.sampleRate = 16000;
    m.utteranceHotwords = QString();   // 空串和没有是两回事
    m.audio = QByteArray("\0\x01pcm\xff", 6);
    m.text = QStringLiteral("中文 text");
    m.repoIds = { "a", "b" };
    m.provider = { "repo", GpuProvider::Cpu, false, true };
    AppConfig config = configFor("model");
    config.sherpa.threads = 7;
    config.sherpa.hotscores = 2.5f;
    config.sherpa.autoLanguage = "en";
    config.audio.voiceThreshold = 321;
    EngineProtocol::setConfig(m, config);
    Message plain;
    plain.type = Type::Pong;

    m.score = 0.25f;
    m.path = "p";
    m.modelPath = "m";
    m.vocalsPath = "v";
    m.separate = true;
    m.stage = 1;
    m.done = 2;
    m.total = 3;

    const QByteArray bytes = EngineProtocol::encodeHead(m) + m.audio + EngineProtocol::encodeHead(plain);
    EngineProtocol::Reader reader;
    QList<Message> got;
    for (char c : bytes) {
        reader.append(QByteArray(1, c));
        while (const auto next = reader.next()) got << *next;
    }
    ASSERT_EQ(got.size(), 2);
    EXPECT_FALSE(reader.broken());
    EXPECT_EQ(got[0].id, 77u);
    EXPECT_EQ(got[0].audio, m.audio);
    EXPECT_EQ(got[0].text, m.text);
    EXPECT_EQ(got[0].repoIds, m.repoIds);
    EXPECT_FLOAT_EQ(got[0].score, 0.25f);
    EXPECT_EQ((QStringList{ got[0].path, got[0].modelPath, got[0].vocalsPath }), (QStringList{ "p", "m", "v" }));
    EXPECT_TRUE(got[0].separate);
    EXPECT_EQ(got[0].stage * 100 + got[0].done * 10 + got[0].total, 123);
    ASSERT_TRUE(got[0].utteranceHotwords.has_value());
    EXPECT_EQ(got[0].provider.provider, GpuProvider::Cpu);
    EXPECT_TRUE(got[0].provider.success);
    const AppConfig back = EngineProtocol::configOf(got[0]);
    EXPECT_EQ(back.sherpa.threads, 7);
    EXPECT_FLOAT_EQ(back.sherpa.hotscores, 2.5f);
    EXPECT_EQ(back.sherpa.autoLanguage, "en");
    EXPECT_EQ(back.audio.voiceThreshold, 321);
    EXPECT_EQ(got[1].type, Type::Pong);
    EXPECT_FALSE(got[1].utteranceHotwords.has_value());
}

// 版本不同时后面的字段可能对不上，也要认得出版本
TEST(EngineProtocolTest, OtherVersionIsRecognisedWhateverFollows)
{
    Message ready;
    ready.type = Type::Ready;
    QByteArray body = EngineProtocol::encodeHead(ready).mid(EngineProtocol::kHeaderBytes);
    body[1] = char(EngineProtocol::kVersion + 1);
    body.chop(5);
    Message got;
    ASSERT_TRUE(EngineProtocol::decodeBody(body, &got));
    EXPECT_EQ(got.type, Type::Ready);
    EXPECT_EQ(got.version, EngineProtocol::kVersion + 1);
}

TEST(EngineProtocolTest, GarbageIsReportedNotRead)
{
    EngineProtocol::Reader reader;
    reader.append("some library printed this line\n");
    EXPECT_FALSE(reader.next().has_value());
    EXPECT_TRUE(reader.broken());
}

TEST_F(EngineRecognizerTest, SendsOneTaskAtATimeInOrder)
{
    engine.loadModelAsync(configFor("A"), false);
    say("1");
    say("2");
    ASSERT_EQ(engine.sent.size(), 1);
    EXPECT_TRUE(engine.loadPending());
    engine.loadDone();
    EXPECT_EQ(loads, QList<bool>{ true });
    EXPECT_FALSE(engine.loadPending());
    ASSERT_EQ(engine.sent.size(), 2);
    EXPECT_EQ(engine.pendingCount(), 1);
    EXPECT_EQ(engine.sent.last().audio, "1");
    engine.result("one");
    EXPECT_EQ(engine.sent.last().audio, "2");
    engine.result("two");
    EXPECT_EQ(results, (QStringList{ "one", "two" }));
    EXPECT_FALSE(engine.isBusy());
    EXPECT_EQ(engine.starts, 1);
}

TEST_F(EngineRecognizerTest, CrashRestoresModelAndRedoesTheSentence)
{
    loadModel();
    say("1");
    say("2");
    const quint64 lost = engine.sent.last().id;
    engine.crash();
    EXPECT_TRUE(engine.isModelLoaded());   // 界面上模型没有掉
    EXPECT_EQ(engine.starts, 2);
    EXPECT_EQ(engine.sent.last().type, Type::Load);
    EXPECT_EQ(engine.sent.last().localModelRepoId, "A");
    engine.resultFor(lost, "late");        // 崩溃前那次的结果迟到：不能算数
    EXPECT_TRUE(results.isEmpty());
    engine.loadDone();
    EXPECT_TRUE(loads.isEmpty());          // 补的加载不通知，否则工作流以为是用户要的那次
    EXPECT_EQ(engine.sent.last().audio, "1");
    engine.result("one");
    engine.result("two");
    EXPECT_EQ(results, (QStringList{ "one", "two" }));
    EXPECT_TRUE(notices.isEmpty());
}

TEST_F(EngineRecognizerTest, SentenceThatCrashesTwiceIsSkipped)
{
    loadModel();
    say("bad");
    say("good");
    engine.crash();
    engine.loadDone();
    engine.clock += EngineRecognizer::kCrashWindowMs;
    engine.crash();
    ASSERT_EQ(results.size(), 1);
    EXPECT_TRUE(results[0].startsWith('!'));
    engine.loadDone();
    EXPECT_EQ(engine.sent.last().audio, "good");
    engine.result("ok");
    EXPECT_EQ(results.last(), "ok");
}

TEST_F(EngineRecognizerTest, SeveralBadSentencesAmongGoodOnesAreAllSkipped)
{
    loadModel();
    const QByteArrayList order{ "bad", "bad", "ok", "bad", "ok", "bad", "bad", "ok" };
    for (const QByteArray& s : order) say(s);
    for (const QByteArray& s : order) {
        ASSERT_EQ(engine.sent.last().audio, s);
        if (s == "ok") {
            engine.result("ok");
            continue;
        }
        for (int i = 0; i < 2; ++i) {
            engine.crash();
            engine.loadDone();
        }
    }
    ASSERT_EQ(results.size(), order.size());
    for (qsizetype i = 0; i < order.size(); ++i) EXPECT_EQ(results[i] == "ok", order[i] == "ok");
    EXPECT_TRUE(notices.isEmpty());
}

TEST_F(EngineRecognizerTest, IdleCrashReloadsRightAway)
{
    loadModel();
    engine.crash();
    EXPECT_EQ(engine.starts, 2);
    EXPECT_EQ(engine.sent.last().type, Type::Load);
    EXPECT_EQ(engine.pendingCount(), 0);
    engine.loadDone();
    EXPECT_FALSE(engine.isBusy());
    say("1");
    engine.result("one");
    EXPECT_EQ(results, QStringList{ "one" });
}

TEST_F(EngineRecognizerTest, ModelThatCrashesTwiceIsReportedAsDamaged)
{
    engine.loadModelAsync(configFor("A"), false);
    engine.stage("repo-a");
    engine.crash();
    EXPECT_TRUE(loads.isEmpty());
    EXPECT_TRUE(notices.isEmpty());
    engine.stage("repo-a");
    engine.crash();
    EXPECT_EQ(loads, QList<bool>{ false });
    EXPECT_EQ(notices, QStringList{ "load failed|A/repo-a" });
    EXPECT_FALSE(engine.isModelLoaded());
    EXPECT_EQ(engine.starts, 2);           // 不再无休止地重启
}

// 换新模型时崩了：原来的也不在了，要明说没有模型可用
TEST_F(EngineRecognizerTest, DamagedNewModelDoesNotPretendTheOldOneIsLoaded)
{
    loadModel("A");
    engine.loadModelAsync(configFor("B"), true);
    say("1");
    engine.stage("b");
    engine.crash();
    EXPECT_EQ(engine.sent.last().localModelRepoId, "B");   // 不必先装回 A
    engine.stage("b");
    engine.crash();
    EXPECT_FALSE(engine.isModelLoaded());
    QCoreApplication::processEvents();
    ASSERT_EQ(results.size(), 1);
    EXPECT_TRUE(results[0].startsWith('!'));
}

TEST_F(EngineRecognizerTest, DamagedPunctuationIsLeftOutAndRecognitionGoesOn)
{
    engine.loadModelAsync(configFor("A"), false);
    EXPECT_TRUE(engine.sent.last().usePunctuation);
    engine.stage(kPunct);
    engine.crash();
    EXPECT_TRUE(engine.sent.last().usePunctuation);
    engine.stage(kPunct);
    engine.crash();
    EXPECT_FALSE(engine.sent.last().usePunctuation);
    EXPECT_EQ(punct.notices, 1);
    engine.loadDone();
    EXPECT_EQ(loads, QList<bool>{ true });

    engine.loadModelAsync(configFor("A"), false);
    EXPECT_FALSE(engine.sent.last().usePunctuation);
    engine.loadDone(true, false);
    punct.broken = false;                  // 重新下载好了
    engine.loadModelAsync(configFor("A"), false);
    EXPECT_TRUE(engine.sent.last().usePunctuation);
}

TEST_F(EngineRecognizerTest, FrequentCrashesStopTheEngineAndEveryTaskGetsAnAnswer)
{
    loadModel();
    for (const char* s : { "1", "2", "3" }) say(s);
    for (int i = 0; i < 4; ++i) {          // 第 1、2 句各跳过
        engine.crash();
        engine.loadDone();
    }
    EXPECT_EQ(results, (QStringList{ results.value(0), results.value(0) }));
    EXPECT_TRUE(notices.isEmpty());
    engine.crash();                        // 接连第三句也弄崩：停下
    EXPECT_EQ(results.size(), 3);
    EXPECT_EQ(notices.size(), 1);
    EXPECT_FALSE(engine.isModelLoaded());
    EXPECT_EQ(engine.starts, 5);

    say("4");                              // 冷却期内不再启动引擎，但照样有回音
    QCoreApplication::processEvents();
    EXPECT_EQ(results.size(), 4);
    EXPECT_EQ(engine.starts, 5);

    engine.clock += EngineRecognizer::kCrashWindowMs;
    say("5");
    EXPECT_EQ(engine.starts, 6);
    engine.loadDone();
    engine.result("five");
    EXPECT_EQ(results.last(), "five");
}

TEST_F(EngineRecognizerTest, ReloadAfterStoppingTriesAtOnce)
{
    loadModel();
    for (int i = 0; i < 3; ++i) {
        engine.crash();
        if (i < 2) engine.loadDone();
    }
    EXPECT_FALSE(engine.isModelLoaded());
    EXPECT_TRUE(engine.reloadModel(configFor("A")));
    engine.loadDone();
    EXPECT_TRUE(engine.isModelLoaded());
}

TEST_F(EngineRecognizerTest, SilentEngineIsKilledAndRestarted)
{
    loadModel();
    const QByteArray minute(60 * 16000 * 2, 'x');   // 任务时限远长于沉默时限，才分得清是谁起作用
    engine.transcribeAsync(minute, 16000);
    for (int i = 0; i < EngineRecognizer::kSilentLimitSec; ++i) engine.tick();
    EXPECT_GE(engine.pings(), 5);
    EXPECT_EQ(engine.kills, 0);
    engine.tick();
    EXPECT_EQ(engine.kills, 1);
    EXPECT_EQ(engine.starts, 2);
    engine.loadDone();
    EXPECT_EQ(engine.sent.last().audio, minute);
}

// 进程还会应答，但这一句一直没有结果
TEST_F(EngineRecognizerTest, StuckTaskIsKilledEvenIfTheEngineAnswers)
{
    loadModel();
    say("1");
    Message pong;
    pong.type = Type::Pong;
    const int limit = EngineRecognizer::transcribeLimitSec(1, 16000);
    for (int i = 0; i < limit; ++i) {
        engine.tick();
        engine.onMessage(pong);
    }
    EXPECT_EQ(engine.kills, 0);
    engine.tick();
    EXPECT_EQ(engine.kills, 1);
}

TEST_F(EngineRecognizerTest, LongRecordingIsNotKilledWhileItProgresses)
{
    loadModel();
    say("1");
    Message progress;
    progress.type = Type::Progress;
    for (int i = 0; i < 2000; ++i) {
        engine.tick();
        if (i % 20 == 0) engine.onMessage(progress);
    }
    EXPECT_EQ(engine.kills, 0);
}

TEST_F(EngineRecognizerTest, UnusableEngineReportsOnceAndDoesNotLoop)
{
    engine.unusable = true;
    engine.loadModelAsync(configFor("A"), false);
    EXPECT_EQ(engine.starts, 1);
    EXPECT_EQ(loads, QList<bool>{ false });
    EXPECT_EQ(notices.size(), 1);
    EXPECT_TRUE(engine.sent.isEmpty());
}

TEST_F(EngineRecognizerTest, UnloadStopsTheProcessAndAnswersPendingWork)
{
    loadModel();
    say("1");
    engine.unloadModel();
    EXPECT_EQ(engine.kills, 1);
    EXPECT_FALSE(engine.isModelLoaded());
    EXPECT_EQ(results.size(), 1);
    EXPECT_EQ(engine.starts, 1);
    EXPECT_TRUE(engine.reloadModel(configFor("A")));
    EXPECT_EQ(engine.starts, 2);
}

TEST_F(EngineRecognizerTest, ReloadComparesWithTheLatestRequest)
{
    loadModel("A");
    EXPECT_FALSE(engine.reloadModel(configFor("A")));
    EXPECT_TRUE(engine.reloadModel(configFor("B")));
    EXPECT_TRUE(engine.reloadModel(configFor("B")));   // 已在路上，不再排一次
    EXPECT_EQ(engine.sent.size(), 2);
    EXPECT_TRUE(engine.reloadModel(configFor("A")));   // B 马上会换掉 A
    EXPECT_FALSE(engine.reloadModel(configFor("")));
}

// 没装好时引擎沿用原来的模型，这边不能记成已经换了
TEST_F(EngineRecognizerTest, LoadThatChangedNothingKeepsTheOldSettings)
{
    loadModel("A");
    engine.loadModelAsync(configFor("B"), false);
    engine.loadDone(true, false);
    EXPECT_FALSE(engine.reloadModel(configFor("A")));
    engine.crash();
    EXPECT_EQ(engine.sent.last().localModelRepoId, "A");
}

// 还没开始读任何模型就没了：是引擎程序本身有问题，不能让用户去卸载好好的模型
TEST_F(EngineRecognizerTest, EngineThatDiesBeforeReadingAModelIsNotBlamedOnTheModel)
{
    engine.loadModelAsync(configFor("A"), false);
    engine.crash();
    EXPECT_TRUE(notices.isEmpty());
    engine.crash();
    EXPECT_EQ(loads, QList<bool>{ false });
    ASSERT_EQ(notices.size(), 1);
    EXPECT_FALSE(notices[0].startsWith("load failed"));
    EXPECT_EQ(engine.starts, 2);
}

TEST_F(EngineRecognizerTest, EarlyDeathIsForgottenOnceTheEngineWorks)
{
    engine.loadModelAsync(configFor("A"), false);
    engine.crash();
    engine.loadDone();
    engine.clock += 24 * 3600 * 1000;
    engine.loadModelAsync(configFor("B"), false);
    engine.crash();
    EXPECT_TRUE(notices.isEmpty());
    engine.loadDone();
    EXPECT_EQ(loads, (QList<bool>{ true, true }));
}

// 补装 A 时用户换了 B：A 装不回去不能把 B 也丢掉
TEST_F(EngineRecognizerTest, QueuedLoadSurvivesAFailedRestore)
{
    loadModel("A");
    engine.crash();
    engine.stage("a");
    engine.clock += EngineRecognizer::kCrashWindowMs;
    engine.crash();
    engine.stage("a");
    engine.loadModelAsync(configFor("B"), true);
    engine.clock += EngineRecognizer::kCrashWindowMs;
    engine.crash();
    EXPECT_TRUE(loads.isEmpty());
    EXPECT_EQ(engine.sent.last().localModelRepoId, "B");
    engine.loadDone();
    EXPECT_EQ(loads, QList<bool>{ true });
    EXPECT_TRUE(engine.isModelLoaded());
}

// 每次卡死要等半分钟才发现，1 分钟内凑不满 3 次，也不能没完没了
TEST_F(EngineRecognizerTest, RepeatedHangsAlsoStopTheEngine)
{
    loadModel();
    for (int i = 0; i < 5; ++i) say("1");
    for (int i = 0; i < 20 && engine.isModelLoaded(); ++i) {
        engine.clock += 10 * 60 * 1000;
        engine.crash();
        if (engine.isModelLoaded()) engine.loadDone();
    }
    EXPECT_EQ(engine.starts, 5);
    EXPECT_EQ(results.size(), 5);
    EXPECT_EQ(notices.size(), 1);
}

TEST_F(EngineRecognizerTest, StoppingWhileRestoringGivesOneNoticeAndStillRetriesLater)
{
    loadModel();
    say("1");
    engine.crash();
    engine.stage("a");
    engine.crash();
    engine.stage("a");
    engine.crash();
    EXPECT_EQ(notices.size(), 1);
    EXPECT_EQ(results.size(), 1);
    engine.clock += EngineRecognizer::kCrashWindowMs;
    say("2");
    EXPECT_EQ(engine.sent.last().type, Type::Load);
    engine.loadDone();
    engine.result("two");
    EXPECT_EQ(results.last(), "two");
}

TEST_F(EngineRecognizerTest, UnloadingFromAFailureNoticeIsSafe)
{
    QObject::connect(&engine, &LocalRecognizer::loadFailed, [this] { engine.unloadModel(); });
    engine.loadModelAsync(configFor("A"), false);
    engine.stage("a");
    engine.crash();
    engine.stage("a");
    engine.crash();
    EXPECT_FALSE(engine.loadPending());
    EXPECT_EQ(loads, QList<bool>{ false });
}

TEST_F(EngineRecognizerTest, LoadLimitRestartsWithEachModel)
{
    engine.loadModelAsync(configFor("A"), false);
    Message pong;
    pong.type = Type::Pong;
    for (const char* repo : { "a", "b" }) {
        engine.stage(repo);
        for (int i = 0; i < EngineRecognizer::kLoadLimitSec; ++i) {
            engine.tick();
            engine.onMessage(pong);
        }
    }
    EXPECT_EQ(engine.kills, 0);
    engine.tick();
    EXPECT_EQ(engine.kills, 1);
}

TEST_F(EngineRecognizerTest, SettingsReachTheEngineAndDetailsComeBack)
{
    AppConfig config = configFor("A");
    config.sherpa.languageModel = "English";
    config.sherpa.useGpu = true;
    config.sherpa.hotwords = "global";
    config.sherpa.threads = 3;
    config.audio.voiceThreshold = 777;
    engine.loadModelAsync(config, true);
    const Message load = engine.sent.last();
    EXPECT_EQ(load.languageModel, "English");
    EXPECT_TRUE(load.useGpu);
    EXPECT_EQ(load.hotwords, "global");
    EXPECT_EQ(load.threads, 3);
    EXPECT_EQ(load.voiceThreshold, 777);
    EXPECT_TRUE(load.isReload);

    Message done;
    done.type = Type::LoadDone;
    done.id = load.id;
    done.ok = done.changed = done.streamHotwords = true;
    engine.onMessage(done);
    EXPECT_TRUE(engine.supportsUtteranceHotwords());

    QString language;
    QObject::connect(&engine, &ISherpaRecognizer::utteranceTranscribed,
                     [&](bool, const QString&, const QString&, const QString& l) { language = l; });
    engine.transcribeAsync("pcm", 8000, QStringLiteral("only this one"));
    const Message sent = engine.sent.last();
    EXPECT_EQ(sent.sampleRate, 8000);
    EXPECT_EQ(sent.voiceThreshold, 777);
    ASSERT_TRUE(sent.utteranceHotwords.has_value());
    EXPECT_EQ(*sent.utteranceHotwords, "only this one");
    Message result;
    result.type = Type::Result;
    result.id = sent.id;
    result.ok = true;
    result.language = "zh";
    engine.onMessage(result);
    EXPECT_EQ(language, "zh");
}

TEST_F(EngineRecognizerTest, EngineReportsReachTheUser)
{
    QList<bool> providers;
    QObject::connect(&engine, &LocalRecognizer::loadProviderResolved, [&](const GpuLoadResult& r) { providers << r.success; });
    engine.loadModelAsync(configFor("A"), false);
    Message m;
    m.type = Type::PunctChecked;
    engine.onMessage(m);
    engine.onMessage(m);
    EXPECT_EQ(notices.size(), 1);          // 同一份坏文件只提示一次
    m.type = Type::LoadProblem;
    m.repoId = "repo-a";
    engine.onMessage(m);
    ASSERT_EQ(notices.size(), 2);
    EXPECT_EQ(notices[1], "load failed|A/repo-a");
    m.type = Type::Provider;
    m.provider.success = true;
    engine.onMessage(m);
    engine.stage("a");
    engine.crash();
    engine.stage("a");
    engine.crash();
    EXPECT_EQ(providers, (QList<bool>{ true, false }));
}

TEST_F(EngineRecognizerTest, OldCrashesAreForgotten)
{
    loadModel();
    for (int i = 0; i < 6; ++i) {
        engine.crash();
        engine.loadDone();
        engine.clock += EngineRecognizer::kCrashWindowMs;
    }
    EXPECT_TRUE(notices.isEmpty());
    EXPECT_TRUE(engine.isModelLoaded());
}

// 模型偶尔崩一次、后来装上了，不能和很久以后的下一次凑成两次
TEST_F(EngineRecognizerTest, SuccessfulLoadClearsTheModelsRecord)
{
    engine.loadModelAsync(configFor("A"), false);
    for (int i = 0; i < 3; ++i) {
        engine.stage("repo");
        engine.crash();
        engine.stage("repo");
        engine.loadDone();
        engine.clock += EngineRecognizer::kCrashWindowMs;
        engine.loadModelAsync(configFor("A"), false);
    }
    EXPECT_TRUE(notices.isEmpty());
}

// 长时间录音里零星出错，中间都有成功的，不能攒成“连续出错”
TEST_F(EngineRecognizerTest, SuccessBetweenCrashesKeepsTheEngineRunning)
{
    loadModel();
    for (int i = 0; i < 6; ++i) {
        say("1");
        engine.crash();
        engine.loadDone();
        engine.result("one");
        engine.clock += EngineRecognizer::kCrashWindowMs;
    }
    EXPECT_EQ(results.size(), 6);
    EXPECT_TRUE(notices.isEmpty());
}

// 标点模型弄崩的两次已经处理掉，不能算到后面的识别头上
TEST_F(EngineRecognizerTest, CrashesExplainedByPunctuationDoNotCountTowardsStopping)
{
    engine.loadModelAsync(configFor("A"), false);
    for (int i = 0; i < 2; ++i) {
        engine.stage(kPunct);
        engine.crash();
    }
    engine.stage("a");
    engine.crash();
    engine.loadDone();
    EXPECT_TRUE(engine.isModelLoaded());
    EXPECT_EQ(notices.size(), 1);
}

TEST_F(EngineRecognizerTest, UnloadCancelsTheLaterRetry)
{
    loadModel();
    for (int i = 0; i < 3; ++i) {
        engine.crash();
        if (i < 2) engine.loadDone();
    }
    engine.unloadModel();
    engine.clock += EngineRecognizer::kCrashWindowMs;
    say("1");
    QCoreApplication::processEvents();
    EXPECT_EQ(engine.starts, 3);
    EXPECT_EQ(results.size(), 1);
}

TEST_F(EngineRecognizerTest, IdleUnloadWaitsForPauseAndWork)
{
    int unloaded = 0;
    QObject::connect(&engine, &EngineRecognizer::idleUnloaded, [&] { ++unloaded; });
    QTimer* idle = nullptr;
    for (QTimer* t : engine.findChildren<QTimer*>())
        if (t->isSingleShot()) idle = t;
    ASSERT_TRUE(idle);
    EXPECT_EQ(idle->interval(), EngineRecognizer::kIdleUnloadMs);

    engine.pauseIdleTimer();
    loadModel();
    EXPECT_FALSE(idle->isActive());        // 录音中加载好的不计时
    engine.resumeIdleTimer();
    EXPECT_TRUE(idle->isActive());
    engine.loadModelAsync(configFor("B"), true);
    idle->stop();
    engine.loadDone();
    EXPECT_TRUE(idle->isActive());         // 没在录音时，加载完开始计时

    say("1");
    idle->start(0);
    QCoreApplication::processEvents();
    EXPECT_EQ(unloaded, 0);                // 还在识别
    EXPECT_TRUE(idle->isActive());
    engine.result("one");
    QCoreApplication::processEvents();
    EXPECT_EQ(unloaded, 1);
    EXPECT_FALSE(engine.isModelLoaded());
    EXPECT_EQ(engine.kills, 1);
}

#ifdef Q_OS_MACOS
namespace {
// 用真的引擎程序，不需要模型：要的模型没装好，引擎会答“没有模型可用”
class RealEngine : public EngineRecognizer {
public:
    explicit RealEngine(Punct* punct)
        : EngineRecognizer(QCoreApplication::applicationDirPath() + "/ime_engine", fakeModels(punct)) {}
};

template <typename F>
bool waitFor(F done, int ms = 20000)
{
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return done();
}
}

TEST(EngineProcessTest, KilledWhileLoadingThenAnswersAfterRestart)
{
    ASSERT_TRUE(QFileInfo::exists(QCoreApplication::applicationDirPath() + "/ime_engine"));
    Punct punct;
    RealEngine engine(&punct);
    QList<bool> loads;
    QObject::connect(&engine, &ISherpaModel::modelLoadFinished, [&](bool ok) { loads << ok; });

    AppConfig config = configFor("no such model");
    config.sherpa.languageModel = "Chinese";
    engine.loadModelAsync(config, false);
    const qint64 first = engine.enginePid();
    ASSERT_GT(first, 0);
    ::kill(pid_t(first), SIGKILL);
    ASSERT_TRUE(waitFor([&] { return !loads.isEmpty(); }));
    EXPECT_EQ(loads, QList<bool>{ false });
    EXPECT_EQ(engine.enginePid(), 0);      // 没有模型可用就不留着占内存

    engine.loadModelAsync(config, false);
    const qint64 second = engine.enginePid();
    ASSERT_GT(second, 0);
    engine.unloadModel();
    EXPECT_EQ(engine.enginePid(), 0);
    EXPECT_TRUE(waitFor([&] { return ::kill(pid_t(second), 0) != 0; }));   // 真的结束了，也收了尸
}

// 少了数据目录引擎找不到模型；少了省内存模式，识别时要多占约 250 MB
TEST(EngineProcessTest, EngineGetsDataDirAndCompactAllocator)
{
    QTemporaryDir dir;
    const QString script = dir.filePath("engine.sh"), out = dir.filePath("env.txt");
    QFile f(script);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    f.write("#!/bin/sh\nenv > '" + out.toUtf8() + ".tmp'; mv '" + out.toUtf8() + ".tmp' '" + out.toUtf8() + "'\n");
    f.close();
    f.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    Punct punct;
    EngineRecognizer engine(script, fakeModels(&punct));
    engine.loadModelAsync(configFor("A"), false);
    ASSERT_TRUE(waitFor([&] { return QFileInfo::exists(out); }));
    QFile result(out);
    ASSERT_TRUE(result.open(QIODevice::ReadOnly));
    const QList<QByteArray> env = result.readAll().split('\n');
    EXPECT_TRUE(env.contains("MallocSpaceEfficient=1"));
    EXPECT_TRUE(env.contains(QByteArray(AppPaths::kDataDirEnv) + '=' + AppPaths::dataDir().toUtf8()));
}

TEST(EngineProcessTest, MissingProgramIsReported)
{
    Punct punct;
    EngineRecognizer engine("/nonexistent/ime_engine", fakeModels(&punct));
    int notices = 0;
    QList<bool> loads;
    QObject::connect(&engine, &LocalRecognizer::loadFailed, [&] { ++notices; });
    QObject::connect(&engine, &ISherpaModel::modelLoadFinished, [&](bool ok) { loads << ok; });
    engine.loadModelAsync(configFor("A"), false);
    ASSERT_TRUE(waitFor([&] { return !loads.isEmpty(); }));
    EXPECT_EQ(loads, QList<bool>{ false });
    EXPECT_EQ(notices, 1);
}
#endif
